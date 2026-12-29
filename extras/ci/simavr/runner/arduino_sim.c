/*
 * arduino_sim - run an Arduino sketch ELF on simavr, for CI.
 *
 * The console UART output goes to stdout, byte for byte. The simulation ends
 * when the firmware sleeps with interrupts disabled (that is what the
 * ArduinoSimTest library does after the last test), when the simulated time
 * limit is reached, or when the firmware crashes.
 *
 * Usage: arduino_sim [options] firmware.elf
 *   -m <mcu>         MCU name as known by simavr (default atmega328p)
 *   -f <hz>          CPU frequency (default 16000000)
 *   -t <seconds>     simulated time limit (default 10)
 *   -u <n>           console UART index (default 0)
 *   -I <ms>          simulated time at which the following -i chunks are sent
 *   -i <string>      bytes sent to the console UART (C escapes allowed), as
 *                    soon as its receiver is enabled and the -I time is
 *                    reached. Can be repeated, chunks are sent in order.
 *   -x <a>:<b>       connect UART <a> TX to UART <b> RX (b may equal a)
 *   -p <P><n>:<P><n> connect an output pin to an input pin, e.g. D3:D2
 *   -a <ch>:<mV>     voltage on ADC channel <ch> (AVCC = AREF = 5000 mV)
 *   -s               SPI loopback: every byte sent on MOSI is read back
 *   -U               USB: plug the MCU's USB device into the Linux vhci_hcd
 *                    over USB/IP when the firmware attaches, so the kernel
 *                    drivers (cdc_acm, usbhid, ...) talk to it. Runs the
 *                    simulation in real time. Needs root and vhci-hcd.
 *   -v               verbose simavr logging on stderr
 *
 * Exit status: 0 firmware stopped, 2 time limit reached, 3 crash, 1 usage
 * or setup error.
 *
 * Copyright (c) 2026 Arduino SA. Licensed under the GNU LGPL 2.1 or later.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>

#include "sim_avr.h"
#include "sim_elf.h"
#include "sim_core.h"
#include "sim_irq.h"
#include "avr_uart.h"
#include "avr_ioport.h"
#include "avr_adc.h"
#include "avr_spi.h"

#include "usbip.h"

#define MAX_LINKS 16

static avr_t *avr;

/* Console output */
static void console_out_hook(struct avr_irq_t *irq, uint32_t value, void *param)
{
	(void)irq; (void)param;
	putchar((int)(value & 0xff));
	fflush(stdout);
}

/* Console input, paced by the UART XON/XOFF irqs like simavr's uart_pty */
#define MAX_CHUNKS 16
static avr_irq_t *console_in;
static struct { char *data; size_t len; uint64_t start_cycle; } chunks[MAX_CHUNKS];
static int n_chunks, chunk;
static size_t chunk_pos;
static int xon;

static int input_pending(void)
{
	return chunk < n_chunks && avr->cycle >= chunks[chunk].start_cycle;
}

static void flush_input(void)
{
	while (xon && input_pending()) {
		if (chunk_pos < chunks[chunk].len)
			avr_raise_irq(console_in, (uint8_t)chunks[chunk].data[chunk_pos++]);
		if (chunk_pos >= chunks[chunk].len) {
			chunk++;
			chunk_pos = 0;
		}
	}
}

static void xon_hook(struct avr_irq_t *irq, uint32_t value, void *param)
{
	(void)irq; (void)value; (void)param;
	xon = 1;
	flush_input();
}

static void xoff_hook(struct avr_irq_t *irq, uint32_t value, void *param)
{
	(void)irq; (void)value; (void)param;
	xon = 0;
}

/* SPI loopback */
static avr_irq_t *spi_in;
static void spi_out_hook(struct avr_irq_t *irq, uint32_t value, void *param)
{
	(void)irq; (void)param;
	avr_raise_irq(spi_in, value);
}

