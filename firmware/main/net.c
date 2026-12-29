/* WiFi STA + known-network store (NVS) + battery ADC.
 *
 * ESP32-S31 WiFi is NATIVE in IDF 6.1 (soc_caps: SOC_WIFI_SUPPORTED=y; the
 * project README's "ESP-Hosted RCP on hart 0" note is inaccurate — verified
 * against the set-target sdkconfig of this IDF). Standard esp_wifi API.
 *
 * Connect strategy: boot connects directly to the last-connected known
 * network (no scan). After a drop, retry scans first and connects to the
 * strongest-RSSI known network in range; fallback: last-connected, then
 * index 0 (covers hidden SSIDs the scan cannot see).
 */

#include <limits.h>
#include <string.h>

#include "esp_adc/adc_oneshot.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/semphr.h"
#include "nvs_flash.h"

#include "net.h"

static const char *TAG = "net";

#define KNOWN_MAX   8
#define SSID_MAX    32
#define PW_MAX      64
#define SCAN_MAX    24
#define RETRY_MS    3000
#define SCAN_WD_MS  6000 /* watchdog: retry scan produced no SCAN_DONE */

/* Bounded copy (no snprintf format-truncation warnings). */
static void copy_str(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

typedef struct {
    char ssid[SSID_MAX + 1];
    char pw[PW_MAX + 1];
} known_t;

static known_t s_known[KNOWN_MAX];
static int s_known_n = 0;

static struct {
    char ssid[SSID_MAX + 1];
    int rssi;
    bool known;
} s_scan[SCAN_MAX];
static int s_scan_n = 0;
/* Guards s_scan/s_scan_n (written on the sys_evt task, read by ui_task). */
static SemaphoreHandle_t s_scan_lock;

static char s_last_ssid[SSID_MAX + 1] = ""; /* last-connected ssid (NVS "last") */
static bool s_retry_scan = false;           /* retry scan in flight */
static esp_timer_handle_t s_retry_timer;
static esp_timer_handle_t s_scan_wd;

/* DNS override (CONFIG_CYBERDECK_WIFI_DNS) — see dns_init_override(). */
static esp_netif_dns_info_t s_dns_info;
static bool s_dns_set;
static esp_timer_handle_t s_dns_timer;

static bool s_connected = false;
static bool s_associated = false; /* L2 association (may precede GOT_IP) */
static EventGroupHandle_t s_wifi_eg;
static esp_netif_t *s_sta_netif; /* the STA netif: gates the GOT_IP cache */
#define WIFI_EVT_DISCONN BIT0
static char s_cur_ssid[SSID_MAX + 1] = "";
static char s_cur_ip[16] = ""; /* LAN IPv4, cached on GOT_IP */
static int s_cur_rssi = 0;

static adc_oneshot_unit_handle_t s_adc;
static bool s_adc_ok = false;

/* ---- SNTP (top-bar clock) ----
 * IDF 6.1 has no LWIP_SNTP_ENABLED Kconfig: lwIP always compiles sntp but
 * NOTHING starts it — esp_netif_sntp_init/start is the switch. Init once in
 * net_init; every GOT_IP restarts it (sntp_stop+sntp_init), because the
 * boot-time first request can fire before DHCP/DNS is up (DNS failure just
 * defers to the 1 h update delay otherwise) and after every wifi reconnect. */
static bool s_sntp_ready;

static void sntp_init(void)
{
    static const esp_sntp_config_t cfg = {
        .smooth_sync = false,
        .server_from_dhcp = false,
        .wait_for_sync = false,
        .start = true,
        .sync_cb = NULL,
        .renew_servers_after_new_IP = false,
        .ip_event_to_renew = IP_EVENT_STA_GOT_IP,
        .index_of_first_server = 0,
        .num_of_servers = 1,
        .servers = {"pool.ntp.org"},
    };
    esp_err_t e = esp_netif_sntp_init(&cfg);
    if (e == ESP_OK) {
        s_sntp_ready = true;
    } else {
        ESP_LOGW(TAG, "sntp init: %s", esp_err_to_name(e));
    }
}

/* ---------- known networks (NVS "netkn") ---------- */

static void known_load(void)
{
    nvs_handle_t h;
    if (nvs_open("netkn", NVS_READONLY, &h) != ESP_OK) {
        return;
    }
    uint8_t n8 = 0;
    if (nvs_get_u8(h, "n", &n8) == ESP_OK) {
        s_known_n = n8 > KNOWN_MAX ? KNOWN_MAX : n8;
    }
    for (int i = 0; i < s_known_n; i++) {
        char key[16];
        snprintf(key, sizeof(key), "s%d", i);
        nvs_get_str(h, key, s_known[i].ssid, &(size_t){SSID_MAX + 1});
        snprintf(key, sizeof(key), "p%d", i);
        nvs_get_str(h, key, s_known[i].pw, &(size_t){PW_MAX + 1});
    }
    nvs_get_str(h, "last", s_last_ssid, &(size_t){sizeof(s_last_ssid)});
    nvs_close(h);
}

static void known_store(void)
{
    nvs_handle_t h;
    if (nvs_open("netkn", NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "known-net store: NVS open failed");
        return;
    }
    esp_err_t e = nvs_set_u8(h, "n", s_known_n);
    for (int i = 0; i < s_known_n && e == ESP_OK; i++) {
        char key[16];
        snprintf(key, sizeof(key), "s%d", i);
        e = nvs_set_str(h, key, s_known[i].ssid);
        snprintf(key, sizeof(key), "p%d", i);
        if (e == ESP_OK) {
            e = nvs_set_str(h, key, s_known[i].pw);
        }
    }
    if (e == ESP_OK) {
        e = nvs_commit(h);
    }
    nvs_close(h);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "known networks not persisted: %s", esp_err_to_name(e));
    }
}

