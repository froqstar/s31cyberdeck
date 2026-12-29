# S31 Cyberdeck — UI Design

Bare-metal path (ESP-IDF + LVGL v9, 1024×600 landscape). Deck = IO only; all work happens in tmux sessions on remote hosts. This doc defines the session-management UI and the LVGL widgets behind it.

## 1. Concepts

| Concept | Meaning |
|---|---|
| **Host** | Remote machine **discovered at runtime** from the tailnet peer table (online peers only, optional `CONFIG_CYBERDECK_PEER_PREFIX` allowlist). Shown by **short hostname** (tailnet domain stripped, e.g. `host` not `host.tailnet.ts.net`); SSH connects by VPN IP. One SSH user for all hosts (`CONFIG_CYBERDECK_SSH_USER`); the deck signs in with its own on-device ed25519 key (§3.8). No credential input fields; the host list changes with tailnet membership, not re-flash. |
| **SSH connection** | One libssh session per host. Ref-counted: lives as long as ≥1 open tmux view references it. |
| **Tmux view** | One `ssh_channel` inside a host's SSH connection running `tmux new -A -s NAME` (attach-or-create). **One tab per tmux session** — multi-attach not allowed (see §6). |
| **Tab** | One tmux view shown in one pane's tab bar. |
| **Pane (view)** | Full screen (single mode) or half screen (split mode). Each pane has its own terminal area + its own bottom tab bar. |

## 2. Layout

```
Single view (1024×600)              Split view (2× 512×600)
┌──────────────────────────┐        ┌───────────┬───────────┐
│ [⫿][◀][▶]    net ← RSSI │        │ [⫿][◀][▶] │           │
│                          │        │ terminal  │ terminal  │
│      terminal area       │        │           │           │
│                          │        ├───────────┼───────────┤
├──────────────────────────┤        │ tab | [+] │ tab | tab │
│ tab1 │ tab2 │ … │ [+]    │        │     ↑     │     ↑     │
└──────────────────────────┘        │ per-pane  │ per-pane  │
                                    │ tab bars  │ tab bars  │
                                    └───────────┴───────────┘
```

- **Top bar** (~37 px, spans full screen width, square corners): below it a 5 px **black** strip separates it from the terminal views (was 10 px grey).
  - Left: **split toggle** button (~32×32), then **◀ / ▶ arrow buttons** right of it.
  - Arrows move the active tab: one position left/right within the current view's tab list; when the active tab is already at the start/end of the current view's tabs, the arrow moves it to the other view's tab list (end/beginning there). No-op in single mode at the edges.
  - Far right: **brightness** buttons — MDI `minus` U+F0374 (dim) / `plus` U+F0415 (bright), 10 % steps 10–100 % (backlight LEDC duty, `display.c`) — with the current **percent** label between them; left of those the **font size** buttons (same −/+ glyphs, size label `16px` between) stepping the **selected tab's** terminal font through 12/14/16/18/20 px (re-grid `term_set_grid` + `sshm_resize_tab` PTY resize; persisted per tab in the session log, §3.10; `--` when no tab is selected), then the **battery voltage** as plain text (e.g. `3.9V`, 1S pack), and the **key** icon (MDI `key` U+F0306 → SSH public-key panel, §3.8) at the very right edge. Left of those: **network name** label as `ssid/ip` (WiFi name + LAN IPv4, not the tailnet IP) and the **WiFi percent** `WiFi NN%` (one space after `WiFi`; linear from RSSI: −100 dBm → 0 %, −50 → 100 %; `WiFi --` when disconnected; clickable → opens the WiFi picker, §3.6), right next to the CPU/PSRAM load label `CPU a/b% RAM p%`.