static size_t unescape(char *s)
{
	char *o = s;
	for (char *p = s; *p; p++) {
		if (*p != '\\' || !p[1]) { *o++ = *p; continue; }
		switch (*++p) {
		case 'n': *o++ = '\n'; break;
		case 'r': *o++ = '\r'; break;
		case 't': *o++ = '\t'; break;
		case '0': *o++ = '\0'; break;
		case 'x': {
			char hex[3] = { p[1], p[1] ? p[2] : 0, 0 };
			*o++ = (char)strtol(hex, NULL, 16);
			p += p[1] ? (p[2] ? 2 : 1) : 0;
			break;
		}
		default: *o++ = *p; break;
		}
	}
	return (size_t)(o - s);
}

static avr_irq_t *pin_irq(const char *spec)
{
	if (strlen(spec) < 2 || spec[0] < 'A' || spec[0] > 'L' || spec[1] < '0' || spec[1] > '7')
		return NULL;
	return avr_io_getirq(avr, AVR_IOCTL_IOPORT_GETIRQ(spec[0]), spec[1] - '0');
}

static avr_irq_t *uart_irq(char n, int which)
{
	return avr_io_getirq(avr, AVR_IOCTL_UART_GETIRQ(n), which);
}

static void usage(const char *argv0)
{
	fprintf(stderr, "usage: %s [-m mcu] [-f hz] [-t s] [-u n] [-I ms] [-i str]... "
		"[-x a:b] [-p D3:D2] [-a ch:mV] [-s] [-U] [-v] firmware.elf\n", argv0);
	exit(1);
}

