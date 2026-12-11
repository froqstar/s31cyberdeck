/* On-device SSH identity implementation. See sshkey.h. */

#include "sshkey.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_log.h"
#include "nvs_flash.h"
#include "nvs.h"

#include "prov.h"

static const char *TAG = "sshkey";

#define NVS_NS   "sshkey"
#define NVS_PRIV "priv"

static ssh_key s_priv = NULL;
static bool s_ready;

esp_err_t sshkey_load(void)
{
    if (s_ready) {
        return ESP_OK;
    }

    /* libssh explicit init (no auto-init constructor on the device build);
     * refcounted — sshm_init() may have called it already. Without it the
     * randomness source fails and keygen cannot run. */
    if (ssh_init() != SSH_OK) {
        ESP_LOGE(TAG, "ssh_init failed");
        return ESP_FAIL;
    }

    nvs_handle_t h;
    esp_err_t err = nvs_open(NVS_NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open: %s", esp_err_to_name(err));
        return err;
    }

    /* Existing key? Import it. */
    char *b64 = (char *)malloc(1024);
    if (b64 != NULL) {
        size_t n = 1024;
        if (nvs_get_str(h, NVS_PRIV, b64, &n) == ESP_OK &&
            ssh_pki_import_privkey_base64(b64, NULL, NULL, NULL, &s_priv) == SSH_OK) {
            free(b64);
            s_ready = true;
            nvs_close(h);
            ESP_LOGI(TAG, "loaded device key from NVS");
            return ESP_OK;
        }
        free(b64);
    }
    s_priv = NULL;

    /* Generate a fresh ed25519 keypair on-device. */
    if (ssh_pki_generate_key(SSH_KEYTYPE_ED25519, NULL, &s_priv) != SSH_OK || s_priv == NULL) {
        ESP_LOGE(TAG, "ed25519 keygen failed");
        s_priv = NULL;
        nvs_close(h);
        return ESP_FAIL;
    }

    /* Persist the private key (base64). It never leaves the deck. */
    char *out = NULL;
    if (ssh_pki_export_privkey_base64(s_priv, NULL, NULL, NULL, &out) != SSH_OK || out == NULL) {
        ESP_LOGE(TAG, "privkey export failed");
        ssh_key_free(s_priv);
        s_priv = NULL;
        nvs_close(h);
        return ESP_FAIL;
    }
    err = nvs_set_str(h, NVS_PRIV, out);
    free(out);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "nvs write: %s", esp_err_to_name(err));
        ssh_key_free(s_priv);
        s_priv = NULL;
        return err;
    }

    s_ready = true;
    ESP_LOGI(TAG, "generated ed25519 device key");
    return ESP_OK;
}

bool sshkey_ready(void)
{
    return s_ready;
}

ssh_key sshkey_privkey(void)
{
    return s_priv;
}

int sshkey_authorized_keys_line(char *buf, int buf_len)
{
    if (buf == NULL || buf_len <= 0 || !s_ready || s_priv == NULL) {
        return 0;
    }

    ssh_key pub = NULL;
    if (ssh_pki_export_privkey_to_pubkey(s_priv, &pub) != SSH_OK || pub == NULL) {
        return 0;
    }

    char *b64 = NULL;
    if (ssh_pki_export_pubkey_base64(pub, &b64) != SSH_OK || b64 == NULL) {
        ssh_key_free(pub);
        return 0;
    }

    const char *dev = prov_device_name();
    int n = snprintf(buf, (size_t)buf_len, "ssh-ed25519 %s deck@%s", b64,
                     (dev != NULL && dev[0] != '\0') ? dev : "deck");
    free(b64);
    ssh_key_free(pub);

    return (n > 0 && n < buf_len) ? n : 0;
}
