/* Host stubs for the headless UI sim (sim_native): display lock, kbd, net,
 * prov store and MicroLink. The real firmware modules (prov.c, net.c, ml.c)
 * are replaced by these so ui.c compiles and renders on the dev PC. */
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "display.h"
#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "kbd.h"
#include "ml.h"
#include "net.h"
#include "prov.h"
#include "sshkey.h"

/* ---- display.h ----
 * Real mutex, mirroring esp_lvgl_adapter: the render loop (main thread in
 * the sim, adapter task on the device) holds it while LVGL runs, ui_task
 * holds it around mutations. Without serialization the ui task can delete
 * objects mid-render (segfault). */
#include <pthread.h>
static pthread_mutex_t g_lvgl_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_once_t g_lvgl_once = PTHREAD_ONCE_INIT;
/* Recursive: ui_init holds the lock around ui_lock_show(), which takes it
 * again — the device adapter lock is recursive too. */
static void g_lvgl_lock_init(void)
{
    pthread_mutexattr_t a;
    pthread_mutexattr_init(&a);
    pthread_mutexattr_settype(&a, PTHREAD_MUTEX_RECURSIVE);
    pthread_mutex_init(&g_lvgl_lock, &a);
    pthread_mutexattr_destroy(&a);
}
bool lvgl_display_lock(int timeout_ms)
{
    (void)timeout_ms;
    pthread_once(&g_lvgl_once, g_lvgl_lock_init);
    return pthread_mutex_lock(&g_lvgl_lock) == 0;
}
void lvgl_display_unlock(void) { pthread_mutex_unlock(&g_lvgl_lock); }

esp_err_t display_init(void) { return ESP_OK; }

/* ---- backlight brightness (display.h) ---- */
static int g_bl_pct = 40;
int display_brightness_pct(void) { return g_bl_pct; }
void display_set_brightness_pct(int pct)
{
    if (pct < 10) {
        pct = 10;
    }
    if (pct > 100) {
        pct = 100;
    }
    g_bl_pct = pct;
}
void display_step_brightness(int dir) { display_set_brightness_pct(g_bl_pct + dir * 10); }

/* ---- kbd.h ---- */
void kbd_start(void) {}
void kbd_set_overlay_mode(bool overlay) { (void)overlay; }
static kbd_term_cb_t g_term_cb;
void kbd_set_term_cb(kbd_term_cb_t cb) { g_term_cb = cb; }
void kbd_set_scroll_cb(kbd_scroll_cb_t cb) { (void)cb; }
void kbd_set_shortcut_cb(kbd_shortcut_cb_t cb) { (void)cb; }
QueueHandle_t kbd_key_queue(void)
{
    static QueueHandle_t q = NULL;
    if (!q) {
        q = xQueueCreate(16, sizeof(uint32_t));
    }
    return q;
}

kbd_term_cb_t uistub_get_term_cb(void) { return g_term_cb; }

/* ---- net.h ---- */
static bool g_wifi_up = false;
void uistub_set_wifi(bool up) { g_wifi_up = up; }

esp_err_t net_init(void) { return ESP_OK; }
void net_scan_start(void) {}
int net_scan_results(const char **ssids, int *rssis, bool *known, int max)
{
    (void)ssids; (void)rssis; (void)known; (void)max;
    return 0; /* no networks found — the picker shows the empty state */
}
const char *net_current_ssid(void) { return g_wifi_up ? "sim-wifi" : ""; }
int net_current_rssi(void) { return g_wifi_up ? -42 : INT_MIN; }
void net_current_ip(char *buf, int len)
{
    if (len > 0) {
        snprintf(buf, (size_t)len, "%s", g_wifi_up ? "192.168.4.11" : "");
    }
}
esp_err_t net_connect(const char *ssid, const char *pass)
{
    (void)ssid; (void)pass;
    return ESP_OK;
}
void net_forget(int known_idx) { (void)known_idx; }
int net_known_count(void) { return 1; }
esp_err_t net_known_get(int idx, char *ssid, int slen, char *pw, int plen)
{
    if (idx != 0) {
        return ESP_ERR_NOT_FOUND;
    }
    snprintf(ssid, (size_t)slen, "%s", "sim-wifi");
    snprintf(pw, (size_t)plen, "%s", "hunter2");
    return ESP_OK;
}
int net_battery_mv(void) { return 3950; }

/* ---- prov.h (NVS store stub) ---- */
static char g_prov_name[PROV_NAME_MAX + 1] = "";
static char g_prov_pw[PROV_PW_MAX + 1] = "";
static bool g_prov_paired = false;

void uistub_set_prov(const char *name, const char *pw, bool paired)
{
    snprintf(g_prov_name, sizeof(g_prov_name), "%s", name ? name : "");
    snprintf(g_prov_pw, sizeof(g_prov_pw), "%s", pw ? pw : "");
    g_prov_paired = paired;
}

void prov_init(void) {}
bool prov_complete(void)
{
    return g_prov_name[0] != '\0' && g_prov_pw[0] != '\0' && g_prov_paired;
}
bool prov_has_identity(void)
{
    return g_prov_name[0] != '\0' && g_prov_pw[0] != '\0';
}
const char *prov_device_name(void) { return g_prov_name; }
const char *prov_password(void) { return g_prov_pw; }
void prov_set_device_name(const char *n)
{
    snprintf(g_prov_name, sizeof(g_prov_name), "%s", n ? n : "");
}
void prov_set_password(const char *p)
{
    snprintf(g_prov_pw, sizeof(g_prov_pw), "%s", p ? p : "");
}
void prov_set_paired(void) { g_prov_paired = true; }

