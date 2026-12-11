# SSH Key Provisioning + Tailnet Host Auto-Discovery — Implementation Plan

> **For Hermes:** implement task-by-task via the `subagent-driven-development` skill (fresh subagent per task, spec-compliance review then code-quality review). This is firmware for the S31 cyberdeck; runtime behaviour is **hardware-blocked** (no serial device attached), so verification is `sim_native` headless renders + `idf.py build`, with on-target steps marked ⚠ HW.

**Goal:** Replace the compile-time hardcoded SSH hosts with a runtime host list auto-discovered from the Tailscale/MicroLink peer table, and provision a per-device SSH identity (ed25519 key generated on the deck, private key never leaves it, public key shown on-screen + QR for `authorized_keys`). **No filesystem and no partition changes** — the key lives in NVS and libssh authenticates it in memory.

**Architecture:** MicroLink already maintains a control-plane-fed peer table and exposes it publicly (`microlink_get_peer_count` / `microlink_get_peer_info` / `microlink_set_peer_callback`), so "hosts" become peers. libssh auth switches from password/`keypath` to a deck-generated ed25519 key held in NVS and passed **in memory** to `ssh_userauth_publickey(session, username, const ssh_key)` — no key file, no littlefs, no partition. Host-key verification stays **off** (the tailnet membership is the safety net), so there is no `known_hosts` file either. The WG interface is a normal lwIP netif, so libssh's BSD sockets reach `100.64.0.0/10` peers on-link once the WG session is up.

**Tech Stack:** ESP-IDF v6.1.1 (target `esp32s31`), LVGL v9.6, libssh (vendored mirror at `~/esp/libssh/libssh/libssh-mirror`), MicroLink (`camm2325__microlink` managed component), NVS. UI verification via `sim_native/` (compiles the real `firmware/main/ui.c`).

---

## Current state (verified this session)

**Hosts today (hardcoded):**
- `firmware/main/Kconfig.projbuild` — `CYBERDECK_HOST_COUNT` + `CYBERDECK_HOST1..4_{NAME,ADDR,PORT,USER,AUTH,PASS,KEYPATH}` (lines ~11, 16–100).
- `firmware/main/sshmgr.c:64-79` — `static const ssh_host_t s_host_table[MAX_HOSTS]` built via `HOST_FIELD(i,f)` macro from Kconfig; `sshm_host_count()` (line 639) counts non-empty entries; `sshm_host_get(idx)` (line 654) returns `&s_host_table[idx]`.
- `ssh_host_t` = `{name, addr, port, user, auth, pass, keypath}` (`sshmgr.h`).
- `host_connect()` (`sshmgr.c:125+`): `ssh_options_set` HOST/PORT/USER/TIMEOUT/STRICTHOSTKEYCHECK; if `auth=="key"` → `SSH_OPTIONS_PUBKEY_AUTH` + `SSH_OPTIONS_ADD_IDENTITY(keypath)` + `ssh_userauth_publickey_auto`, else `ssh_userauth_password(pass)`. Host-key check is OFF.
- `firmware/main/ui.c` — `open_host_dropdown(p)` (line 580) enumerates `sshm_host_count()`/`sshm_host_get(i)` into an `lv_list`; `open_tmux_dropdown(hi,p)` (line 604) per host. **The dropdown only reads `sshm_host_*`, so it needs no change if the host source becomes dynamic.**

**Provisioning today:** `firmware/main/prov.c/.h` — NVS namespace `"prov"`; device name, password, `paired` flag; wizard pages 1 (name+pw), 2 (WiFi), 3 (tailnet QR). `prov_complete()` = name && pw && paired.

**MicroLink public API (verified in `managed_components/camm2325__microlink/include/microlink.h`):**
- `int microlink_get_peer_count(ml)` (:250)
- `esp_err_t microlink_get_peer_info(ml, index, microlink_peer_info_t*)` (:259)
- `microlink_peer_info_t` (:81-88) = `{ uint32_t vpn_ip; char hostname[64]; uint8_t public_key[32]; bool online; bool direct_path; }`
- `void microlink_set_peer_callback(ml, cb, user_data)` (:275) — fires when a peer updates
- `uint32_t microlink_resolve(ml, hostname)` (:322) — MagicDNS lookup against the peer list
- `microlink_tcp_connect/udp_*`, `microlink_ip_to_str` (:281), `microlink_parse_ip` (:287), `microlink_is_connected` (:209), `microlink_get_vpn_ip` (:215), `microlink_get_state` (:204)
- **No public "is peer up / warm tunnel" API** — relevant to the libssh-over-tailnet risk below.