int main(int argc, char **argv)
{
	const char *mcu = "atmega328p";
	unsigned long freq = 16000000;
	double seconds = 10;
	char console = '0';
	double input_delay_ms = 0;
	const char *uart_links[MAX_LINKS]; int n_uart_links = 0;
	const char *pin_links[MAX_LINKS]; int n_pin_links = 0;
	const char *adcs[MAX_LINKS]; int n_adcs = 0;
	int spi_loopback = 0, usb = 0, verbose = 0;
	int opt;

	while ((opt = getopt(argc, argv, "m:f:t:u:i:I:x:p:a:sUv")) != -1) {
		switch (opt) {
		case 'm': mcu = optarg; break;
		case 'f': freq = strtoul(optarg, NULL, 0); break;
		case 't': seconds = atof(optarg); break;
		case 'u': console = optarg[0]; break;
		case 'i':
			if (n_chunks < MAX_CHUNKS) {
				chunks[n_chunks].data = strdup(optarg);
				chunks[n_chunks].len = unescape(chunks[n_chunks].data);
				chunks[n_chunks].start_cycle = (uint64_t)(input_delay_ms * 1000.0);  /* us for now */
				n_chunks++;
			}
			break;
		case 'I': input_delay_ms = atof(optarg); break;
		case 'x': if (n_uart_links < MAX_LINKS) uart_links[n_uart_links++] = optarg; break;
		case 'p': if (n_pin_links < MAX_LINKS) pin_links[n_pin_links++] = optarg; break;
		case 'a': if (n_adcs < MAX_LINKS) adcs[n_adcs++] = optarg; break;
		case 's': spi_loopback = 1; break;
		case 'U': usb = 1; break;
		case 'v': verbose = 1; break;
		default: usage(argv[0]);
		}
	}
	if (optind != argc - 1)
		usage(argv[0]);

	elf_firmware_t fw = {{0}};
	if (elf_read_firmware(argv[optind], &fw)) {
		fprintf(stderr, "arduino_sim: cannot read %s\n", argv[optind]);
		return 1;
	}
	strncpy(fw.mmcu, mcu, sizeof(fw.mmcu) - 1);
	fw.frequency = freq;

	avr = avr_make_mcu_by_name(fw.mmcu);
	if (!avr) {
		fprintf(stderr, "arduino_sim: unknown MCU %s\n", fw.mmcu);
		return 1;
	}
	avr_init(avr);
	avr->log = verbose ? LOG_TRACE : LOG_ERROR;
	avr_load_firmware(avr, &fw);
	avr->frequency = freq;
	avr->avcc = avr->aref = avr->vcc = 5000;

	/* Silence simavr's own line based UART printing, we do it ourselves */
	for (char n = '0'; n <= '3'; n++) {
		uint32_t flags = 0;
		if (avr_ioctl(avr, AVR_IOCTL_UART_GET_FLAGS(n), &flags) == 0) {
			flags &= ~AVR_UART_FLAG_STDIO;
			avr_ioctl(avr, AVR_IOCTL_UART_SET_FLAGS(n), &flags);
		}
	}

	avr_irq_t *out = uart_irq(console, UART_IRQ_OUTPUT);
	if (!out) {
		fprintf(stderr, "arduino_sim: %s has no UART%c\n", mcu, console);
		return 1;
	}
	avr_irq_register_notify(out, console_out_hook, NULL);

	if (n_chunks) {
		console_in = uart_irq(console, UART_IRQ_INPUT);
		for (int i = 0; i < n_chunks; i++)  /* us -> cycles, now that freq is known */
			chunks[i].start_cycle = chunks[i].start_cycle * freq / 1000000;
		avr_irq_register_notify(uart_irq(console, UART_IRQ_OUT_XON), xon_hook, NULL);
		avr_irq_register_notify(uart_irq(console, UART_IRQ_OUT_XOFF), xoff_hook, NULL);
	}

	for (int i = 0; i < n_uart_links; i++) {
		const char *l = uart_links[i];
		avr_irq_t *a = strlen(l) == 3 ? uart_irq(l[0], UART_IRQ_OUTPUT) : NULL;
		avr_irq_t *b = strlen(l) == 3 ? uart_irq(l[2], UART_IRQ_INPUT) : NULL;
		if (!a || !b) { fprintf(stderr, "arduino_sim: bad UART link %s\n", l); return 1; }
		avr_connect_irq(a, b);
	}

	for (int i = 0; i < n_pin_links; i++) {
		const char *l = pin_links[i];
		const char *colon = strchr(l, ':');
		avr_irq_t *a = colon ? pin_irq(l) : NULL;
		avr_irq_t *b = colon ? pin_irq(colon + 1) : NULL;
		if (!a || !b) { fprintf(stderr, "arduino_sim: bad pin link %s\n", l); return 1; }
		avr_connect_irq(a, b);
	}

	for (int i = 0; i < n_adcs; i++) {
		int ch = atoi(adcs[i]);
		const char *colon = strchr(adcs[i], ':');
		avr_irq_t *a = avr_io_getirq(avr, AVR_IOCTL_ADC_GETIRQ, ch);
		if (!colon || !a) { fprintf(stderr, "arduino_sim: bad ADC setting %s\n", adcs[i]); return 1; }
		avr_raise_irq(a, (uint32_t)atoi(colon + 1));
	}

	if (spi_loopback) {
		spi_in = avr_io_getirq(avr, AVR_IOCTL_SPI_GETIRQ(0), SPI_IRQ_INPUT);
		avr_irq_t *spi_out = avr_io_getirq(avr, AVR_IOCTL_SPI_GETIRQ(0), SPI_IRQ_OUTPUT);
		if (!spi_in || !spi_out) { fprintf(stderr, "arduino_sim: no SPI\n"); return 1; }
		avr_irq_register_notify(spi_out, spi_out_hook, NULL);
	}

	if (usb) {
		if (usbip_init(avr, verbose) < 0)
			return 1;
		atexit(usbip_stop);
	}

	const uint64_t limit = (uint64_t)(seconds * freq);
	int state = cpu_Running;
	unsigned steps = 0;
	while (state != cpu_Done && state != cpu_Crashed) {
		state = avr_run(avr);
		if (avr->cycle >= limit) {
			fflush(stdout);
			fprintf(stderr, "\narduino_sim: simulated time limit (%gs) reached\n", seconds);
			return 2;
		}
		if (xon && input_pending())
			flush_input();
		if (usb && !(++steps & 0xfff))
			usbip_check(avr);
	}
	fflush(stdout);
	if (state == cpu_Crashed) {
		fprintf(stderr, "\narduino_sim: firmware crashed at pc=0x%04x after %.3fs\n",
			avr->pc, (double)avr->cycle / freq);
		return 3;
	}
	return 0;
}
