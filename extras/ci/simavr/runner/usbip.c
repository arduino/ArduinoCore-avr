/*
 * USB/IP bridge for arduino_sim: plugs the simulated USB device controller
 * (simavr avr_usb, ATmega32U4 / AT90USB) into the Linux vhci_hcd, so that the
 * real kernel drivers (cdc_acm, usbhid, ...) enumerate the firmware and talk
 * to it. Same transport as dfu-util's tests/usbip_dfu.py:
 *
 * - one end of a stream socket pair is handed to vhci_hcd through
 *   /sys/devices/platform/vhci_hcd.0/attach ("<port> <sockfd> <devid> <speed>"),
 *   the kernel then sends CMD_SUBMIT/CMD_UNLINK on it and we answer with
 *   RET_SUBMIT/RET_UNLINK (48 byte headers, network byte order);
 * - SET_ADDRESS and root hub port resets are handled by vhci_hcd and never
 *   reach the device, so the bus reset is generated here when the firmware
 *   attaches (clears UDCON.DETACH).
 *
 * Transfers are paced by a 1 ms frame timer running in simulated time, which
 * also generates the SOF interrupt (the Arduino core flushes CDC data on it).
 * The simulation is slowed down to real time, so the firmware's timeouts and
 * the host's agree. Every frame each endpoint gets at most one transaction.
 *
 * Needs root (or write access to the vhci_hcd sysfs files) and the vhci-hcd
 * kernel module.
 *
 * Copyright (c) 2026 Arduino SA. Licensed under the GNU LGPL 2.1 or later.
 */

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <sys/socket.h>

#include "sim_avr.h"
#include "sim_io.h"
#include "sim_cycle_timers.h"
#include "avr_usb.h"

#include "usbip.h"

/* avr_usb.c: raises SOFI, returns 0 when the device is detached */
extern avr_cycle_count_t sof_generator(struct avr_t *avr, avr_cycle_count_t when, void *param);

#define VHCI "/sys/devices/platform/vhci_hcd.0"

enum { USBIP_CMD_SUBMIT = 1, USBIP_CMD_UNLINK, USBIP_RET_SUBMIT, USBIP_RET_UNLINK };
#define USBIP_DIR_IN   1
#define USBIP_HDR      48
#define USB_SPEED_FULL 2
#define VDEV_ST_NULL   4
#define MAX_PACKET     64
#define MAX_EP         16

/* avr_usb.c register offsets from USBCON */
#define R_UDFNUML 12
#define R_UDFNUMH 13
#define R_UENUM   17
#define R_UEINTX  16
#define FIFOCON   0x80
#define RWAL      0x20

/* frames between the bus reset and plugging into vhci_hcd */
#define ATTACH_DELAY_FRAMES 20

struct urb {
	struct urb *next;
	uint32_t seqnum;
	uint8_t ep, in;
	uint8_t setup[8];
	uint32_t length;   /* transfer_buffer_length */
	uint32_t done;     /* bytes transferred */
	uint8_t *buf;
	int stage;         /* control transfers: 0 setup, 1 data, 2 status */
	int naks;
};

static avr_t *avr;
static avr_io_t *usb;
static int verbose;
static avr_cycle_count_t frame_cycles;
static uint16_t frame_number;

static int sock = -1, vhci_port = -1;
static uint32_t devid = (1u << 16) | 2;
static int want_attach, attach_countdown;
static unsigned attachments;

static uint8_t *rx;
static size_t rx_len, rx_size;

/* pending URBs, in submission order, per endpoint and direction.
 * Control transfers all go to [0][0] whatever their direction. */
static struct urb *queue[MAX_EP][2];

static struct timespec t0;
static int t0_set;

#define LOG(...) do { if (verbose) fprintf(stderr, "usbip: " __VA_ARGS__); } while (0)

static void put32(uint8_t *p, uint32_t v) { v = htonl(v); memcpy(p, &v, 4); }
static uint32_t get32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return ntohl(v); }