**Connect path (verified):** MicroLink adds the WG interface as a **normal lwIP netif** (`src/ml_wg_mgr.c:600-664`: `wireguardif_init`, IP = deck VPN IP, netmask `/10`, `netif->input = tcpip_input`). `microlink_tcp_connect()` (`src/ml_tcp.c:51+`) is just a wrapper: trigger WG handshake + DISCO, wait for `ml_wg_mgr_peer_is_up`, then a **standard BSD `socket()` bound to the deck VPN IP** so lwIP routes `100.x` through WG. ⇒ lwIP treats `100.64.0.0/10` as on-link on the WG netif, and WireGuard kicks a handshake on demand when sending to a peer with no session.

**libssh key material + auth (verified in `include/libssh/libssh.h`):**
- `ssh_pki_generate_key(SSH_KEYTYPE_ED25519, NULL, &pkey)` (:744; `SSH_KEYTYPE_ED25519` :283)
- `ssh_pki_export_privkey_base64(privkey, passphrase, auth_fn, auth_data, &b64)` (:753) — persist to NVS
- `ssh_pki_import_privkey_base64(b64, passphrase, auth_fn, auth_data, &pkey)` (:748) — reload from NVS
- `ssh_pki_export_privkey_to_pubkey(privkey, &pub)` (:784), `ssh_pki_export_pubkey_base64(key, &b64)` (:800) — for the QR/`authorized_keys` line
- **`ssh_userauth_publickey(session, username, const ssh_key privkey)` (:834; impl `src/auth.c:739`) — authenticates with an in-memory `ssh_key`, no file.** (`ssh_userauth_try_publickey(session, username, const ssh_key pubkey)` :831 is the optional probe step.)
- File-based variants exist (`ssh_userauth_publickey_auto` :841, `SSH_OPTIONS_ADD_IDENTITY` :389) but are **not needed** here.

**Storage (verified):** `firmware/partitions.csv` = `nvs` (0x6000) + `phy_init` + `factory` app (8M). Comment: *"No storage partition (no local FS use)."* SDMMC is SOC-supported but no SD filesystem is configured. ⇒ **No partition change is required**: the key is a ~0.4 KB base64 blob in NVS (fits the 24 KB NVS easily) and libssh auths it in memory. No `known_hosts` file either (verification off).

---

## Key design decisions (resolved)

