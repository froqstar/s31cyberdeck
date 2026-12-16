# Perf & memory findings (2026-12-16)

Measurement session on JC1060F570C (ESP32-S31NRV16): where time/CPU goes in the
terminal render path, what memory placement changes actually bought, and what
to try next. All numbers below are on-target (real board), btop autotest load,
5 s windows. Raw captures lived in `/tmp/opencode/cap_*.log` (ephemeral — the
numbers that matter are embedded here).

## 1. Measurement infrastructure (how to reproduce)

- `CONFIG_CYBERDECK_PERF` (main/Kconfig.projbuild, default **n**) gates everything.
  Enable via overlay: `sdkconfig.defaults.perfmeas` (adds `CONFIG_CYBERDECK_PERF=y`
  + `CONFIG_ESP_LVGL_ADAPTER_ENABLE_FPS_STATS=y`), applied by
  `firmware/CMakeLists.txt` only when env `CYBERDECK_PERFMEAS=1`:

  ```sh
  source ~/esp/esp-idf-v6.1.1/export.sh
  cd firmware && CYBERDECK_PERFMEAS=1 idf.py --preview build flash
  ```

- `main/perf.c` stats task logs every 5 s, grep `PERF`:

  ```
  PERF fps=<f> int_free=<B> int_min=<B> int_largest=<B> psr_free=<B> psr_min=<B> feed=<B/s> draw_avg=<us> draws=<n>/s
  ```

  - `draw_avg`: mean µs per `term_draw_cb` invocation (esp_timer around the
    whole terminal draw handler). **Caveat: this is the terminal widget's draw
    only — not the full LVGL frame** (other widgets, compositing, vsync flip
    are outside it). It is the right metric for "is terminal rendering fast".
  - `feed`: terminal bytes/s fed via `term_feed` (atomic counter in term.c).
  - `int_largest`: largest contiguous internal-SRAM free block — the number
    that decides whether an internal alloc lands (see §4 fragmentation).
  - `fps`: adapter FPS counter — **reads 0 in DOUBLE_DIRECT mode** (counter not
    wired for that tear-avoid path). Ignore it; `draws/s` + `draw_avg` carry
    the load picture. (FPS does register sometimes in transient states — noise.)
- Placement log (term.c, perf builds): `term: cells <ptr> SRAM|PSRAM <B>
  (int_free=… int_largest=…) | alt …` at grid alloc — tells you where cells
  actually landed and why.
- Autotest (ui.c, perf builds): once tailnet peers appear and no overlay/lock
  covers the screen, it auto-opens tmux session `cyberdeck-perf` on host 0 and
  sends `btop\r` — reproducible render load, no human. Requires btop on the
  remote host. Logs: `perf: autotest: opened tab tid=…`, `btop sent to tab …`.
  Perf builds also skip the lock screen entirely (`ui_lock_show` no-op under
  `CONFIG_CYBERDECK_PERF`) so the `!ui_lock_active()` gate passes unattended.
- Serial capture: `/tmp/opencode/sercap.py <port> <seconds> <out>` (pyserial,
  IDF python env: `~/.espressif/python_env/idf6.1_py3.15_env/bin/python`).
- Sim: `sim_native` builds term.c/ui.c with stubs (perf.c included, stubs when
  CONFIG off); `cyberdeck_sim_ui` renders headless. SDL2 absent on this machine
  → `cyberdeck_sim --selftest` not buildable here.

## 2. Baseline numbers (before any change)

btop steady state, cells in PSRAM, memtest on:

| metric | value |
|---|---|
| draw_avg | 123–133 ms per terminal draw |
| draws/s | 2–3 |
| feed | 7–10 KB/s |
| int_free / int_min | ~73–82 KB / 23–40 KB |
| psr_free | ~9.0 MB |
| boot → display up | 2239 ms |
| cells | PSRAM, 2×46080 B (128×36 cells × 10 B) |

