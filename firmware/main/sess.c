/* Persistent tab session log — see sess.h for the rationale. NVS blob,
 * namespace "sesskn", key "tabs"; written on every tab open/close/font
 * change (event-frequency, ~1 KB blob — same pattern as display.c's
 * backlight and net.c's known-networks stores). */

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "nvs_flash.h"

#include "sess.h"

#define SESS_NS "sesskn"
#define SESS_KEY "tabs"

typedef struct {
    uint8_t n;
    sess_ent_t ent[SESS_MAX];
} sess_blob_t;

static sess_blob_t s_blob;

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open(SESS_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_blob(h, SESS_KEY, &s_blob, sizeof(s_blob));
        nvs_commit(h);
        nvs_close(h);
    }
}

void sess_init(void)
{
    s_blob.n = 0;
    nvs_handle_t h;
    if (nvs_open(SESS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(s_blob);
        if (nvs_get_blob(h, SESS_KEY, &s_blob, &len) == ESP_OK &&
            s_blob.n <= SESS_MAX) {
            ESP_LOGI("sess", "%d saved tab(s) to restore", s_blob.n);
        } else {
            s_blob.n = 0;
        }
        nvs_close(h);
    }
}

int sess_count(void)
{
    return s_blob.n;
}

bool sess_get(int idx, sess_ent_t *out)
{
    if (idx < 0 || idx >= s_blob.n) {
        return false;
    }
    *out = s_blob.ent[idx];
    return true;
}

void sess_add(const char *host, const char *sess, bool tmux, uint8_t font_px)
{
    for (int i = 0; i < s_blob.n; i++) {
        if (strcmp(s_blob.ent[i].host, host) == 0 &&
            strcmp(s_blob.ent[i].sess, sess) == 0) {
            return; /* already logged */
        }
    }
    if (s_blob.n >= SESS_MAX) {
        return;
    }
    sess_ent_t *e = &s_blob.ent[s_blob.n];
    snprintf(e->host, sizeof(e->host), "%s", host);
    snprintf(e->sess, sizeof(e->sess), "%s", sess);
    e->tmux = tmux ? 1 : 0;
    e->font_px = font_px;
    s_blob.n++;
    save();
}

void sess_remove(const char *host, const char *sess)
{
    for (int i = 0; i < s_blob.n; i++) {
        if (strcmp(s_blob.ent[i].host, host) == 0 &&
            strcmp(s_blob.ent[i].sess, sess) == 0) {
            memmove(&s_blob.ent[i], &s_blob.ent[i + 1],
                    (s_blob.n - i - 1) * sizeof(sess_ent_t));
            s_blob.n--;
            save();
            return;
        }
    }
}

void sess_set_font(const char *host, const char *sess, uint8_t font_px)
{
    for (int i = 0; i < s_blob.n; i++) {
        if (strcmp(s_blob.ent[i].host, host) == 0 &&
            strcmp(s_blob.ent[i].sess, sess) == 0) {
            if (s_blob.ent[i].font_px != font_px) {
                s_blob.ent[i].font_px = font_px;
                save();
            }
            return;
        }
    }
}