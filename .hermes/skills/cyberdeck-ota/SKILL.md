---
name: cyberdeck-ota
description: Use when flashing the S31 cyberdeck over the tailnet.
version: 1.0.0
license: MIT
author: Hermes Agent
metadata:
  hermes:
    tags: [embedded, esp-idf, ota, tailscale, cyberdeck]
---

# S31 Cyberdeck — OTA firmware over the tailnet

## When to Use

Pushing firmware to the S31 cyberdeck over the tailnet (no USB cable),
checking deck status, or debugging the OTA/rollback machinery.

Project: `~/hermes/S31cyberdeck` (Guition JC1060F570C, ESP32-S31, IDF 6.1.1
preview target). Full research/plan: `docs/ota-feasibility.md` there.
Repo copy of this skill: `.hermes/skills/cyberdeck-ota/SKILL.md` — keep in
sync when editing.

## Push firmware (the dev loop)

```sh
cd ~/hermes/S31cyberdeck/firmware
./tools/ota.sh                 # build + push to 100.105.115.66
./tools/ota.sh <tailnet-ip>    # other device
```

`ota.sh` = `idf.py --preview build` + `tools/ml_ota.py` (vendored, stdlib
only): GET `/api/status` → POST `/api/ota` (image streams into the inactive
bank, chip + SHA-256 checked) → device restarts → tool waits and verifies
`fw_partition` flipped + `state: CONNECTED`. Prints kB/s and exit code.

Password (HTTP Basic, user `admin`): **auth off by default** since 2026-12-27 —
the deck runs patched MicroLink (empty `ML_CONFIG_HTTPD_PASSWORD` ⇒ no password
generated, guard skips the 401); re-apply after a component refetch with
`tools/patch_managed_components.sh`. Setting `CONFIG_ML_CONFIG_HTTPD_PASSWORD`
re-enables it (stash in `~/.config/cyberdeck-httpd-password` or `$ML_HTTP_PASSWORD`).
Host may be the tailnet IP **or the MagicDNS name** (`./tools/ota.sh froqdeck`):
the config HTTPD rejects a non-IP Host header ("Use the device IP address"),
ml_ota.py resolves the name and sends the IP literal as Host.

Status check by hand:

```sh
curl -u admin:"$PW" http://100.105.115.66/api/status
# -> fw_version, fw_partition (ota_0/ota_1), state, vpn_ip, free heap
```

Pitfall (found 2026-12-27): a Hermes write once mangled `${ML_HTTP_PASSWORD:-""}`
in ota.sh into `${ML_H…?""}` (bad substitution) and it got committed — if ota.sh
dies on line 15, check for a UTF-8 ellipsis in the PW line.

## How it works (firmware side)

- MicroLink (2.3.0) config HTTPD, enabled via `sdkconfig.defaults.app`:
  `CONFIG_ML_ENABLE_CONFIG_HTTPD`, `CONFIG_ML_CONFIG_HTTPD_OTA`,
  `CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`. Server binds to the deck's VPN
  address only (tailnet-only; Host header must be the IP literal).
- Partitions: `otadata` + `ota_0`/`ota_1`, 0x7F0000 slots each, flash
  filled exactly. App partitions need **0x10000 alignment**, otadata 0x2000
  (`gen_esp32part.py` catches it).
- Rollback: new image boots `PENDING_VERIFY`; MicroLink marks it valid on
  first `CONNECTED`, else 300 s timer restarts and the bootloader returns
  to the previous bank. Boot-loopers roll back at the bootloader too.
- `fw_version` in `/api/status` = `project(VERSION)` — numeric dotted form
  only (IDF project() rejects git-hash strings); no tags yet → `0.0.<N>`.

## Debugging deck tailnet behavior (no SSH)

The deck runs no sshd (tailscale SSH dial gets refused too) — remote
inspection goes through the config HTTPD only:

```sh
curl http://100.105.115.66/api/status   # fw_version, partition, state, peer_count, vpn_ip
curl http://100.105.115.66/api/peers    # microlink peer table: ip, hostname, direct, allowed
```