static void last_store(void)
{
    nvs_handle_t h;
    if (nvs_open("netkn", NVS_READWRITE, &h) != ESP_OK) {
        return;
    }
    esp_err_t e = nvs_set_str(h, "last", s_last_ssid);
    if (e == ESP_OK) {
        e = nvs_commit(h);
    }
    nvs_close(h);
    if (e != ESP_OK) {
        ESP_LOGE(TAG, "last ssid not persisted: %s", esp_err_to_name(e));
    }
}

int net_known_count(void)
{
    return s_known_n;
}

esp_err_t net_known_get(int idx, char *ssid, int slen, char *pw, int plen)
{
    if (idx < 0 || idx >= s_known_n) {
        return ESP_ERR_NOT_FOUND;
    }
    snprintf(ssid, slen, "%s", s_known[idx].ssid);
    snprintf(pw, plen, "%s", s_known[idx].pw);
    return ESP_OK;
}

static int known_find(const char *ssid)
{
    for (int i = 0; i < s_known_n; i++) {
        if (strcmp(s_known[i].ssid, ssid) == 0) {
            return i;
        }
    }
    return -1;
}

static void known_add_or_update(const char *ssid, const char *pw)
{
    int i = known_find(ssid);
    if (i < 0) {
        if (s_known_n >= KNOWN_MAX) {
            return; /* full: ignore (UI shows the known list) */
        }
        i = s_known_n++;
    }
    snprintf(s_known[i].ssid, sizeof(s_known[i].ssid), "%s", ssid);
    snprintf(s_known[i].pw, sizeof(s_known[i].pw), "%s", pw ? pw : "");
    known_store();
}

void net_forget(int idx)
{
    if (idx < 0 || idx >= s_known_n) {
        return;
    }
    if (strcmp(s_known[idx].ssid, s_last_ssid) == 0) {
        s_last_ssid[0] = '\0';
    }
    memmove(&s_known[idx], &s_known[idx + 1], (s_known_n - idx - 1) * sizeof(known_t));
    s_known_n--;
    known_store();
}

/* ---------- WiFi ---------- */

