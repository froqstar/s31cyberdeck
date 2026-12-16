#pragma once

/* Perf measurement instrumentation — see CONFIG_CYBERDECK_PERF. All functions
 * no-op when the option is off, so call sites need no guards except the
 * autotest trigger in ui.c. */

#include <stdint.h>

/* Start the stats task (call once, after display + sshmgr/ml are up). */
void perf_init(void);

/* Count terminal bytes fed (called from term_feed; hot path, cheap). */
void perf_feed_count(int len);

/* Bytes fed since last call (per-window throughput). */
int64_t perf_feed_take(void);

/* Accumulate terminal draw time in µs (called from term_draw_cb). */
void perf_draw_accum(int64_t us);

/* Draw totals (µs + count) since last call. */
void perf_draw_take(int64_t *us, int64_t *n);

/* Draw-call composition counters (term.c draw path): lv_draw_rect calls,
 * lv_draw_label calls, procedural-glyph draws, style runs. */
enum { PERF_C_RECT, PERF_C_LABEL, PERF_C_PROC, PERF_C_RUN, PERF_C_N };
void perf_call_count(int which);
void perf_call_take(int64_t out[PERF_C_N]);
