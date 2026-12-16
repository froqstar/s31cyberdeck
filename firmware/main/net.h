#pragma once

#include <stdbool.h>
#include "esp_err.h"

esp_err_t net_init(void);

/* Async scan; results cached for the WiFi picker. */
void net_scan_start(void);
#define NET_SCAN_MAX 24 /* cache capacity; the UI sizes its list to this */
/* Fill up to `max` entries of the cached scan (ssid/rssi/known flags).
 * Returns the number written. Pointers in `ssids` stay valid until the
 * next scan completes. */
int net_scan_results(const char **ssids, int *rssis, bool *known, int max);

const char *net_current_ssid(void); /* "" when not connected */
int net_current_rssi(void);         /* dBm; INT_MIN when not connected */
void net_current_ip(char *buf, int len); /* STA (LAN) IPv4, "" when none */

/* Connect to `ssid` (store as known network; `pass` NULL = use stored one). */
esp_err_t net_connect(const char *ssid, const char *pass);
void net_forget(int known_idx);

int net_known_count(void);
esp_err_t net_known_get(int idx, char *ssid, int slen, char *pw, int plen);

/* Battery voltage in mV (1S pack); -1 when the ADC pin is unconfigured. */
int net_battery_mv(void);