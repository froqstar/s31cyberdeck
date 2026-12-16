# SSH stability findings (2026-12-16)

The "terminal freezes / sessions drop under load" saga, end to end. All fixes
are committed; each section says which commit and what the evidence was.
Repro harness: perf autotest (split view + 2 direct ssh shells + `btop` in
both) and long serial captures (`grep -a` — coredump bytes make logs binary).

## 1. The idle-session drop was self-inflicted (commit `4a9a731`)

**Symptom:** sessions dropped every ~30 s, even with an empty shell and no
load. First suspicion was the flaky tailnet/WiFi path; wrong.

**Root cause:** the SSH keepalive in `sshmgr.c` used
`ssh_global_request(ses, "keepalive@openssh.com", NULL, 1)` — `reply=1`
makes libssh **block waiting for the server's response packet**, bounded by
the 10 s session timeout. On an idle path the server has nothing to send, so
the request fails `-1` on perfectly healthy sessions, every 30 s (the keepalive
cadence). The earlier "keepalive failure → session lost → reconnect" logic
then killed the session and re-attached — matching "drops when empty, logs
back in without clearing the display".

**Fix:** fire-and-forget `reply=0`. Now `rc<0` means the *send* failed — a
true path death (which the kernel TCP keepalive on the ssh fd independently
confirms within ~25 s). Three consecutive send failures required before
session-lost; strikes reset on reconnect. Evidence after fix: 15-min stress
runs with 0 keepalive failures, 0 drops, feed flowing.

Gotcha learned: a keepalive that waits for a reply is a liveness test of the
*response path*, not of the connection. Fire-and-forget + kernel probes is
the right pairing.

## 2. Teardown crash: no EOF into a dead session (`8718cee`, `0ca6f75`)

Two crashes on the keepalive-fail path, both caught by UART coredump
(`CONFIG_ESP_COREDUMP_ENABLE_TO_UART=y` in `sdkconfig.defaults.perfmeas`;
decode with `riscv32-esp-elf-addr2line -pfiaC -e build/cyberdeck.elf <RA>`).

1. `ssh_buffer_get_len` NULL deref: disconnecting the session mid-loop and
   reading channel buffers next iteration. Fix: session-lost check moved to
   the **top** of the host loop, before any channel read.
2. `ssh_channel_free → ssh_channel_close → send_eof → ssh_buffer_add_data`
   store fault: `ssh_channel_free` sends EOF internally; on a disconnected
   session it packs into torn-down buffers. Fix: EOF/free skipped once the
   session is gone (`chan_release` + session-lost block check
   `ssh_is_connected`).

Rule: on a dead session, only NULL the handles — never call into libssh.

## 3. Never-drop pipeline (`8718cee`)

Queue-full backpressure was "block 500 ms, then drop with a warning" —
a lost chunk garbles btop until its next redraw. Replaced with a per-host
ring of 16 tagged records (`pend_rec_t`, ~65 KB PSRAM/host): queue-full
stores tab+data, never blocks the SSH read; flush resumes when the queue
drains; sustained overload overwrites oldest with a warning (`pend ring
full`). Tab attribution survives multi-tab backup (the old single 4 KB
slot lost it). The UI drains the whole queue under one lock per render
cycle — that is the "skip updates until up to date" coalescing.

On session loss the UI now blanks that host's terminals (`SSHM_LOST` →
`term_clear`): a re-logged-in direct shell sends no full-screen repaint, so
stale content would linger (`bcc556b`).

## 4. CPU load indicator: FreeRTOS run-time stats pitfalls (commits `9737fbe`,
`5319e4c`, `c41f96a`, `92cb3af`)

Top-bar `CPU a/b% RAM p%` (per-core busy + PSRAM usage, 1 s cadence). Three
traps found while building it:

- **Counters are cumulative, never reset.** IDF's `vTaskGetRunTimeStats`
  wraps `uxTaskGetSystemState`; its % column is *share-of-uptime*, and no
  call resets per-task runtimes. Any "window" math must use **deltas**
  between calls. Using raw values against a 1 s window clamps to 0 always.
- **Units:** with `FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER` runtimes are
  **µs** (`esp_timer_get_time()`). Per-core busy = 100 − idleΔ×100/window.
- **One consumer only:** any second caller of `vTaskGetRunTimeStats` (e.g.
  a debug dump) shifts the baseline and corrupts the window. perf.c's
  per-task dump was removed for this reason.

Also: the display lock fails under load (`esp_lvgl_adapter_lock` timeout
spam), so refresh calls get skipped — measure the **actual** elapsed window,
never assume the nominal cadence.

Observed during dual-btop (pre-fix numbers were wrong; raw dump was sane):
lvgl ~55 % of core 1, core 0 ~27 % busy — the freezes were never CPU
starvation. Render worker is pinned to core 1 (`display.c`); per-pane core
splitting would require one `lv_display` per pane (not done).

## 5. What is still open

- **Internal heap min ~0.5–2.3 KB under stress** — no failures yet, but no
  headroom either. First suspect for any new malloc-failure crash.
- **`esp_lvgl_adapter_lock` timeout spam** under render load — benign today
  (callers retry/skip), worth a look if it ever masks real contention.
- **wg handshake storm from LAN IPs** (several `192.168.1.x` peers initiating
  handshakes accepted as responder) — microlink-side curiosity, no observed
  harm yet.