static void send_all(const uint8_t *p, size_t n)
{
	while (n && sock >= 0) {
		ssize_t r = send(sock, p, n, MSG_NOSIGNAL);
		if (r < 0) {
			if (errno == EINTR)
				continue;
			fprintf(stderr, "usbip: send: %s\n", strerror(errno));
			return;
		}
		p += r;
		n -= (size_t)r;
	}
}

static void free_urb(struct urb *u)
{
	free(u->buf);
	free(u);
}

static void flush_queues(void)
{
	for (int e = 0; e < MAX_EP; e++)
		for (int d = 0; d < 2; d++)
			while (queue[e][d]) {
				struct urb *u = queue[e][d];
				queue[e][d] = u->next;
				free_urb(u);
			}
}

/* ---- vhci_hcd ---- */

static int free_port(void)
{
	FILE *f = fopen(VHCI "/status", "r");
	char line[256], hub[8];
	int port = -1, p, st;
	if (!f)
		return -1;
	if (!fgets(line, sizeof line, f)) {  /* header */
		fclose(f);
		return -1;
	}
	while (fgets(line, sizeof line, f))
		if (sscanf(line, "%7s %d %d", hub, &p, &st) == 3 &&
		    !strcmp(hub, "hs") && st == VDEV_ST_NULL) {
			port = p;
			break;
		}
	fclose(f);
	return port;
}

static int sysfs_write(const char *file, const char *text)
{
	int fd = open(file, O_WRONLY);
	if (fd < 0)
		return -1;
	ssize_t r = write(fd, text, strlen(text));
	int err = errno;
	close(fd);
	errno = err;
	return r == (ssize_t)strlen(text) ? 0 : -1;
}

static void vhci_detach(void)
{
	char text[16];
	if (sock < 0)
		return;
	snprintf(text, sizeof text, "%d", vhci_port);
	sysfs_write(VHCI "/detach", text);  /* fails harmlessly if already gone */
	close(sock);
	sock = -1;
	rx_len = 0;
	flush_queues();
	LOG("detached from vhci port %d\n", vhci_port);
}

static void vhci_attach(void)
{
	int sv[2];
	char text[64];

	if (socketpair(AF_UNIX, SOCK_STREAM, 0, sv) < 0) {
		fprintf(stderr, "usbip: socketpair: %s\n", strerror(errno));
		return;
	}
	vhci_port = free_port();
	if (vhci_port < 0) {
		fprintf(stderr, "usbip: no free vhci_hcd port (is vhci-hcd loaded?)\n");
		close(sv[0]);
		close(sv[1]);
		return;
	}
	devid = (1u << 16) | (2 + attachments++ % 100);
	snprintf(text, sizeof text, "%d %d %u %d", vhci_port, sv[1], devid, USB_SPEED_FULL);
	if (sysfs_write(VHCI "/attach", text) < 0) {
		fprintf(stderr, "usbip: attach to vhci port %d: %s\n", vhci_port, strerror(errno));
		close(sv[0]);
		close(sv[1]);
		return;
	}
	close(sv[1]);
	sock = sv[0];
	fprintf(stderr, "usbip: device attached to vhci_hcd port %d\n", vhci_port);
}

/* ---- simulated device ---- */

static int usb_io(uint32_t ctl, uint8_t ep, uint8_t *buf, uint32_t *sz)
{
	struct avr_io_usb io = { .pipe = ep, .sz = *sz, .buf = buf };
	int r = avr_ioctl(avr, ctl, &io);
	*sz = io.sz;
	return r;
}

static void complete(struct urb *u, int status)
{
	uint8_t h[USBIP_HDR] = {0};
	put32(h + 0, USBIP_RET_SUBMIT);
	put32(h + 4, u->seqnum);
	put32(h + 8, devid);
	put32(h + 12, u->in);
	put32(h + 16, u->ep);
	put32(h + 20, (uint32_t)status);
	put32(h + 24, status ? 0 : u->done);
	send_all(h, sizeof h);
	if (u->in && !status && u->done)
		send_all(u->buf, u->done);
	if (u->ep == 0)
		LOG("ctrl %02x %02x %02x%02x %02x%02x len %u -> %s %u\n", u->setup[0], u->setup[1],
		    u->setup[3], u->setup[2], u->setup[5], u->setup[4], u->length,
		    status ? "STALL" : "ok", status ? 0 : u->done);
}

