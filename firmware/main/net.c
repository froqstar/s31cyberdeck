/* WiFi STA + known-network store (NVS) + battery ADC.
 *
 * ESP32-S31 WiFi is NATIVE in IDF 6.1 (soc_caps: SOC_WIFI_SUPPORTED=y; the
 * project README's "ESP-Hosted RCP on hart 0" note is inaccurate — verified
 * against the set-target sdkconfig of this IDF). Standard esp_wifi API.
 */

#include <limits.h>
#include <string.h>

#include "esp_adc/adc_oneshot.h"
#include "esp_check.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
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

static bool s_connected = false;
static bool s_associated = false; /* L2 association (may precede GOT_IP) */
static EventGroupHandle_t s_wifi_eg;
#define WIFI_EVT_DISCONN BIT0
static char s_cur_ssid[SSID_MAX + 1] = "";
static char s_cur_ip[16] = ""; /* LAN IPv4, cached on GOT_IP */
static int s_cur_rssi = 0;

static adc_oneshot_unit_handle_t s_adc;
static bool s_adc_ok = false;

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
    memmove(&s_known[idx], &s_known[idx + 1], (s_known_n - idx - 1) * sizeof(known_t));
    s_known_n--;
    known_store();
}

/* ---------- WiFi ---------- */

static esp_err_t wifi_apply_config(void)
{
    wifi_config_t wc = {0};
    const char *ssid = "", *pw = "";
    if (s_known_n > 0) {
        ssid = s_known[0].ssid;
        pw = s_known[0].pw;
    }
    copy_str((char *)wc.sta.ssid, sizeof(wc.sta.ssid), ssid);
    copy_str((char *)wc.sta.password, sizeof(wc.sta.password), pw);
    return esp_wifi_set_config(WIFI_IF_STA, &wc);
}

static void wifi_connect_first(void)
{
    if (s_known_n == 0 && CONFIG_CYBERDECK_WIFI_SSID[0] == '\0') {
        ESP_LOGW(TAG, "no known network configured; idle");
        return;
    }
    esp_err_t err = esp_wifi_connect();
    ESP_LOGI(TAG, "connect (first known): %s", esp_err_to_name(err));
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
        const esp_netif_ip_info_t *ii = (const esp_netif_ip_info_t *)data;
        if (ii) {
            snprintf(s_cur_ip, sizeof(s_cur_ip), IPSTR, IP2STR(&ii->ip));
        }
        ESP_LOGI(TAG, "got IP %s", s_cur_ip);
        esp_netif_t *d = esp_netif_get_default_netif();
        if (d) {
            esp_netif_ip_info_t di;
            if (esp_netif_get_ip_info(d, &di) == ESP_OK && di.ip.addr != 0) {
                ESP_LOGI(TAG, "  default netif %s " IPSTR,
                         esp_netif_get_ifkey(d), IP2STR(&di.ip));
            }
        }
    } else if (base == WIFI_EVENT && id == WIFI_EVENT_SCAN_DONE) {
        uint16_t num = 0;
        if (esp_wifi_scan_get_ap_num(&num) != ESP_OK || num == 0) {
            return;
        }
        wifi_ap_record_t results[SCAN_MAX];
        uint16_t got = SCAN_MAX;
        if (esp_wifi_scan_get_ap_records(&got, results) != ESP_OK) {
            return;
        }
        /* Fill entries first, publish the count last: readers copy under
         * s_scan_lock, so they never see a count ahead of its entries. */
        xSemaphoreTake(s_scan_lock, portMAX_DELAY);
        for (int i = 0; i < got; i++) {
            snprintf(s_scan[i].ssid, sizeof(s_scan[i].ssid), "%s", (const char *)results[i].ssid);
            s_scan[i].rssi = results[i].rssi;
            s_scan[i].known = known_find(s_scan[i].ssid) >= 0;
        }
        s_scan_n = got;
        xSemaphoreGive(s_scan_lock);
        ESP_LOGI(TAG, "scan: %d networks", s_scan_n);
    }
}

static void on_retry_timer(void *arg)
{
    (void)arg;
    if (s_associated) {
        return; /* already reconnected (net_connect raced this retry) */
    }
    esp_err_t e = wifi_apply_config();
    if (e == ESP_OK) {
        e = esp_wifi_connect();
    }
    if (e != ESP_OK) {
        ESP_LOGW(TAG, "retry connect failed: %s", esp_err_to_name(e));
    }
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
    if (esp_netif_create_default_wifi_sta() == NULL) {
        ESP_LOGE(TAG, "wifi sta netif");
        return ESP_FAIL;
    }
    s_wifi_eg = xEventGroupCreate();
    s_scan_lock = xSemaphoreCreateMutex();
    wifi_init_config_t wcfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_RETURN_ON_ERROR(esp_wifi_init(&wcfg), TAG, "wifi init");

    static esp_timer_handle_t retry_timer;
    esp_timer_create_args_t ta = {
        .callback = on_retry_timer,
        .name = "wifi_retry",
    };
    ESP_RETURN_ON_ERROR(esp_timer_create(&ta, &retry_timer), TAG, "timer");

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, retry_timer, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, ESP_EVENT_ANY_ID, on_wifi_event, retry_timer, NULL));

    ESP_RETURN_ON_ERROR(esp_wifi_set_mode(WIFI_MODE_STA), TAG, "mode");
    ESP_RETURN_ON_ERROR(wifi_apply_config(), TAG, "config");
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