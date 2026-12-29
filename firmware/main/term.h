#pragma once

#include <stdint.h>

#include "lvgl.h"

/* VT100-subset terminal: cell grid + lv_draw_label renderer.
 * Supported: printables, CR/LF/BS/TAB, cursor move (CUP/CUU/CUD/CUF/CUB),
 * ED/EL/ECH/DCH/ICH, IL/DL, scroll region (DECSTBM), SGR (16/256/24-bit,
 * bold/underline/reverse), ?25 cursor, ?1049 alt screen, save/restore cursor.
 * Scrollback: per-tab ring of full-screen scroll-off lines (2 viewport pages,
 * Kconfig, PSRAM); PageUp/PageDown move a frozen overlay through it.
 * Not supported (deliberately): OSC colors, wide chars, mouse. */

typedef struct term_s term_t;

/* Creates the terminal object inside `parent` (parent must size it; the term
 * fills 100%). `font` decides the cell grid metrics (adv_w x line_height). */
term_t *term_create(lv_obj_t *parent, int cols, int rows, const lv_font_t *font);
void term_destroy(term_t *t);

/* Feed VT stream bytes (call under the LVGL lock). */
void term_feed(term_t *t, const uint8_t *data, int len);

/* Blank the current screen + invalidate the widget (session re-attach: the
 * relogged-in shell has no full-screen redraw to heal stale content). */
void term_clear(term_t *t);

/* Debug: dump terminal state (alt screen, cursor, non-blank cell counts). */
void term_debug(term_t *t);

/* Resize the grid (clears content); updates cell metrics from `font`. */
void term_set_grid(term_t *t, int cols, int rows, const lv_font_t *font);

int term_cols(const term_t *t);
int term_rows(const term_t *t);

/* Sim-only: dump the screen grid as plain text (diff harness). */
void term_dump_grid(const term_t *t);
lv_obj_t *term_obj(const term_t *t);

/* ---- scrollback ---- */

/* History lines stored (ring depth, <= pages × rows). */
int term_hist_depth(const term_t *t);

/* True while the overlay is open (view frozen in history). */
bool term_hist_active(const term_t *t);

/* Current view offset in lines from the live bottom (0 = live). */
int term_hist_offset(const term_t *t);

/* PageUp from live: open the overlay at the most recent history page.
 * False (no-op) when the ring is empty. */
bool term_hist_open(term_t *t);

/* Leave the overlay → live view (no-op when already live). */
void term_hist_close(term_t *t);

/* Move the overlay view by delta lines (negative = towards older history).
 * Clamped to [0, depth]; 0 = live view. */
void term_scroll(term_t *t, int delta_lines);

/* Sim/test: dump the ring as plain text (oldest first). */
void term_hist_dump(const term_t *t);