static esp_err_t wifi_apply_config_idx(int idx)
{
    wifi_config_t wc = {0};
    const char *ssid = "", *pw = "";
    if (idx >= 0 && idx < s_known_n) {
        ssid = s_known[idx].ssid;
        pw = s_known[idx].pw;
    }
    copy_str((char *)wc.sta.ssid, sizeof(wc.sta.ssid), ssid);
    copy_str((char *)wc.sta.password, sizeof(wc.sta.password), pw);
    return esp_wifi_set_config(WIFI_IF_STA, &wc);
}

/* Last-connected network, else the first stored one. */
static int wifi_default_idx(void)
{
    int i = known_find(s_last_ssid);
    return i >= 0 ? i : 0;
}

static esp_err_t wifi_apply_config_default(void)
{
    return wifi_apply_config_idx(wifi_default_idx());
}

/* Strongest-RSSI scan entry that is a known network; -1 if none.
 * Callers hold s_scan_lock (s_scan is read under it). */
static int retry_best_known(void)
{
    int best = -1;
    int best_rssi = INT_MIN;
    for (int i = 0; i < s_scan_n; i++) {
        int k = known_find(s_scan[i].ssid);
        if (k >= 0 && s_scan[i].rssi > best_rssi) {
            best_rssi = s_scan[i].rssi;
            best = k;
        }
    }
    return best;
}

static void retry_connect(int idx)
{
    if (idx < 0) {
        idx = wifi_default_idx();
    }
    if (wifi_apply_config_idx(idx) == ESP_OK) {
        esp_err_t e = esp_wifi_connect();
        if (e != ESP_OK) {
            ESP_LOGW(TAG, "retry connect failed: %s", esp_err_to_name(e));
        }
    }
}

static void wifi_connect_first(void)
{
    if (s_known_n == 0 && CONFIG_CYBERDECK_WIFI_SSID[0] == '\0') {
        ESP_LOGW(TAG, "no known network configured; idle");
        return;
    }
    int idx = wifi_default_idx();
    esp_err_t err = esp_wifi_connect();
    ESP_LOGI(TAG, "connect (%s): %s",
             (idx >= 0 && idx < s_known_n) ? s_known[idx].ssid : "?",
             esp_err_to_name(err));
}

/* ---- DNS override (CONFIG_CYBERDECK_WIFI_DNS) ----
 * Some routers advertise a dead resolver via DHCP (internetz_mobil: proxy
 * down on UDP+TCP/53) and lwIP has no fallback — every MicroLink resolve
 * (controlplane/STUN/DERP) times out, the tailnet never reaches CONNECTED
 * and the host list stays empty. The override pins the configured server
 * into two lwIP slots:
 *   FALLBACK (index 2): set once; the DHCP client skips it (ESP_DNS) and
 *     dns_clear_servers(keep_fallback) preserves it → survives lease renew.
 *   MAIN (index 0): fast path, but every DHCP ACK rewrites it from the
 *     options — dhcp_handle_ack parses DNS on RENEW too, and a renew with
 *     the same IP re-posts no GOT_IP → re-apply on GOT_IP (also re-fires
 *     after a drop: reset_ip_info zeroes the cache) and a 60 s timer
 *     (bounds the post-renew stale window). */
static void dns_apply(void)
{
    if (!s_dns_set) {
        return;
    }
    esp_netif_set_dns_info(s_sta_netif, ESP_NETIF_DNS_MAIN, &s_dns_info);
    esp_netif_set_dns_info(s_sta_netif, ESP_NETIF_DNS_FALLBACK, &s_dns_info);
}

static void on_dns_timer(void *arg)
{
    (void)arg;
    dns_apply();
}

