# S31 Cyberdeck

![S31 cyberdeck — split view: fastfetch left, btop right](shots_final/hero.jpg)

ESP32-S31 (Guition **JC1060F570C**, 7") **thin-client cyberdeck**: display + DIY keyboard in, SSH out to my Linux machines. Compute stays remote — the board does only IO: instant-on, battery-powered, reachable through a tailnet.

## What it is

- **Bare-metal firmware** — ESP-IDF 6.1.1 + FreeRTOS + LVGL 9.6 (a trimmed-Linux port was the fallback; see [design doc](docs/design.md)).
- **Tailnet networking** — [MicroLink](https://github.com/CamM2325/microlink) (Tailscale-compatible client: WireGuard data plane, NAT traversal, DERP relay). No port-forwards, no static IPs; the deck gets its own tailnet address and reaches hosts anywhere.
- **Runtime host discovery** — online tailnet peers populate the host pickers automatically (max 4, allowlist by hostname prefix). Nothing baked in, no filesystem, no partition changes.
- **On-device SSH identity** — an ed25519 keypair is generated on the deck (private key in NVS, never leaves it; pubkey shown as QR / `authorized_keys` line). Public-key auth only; the tailnet is the trust boundary (host-key verification intentionally off).
- **Multi-session terminal** — per-machine SSH session, tmux views as channels inside it (`tmux new -A -s`), tiled split view, VT100/SGR-256 emulation, reconnect with tmux state restore.
- **First-boot wizard** — device name, WiFi, and tailnet pairing (interactive-login QR on the device itself) before anything else runs.
- **UART keyboard** — RP2040 scans a 14×5, 70-key matrix and emits USB HID boot reports over UART; the deck needs no USB stack. Power: 1S Li-ion, reed-switch open/closed states with a switched keyboard rail (details in [design doc](docs/design.md)).
- **USB HID keyboard** — until the RP2040 board exists, any USB keyboard works on the HS OTG Type-C port (boot protocol, `usbkbd.c`); source selectable in menuconfig (`CYBERDECK_KBD_SOURCE`: UART / USB / both).

## Status

- ✅ Firmware builds green for `esp32s31` / IDF 6.1.1 (`cyberdeck.bin` ~2.5 MB, 70% of the 8 MB app partition free).
- ✅ Native Linux sim of the same firmware: headless UI sim renders every screen; the SSH path self-tests end-to-end against a local sshd using the exact in-memory pubkey-auth sequence — **PASS**.
- ✅ First hardware run 2026-12-14: board attached, firmware boots clean, first-boot wizard renders on the 7" panel (two boot bugs fixed on-target: missing event-loop creation + `sys_evt` stack overflow; see [firmware/README.md](firmware/README.md)).
- ⚠ On-target runtime: WiFi + DHCP + **tailnet + SSH verified 2026-12-15** (deck joined: 100.105.115.66, 11 peers, WG up; SSH to froqstation connected + pubkey auth; microlink#48 workaround `CONFIG_LWIP_PPP_SUPPORT=y`). NVS key round-trip across reboot: **verified 2026-12-16** (`sshkey: loaded device key from NVS` on every boot).
- ✅ USB HID keyboard support (boot protocol, HS OTG port) — verified on-target 2026-12-15 (Apple 05AC:024F: boot keyboard iface subclass 01/proto 01 opened, second iface proto 02 skipped).
- 🔧 OTA firmware updates over the tailnet **live** 2026-12-27 (dual-bank flash, MicroLink config HTTPD `POST /api/ota` auth-off + auto-rollback): UART migration flash done, first push verified `ota_0 → ota_1` — normal updates are `firmware/tools/ota.sh`, UART is fallback. Details: [docs/ota-feasibility.md](docs/ota-feasibility.md).

## Hardware

| Part | Choice |
|---|---|
| Board | Guition JC1060F570C — ESP32-S31NRV16 (dual RISC-V @ 320 MHz), 7" 1024×600 RGB IPS, WiFi 6 + Ethernet (IP101GR), 16 MB flash + 16 MB PSRAM |
| Keyboard | RP2040 + 70-key 14×5 matrix (diode-less — ghosting needs 3+ held keys), HID boot reports over UART, switched 3.3 V rail |
| Power | 1S Li-ion (~20 Wh), reed switch, IP5306 charge management |
| Schematic | `vendor/JC1060F570C_I_W_Y-V1.0.pdf` (schematic-verified 2026-12-09) |

## Build

```sh
# firmware (needs ESP-IDF v6.1.1 with the esp32s31 target; --preview is
# required for every idf.py command — the target is a preview)
cd firmware
idf.py --preview set-target esp32s31
idf.py --preview build        # credentials / WiFi / tailnet via menuconfig

# native sim of the same firmware (uses the firmware's managed_components
# for LVGL + libssh; libssh must be prebuilt — see sim_native/CMakeLists.txt)
cd sim_native && cmake -B build && cmake --build build -j
./build/cyberdeck_sim --selftest   # needs SDL2; headless UI sim needs none
```

Details: [firmware/README.md](firmware/README.md).

## Repo layout

```
firmware/      ESP-IDF app — ui.c (terminal + overlays), sshmgr.c (SSH/tmux),
               sshkey.c (on-device identity), ml.c (tailnet + peer discovery),
               prov.c (first-boot wizard), net.c, kbd.c + usbkbd.c (keyboard)
vendor/        board schematic + spec PDFs
patches/       esp_wireguard IDF6 port patch (historical — VPN is MicroLink now)
sim/           legacy LVGL UI sim (superseded by sim_native/)
docs/          design decisions, spike log
shots_final/   UI screenshots
UI.md          full UI specification
```

## Docs

- [docs/design.md](docs/design.md) — board details, architecture decision (bare-metal vs trimmed Linux), keyboard design, USB serial bridge decision
- [docs/spike-log.md](docs/spike-log.md) — build/runtime spike history with measurements
- [docs/perf-memory.md](docs/perf-memory.md) — render-path perf & memory-placement experiments, measured
- [docs/ssh-stability.md](docs/ssh-stability.md) — SSH drop/crash fixes (keepalive, teardown, backpressure) + FreeRTOS run-time stats pitfalls
- [UI.md](UI.md) — screen-by-screen UI specification

## License

GPL-3.0 — see [LICENSE](LICENSE).
