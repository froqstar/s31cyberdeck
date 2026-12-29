# Session restore on boot

## Why

A deck reboot (OTA, battery, crash) loses every open tab: the tab log is
in-memory only (ui.c: "tabs are ephemeral"). The user has to re-pick host →
tmux session for each one, even though the sessions are all still alive on the
remote hosts — tabs are `tmux new -A -s NAME` views, so the actual state lives
server-side. The deck just forgot *which* tabs were open.

## What Changes

- Persistent tab log (`sess.c`, NVS namespace `sesskn`, blob ~1 KB): entries
  `(host name, tmux session | "shell", tmux flag, font_px)`, capped at
  MAX_TABS (12), deduped by host+session.
- Event-maintained: append on tab open, remove on tab close (every close path
  funnels through `close_tab`), update on font step. No snapshots, no journal —
  open/close are the only mutators, so the log is always consistent.
- Font size becomes persistent per tab (was in-memory only).
- Restore trigger: `ml_hosts_changed()` — set by `ml_refresh_hosts()` on every
  host-list rebuild (CONNECTED + peer changes), taken by the ui task, which
  reopens every entry whose host is online via the normal add path: flat list
  in pane 0, no pane/split layout persisted. Offline hosts retry on the next
  host-list change. `tmux new -A` recreates dead sessions; shell tabs
  reconnect.

## Impact

- Affected specs: `session-restore` (new capability)
- Affected code: `firmware/main/sess.c` + `sess.h` (new), `ml.c/h` (dirty
  flag), `ui.c` (hooks in `add_tab`/`close_tab`/`font_step` + `restore_sessions`
  in the ui task), `main.c` (`sess_init`), `sim_native/uistub` (RAM sess stub
  + `uistub_mark_hosts_changed`), `sim_native/main_ui_sim.c` (`--restore` test)
- NVS: one ~1 KB blob, written at event frequency (tab open/close/font) —
  same pattern as backlight + known-networks stores
- Out of scope: pane/split layout restore, per-tab scrollback/content,
  host-name rename tracking