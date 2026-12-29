/* Tailscale (MicroLink) glue. See ml.c for the rationale. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Init MicroLink (no-op unless CONFIG_CYBERDECK_TAILSCALE). Starts on the
 * first WiFi IP (net.c owns WiFi). */
void ml_init(void);

/* Copy the pending interactive-login (tailnet pairing) URL into buf.
 * false = no pending login (auth key set, already paired, or off).
 * The URL is a credential until used — only ever show it to the device owner. */
bool ml_pairing_url(char *buf, size_t len);

/* True once the tailnet session is up. */
bool ml_connected(void);

/* Take (read + clear) the "host list changed" flag set by ml_refresh_hosts.
 * The ui task uses it as the session-restore trigger: peers came or went,
 * so retry opening saved tabs whose host is now online. */
bool ml_hosts_changed(void);

/* Assigned tailnet IP in host byte order (0 = none yet). */
uint32_t ml_vpn_ip(void);