static void dns_init_override(void)
{
    const char *s = CONFIG_CYBERDECK_WIFI_DNS;
    unsigned a, b, c, d;

    if (s[0] == '\0') {
        return; /* empty = keep whatever DHCP advertises */
    }
    if (sscanf(s, "%u.%u.%u.%u", &a, &b, &c, &d) != 4 ||
        a > 255 || b > 255 || c > 255 || d > 255) {
        ESP_LOGW(TAG, "dns override '%s' unparseable — using DHCP", s);
        return;
    }
    s_dns_info.ip.type = ESP_IPADDR_TYPE_V4;
    s_dns_info.ip.u_addr.ip4.addr = ESP_IP4TOADDR(a, b, c, d);
    s_dns_set = true;

    esp_timer_create_args_t ta = {
        .callback = on_dns_timer,
        .name = "wifi_dns",
    };
    ESP_ERROR_CHECK(esp_timer_create(&ta, &s_dns_timer));
    esp_timer_start_periodic(s_dns_timer, 60 * 1000000LL);

    dns_apply();
    ESP_LOGI(TAG, "dns override: %u.%u.%u.%u (MAIN+FALLBACK, re-apply 60 s)",
             a, b, c, d);
}

static void on_wifi_event(void *arg, esp_event_base_t base, int32_t id, void *data)
{
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_START) {
        wifi_connect_first();
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED) {
        s_associated = true;
        wifi_ap_record_t info;
        if (esp_wifi_sta_get_ap_info(&info) == ESP_OK) {
            snprintf(s_cur_ssid, sizeof(s_cur_ssid), "%s", (const char *)info.ssid);
            s_cur_rssi = info.rssi;
        }
        if (s_cur_ssid[0] != '\0' && strcmp(s_cur_ssid, s_last_ssid) != 0) {
            copy_str(s_last_ssid, sizeof(s_last_ssid), s_cur_ssid);
            last_store();
        }
        ESP_LOGI(TAG, "connected: %s (%d dBm)", s_cur_ssid, s_cur_rssi);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        wifi_event_sta_disconnected_t *d = data;
        s_connected = false;
        s_associated = false;
        s_cur_ssid[0] = '\0';
        s_cur_rssi = 0;
        s_cur_ip[0] = '\0';
        if (s_wifi_eg) {
            xEventGroupSetBits(s_wifi_eg, WIFI_EVT_DISCONN);
        }
        ESP_LOGW(TAG, "disconnected (reason %d); retry in %d ms", d ? d->reason : -1, RETRY_MS);
        esp_timer_start_once((esp_timer_handle_t)arg, RETRY_MS * 1000);
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        s_connected = true;
        /* Payload is ip_event_got_ip_t { esp_netif*, ip_info, ip_changed } —
         * casting it to a bare esp_netif_ip_info_t* would alias the netif
         * pointer as the address (top bar once showed handle bytes as IPv4).
         * Gate on the STA netif so any other interface posting the same
         * event cannot overwrite the LAN cache. */
        const ip_event_got_ip_t *ev = (const ip_event_got_ip_t *)data;
        if (ev && (!s_sta_netif || ev->esp_netif == s_sta_netif)) {
            snprintf(s_cur_ip, sizeof(s_cur_ip), IPSTR, IP2STR(&ev->ip_info.ip));
            dns_apply(); /* DHCP wrote its (possibly dead) server into MAIN */
            if (s_sntp_ready) {
                esp_netif_sntp_start(); /* fresh request now that DNS works */
            }
        }
        ESP_LOGI(TAG, "got IP %s", s_cur_ip);
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        bool do_retry = s_retry_scan;
        if (do_retry) {
            s_retry_scan = false;
            esp_timer_stop(s_scan_wd);
        }
        uint16_t num = 0;
        if (esp_wifi_scan_get_ap_num(&num) != ESP_OK || num == 0) {
            if (do_retry) {
                ESP_LOGI(TAG, "retry: scan empty; fallback connect");
                retry_connect(-1);
            }
            return;
        }
        wifi_ap_record_t results[SCAN_MAX];
        uint16_t got = SCAN_MAX;
        if (esp_wifi_scan_get_ap_records(&got, results) != ESP_OK) {
            if (do_retry) {
                retry_connect(-1);
            }
            return;
        }
        /* Fill entries first, publish the count last: readers copy under
         * s_scan_lock, so they never see a count ahead of its entries. */
        int retry_idx = -1;
        xSemaphoreTake(s_scan_lock, portMAX_DELAY);
        for (int i = 0; i < got; i++) {
            snprintf(s_scan[i].ssid, sizeof(s_scan[i].ssid), "%s", (const char *)results[i].ssid);
            s_scan[i].rssi = results[i].rssi;
            s_scan[i].known = known_find(s_scan[i].ssid) >= 0;
        }
        s_scan_n = got;
        if (do_retry) {
            retry_idx = retry_best_known();
        }
        xSemaphoreGive(s_scan_lock);
        ESP_LOGI(TAG, "scan: %d networks", s_scan_n);
        if (do_retry) {
            if (retry_idx >= 0) {
                ESP_LOGI(TAG, "retry: scan match %s", s_known[retry_idx].ssid);
            } else {
                ESP_LOGI(TAG, "retry: no known net in scan; fallback");
            }
            retry_connect(retry_idx);
        }
    }
}