- **Tab bar**: bottom of each pane, fixed height ~40 px. Tabs left→right, **plus button rightmost**. When the bar is full, the plus button is hidden (no overflow scrolling).
- **Terminal area**: remainder of the pane (below top bar, above tab bar).
- **Theme**: dark grey (background `#24262a`, panels `#2e3238`, buttons `#3a4046`, terminal `#000000` (pure black)), white text/icons, neon green `#39ff14` only for: panel borders, dialog action buttons (Create, plug), and the **active view outline** (§3.4). Active tab: black bg merging with the terminal, no accent underline. **Top bar: plain black (`#000000`) bg**; its glyph buttons use the same black so the bar reads uniform. **Split mode: no divider** — the two terminals touch (flex gap 0). Tab bar keeps the grey bg.
- **Flat design**: no shadows anywhere, all corners square (radius 0). Icon buttons have **no background at all** (top bar glyphs + tab-bar plus, glyphs centered in the bar); all other buttons, tabs, panels and rows are flat square fills.
- **Font**: **Spleen** pixel monospace (BSD-style license, fcambus). UI + single-view terminal: 8×16 grid → 128×31 cells. Split-view terminal: 6×12 grid → 85×44 cells, because btop needs ≥80×24 in a 512 px pane (btop `Term::get_min_size`; community-stated minimum 80×24, preferable 100×30). 8×16 in split would give only 64 cols → too small. PTY size per channel follows the pane grid (`ssh_channel_change_pty_size()`). Terminal font size is **per tab** (top-bar −/+, 12/14/16/18/20 px): new tabs default to 16 single / 12 split; 14/18/20 are the 8×16 outlines rasterized at 0.875/1.125/1.25 scale (7×14/9×18/10×20 cells).
- **Icons**: **Material Design Icons** (MDI, Apache 2.0, Pictogrammers) shipped as an **embedded bitmap font** (`mdi.c`, pre-generated with `lv_font_conv` from the MDI TTF — **no runtime TTF parsing**; `tiny_ttf` is only the legacy `sim/`), 20 px; the top-bar icons use a 30 px variant (`mdi_big.c`, `font_mdi_big`, same glyphs) and are vertically centered in the bar: split toggle = `view-split-vertical` U+F0BCC, tab-move = `arrow-left` U+F004D / `arrow-right` U+F0054, plus = `plus` U+F0415, wifi-forget = `minus` U+F0374, ssh key = `key` U+F0306, brightness = `minus`/`plus` U+F0374/U+F0415 (dim/bright, same glyphs as wifi-forget/plus, §2 top bar). MDI codepoints sit in plane 15 (U+F0000+) → label text must use **4-byte UTF-8**.
- Deck is keyboard-only (GT911 touch exists but unused) → no touch gestures anywhere; everything also reachable via keyboard shortcuts (future).

## 3. States and flows

### 3.1 Boot (empty state)
- Single mode: screen otherwise blank; bottom tab bar shows **only the plus button**.
- Split mode active with no sessions: each pane shows blank terminal + tab bar with **only its plus button**.

### 3.2 New-session flow (plus button)
1. Click **+** in a pane → dropdown overlay opens in that pane, listing **hosts** discovered from the tailnet (online peers). Empty list → two centered hint labels instead of an empty list ("no tailnet peers yet" / "join tailnet, then reopen"); no tab, no error dialog.
2. Select a host → deck opens the SSH connection if none exists for that host; dropdown switches to that host's **tmux sessions** (`tmux ls`). Shows "connecting…" meanwhile; on failure → error dialog, no tab, dropdown stays/closes per error.
3. Select a tmux session → opens a **terminal tab** in the pane whose + was clicked, attaches the channel. Dropdown closes. If that tmux session is already open in another tab, the existing tab is activated instead (no second channel).
4. **Plug button** at the bottom of the dropdown: prompts for a **new tmux session name** — a small prompt (inline in the dropdown or a small `lv_window`) where the name is typed on the physical keyboard, confirmed with Enter. Then `tmux new -A -s NAME` → new tab. Esc cancels.
5. Same flow works per pane in split mode (each + opens its own dropdown in its pane).

### 3.3 Tab behaviour
- Click **inactive tab** → it becomes the pane's active view.
- Click **active tab** → **closes the tab**: tmux tabs open a confirm panel —
  **Detach** (default, Esc) keeps the session running, **Detach + kill** also
  runs `tmux kill-session` (queued before the channel close, so the kill
  survives a last-tab disconnect); plain shell tabs close silently.
