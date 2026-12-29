# Tab scrollback history (PageUp/PageDown overlay)

## Why

Every tab has live-only output: term.c's scrollback ring was removed for PSRAM
headroom (term.h: "No scrollback … term_scroll is a no-op"), so anything that
scrolled off the 128×36 grid is gone. There is no way to re-read earlier output
after a burst of logs, build output, or scroll-heavy programs (btop, git log).

tmux tabs *could* fall back to tmux copy-mode, but that only works on the pane
tmux considers active server-side, needs `history-limit` tuning, and the copy-mode
UI would render through our VT emulation with foreign styling. Plain-shell tabs
have no server-side buffer at all. We want uniform UX across session types.

## What Changes

- Per-tab scrollback ring buffer in term.c: every line that scrolls off the top
  of the screen (full-region scroll) is pushed into a ring of ≥ 2 full viewport
  pages of history (Kconfig, default 2 pages, PSRAM-allocated).
- PageUp / PageDown open/advance a scrollback overlay that renders frozen
  history through the existing term renderer; PgUp/PgDn scroll by exactly one
  page, Home/End jump to oldest/newest.
- Any other keypress while the overlay is open immediately returns to the
  bottom / live view (and resumes sending keys to the session). New remote
  output arriving while scrolling does *not* force-resume; the view stays frozen.
- One implementation for all session types: capture hooks the VT emulator's
  scroll-off event, which tmux and plain shells both pass through identically.
- `term_scroll()` no-op becomes the real overlay scroll primitive again.

## Impact

- Affected specs: `terminal-scrollback` (new capability)
- Affected code: `firmware/main/term.c` (ring + overlay render), `term.h` (API),
  `firmware/main/ui.c` (key interception, overlay state), `Kconfig.projbuild`
  (page-count knob), `sim/` (harness tests)
- Memory: +1 page ring per tab ≈ 2 × 36 rows × 128 cols × 10 B ≈ 90 KB/tab in
  PSRAM (cells already live in PSRAM; 16 MB budget — verify with btop per
  docs/perf-memory.md)
- Docs: UI.md terminal section, term.h header comment