static void on_scan_watchdog(void *arg)
{
    (void)arg;
    if (!s_retry_scan) {
        return; /* scan completed and already reconnected */
    }
    s_retry_scan = false;
    ESP_LOGW(TAG, "retry scan timed out; fallback connect");
    retry_connect(-1);
}

static void on_retry_timer(void *arg)
{
    (void)arg;
    if (s_associated) {
        return; /* already reconnected (net_connect raced this retry) */
    }
    if (s_known_n == 0) {
        ESP_LOGW(TAG, "no known network configured; idle");
        return;
    }
    wifi_scan_config_t sc = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = false,
    };
    if (esp_wifi_scan_start(&sc, false) == ESP_OK) {
        s_retry_scan = true;
        esp_timer_start_once(s_scan_wd, SCAN_WD_MS * 1000);
        return;
    }
    retry_connect(-1); /* scan unavailable (e.g. mid-associate): direct */
}

esp_err_t net_init(void)
{
    known_load();

    /* Seed a known network from firmware config on first boot. */
    if (CONFIG_CYBERDECK_WIFI_SSID[0] != '\0' && known_find(CONFIG_CYBERDECK_WIFI_SSID) < 0) {
        known_add_or_update(CONFIG_CYBERDECK_WIFI_SSID, CONFIG_CYBERDECK_WIFI_PASS);
    }

    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_netif_init());
    /* Default STA netif must exist BEFORE esp_wifi_init: without it the driver
     * associates but nothing runs DHCP → no IP → no GOT_IP ever (wizard then
     * times out with "connection failed" despite a real L2 connection). */
    s_sta_netif = esp_netif_create_default_wifi_sta();
    if (s_sta_netif == NULL) {
        ESP_LOGE(TAG, "wifi sta netif");
        return ESP_FAIL;
    }
    sntp_init();
    dns_init_override();
    s_wifi_eg = xEventGroupCreate();
    s_scan_lock = xSemaphoreCreateMutex();
    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&wcfg), TAG, "wifi init");

    esp_timer_create_args_t ta = {
        .callback = on_retry_timer,
        .name = "wifi_retry",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&ta, &s_retry_timer), TAG, "timer");
    esp_timer_create_args_t wa = {
        .callback = on_scan_watchdog,
        .name = "wifi_scan_wd",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&wa, &s_scan_wd), TAG, "timer");

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, s_retry_timer, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, s_retry_timer, NULL));

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
    ESP_RETURN_ON_ERROR(wifi_apply_config_default(), TAG, "config");
    ESP_RETURN_ON_ERROR(esp_wifi_start(), TAG, "start");

    /* Battery ADC (optional). */
#if CONFIG_CYBERDECK_BAT_ADC_GPIO >= 0
    adc_oneshot_unit_init_cfg_t uc = {
        .unit_id = ADC_UNIT_1,
    };
    if (adc_oneshot_new_unit(&uc, &s_adc) == ESP_OK) {
        adc_oneshot_chan_cfg_t cc = {
            .atten = ADC_ATTEN_DB_12,
            .bitwidth = ADC_BITWIDTH_DEFAULT,
        };
        if (adc_oneshot_config_channel(s_adc, CONFIG_CYBERDECK_BAT_ADC_GPIO, &cc) == ESP_OK) {
            s_adc_ok = true;
            ESP_LOGI(TAG, "battery ADC on GPIO %d", CONFIG_CYBERDECK_BAT_ADC_GPIO);
        } else {
            adc_oneshot_del_unit(s_adc);
        }
    }
