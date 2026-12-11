#pragma once

#include <stdbool.h>

/* Headless UI sim hooks (uistub/stub.c). */
void uistub_set_pairing(bool on);       /* false = no pending login URL (--no-pair) */
void uistub_set_wifi(bool up);          /* WiFi "connected" state (page 2/3 flow) */
void uistub_set_ml_connected(bool on);  /* tailnet joined state (page 3 Done) */
void uistub_set_prov(const char *name, const char *pw, bool paired); /* NVS preset */