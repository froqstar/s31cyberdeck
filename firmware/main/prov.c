/* First-boot provisioning store — see prov.h. NVS namespace "prov":
 * keys "name" (str), "pw" (str), "paired" (u8). */

#include <string.h>

#include "esp_log.h"
#include "nvs_flash.h"

#include "prov.h"

static const char *TAG = "prov";
#define PROV_NS "prov"

static char s_name[PROV_NAME_MAX + 1];
static char s_pw[PROV_PW_MAX + 1];
static bool s_paired = false;

static void copy(char *dst, size_t cap, const char *src)
{
    size_t n = strlen(src);
    if (n >= cap) {
        n = cap - 1;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

void prov_init(void)
{
    s_name[0] = '\0';
    s_pw[0] = '\0';
    s_paired = false;

    nvs_handle_t h;
    if (nvs_open(PROV_NS, NVS_READONLY, &h) != ESP_OK) {
        return; /* first boot: nothing stored */
    }
    size_t n = sizeof(s_name);
    if (nvs_get_str(h, "name", s_name, &n) != ESP_OK) {
        s_name[0] = '\0';
    }
    n = sizeof(s_pw);
    if (nvs_get_str(h, "pw", s_pw, &n) != ESP_OK) {
        s_pw[0] = '\0';
    }
    uint8_t p = 0;
    if (nvs_get_u8(h, "paired", &p) == ESP_OK) {
        s_paired = p != 0;
    }
    nvs_close(h);
    ESP_LOGI(TAG, "restored: name='%s' pw=%s paired=%d", s_name,
             s_pw[0] ? "set" : "unset", (int)s_paired);
}

bool prov_complete(void)
{
    return s_name[0] != '\0' && s_pw[0] != '\0' && s_paired;
}

bool prov_has_identity(void)
{
    return s_name[0] != '\0' && s_pw[0] != '\0';
}

const char *prov_device_name(void)
{
    return s_name;
}

const char *prov_password(void)
{
    return s_pw;
}

void prov_set_device_name(const char *name)
{
    copy(s_name, sizeof(s_name), name ? name : "");
    nvs_handle_t h;
    if (nvs_open(PROV_NS, NVS_READWRITE, &h) == ESP_OK) {
        esp_err_t e = nvs_set_str(h, "name", s_name);
        if (e == ESP_OK) {
            e = nvs_commit(h);
        }
        nvs_close(h);
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "name not persisted: %s", esp_err_to_name(e));
        }
    }
}

void prov_set_password(const char *pw)
{
    copy(s_pw, sizeof(s_pw), pw ? pw : "");
    nvs_handle_t h;
    if (nvs_open(PROV_NS, NVS_READWRITE, &h) == ESP_OK) {
        esp_err_t e = nvs_set_str(h, "pw", s_pw);
        if (e == ESP_OK) {
            e = nvs_commit(h);
        }
        nvs_close(h);
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "password not persisted: %s", esp_err_to_name(e));
        }
    }
}

void prov_set_paired(void)
{
    s_paired = true;
    nvs_handle_t h;
    if (nvs_open(PROV_NS, NVS_READWRITE, &h) == ESP_OK) {
        esp_err_t e = nvs_set_u8(h, "paired", 1);
        if (e == ESP_OK) {
            e = nvs_commit(h);
        }
        nvs_close(h);
        if (e != ESP_OK) {
            ESP_LOGE(TAG, "paired flag not persisted: %s", esp_err_to_name(e));
        }
    }
}