CPU picture: ~125 ms × 2–3 draws/s ≈ **25–37 % of one core** on the terminal
draw path alone at btop steady state. (The old "lvgl ~92 % core0" figure from
the design log was full-screen re-render scenarios, not this steady state.)
btop output is bursty: feed alternates ~7 KB/s and ~10 KB/s windows, redraws
follow output — the deck is not saturated; latency per redraw is what matters.

## 3. Where time goes (analysis + evidence)

`term_draw_cb` per frame: per line, walk cells → group equal-styled runs →
`draw_cell_bg` (lv_draw_rect per run) + `draw_text_run` (lv_draw_label per
run) → glyph bitmaps blitted into the PSRAM framebuffer; plus cursor.

What the experiments proved:

1. **Cell storage is NOT the bottleneck.** Moving the grid to internal SRAM
   (8 B packed cells, §4) changed draw_avg by less than run-to-run noise
   (117–140 ms vs 123–133 ms). Cell reads are a small slice of the handler.
2. **Feed/parse is NOT the bottleneck.** feed is 7–10 KB/s — network-driven
   (btop's own refresh), and VT parsing of that rate is negligible next to
   125 ms of drawing. No parser hot-spot to chase.
3. **The cost is in the draw calls themselves**: lv_draw_label (text shaping +
   glyph bitmap fetch/blit per run) and lv_draw_rect background fills, writing
   into the PSRAM framebuffer. btop is color-dense → many short runs → many
   label/rect calls per frame. That call volume, not any single buffer's
   location, sets the 125 ms.
4. **Unverified hypothesis (next session's first experiment):** PSRAM bus
   contention. The RGB DMA scans the 1.2 MB framebuffer out of PSRAM
   continuously (~70 MB/s at 60 Hz), CPU code runs XIP-from-PSRAM
   (`SPIRAM_FETCH_INSTRUCTIONS=y`), and draw writes go to the same PSRAM.
   Test: `CONFIG_SPIRAM_FETCH_INSTRUCTIONS=n` (code via flash cache, separate
   bus) under the same autotest, compare draw_avg. Could go either way —
   measure before believing.

Not measured yet (gaps for next session):

- Split of draw_avg between lv_draw_rect / lv_draw_label / glyph cache misses
  (LVGL glyph cache location + hit rate unknown — check `lv_cache` config and
  where glyph bitmaps live; if they're in PSRAM, an SRAM glyph cache is a
  candidate lever, unlike cells).
- Task CPU % (no runtime stats enabled; `CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS`
  would give per-task numbers to confirm the 25–37 % estimate).
- Whether btop's redraws are full-line or dirty-region (DOUBLE_DIRECT renders
  dirty regions only — if btop dirties everything each tick, the "dirty region"
  win is already forfeited by the app).

## 4. Memory placement experiments (results)

Board: 512 KB internal SRAM + 16 MB octal PSRAM @ 200 MHz. Policy:
`SPIRAM_USE_MALLOC`, `MALLOC_ALWAYSINTERNAL=16384`, `RESERVE_INTERNAL=32768`.

| experiment | result | verdict |
|---|---|---|
| `SPIRAM_MEMTEST` off (`sdkconfig.defaults.app`) | boot 2239 → 1935 ms (−304 ms) | **kept** |
| cells `malloc_prefer(INTERNAL, SPIRAM)`, main screen only (term.c) | no-op: largest internal block at tab creation 36–40 KB < 46 KB grid (int_free was 106–118 KB — fragmentation, not capacity) → PSRAM fallback | **kept** (harmless; wins when less fragmented) |
| pack `cell_t` 10 B → 8 B (RGB565 fg/bg), grid 36.9 KB | **landed in SRAM** (`0x2f…`), draw_avg unchanged (noise), int_min fell to 7.4 KB | **reverted** — no gain, real cost in scarce SRAM |

Fragmentation facts (why "int_free is enough" misleads):

- At boot (2 s): int_free ~196 KB, largest block 131 KB.
- At tab creation (12 s, WiFi+tailnet up): int_free 106–118 KB, largest block
  **36–40 KB**. WiFi/LWIP/DMA buffers scatter the heap; any single alloc
  bigger than the largest block fails regardless of total free.
- Steady btop: int_free ~73–97 KB, int_min 23–40 KB (baseline builds).
  The packed-cells build dropped int_min to 7.4 KB — that is the real price
  of SRAM cells, not the draw time.
- ssh task stacks (32 KB) and LVGL stack (16 KB) are PSRAM-resident on
  purpose (internal fragmentation made a 32 KB internal stack fail; see
  sshmgr.c comment). Same reason cells can't reliably go internal today.

Grid geometry reference: 128×36 cells, `cell_t` = u16 ch + 2×lv_color_t (3 B
each) + u8 attr = 10 B → 46080 B/screen. Split view: 85 cols (spleen12).

## 5. Leads for next session (priority order)

1. **Glyph cache investigation** — RESOLVED (static, 2026-12-16): LVGL9
   `fmt_txt` fonts have **no glyph bitmap cache at all**; every
   `lv_draw_label` decodes each glyph via `lv_font_get_bitmap_fmt_txt`, and
   with `SPIRAM_RODATA=y` + `SPIRAM_FLASH_LOAD_TO_PSRAM=y` the font dmap is
   in PSRAM — so every glyph is a PSRAM read per redraw. `LV_CACHE_DEF_SIZE=0`
   is the *image* cache, not fonts. Not a config lever; an SRAM glyph cache
   would mean a custom font wrapper or switching to a cached font format.
   Cells experiment says buffer *location* of the grid doesn't matter; glyph
   fetch is inside the 125 ms.

   **RESULT of experiment #3 (XIP off, 2026-12-16, unattended autotest):**
   `SPIRAM_XIP_FROM_PSRAM=n` (force-drops FETCH_INSTRUCTIONS/RODATA/
   FLASH_LOAD_TO_PSRAM — they are `select`ed by it) under the same btop
   autotest: draw_avg **128–137 ms** vs baseline **120–133 ms** → flat/no
   gain. Cells even landed in SRAM that run (0x2f…, more internal free) —
   known-neutral. **Verdict: PSRAM-bus contention from code fetch is NOT
   the draw bottleneck** (at this load). Config reverted. Consequence for
   lead #4: bus-contention gate FAILS → a SRAM line-buffer staging flush
   is not justified as-is; only a full bypass renderer (kills per-call
   overhead directly) remains as the lever, and it's a big change.
2. **Run-count reduction** — RESOLVED (instrumented counters, 2026-12-16,
   btop autotest): per frame ≈ **450 runs, ~540 lv_draw_label, ~8,400
   lv_draw_rect**, ~2,150 procedural-glyph cells (47% of the 4,608-cell
   screen). Rect:label ≈ 15:1 — the cost is procedural glyphs (braille/block,
   1–8 `fill_rect` each) and per-run bg rects, not text shaping. Levers in
   order of size: (a) pre-rendered glyph bitmaps for braille/block/box drawn
   as one lv_draw_image each (kills ~80% of rect calls), (b) merge same-color
   adjacent fill_rects within a glyph row, (c) full bypass renderer. PERF line
   now carries `rect= label= proc= run=` per 5 s window.

   **RESULT (pre-rendered A8 glyph masks, 2026-12-16, on-device autotest):**
   429 procedural codepoints rasterized once per grid setup into A8 masks
   (8x14 stride 8 = 48 KB PSRAM, read-only), each glyph drawn as one
   `lv_draw_image(recolor=fg)` — A8 path is a single blend, no decoder
   transform. Gotcha fixed during bring-up: `lv_image_dsc_t.data_size` must
   be set (`lv_draw_buf_init` rejects data_size < stride*h → decoder open
   fails silently → glyphs invisible; reproduced + verified in sim_native
   before flashing). Measured: rect calls/frame ~8,400 → ~2,500 (3.4x
   fewer), draw_avg 125.7 → 118.5 ms mean (**~6 %**) — far less than the
   call reduction implies: per-glyph `lv_draw_image` still pays
   decoder-open/draw-task machinery per glyph. Verdict: keep (small real
   win, no regression).

   **RESULT (bypass renderer, 2026-12-16, on-device autotest) — REJECTED:**
   Built the full bypass (terminal widget writes pixels straight into the
   framebuffer, zero LVGL draw tasks; ASCII glyphs added to the mask table,
   524 glyphs / 58 KB). Two variants measured: per-pixel direct writes →
   draw_avg ~205 ms; SRAM line buffer + one memcpy per row → ~300 ms. Both
   far worse than the 118 ms LVGL path. Conclusion: the ~34 us/task
   "machinery" theory is wrong — LVGL's sw blend loops are already near the
   hardware limit for these small ops, and hand-rolled per-pixel writes to
   the PSRAM framebuffer are 2-3x slower (byte stores, per-pixel color
   conversion, no aligned burst staging). Per-task overhead is NOT where
   the time goes; pixel throughput is. Reverted (term.c back to the mask
   commit). Do not retry bypass without a word-aligned SRAM staging +
   DMA-burst design that beats LVGL's own flush path — §4's gate failure
   already pointed this way.
   **RESULT (PSRAM clock A/B, 2026-12-16, on-device autotest):** octal PSRAM
   200 → 250 MHz (`CONFIG_SPIRAM_SPEED_250M=y`): draw_avg mean 116.9 →
   104.0 ms (**~11 %**), max 137 → 112 ms, zero instability over 100 s.
   Clock speed is a real lever (framebuffer writes are on the blend critical
   path) even though read-side experiments (§XIP, glyph locality) were flat —
   writes, not reads, were the bandwidth-bound side. Kept.
3. **FETCH_INSTRUCTIONS=n** experiment (§3.4) — one sdkconfig flip, autotest
   re-run, compare draw_avg.
4. **SRAM line-buffer flush experiment** — assemble one terminal line in a
   ~1.5 KB SRAM pixel buffer (128 cols × 6 px × 2 B RGB565 at spleen12),
   then one contiguous DMA burst to the PSRAM framebuffer per line (~36
   bursts/frame vs ~60+ small scattered writes). Saves PSRAM *write bursts*,
   NOT lv_draw_* call count — LVGL still walks runs and blits glyphs the
   same. Cuts calls too only if it becomes a full bypass renderer (drop
   LVGL font pipeline for the widget — much bigger change). **Gate: only
   worth building if experiment #3 shows bus contention matters**; if #3 is
   flat, per-call CPU overhead dominates and staging buffers won't help.
   SRAM cost fits fragmented heap (~36-40 KB largest block); a full-screen
   buffer (660 KB) does not fit at all.
5. **Runtime stats** for per-task CPU % — RESOLVED (2026-12-16): top bar now
   shows per-core busy % + PSRAM % (`ssh-stability.md` §4 has the run-time
   stats traps: cumulative counters, µs units, single-consumer rule).
   Draw-path share: lvgl ~55 % of core 1 under dual-btop — renders were never
   CPU-starved; the freezes were the SSH keepalive reply timeout (§1 there).
6. Only then: IRAM_ATTR on term_feed/draw hot paths (no IRAM usage in app
   code today; zero-cost to try, small gain expected if #3 shows bus
   contention).

Anti-leads (measured dead ends — don't re-try without new evidence):

- SRAM-resident terminal cell grid (both variants) — no draw gain.
- Scrollback in SRAM — never considered; 1.28 MB ring, cold data, PSRAM is right.
- Parser/feed optimization — feed rate is network-bound, parse is not hot.

## 6. Config/state notes

- Perf builds: `CYBERDECK_PERFMEAS=1` env; overlay file
  `firmware/sdkconfig.defaults.perfmeas`. Production builds never include it.
- `sdkconfig` (generated, gitignored) currently has memtest off; a fresh
  `set-target` picks it up from `sdkconfig.defaults.app`. Defaults files can
  NOT flip symbols already pinned in `sdkconfig` — edit `sdkconfig` directly
  when changing an existing symbol outside menuconfig.
- Autotest tmux session name: `cyberdeck-perf` (created via `tmux new -A`).
- Captures from this session: baseline = cells PSRAM + memtest on; test v3 =
  packed SRAM cells (reverted state since). If re-measuring, regenerate
  baseline with the current tree + overlay for a fair A/B.