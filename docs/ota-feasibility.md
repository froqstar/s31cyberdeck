# OTA firmware updates over the tailnet — feasibility & execution plan

> Status: research done 2026-12-27, plan not yet executed. This doc is the
> project's plan for the OTA feature — execution results get logged here too.

**Goal:** flash the deck with new firmware over the tailnet (no USB cable),
from froqstation, as the normal dev loop — build on froqstation, push, deck
reboots into the new image.

---

## 1. Current state (verified 2026-12-27)

| Fact | Value | Source |
|---|---|---|
| Board | Guition JC1060F570C, ESP32-S31, **16 MB flash**, 16 MB PSRAM | README.md hardware table |
| Partition table | custom, `partitions.csv`: `nvs 0x6000 @0xC000`, `phy_init 0x1000 @0x12000`, `factory 8M` | firmware/partitions.csv, sdkconfig (`PARTITION_TABLE_OFFSET=0xA000`) |
| App size | ~2.3 MB (`cyberdeck.bin` 2,308,240 B), 72% of factory free | firmware/README.md |
| Tailnet | MicroLink (`camm2325/microlink` **2.3.0**, vendored in managed_components), deck joined as 100.105.115.66, direct WG path | firmware/README.md, idf_component.yml |
| Config HTTPD | **present in the component but disabled**: `# CONFIG_ML_ENABLE_CONFIG_HTTPD is not set` | sdkconfig:4530, component Kconfig:615 |
| Flashing today | UART only (`idf.py --preview flash`, CN2 header) | firmware/README.md |

## 2. Feasibility research

### 2.1 Key finding: the OTA endpoint already ships inside MicroLink

MicroLink 2.3.0 (the version already vendored) contains
`src/ml_config_httpd.c` + `src/ml_ota.c` — an optional HTTP config server on
the deck's **VPN address only** with a firmware upload endpoint. Verified
against the vendored sources, not just the README:

- `CONFIG_ML_ENABLE_CONFIG_HTTPD` — HTTP server, reachable only on the
  device's own tailnet IP unless `ML_CONFIG_HTTPD_ALLOW_LAN=y`
  (component Kconfig:615-663; ml_config_httpd.c `local_addr_allowed()`).
- `CONFIG_ML_CONFIG_HTTPD_OTA` — `POST /api/ota`: body = the app `.bin`,
  streamed in 4 KB chunks through `esp_ota_begin(OTA_WITH_SEQUENTIAL_WRITES)`
  → `esp_ota_write` → `esp_ota_end` (chip + SHA-256 image validation) →
  `esp_ota_set_boot_partition` → restart (ml_config_httpd.c:1165-1224).
  No staging partition, no full image in RAM.
- Auth: HTTP Basic, user `admin`; empty `ML_CONFIG_HTTPD_PASSWORD` → random
  password generated on first start, printed once to the log, persisted in
  NVS (ml_config_httpd.c:476). Plus a Host-header IP-literal check
  (DNS-rebinding guard) — clients must connect by address, which
  `ml_ota.py` does.
- `GET /api/status` — JSON with `fw_version` (from `project()` VERSION),
  `fw_partition`, microlink `state`, heap — what the push tool verifies
  against (ml_config_httpd.c handler_status).
- **Rollback built in**: `CONFIG_ML_OTA_ROLLBACK` (default y, depends on
  `BOOTLOADER_APP_ROLLBACK_ENABLE`) + `CONFIG_ML_OTA_CONFIRM_TIMEOUT_S`
  (300 s): the OTA image boots in `ESP_OTA_IMG_PENDING_VERIFY`; MicroLink
  marks it valid (`esp_ota_mark_app_valid_cancel_rollback`) once it reaches
  `CONNECTED`; otherwise a timer restarts and the bootloader returns to the
  previous image (src/ml_ota.c, Kconfig:212-229). A firmware that can't
  reach the tailnet can't be updated over it — so it must not survive.
- Push tool: `tools/ml_ota.py` in the microlink repo (118 lines, **stdlib
  Python only**): reads `/api/status`, uploads, waits, and detects
  "came back on the wrong partition = rolled back". Prints kB/s.
- MicroLink's own example overlay `examples/sdkconfig.ota.defaults` +
  `examples/partitions_ota.csv` does exactly this on a 4 MB-flash board
  (two 1.9 MB OTA slots) — the upstream recipe, just sized for 4 MB flash.
