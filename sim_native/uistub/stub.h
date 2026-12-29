#pragma once

#include <stdbool.h>

#include "kbd.h"

/* Headless UI sim hooks (uistub/stub.c). */
void uistub_set_pairing(bool on);       /* false = no pending login URL (--no-pair) */
void uistub_set_wifi(bool up);          /* WiFi "connected" state (page 2/3 flow) */
void uistub_set_ml_connected(bool on);  /* tailnet joined state (page 3 Done) */
void uistub_set_prov(const char *name, const char *pw, bool paired); /* NVS preset */

/* The terminal-byte callback ui.c registered (scrollback resume test). */
kbd_term_cb_t uistub_get_term_cb(void);

/* Session restore: mark the host list "changed" so the next ui_task pass
 * runs restore_sessions() (RAM sess stub, no NVS in the sim). */
void uistub_mark_hosts_changed(void);