- In split mode only **one tab at a time** is active (green) across both panes: clicking a tab in the other pane deactivates the previously active one, so clicking it again **re-selects** it instead of closing it. Each pane keeps showing its own tab until another tab is picked in that pane.
- When the **last tab of a host** closes (across all panes) → the SSH connection to that host is dropped. While ≥1 tab remains, the connection stays.
- Closing the **shown tab of a pane** falls back to the next tab of that pane (right neighbour, else the last one before it) and shows its content immediately — the pane never stays black until the next click. The fallback tab becomes selected; an emptied pane goes blank.

### 3.4 Split toggle
- Icon toggles single ↔ split.
- Tab rule: entering split → all existing tabs stay in the **left** pane, right pane starts empty (+ only); toggle-off → all open tabs merge back into one single tab bar. Nothing is closed by toggling.
- **Active view outline**: one continuous 2 px neon-green line around the
  active pane's terminal **and its selected tab**: a rounded rectangle (corner
  r 10, concave notch corners r 6) that dips down at the selected tab and
  wraps it — the tab's black bg merges with the terminal, so view and tab read
  as one shape. Implementation: a single `lv_draw_line` polyline (corners are
  90° arcs sampled through fixed-point sin/cos tables) drawn in the pane's
  `LV_EVENT_DRAW_POST` (after the terminal + tab-bar children); the selected
  tab's button is tracked in `rebuild_bar` (`sel_tab_btn`), panes are
  invalidated from `update_active_pane()`. Follows the selection across panes
  in split mode (only the selected tab's pane is outlined) and updates on tab
  click, ◀▶ arrows, Ctrl+Tab and split toggle. Replaces the old 3 px active-
  pane line (the `pane_line` strips stay, hidden). The line carries a
  **diagonal gradient** (neon purple `#c014ff` top-left → red-leaning orange `#ff8a1a`
  bottom-right) derived from global coords `(x+y)/(W+H)`; the line dsc takes
  one color per call, so the path is chunked into ~24 px pieces
  (`OUTLINE_CHUNK`, long straight segments split at chunk boundaries) and each
  chunk colored at its midpoint — chunks share boundary points, joins sealed.
  The termbox carries 5 px
  internal padding (`TERM_PAD`) so terminal content stays clear of the stroke;
  `term_grid_font` measures the termbox **content** box accordingly.

### 3.5 Keyboard
- Physical UART keyboard → LVGL `lv_group` focus routing for interactive elements (dropdown rows, tabs, buttons, the tmux-name prompt, the WiFi password field). UART wire format = 8-byte USB HID boot report (README → Keyboard); deck decodes reports to key events. No credential input — hosts are discovered from the tailnet peer table at runtime and the deck signs in with its own on-device SSH key (§3.8); the only text prompts are the new-tmux-session name and the WiFi password.
- **Shortcuts (terminal mode)**: decoded in `kbd.c` before the terminal bytes — overlay/prompt/lock mode swallows them first (the lock field can't be hijacked). **Super+L** → lock screen (§3.7; no-op without a stored password), **Ctrl+T** → new-tab dropdown in the focused view (same as the pane's `+`), **Ctrl+W** → close the selected tab (tmux → detach-vs-kill prompt, shell → silent), **Ctrl+Tab / Ctrl+Shift+Tab** → cycle the focused view's tabs with wrap, **Alt+Tab** → focus the other view (split mode only; Ctrl+T/W/Tab then act on the focused pane — empty pane focuses with nothing selected). Boot-protocol reports carry no auto-repeat: one step per tap. Trade-offs: Ctrl+T/W never reach the shell (readline Ctrl+W dies); AltGr+Tab falls through (Ctrl+Alt chords excluded from the Ctrl branch).
- **Future: split-toggle shortcut; non-tmux (plain) SSH sessions** alongside tmux views. (Shipped: delete tmux session from the picker + detach-vs-kill prompt on tmux tab close (§3.3); brightness control top-bar −/+ buttons, LEDC duty, NVS-persisted; CPU/RAM load in the top bar; **terminal scrollback** — see §3.9.)

### 3.6 WiFi picker (click on the WiFi symbol)
- Dialog lists the scanned networks. Known networks show a **minus** button at the right → forget (drops the network from the known list; dialog reopens with the updated list).
- Click a **known** network → connect attempt (top-bar SSID label updates).
- Click an **unknown** network → **password dialog**: SSID label, password `lv_textarea` (password mode), Connect/Cancel pinned to the bottom. Connect → stores the network as known and connects.

### 3.7 Device password lock (boot / wake)
- If a device password is stored in NVS (provisioning, §3.1 wizard), every boot shows a **fullscreen lock screen** before the UI: a grey ring with one lit 23% (83°) accent segment — no text field, no mask, nothing that leaks the password length. The ring starts empty; the first keypress lights the first segment.
- Every keypress (chars **and** backspace alike) jumps the lit segment to a new random angle: keystroke feedback with zero information about count or position. The chars themselves live in an invisible one-line `lv_textarea` (input sink, password mode, printable-ASCII accepted chars) that stays focused; Enter verifies against NVS.
- All keyboard input is consumed by the lock field (kbd overlay mode + dedicated LVGL group; the indev points at the lock group, so no UI widget or terminal can receive keys). Wrong password + Enter → the field clears (segment stays lit); correct + Enter → the lock closes and the normal UI takes over.
- Wake from sleep calls `ui_lock_show()` (same screen, idempotent); deep sleep reboots → the boot check covers it. The provisioning wizard takes precedence while provisioning is incomplete. Every `lock_open()` resets the ring to empty — the unlock session's segment must not survive into the re-lock.

### 3.8 SSH public key (top-bar key icon)
- The deck generates an **ed25519 keypair on first use**; the private key is persisted base64 in NVS and **never leaves the deck** (`sshkey.c`; libssh authenticates in memory via `ssh_userauth_publickey` — no key file, no partition changes).
- The top-bar **key** icon opens a centered panel: QR of the `authorized_keys` line (`ssh-ed25519 <b64> deck@<hostname>`), hint "scan to copy, then paste into ~/.ssh/authorized_keys", plus the raw line as text fallback.
- One key per deck, used for all hosts; add it to each target host once. Regenerating the key = re-adding the pubkey everywhere.
- Host-key verification stays **off** — tailnet membership is the safety net; no known_hosts store (explicitly not wanted).

### 3.9 Terminal scrollback

Per-tab ring buffer of the lines that scroll off the top of the screen
(2 viewport pages, `CONFIG_CYBERDECK_SCROLLBACK_PAGES`, PSRAM ≈ 90 KB/tab at
128×36). Capture is emulator-level (full-screen scroll-off only — partial
DECSTBM regions and alt-screen redraws excluded), so tmux and plain-shell
tabs behave identically; tmux `history-limit`/copy-mode is not involved.

- **PageUp** opens the overlay at the most recent history page (empty ring:
  no-op); **PageUp/PageDown** page by a full viewport; **Home/End** jump to
  oldest/newest. Shift+↑/↓ scroll line-wise.
- While open the view is frozen (live feed keeps filling the ring, no
  repaint); the cursor is hidden.
- **Any other keypress** closes the overlay, returns to the live bottom and
  is delivered to the session (not swallowed). Tab switch closes overlays.
- History is dropped on a grid resize (font change / split toggle).

### 3.10 Session restore

Tabs are tmux views, so session state lives on the remote host — the deck only
needs to remember **which** tabs were open. A persistent tab log (`sess.c`,
NVS namespace `sesskn`) holds one entry per tab: short hostname, tmux session
name (or `shell`), tmux flag, font size. Maintained by event: append on tab
open, remove on tab close (any path — click, Ctrl+W, EOF, failed open), update
on font change. Cap = MAX_TABS (12); duplicate host+session entries collapse.

- **Trigger**: every host-list rebuild (tailnet CONNECTED + peer online/offline
  changes, `ml_hosts_changed()`). Entries whose host is online reopen as a
  **flat list in pane 0** — pane/split layout is not persisted. Entries whose
  host is offline stay logged and retry on the next host-list change.
- **Re-open** goes through the normal add path (`tmux new -A -s NAME`
  attach-or-create): a tmux session that died while the deck was off is
  recreated; a plain-shell tab reconnects. Per-tab font size is restored.
- A restored tab closes through the normal close path and leaves the log.
  Verified in the UI sim (`--restore`): 2 tmux + 1 shell tab on online hosts
  reopen, an offline-host entry stays logged without a tab.

## 4. LVGL v9 widget mapping

| UI element | Widget | Notes |
|---|---|---|
| Root / panes | `lv_screen` + `lv_obj` flex containers | Root = flex column: top bar fixed, content row (`LV_FLEX_FLOW_ROW`, split or single) flex-grow; pane = flex column: terminal `flex_grow`, tab bar fixed 40 px. |
| Top bar | `lv_obj` + `LV_FLEX_FLOW_ROW` | Left cluster: split toggle, ◀, ▶ (`lv_button`s, 30 px icon font); right cluster: CPU/PSRAM load label (`CPU a/b% RAM p%`) + `WiFi NN%` button + SSID `lv_label` (`ssid/ip`, LAN IPv4) + font size −/+ `lv_button`s with the `16px` label between (selected tab) + brightness −/+ `lv_button`s (10 % steps, `display.c` LEDC duty) with the percent `lv_label` between + voltage label + key icon button (§3.8) at the far right; space between via flex. |
| Font size (per tab) | `lv_button` −/+ + `lv_label` (`16px`) | Steps the selected tab's terminal font through the embedded Spleen sizes 12/14/16/18/20 (`TERM_FONTS[]` in `ui.c`): re-measure the grid, `term_set_grid` (content preserved), `sshm_resize_tab` PTY resize. Persisted per tab in the session log (§3.10). `--` when no tab is selected. |
| Tab-move arrows (◀ ▶) | `lv_button` | MDI `arrow-left`/`arrow-right` glyphs (§2). Move active tab within current view's list; at list edge → move to other view's list. Disabled/no-op in single mode at edges. |
| WiFi status | `lv_button` (`WiFi NN%` text) + `lv_label` (`ssid/ip`) | Percent label `WiFi NN%` (space after `WiFi`): linear from esp_wifi RSSI (−100 dBm → 0 %, −50 → 100 %, clamped), `WiFi --` when disconnected; transparent background; click opens the WiFi picker (§3.6). Label = WiFi name + `/` + LAN IPv4 (`net_current_ip`, not the tailnet IP). |
| WiFi picker | `lv_obj` panel + flat rows | Rows: SSID `lv_label` (click = connect if known, else password dialog) + MDI `minus` icon button at the right for known networks (forget). |
| WiFi password | `lv_window` + `lv_textarea` (password mode) + Connect/Cancel | For unknown networks; Connect stores as known + connects; Cancel closes. Button row pinned to the bottom via a flex spacer. |
| Battery voltage | `lv_label` | Plain voltage text at the right edge, no icon (e.g. `3.9V`; 1S pack, 3.0–4.2 V). |
| Terminal | `lv_canvas` + custom VT100 parser | LVGL has **no** terminal widget. Canvas in PSRAM; port Lee-Stone/esp32s3-lvgl-terminal or write a subset parser (SGR colors, cursor, ?1049 alt-screen, resize). Scrollback: per-tab ring of scroll-off lines (2 pages, PSRAM), PageUp/PageDown frozen overlay (§3.9); `--scrollback` sim harness checks capture/FIFO/exclusions/resume. |
| Tab bar | `lv_obj` + `LV_FLEX_FLOW_ROW` | One `lv_button` per tab; label `host:session`, truncated when space is tight; active tab = `LV_STATE_CHECKED` styled differently. When full → plus button hidden (§2). |
| Active view outline | custom draw on the pane (`LV_EVENT_DRAW_POST`) | One `lv_draw_line` polyline: rounded rect around the terminal dipping around the selected tab (§3.4). Screen-space coords, clip = pane bounds. |
| Tab click (switch/close) | `lv_button` `LV_EVENT_CLICKED` | Active → close tab (+ refcount logic); inactive → activate. |
| Plus button | `lv_button` + icon | MDI `plus` glyph (§2), white, transparent background, vertically centered in the bar. Rightmost; hidden when bar is full. |
| Split toggle | `lv_button` in top bar (left) | MDI `view-split-vertical` glyph (§2) — vertical divider reads as left/right panes. |
| Host / tmux dropdown | `lv_window` + `lv_list` | v9 `lv_window` = floating modal panel; `lv_list` gives scrollable rows (`lv_list_btn`), no list border. Content swaps: host list → tmux session list after connect. Empty host list → centered hint labels instead of an empty list (§3.2). Tmux list: header row = back arrow (returns to host picker) + host-name label; session rows carry a **minus** button (kill session, confirm panel first); bottom button reads `new tmux session`. |
| Kill confirm | `lv_obj` panel + Detach/Kill buttons | Shared by picker delete ("kill NAME?" → Kill/Cancel) and tmux tab close ("close NAME?" → Detach default / Detach + kill); Esc = safe action. |
| Plug (new tmux session) | `lv_button` (plug icon) + name prompt (`lv_textarea` in `lv_window`) | Bottom row of the dropdown → small prompt; name typed via physical keyboard (`lv_group` focus), Enter = create, Esc = cancel. **No** `lv_keyboard` (that's the touch keypad). |
| Connection status | small `lv_label` | "connecting…", host state in dropdown header or on tabs. |
| Errors | `lv_message_box` | SSH failure, `tmux ls` failure. |

Sizing notes: top bar 37 px + 5 px black strip, tab bar 40 px; single terminal 1024×528, each split pane 512×528. Canvas buffers sized to cell grid (e.g. 80×24 cells), allocated in PSRAM; per-channel PTY size set via `ssh_channel_change_pty_size()` when a pane's size changes (tiled views need per-channel sizes — already covered in README multi-session design).

## 5. Session lifecycle (summary)

```
+ → host list → SSH connect (refcount 0→1) → tmux list → session → tab (view)
tab close → channel close → refcount−1 → 0 ⇒ ssh_disconnect
```

Keepalives per README: WG persistent-keepalive + periodic `keepalive@openssh.com` global request.

## 6. Open questions

(none)

Resolved: one tab per tmux session, no multi-attach (corner cases avoided); split toggle keeps all tabs left / merges back on toggle-off; tab-bar overflow = hide plus button when full; top bar with split toggle + tab-move arrows + SSID/RSSI; hosts discovered at runtime from tailnet peers (online only) + deck-wide on-device SSH key (§3.8), no credential input fields; new tmux sessions: name prompted via keyboard.

## 7. LVGL simulator (hardware-free UI development)

Use **`sim_native/`** — it builds the *real* firmware UI, not a mock:

- **`sim_native/` (primary):** headless harness compiling the actual `firmware/main/ui.c` (+ `sshmgr.c`, `term.c`, embedded fonts) against stubbed peripherals (`shim/` = FreeRTOS/esp_timer/display, `uistub/` = prov/WiFi/net). Renders one UI state per run to a PPM; no display, no SSH. Source of the spike-log screenshots.
- **`sim/` (legacy):** the original SDL2 interactive *mock* of this document (fake tmux lists, label-mock terminal, tiny_ttf fonts). Superseded by `sim_native/`; kept for design reference + historical `shots*/`. See `sim/README.md`.

`sim_native` build / screenshots:
- Prereq: libssh static lib at `sim_native/libssh-build/src/libssh.a` — build the david-cermak mirror once (header of `sim_native/CMakeLists.txt`).
- Build: `cmake -B build && cmake --build build -j` in `sim_native/`.
- Screenshot: `./build/cyberdeck_sim_ui --png out.ppm [state flags]` → PPM, then `magick out.ppm out.png`. State flags (see `main_ui_sim.c` header): `--prov name,pw`, `--wifi`, `--joined`, `--paired`, `--unlock type|wrong|correct`, `--type`, `--sshkey`, `--hosts n1,n2,…`, `--dd`, `--tabs a,b,c` (single-view tabs, content fed), `-S <seconds>`. The terminal sim (`cyberdeck_sim`) does a **real** SSH run against local sshd (test key + tmux): `--selftest` sends `echo SIM_MARKER_<n>` and scans the terminal output.

Pitfalls found while building it (apply to the firmware too):
- LVGL's `lv_conf_template.h` content is wrapped in `#if 0` — flip to `1`.
- SDL driver headers are NOT pulled in by `lvgl.h` — include `lvgl/drivers/sdl/*.h` explicitly.
- v9.6 has no `lv_window_create` (widget is `lv_win`); plain styled `lv_obj` panels used instead.
- `lv_textarea_get_text()` returns a pointer into the widget's buffer — **copy before deleting the widget** (use-after-free; bit us in the prompt flow).
- 1024×600 RGB888 snapshot buffer (~1.8 MB) exceeds LVGL's builtin pool → use `LV_STDLIB_CLIB` malloc in the sim.
- MDI codepoints are plane 15 (U+F0000+) → 4-byte UTF-8; a 3-byte-only encoder produced invalid lead bytes and tofu boxes. Also `lv_label_set_text` buffer must hold 5 bytes (4 + NUL).
- lv_font_conv `--format lvgl` writes **RLE-compressed** glyph bitmaps (`.bitmap_format = 1`); LVGL only decodes them with `LV_USE_FONT_COMPRESSED=1`, otherwise every glyph renders blank. Keep the flag at 1 and enable compression (sim: `sim_native/lv_conf.h`; firmware: `CONFIG_LV_USE_FONT_COMPRESSED=y`). Don't "fix" it by flipping the flag to 0 — that reads compressed bytes as plain and produces noise.
- The default theme injects a `pad_row` (~10 px) into containers and `lv_obj_set_style_pad_all(0)` does **not** reset `pad_row`/`pad_col` — flex children end up with phantom gaps between them. Set `pad_row`/`pad_col` explicitly on flex containers.
- Borders as decoration tapers at the ends and doesn't reach the object edges; for full-bleed accents (e.g. the active-pane line) use a dedicated child object instead.
- Flex cross-centering (`lv_obj_set_flex_align(cont, START, CENTER, CENTER)`) centers the tallest child track in the container's *inner* box: container padding that leaves less than the child height pushes the centered track out of the bar (top bar pad 4 → 28 px button track overflowed upward). Use pad 0 (+ `pad_hor`) on fixed-height bars.

Firmware-specific (IDF 6.1 / vendored LVGL 9.6.0), found during the port:
- `lv_color_t` in v9.6 is a plain **RGB888 struct** (`uint8_t blue/green/red`) — not RGB565, no `.full` member, and C forbids `==`/`!=` on structs: compare member-wise (helper) or via a packed uint32.
- The indev driver API changed: no `lv_indev_drv_t`/`lv_indev_drv_init`/`_register`. Use `lv_indev_create()` + `lv_indev_set_type()` + `lv_indev_set_read_cb()`; the read callback signature is `(lv_indev_t *indev, lv_indev_data_t *data)`.
- `lv_draw_*` take **screen coordinates**; for a padded object get its content box with `lv_obj_get_content_coords()` and offset by `x1`/`y1`.
- FreeRTOS: include `freertos/FreeRTOS.h` **before** `queue.h`/`task.h` (hard `#error` otherwise).
- LEDC: `ledc_set_duty()`/`ledc_update_duty()` from `driver/ledc.h` — there is no `esp_ledc_*`. `ledc_set_duty_and_update()` is the **fade** API: without `ledc_fade_func_install()` it returns ESP_FAIL ("Fade service not installed") — use plain set+update for instant duty. ADC atten enum has **no `DB_11`** in IDF 6.1 (use `DB_12`).
- esp_wifi types are `wifi_ap_record_t` (scan + `esp_wifi_sta_get_ap_info`); `wifi_ap_info_t`/`wifi_scan_result_t` don't exist.
- `-Werror=format-truncation` bites on `snprintf(dst, small, "%s", ptr)` where ptr can be long — use `memcpy` with a length check or a bounded copy helper.