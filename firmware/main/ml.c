/* Tailscale via MicroLink (CamM2325/microlink, ESP Component Registry).
 *
 * Replaces the plain-WireGuard stub: MicroLink owns registration (auth key or
 * interactive login), the control plane ( DERP/MapResponse), NAT traversal
 * (DISCO/STUN) and the WireGuard data plane — net.c stays the WiFi owner, we
 * just start MicroLink on the first GOT_IP (microlink_start() requires WiFi up).
 *
 * Credentials + DERP region live in the component's own Kconfig
 * ("MicroLink V2 Configuration" in menuconfig): CONFIG_ML_TAILSCALE_AUTH_KEY,
 * CONFIG_ML_DEVICE_NAME, CONFIG_ML_CTRL_HOST (Headscale/Ionscale), etc.
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif_types.h" /* IP_EVENT / IP_EVENT_STA_GOT_IP */
#include "microlink.h"

#include "ml.h"
#include "net.h" /* net_current_ssid(): start directly when WiFi is already up */
#include "prov.h"
#include "sshmgr.h"

static const char *TAG = "ml";

static microlink_t *s_ml;
static bool s_started;
static bool s_inited;

/* Host list changed since the UI last looked (set by ml_refresh_hosts on the
 * microlink task, taken by the ui task) — the session-restore trigger. */
static volatile bool s_hosts_dirty;

bool ml_hosts_changed(void)
{
    bool v = s_hosts_dirty;
    s_hosts_dirty = false;
    return v;
}

/* Pending interactive-login URL (tailnet pairing), guarded by s_pair_lock:
 * written by microlink's state callback, read by the ui task. */
static char s_pair_url[MICROLINK_AUTH_URL_MAX];
static bool s_pair_pending;
static SemaphoreHandle_t s_pair_lock;

#define ML_HOST_MAX SSHM_MAX_HOSTS

/* Build the SSH host list from the tailnet peer table: online peers only,
 * optionally filtered by a hostname prefix (CONFIG_CYBERDECK_PEER_PREFIX).
 * Called on CONNECTED and whenever a peer changes. */
static void ml_refresh_hosts(microlink_t *ml)
{
    if (ml == NULL || !microlink_is_connected(ml)) {
        return;
    }
    ssh_host_t hosts[ML_HOST_MAX];
    int n = 0;
    /* Scan the WHOLE peer table; ML_HOST_MAX clamps the output (n), not the
     * scan window — clamping the input here meant only the first few table
     * entries were ever examined, and any online peer beyond that window
     * (e.g. froqcentre at position 7) never made the list. */
    int count = microlink_get_peer_count(ml);
    const char *prefix = CONFIG_CYBERDECK_PEER_PREFIX;
    for (int i = 0; i < count && n < ML_HOST_MAX; i++) {
        microlink_peer_info_t pi;
        if (microlink_get_peer_info(ml, i, &pi) != ESP_OK || !pi.online) {
            continue;
        }
        if (prefix[0] != '\0' &&
            strncmp(pi.hostname, prefix, strlen(prefix)) != 0) {
            continue;
        }
        ssh_host_t *h = &hosts[n];
        /* Display name = short hostname: peers arrive as "host.tailnet.ts.net"
         * and the UI only shows "host". SSH connects by VPN IP, so this is
         * display-only. */
        const char *dot = strchr(pi.hostname, '.');
        snprintf(h->name, sizeof(h->name), "%.*s",
                 dot ? (int)(dot - pi.hostname) : (int)strlen(pi.hostname),
                 pi.hostname);
        char ip[16];
        microlink_ip_to_str(pi.vpn_ip, ip);
        snprintf(h->addr, sizeof(h->addr), "%s", ip);
        h->port = 22;
        snprintf(h->user, sizeof(h->user), "%s", CONFIG_CYBERDECK_SSH_USER);
        n++;
    }
    sshm_set_hosts(hosts, n);
    s_hosts_dirty = true;
    ESP_LOGI(TAG, "hosts: %d online peer(s)", n);
}

static void on_peer(microlink_t *ml, const microlink_peer_info_t *peer, void *ud)
{
    (void)peer;
    (void)ud;
    ml_refresh_hosts(ml);
}

