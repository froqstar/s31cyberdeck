#!/bin/sh
# Re-apply local patches to managed_components after a refetch
# (rm -rf managed_components && idf.py reconfigure wipes them — gitignored).
# Run from firmware/: sh tools/patch_managed_components.sh
set -eu

COMP=managed_components/david-cermak__libssh/port/idf_compat.h
[ -f "$COMP" ] || { echo "missing $COMP — run idf.py reconfigure first" >&2; exit 1; }

# libssh aliases NI_NUMERICHOST to lwIP's AI_NUMERICHOST (0x04); espressif's
# sock_utils getnameinfo() only accepts the POSIX value 0x1 and returns
# EAI_BADFLAGS otherwise → every ssh_connect() dies with
# "getnameinfo failed: Success" before any TCP. Force 0x1.
if grep -q "#define NI_NUMERICHOST AI_NUMERICHOST" "$COMP"; then
    sed -i 's/#define NI_NUMERICHOST AI_NUMERICHOST/#define NI_NUMERICHOST 0x1/' "$COMP"
    echo "patched $COMP"
else
    echo "$COMP already patched (or pattern changed)"
fi

# --- microlink config HTTPD: empty password => auth off (cyberdeck) --------
# Upstream generates a random password on first start (serial-log only) and
# requires Basic auth on every request. The server answers only on the
# deck's own tailnet (VPN) address (ML_CONFIG_HTTPD_ALLOW_LAN off) + Host
# IP-literal check, so tailnet membership is the trust boundary. Patch:
# http_pw_init() stops generating (empty ML_CONFIG_HTTPD_PASSWORD = auth
# off, log once); http_guard_ct() skips the 401 when no password is set.
COMP=managed_components/camm2325__microlink/src/ml_config_httpd.c
[ -f "$COMP" ] || { echo "missing $COMP — run idf.py reconfigure first" >&2; exit 1; }

if grep -q "CYBERDECK PATCH" "$COMP"; then
    echo "$COMP already patched (or pattern changed)"
else
    python3 - "$COMP" <<'PATCH'
import sys

path = sys.argv[1]
src = open(path).read()

old_init = '''static void http_pw_init(void) {
#ifdef CONFIG_ML_CONFIG_HTTPD_PASSWORD
    const char *cfg = CONFIG_ML_CONFIG_HTTPD_PASSWORD;
#else
    const char *cfg = "";
#endif
    if (cfg[0] != '\\0') {
        strlcpy(s_http_pw, cfg, sizeof(s_http_pw));
        return;
    }
    nvs_handle_t h;
    size_t len = sizeof(s_http_pw);
    if (nvs_open(NVS_NAMESPACE, NVS_READWRITE, &h) == ESP_OK) {
        if (nvs_get_str(h, HTTP_PW_KEY, s_http_pw, &len) != ESP_OK || s_http_pw[0] == '\\0') {
            static const char alphabet[] = "abcdefghjkmnpqrstuvwxyzACDEFGHJKLMNPQRTUVWXY34679";
            for (int i = 0; i < 16; i++) {
                s_http_pw[i] = alphabet[esp_random() % (sizeof(alphabet) - 1)];
            }
            s_http_pw[16] = '\\0';
            nvs_set_str(h, HTTP_PW_KEY, s_http_pw);
            nvs_commit(h);
            ESP_LOGW(TAG, "Config UI password generated (user 'admin'): %s", s_http_pw);
        }
        nvs_close(h);
    }
    if (s_http_pw[0] == '\\0') {
        /* NVS unavailable: fail closed with an unguessable password. */
        for (int i = 0; i < 32; i++) s_http_pw[i] = 'a' + (esp_random() % 26);
        s_http_pw[32] = '\\0';
        ESP_LOGE(TAG, "Config UI: could not store a password; UI is locked");
    }
}'''

new_init = '''static void http_pw_init(void) {
    /* CYBERDECK PATCH: empty ML_CONFIG_HTTPD_PASSWORD => auth OFF.
     * The server only answers on the deck's own tailnet (VPN) address
     * (local_addr_allowed, ALLOW_LAN off) + Host-header IP-literal check,
     * so tailnet membership is the trust boundary — same call as SSH
     * host-key verification being off. No password is generated or stored;
     * setting ML_CONFIG_HTTPD_PASSWORD re-enables Basic auth. */
#ifdef CONFIG_ML_CONFIG_HTTPD_PASSWORD
    const char *cfg = CONFIG_ML_CONFIG_HTTPD_PASSWORD;
#else
    const char *cfg = "";
#endif
    if (cfg[0] != '\\0') {
        strlcpy(s_http_pw, cfg, sizeof(s_http_pw));
    } else {
        s_http_pw[0] = '\\0';
        ESP_LOGW(TAG, "Config UI: no password set — auth off (tailnet-only)");
    }
}'''

old_guard = "    if (!basic_auth_ok(req)) {"
new_guard = ("    /* CYBERDECK PATCH: empty password => auth off (see http_pw_init). */\n"
             "    if (s_http_pw[0] != '\\0' && !basic_auth_ok(req)) {")

for old, new in ((old_init, new_init), (old_guard, new_guard)):
    if src.count(old) != 1:
        sys.exit("CYBERDECK patch: pattern not found exactly once (%d matches) — upstream changed?" % src.count(old))
    src = src.replace(old, new)

open(path, "w").write(src)
print("patched %s" % path)
PATCH
fi