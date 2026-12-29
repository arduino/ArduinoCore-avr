/*
 * USB/IP bridge for arduino_sim, see usbip.c.
 *
 * Copyright (c) 2026 Arduino SA. Licensed under the GNU LGPL 2.1 or later.
 */
#pragma once

#include "sim_avr.h"

/* Plug the MCU's USB device into vhci_hcd once the firmware attaches.
 * Returns -1 (with a message) if the MCU has no USB or vhci_hcd is not
 * usable. */
int usbip_init(avr_t *avr, int verbose);
/* Call now and then from the run loop: re-arms the frame timer after a reset. */
void usbip_check(avr_t *avr);
/* Unplug from vhci_hcd. */
void usbip_stop(void);