/* One step of a control transfer, returns 1 when the URB is done. */
static int control_step(struct urb *u)
{
	uint8_t pkt[256];
	uint32_t sz;
	int r;
	uint16_t wlength = (uint16_t)(u->setup[6] | u->setup[7] << 8);
	uint32_t length = u->length < wlength ? u->length : wlength;

	switch (u->stage) {
	case 0:
		memcpy(pkt, u->setup, 8);
		sz = 8;
		if (usb_io(AVR_IOCTL_USB_SETUP, 0, pkt, &sz) < 0)
			return 0;          /* ep0 not configured yet */
		u->stage = length ? 1 : 2;
		return 0;              /* let the firmware handle it */
	case 1:
		if (u->in) {
			sz = MAX_PACKET;
			r = usb_io(AVR_IOCTL_USB_READ, 0, pkt, &sz);
			if (r == AVR_IOCTL_USB_STALL) {
				complete(u, -EPIPE);
				return 1;
			}
			if (r < 0) {
				/* The AVR core never sends a zero length packet after a
				 * full one, so a transfer that ends on a packet boundary
				 * is only seen as NAKs. */
				if (u->done && u->done % MAX_PACKET == 0 && ++u->naks >= 3)
					u->stage = 2;
				return 0;
			}
			u->naks = 0;
			if (sz > length - u->done)
				sz = length - u->done;
			memcpy(u->buf + u->done, pkt, sz);
			u->done += sz;
			if (sz < MAX_PACKET || u->done >= length)
				u->stage = 2;
			return 0;
		}
		sz = length - u->done;
		if (sz > MAX_PACKET)
			sz = MAX_PACKET;
		r = usb_io(AVR_IOCTL_USB_WRITE, 0, u->buf + u->done, &sz);
		if (r == AVR_IOCTL_USB_STALL) {
			complete(u, -EPIPE);
			return 1;
		}
		if (r < 0)
			return 0;
		u->done += sz;
		if (u->done >= length)
			u->stage = 2;
		return 0;
	default:
		if (u->in && length) {
			/* status stage OUT: zero length packet, NAK is fine */
			sz = 0;
			usb_io(AVR_IOCTL_USB_WRITE, 0, pkt, &sz);
			complete(u, 0);
			return 1;
		}
		/* status stage IN: zero length packet from the device */
		sz = MAX_PACKET;
		r = usb_io(AVR_IOCTL_USB_READ, 0, pkt, &sz);
		if (r == AVR_IOCTL_USB_STALL) {
			complete(u, -EPIPE);
			return 1;
		}
		if (r < 0)
			return 0;
		u->done = length;
		complete(u, 0);
		return 1;
	}
}

/* One transaction of a bulk or interrupt transfer, returns 1 when done. */
static int data_step(struct urb *u)
{
	uint8_t pkt[256];
	uint32_t sz;
	int r;

	if (u->ep >= 5) {        /* simavr models endpoints 0..4 */
		complete(u, -EPIPE);
		return 1;
	}
	if (u->in) {
		sz = MAX_PACKET;
		r = usb_io(AVR_IOCTL_USB_READ, u->ep, pkt, &sz);
		if (r == AVR_IOCTL_USB_STALL) {
			complete(u, -EPIPE);
			return 1;
		}
		/* avr_usb reports a NAK on bulk endpoints as a zero length read.
		 * Hand partial data over on the first NAK, the AVR core does not
		 * terminate full packets with a zero length one. */
		if (r < 0 || sz == 0) {
			if (u->done) {
				complete(u, 0);
				return 1;
			}
			return 0;
		}
		if (sz > u->length - u->done)
			sz = u->length - u->done;
		memcpy(u->buf + u->done, pkt, sz);
		u->done += sz;
		if (sz < MAX_PACKET || u->done >= u->length) {
			complete(u, 0);
			return 1;
		}
		return 0;
	}
	if (u->done < u->length) {
		sz = u->length - u->done;
		if (sz > MAX_PACKET)
			sz = MAX_PACKET;
		r = usb_io(AVR_IOCTL_USB_WRITE, u->ep, u->buf + u->done, &sz);
		if (r == AVR_IOCTL_USB_STALL) {
			complete(u, -EPIPE);
			return 1;
		}
		if (r < 0)
			return 0;
		u->done += sz;
	}
	if (u->done >= u->length) {
		complete(u, 0);
		return 1;
	}
	return 0;
}