/* ---- ml.h (MicroLink stub) ---- */
static bool g_pair = true;
static bool g_ml_connected = false;
void uistub_set_pairing(bool on) { g_pair = on; }
void uistub_set_ml_connected(bool on) { g_ml_connected = on; }

void ml_init(void) {}
bool ml_connected(void) { return g_ml_connected; }
uint32_t ml_vpn_ip(void) { return g_ml_connected ? 0x6400002Au : 0; } /* 100.0.0.42 */
bool ml_pairing_url(char *buf, size_t len)
{
    /* Shape of a real Tailscale interactive-login URL. */
    static const char URL[] =
        "https://login.tailscale.com/s/9kQ2mR7xT4vBnJ5dF8hW3pL6cY1gZ0aS";
    if (!g_pair) {
        return false;
    }
    snprintf(buf, len, "%s", URL);
    return true;
}

/* ---- sshkey.h (on-device SSH identity shim) ----
 * The sim links real libssh, so import the test key from SIM_KEY_PATH (or
 * generate an ephemeral ed25519 key). That lets cyberdeck_sim run a real
 * in-memory pubkey auth against local sshd, mirroring the firmware path. */
static ssh_key s_sim_key = NULL;
static bool s_sim_loaded = false;

esp_err_t sshkey_load(void)
{
    if (s_sim_loaded) {
        return ESP_OK;
    }
    if (ssh_pki_import_privkey_file(SIM_KEY_PATH, NULL, NULL, NULL, &s_sim_key)
        != SSH_OK || s_sim_key == NULL) {
        s_sim_key = NULL;
        if (ssh_pki_generate_key(SSH_KEYTYPE_ED25519, NULL, &s_sim_key) != SSH_OK
            || s_sim_key == NULL) {
            return ESP_FAIL;
        }
    }
    s_sim_loaded = true;
    return ESP_OK;
}

bool sshkey_ready(void) { return s_sim_loaded; }

ssh_key sshkey_privkey(void) { return s_sim_key; }

int sshkey_authorized_keys_line(char *buf, int len)
{
    if (len <= 0 || !s_sim_loaded || s_sim_key == NULL) {
        return 0;
    }
    ssh_key pub = NULL;
    if (ssh_pki_export_privkey_to_pubkey(s_sim_key, &pub) != SSH_OK || pub == NULL) {
        return 0;
    }
    char *b64 = NULL;
    int n = 0;
    if (ssh_pki_export_pubkey_base64(pub, &b64) == SSH_OK && b64 != NULL) {
        n = snprintf(buf, (size_t)len, "ssh-ed25519 %s deck@cyberdeck", b64);
        if (n >= len) {
            n = 0;
        }
        free(b64);
    }
    ssh_key_free(pub);
    return n;
}
/* ---- sess.h + ml_hosts_changed: session restore ----
 * RAM-backed tab log (no NVS in the sim) + a manually-triggered
 * host-list-changed flag, so the headless harness can exercise the
 * restore path: sess_add(...) then uistub_mark_hosts_changed(). */
#include "sess.h"

static sess_ent_t s_sess[SESS_MAX];
static int s_sess_n;
static bool s_hosts_changed;

void uistub_mark_hosts_changed(void) { s_hosts_changed = true; }
bool ml_hosts_changed(void)
{
    bool v = s_hosts_changed;
    s_hosts_changed = false;
    return v;
}

void sess_init(void) { s_sess_n = 0; }
int sess_count(void) { return s_sess_n; }
bool sess_get(int idx, sess_ent_t *out)
{
    if (idx < 0 || idx >= s_sess_n) {
        return false;
    }
    *out = s_sess[idx];
    return true;
}
void sess_add(const char *host, const char *sess, bool tmux, uint8_t font_px)
{
    for (int i = 0; i < s_sess_n; i++) {
        if (strcmp(s_sess[i].host, host) == 0 &&
            strcmp(s_sess[i].sess, sess) == 0) {
            return;
        }
    }
    if (s_sess_n >= SESS_MAX) {
        return;
    }
    snprintf(s_sess[s_sess_n].host, sizeof(s_sess[s_sess_n].host), "%s", host);
    snprintf(s_sess[s_sess_n].sess, sizeof(s_sess[s_sess_n].sess), "%s", sess);
    s_sess[s_sess_n].tmux = tmux ? 1 : 0;
    s_sess[s_sess_n].font_px = font_px;
    s_sess_n++;
}
void sess_remove(const char *host, const char *sess)
{
    for (int i = 0; i < s_sess_n; i++) {
        if (strcmp(s_sess[i].host, host) == 0 &&
            strcmp(s_sess[i].sess, sess) == 0) {
            memmove(&s_sess[i], &s_sess[i + 1],
                    (s_sess_n - i - 1) * sizeof(sess_ent_t));
            s_sess_n--;
            return;
        }
    }
}
void sess_set_font(const char *host, const char *sess, uint8_t font_px)
{
    for (int i = 0; i < s_sess_n; i++) {
        if (strcmp(s_sess[i].host, host) == 0 &&
            strcmp(s_sess[i].sess, sess) == 0) {
            s_sess[i].font_px = font_px;
            return;
        }
    }
}
