# Tasks: session restore

## 1. sess module

- [x] 1.1 `sess.h`/`sess.c`: NVS blob store (namespace `sesskn`, key `tabs`),
      entries `(host[64], sess[24], tmux, font_px)`, cap SESS_MAX = MAX_TABS;
      `sess_init/sess_count/sess_get/sess_add/sess_remove/sess_set_font`;
      add dedupes by host+sess, every mutation commits
- [x] 1.2 `main.c`: `sess_init()` right after `nvs_flash_init()`
- [x] 1.3 `CMakeLists.txt`: add `sess.c`

## 2. Host-list change signal

- [x] 2.1 `ml.c`: `s_hosts_dirty` volatile flag set at the end of
      `ml_refresh_hosts()`; `ml_hosts_changed()` takes (read+clear) it;
      declared in `ml.h`

## 3. ui.c hooks

- [x] 3.1 `add_tab()` gains a `font_px` param (0 = per-pane default); logs the
      new tab into the session log; all call sites updated
- [x] 3.2 `close_tab()`: removes the entry (covers click/Ctrl+W/EOF/KILLED/
      failed-open paths — all funnel through here)
- [x] 3.3 `font_step()`: persists the new size via `sess_set_font()`
- [x] 3.4 `restore_sessions()`: per entry — skip if host+sess+tmux already
      open, find host by name, `add_tab(..., pane 0, tmux, font_px)`; offline
      hosts skipped (retry on next change); ui task calls it under the display
      lock when `ml_hosts_changed()`

## 4. Sim verification

- [x] 4.1 `uistub/stub.c`: RAM-backed sess stub + `ml_hosts_changed()` +
      `uistub_mark_hosts_changed()`; `stub.h` declaration
- [x] 4.2 `main_ui_sim.c --restore`: seed 2 tmux + 1 shell tab on online hosts
      + 1 tab on an offline host; PASS when exactly 3 tabs reopen —
      `--png r.ppm --hosts froqcentre,deck2 --prov deck,secret --paired --restore`
- [x] 4.3 sim_native build + `cyberdeck_sim --selftest` green

## 5. Firmware

- [x] 5.1 `idf.py --preview build` green (0x275c50 B, 69% free, no new warnings)
- [x] 5.2 OTA flash to deck (cyberdeck-ota skill): 0.0.83 → 0.0.108 on ota_0,
      CONNECTED 2026-12-29; on-device smoke test OK (user: tabs reopen flat in
      pane 0 with their font sizes after reboot)

## 6. Docs

- [x] 6.1 UI.md: §3.10 Session restore; top-bar + widget-table font notes no
      longer say "ephemeral"
- [x] 6.2 `openspec archive` after verify