1. **Key storage — NVS + in-memory auth (no partition).** libssh has in-memory pubkey auth: `ssh_userauth_publickey(session, username, const ssh_key privkey)` (libssh.h:834, auth.c:739). Generate ed25519 on-device, persist the private key as base64 in NVS, reload via `ssh_pki_import_privkey_base64` at auth time, and pass the `ssh_key` straight to `ssh_userauth_publickey`. **No filesystem, no littlefs, no partition, no key file.** (The earlier littlefs idea is dropped — it was only ever needed for the file-based `SSH_OPTIONS_ADD_IDENTITY` path, which we don't use.)

2. **SSH username for discovered hosts — single Kconfig.** Peers don't carry a user, so one `CONFIG_CYBERDECK_SSH_USER` (default `froqstar`) applies to every peer. (Deriving from `hostname` is fragile; per-peer override is scope creep.)

3. **Which peers become hosts — online only.** List peers with `online == true`, sorted by hostname. Optionally a `CONFIG_CYBERDECK_PEER_PREFIX` allowlist if the list gets noisy. Non-SSH peers simply fail to connect — acceptable for a prototype. **Confirmed: only online hosts are offered for new sessions.**

4. **Host-key verification — OFF by decision.** The tailnet itself is the safety net: peers are authenticated by the control plane, so a MITM'd peer isn't reachable without being on the tailnet. `STRICTHOSTKEYCHECK` stays false and there is **no `known_hosts` file**. (This removes the need for any host-key storage.)

5. **libssh reachability of a tailnet peer — on-link routing + retry.** No public "warm tunnel" API; rely on lwIP on-link routing of `100.64.0.0/10` via the WG netif + WireGuard's on-demand handshake, with a generous connect timeout / one retry for first-contact latency. ⚠ Must be validated on hardware; if flaky, add a minimal pre-warm helper (may require a small MicroLink addition). See Risks.

---

## Phase A — On-device SSH key provisioning (NVS, no partition)

### A1. `sshkey` module: generate, persist to NVS, expose pubkey
**Objective:** an ed25519 identity created once, stored in NVS, reloaded on demand; pubkey line available for the QR.
**Files:** Create `firmware/main/sshkey.h`, `firmware/main/sshkey.c`; Modify `firmware/main/CMakeLists.txt` (add `sshkey.c`). NVS init already happens via `prov_init()`/`nvs_flash_init` in `main.c` — reuse the same NVS handle/namespace (or a small `"sshkey"` namespace).
**Representative code (`sshkey.c`):**
```c
#include "sshkey.h"
#include <libssh/libssh.h>
#include "esp_log.h"
#include "nvs_flash.h"
// reuse the prov NVS namespace, or open one: nvs_open("sshkey", ...)

static ssh_key s_key;          // loaded private key, kept in RAM
static bool    s_loaded;

// Load the persisted key, or generate + persist a fresh one.
esp_err_t sshkey_load(void) {
    char *b64 = NULL;
    // 1. try NVS
    if (nvs_get_str_blob_or_alloc("sshkey", "priv", &b64) == ESP_OK && b64) {
        if (ssh_pki_import_privkey_base64(b64, NULL, NULL, NULL, &s_key) == SSH_OK) {
            free(b64); s_loaded = true; return ESP_OK;
        }
        free(b64);
    }
    // 2. generate ed25519 on-device
    if (ssh_pki_generate_key(SSH_KEYTYPE_ED25519, NULL, &s_key) != SSH_OK) {
        ESP_LOGE(TAG, "ed25519 keygen failed"); return ESP_FAIL;
    }
    // 3. persist base64 to NVS (private key never leaves the deck)
    char *out = NULL;
    if (ssh_pki_export_privkey_base64(s_key, NULL, NULL, NULL, &out) != SSH_OK || !out) {
        ssh_key_free(s_key); return ESP_FAIL;
    }
    esp_err_t e = nvs_set_str_and_commit("sshkey", "priv", out);  // helper over nvs_set_str
    free(out);
    s_loaded = true;
    return e;
}

ssh_key sshkey_get(void) { return s_loaded ? s_key : SSH_KEY_NULL; }

// authorized_keys line: "ssh-ed25519 <b64> deck@<device-name>"
esp_err_t sshkey_pubkey_line(char **out_line) {
    if (!s_loaded && sshkey_load() != ESP_OK) return ESP_FAIL;
    ssh_key pub; char *b64 = NULL;
    if (ssh_pki_export_privkey_to_pubkey(s_key, &pub) != SSH_OK) return ESP_FAIL;
    if (ssh_pki_export_pubkey_base64(pub, &b64) != SSH_OK || !b64) { ssh_key_free(pub); return ESP_FAIL; }
    // assemble "ssh-ed25519 %s deck@%s" with prov_device_name(); free b64/pub
    ...
    return ESP_OK;
}
```
*(NVS string helpers: ESP-IDF `nvs_set_str`/`nvs_get_str` — wrap for alloc/commit; the base64 blob is ~0.4 KB, well within NVS limits.)*
**Verify:** `idf.py build` green. ⚠ HW: keygen + NVS round-trip on target (load after reboot returns the same key).

### A2. Generate the key during/after provisioning
**Objective:** the key exists before the first connection; created once, reused thereafter.
**Files:** Modify `firmware/main/prov.c/.h` (optional `prov_has_key()`), `firmware/main/main.c` / wizard flow in `ui.c`.
**Approach:** call `sshkey_load()` lazily — at end of the wizard or first time a connection is needed. If NVS has a key, reuse; else generate + persist. No separate flag needed (NVS presence is the flag).
**Verify:** build green; sim harness unaffected (sim doesn't run libssh keygen — see C1).

### A3. Show the public key + QR for `authorized_keys`
**Objective:** the user scans/copies the deck's pubkey onto each SSH host.
**Files:** Modify `firmware/main/ui.c` (pubkey panel: the `ssh-ed25519 …` line + QR), possibly a wizard page or menu item.
**Approach:** `sshkey_pubkey_line()` → render as text and encode as a QR. LVGL v9 has no built-in QR — verify a QR component/lib is available, else fall back to text-only (copy the base64). Label: *"Add this to `~/.ssh/authorized_keys` on each host."*
**Open question:** QR availability on ESP32-S3 + LVGL v9 — confirm before committing to QR vs. text-only.
**Verify:** `sim_native` render of the pubkey panel (stub `sshkey_pubkey_line` → fixed line). Screenshot → inspect.

### A4. In-memory key auth in sshmgr
**Objective:** every connection authenticates with the deck key, no password, no identity file.
**Files:** Modify `firmware/main/sshmgr.c` (`host_connect()` ~line 125-177).
**Representative change:**
```c
ssh_key k = sshkey_get();
if (k == SSH_KEY_NULL) return -1;                 // key not ready
ssh_options_set(h->ses, SSH_OPTIONS_PUBKEY_AUTH, &on);   // on = 1
// optional probe first if the server wants an offer before signing:
// ssh_userauth_try_publickey(h->ses, hc->user, pubkey_of(k));
int auth = ssh_userauth_publickey(h->ses, hc->user, k);  // in-memory, no file
```
Drop the `auth=="key"`/`auth=="password"` branches and `SSH_OPTIONS_ADD_IDENTITY`/`keypath` entirely. `ssh_host_t` shrinks to `{name, addr, port, user}` (auth/pass/keypath removed) — or keep `user` and read `CONFIG_CYBERDECK_SSH_USER` at connect.
**Verify:** build green. ⚠ HW: key auth against a host whose `authorized_keys` holds the deck pubkey; confirm whether a `try_publickey` probe is required by the server.

### A5. Document the `authorized_keys` distribution step
**Objective:** record how the pubkey reaches each host.
**Files:** Modify `README.md` / `firmware/README.md` (provisioning section): scan QR / copy line → append to `~/.ssh/authorized_keys` on each target host (one deck-wide key for all hosts). Note the key is per-deck (regenerate = re-add everywhere).

---

## Phase B — Remove hardcoded hosts, tailnet auto-discovery

### B1. Kconfig: drop HOST1–4, add the SSH user
**Objective:** remove compile-time host config; add the single SSH user.
**Files:** Modify `firmware/main/Kconfig.projbuild`.
- Delete `CYBERDECK_HOST_COUNT` and all `CYBERDECK_HOST1..4_*` options (lines ~11, 16–100).
- Add:
  ```kconfig
  config CYBERDECK_SSH_USER
      string "SSH user for discovered tailnet hosts"
      default "froqstar"
  # optional (D3):
  config CYBERDECK_PEER_PREFIX
      string "Only list peers whose hostname starts with this (empty = all online peers)"
      default ""
  ```
**Verify:** `idf.py reconfigure` green; no dangling `CONFIG_CYBERDECK_HOST*` refs.

### B2. sshmgr: dynamic host list from peers
**Objective:** `sshm_host_count()`/`sshm_host_get()` serve a runtime list fed by MicroLink peers, not Kconfig.
**Files:** Modify `firmware/main/sshmgr.c` (replace `s_host_table` :64-79, `sshm_host_count` :639, `sshm_host_get` :654), `firmware/main/sshmgr.h` (expose a refresh hook; shrink `ssh_host_t`).
**Approach:**
```c
static ssh_host_t s_dyn_hosts[MAX_HOSTS];
static int s_dyn_count;

void sshm_set_hosts(const ssh_host_t *hosts, int n) {   // called by ml glue
    s_dyn_count = (n < MAX_HOSTS) ? n : MAX_HOSTS;
    memcpy(s_dyn_hosts, hosts, sizeof(ssh_host_t) * s_dyn_count);
    // post an event so the UI refreshes any open dropdown
}
int  sshm_host_count(void) { return s_dyn_count; }
const ssh_host_t *sshm_host_get(int i) { return (i>=0 && i<s_dyn_count) ? &s_dyn_hosts[i] : NULL; }
```
Each entry: `{ .name = peer.hostname, .addr = ip_str(peer.vpn_ip), .port = 22, .user = CONFIG_CYBERDECK_SSH_USER }`. Delete the `HOST_FIELD` macro + `s_host_table`. `host_t` (per-tab state) and the command/event queues are unchanged.
**Verify:** build green; `grep -rn 'CONFIG_CYBERDECK_HOST' firmware/main` → empty.

### B3. ml glue: enumerate peers + react to changes
**Objective:** populate/refresh the host list from the peer table; update when peers come/go.
**Files:** Modify `firmware/main/ml.c` / `ml.h`.
**Representative code:**
```c
static void ml_refresh_hosts(void) {
    ssh_host_t hosts[MAX_HOSTS];
    int n = 0;
    int total = microlink_get_peer_count(ml);
    for (int i = 0; i < total && n < MAX_HOSTS; i++) {
        microlink_peer_info_t info;
        if (microlink_get_peer_info(ml, i, &info) != ESP_OK) continue;
        if (!info.online) continue;                        // D3: online only
        if (CONFIG_CYBERDECK_PEER_PREFIX[0] &&
            strncmp(info.hostname, CONFIG_CYBERDECK_PEER_PREFIX,
                    strlen(CONFIG_CYBERDECK_PEER_PREFIX)) != 0) continue;
        char ip[16]; microlink_ip_to_str(info.vpn_ip, ip);
        hosts[n++] = (ssh_host_t){ .name = info.hostname, .addr = ip,
                                   .port = 22, .user = CONFIG_CYBERDECK_SSH_USER };
    }
    sshm_set_hosts(hosts, n);
}

static void ml_peer_cb(microlink_t *m, /* peer event args */) { ml_refresh_hosts(); }
// after microlink_start(): microlink_set_peer_callback(ml, ml_peer_cb, NULL);
// also call ml_refresh_hosts() once when state becomes CONNECTED.
```
**Note:** peer hostnames/online state arrive from the control-plane MapResponse after connect; before that the list is empty (handled in B4).
**Verify:** build green. ⚠ HW: peers appear after tailnet join; check `sshm_host_count()` grows.

### B4. ui.c: host dropdown + empty state
**Objective:** the existing dropdown works against the dynamic list; handle "no peers yet."
**Files:** Modify `firmware/main/ui.c` (`open_host_dropdown` :580).
**Approach:** `open_host_dropdown` already loops `sshm_host_count()`/`sshm_host_get(i)` — no logic change for populated lists. Add an empty-state branch: if `sshm_host_count() == 0`, show a hint label (*"No tailnet peers — connect WiFi + tailnet, then reopen"*) instead of an empty `lv_list`. Optionally refresh/re-open the dropdown when `sshm_set_hosts` posts its event (live update while open).
**Verify:** `sim_native` renders — empty-host state + a stubbed populated list (stub `sshm_host_count`/`sshm_host_get` in the sim shim). Screenshot → inspect.

### B5. libssh-over-tailnet connect (the risky bit) ⚠ HW
**Objective:** libssh reaches `100.64/10` peers through the WG netif.
**Files:** possibly `firmware/main/sshmgr.c` (`host_connect`), `firmware/main/ml.c`.
**Approach:**
- Rely on lwIP on-link routing: the WG netif carries `100.64.0.0/10`, so a destination in that range routes via WG with the deck VPN IP as source. WireGuard starts a handshake on demand when the first packet has no session.
- Because there's **no public "warm tunnel" API**, the first `ssh_connect()` to a cold peer may hit `EHOSTUNREACH`/timeout while the handshake completes. Mitigation: generous connect timeout + one retry; optionally pre-warm by opening+closing a `microlink_tcp_connect()` probe to the peer IP before libssh connects (hacky but public-API-only).
- If on-link routing proves unreliable on hardware (competing default route), fallback: bind libssh's socket to the VPN IP like `microlink_tcp_connect` does — may need a small MicroLink addition or a libssh socket hook.
**Verify:** ⚠ HW only — not simulatable. On target: join tailnet → open a tab to a discovered peer → tmux attaches over the tunnel. This is the acceptance test for the whole feature.

---

## Phase C — Integration, docs, sim harness

### C1. sim_native harness for the new UI states
**Objective:** keep the headless harness able to render the changed screens.
**Files:** Modify `sim_native/main_ui_sim.c` + the sim shim/stub.
**Approach:** stub `sshm_host_count`/`sshm_host_get` (empty + a few fake peers), stub `sshkey_pubkey_line` (fixed line), add harness flags to select the pubkey panel and the empty-host dropdown. No real libssh/microlink in sim.
**Verify:** `cmake --build` + render PPM→PNG for: empty-host dropdown, populated host dropdown, pubkey/QR panel. Inspect screenshots.

### C2. Update UI.md
**Objective:** spec reflects dynamic hosts + key provisioning.
**Files:** Modify `UI.md`.
- §1 (hosts "fixed at build time") → hosts are discovered from the tailnet peer table at runtime.
- Provisioning section: add the on-device key + pubkey/QR step.
- Note lock-screen / wizard interplay if the pubkey panel is a wizard page.

### C3. Update READMEs + spike log
**Files:** Modify `README.md` (project status / spike log), `firmware/README.md` (TODO: remove host-hardcoding item, add key-provisioning + tailnet-routing items, mark hardware-blocked).
**Approach:** per the living-plan convention, record outcomes in the project's own docs, not general memory.

### C4. Clean up legacy references
**Files:** `firmware/main/sshmgr.c/.h`, `sim/main.c` (legacy mock — already marked legacy), any `--prov`/host harness args in `sim_native`.
**Approach:** grep for leftover `CONFIG_CYBERDECK_HOST`, `keypath`, `auth=="password"`; remove dead branches.

---

## Validation strategy

| Layer | What | How |
|---|---|---|
| Build | everything compiles | `idf.py build` (target esp32s31) green after each phase |
| Config | no dead Kconfig refs | `grep -rn 'CONFIG_CYBERDECK_HOST' firmware/main` → empty |
| Partition | **unchanged** | `partitions.csv` stays nvs+phy+factory; no reflash of layout |
| UI | new screens render | `sim_native` renders (empty hosts, populated hosts, pubkey panel) → PNG → inspect |
| ⚠ On-target | peer discovery, NVS key round-trip, in-memory key auth, SSH-over-tailnet | **hardware-blocked** (no serial device). Acceptance: join tailnet → deck lists online peers → open a tab → tmux attaches over the tunnel using the deck key. |

Runtime is hardware-blocked, so the plan front-loads everything verifiable now (build, config, sim UI) and isolates the on-target steps.

---

## Risks, tradeoffs, open questions

1. **libssh → tailnet first-connect latency (highest risk).** No public tunnel-warm API; WireGuard handshakes on demand, so the first `ssh_connect()` to a cold peer may fail/timeout. Mitigations: retry + generous timeout, or a `microlink_tcp_connect` pre-warm probe. Needs hardware validation; may force a MicroLink tweak. **Open.**
2. **In-memory auth flow.** `ssh_userauth_publickey(session, user, ssh_key)` should suffice, but some servers want the `ssh_userauth_try_publickey` offer/probe before signing. Confirm the exact call sequence on hardware (A4). **Open — verify on target.**
3. **QR availability.** LVGL v9 has no built-in QR; a QR component/lib must exist or be added for the pubkey panel, else fall back to text-only. **Open — verify before A3.**
4. **Non-SSH peers in the list.** Phones/NAS/etc. appear; online-only filtering (D3) plus optional prefix allowlist. **Resolved (online only).**
5. **Peer list timing.** Hosts only appear after tailnet connect + MapResponse; the deck must handle the empty/"connecting" state (B4).
6. **Key is per-deck.** Regenerating means re-adding the pubkey to every host. Accepted (matches "private key never leaves the deck").

---

## Deferred / out of scope
- `known_hosts` / TOFU host-key store — **explicitly not wanted** (tailnet is the safety net; verification off).
- Per-peer SSH user / port overrides in the UI.
- Offline-peer display (greyed rows).
- Multi-key / per-host key rotation.

---

## Suggested implementation order
1. **B1+B2** (Kconfig + dynamic host list) — removes the hardcoding, unblocks everything else, build-verifiable.
2. **B3+B4+C1** (peer glue + dropdown empty state + sim renders) — UI-verifiable in sim.
3. **A1+A2** (sshkey module + NVS persistence + generate) — build-verifiable; ⚠ NVS round-trip on target.
4. **A3+A4+A5** (pubkey QR + in-memory key auth + docs) — ⚠ QR verify, ⚠ key-auth sequence on target.
5. **B5** (libssh-over-tailnet) — ⚠ hardware acceptance test.
6. **C2+C3+C4** (docs + cleanup).

Each task lands as its own commit; run `idf.py build` (and sim renders where applicable) before committing.