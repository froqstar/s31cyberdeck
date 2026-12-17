# S31 Cyberdeck — design & decisions

## Goal
- Handheld/portable deck: 7" screen, battery, instant-on.
- Log into Linux machines over **SSH**, tunnelled via **WireGuard** for remote use; run stuff there.
- Board = IO only (display, keyboard, network). No heavy local compute.

## Board: Guition JC1060F570C (`JC1060F570C_I_W_Y`)
- **SoC** ESP32-S31NRV16 — 2× RV32 @ 320 MHz, 512 KB SRAM + 32 KB LP SRAM. **Module** ESP32-S31-WROOM-3-N16R16V: 16 MB flash + 16 MB octal PSRAM.
- **Display**: 7.0" IPS 1024×600, 16-bit RGB565 (JD9165 / "generic RGB", timing-only, no init). PCLK **34 MHz**; H 24/160/136, V 1/23/11. Control PCLK 40 / DE 43 / HS 44 / VS 45; data 0,1,4–7,35–39,46,48–51. Backlight **GPIO52** (LEDc).
- **Touch**: GT911, I2C0 @ `0x5d` (no INT → polled). *Deck is keyboard-only; touch unused.*
- **Network**: WiFi 6 + BLE (on-chip radio — the ESP32-S31 integrates the 2.4 GHz Wi-Fi 6 radio/MAC + BT 5.4; the bare-metal firmware drives it via the standard `esp_wifi` API. ESP-Hosted/RCP is only relevant for the Linux fallback path); **native Ethernet EMAC + IP101GR RMII (10/100) + RJ45**.
- **Storage**: microSD (SDMMC 4-bit, GPIO20–25).
- **USB**: 1× FS Type-C (USB Serial/JTAG, GPIO33/34) + 1× HS OTG Type-C (USB2 host).
- **Misc** (schematic-verified 2026-12-09): ES8389 audio + mics + NS4150 → speaker connector CN1 (4-pin); RS485 (MAX485 + J5); `BAT_ADC` + battery connector CN4 (2-pin, BAT+/BAT−); **CN2** = external power + UART0 header (MX1.25 4-pin: VIN→AO3401→USB5V_IN, UART0_TXD/RXD, GND); CN3 = I2C header (4-pin, ES_I2C_SDA/SCL); J4 = protected external header (USB5V_IN + Ao/Bo nets, SMAJ6.5CA TVS + 0.1 A PTCs — function unresolved); BOOT/RESET; RX8025T RTC + coin cell. **No 2×6 H1 GPIO header on the schematic** (earlier claim wrong; CNX lists 2× 4-pin UART — only CN2 found, second one unresolved).
- Sources: `guitionofficial/Guition` board component; CNX article 2026-11-20.

## Two architecture options

### A) Trimmed Linux (`esp32-s31-linux` port)
Boot: ROM → ESP-IDF 2nd stage → loader (hart 0, ESP-Hosted radio) → OpenSBI (hart 1) → Linux (hart 1, PSRAM). Kernel 7.3.7, Buildroot.

**All solved:** dropbear SSH client+server, kernel WireGuard (`CONFIG_WIREGUARD=m` + wireguard-tools + `S42wireguard`), wpa_supplicant WiFi, fbcon+VT terminal, USB HID keyboard.

**Work — 7" board port** (~10 files, same recipe as the JC8048F550 fork): FB region 1200 KiB @ `0x50F40000`, `simple-framebuffer` 1024×600 r5g6b5, PCLK 34 MHz timings, `gpio-backlight` GPIO52, GT911 @ `0x5d`, microSD root (SDMMC 20–25), USB console; DTS + kernel fragment + defconfig + partitions + overlay.

