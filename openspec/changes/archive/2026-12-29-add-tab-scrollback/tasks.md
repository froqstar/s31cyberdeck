# Tasks: tab scrollback

## 1. term.c — ring buffer + capture

- [x] 1.1 Ring struct (flat cell array, head/count, capacity = pages × rows)
      with `heap_caps_malloc_prefer(INTERNAL, SPIRAM)`; free on destroy;
      realloc on `term_set_grid` (content dropped, documented)
- [x] 1.2 Kconfig `TERM_SCROLLBACK_PAGES` (int, default 2, help text with the
      ~90 KB/tab PSRAM cost at 128×36)
- [x] 1.3 Capture hook in `scroll_up()` when `top == 0`: copy departing row
      into ring; skip alt-screen and partial regions
- [x] 1.4 Revive `term_scroll(t, delta_lines)` as overlay offset mover
      (clamp [0, depth]); expose `term_hist_depth()`, overlay enter/exit API

## 2. term.c — overlay rendering

- [x] 2.1 Render mode: draw history rows through the existing row-band draw
      path; suppress live-feed invalidation while open; single invalidate on
      enter/exit/scroll
- [x] 2.2 Header comment in term.h: scrollback description replaces
      "No scrollback" note

## 3. ui.c — key interception

- [x] 3.1 Intercept U_PGUP/U_PGDN (+HOME/END) in the ui key handler before the
      kbd→ssh send path; PageUp with empty ring = no-op (not sent to session)
- [x] 3.2 Any other key while overlay open: close overlay → live, then deliver
      the key normally (no swallowing)
- [x] 3.3 Tab switch closes any open overlay (per-tab state reset)

## 4. Sim verification

- [x] 4.1 Sim harness cases: capture on full-region scroll, FIFO capacity at
      2 pages, partial-region/alt-screen exclusion, PageUp/PageDown paging,
      keypress resume, tmux vs plain-shell equivalence (term_dump_grid diff)
- [x] 4.2 `make test` / sim_native build green

## 5. Firmware

- [x] 5.1 fw-check build; btop/heap check for ring allocation per tab
      (docs/perf-memory.md placement log entry) — build 0x274110 B, 69% free;
      ring alloc visible in the perf build's term log; on-device heap check
      during the OTA smoke test
- [x] 5.2 OTA flash to deck (cyberdeck-ota skill; watch the 400 mid-upload
      pitfall) + on-device smoke test: tmux tab and plain-shell tab, page up,
      type-to-resume — 0.0.83, CONNECTED 2026-12-29; device smoke OK (user;
      one off-by-one found + fixed: opening PageUp used to also page up)

## 6. Docs

- [x] 6.1 UI.md terminal section: scrollback overlay behavior
- [x] 6.2 `openspec archive` after verify