# S31 cyberdeck firmware (bare metal, ESP-IDF 6.1.1 / LVGL 9.6.0)

Thin-client cyberdeck for the Guition **JC1060F570C** (ESP32-S31, 7" 1024x600).
Board = IO only: SSH + tmux views to Linux machines, everything else remote.
See `../README.md` (project) and `../UI.md` (UI design) for the full context.

## Build

ESP32-S31 is a **preview** target in IDF 6.1 → every `idf.py` command needs
`--preview`:

```sh
source ~/hermes/esp/esp-idf-v6.1.1/export.sh
cd firmware
idf.py --preview set-target esp32s31
idf.py --preview bmgr -b jc1060f570c     # generates components/gen_bmgr_codes/
idf.py --preview build
idf.py --preview -p /dev/ttyACM0 flash monitor   # UART fallback — OTA is the
                                                 # normal loop: ./tools/ota.sh
```

Re-run `bmgr` after changing anything under the board YAML; re-run `set-target`
only when switching chips (delete `build/` + `components/gen_bmgr_codes/` first).

**Flashing:** the deck is dual-bank (2026-12-27) — normal updates are OTA over
the tailnet (`./tools/ota.sh`, no password; see §OTA below). UART
(`idf.py flash`) is the fallback when OTA breaks or the partition table
changes: it always writes `ota_0`, so if otadata points at `ota_1` erase it
(`esptool erase_region 0x14000 0x2000`) or push one OTA round-trip.

**Status: full build green** (2026-12-10): all modules compile, `cyberdeck.bin`
≈1.9 MB. Since the first green build: SSH auto-reconnect with backoff (tabs
survive a dropped session), command/event queues moved to PSRAM, `tmux ls`
made non-blocking (incremental read, never stalls the host task). Terminal
scrollback was removed for drawing headroom and is a **future feature**
(`term_scroll` is a no-op; the Shift+↑/↓/PgUp/PgDn wiring stays). 2026-12-10 (later): plain
WireGuard stub replaced by **MicroLink/Tailscale** (`ml.c`, component
`camm2325/microlink` 2.3.0) + on-screen **tailnet pairing QR** (LVGL
`lv_qrcode`) — build green, `cyberdeck.bin` 2,218,544 B, microlink +
wireguard + qrcode symbols linked. 2026-12-10 (later): device-password
**lock screen** — on every boot while a password is in NVS, a fullscreen
masked-password field (`ui.c`) consumes all keyboard input until Enter
confirms it (wrong → field clears; correct → normal UI); wake hook
`ui_lock_show()` for the future power manager, boot check in `ui_init`.
2026-12-11 (later): **on-device SSH identity + tailnet host auto-discovery** —
`sshkey.c` (ed25519 generated on first use, private key base64 in NVS,
in-memory `ssh_userauth_publickey`, one retry on cold connect), host list fed
at runtime from the MicroLink peer table (`sshm_set_hosts`), pubkey panel
behind the top-bar key icon (QR + text line), empty-host hint in the
dropdown. Build green, `cyberdeck.bin` 2,222,464 B.
Verified headless in `sim_native` (locked / typed / wrong / unlocked;
empty/populated host dropdown; pubkey panel; real SSH selftest against local
sshd + tmux) + build green. Remaining warnings are non-blocking (LVGL
`lv_obj_add_flag` → `lv_obj_set_hidden`, `lv_list` → flex column). 2026-12-14:
**first hardware run** (JC1060F570C attached, ESP-IDF 6.1.1): two boot blockers
fixed — `net.c` never created the default event loop (`esp_event_handler_instance_register`
→ `ESP_ERR_INVALID_STATE` → abort loop), and the `sys_evt` task stack
(IDF default 2304) overflowed in `on_wifi_event` → `CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE=6144`.
Backlight default lowered to 40% (duty 409/1023). Board now boots clean: WiFi
idle (no network configured), `display up 1024x600 rgb565`, first-boot wizard
rendering. **Touch wired 2026-12-14**: BMGR `lcd_touch` (GT911, I2C 0xba,
polling — no INT GPIO) → `esp_lv_adapter_register_touch`; buttons/tabs/dropdown
rows use `LV_EVENT_CLICKED`, textareas focus on click — verified working on
hardware. Non-fatal: LVGL full-screen buffer alloc failed under the default
TRIPLE_PARTIAL (1.2 MB internal-RAM partial buffer) → now DOUBLE_DIRECT (dirty
regions rendered in place into the panel FBs, PSRAM), no fallback; keyboard RX
GPIO still unresolved.
USB-only power drops off the bus intermittently — battery/powered hub advised.
2026-12-15: **USB HID keyboard** (`usbkbd.c`, registry `espressif/usb_host_hid`
1.2.1 on the vendored `espressif/usb` 1.6.1 host stack) — boot-protocol reports
from any keyboard on the HS OTG Type-C port feed the existing decoder via
`kbd_feed_report()`; `CYBERDECK_KBD_SOURCE` menuconfig choice (UART default /
USB / both), `sdkconfig.defaults` now selects USB. Build green, `cyberdeck.bin`
2,308,240 B (72% of app partition free). 2026-12-15 (on-target, Apple
05AC:024F): three fixes — (1) `root_port_unpowered` must stay false (it gates
`hub_root_start()` itself, not just a GPIO; true → root hub never starts → no
enumeration), (2) key repeats: Apple shuffles 6KRO slots between reports →
positional diff re-emitted → `handle_report` now uses set membership,
(3) WiFi: `esp_wifi_connect()` while associated returns ESP_OK then stalls
the state machine silently → `net_connect` disconnects explicitly and waits
for the STA_DISCONNECTED event (2 s cap) before reconnecting; retry timer
guards against reconnect-while-associated. Also fixed a pre-existing boot
bug: `sshm_next_event` returned instantly while sshm was deferred (wizard
state) → `ui_task` spun at priority 4 → IDLE starved → task WDT reboot loop
(~30 s); it now yields. And the wizard's "connection failed" despite a real
L2 connection: the default STA netif was never created (`esp_netif_init` only
inits the layer) → no DHCP → no IP → no GOT_IP; `esp_netif_create_default_wifi_sta()`
(now before `esp_wifi_init`) fixes it — verified: `got IP` 3.2 s after boot.
Verified: boot clean, keyboard types without repeats, WiFi reconnect ~400 ms,
DHCP/IP up. 2026-12-15 (tailnet): join panicked at WG netif bring-up —
IDF 6.1 `netif_callback_fn` reads `netif->state` as `esp_netif_t`
(microlink#48, open upstream); workaround `CONFIG_LWIP_PPP_SUPPORT=y`
flips `LWIP_ESP_NETIF_DATA=1` → callback skips the WG netif. Verified:
deck joined tailnet (100.105.115.66, 11 peers, WG handshakes direct+DERP),
wizard completed, ed25519 identity generated. Drop the workaround when
microlink ships a fix. 2026-12-15 (SSH first-connect): four gates between
tap and session, each with its own failure — (1) libssh parses
`~/.ssh/config` via `$HOME`/getpwuid, neither exists on bare-metal newlib →
"Failed to process system configuration files": `sshm_init` sets `HOME=/`
and sessions pass `SSH_OPTIONS_PROCESS_CONFIG=false`; (2) `ssh_options_apply`
expands sshdir the same way → same fix; (3) libssh's `port/idf_compat.h`
aliases `NI_NUMERICHOST` to lwIP's `AI_NUMERICHOST` (0x04) but espressif's
sock_utils `getnameinfo()` only accepts the POSIX 0x1 → `EAI_BADFLAGS` →
"getnameinfo failed: Success" before any TCP: patch the alias to 0x1
(`tools/patch_managed_components.sh` re-applies it after a component
refetch — managed_components is gitignored); (4) first tap then panicked:
the ssh task's 12 KB stack overflowed in libssh's known_hosts read (two
8 KB `MAX_LINE_SIZE` buffers stacked) → TLSF assert / stack protection
fault → `TASK_STACK` 32 KB. Then the dropdown hung past connect: tmux
writes "no server running" to **stderr**, and libssh's
`ssh_channel_is_eof()` stays false while *any* stream has unread data —
the unread stderr wedged every EOF check → drain stderr before the checks
(listing + tab loops); plus a 10 s cap on a listing so a wedged command
errors instead of hanging. Verified: listing completes in 40 ms, SESSIONS
event reaches the UI.

## Configuration

`idf.py --preview menuconfig` → **Cyberdeck**:
- SSH user + peer-prefix filter (hosts are discovered at runtime from online tailnet peers),
- default WiFi SSID/pass (saved as a known network on first boot),
- keyboard UART number + RX GPIO,
- battery ADC GPIO,
- Tailscale (MicroLink): auth key / device name / control plane / DERP region
  under **MicroLink V2 Configuration** (empty auth key → interactive-login URL
  in the log once). With no saved pairing, a **QR panel** ("tailnet pairing")
  shows on screen at every start until paired (scan with a phone → approve →
  device joins by itself; keys persist in NVS).

Hosts are discovered at runtime from online tailnet peers (no hardcoded list);
each is reached as `CONFIG_CYBERDECK_SSH_USER` using the deck's own ed25519 key
(generated on first boot, private key in NVS, pubkey pasted into each host's
`authorized_keys`). Host-key verification is off — tailnet membership is the
trust boundary. Known WiFi networks are stored in NVS and manageable from the
UI (WiFi picker: connect/forget).

## OTA over the tailnet

Dual-bank flash (`partitions.csv`: `otadata` + two 7.9 MB `ota_0`/`ota_1`
slots, NVS offsets unchanged) + MicroLink's config HTTPD
(`CONFIG_ML_ENABLE_CONFIG_HTTPD`, `CONFIG_ML_CONFIG_HTTPD_OTA`,
`CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE`). `POST /api/ota` on the deck's VPN
address streams a new image into the inactive bank (chip + SHA-256 checked),
sets it bootable and restarts; the image is kept only once MicroLink
reconnects within 300 s (`ML_OTA_ROLLBACK`), otherwise the bootloader rolls
back. Push from a tailnet machine:

```sh
cd firmware && ./tools/ota.sh            # build + push to 100.105.115.66
```

Password: **auth off by default** — the deck runs patched MicroLink
(`http_pw_init`: empty `ML_CONFIG_HTTPD_PASSWORD` ⇒ no password generated,
`http_guard_ct` skips the 401; re-apply after a component refetch with
`tools/patch_managed_components.sh`). The server answers only on the deck's
own tailnet IP, so tailnet membership is the trust boundary. Setting
`CONFIG_ML_CONFIG_HTTPD_PASSWORD` re-enables Basic auth (stash in
`~/.config/cyberdeck-httpd-password` or `$ML_HTTP_PASSWORD`). `GET /api/status`
reports `fw_version` (git describe at build time), `fw_partition` and state.
**Migration done 2026-12-27** (factory layout → dual-bank, one UART flash
from froqpad over the onboard USB-JTAG): boots `ota_0` on the new table,
NVS intact, first push verified `ota_0 → ota_1`. UART is fallback only —
note: a plain `idf.py flash` always writes `ota_0`; if otadata points at
`ota_1`, erase otadata (`esptool erase_region 0x14000 0x2000`) or push one
OTA round-trip. Details: [docs/ota-feasibility.md](../docs/ota-feasibility.md).

## Architecture

| Module | Role |
|---|---|
| `display.c` | BMGR `display_lcd` (generic RGB 1024x600) + `esp_lvgl_adapter` + backlight (LEDC ch1, GPIO52) with brightness API (`display_set_brightness_pct`/`display_step_brightness`, 10–100 % in 10 % steps, top-bar −/+ buttons) |
| `ui.c` | Port of `sim/main.c`: top bar, panes, tab bars, dropdowns, WiFi picker, split toggle; per-tab terminal font size (top-bar −/+, 12–20 px, re-grid + PTY resize) |
| `term.c` | VT100-subset terminal: cell grid + `lv_draw_label` renderer (SGR 16/256/24-bit, cursor, ?1049 alt screen, scroll region, pseudo-bold) + pre-rendered procedural glyph masks (scrollback: future, `term_scroll` no-op) |
| `sshmgr.c` | Runtime host list (fed from tailnet peers via `sshm_set_hosts`, cap `SSHM_MAX_HOSTS`), one libssh session per host, one channel per tmux view (`tmux new -A -s NAME`); in-memory pubkey auth (`ssh_userauth_publickey`), one retry on cold connect; per-host command queue + shared event queue (PSRAM-backed); auto-reconnect with backoff; non-blocking `tmux ls` and `tmux kill-session -t '=NAME'` (exact match); keepalive |
| `sshkey.c` | On-device SSH identity: ed25519 keypair generated on first use, private key persisted base64 in NVS (never leaves the deck); exports the `authorized_keys` line for the pubkey QR panel; `sshm_init` loads it |
| `kbd.c` | UART keyboard: 8-byte HID boot reports → diff → press events → LVGL keys (overlay mode) or terminal bytes (terminal mode) |
| `net.c` | WiFi STA (native on S31), scan/RSSI for the picker, known networks in NVS, battery ADC |
| `ml.c` | MicroLink (Tailscale) glue: init + start on first WiFi IP, state logging, `ml_pairing_url()` for the on-screen pairing QR (LVGL `lv_qrcode` panel, ui_task polls 2 s); peer table → host list (`sshm_set_hosts`, online peers only, `CONFIG_CYBERDECK_PEER_PREFIX` filter) |

Threading: libssh sessions are touched only by their own task (per-session
calls are not thread-safe); UI mutations run in `ui_task` under
`esp_lv_adapter_lock`; LVGL callbacks run in the adapter task.

## Fonts

`main/fonts/` = lv_font_conv output (bitmap, embedded — no runtime TTF parsing):
- `spleen16.c` — Spleen 8x16 @16px, 1bpp (UI + single-view terminal, 128 cols)
- `spleen12.c` — Spleen 6x12 @12px, 1bpp (split-view terminal, 85 cols ≥ btop's 80)
- `spleen14.c` / `spleen18.c` / `spleen20.c` — the 8x16 outlines rasterized @14/18/20px
  (uniform 0.875/1.125/1.25 scale → 7x14/9x18/10x20 cells); the per-tab
  font-size steps (top-bar −/+, `TERM_FONTS[]` in `ui.c`), 1bpp, range 0x20-0x7e
- `mdi.c` / `mdi_big.c` — Material Design Icons subsets @20px / @30px (top bar), 4bpp (split/arrows/plus/wifi/minus/key/brightness)

Regenerate with `npx lv_font_conv` (see `../UI.md` §2 for codepoints).

**Pitfall (fixed 2026-12-10):** lv_font_conv `--format lvgl` emits RLE-compressed
glyph bitmaps (`.bitmap_format = 1`). LVGL only decodes those when
`LV_USE_FONT_COMPRESSED` is on; with it off, `lv_font_fmt_txt.c` refuses the glyphs
and every MDI icon renders blank. Fix = enable compression, NOT flip the flag:
- firmware: `CONFIG_LV_USE_FONT_COMPRESSED=y` (sdkconfig.defaults.app).
- sim: `LV_USE_FONT_COMPRESSED 1` (sim_native/lv_conf.h).
After regenerating a font, keep `.bitmap_format = 1` and compression enabled.

## TODO / open hardware items

- Keyboard UART RX GPIO unresolved (schematic: `TX1_1` nets exist, no identified
  header) — set `CYBERDECK_KBD_UART_RX_GPIO` once known; firmware no-ops without it.
- `BAT_ADC` GPIO + divider unknown — voltage label disabled until configured.
- Runtime verified on-target 2026-12-15/16 (WiFi, tailnet join, SSH pubkey
  auth, USB keyboard — see `../README.md` Status). Still open: NVS key
  round-trip across reboot, terminal scrollback (future feature —
  `term_scroll` no-op), keyboard UART RX GPIO.
- Host-key checking is off **by design** — tailnet membership is the safety
  net; no known_hosts store (explicitly not wanted).
- ~~**Initial provisioning flow**~~ — **done 2026-12-10**: 3-page first-boot
  wizard (identity → WiFi → tailnet QR) shown while device name / password /
  pairing are missing from NVS (`main/prov.c`); Done closes only once the
  tailnet is joined; `sshm_init`/`ml_init` deferred until then. Verified
  headless (`sim_native`) + on-target.