**Kernel cuts** (built-in, unused): `NEW_LEDS`/WS2812, `INPUT_TOUCHSCREEN`+`GOODIX`, `BT` (+`radio_service`), netfilter/conntrack/nftables (if no local FW), `I2C` (if no RTC), `TUN`+`IP_MULTICAST`, `PSTORE` (frees 32 KiB ramoops), `LOGO`.
**Keep:** FB/FBCON/VT, MMC/EXT4, USB+DWC2+PHY, GPIOLIB/PINCTRL, HW_RANDOM, WIREGUARD, ZRAM (tuned `ZSMALLOC_CHAIN_SIZE=4`), SERIAL_ESP32, watchdog.

**Keyboard:** USB → add `CONFIG_USB_HID`+`INPUT_KEYBOARD` (trivial). UART → small uinput daemon (`INPUT_UINPUT`+`INPUT_KEYBOARD`).

**RAM:** MemTotal ~10 MiB (1200 KiB FB reserved); idle MemAvailable 2.3–3.3 MiB; SSH+WG+WiFi ≈ 1 MiB class → **fits with margin**. (Korvo-1 runs a full desktop on 10.7 MiB.)
**Tailscale: NO** (≥25 MiB RSS vs ~10 MiB total) → use WireGuard.
**Boot:** seconds. **Power:** OK (`NO_HZ_IDLE`, backlight off).
**Precedent:** `ZGQ-inc/esp32-s31-linux-jc8048f550` fork (5" board, hardware-verified display/touch/RTC). 7" = same recipe + the deltas above.

### B) Bare metal (ESP-IDF / FreeRTOS)
**Solved:** Guition vendor component (display/touch/SD/backlight via ESP Board Manager), `esp_wifi` (native), lwIP, UART keyboard (trivial task → terminal widget).

**Work / risks:**
- SSH via **libssh2-esp** (mbedTLS; targets esp32/s3, **not s31-verified**; IDF-version-fragile).
- ~~WireGuard via trombik/esp_wireguard~~ → **2026-12-10: VPN = MicroLink/Tailscale** (registry component `camm2325/microlink`; bundles its own WireGuard-lwIP data plane; plain WireGuard dropped — see Spike log 2026-12-10).
- Build the **LVGL terminal** (VT100/escape handling around libssh2 channels).
- USB keyboard would need a custom HID host driver (no built-in class) → **prefer UART**. *(2026-12-15: gap closed — `espressif/usb_host_hid` boot-protocol driver, see Keyboard § below.)*

**RAM:** app ~4–7 MiB of 16 MiB PSRAM; plenty of headroom.
**Boot:** instant (sub-second). **Power:** best (FreeRTOS light sleep). Single purpose-built firmware.
**Terminal widget (research 2026-12-08):** LVGL has NO built-in terminal widget (v9 widgets: label/textarea/span/canvas…) — community VT100 emulators exist (`Lee-Stone/esp32s3-lvgl-terminal` 139★, `token47/esp32s3-vt100emul`, `Mozgi512/Clientre5` SSH terminal on M5Tab5); typical coverage = scrollback + SGR colors + basic cursor, not full xterm. Hermes CLI (per `hermes_cli/main.py`): `--cli` classic line REPL w/ rich ANSI → emulatable (color yes via SGR parser → label/span; no full-screen layout); default TUI = Node/TS app (`ui-tui/`) w/ raw stdin + mouse-mode negotiation + panels → needs xterm-class emulator, skip. Plan: SSH PTY + `hermes --cli` + small ANSI parser. **Hermes TUI feasibility (addendum):** NOT on-ESP32 (Node/Ink app, no V8; JerryScript lacks Node APIs). Remote-render via SSH = possible w/ an "Ink-grade xterm subset" emulator — reqs from `ui-tui/src/lib/terminalModes.ts`: ?1049 alt-screen, SGR 16/256/24-bit (256 ok via downgrade logic), OSC 10/11 default fg/bg (skins), cursor + Ink full-frame redraws, resize; mouse modes mostly disabled at startup (ignore, except wheel→SGR mouse); bracketed-paste/focus/kitty ignored. No community project does this; multi-week build. Alternative: native LVGL gateway client (webapp on 9119) — no emulation, better UX, bigger project.

**Multi-session tmux design (requirement 2026-12-09: multiple tmux sessions, single or multiple machines):** two levels — machine = one `ssh_session` (~28 KB heap), tmux view = one **channel** inside it (`ssh_channel_request_pty_size` + exec `tmux new -A -s NAME`; `-A` = attach-or-create, restores state after deep-sleep reboot+reconnect). Channels share the TCP conn — no extra auth/KEX per tmux session. Multi-machine = N sessions: task-per-session or one task via `ssh_event_add_session`/`ssh_event_dopoll` (server-example pattern). Resize = `ssh_channel_change_pty_size()` per channel (tiled views need per-channel sizes). Keepalive: libssh 0.12 has NO ServerAliveInterval → periodic `ssh_global_request(SSH_GLOBAL_REQUEST_KEEPALIVE)` or TCP keepalive + WG persistent keepalive. RAM trivial (8–10 conns ≈ 300 KB). Cost unchanged: per-channel VT emulator + session-picker UI.

## Keyboard (DIY)
- **Recommended: UART.** Small MCU scans key matrix → emits **USB HID boot keyboard reports (8 B)** over UART1 (115200, 8N1) to the deck's UART header. No USB stack anywhere; OS-agnostic; keyboard MCU sleeps / wakes on key.
  - **Wire protocol = HID boot report (decision 2026-12-09):** byte 0 = modifier bitmask (Ctrl/Shift/Alt/GUI, L+R bits), byte 1 = reserved (0), bytes 2–7 = up to 6 HID keycodes (Usage IDs, Keyboard & Keypad page 0x07; 0 = unused). RP2040 emits a report on every matrix state change; release = keycode drops out → deck side diffs consecutive reports into press/release events. Esc/Tab/Enter/arrows/PgUp/PgDn = 0x29/0x2B/0x28/0x50–0x53/0x4B/0x4E; letters/digits/punct/space direct. De-facto precedent: WCH CH9329 UART→HID keyboard bridge chip ships exactly these reports over serial (datasheet: akizukidenshi.com/goodsaffix/ch9329.pdf; format refs: electricalflux.com/learn-guides/hid-keyboard-device-usb-protocol-matrix-theory, 0xeax.com/hardware/usb/usb-hid-internals).
  - Linux deck: ~50-line uinput daemon (`/dev/ttySx` → `/dev/uinput`; `INPUT_UINPUT`+`INPUT_KEYBOARD`): parses the 8-byte report → HID-usage→Linux-keycode table → `EV_KEY`+`EV_SYN`.
  - Bare-metal deck: FreeRTOS task reads UART → decodes report (diff → press/release) → feeds LVGL terminal widget / `lv_group` key events.
- **USB HID:** only if Linux + hotplug wanted (usbhid trivial; bare-metal HID-host gap; keyboard MCU must be a USB device).
  - **2026-12-15 update — implemented for the bare-metal deck too:** `usbkbd.c` on registry `espressif/usb_host_hid` (boot protocol, subclass 0x01/proto 0x01 interfaces only) on the HS OTG Type-C port; VBUS hardwired to USB5V_IN (no switch). Raw 8-byte reports feed the same decoder as UART (`kbd_feed_report`, shared prev-history + mutex). Source = `CYBERDECK_KBD_SOURCE` menuconfig choice (UART default / USB / both). Caveats: boot protocol = 6KRO; keyboards without a boot interface are ignored (logged).
- **GPIO matrix:** eats ~10 GPIOs (scarce on the 7"); `gpio-keys` on Linux / trivial scan on bare metal.
- **Keyboard MCU (2026-12-09, rev 2 — 14×5):** RP2040 (30 GPIO; Pico breaks out ~28) + 70-key matrix = 14 cols + 5 rows + UART TX = **20 GPIO → fits with margin**. No sleep/wake on the keyboard side: the rail switch power-cycles it (see wake note below). TCA8418 scanner (8×10=80 keys, I²C+INT) too narrow for 14-col matrix. ESP32-C3: wake=reboot, breakout pins too few. BOM: RP2040 board + 70 switches (diodes OPTIONAL — see below).
- **Matrix diodes OPTIONAL (2026-12-09):** the 70× 1N4148 are purely **anti-ghosting**, not for wake. A ghost appears only when **3+ keys are held simultaneously in an L-pattern** (two-in-a-row + two-in-a-column sharing a corner → phantom 4th key); the diode blocks the reverse-current path. 1-key, **2-key combos (Ctrl+C, Shift+letter) and sequential chords never ghost**. Terminal/SSH deck types keys in sequence holding ≤2 → ghosting ~never → **ship a bare diode-less matrix** (simpler, all-perfboard). Keep diodes only if reliable 3+ key rollover is ever needed (gaming/emacs/vim chords). **Wake: unnecessary** — the rail switch power-cycles the keyboard (off in sleep → fresh RP2040 boot ~73 ms on wake), so drop the dormant+GPIO-wake/diode-OR-of-rows scheme; matrix = 14 cols + 5 rows + UART TX = 20 RP2040 GPIOs (rev 2, 14×5 layout).
- **Build constraint (2026-12-09, user): all-breakout, no custom PCB.** Rail switch: discrete P-FET (AO3401-class) + gate pull-up on perfboard, or a load-switch carrier. Note **TPS22910A is a 0.9 mm CSP-4 (WCSP), NOT SOT23-5** — natively not hand-solderable, needs a carrier/breakout module; 2 A continuous, rON ~61 mΩ @ 3.3 V, **active-low** ON pin (matches the "pull-up keeps it off in deep sleep" design: pull ON up → off when GPIO floats; GPIO low → on). Electrically overkill for the <150 mA keyboard but fine. The Guition's **onboard AO3401 (Q1) is dedicated to CN2's VIN→USB5V_IN input stage (+ SMBJ6.0CA TVS D2)** — not reusable for the keyboard without cutting CN2's power path. **The 70-key matrix is the one part that can't be a breakout board.** **2026-12-12 update (user): switches snap into a 3D-printed grid plate, matrix pins soldered freehand to the Pico** — case requirements + model: `docs/case-keyboard-base.md`, `case/keyboard_base_gen.py` (diode-less per above; the perfboard/salvage options are dropped).
- **Layout (rev 2, 2026-12-09 — user: 14×5):** 14×5 grid (7 cols/half), split spacebar (c7|c8 = thumb position), Cherry MX 1u, US-intl ASCII only, no F-keys, no layers. Left half faithful to standard; right half = creative nav block. 14 cols × 19.05 = 266.7 mm key field → case ~273 mm vs 181.8 mm display module (~46 mm stick-out per side); depth 5 rows = 95 mm. 63 keys + 7 blank cells (·) = 70.
  ```
  `    1    2    3    4    5    6  |  7    8    9    0    -    =    Bksp
  Tab  Q    W    E    R    T    Y  |  U    I    O    P    [    ]    \
  Esc  A    S    D    F    G    H  |  J    K    L    ;    '    Ent  ·
  LSft Z    X    C    V    B    N  |  M    ,    .    /    PgU  ↑   PgD
  Ctrl LSup LAlt ·    ·    ·    Spc | Spc  ·    ·    ·    ←   ↓   →
  ```
  - Left = standard block (` 1-6 | Tab QWERTY | Esc ASDFGH | LSft ZXCVBN | Ctrl LSup); only deviations: number row splits 6/4, Caps→Esc.
  - Right nav = bottom-right 2×3: inverted-T arrows (↑ above ↓), PgU/PgD flanking ↑. All required keys present: arrows, PgUp/PgDn, LCtrl/LSuper/LAlt/LSft, Esc/Enter/Tab/Bksp, split space. No right modifiers (user 2026-12-17: right Ctrl/Alt/Super omitted). HID usages for the modifier row: LCtrl 0xE0, LAlt 0xE1, LGUI 0xE3 → modifier bits 0x01/0x04/0x08.
- **TODO (schematic check 2026-12-09, partial):** backlight GPIO52 ✓ (LCD_PWM → R69 0R → MP3202 EN, R72 10K pulldown); USB OTG routing ✓ (HS port D± = USB1P1_P/N, FS = ESP_USB_P/N; both VBUS = USB5V_IN direct); battery/charge ✓ (CN4 + IP5306, 2.1 A); touch RST — schematic has TOUCH_RST/TOUCH_INT nets but the BSP yaml leaves them unused (polled) → moot for a keyboard-only deck. **Open:** keyboard UART header (CN2 = VIN + UART0; UART1 nets `TX1_1` exist on the sheet but no identified header); free RTC-domain GPIO for the reed switch.

## Decision
- **Lean: bare metal** IF the s31 spike passes (libssh2-esp + esp_wireguard build & run on esp32s31 / IDF ≥ 6.1) — instant-on + battery are the cyberdeck point, the vendor component makes the display trivial, UART keyboard is trivial on FreeRTOS.
- **Fallback: trimmed Linux** — SSH/WG/terminal/keyboard all solved & verified-pattern; more effort on the board port but lower risk; boot-seconds is acceptable.
- Decide after the spike.
- **2026-12-08 update:** libssh2-esp fails on IDF 6.x (mbedTLS v4) — SSH is solved via **david-cermak/libssh** (server + client API, builds on s31). esp_wireguard fails as-is but **builds on s31 after a small port** (Spike log + `patches/`). → bare-metal spike passes at **build level** for both SSH and WireGuard; runtime session + tunnel verification pending hardware. Lean (bare metal) is viable again; final call pending.
- **Decision (2026-12-09, user): bare-metal = preferred approach, currently followed.** Trimmed Linux demoted to backup / technical PoC. tmux works on both paths (server-side session; deck = SSH client + VT terminal; LVGL VT100 subset handles `tmux attach` redraws). mosh = custom MSP/UDP client work, skip unless roaming/latency hurts.
- **2026-12-10 update (VPN):** plain WireGuard replaced by **MicroLink** (Tailscale-compatible client, `camm2325/microlink` v2.3.0, MIT + BSD-3-Clause bundled wireguard-lwip): per-device tailnet address, NAT traversal (DISCO/STUN), DERP relay, Headscale via `CONFIG_ML_CTRL_HOST` — no static peers/port-forwards. esp_wireguard port patch kept for history (`patches/`). Spike log 2026-12-10.

## USB device access — decision 2026-12-09
Goal: plug a USB gadget into the deck → usable from the host machine the deck SSHes into.
- **Chosen: serial-only, cdc2net-style TCP bridge.** Deck enumerates the attached gadget as USB host (native CDC-ACM + CH34x/CP210x/FTDI VCP drivers, IDF component registry) and streams the byte pipe over TCP (:2329); the host side maps socket→pty (`socat`) → shows up as `/dev/ttyUSB*` → flash/console of attached boards works as if local. Model: `tostall/cdc2net` (ESP32-S3, ser2net-style raw TCP, multi-client fan-out + RFC2217 there).
- **Dropped: generic USB/IP.** Works on the Linux-deck path (kernel `usbip_core`/`usbip_host` + `vhci_hcd` on the host, tunneled via `ssh -R 3240:localhost:3240`), but bare-metal would need a full USB/IP server ported to the S31 host stack (precedents: `pldrobot/ESP32S3-USBIP-Server`, `adafruit/esp-usbip-bridge` — ESP32-S3 only, full/low-speed, incomplete). USB/IP is chatty (every URB = a network round-trip) — wrong tool for the handheld serial use case. Revisit only if a non-serial USB device is ever needed.
- Scope: serial bytes only (flash/console), not generic USB passthrough. Transport = the deck's network link (WiFi; Ethernet EMAC available) — no USB cable deck↔host.

Perf/memory measurements (render-path time breakdown, placement experiments, measurement infra): `docs/perf-memory.md`.
