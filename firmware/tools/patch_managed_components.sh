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

if grep -q "CYBERDECK PATCH: empty ML_CONFIG" "$COMP"; then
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

# --- microlink: liveness-transition peer_cb + /api/peers online flag --------
# peer_cb only fired from add_peer(), so peers that came online after the
# netmap snapshot never entered the app's online-filtered host list.
# patch_peer() now notifies on Online changes; /api/peers exposes the flag.
WG=managed_components/camm2325__microlink/src/ml_wg_mgr.c
HTTPD=managed_components/camm2325__microlink/src/ml_config_httpd.c

if grep -q "CYBERDECK PATCH: notify on liveness" "$WG"; then
    echo "$WG already patched"
else
    python3 - "$WG" <<'PATCH'
import sys
path = sys.argv[1]
src = open(path).read()

def apply(src, old, new, label):
    # files are CRLF; patterns here are LF — try both
    for o, n in ((old, new), (old.replace("\n", "\r\n"), new.replace("\n", "\r\n"))):
        if src.count(o) == 1:
            return src.replace(o, n)
    sys.exit("%s: pattern not found exactly once" % label)

# Hunk 1: patch_peer() handles PeersChangedPatch liveness but never notified.
old = '''    if (update->online_valid) {
        p->online = update->online;
    }
    ESP_LOGD(TAG, "Peer patched:'''
new = '''    /* CYBERDECK PATCH: notify on liveness transitions. peer_cb used to fire
     * only from add_peer(), so a peer that came online after the full netmap
     * snapshot never reached the app's host list (it sits in the peer table,
     * but online-filtered rebuilds never re-ran). */
    bool was_online = p->online;
    if (update->online_valid) {
        p->online = update->online;
    }
    if (update->online_valid && p->online != was_online && ml->peer_cb) {
        microlink_peer_info_t info = {
            .vpn_ip = p->vpn_ip,
            .online = p->online,
            .direct_path = p->has_direct_path,
        };
        strncpy(info.hostname, p->hostname, sizeof(info.hostname) - 1);
        memcpy(info.public_key, p->public_key, 32);
        ml->peer_cb(ml, &info, ml->peer_cb_data);
    }
    ESP_LOGD(TAG, "Peer patched:'''
src = apply(src, old, new, "liveness patch")

# Hunk 2: add_peer()'s fast path (NVS-preloaded peers) updates e->online and
# returns before the function-end peer_cb — same staleness, boot-time flavor.
old2 = "            if (update->online_valid) e->online = update->online;\n"
new2 = '''            if (update->online_valid) {
                /* CYBERDECK PATCH: notify on liveness transitions. The fast
                 * path returns before add_peer()'s peer_cb, so without this a
                 * peer preloaded from the NVS cache (stale online flag) whose
                 * snapshot says Online:true never triggers the app's
                 * online-filtered host-list rebuild. */
                bool was_online = e->online;
                e->online = update->online;
                if (e->online != was_online && ml->peer_cb) {
                    microlink_peer_info_t info = {
                        .vpn_ip = e->vpn_ip,
                        .online = e->online,
                        .direct_path = e->has_direct_path,
                    };
                    strncpy(info.hostname, e->hostname, sizeof(info.hostname) - 1);
                    memcpy(info.public_key, e->public_key, 32);
                    ml->peer_cb(ml, &info, ml->peer_cb_data);
                }
            }
'''
src = apply(src, old2, new2, "fast-path liveness patch")

open(path, "w").write(src)
print("patched %s" % path)
PATCH
fi

if grep -q "CYBERDECK PATCH: expose the liveness" "$HTTPD"; then
    echo "$HTTPD already patched"
else
    python3 - "$HTTPD" <<'PATCH'
import sys
path = sys.argv[1]
src = open(path).read()
old = '''            cJSON_AddBoolToObject(peer, "direct", info.direct_path);
            cJSON_AddBoolToObject(peer, "allowed",'''
new = '''            cJSON_AddBoolToObject(peer, "direct", info.direct_path);
            /* CYBERDECK PATCH: expose the liveness flag the host-list filter uses. */
            cJSON_AddBoolToObject(peer, "online", info.online);
            cJSON_AddBoolToObject(peer, "allowed",'''
for o, n in ((old, new), (old.replace("\n", "\r\n"), new.replace("\n", "\r\n"))):
    if src.count(o) == 1:
        src = src.replace(o, n)
        break
else:
    sys.exit("online-field patch: pattern not found exactly once")
open(path, "w").write(src)
print("patched %s" % path)
PATCH
fi