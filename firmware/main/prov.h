/* First-boot provisioning store (NVS namespace "prov").
 *
 * Collected by the fullscreen setup wizard (ui.c): device name + device
 * password (page 1), WiFi (page 2), tailnet pairing (page 3). The wizard
 * shows while ANY of {device name, password, tailnet pairing} is missing;
 * everything is restored from NVS on every boot. The device name feeds
 * MicroLink (ml.c); the password gates the deck on boot/wake (lock screen in
 * ui.c); the "paired" flag is written once the tailnet has been joined. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#define PROV_NAME_MAX 64
#define PROV_PW_MAX   128

void prov_init(void); /* load NVS; call before any getter */

bool prov_complete(void);   /* name && pw && paired */
bool prov_has_identity(void); /* name && pw (wizard resume point) */

const char *prov_device_name(void); /* "" when unset */
const char *prov_password(void);    /* "" when unset */

void prov_set_device_name(const char *name);
void prov_set_password(const char *pw);
void prov_set_paired(void);