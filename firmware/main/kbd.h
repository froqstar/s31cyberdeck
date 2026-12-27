#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

/* UART + USB keyboard input: 8-byte USB HID boot reports (see ../README.md §Keyboard).
 * Byte 0 = modifier bitmask (LCtrl 0x01, LShift 0x02, LAlt 0x04, LGUI 0x08,
 * RCtrl 0x10, RShift 0x20, RAlt 0x40, RGUI 0x80), byte 1 = reserved 0,
 * bytes 2-7 = up to 6 keycodes (Usage IDs, Keyboard & Keypad page 0x07).
 * Arrow/PgU/PgD usage IDs per HID Usage Tables v1.21: Right 0x4F, Left 0x50,
 * Down 0x51, Up 0x52, PageUp 0x4B, PageDown 0x4E.
 * Sources: UART task (this module) and USB HID driver (usbkbd.c), both feed
 * kbd_feed_report(). */

void kbd_start(void); /* no-op (with error log) when the RX GPIO is unset */

/* Feed one 8-byte boot report from any source; diffed against the previous
 * report of the shared history (safe from multiple producer contexts). */
void kbd_feed_report(const uint8_t r[8]);

/* Routing mode: overlay=true → keys go to the LVGL group (focus nav / text
 * input); false → keys become terminal byte streams for the active tab. */
void kbd_set_overlay_mode(bool overlay);

/* Terminal-mode sink, called from the kbd task with each byte stream. */
typedef void (*kbd_term_cb_t)(const uint8_t *data, int len);
void kbd_set_term_cb(kbd_term_cb_t cb);

/* Scroll sink, called from the kbd task on Shift+Up/Down/PgUp/PgDn in terminal
 * mode. dir: -1 older (up), +1 newer (down). page: 1 = page-sized, 0 = one
 * line. */
typedef void (*kbd_scroll_cb_t)(int dir, int page);
void kbd_set_scroll_cb(kbd_scroll_cb_t cb);

/* Global shortcuts: chords intercepted in terminal mode BEFORE the terminal
 * decode (Super+L lock, Ctrl+T new tab, Ctrl+W close tab, Ctrl(+Shift)+Tab
 * tab cycle, Alt+Tab view switch, Ctrl+/-/= font step). Overlay mode
 * (prompt/dropdown/lock) wins over them. Called from the kbd/USB task — the
 * handler takes the display lock. */
typedef enum {
    KBD_SC_NONE = 0,
    KBD_SC_LOCK,        /* Super+L */
    KBD_SC_NEW_TAB,     /* Ctrl+T */
    KBD_SC_CLOSE_TAB,   /* Ctrl+W */
    KBD_SC_TAB_NEXT,    /* Ctrl+Tab */
    KBD_SC_TAB_PREV,    /* Ctrl+Shift+Tab */
    KBD_SC_SWITCH_VIEW, /* Alt+Tab (dual view) */
    KBD_SC_FONT_DEC,    /* Ctrl+- (or Ctrl+Shift+-) */
    KBD_SC_FONT_INC,    /* Ctrl+= / Ctrl+Shift+= (the '+' chord) */
} kbd_shortcut_t;

typedef void (*kbd_shortcut_cb_t)(kbd_shortcut_t sc);
void kbd_set_shortcut_cb(kbd_shortcut_cb_t cb);

/* Queue of LVGL key codes for the keypad indev (read by LVGL's indev task). */
QueueHandle_t kbd_key_queue(void);