static void service_queues(void)
{
	for (int e = 0; e < MAX_EP; e++)
		for (int d = 0; d < 2; d++) {
			struct urb *u = queue[e][d];
			if (!u)
				continue;
			if (e == 0 ? control_step(u) : data_step(u)) {
				queue[e][d] = u->next;
				free_urb(u);
			}
		}
}

/* ---- USB/IP commands ---- */

static void submit(const uint8_t *h, const uint8_t *data)
{
	struct urb *u = calloc(1, sizeof *u);
	u->seqnum = get32(h + 4);
	u->in = get32(h + 12) == USBIP_DIR_IN;
	u->ep = (uint8_t)(get32(h + 16) & 0x0f);
	u->length = get32(h + 24);
	memcpy(u->setup, h + 40, 8);
	u->buf = calloc(1, u->length ? u->length : 1);
	if (!u->in && u->length)
		memcpy(u->buf, data, u->length);

	struct urb **q = &queue[u->ep][u->ep ? u->in : 0];
	while (*q)
		q = &(*q)->next;
	*q = u;
}

static void unlink_urb(const uint8_t *h)
{
	uint32_t victim = get32(h + 20);
	int status = 0;

	for (int e = 0; e < MAX_EP && !status; e++)
		for (int d = 0; d < 2 && !status; d++)
			for (struct urb **q = &queue[e][d]; *q; q = &(*q)->next)
				if ((*q)->seqnum == victim) {
					struct urb *u = *q;
					*q = u->next;
					free_urb(u);
					status = -ECONNRESET;
					break;
				}

	uint8_t r[USBIP_HDR] = {0};
	put32(r + 0, USBIP_RET_UNLINK);
	put32(r + 4, get32(h + 4));
	put32(r + 8, devid);
	put32(r + 20, (uint32_t)status);
	send_all(r, sizeof r);
}

static void receive(void)
{
	for (;;) {
		if (rx_size - rx_len < 4096) {
			rx_size = rx_size ? rx_size * 2 : 16384;
			rx = realloc(rx, rx_size);
		}
		ssize_t n = recv(sock, rx + rx_len, rx_size - rx_len, MSG_DONTWAIT);
		if (n > 0) {
			rx_len += (size_t)n;
			continue;
		}
		if (n == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
			fprintf(stderr, "usbip: connection closed by vhci_hcd\n");
			close(sock);
			sock = -1;
			rx_len = 0;
			flush_queues();
			return;
		}
		if (errno != EINTR)
			break;
	}

	size_t pos = 0;
	while (rx_len - pos >= USBIP_HDR) {
		const uint8_t *h = rx + pos;
		uint32_t cmd = get32(h);
		size_t need = USBIP_HDR;
		if (cmd == USBIP_CMD_SUBMIT && get32(h + 12) != USBIP_DIR_IN)
			need += get32(h + 24);
		if (rx_len - pos < need)
			break;
		if (cmd == USBIP_CMD_SUBMIT)
			submit(h, h + USBIP_HDR);
		else if (cmd == USBIP_CMD_UNLINK)
			unlink_urb(h);
		else
			fprintf(stderr, "usbip: unexpected command %u\n", cmd);
		pos += need;
	}
	memmove(rx, rx + pos, rx_len - pos);
	rx_len -= pos;
}

/* ---- frame timer ---- */