Cross-check against froqstation's `tailscale status --json` (per-peer
Online flags) before blaming the deck — most "missing peer" reports are
control-plane side, not firmware.

**Two peer layers — a peer can be in one and not the other:**

1. Microlink peer table (`CONFIG_ML_MAX_PEERS=16`): filled from the full
   netmap snapshot at CONNECTED plus `PeersChangedPatch` updates. This is
   what `/api/peers` dumps.
2. Host list (ssshm, `SSHM_MAX_HOSTS=4`, the on-screen SSH host list):
   rebuilt by `ml_refresh_hosts()` in main/ml.c — online peers only,
   hostname truncated at the first dot, prefix filter
   `CONFIG_CYBERDECK_PEER_PREFIX` (empty = no filter).

**Pitfall:** `peer_cb` fires in exactly one place — the end of
`add_peer()`. `patch_peer()` (PeersChangedPatch handler, ml_wg_mgr.c)
updates `p->online` with no callback, so a peer that comes online *after*
the deck's snapshot sits in the peer table (visible via /api/peers,
direct=true) but never enters the host list. Diagnostic signature: peer
present in /api/peers + `Online: true` on froqstation, missing from the
deck UI list → stale-online-flag/callback gap, not ACLs or netmap.
Workaround: reboot the deck (re-snapshot rebuilds the list). Proper fix:
fire `peer_cb` at the end of `patch_peer()` when `online_valid` and the
value changed (ml.c's on_peer ignores the peer struct and re-runs the
full rebuild, so payload doesn't matter); notify on `remove_peer_idx()`
too so departed peers free slots.

## Pitfalls

- **Top-bar clock stuck at `--:--`:** IDF 6.1 has NO `LWIP_SNTP_ENABLED`
  Kconfig (only MAX_SERVERS/UPDATE_DELAY/STARTUP_DELAY…) — lwIP compiles
  sntp always but nothing starts it; sdkconfig lines are silent no-ops.
  Start it in code: `esp_netif_sntp_init()` (net.c) + restart via
  `esp_netif_sntp_start()` on every STA GOT_IP — the boot-time first
  request can fire before DHCP/DNS, and a DNS failure just defers to the
  1 h update delay. Clock renders UTC (localtime, no TZ set) until a
  timezone setting exists.
- **Host list (tailnet peers → SSH dropdown):** `ml_refresh_hosts()` in main/ml.c
  filters online peers; `SSHM_MAX_HOSTS` (sshmgr.h) caps slots (~70 KB PSRAM each,
  now 8). Two 2026-12-27 bugs fixed: (1) the cap clamped the *scan window* before
  the online filter, so online peers past table position 4 never showed (froqcentre
  at pos 7); (2) `peer_cb` only fired from `add_peer()`'s tail — `patch_peer()`
  and add_peer's NVS fast path updated `online` without notifying, so liveness
  transitions never rebuilt the list. Both fixed in microlink (managed_components)
  + ml.c; the microlink hunks live in `tools/patch_managed_components.sh`
  (CRLF-tolerant, idempotent) — refetch-safe. `GET /api/peers` exposes ip/
  hostname/direct/**online**/allowed per peer for remote debugging.
- **OTA 400 mid-upload** ("Upload failed or not an app image"): the deck's
  httpd recv aborts on a tailnet WG stall — observed at random offsets
  (383 KB after 23 s once; 10 s in another time). Not flash, not urllib:
  retry until HTTP 200; plain `curl -X POST --data-binary @build/cyberdeck.bin
  http://<ip>/api/ota` is the fallback for `ota.sh`. `HTTP 000` with a small
  `up=` means the device was mid-restart from the previous push — wait and
  retry. Verify after: `/api/status` flips to the other bank + CONNECTED.
- Build env: IDF at `~/hermes/esp/esp-idf-v6.1.1` (source its export.sh; the
  path in ~/.espressif/idf-env.json is stale).

- **Migration/UART flash:** the factory→OTA layout change needs ONE UART
  flash (`idf.py --preview flash monitor`). **Migration done 2026-12-27.** After that, a plain
  `idf.py flash` always writes `ota_0` — if otadata points at `ota_1` the
  deck keeps booting the old bank; erase otadata
  (`esptool erase_region 0x14000 0x2000`) or push one OTA round-trip.
- **Root `sdkconfig` wins over defaults** for symbols already present in it
  (it is gitignored, holds credentials). After changing Kconfig defaults,
  back it up, delete it, rebuild. Symbols ABSENT from the root sdkconfig
  (e.g. a newly added `CONFIG_LWIP_SNTP_ENABLED`) still come from the
  defaults files — no sdkconfig surgery needed for those.
- **`sdkconfig.defaults.app` ends in `.app`** — the patch/write tools treat
  that as a binary Office extension and refuse to overwrite it. Append with
  `printf '%s\n' 'CONFIG_…=y' >> sdkconfig.defaults.app` in the terminal
  instead (it is plain text; only the tooling is fooled).
- `ML_CONFIG_HTTPD_PASSWORD` empty = auth off (patched MicroLink), not a
  generated password — unpatched MicroLink would generate one instead.
- While the running image is `PENDING_VERIFY`, `esp_ota_begin` fails
  `ESP_ERR_OTA_ROLLBACK_INVALID_STATE` until confirmed — only reachable if
  you OTA twice within the 300 s confirm window; let it settle.
- Bad-image rollback test (Phase 3 in the feasibility doc): overlay that
  breaks tailnet join (e.g. dead `ML_CTRL_HOST`), push, expect restart +
  rollback to the previous partition within ~300 s.

## Cable recovery: otadata select + the CRC trap (2026-12-27 incident)

An OTA can ship an image that locks you out remotely: build with
**unpatched managed_components** (gitignored, refetch wipes the two
`tools/patch_managed_components.sh` patches) → libssh `NI_NUMERICHOST` 0x04
(kills every deck SSH connect before TCP) + config HTTPD auth ON with a
random NVS-stored password → `/api/*` all 401 → no remote OTA anymore.

Recovery without a UART app flash: pick the *other* bank by writing otadata
(0x14000, 0x2000) directly — `tools/recovery-otadata-ota1.bin` (committed)
selects ota_1. Deck on USB-JTAG of any machine:

```sh
esptool --chip esp32s31 -p /dev/ttyACM0 -b 460800 --before default-reset \
  --after hard-reset write_flash 0x14000 recovery-otadata-ota1.bin
```

Boot log check: `Loaded app from partition at offset 0x810000` = ota_1 won;
`ota data partition invalid and no factory` = entries rejected.

**CRC trap:** otadata entries are `{u32 seq, u8 label[20], u32 state,
uint32 crc}` at +0 and +0x1000; crc = `esp_rom_crc32_le(UINT32_MAX, &seq, 4)`
which **inverts seed and result** — it is `binascii.crc32(seq_le, 0xFFFFFFFF)`,
NOT `zlib.crc32(seq_le)` (plain zlib CRC makes every entry "invalid" and the
bootloader falls through to ota_0). Cross-check: IDF's `otatool.py` uses the
right formula. Slot = `(seq-1) % 2`, highest valid seq wins; state 2 = VALID.

Prevention: after any `rm -rf managed_components` / refetch, run
`sh tools/patch_managed_components.sh` before building (it is idempotent).
Serial boot log from froqpad: pyserial lives in
`~/.local/lib/python3.10/site-packages` (PYTHONPATH), port /dev/ttyACM0,
reset = RTS toggle.

## Verification gates (before commit)

- `idf.py --preview build > log; echo EXIT=$?` (never pipe through tail),
  check `binary size` line vs slot.
- nm the elf for `handler_ota` / `ml_ota_confirm` when touching OTA config.
- `sim_native` selftest (`cmake --build build && ./build/cyberdeck_sim
  --selftest`) — microlink/httpd are stubbed there, it is a no-op guard.
