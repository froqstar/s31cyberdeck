# terminal-scrollback Specification

## Purpose

TBD - created by archiving change add-tab-scrollback. Update Purpose after archive.

## Requirements

### Requirement: Scrollback capture on scroll-off

The terminal SHALL retain a per-tab ring buffer of the last N full-screen
scroll-off lines, where N ≥ 2 viewport pages (Kconfig `TERM_SCROLLBACK_PAGES`,
default 2). A line enters the ring when it departs the top of a full-region
(DECSTBM top = 0) upward scroll. Partial-region scrolls and alt-screen scrolls
SHALL NOT feed the ring.

#### Scenario: Line scrolls off into history

- **WHEN** the cursor is on the bottom row of a full-screen region and a
  printable/newline causes `scroll_up`
- **THEN** the departing top row's cells are appended to the tab's ring buffer
  and the ring keeps its oldest-entry eviction at capacity

#### Scenario: Capacity is at least two pages

- **WHEN** more lines than 2 × rows have scrolled off
- **THEN** the ring still contains the most recent 2 × rows lines in order
  (oldest evicted FIFO)

#### Scenario: Pane redraw does not pollute history

- **WHEN** a program repaints inside a partial scroll region (tmux pane
  repaint) with no full-region scroll
- **THEN** no entries are added to the ring

#### Scenario: Plain shell and tmux tab behave identically

- **WHEN** the same scroll-off sequence is fed to a tmux-backed tab and a
  plain-shell tab
- **THEN** both rings hold the same lines (capture is emulator-level)

### Requirement: PageUp/PageDown overlay

The UI SHALL open a scrollback overlay on PageUp and scroll it by whole pages
with PageUp/PageDown, rendering frozen history through the terminal renderer.
Home/End SHALL jump to oldest/newest. The overlay SHALL be per-tab.

#### Scenario: PageUp opens the overlay

- **WHEN** PageUp is pressed while a tab is in live view and the ring is
  non-empty
- **THEN** the overlay opens showing the most recent history page (bottom of
  history) and the live screen stops repainting while it is open

#### Scenario: Page scrolling

- **WHEN** PageUp/PageDown is pressed with the overlay open
- **THEN** the view moves exactly one page (rows) per press, clamped between
  oldest history line and the live bottom

#### Scenario: PageDown past the bottom closes the overlay

- **WHEN** PageDown is pressed while the overlay is at the newest position
- **THEN** the overlay closes and the live view is restored

#### Scenario: PageUp with empty history

- **WHEN** PageUp is pressed and the ring is empty
- **THEN** nothing happens (no overlay, key not sent to the session)

### Requirement: Keypress resumes live view

While the overlay is open, any keypress other than the overlay navigation keys
(PageUp, PageDown, Home, End) SHALL close the overlay, return to the live
bottom, and be delivered to the session normally (not swallowed).

#### Scenario: Typing resumes live

- **WHEN** the overlay is open and the user presses any printable key
- **THEN** the overlay closes, the live view is shown, and the key is sent to
  the session

#### Scenario: Remote output does not force-resume

- **WHEN** new output arrives from the session while the overlay is open
- **THEN** the ring keeps filling but the overlay stays frozen at its position

#### Scenario: Tab switch closes the overlay

- **WHEN** the user switches to another tab while an overlay is open
- **THEN** the overlay closes (live view) for both tabs

### Requirement: Bounded PSRAM cost

The ring SHALL be allocated in PSRAM (fallback internal) and sized by Kconfig,
not unbounded.

#### Scenario: Ring memory is bounded

- **WHEN** the terminal is created with 2 pages of history configured
- **THEN** the ring allocation is exactly 2 × rows × cols × sizeof(cell)
  bytes, PSRAM-preferred, and freed on `term_destroy` and on `term_set_grid`
