# session-restore Specification

## Purpose

TBD - created by archiving change session-restore. Update Purpose after archive.

## Requirements

### Requirement: Persistent tab log

The deck SHALL persist the set of open tabs as a log of entries
`(host name, session name, tmux flag, font size)` in NVS, maintained by event:
appended on every tab open, removed on every tab close, updated on every font
size change. The log SHALL cap at the tab limit (MAX_TABS) and SHALL collapse
duplicate host+session entries.

#### Scenario: Tab opened and closed

- **WHEN** a tab opens on host `H` session `S` and later closes through any
  close path (click, Ctrl+W, remote EOF, kill, failed open)
- **THEN** the log contains the `H/S` entry between open and close, and does
  not contain it after close (after a power cycle in between)

#### Scenario: Font size change persists

- **WHEN** the user steps the selected tab's font size
- **THEN** the log entry for that tab records the new size

### Requirement: Restore after tailnet join

After boot, once the tailnet is joined, the deck SHALL re-open every logged
tab whose host is present in the runtime host list, as a flat list in pane 0
(no pane/split layout is persisted), through the normal add path
(`tmux new -A -s NAME` attach-or-create for tmux tabs, plain reconnect for
shell tabs), each with its logged font size. Entries whose host is offline
SHALL stay logged and be retried on the next host-list change.

#### Scenario: Reboot with online hosts

- **WHEN** the deck reboots, joins the tailnet, and hosts `H1`, `H2` are online
  with logged tabs
- **THEN** every logged tab of `H1`/`H2` reopens in pane 0 in log order with
  its logged font size

#### Scenario: Host offline at boot

- **WHEN** a logged tab's host is not online when the host list is built
- **THEN** no tab opens for it, the entry stays logged, and it opens when the
  host comes online (next host-list change)

#### Scenario: Session died while the deck was off

- **WHEN** a restored tmux session no longer exists on the remote host
- **THEN** `tmux new -A -s NAME` recreates it and the tab opens (no error)

#### Scenario: Already-open tab is not duplicated

- **WHEN** restore runs while a tab with the same host+session is already open
- **THEN** the existing tab is kept and no second tab/channel is created
