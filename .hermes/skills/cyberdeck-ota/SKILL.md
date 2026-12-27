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

Password (HTTP Basic, user `admin`): generated on the deck's first boot with
the OTA server, printed once to the log (`Config UI password generated`).
Keep it in `~/.config/cyberdeck-httpd-password` or export `ML_HTTP_PASSWORD`.
Never commit it.

Status check by hand:

```sh
curl -u admin:"$PW" http://100.105.115.66/api/status
# -> fw_version, fw_partition (ota_0/ota_1), state, vpn_ip, free heap
```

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

## Pitfalls

- **Migration/UART flash:** the factory→OTA layout change needs ONE UART
  flash (`idf.py --preview flash monitor`). After that, a plain
  `idf.py flash` always writes `ota_0` — if otadata points at `ota_1` the
  deck keeps booting the old bank; erase otadata
  (`esptool erase_region 0x14000 0x2000`) or push one OTA round-trip.
- **Root `sdkconfig` wins over defaults** for symbols already present in it
  (it is gitignored, holds credentials). After changing Kconfig defaults,
  back it up, delete it, rebuild.
- `ML_CONFIG_HTTPD_PASSWORD` empty = generated at first boot, log-only —
  grab it from the serial log or the device is locked out.
- While the running image is `PENDING_VERIFY`, `esp_ota_begin` fails
  `ESP_ERR_OTA_ROLLBACK_INVALID_STATE` until confirmed — only reachable if
  you OTA twice within the 300 s confirm window; let it settle.
- Bad-image rollback test (Phase 3 in the feasibility doc): overlay that
  breaks tailnet join (e.g. dead `ML_CTRL_HOST`), push, expect restart +
  rollback to the previous partition within ~300 s.

## Verification gates (before commit)

- `idf.py --preview build > log; echo EXIT=$?` (never pipe through tail),
  check `binary size` line vs slot.
- nm the elf for `handler_ota` / `ml_ota_confirm` when touching OTA config.
- `sim_native` selftest (`cmake --build build && ./build/cyberdeck_sim
  --selftest`) — microlink/httpd are stubbed there, it is a no-op guard.
