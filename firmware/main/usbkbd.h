#pragma once

/* USB HID keyboard input: boot-protocol reports from any USB keyboard on the
 * board's HS OTG Type-C port (VBUS hardwired to USB5V_IN — no power switch).
 * Reports feed kbd_feed_report() — the same decode path as the UART keyboard. */

void usbkbd_start(void);