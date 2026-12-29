# Design: tab scrollback

## Capture point — scroll-off event, not byte stream

tmux repaints a screen; plain shells stream text. Both converge in term.c's
`scroll_up()` when the full-region scroll fires. Hook there:

- `scroll_up()` with `top == 0` (full-screen region) → copy the departing top
  row's cells into the ring before shifting.
- Partial-region scrolls (DECSTBM subsets, tmux pane repaints inside a region)
  do NOT feed history — they are redraws, not output history. Note: tmux running
  full-screen (the normal case) uses top=0, so tmux tabs are covered.
- Wrap semantics: a wrapped long line yields two ring entries (continuation row
  first). Acceptable; matches what the eye saw. Design call, not a bug.
- Alt screen (`?1049`): scrolls while on alt screen do not feed history (apps
  like vim redraw, don't scroll history meaningfully). Re-entry restores the
  live grid; history untouched.

## Ring sizing / memory

- Capacity = `TERM_SCROLLBACK_PAGES` (Kconfig, int, default 2) × rows grid rows.
  Rows can change on resize → ring is in grid-row units, allocated for the
  current grid; `term_set_grid()` reallocs (content dropped on resize — same
  policy as the grid itself, which also clears on resize).
- Cells are the existing 10 B cell struct → ring is a flat `malloc` of
  capacity×cols cells with `heap_caps_malloc_prefer(SPIRAM, INTERNAL)`,
  mirroring the existing cells policy (docs/perf-memory.md).
- 2 pages default ≈ 90 KB/tab. Kconfig documents the cost; user can raise.

## Overlay rendering

- State per term: `hist_offset` (0 = live/bottom, N = pages-of-lines from the
  bottom). `hist_offset > 0` → render mode: overlay draws history rows into the
  same widget using the existing row-band draw path; live feed keeps filling
  the ring but does not repaint the screen (dirty-flag suppressed while
  overlay open — one `lv_obj_invalidate` on enter/exit/scroll).
- `term_scroll(t, delta_lines)` — the resurrected API — moves `hist_offset` by
  ±delta lines, clamped to [0, ring_depth]. UI maps page = rows.
- Frozen snapshots: history entries are copies at scroll time; later tmux
  repaints of those screen areas don't touch them. Standard terminal behavior.

## Key interception (ui.c)

- kbd.c already maps U_PGUP/U_PGDN → `\x1b[5~` / `\x1b[6~` for the pty.
  Interception happens in ui.c's key handler BEFORE the kbd→ssh path:
  - PGUP: open overlay at bottom-most history position (or advance one page up).
  - PGDN: page down; at offset 0 → close overlay, live view.
  - HOME/END: oldest / newest within overlay.
  - Any other key, once overlay is open → close overlay (live) AND deliver the
    key to the session normally (typing "q" both closes and sends "q" — no
    swallowed keys; matches "typing anything scrolls back to live immediately").
- Tab switch: overlay is per-tab state; switching tabs closes the overlay
  (returns to live) rather than preserving scroll position — keeps state
  machine small. Design call.

## Session-type uniformity

Capture is emulator-level, so tmux sessions (`tmux new -A -s`) and plain-shell
sessions behave identically. tmux `history-limit` is irrelevant (we never use
tmux copy-mode). No per-type code paths.