- Inbound reachability: "other tailnet devices can reach it (and it can
  reach them)" (README); the deck already has a direct WG path to the
  tailnet (README status, 2026-12-15).

So the work is **config + partition table + one migration flash + tooling**,
not a new subsystem. No custom HTTP server, no `esp_https_ota`, no new
components (`esp_http_server`, `app_update`, cJSON are already linked in via
the microlink component's REQUIRES).

### 2.2 Alternatives considered

| Option | Verdict |
|---|---|
| **MicroLink config HTTPD + `ml_ota.py` (push)** | ✅ chosen — upstream-maintained, rollback for free, tailnet-only binding, one command from froqstation |
| Custom `esp_http_server` endpoint in `main/` | more code, same result; only worth it if we later want upload progress in the LVGL UI or a custom auth scheme |
| Deck **pulls** (esp_http_client from a server on froqstation) | no resident server, but needs a trigger + URL config on the deck and a server running on froqstation; push is one command |
| `esp_https_ota` component | only adds HTTPS/client-side fetching; the upload is already authenticated+integrity-checked; tailnet is the trust boundary (same philosophy as host-key verification being off) |
| Tailscale `serve`/Funnel | n/a — MicroLink is a client, no cert/serve support (README "not supported") |

### 2.3 Flash layout (dual bank)

App partitions must be **0x10000-aligned** (caught by
`gen_esp32part.py --verify`; 0x16000 fails), otadata 0x2000-aligned.
Implemented `partitions.csv` (verified to parse with the IDF 6.1.1
gen_esp32part.py; the table fills the 16 MB flash exactly):

```
# Name,   Type, SubType, Offset,   Size
nvs,      data, nvs,     0xc000,  0x6000,
phy_init, data, phy,     0x12000, 0x1000,
otadata,  data, ota,     0x14000, 0x2000,
ota_0,    app,  ota_0,   0x20000, 0x7F0000,
ota_1,    app,  ota_1,   0x810000, 0x7F0000,
```

- `nvs`/`phy_init` offsets unchanged → **NVS survives the migration**
  (device name, WiFi, tailnet keys, SSH identity all intact).
- Slots are 0x7F0000 (7.9 MB) each — ~3.4x headroom over the current
  2.3 MB app, no flash left over. (Earlier draft: 4 MB slots + reserved
  storage area; dropped — no data-storage need.)
- 0x16000–0x20000 stays empty (alignment padding, 40 KB).
- App image writes stream into the **inactive** bank while the app runs
  XIP from the active one — the standard `app_update` path (IDF handles
  cache-disable during flash writes); no RAM staging.

### 2.4 Safety analysis

| Failure | Outcome |
|---|---|
| Power loss / link drop mid-upload | otadata still points at the old bank; old image boots. (IDF: safe update, examples/system/ota/README.md) |
| New image boots but can't join tailnet | 300 s timer → restart → bootloader rolls back (ML_OTA_ROLLBACK) |
| New image boot-loops | bootloader sees `PENDING_VERIFY` at boot → rolls back (Kconfig.app_rollback) |
| New image fine | MicroLink marks valid on `CONNECTED` |
| New image panics *before* the bootloader can hand off / corrupts bootloader | not covered by OTA — UART recovery (flasher via CN2) |
| Known API wrinkle | while the running image is `PENDING_VERIFY`, `esp_ota_begin` fails `ESP_ERR_OTA_ROLLBACK_INVALID_STATE` until confirmed (esp_ota_ops.h:60-62) — moot here: MicroLink confirms on first connect, long before any second update |

Residual risk: first migration flash needs UART anyway (new partition
table), and after migration a plain `idf.py flash` over UART always writes
`ota_0` — if otadata points at `ota_1`, the deck would keep booting the old
bank. Dev note: after a UART flash, erase otadata
(`esptool erase_region 0x14000 0x2000`) or accept booting ota_0 after one
extra OTA round-trip.

### 2.5 Open questions (hardware-verified, not blocking)

1. **Throughput** over WG on the S31 (MTU 1280): 2.3 MB image — seconds to
   a minute? `ml_ota.py` prints kB/s. Not a feasibility blocker either way.
2. **Image growth** from httpd+OTA config (httpd task, HTML page, cJSON
   already linked) — measure `cyberdeck.bin` delta; 4 MB slot absorbs it.
3. **RAM** headroom with the httpd task running alongside SSH sessions
   (`/api/status` reports free heap/PSRAM — watch it).
4. `BOOTLOADER_APP_ROLLBACK_ENABLE` on the esp32s31 preview target —
   assume fine, verify at first build.

**Verdict: feasible, low risk, mostly config.** The upstream component does
~90% of it; the plan below is migration + tooling + verification.

---

## 3. Execution plan

### Phase 1 — partition table + config (build green, one UART flash)

1. ✅ `firmware/partitions.csv` → layout from §2.3 (2026-12-27).
2. ✅ `firmware/sdkconfig.defaults.app` → appended:
   ```
   CONFIG_ML_ENABLE_CONFIG_HTTPD=y
   CONFIG_ML_CONFIG_HTTPD_OTA=y
   CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
   ```
   (`ML_OTA_ROLLBACK` defaults y.) `ML_CONFIG_HTTPD_PASSWORD` stays empty →
   generated on first boot, printed to the log once.
3. ✅ `firmware/CMakeLists.txt` → `project(cyberdeck VERSION ...)` from
   `git describe --always --dirty` at configure time (sanitized, 31-char
   cap), fallback `0.0.0`.
4. ✅ Root `sdkconfig` deleted (the `ML_ENABLE_CONFIG_HTTPD is not set`
   line there would otherwise win over the defaults; backup kept at
   `/tmp/sdkconfig.pre-ota.bak` — no credentials beyond defaults were in
   it) and rebuilt: `idf.py --preview build`.
   Check: bin size vs 2,308,240 B delta; `nm` the elf for
   `handler_ota`/`ml_ota_confirm` to prove the code path linked.
5. **Migration flash (UART, one-time):** `idf.py --preview flash monitor`.
   otadata is empty → bootloader picks `ota_0`.
6. Verify on target: NVS intact (wizard skipped, tailnet auto-joins),
   `curl -u admin:<pw-from-log> http://100.105.115.66/api/status` →
   `fw_partition: ota_0`, `state: CONNECTED`. Record the generated password.

### Phase 2 — push tooling

7. ✅ `tools/ml_ota.py` vendored from the microlink repo (stdlib-only) +
   `tools/ota.sh` (build → push; password from `$ML_HTTP_PASSWORD` or
   `~/.config/cyberdeck-httpd-password`).
8. First real OTA: push the Phase-1 image again; expect
   `ota_0 → ota_1`, `OK`, kB/s number recorded here.

### Phase 3 — rollback verification (deliberate bad image)

10. Build a deliberately broken image (e.g. overlay that points
    `ML_CTRL_HOST` at a dead host, or an early `while(1)` before microlink
    start), push it. Expect: upload OK, device restarts, no CONNECTED within
    300 s → restart → bootloader rolls back → `/api/status` shows
    `fw_partition: ota_0` again. Record which rollback path fired.

### Phase 4 — docs & hygiene

11. README status line + firmware/README config section (OTA usage,
    password handling, otadata-after-UART-flash note).
12. Dated log entry here (§4) with measurements (kB/s, bin delta).

### Files likely to change

- `firmware/partitions.csv` (layout)
- `firmware/sdkconfig.defaults.app` (3 symbols)
- `firmware/CMakeLists.txt` (VERSION)
- `firmware/tools/ml_ota.py` (new, vendored), `firmware/tools/ota.sh` (new)
- `README.md`, `firmware/README.md`, `docs/ota-feasibility.md`

### Validation checklist

- [ ] `gen_esp32part.py` parses the new partitions.csv (done, §2.3)
- [ ] Build green; `handler_ota` + `ml_ota_confirm` in `nm` of the elf
- [ ] Migration flash: NVS survives, tailnet joins, status shows `ota_0`
- [ ] First OTA: partition flips, `state: CONNECTED`, tool prints OK
- [ ] Bad-image test: rolls back to `ota_0`
- [ ] (optional) sim_native still green — microlink/httpd are stubbed there,
      so this is a no-op guard, not an OTA test

---

## 4. Log

- **2026-12-27** — research: MicroLink 2.3.0 vendored sources confirmed to
  contain the config HTTPD + `POST /api/ota` + rollback-confirm; partition
  layout §2.3 verified with IDF 6.1.1 `gen_esp32part.py` (0x10000 app
  alignment). Not yet executed.
- **2026-12-27** — firmware side implemented: partitions.csv dual-bank
  (0x7F0000 slots, flash filled exactly), 3 Kconfig symbols in
  sdkconfig.defaults.app, git-describe VERSION, `tools/ml_ota.py` +
  `tools/ota.sh` vendored/written. Build green: `cyberdeck.bin` 0x282420
  (2,631,712 B, +323 KB vs the old factory build for httpd+OTA+rollback),
  68% of slot free; `handler_ota`/`ml_ota_confirm`/`ml_config_httpd_init`
  linked (nm); app-desc version `0.0.73` (no tags yet → 0.0.<commit-count>;
  IDF project() only accepts dotted-numeric); partition table verified via
  gen_esp32part.py; sim_native selftest PASS. Commit 47fe2d7 (amended for this log line). Remaining:
  UART migration flash + on-target checks (Phase 1 steps 5-6), first OTA
  push (Phase 2 step 8), bad-image rollback test (Phase 3).
- **2026-12-27** — auth removed (decision: tailnet-only binding is the trust
  boundary, same call as SSH host-key verification off). Patched vendored
  MicroLink `ml_config_httpd.c`: `http_pw_init` no longer generates/stores a
  password when `ML_CONFIG_HTTPD_PASSWORD` is empty (auth off, log once),
  `http_guard_ct` skips the 401 when no password is set; address binding +
  Host IP-literal + CSRF guards unchanged. Re-applied by
  `tools/patch_managed_components.sh` (which also gained the missing
  `managed_components/` prefix on the libssh path). `ml_ota.py`/`ota.sh`
  accept an empty password. Merged `origin/dualbank` into main on
  froqpad; built here; UART migration flash via onboard USB-JTAG
  (/dev/ttyACM0). No serial password capture needed anymore.
- **2026-12-27** — executed on froqpad (fast-forward merge; main was
  strictly behind dualbank). Build: `cyberdeck.bin` 2,568,064 B, `nm`:
  `handler_ota` + `ml_ota_confirm` linked, "auth off" string in bin,
  partition table `gen_esp32part.py --verify` OK. UART migration flash
  (ttyACM0, Espressif USB-JTAG, 41 s): boots `ota_0` off the new table,
  NVS intact (sshkey + microlink keys loaded, wizard skipped),
  `Config UI: no password set — auth off (tailnet-only)` on serial,
  tailnet re-joined (100.105.115.66, 11 peers). `GET /api/status` →
  **200 with no auth**, `fw_partition: ota_0`, `state: CONNECTED`,
  fw_version 0.0.80. **First OTA push: OK** — 2,568,064 B in 69 s
  (36 kB/s, DERP relay path — direct path not up between froqpad and
  froqdeck), `ota_0 → ota_1`, tool verified reconnect. Remaining:
  bad-image rollback test (Phase 3).

## 5. Sources

- MicroLink README (web UI, OTA, rollback, Kconfig table, "tailnet devices
  can reach it"): https://github.com/CamM2325/microlink
- Upstream OTA overlay/example: `examples/sdkconfig.ota.defaults`,
  `examples/partitions_ota.csv`, `tools/ml_ota.py` (same repo)
- Vendored component v2.3.0: `firmware/managed_components/camm2325__microlink/`
  — `Kconfig` (ML_ENABLE_CONFIG_HTTPD :615, ML_CONFIG_HTTPD_OTA :632,
  ML_OTA_ROLLBACK :212), `src/ml_config_httpd.c` (handler_ota :1165,
  local_addr_allowed :557, password generation :476), `src/ml_ota.c`
- ESP-IDF v6.1.1 (local, `hermes/esp/esp-idf-v6.1.1`):
  `components/app_update/include/esp_ota_ops.h` (sequential writes,
  PENDING_VERIFY/rollback notes :56-71, :352-358),
  `components/bootloader/Kconfig.app_rollback`,
  `examples/system/ota/README.md` (safe vs unsafe updates),
  `components/partition_table/gen_esp32part.py` (alignment verification)
- Project: `README.md`, `firmware/README.md`, `firmware/partitions.csv`,
  `firmware/sdkconfig` (FLASHSIZE_16MB, HTTPD off, ML config block)