static void pace(void)
{
	struct timespec now;
	clock_gettime(CLOCK_MONOTONIC, &now);
	if (!t0_set) {
		t0 = now;
		t0_set = 1;
		return;
	}
	double wall = (double)(now.tv_sec - t0.tv_sec) + (now.tv_nsec - t0.tv_nsec) / 1e9;
	double sim = (double)avr->cycle / avr->frequency;
	if (sim > wall + 0.0005) {
		struct timespec d = { 0, (long)((sim - wall) * 1e9) };
		while (d.tv_nsec >= 1000000000L) {
			d.tv_sec++;
			d.tv_nsec -= 1000000000L;
		}
		nanosleep(&d, NULL);
	}
}

static avr_cycle_count_t frame_tick(struct avr_t *a, avr_cycle_count_t when, void *param)
{
	(void)a; (void)param;
	pace();

	if (want_attach) {
		/* (re)plugged: bus reset now, show up on vhci_hcd a bit later */
		want_attach = 0;
		vhci_detach();
		struct avr_io_usb io = {0};
		avr_ioctl(avr, AVR_IOCTL_USB_RESET, &io);
		attach_countdown = ATTACH_DELAY_FRAMES;
	} else if (attach_countdown && !--attach_countdown) {
		vhci_attach();
	}

	if (sock >= 0) {
		/* the host sends SOFs while the device is connected */
		frame_number = (frame_number + 1) & 0x7ff;
		avr->data[((avr_usb_t *)usb)->r_usbcon + R_UDFNUML] = frame_number & 0xff;
		avr->data[((avr_usb_t *)usb)->r_usbcon + R_UDFNUMH] = frame_number >> 8;
		sof_generator(avr, when, usb);
		receive();
	}
	if (sock >= 0)
		service_queues();

	return when + frame_cycles;
}

/*
 * avr_usb computes UEINTX.RWAL from the FIFO fill level only, so once the
 * firmware has handed an IN bank to the host (cleared FIFOCON) it can keep
 * writing into it, and a second HID report gets appended to the first one.
 * On the real controller RWAL is 0 while the CPU does not own the bank.
 */
static avr_io_read_t ueintx_read;
static void *ueintx_param;

static uint8_t ueintx_read_hook(struct avr_t *a, avr_io_addr_t addr, void *param)
{
	(void)param;
	uint8_t v = ueintx_read(a, addr, ueintx_param);
	if (a->data[((avr_usb_t *)usb)->r_usbcon + R_UENUM] && !(v & FIFOCON))
		v &= (uint8_t)~RWAL;
	return v;
}

static void attach_hook(struct avr_irq_t *irq, uint32_t value, void *param)
{
	(void)irq; (void)param;
	if (value) {
		LOG("firmware attached (UDCON.DETACH cleared)\n");
		want_attach = 1;
	}
}

int usbip_init(avr_t *a, int verbose_)
{
	avr = a;
	verbose = verbose_;
	for (avr_io_t *io = avr->io_port; io; io = io->next)
		if (io->kind && !strcmp(io->kind, "usb"))
			usb = io;
	if (!usb) {
		fprintf(stderr, "arduino_sim: this MCU has no USB device controller\n");
		return -1;
	}
	if (access(VHCI "/attach", W_OK) < 0) {
		fprintf(stderr, "arduino_sim: cannot write " VHCI "/attach (%s): "
			"USB needs root and the vhci-hcd module\n", strerror(errno));
		return -1;
	}
	avr_irq_register_notify(avr_io_getirq(avr, AVR_IOCTL_USB_GETIRQ(), USB_IRQ_ATTACH),
				attach_hook, NULL);

	avr_io_addr_t ueintx = AVR_DATA_TO_IO(((avr_usb_t *)usb)->r_usbcon + R_UEINTX);
	ueintx_read = avr->io[ueintx].r.c;
	ueintx_param = avr->io[ueintx].r.param;
	if (ueintx_read)
		avr->io[ueintx].r.c = ueintx_read_hook;
	frame_cycles = avr->frequency / 1000;
	usbip_check(avr);
	return 0;
}

void usbip_check(avr_t *a)
{
	/* avr_reset() (watchdog) drops all cycle timers */
	if (usb && !avr_cycle_timer_status(a, frame_tick, NULL))
		avr_cycle_timer_register(a, frame_cycles, frame_tick, NULL);
}

void usbip_stop(void)
{
	vhci_detach();
}