#endif

    ESP_LOGI(TAG, "known networks: %d", s_known_n);
    return ESP_OK;
}

void net_scan_start(void)
{
    wifi_scan_config_t sc = {
        .ssid = NULL,
        .bssid = NULL,
        .channel = 0,
        .show_hidden = false,
    };
    esp_err_t err = esp_wifi_scan_start(&sc, false);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "scan start: %s", esp_err_to_name(err));
    }
}

int net_scan_results(const char **ssids, int *rssis, bool *known, int max)
{
    if (s_scan_lock) {
        xSemaphoreTake(s_scan_lock, portMAX_DELAY);
    }
    int n = s_scan_n < max ? s_scan_n : max;
    for (int i = 0; i < n; i++) {
        ssids[i] = s_scan[i].ssid;
        rssis[i] = s_scan[i].rssi;
        known[i] = s_scan[i].known;
    }
    if (s_scan_lock) {
        xSemaphoreGive(s_scan_lock);
    }
    return n;
}

const char *net_current_ssid(void)
{
    return s_connected ? s_cur_ssid : "";
}

int net_current_rssi(void)
{
    if (!s_connected) {
        return INT_MIN;
    }
    wifi_ap_record_t info;
    if (esp_wifi_sta_get_ap_info(&info) == ESP_OK) {
        s_cur_rssi = info.rssi;
    }
    return s_cur_rssi;
}

void net_current_ip(char *buf, int len)
{
    if (len <= 0) {
        return;
    }
    snprintf(buf, (size_t)len, "%s", s_cur_ip);
}

esp_err_t net_connect(const char *ssid, const char *pass)
{
    s_retry_scan = false; /* user pick wins over a pending retry scan */
    known_add_or_update(ssid, pass);
    wifi_config_t wc = {0};
    snprintf((char *)wc.sta.ssid, sizeof(wc.sta.ssid), "%s", ssid);
    const char *pw = pass ? pass : "";
    if (*pw == '\0') {
        int i = known_find(ssid);
        if (i >= 0) {
            pw = s_known[i].pw;
        }
    }
    copy_str((char *)wc.sta.password, sizeof(wc.sta.password), pw);
    if (s_associated) {
        /* esp_wifi_connect() while associated stalls the state machine on this
         * target (driver logs "disconnect before connecting" then goes silent):
         * disconnect explicitly and wait for the event before reconnecting. */
        xEventGroupClearBits(s_wifi_eg, WIFI_EVT_DISCONN);
        esp_wifi_disconnect();
        EventBits_t bits = xEventGroupWaitBits(s_wifi_eg, WIFI_EVT_DISCONN,
                                               pdTRUE, pdFALSE, pdMS_TO_TICKS(2000));
        if (!(bits & WIFI_EVT_DISCONN)) {
            ESP_LOGW(TAG, "disconnect did not settle in 2 s; reconnecting anyway");
        }
    }
    esp_err_t err = esp_wifi_set_config(WIFI_IF_STA, &wc);
    if (err == ESP_OK) {
        err = esp_wifi_connect();
    }
    ESP_LOGI(TAG, "connect %s: %s", ssid, esp_err_to_name(err));
    return err;
}

int net_battery_mv(void)
{
    if (!s_adc_ok) {
        return -1;
    }
    int raw = 0;
    if (adc_oneshot_read(s_adc, CONFIG_CYBERDECK_BAT_ADC_GPIO, &raw) != ESP_OK) {
        return -1;
    }
    /* 12-bit, no calibration (TODO: cal + divider factor once BAT_ADC is known). */
    return raw * 3300 / 4095;
}