static void on_state(microlink_t *ml, microlink_state_t state, void *ud)
{
    static const char *names[] = {
        "IDLE", "WIFI_WAIT", "CONNECTING", "REGISTERING", "CONNECTED",
        "RECONNECTING", "ERROR", "AUTH_FAILED", "NEEDS_LOGIN",
    };
    const char *n = (state < sizeof(names) / sizeof(names[0])) ? names[state] : "?";
    ESP_LOGI(TAG, "state: %s", n);

    xSemaphoreTake(s_pair_lock, portMAX_DELAY);
    s_pair_pending = false;
    s_pair_url[0] = '\0';
    if (state == ML_STATE_NEEDS_LOGIN &&
        microlink_get_auth_url(ml, s_pair_url, sizeof(s_pair_url)) == ESP_OK) {
        s_pair_pending = true;
    }
    bool pending = s_pair_pending;
    char url[sizeof(s_pair_url)];
    memcpy(url, s_pair_url, sizeof(url));
    xSemaphoreGive(s_pair_lock);

    if (state == ML_STATE_CONNECTED) {
        char ip[16];
        microlink_ip_to_str(microlink_get_vpn_ip(ml), ip);
        ESP_LOGI(TAG, "tailnet IP: %s", ip);
        ml_refresh_hosts(ml);
    } else if (state == ML_STATE_AUTH_FAILED) {
        ESP_LOGW(TAG, "auth rejected (expired/revoked key or pending "
                      "approval) — set an auth key or use interactive login");
    } else if (pending) {
        ESP_LOGW(TAG, "pairing: open %s", url);
    }
}

/* microlink_start() needs WiFi connected; net.c reports that via GOT_IP.
 * Retries on every GOT_IP until the first start sticks (WiFi may drop). */
static void on_got_ip(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    (void)arg; (void)data;
    if (base != IP_EVENT || id != IP_EVENT_STA_GOT_IP || s_started || !s_ml) {
        return;
    }
    esp_err_t err = microlink_start(s_ml);
    if (err == ESP_OK) {
        s_started = true;
        ESP_LOGI(TAG, "started");
    } else {
        ESP_LOGW(TAG, "start: %s (retry on next IP)", esp_err_to_name(err));
    }
}

void ml_init(void)
{
    /* Idempotent: the wizard calls this when it reaches the tailnet page
     * (MicroLink needs the provisioned device name), main.c calls it on
     * normal boots. */
    if (s_inited) {
        return;
    }
    if (!CONFIG_CYBERDECK_TAILSCALE) {
        return;
    }
    s_inited = true;

    s_pair_lock = xSemaphoreCreateMutex();
    if (!s_pair_lock) {
        ESP_LOGE(TAG, "pair lock create failed — tailnet disabled");
        s_inited = false;
        return;
    }

    const char *dev = prov_device_name();
    microlink_config_t cfg = {
        .auth_key = CONFIG_ML_TAILSCALE_AUTH_KEY, /* "" -> interactive login */
        .device_name = (dev && *dev) ? dev : CONFIG_ML_DEVICE_NAME,
        .enable_derp = true,
        .enable_stun = true,
        .enable_disco = true,
        .max_peers = CONFIG_ML_MAX_PEERS,
    };
    s_ml = microlink_init(&cfg);
    if (!s_ml) {
        ESP_LOGE(TAG, "microlink_init failed");
        return;
    }
    microlink_set_state_callback(s_ml, on_state, NULL);
    microlink_set_peer_callback(s_ml, on_peer, NULL);

    /* Not ESP_ERROR_CHECK: a glue-layer failure must not abort the whole app
     * (WiFi/UI still work; the deck just won't auto-start MicroLink). */
    esp_err_t reg = esp_event_handler_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, on_got_ip, NULL);
    if (reg != ESP_OK) {
        ESP_LOGE(TAG, "GOT_IP handler register failed: %s", esp_err_to_name(reg));
    }

    /* WiFi may already be up (wizard page 3 with a known network): the
     * GOT_IP event fired before we registered — start directly. */
    if (net_current_ssid()[0] != '\0') {
        esp_err_t err = microlink_start(s_ml);
        if (err == ESP_OK) {
            s_started = true;
            ESP_LOGI(TAG, "started (WiFi already up)");
        } else {
            ESP_LOGW(TAG, "start: %s (retry on next IP)", esp_err_to_name(err));
        }
    }
    ESP_LOGI(TAG, "MicroLink ready (starts on first WiFi IP)");
}

bool ml_connected(void)
{
    return s_ml && microlink_is_connected(s_ml);
}

bool ml_pairing_url(char *buf, size_t len)
{
    if (!s_pair_lock) {
        return false;
    }
    xSemaphoreTake(s_pair_lock, portMAX_DELAY);
    bool ok = s_pair_pending;
    if (ok) {
        size_t n = strlen(s_pair_url);
        if (n + 1 > len) {
            ok = false;
        } else {
            memcpy(buf, s_pair_url, n + 1);
        }
    }
    xSemaphoreGive(s_pair_lock);
    return ok;
}

uint32_t ml_vpn_ip(void)
{
    return s_ml ? microlink_get_vpn_ip(s_ml) : 0;
}