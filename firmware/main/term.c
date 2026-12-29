/* VT100 terminal widget: cell grid + LVGL v9 draw API.
 *
 * Colors are lv_color_t (RGB888 struct in v9); the 256-color palette and
 * true-color SGR params are converted at parse time. Cells live in PSRAM
 * (main + alt screen); rendering happens in the object's
 * LV_EVENT_DRAW_MAIN handler: background rect, per-cell bg rects, styled text
 * runs, cursor.
 *
 * Scrollback: per-tab ring of the lines that scroll off the top of the full
 * screen (scroll_up with top==0, bottom==rows-1, main screen only). Ring size
 * = CONFIG_CYBERDECK_SCROLLBACK_PAGES viewport pages (PSRAM). PageUp/PageDown
 * (kbd_scroll_cb) move a frozen overlay through history: term_scroll() shifts
 * the view, term_hist_open/close enter/leave; while the overlay is open the
 * live feed keeps filling the ring but stops invalidating (frozen view). Any
 * other keypress closes it (ui.c kbd_term_cb) and is delivered to the session.
 *
 * Supported: printables, CR/LF/BS/TAB, CUP/CUU/CUD/CUF/CUB/CHA/VPA, ED, EL,
 * ECH, DCH, ICH, IL/DL/SD, DECSTBM, SGR (16/256/true, bold/underline/reverse),
 * DECSC/DECRC, ?25 cursor, ?1049 alt screen, OSC (skipped).
 */

#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "lvgl.h"

#if CONFIG_CYBERDECK_PERF
#include "esp_memory_utils.h"
#include "esp_timer.h"
#endif
#include "perf.h"
#include "term.h"

/* Kconfig (firmware) or fallback (sim builds without sdkconfig symbol) */
#ifndef CONFIG_CYBERDECK_SCROLLBACK_PAGES
#define CONFIG_CYBERDECK_SCROLLBACK_PAGES 2
#endif


typedef struct {
    uint16_t ch;
    lv_color_t fg;
    lv_color_t bg;
    uint8_t attr; /* 1=bold 2=reverse 4=underline */
} cell_t;

enum { ST_GROUND, ST_ESC, ST_CSI, ST_OSC, ST_ESC_INT };

struct term_s {
    lv_obj_t *obj;
    int cols, rows;
    const lv_font_t *font;
    int char_w, line_h;
    cell_t *cells;     /* cols*rows (main screen) */
    cell_t *cells_alt; /* cols*rows (alt screen) */
    bool alt;
    int cx, cy;
    bool wrap_pending; /* wrote to last col: wrap+scroll deferred until the
                        * next char; cancelled by CR/cursor moves (\r after a
                        * full-width line must NOT scroll, real-term semantics) */
    int saved_cx, saved_cy;
    int top, bottom; /* scroll region, inclusive row indices */
    lv_color_t pen_fg, pen_bg, fg_def, bg_def;
    uint8_t pen_attr;
    bool cursor_visible;
    int utf8_need;    /* continuation bytes still pending (UTF-8 decode state) */
    uint32_t utf8_cp; /* codepoint accumulated so far */
    int dirty_y0, dirty_y1; /* rows touched by the current feed batch (-1 = none) */
    /* Pre-rendered procedural glyph masks (A8), one per procedural codepoint.
     * Built at grid setup from char_w/line_h; NULL = fall back to rect draws. */
    uint8_t *glyph_a8;
    lv_image_dsc_t *glyph_img;
    int glyph_stride;
    /* VT parser state — persists across term_feed calls (SSH chunks may split a sequence) */
    int p_st;         /* ST_GROUND / ST_ESC / ST_CSI / ST_OSC */
    int p_params[16]; /* CSI parameters */
    int p_pn;         /* CSI parameter count */
    bool p_priv;      /* CSI '?' private flag */
    /* Scrollback ring: hist_cap rows of history (pages × rows), FIFO.
     * hist_off = view offset in lines from the live bottom: 0 = live view,
     * N > 0 = overlay showing history (virtual row hist_count - N at top). */
    cell_t *hist;
    int hist_cap;
    int hist_head;  /* ring index of the oldest stored row */
    int hist_count; /* rows stored (<= hist_cap) */
    int hist_off;
};

static lv_color_t term_fg_def(void)
{
    return lv_color_hex(0xFFFFFF);
}
static lv_color_t term_bg_def(void)
{
    return lv_color_hex(0x000000);
}

/* ---------- color conversion ---------- */

static lv_color_t c256_to_lv(int c)
{
    if (c < 8) {
        static const uint8_t rgb[8][3] = {
            {0, 0, 0},     {255, 0, 0},   {0, 255, 0},   {255, 255, 0},
            {0, 0, 255},   {0, 255, 255}, {255, 255, 0}, {192, 192, 192},
        };
        return lv_color_make(rgb[c][0], rgb[c][1], rgb[c][2]);
    }
    if (c < 16) {
        static const uint8_t rgb[8][3] = {
            {128, 128, 128}, {255, 0, 0},   {0, 255, 0},   {255, 255, 0},
            {0, 0, 255},     {0, 255, 255}, {255, 255, 0}, {255, 255, 255},
        };
        int i = c - 8;
        return lv_color_make(rgb[i][0], rgb[i][1], rgb[i][2]);
    }
    if (c < 232) {
        static const uint8_t lut[6] = {0, 95, 135, 175, 215, 255};
        int i = c - 16;
        return lv_color_make(lut[i / 36], lut[(i / 6) % 6], lut[i % 6]);
    }
    int v = 8 + (c - 232) * 10;
    return lv_color_make(v, v, v);
}

/* ---------- screen ops ---------- */

static cell_t *screen(term_t *t)
{
    return (t->alt && t->cells_alt) ? t->cells_alt : t->cells;
}

static cell_t cell_blank(term_t *t)
{
    return (cell_t){.ch = ' ', .fg = t->fg_def, .bg = t->bg_def, .attr = 0};
}

/* Mark grid rows [y0..y1] dirty; term_feed invalidates only that band, so a
 * one-line echo redraws one row instead of the whole widget (~120 ms full vs
 * a few ms band). Batches of scattered CUP writes mark the whole span. */
static void mark_dirty(term_t *t, int y0, int y1)
{
    if (y0 < 0) y0 = 0;
    if (y1 > t->rows - 1) y1 = t->rows - 1;
    if (y0 > y1) return;
    if (t->dirty_y0 < 0 || y0 < t->dirty_y0) t->dirty_y0 = y0;
    if (y1 > t->dirty_y1) t->dirty_y1 = y1;
}

static void clear_screen(term_t *t)
{
    if (!t->cells) {
        return; /* grid alloc failed: nothing to clear */
    }
    cell_t b = cell_blank(t);
    for (int i = 0; i < t->cols * t->rows; i++) {
        t->cells[i] = b;
        if (t->cells_alt) {
            t->cells_alt[i] = b;
        }
    }
    t->cx = t->cy = 0;
    t->top = 0;
    t->bottom = t->rows - 1;
    mark_dirty(t, 0, t->rows - 1);
}

/* ---------- scrollback ring ---------- */

/* Push one departing row (cols cells) into the ring; FIFO-evict at capacity. */
static void hist_push(term_t *t, const cell_t *row)
{
    if (!t->hist) {
        return;
    }
    size_t rb = (size_t)t->cols * sizeof(cell_t);
    if (t->hist_count < t->hist_cap) {
        memcpy(t->hist + (size_t)((t->hist_head + t->hist_count) % t->hist_cap) * t->cols,
               row, rb);
        t->hist_count++;
    } else {
        memcpy(t->hist + (size_t)t->hist_head * t->cols, row, rb);
        t->hist_head = (t->hist_head + 1) % t->hist_cap;
    }
}

/* Ring row v (0 = oldest stored) as a cell pointer. */
static const cell_t *hist_row(const term_t *t, int v)
{
    return t->hist + (size_t)((t->hist_head + v) % t->hist_cap) * t->cols;
}

static void hist_alloc(term_t *t)
{
    heap_caps_free(t->hist);
    t->hist = NULL;
    t->hist_head = t->hist_count = t->hist_off = 0;
    t->hist_cap = t->rows * CONFIG_CYBERDECK_SCROLLBACK_PAGES;
    if (t->hist_cap <= 0 || t->cols <= 0) {
        return;
    }
    size_t n = (size_t)t->hist_cap * t->cols * sizeof(cell_t);
    /* Cold data (read only while the overlay is open): PSRAM-first, unlike
     * the live grid which prefers internal SRAM for draw speed. */
    t->hist = heap_caps_malloc_prefer(n, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (!t->hist) {
        t->hist_cap = 0;
        ESP_LOGW("term", "scrollback ring alloc failed (%u B) — no history",
                 (unsigned)n);
    }
}

static void scroll_up(term_t *t, int top, int bottom, int n)
{
    cell_t *s = screen(t);
    if (n <= 0) {
        return;
    }
    if (n > bottom - top + 1) {
        n = bottom - top + 1;
    }
    /* History capture: only full-screen scrolls on the main screen are output
     * history. Partial regions (tmux pane repaints inside DECSTBM subsets)
     * and the alt screen (vim & friends redraw) do not feed the ring. */
    bool capture = t->hist && top == 0 && bottom == t->rows - 1 && !t->alt;
    if (capture) {
        for (int y = top; y < top + n; y++) {
            hist_push(t, &s[(size_t)y * t->cols]);
        }
    }
    mark_dirty(t, top, bottom);
    for (int y = top; y + n <= bottom; y++) {
        memmove(&s[y * t->cols], &s[(y + n) * t->cols], t->cols * sizeof(cell_t));
    }
    cell_t b = cell_blank(t);
    for (int y = bottom - n + 1; y <= bottom; y++) {
        for (int x = 0; x < t->cols; x++) {
            s[y * t->cols + x] = b;
        }
    }
}

static void scroll_down(term_t *t, int top, int bottom, int n)
{
    cell_t *s = screen(t);
    if (n <= 0) {
        return;
    }
    if (n > bottom - top + 1) {
        n = bottom - top + 1;
    }
    mark_dirty(t, top, bottom);
    for (int y = bottom; y - n >= top; y--) {
        memmove(&s[(y + n) * t->cols], &s[y * t->cols], t->cols * sizeof(cell_t));
    }
    cell_t b = cell_blank(t);
    for (int y = top; y < top + n; y++) {
        for (int x = 0; x < t->cols; x++) {
            s[y * t->cols + x] = b;
        }
    }
}

/* Codepoints the pixel font lacks, remapped to close ASCII stand-ins.
 * Hermes prompts use ❯/›/▸ arrows and ·/⋅ mid-dots; prose uses — em dashes;
 * render as > and -. */
static uint16_t glyph_sub(uint32_t ch)
{
    switch (ch) {
        case 0x276f: /* ❯ */
        case 0x203a: /* › */
        case 0x25b8: /* ▸ */
            return '>';
        case 0x00b7: /* · */
        case 0x22c5: /* ⋅ */
        case 0x2014: /* — em dash */
            return '-';
        case 0x2624: /* ☤ rod of Aesculap */
        case 0x2695: /* ⚕ staff of Aesculap */
            return '+';
        case 0x23f1: /* ⏱ stopwatch */
        case 0x23f2: /* ⏲ stopwatch (hermes footer) */
        case 0x25f7: /* ◷ quarter circle */
        case 0x25d0 ... 0x25d5:   /* ◔◕◖◗◘◙ circle quadrants */
        case 0x1f550 ... 0x1f567: /* 🕐..🕧 clock faces */
            return 'o';
        default:
            return ch;
    }
}

static void put_char(term_t *t, uint16_t ch)
{
    ch = glyph_sub(ch);
    cell_t *s = screen(t);
    int oy = t->cy; /* cursor leaves this row on a deferred wrap: repaint it */
    if (t->wrap_pending) { /* deferred wrap from the previous last-col char */
        t->wrap_pending = false;
        t->cx = 0;
        t->cy++;
        if (t->cy > t->bottom) {
            scroll_up(t, t->top, t->bottom, 1);
            t->cy = t->bottom;
        }
    }
    mark_dirty(t, oy, t->cy);
    s[t->cy * t->cols + t->cx] =
        (cell_t){.ch = ch, .fg = t->pen_fg, .bg = t->pen_bg, .attr = t->pen_attr};
    t->cx++;
    if (t->cx >= t->cols) t->wrap_pending = true;
}

static void line_feed(term_t *t)
{
    t->wrap_pending = false; /* \n cancels a pending wrap (moves one line only) */
    int oy = t->cy;
    t->cy++;
    if (t->cy > t->bottom) {
        scroll_up(t, t->top, t->bottom, 1);
        t->cy = t->bottom;
    }
    mark_dirty(t, oy, t->cy); /* cursor row changed (scroll marks the band) */
}

/* ---------- SGR ---------- */

static void apply_sgr(term_t *t, const int *p, int n)
{
    if (n == 0) {
        t->pen_fg = t->fg_def;
        t->pen_bg = t->bg_def;
        t->pen_attr = 0;
        return;
    }
    for (int i = 0; i < n; i++) {
        int v = p[i];
        if (v == 0) {
            t->pen_fg = t->fg_def;
            t->pen_bg = t->bg_def;
            t->pen_attr = 0;
        } else if (v == 1) {
            t->pen_attr |= 1;
        } else if (v == 22) {
            t->pen_attr &= ~1;
        } else if (v == 4) {
            t->pen_attr |= 4;
        } else if (v == 24) {
            t->pen_attr &= ~4;
        } else if (v == 7) {
            t->pen_attr |= 2;
        } else if (v == 27) {
            t->pen_attr &= ~2;
        } else if (v >= 30 && v <= 37) {
            t->pen_fg = c256_to_lv(v - 30);
        } else if (v == 39) {
            t->pen_fg = t->fg_def;
        } else if (v >= 40 && v <= 47) {
            t->pen_bg = c256_to_lv(v - 40);
        } else if (v == 49) {
            t->pen_bg = t->bg_def;
        } else if (v >= 90 && v <= 97) {
            t->pen_fg = c256_to_lv(v - 90 + 8);
        } else if (v >= 100 && v <= 107) {
            t->pen_bg = c256_to_lv(v - 100 + 8);
        } else if (v == 38 || v == 48) {
            lv_color_t *dst = (v == 38) ? &t->pen_fg : &t->pen_bg;
            if (i + 1 < n && p[i + 1] == 5 && i + 2 < n) {
                *dst = c256_to_lv(p[i + 2]);
                i += 2;
            } else if (i + 1 < n && p[i + 1] == 2 && i + 4 < n) {
                *dst = lv_color_make((uint8_t)p[i + 2], (uint8_t)p[i + 3], (uint8_t)p[i + 4]);
                i += 4;
            }
        }
    }
}

/* ---------- CSI / ESC dispatch ---------- */

static void csi_dispatch(term_t *t, char final, const int *p, int pn, bool priv)
{
    int a0 = pn > 0 ? p[0] : 0;
    int oldy = t->cy; /* cursor may move: redraw old + new row */
    /* cursor-moving (and region-setting) finals cancel a pending wrap */
    switch (final) {
    case 'A': case 'B': case 'C': case 'D': case 'E': case 'F':
    case 'G': case '`': case 'd': case 'H': case 'f': case 'r':
        t->wrap_pending = false;
        break;
    default:
        break;
    }
    switch (final) {
    case 'A': {
        t->cy -= (a0 ? a0 : 1);
        if (t->cy < 0) t->cy = 0;
        break;
    }
    case 'B': {
        t->cy += (a0 ? a0 : 1);
        if (t->cy >= t->rows) t->cy = t->rows - 1;
        break;
    }
    case 'C': {
        t->cx += (a0 ? a0 : 1);
        if (t->cx >= t->cols) t->cx = t->cols - 1;
        break;
    }
    case 'D': {
        t->cx -= (a0 ? a0 : 1);
        if (t->cx < 0) t->cx = 0;
        break;
    }
    case 'E': {
        t->cy += (a0 ? a0 : 1);
        t->cx = 0;
        if (t->cy >= t->rows) t->cy = t->rows - 1;
        break;
    }
    case 'F': {
        t->cy -= (a0 ? a0 : 1);
        t->cx = 0;
        if (t->cy < 0) t->cy = 0;
        break;
    }
    case 'G':
    case '`': {
        t->cx = (a0 ? a0 : 1) - 1;
        if (t->cx >= t->cols) t->cx = t->cols - 1;
        break;
    }
    case 'd': {
        t->cy = (a0 ? a0 : 1) - 1;
        if (t->cy >= t->rows) t->cy = t->rows - 1;
        break;
    }
    case 'H':
    case 'f': {
        int row = (pn > 0 && p[0]) ? p[0] : 1;
        int col = (pn > 1 && p[1]) ? p[1] : 1;
        t->cy = row - 1;
        t->cx = col - 1;
        if (t->cy >= t->rows) t->cy = t->rows - 1;
        if (t->cx >= t->cols) t->cx = t->cols - 1;
        break;
    }
    case 'J': {
        cell_t *s = screen(t);
        cell_t b = cell_blank(t);
        int mode = pn > 0 ? p[0] : 0;
        if (mode == 0) { /* cursor → end */
            mark_dirty(t, t->cy, t->rows - 1);
            for (int y = t->cy; y < t->rows; y++) {
                int from = (y == t->cy) ? t->cx : 0;
                for (int x = from; x < t->cols; x++) s[y * t->cols + x] = b;
            }
        } else if (mode == 1) { /* start → cursor */
            mark_dirty(t, 0, t->cy);
            for (int y = 0; y <= t->cy; y++) {
                int to = (y == t->cy) ? t->cx : t->cols - 1;
                for (int x = 0; x <= to; x++) s[y * t->cols + x] = b;
            }
        } else { /* all */
            mark_dirty(t, 0, t->rows - 1);
            for (int i = 0; i < t->cols * t->rows; i++) s[i] = b;
        }
        break;
    }
    case 'K': {
        cell_t *s = screen(t);
        cell_t b = cell_blank(t);
        int mode = pn > 0 ? p[0] : 0;
        int x0 = 0, x1 = t->cols - 1;
        if (mode == 0) x0 = t->cx;      /* cursor -> end of line */
        else if (mode == 1) x1 = t->cx; /* start of line -> cursor */
        for (int x = x0; x <= x1 && x < t->cols; x++) s[t->cy * t->cols + x] = b;
        mark_dirty(t, t->cy, t->cy);
        break;
    }
    case 'X': { /* ECH */
        cell_t *s = screen(t);
        cell_t b = cell_blank(t);
        int n = a0 ? a0 : 1;
        for (int x = t->cx; x < t->cx + n && x < t->cols; x++) s[t->cy * t->cols + x] = b;
        mark_dirty(t, t->cy, t->cy);
        break;
    }
    case 'P': { /* DCH */
        cell_t *s = screen(t);
        cell_t b = cell_blank(t);
        int n = a0 ? a0 : 1;
        int avail = t->cols - t->cx;
        if (n > avail) n = avail;
        for (int x = t->cx; x + n < t->cols; x++) s[t->cy * t->cols + x] = s[t->cy * t->cols + x + n];
        for (int x = t->cols - n; x < t->cols; x++) s[t->cy * t->cols + x] = b;
        mark_dirty(t, t->cy, t->cy);
        break;
    }
    case '@': { /* ICH */
        cell_t *s = screen(t);
        cell_t b = cell_blank(t);
        int n = a0 ? a0 : 1;
        for (int x = t->cols - 1; x >= t->cx + n; x--) s[t->cy * t->cols + x] = s[t->cy * t->cols + x - n];
        for (int x = t->cx; x < t->cx + n && x < t->cols; x++) s[t->cy * t->cols + x] = b;
        mark_dirty(t, t->cy, t->cy);
        break;
    }
    case 'L': scroll_up(t, t->top, t->bottom, a0 ? a0 : 1); break;
    case 'M': scroll_down(t, t->top, t->bottom, a0 ? a0 : 1); break;
    case 'S': scroll_up(t, t->top, t->bottom, a0 ? a0 : 1); break;
    case 'T': scroll_down(t, t->top, t->bottom, a0 ? a0 : 1); break;
    case 'r': { /* DECSTBM */
        int top = (pn > 0 && p[0]) ? p[0] - 1 : 0;
        int bot = (pn > 1 && p[1]) ? p[1] - 1 : t->rows - 1;
        if (top < bot && bot < t->rows) {
            t->top = top;
            t->bottom = bot;
            t->cx = 0;
            t->cy = top;
        }
        break;
    }
    case 'm': apply_sgr(t, p, pn); break;
    case 'h':
    case 'l': {
        bool set = (final == 'h');
        if (priv) {
            for (int i = 0; i < pn; i++) {
                if (p[i] == 25) {
                    t->cursor_visible = set;
                } else if (p[i] == 1049) {
                    if (set && !t->alt) {
                        t->saved_cx = t->cx;
                        t->saved_cy = t->cy;
                        clear_screen(t);
                        t->alt = true;
                    } else if (!set && t->alt) {
                        t->alt = false;
                        t->cx = t->saved_cx;
                        t->cy = t->saved_cy;
                        if (t->cx >= t->cols) t->cx = t->cols - 1;
                        if (t->cy >= t->rows) t->cy = t->rows - 1;
                    }
                }
            }
        }
        break;
    }
    case 'c': /* full reset */
        clear_screen(t);
        t->pen_fg = t->fg_def;
        t->pen_bg = t->bg_def;
        t->pen_attr = 0;
        t->alt = false;
        break;
    default:
        break;
    }
    mark_dirty(t, oldy, t->cy); /* cursor moved or visibility changed */
}

static void esc_dispatch(term_t *t, char c)
{
    int oldy = t->cy;
    switch (c) {
    case '7': t->saved_cx = t->cx; t->saved_cy = t->cy; t->wrap_pending = false; break;
    case '8': t->cx = t->saved_cx; t->cy = t->saved_cy; t->wrap_pending = false; break;
    case 'D': scroll_up(t, 0, t->rows - 1, 1); break;
    case 'M':
        if (t->cy == 0) scroll_down(t, 0, t->rows - 1, 1);
        else t->cy--;
        break;
    default:
        break;
    }
    mark_dirty(t, oldy, t->cy); /* cursor may have moved */
}

void term_feed(term_t *t, const uint8_t *data, int len)
{
    if (!t || !t->cells) {
        return; /* grid alloc failed: drop output rather than NULL-deref */
    }
    perf_feed_count(len);
    /* Parser state persists across calls: SSH delivers data in chunks, so an
     * escape sequence can be split mid-way. Load persisted state, parse, save
     * it back. params[] is written through the pointer into the struct. */
    t->dirty_y0 = -1;
    t->dirty_y1 = -1;
    int st = t->p_st;
    int *params = t->p_params;
    int pn = t->p_pn;
    bool priv = t->p_priv;

    for (int i = 0; i < len; i++) {
        uint8_t b = data[i];
        switch (st) {
        case ST_GROUND:
            if (t->utf8_need > 0) {
                /* mid multi-byte sequence (state survives across feed calls) */
                if ((b & 0xc0) == 0x80) {
                    t->utf8_cp = (t->utf8_cp << 6) | (b & 0x3f);
                    if (--t->utf8_need == 0) {
                        /* substitute before the uint16 cast: non-BMP emoji
                         * codepoints would truncate past glyph_sub */
                        put_char(t, glyph_sub(t->utf8_cp));
                    }
                } else {
                    t->utf8_need = 0; /* invalid continuation: resync, drop byte */
                }
                break;
            }
            if (b == 0x1b) {
                st = ST_ESC;
            } else if (b == '\r') {
                t->wrap_pending = false;
                if (t->cx != 0) {
                    t->cx = 0;
                    mark_dirty(t, t->cy, t->cy); /* cursor moved: repaint row */
                }
            } else if (b == '\n') {
                line_feed(t);
            } else if (b == 0x08) {
                /* bash/readline answers left-arrow with BS: the cursor moves
                 * without any cell write — the row must be marked dirty or the
                 * cursor stays visually frozen until the next write redraws */
                if (t->cx > 0) {
                    t->cx--;
                    mark_dirty(t, t->cy, t->cy);
                }
            } else if (b == '\t') {
                t->wrap_pending = false;
                int nx = (t->cx + 8) & ~7;
                if (nx >= t->cols) nx = t->cols - 1;
                if (nx != t->cx) {
                    t->cx = nx;
                    mark_dirty(t, t->cy, t->cy);
                }
            } else if (b >= 0x20 && b <= 0x7e) {
                put_char(t, b);
            } else if (b >= 0xc2 && b <= 0xf7) {
                /* UTF-8 leading byte: 2/3/4-byte sequence */
                if (b <= 0xdf) {
                    t->utf8_need = 1;
                    t->utf8_cp = b & 0x1f;
                } else if (b <= 0xef) {
                    t->utf8_need = 2;
                    t->utf8_cp = b & 0x0f;
                } else {
                    t->utf8_need = 3;
                    t->utf8_cp = b & 0x07;
                }
            }
            /* 0x07 (BEL), other C0, stray continuation bytes: ignored */
            break;
        case ST_ESC:
            if (b == '[') {
                st = ST_CSI;
                pn = 0;
                priv = false;
            } else if (b == ']') {
                st = ST_OSC; /* consume OSC payload until BEL or ESC \ */
            } else if (b >= 0x20 && b <= 0x2f) {
                st = ST_ESC_INT; /* intermediate byte: designator seq, final byte follows */
            } else {
                esc_dispatch(t, (char)b);
                st = ST_GROUND;
            }
            break;
        case ST_ESC_INT:
            /* final byte of ESC <inter> <final> (e.g. ESC ( B = ASCII charset):
             * consumed as a no-op — only ASCII is supported, no charset switching */
            st = ST_GROUND;
            break;
        case ST_OSC:
            if (b == 0x07) {
                st = ST_GROUND;
            } else if (b == 0x1b) {
                st = ST_ESC; /* ESC \ terminates; '\\' dispatch is a no-op */
            }
            break;
        case ST_CSI:
            if (b == '?') {
                priv = true;
            } else if (b >= '0' && b <= '9') {
                if (pn == 0) params[pn++] = 0;
                params[pn - 1] = params[pn - 1] * 10 + (b - '0');
                if (params[pn - 1] > 9999) params[pn - 1] = 9999;
            } else if (b == ';' || b == ':') {
                if (pn < 16) params[pn++] = 0;
            } else if (b >= 0x20 && b <= 0x2f) {
                /* CSI intermediate byte: consumed, sequence continues —
                 * e.g. the space in DECSCUSR "\e[2 q"; previously we bailed
                 * here and printed the final byte ('q') as text */
            } else if (b >= 0x40 && b <= 'z') {
                csi_dispatch(t, (char)b, params, pn, priv);
                st = ST_GROUND;
            } else {
                st = ST_GROUND; /* unknown intermediate: bail */
            }
            break;
        default:
            st = ST_GROUND;
            break;
        }
    }
    t->p_st = st;
    t->p_pn = pn;
    t->p_priv = priv;
    /* Invalidate the touched row band: a full-widget redraw costs ~120 ms,
     * a one-row echo a few ms. Every cell-writing op marks its rows. While
     * the scrollback overlay is open the view is frozen — the ring keeps
     * filling but the screen does not repaint until the overlay closes. */
    if (t->dirty_y0 >= 0 && t->hist_off == 0) {
        lv_area_t full;
        lv_obj_get_content_coords(t->obj, &full);
        lv_area_t a = {
            .x1 = full.x1,
            .x2 = full.x2,
            .y1 = full.y1 + t->dirty_y0 * t->line_h,
            .y2 = full.y1 + (t->dirty_y1 + 1) * t->line_h,
        };
        lv_obj_invalidate_area(t->obj, &a);
    }
}

void term_clear(term_t *t)
{
    t->p_st = ST_GROUND;
    t->p_pn = 0;
    t->p_priv = false;
    t->utf8_need = 0;
    clear_screen(t);
    /* full redraw once: the relogged-in shell has no full-screen repaint */
    lv_obj_invalidate(t->obj);
}

static long g_term_draws = 0;

void term_debug(term_t *t)
{
    int nb_main = 0, nb_alt = 0;
    size_t n = (size_t)t->cols * t->rows;
    for (size_t i = 0; i < n; i++) {
        if (t->cells[i].ch > 32) nb_main++;
        if (t->cells_alt && t->cells_alt[i].ch > 32) nb_alt++;
    }
    ESP_LOGI("termdbg",
             "alt=%d cx=%d cy=%d curvis=%d top=%d bot=%d nb_main=%d nb_alt=%d draws=%ld",
             t->alt, t->cx, t->cy, t->cursor_visible, t->top, t->bottom,
             nb_main, nb_alt, g_term_draws);

    /* dump grid rows to find where GPU lines are */
    for (int y = 0; y < t->rows; y++) {
        char line[256];
        int pos = 0;
        for (int x = 0; x < t->cols && pos < 200; x++) {
            uint16_t ch = t->cells[y * t->cols + x].ch;
            if (ch >= 32 && ch <= 126) line[pos++] = (char)ch;
        }
        line[pos] = '\0';
        if (pos > 0) ESP_LOGI("grid", "row %2d: %.140s", y, line);
    }
}

/* ---------- rendering ---------- */

static inline bool color_eq(lv_color_t a, lv_color_t b)
{
    return a.red == b.red && a.green == b.green && a.blue == b.blue;
}

static void draw_cell_bg(lv_layer_t *layer, int ox, int oy, term_t *t, int x, int y,
                         int w, lv_color_t bg)
{
#if CONFIG_CYBERDECK_PERF
    perf_call_count(PERF_C_RECT);
#endif
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.bg_color = bg;
    rd.bg_opa = LV_OPA_COVER;
    rd.radius = 0;
    lv_area_t a = {
        .x1 = ox + x * t->char_w,
        .y1 = oy + y * t->line_h,
        .x2 = ox + (x + w) * t->char_w,
        .y2 = oy + (y + 1) * t->line_h,
    };
    lv_draw_rect(layer, &rd, &a);
}

static void draw_text_run(lv_layer_t *layer, int ox, int oy, term_t *t, int x, int y,
                          const char *text, int len, lv_color_t fg, uint8_t attr)
{
#if CONFIG_CYBERDECK_PERF
    perf_call_count(PERF_C_LABEL);
    perf_call_count(PERF_C_RUN);
#endif
    lv_draw_label_dsc_t ld;
    lv_draw_label_dsc_init(&ld);
    ld.text = text;
    ld.text_length = len;
    ld.font = t->font;
    ld.color = fg;
    lv_area_t a = {
        .x1 = ox + x * t->char_w,
        .y1 = oy + y * t->line_h,
        .x2 = ox + (x + len) * t->char_w,
        .y2 = oy + (y + 1) * t->line_h,
    };
    lv_draw_label(layer, &ld, &a);
    if (attr & 1) { /* pseudo-bold: second pass shifted 1px */
        ld.ofs_x = 1;
#if CONFIG_CYBERDECK_PERF
        perf_call_count(PERF_C_LABEL);
#endif
        lv_draw_label(layer, &ld, &a);
        ld.ofs_x = 0;
    }
    if (attr & 4) { /* underline */
        lv_draw_rect_dsc_t rd;
        lv_draw_rect_dsc_init(&rd);
        rd.bg_color = fg;
        rd.bg_opa = LV_OPA_COVER;
        rd.radius = 0;
        lv_area_t u = {
            .x1 = a.x1,
            .y1 = a.y2,
            .x2 = a.x2,
            .y2 = a.y2,
        };
        lv_draw_rect(layer, &rd, &u);
    }
}

/* ---------- procedural glyphs: box-drawing + block elements ---------- */

static bool is_procedural_glyph(uint16_t ch)
{
    return (ch >= 0x2500 && ch <= 0x257f) /* box drawing */
        || (ch >= 0x2580 && ch <= 0x259f) /* block elements */
        || (ch >= 0x2800 && ch <= 0x28ff) /* braille */
        || ch == 0x25a0                   /* ■ black square */
        || ch == 0x25b2 || ch == 0x25bc   /* ▲ ▼ triangles */
        || ch == 0x00b0                   /* ° degree */
        || (ch >= 0x2190 && ch <= 0x2193)/* ← ↑ → ↓ arrows */
        || ch == 0x00b9 || ch == 0x00b2 || ch == 0x00b3 || ch == 0x2074 /* ¹²³⁴ */
        || ch == 0x21b5;                  /* ↵ return */
}

/* direction bitmask for a box-drawing codepoint: 1=up 2=down 4=left 8=right */
static int box_dirs(uint16_t cp)
{
    switch (cp) {
        /* light */
        case 0x2500: return 0x0c; /* ─ */
        case 0x2502: return 0x03; /* │ */
        case 0x250c: return 0x0a; /* ┌ */
        case 0x2510: return 0x06; /* ┐ */
        case 0x2514: return 0x09; /* └ */
        case 0x2518: return 0x05; /* ┘ */
        case 0x251c: return 0x0b; /* ├ */
        case 0x2524: return 0x07; /* ┤ */
        case 0x252c: return 0x0e; /* ┬ */
        case 0x2534: return 0x0d; /* ┴ */
        case 0x253c: return 0x0f; /* ┼ */
        /* heavy */
        case 0x2501: return 0x0c;
        case 0x2503: return 0x03;
        case 0x250f: return 0x0a;
        case 0x2513: return 0x06;
        case 0x2517: return 0x09;
        case 0x251b: return 0x05;
        case 0x2523: return 0x0b;
        case 0x252b: return 0x07;
        case 0x2533: return 0x0e;
        case 0x253b: return 0x0d;
        case 0x254b: return 0x0f;
        /* double */
        case 0x2550: return 0x0c;
        case 0x2551: return 0x03;
        case 0x2554: return 0x0a;
        case 0x2557: return 0x06;
        case 0x255a: return 0x09;
        case 0x255d: return 0x05;
        case 0x2560: return 0x0b;
        case 0x2563: return 0x07;
        case 0x2566: return 0x0e;
        case 0x2569: return 0x0d;
        case 0x256c: return 0x0f;
        /* rounded corners (btop uses these heavily) */
        case 0x256d: return 0x0a; /* ╭ */
        case 0x256e: return 0x06; /* ╮ */
        case 0x256f: return 0x05; /* ╯ */
        case 0x2570: return 0x09; /* ╰ */
        default: return 0;
    }
}

/* Glyph raster target: either live layer rects (fallback path) or an A8 mask
 * buffer (pre-render path). One geometry implementation, two outputs. */
typedef struct {
    lv_layer_t *layer; /* rect mode: non-NULL */
    uint8_t *buf;      /* mask mode: non-NULL, A8 row-major */
    int stride, w, h;
    lv_color_t color;
} glyph_paint_t;

static void gp_fill(glyph_paint_t *p, int x1, int y1, int x2, int y2)
{
    if (p->buf) {
        if (x1 < 0) x1 = 0;
        if (y1 < 0) y1 = 0;
        if (x2 >= p->w) x2 = p->w - 1;
        if (y2 >= p->h) y2 = p->h - 1;
        if (x2 < x1 || y2 < y1) return;
        for (int y = y1; y <= y2; y++) {
            memset(p->buf + y * p->stride + x1, 255, (size_t)(x2 - x1 + 1));
        }
        return;
    }
#if CONFIG_CYBERDECK_PERF
    perf_call_count(PERF_C_RECT);
#endif
    lv_draw_rect_dsc_t rd;
    lv_draw_rect_dsc_init(&rd);
    rd.bg_color = p->color;
    rd.bg_opa = LV_OPA_COVER;
    rd.radius = 0;
    lv_area_t a = { .x1 = x1, .y1 = y1, .x2 = x2, .y2 = y2 };
    lv_draw_rect(p->layer, &rd, &a);
}

/* Geometry for one glyph, painted via gp_fill. Coordinates absolute for the
 * layer path, cell-local (0,0) for the mask path. cw/lh from the paint target. */
static void proc_glyph(glyph_paint_t *p, int left, int top, uint16_t ch)
{
    int cw = p->w, lh = p->h;
    int right = left + cw;
    int bottom = top + lh;
    int thick = 1; /* was 2px at lh>=12 — user asked 1px thinner */

    if (ch >= 0x2500 && ch <= 0x257f) {
        int dirs = box_dirs(ch);
        if (!dirs) return;
        int cx = left + cw / 2;
        int cy = top + lh / 2;
        if (dirs & 1) gp_fill(p, cx - thick / 2, top, cx + thick / 2, cy);    /* up */
        if (dirs & 2) gp_fill(p, cx - thick / 2, cy, cx + thick / 2, bottom); /* down */
        if (dirs & 4) gp_fill(p, left, cy - thick / 2, cx, cy + thick / 2);   /* left */
        if (dirs & 8) gp_fill(p, cx, cy - thick / 2, right, cy + thick / 2);  /* right */
        return;
    }

    /* block elements */
    if (ch == 0x2588) {                              /* █ full block */
        gp_fill(p, left, top, right, bottom);
    } else if (ch == 0x2580) {                       /* ▀ upper half */
        gp_fill(p, left, top, right, top + lh / 2);
    } else if (ch == 0x2584) {                       /* ▄ lower half */
        gp_fill(p, left, top + lh / 2, right, bottom);
    } else if (ch == 0x258c) {                       /* ▌ left half */
        gp_fill(p, left, top, left + cw / 2, bottom);
    } else if (ch == 0x2590 || ch == 0x2595) {       /* ▐ ▕ right half */
        gp_fill(p, left + cw / 2, top, right, bottom);
    } else if (ch >= 0x2581 && ch <= 0x2587) {       /* ▁▂▃▄▅▆▇ bottom n/8 */
        int n = ch - 0x2580;
        int h = lh * n / 8;
        gp_fill(p, left, bottom - h, right, bottom);
    } else if (ch >= 0x2591 && ch <= 0x2593) {       /* ░▒▓ shades: dot grid */
        int dens = ch - 0x2590; /* 1=light 2=medium 3=dark */
        int bs = 2;
        int idx = 0;
        for (int yy = top; yy < bottom; yy += bs) {
            for (int xx = left; xx < right; xx += bs) {
                bool fill;
                if (dens == 2) fill = (idx % 2) == 0;      /* ~50% checkerboard */
                else if (dens == 1) fill = (idx % 4) == 0; /* ~25% */
                else fill = (idx % 4) != 0;                 /* ~75% */
                if (fill) gp_fill(p, xx, yy, xx + bs - 1, yy + bs - 1);
                idx++;
            }
        }
    }
    /* braille: 2x4 dot matrix (U+2800..U+28FF) — btop meter/graph glyphs */
    if (ch >= 0x2800 && ch <= 0x28ff) {
        int bits = ch & 0xff;
        static const uint8_t colx[8] = { 0, 0, 0, 1, 1, 1, 0, 1 };
        static const uint8_t rowy[8] = { 0, 1, 2, 0, 1, 2, 3, 3 };
        int d = 0; /* 1px dots — max separation between the 2x4 matrix */
        for (int b = 0; b < 8; b++) {
            if (bits & (1 << b)) {
                int px = left + (colx[b] ? cw * 3 / 4 : cw / 4);
                int py = top + lh * (2 * rowy[b] + 1) / 8;
                gp_fill(p, px - d, py - d, px + d, py + d);
            }
        }
        return;
    }
    /* ■ black square */
    if (ch == 0x25a0) {
        gp_fill(p, left + 1, top + 1, right - 1, bottom - 1);
        return;
    }
    /* ▲ ▼ triangles */
    if (ch == 0x25b2 || ch == 0x25bc) {
        bool up = (ch == 0x25b2);
        int cx = left + cw / 2;
        for (int yy = top; yy < bottom; yy++) {
            int t = (yy - top) * 255 / (lh > 0 ? lh : 1); /* 0 top .. 255 bottom */
            int frac = up ? t : 255 - t;
            int hw = cw * frac / 510;
            gp_fill(p, cx - hw, yy, cx + hw, yy);
        }
        return;
    }
    /* ° degree: small circle near the top */
    if (ch == 0x00b0) {
        int r = lh / 6; if (r < 2) r = 2;
        int cx = left + cw / 2, cy = top + r + 1;
        for (int dy = -r; dy <= r; dy++) {
            int n = r * r - dy * dy, w = 0;
            while ((w + 1) * (w + 1) <= n) w++;
            gp_fill(p, cx - w, cy + dy, cx + w, cy + dy);
        }
        return;
    }
    /* ← ↑ → ↓ arrows: shaft + triangular head */
    if (ch >= 0x2190 && ch <= 0x2193) {
        int cx = left + cw / 2, cy = top + lh / 2;
        int dir = ch - 0x2190; /* 0=left 1=up 2=right 3=down */
        int head = (cw < lh ? cw : lh) / 3; if (head < 3) head = 3;
        if (dir == 0)      gp_fill(p, left, cy - thick / 2, right - head, cy + thick / 2);
        else if (dir == 2) gp_fill(p, left + head, cy - thick / 2, right, cy + thick / 2);
        else if (dir == 1) gp_fill(p, cx - thick / 2, top + head, cx + thick / 2, bottom);
        else               gp_fill(p, cx - thick / 2, top, cx + thick / 2, bottom - head);
        for (int i = 0; i < head; i++) {
            int hw;
            if (dir == 0)      { hw = lh * i / (2 * head); gp_fill(p, left + i, cy - hw, left + i, cy + hw); }
            else if (dir == 2) { hw = lh * i / (2 * head); gp_fill(p, right - 1 - i, cy - hw, right - 1 - i, cy + hw); }
            else if (dir == 1) { hw = cw * i / (2 * head); gp_fill(p, cx - hw, top + i, cx + hw, top + i); }
            else               { hw = cw * i / (2 * head); gp_fill(p, cx - hw, bottom - 1 - i, cx + hw, bottom - 1 - i); }
        }
        return;
    }
    /* superscript digits ¹²³⁴: tiny 3x5 pixel glyphs, raised to top-right */
    {
        int dg = -1;
        if (ch == 0x00b9) dg = 0;
        else if (ch == 0x00b2) dg = 1;
        else if (ch == 0x00b3) dg = 2;
        else if (ch == 0x2074) dg = 3;
        if (dg >= 0) {
            static const uint8_t gd[4][5] = {
                { 0x2, 0x6, 0x2, 0x2, 0x7 }, /* 1 */
                { 0x7, 0x1, 0x7, 0x4, 0x7 }, /* 2 */
                { 0x7, 0x1, 0x7, 0x1, 0x7 }, /* 3 */
                { 0x5, 0x5, 0x7, 0x1, 0x1 }, /* 4 */
            };
            int bh = lh / 2;
            int bw = cw / 2 + 1;
            int sx = left + cw - bw; if (sx < left) sx = left;
            int sy = top + 1;
            for (int r = 0; r < 5; r++) {
                uint8_t rb = gd[dg][r];
                for (int c = 0; c < 3; c++) {
                    if (rb & (1 << (2 - c))) {
                        int x1 = sx + c * bw / 3, x2 = sx + (c + 1) * bw / 3 - 1;
                        int y1 = sy + r * bh / 5, y2 = sy + (r + 1) * bh / 5 - 1;
                        if (x2 < x1) x2 = x1;
                        if (y2 < y1) y2 = y1;
                        gp_fill(p, x1, y1, x2, y2);
                    }
                }
            }
            return;
        }
    }
    /* ↵ return: shaft down, turn left, left-pointing arrowhead */
    if (ch == 0x21b5) {
        int sx = left + cw * 3 / 4;
        int by = top + lh * 2 / 3;
        gp_fill(p, sx - thick / 2, top + 1, sx + thick / 2, by);
        gp_fill(p, left + 1, by - thick / 2, sx, by + thick / 2);
        int ah = lh / 4; if (ah < 2) ah = 2;
        for (int i = 0; i < ah; i++) {
            gp_fill(p, left + 1 + i, by - i, left + 1 + i, by + i);
        }
        return;
    }
    /* quadrant / other block elements: not drawn */
}

/* Codepoint table for the pre-rendered glyph masks, in index order. Ranges:
 * box 0x2500-0x257f (128), blocks 0x2580-0x259f (32), braille 0x2800-0x28ff
 * (256), then PROC_SINGLE_N singles is_procedural_glyph accepts. */
static const uint16_t PROC_SINGLES[] = {
    0x25a0, 0x25b2, 0x25bc, 0x00b0, 0x2190, 0x2191, 0x2192, 0x2193,
    0x00b9, 0x00b2, 0x00b3, 0x2074, 0x21b5,
};
#define PROC_SINGLE_N ((int)(sizeof(PROC_SINGLES) / sizeof(PROC_SINGLES[0])))
#define PROC_BASE_BOX 0
#define PROC_BASE_BLK 128
#define PROC_BASE_BRA 160
#define PROC_BASE_SGL (PROC_BASE_BRA + 256)
#define PROC_N (PROC_BASE_SGL + PROC_SINGLE_N)

static uint16_t proc_cp(int i)
{
    if (i < PROC_BASE_BLK) return 0x2500 + i;
    i -= PROC_BASE_BLK;
    if (i < 32) return 0x2580 + i;
    i -= 32;
    if (i < 256) return 0x2800 + i;
    i -= 256;
    return i < PROC_SINGLE_N ? PROC_SINGLES[i] : 0;
}

/* Index into the glyph table for a procedural codepoint, or -1. */
static int proc_index(uint16_t ch)
{
    if (ch >= 0x2500 && ch <= 0x257f) return ch - 0x2500;
    if (ch >= 0x2580 && ch <= 0x259f) return PROC_BASE_BLK + ch - 0x2580;
    if (ch >= 0x2800 && ch <= 0x28ff) return PROC_BASE_BRA + ch - 0x2800;
    for (int i = 0; i < PROC_SINGLE_N; i++) {
        if (PROC_SINGLES[i] == ch) return PROC_BASE_SGL + i;
    }
    return -1;
}

/* Rasterize every procedural codepoint into A8 masks sized char_w×line_h.
 * Empty glyphs get a NULL descriptor (drawn as nothing). PSRAM-resident:
 * read-only, cached by the MMU, never written at runtime. */
static void proc_build(term_t *t)
{
    int cw = t->char_w, lh = t->line_h;
    if (cw <= 0 || lh <= 0) return;
    int stride = (cw + 3) & ~3; /* LVGL A8 stride alignment */
    size_t sz = (size_t)PROC_N * stride * lh;
    t->glyph_a8 = heap_caps_malloc_prefer(sz, MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    t->glyph_img = heap_caps_malloc_prefer(PROC_N * sizeof(lv_image_dsc_t),
                                           MALLOC_CAP_SPIRAM, MALLOC_CAP_INTERNAL);
    if (!t->glyph_a8 || !t->glyph_img) {
        heap_caps_free(t->glyph_a8); t->glyph_a8 = NULL;
        heap_caps_free(t->glyph_img); t->glyph_img = NULL;
        ESP_LOGW("term", "glyph masks alloc failed (%u B) — rect fallback", (unsigned)sz);
        return;
    }
    memset(t->glyph_a8, 0, sz);
    t->glyph_stride = stride;
    for (int i = 0; i < PROC_N; i++) {
        uint8_t *m = t->glyph_a8 + (size_t)i * stride * lh;
        glyph_paint_t p = {
            .layer = NULL, .buf = m, .stride = stride, .w = cw, .h = lh,
        };
        proc_glyph(&p, 0, 0, proc_cp(i));
        lv_image_dsc_t *d = &t->glyph_img[i];
        memset(d, 0, sizeof(*d));
        /* skip fully empty glyphs (e.g. unmapped box codepoints) */
        bool empty = true;
        for (int y = 0; y < lh && empty; y++) {
            for (int x = 0; x < cw; x++) {
                if (m[y * stride + x]) { empty = false; break; }
            }
        }
        if (empty) continue; /* descriptor stays zeroed → NULL data */
        d->header.magic = LV_IMAGE_HEADER_MAGIC;
        d->header.cf = LV_COLOR_FORMAT_A8;
        d->header.w = cw;
        d->header.h = lh;
        d->header.stride = stride;
        d->data = m;
        d->data_size = (uint32_t)stride * lh; /* decoder validates size >= stride*h */
    }
    ESP_LOGI("term", "glyph masks: %d glyphs %dx%d stride=%d (%u B)",
             PROC_N, cw, lh, stride, (unsigned)sz);
}

static void proc_free(term_t *t)
{
    heap_caps_free(t->glyph_a8);
    t->glyph_a8 = NULL;
    heap_caps_free(t->glyph_img);
    t->glyph_img = NULL;
}

/* Stack row cache for the draw loop; wider grids read PSRAM directly. */
#define TERM_MAX_COLS 128

static void term_draw_cb(lv_event_t *e)
{
    g_term_draws++;
#if CONFIG_CYBERDECK_PERF
    int64_t t0 = esp_timer_get_time();
#endif
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_obj_t *obj = lv_event_get_current_target(e);
    term_t *t = lv_obj_get_user_data(obj);
    if (!t || !t->cells) {
#if CONFIG_CYBERDECK_PERF
        perf_draw_accum(esp_timer_get_time() - t0);
#endif
        return;
    }

    /* background first, so text always sits on the terminal colour */
    lv_area_t full;
    lv_obj_get_content_coords(obj, &full);
    int ox = full.x1, oy = full.y1;
    {
        lv_draw_rect_dsc_t rd;
        lv_draw_rect_dsc_init(&rd);
        rd.bg_color = t->bg_def;
        rd.bg_opa = LV_OPA_COVER;
        rd.radius = 0;
        lv_draw_rect(layer, &rd, &full);
    }

    cell_t *s = screen(t);
    char textbuf[256];

    /* Scrollback overlay: hist_off > 0 renders frozen history (ring rows)
     * stitched with the top of the live screen; the cursor is hidden. */
    bool ov = t->hist_off > 0 && t->hist_count > 0;
    int vt0 = ov ? t->hist_count - t->hist_off : 0;

    for (int y = 0; y < t->rows; y++) {
        /* PSRAM row locality: the cell loop touches each cell 2-3x (run scan,
         * text copy); over the octal-PSRAM bus contending with RGB scanout,
         * a 1 KB stack copy per row is faster than scattered PSRAM reads. */
        cell_t rowbuf[TERM_MAX_COLS];
        const cell_t *rowp = rowbuf;
        const cell_t *src;
        if (ov) {
            int v = vt0 + y;
            src = (v < t->hist_count) ? hist_row(t, v)
                                      : s + (size_t)(v - t->hist_count) * t->cols;
        } else {
            src = s + (size_t)y * t->cols;
        }
        if (t->cols <= TERM_MAX_COLS) {
            memcpy(rowbuf, src, (size_t)t->cols * sizeof(cell_t));
        } else {
            rowp = src;
        }
        int x = 0;
        while (x < t->cols) {
            const cell_t *c = &rowp[x];
            lv_color_t fg = c->fg, bg = c->bg;
            uint8_t attr = c->attr;
            if (attr & 2) { /* reverse */
                lv_color_t tmp = fg;
                fg = bg;
                bg = tmp;
            }
            /* bg segment: consecutive cells with the same effective bg become
             * ONE rect (btop bars are long same-bg spans; per-cell rects were
             * the dominant rect cost). */
            int xs = x;
            while (x < t->cols) {
                lv_color_t b2 = rowp[x].bg, f2 = rowp[x].fg;
                if (rowp[x].attr & 2) {
                    lv_color_t tmp = f2;
                    f2 = b2;
                    b2 = tmp;
                }
                if (!color_eq(b2, bg)) break;
                x++;
            }
            if (!color_eq(bg, t->bg_def)) {
                draw_cell_bg(layer, ox, oy, t, xs, y, x - xs, bg);
            }
            /* glyphs + text inside [xs, x); runs split on fg/attr only
             * (bg already covered by the segment rect) */
            int i = xs;
            while (i < x) {
                const cell_t *pc = &rowp[i];
                if (is_procedural_glyph(pc->ch)) {
#if CONFIG_CYBERDECK_PERF
                    perf_call_count(PERF_C_PROC);
#endif
                    lv_color_t pfg = pc->fg, pbg = pc->bg;
                    if (pc->attr & 2) {
                        lv_color_t tmp = pfg;
                        pfg = pbg;
                        pbg = tmp;
                    }
                    int gi = proc_index(pc->ch);
                    if (t->glyph_img && gi >= 0 && t->glyph_img[gi].data) {
                        /* one blended A8 image per glyph instead of up to 8 rects */
                        lv_draw_image_dsc_t id;
                        lv_draw_image_dsc_init(&id);
                        id.src = &t->glyph_img[gi];
                        id.recolor = pfg;
                        lv_area_t a = {
                            .x1 = ox + i * t->char_w,
                            .y1 = oy + y * t->line_h,
                            .x2 = ox + (i + 1) * t->char_w - 1,
                            .y2 = oy + (y + 1) * t->line_h - 1,
                        };
                        lv_draw_image(layer, &id, &a);
                    } else {
                        glyph_paint_t gp = {
                            .layer = layer, .buf = NULL, .stride = 0,
                            .w = t->char_w, .h = t->line_h, .color = pfg,
                        };
                        proc_glyph(&gp, ox + i * t->char_w, oy + y * t->line_h, pc->ch);
                    }
                    i++;
                    continue;
                }
                int x0 = i;
                lv_color_t fg2 = pc->fg, bg2 = pc->bg;
                uint8_t at2 = pc->attr;
                if (at2 & 2) {
                    lv_color_t tmp = fg2;
                    fg2 = bg2;
                    bg2 = tmp;
                }
                while (i < x) {
                    if (is_procedural_glyph(rowp[i].ch)) break;
                    const cell_t *c2 = &rowp[i];
                    lv_color_t f2 = c2->fg, b2 = c2->bg;
                    if (c2->attr & 2) {
                        lv_color_t tmp = f2;
                        f2 = b2;
                        b2 = tmp;
                    }
                    if (!color_eq(f2, fg2) || (c2->attr & ~2) != (at2 & ~2)) break;
                    i++;
                }
                int tn = i - x0;
                if (tn <= 0) { i++; continue; } /* safety */
                if (tn > (int)sizeof(textbuf) - 1) tn = (int)sizeof(textbuf) - 1;
                for (int k = 0; k < tn; k++) {
                    uint16_t ch = rowp[x0 + k].ch;
                    textbuf[k] = (ch >= 0x20 && ch <= 0x7e) ? (char)ch : '?';
                }
                textbuf[tn] = '\0';
                draw_text_run(layer, ox, oy, t, x0, y, textbuf, tn, fg2, at2);
            }
        }
    }

    /* cursor (hidden while the scrollback overlay is open) */
    if (!ov && t->cursor_visible && t->cx < t->cols && t->cy < t->rows) {
        int x = t->cx, y = t->cy;
        draw_cell_bg(layer, ox, oy, t, x, y, 1, t->pen_fg);
        const cell_t *c = &s[y * t->cols + x];
        if (c->ch >= 0x20 && c->ch <= 0x7e) {
            char ch = (char)c->ch;
            lv_draw_label_dsc_t ld;
            lv_draw_label_dsc_init(&ld);
            ld.text = &ch;
            ld.text_length = 1;
            ld.font = t->font;
            ld.color = t->pen_bg;
            lv_area_t a = {
                .x1 = ox + x * t->char_w,
                .y1 = oy + y * t->line_h,
                .x2 = ox + (x + 1) * t->char_w,
                .y2 = oy + (y + 1) * t->line_h,
            };
            lv_draw_label(layer, &ld, &a);
        }
    }
#if CONFIG_CYBERDECK_PERF
    perf_draw_accum(esp_timer_get_time() - t0);
#endif
}

/* ---------- lifecycle ---------- */

static void alloc_cells(term_t *t)
{
    size_t n = (size_t)t->cols * t->rows * sizeof(cell_t);
    /* Main screen: read every frame by the draw handler, written on every VT
     * feed — prefer internal SRAM (faster, no contention with RGB scanout),
     * PSRAM fallback when internal is short. Alt screen (?1049) is cold:
     * PSRAM only. */
    t->cells = heap_caps_malloc_prefer(n, 2, MALLOC_CAP_INTERNAL,
                                       MALLOC_CAP_SPIRAM);
    t->cells_alt = heap_caps_malloc(n, MALLOC_CAP_SPIRAM);
    if (!t->cells) {
        ESP_LOGE("term", "cell grid alloc failed (%u B) — terminal disabled",
                 (unsigned)n);
    }
#if CONFIG_CYBERDECK_PERF
    ESP_LOGI("term", "cells %p %s %u B (int_free=%u int_largest=%u) | "
                     "alt %p %s %u B",
             t->cells,
             t->cells ? (esp_ptr_internal(t->cells) ? "SRAM" : "PSRAM") : "NULL",
             (unsigned)n,
             (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
             (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
             t->cells_alt,
             t->cells_alt ? (esp_ptr_internal(t->cells_alt) ? "SRAM" : "PSRAM")
                          : "NULL",
             (unsigned)n);
#endif
}

term_t *term_create(lv_obj_t *parent, int cols, int rows, const lv_font_t *font)
{
    term_t *t = calloc(1, sizeof(term_t));
    if (!t) {
        return NULL;
    }
    t->font = font;
    t->fg_def = term_fg_def();
    t->bg_def = term_bg_def();
    t->pen_fg = t->fg_def;
    t->pen_bg = t->bg_def;
    t->cursor_visible = true;

    t->obj = lv_obj_create(parent);
    lv_obj_set_size(t->obj, LV_PCT(100), LV_PCT(100));
    /* The theme's card style gives plain objects pad 20; the terminal draws
     * from its content coords, so any padding shifts the grid: gap on the
     * left, cut on the right, short at the bottom. */
    lv_obj_set_style_pad_all(t->obj, 0, 0);
    lv_obj_set_style_bg_color(t->obj, t->bg_def, 0);
    lv_obj_set_style_bg_opa(t->obj, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(t->obj, 0, 0);
    lv_obj_set_style_radius(t->obj, 0, 0);
    lv_obj_set_user_data(t->obj, t);
    lv_obj_add_event_cb(t->obj, term_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    lv_font_glyph_dsc_t d;
    lv_font_get_glyph_dsc(font, &d, 'M', 'M');
    t->char_w = d.adv_w > 0 ? d.adv_w : 8;
    t->line_h = lv_font_get_line_height(font);

    term_set_grid(t, cols, rows, font);
    return t;
}

void term_set_grid(term_t *t, int cols, int rows, const lv_font_t *font)
{
    if (cols <= 0 || rows <= 0) {
        return;
    }
    /* Preserve content across a resize (pane move / split toggle / font
     * change): copy the old grid into the new buffers, clear only what's new.
     * The copy must happen BEFORE the old buffers are freed: alloc_cells can
     * hand back the very blocks just freed (same size class), and copying
     * after the free then reads blanks/garbage. */
    int ocols = t->cols, orows = t->rows;
    cell_t *oc = t->cells, *oa = t->cells_alt;
    int ocx = t->cx, ocy = t->cy;
    t->font = font;
    lv_font_glyph_dsc_t d;
    lv_font_get_glyph_dsc(font, &d, 'M', 'M');
    t->char_w = d.adv_w > 0 ? d.adv_w : 8;
    t->line_h = lv_font_get_line_height(font);
    t->cols = cols;
    t->rows = rows;
    alloc_cells(t);
    hist_alloc(t); /* ring sized by the new grid; history dropped on resize */
    proc_free(t);
    proc_build(t);
    clear_screen(t);
    /* overlap copy: main + alt screen */
    int cc = ocols < cols ? ocols : cols;
    int rr = orows < rows ? orows : rows;
    if (oc) {
        for (int y = 0; y < rr; y++) {
            memcpy(&t->cells[y * cols], &oc[y * ocols], (size_t)cc * sizeof(cell_t));
        }
    }
    if (oa && t->cells_alt) {
        for (int y = 0; y < rr; y++) {
            memcpy(&t->cells_alt[y * cols], &oa[y * ocols], (size_t)cc * sizeof(cell_t));
        }
    }
    heap_caps_free(oc);
    heap_caps_free(oa);
    t->cx = ocx < cols ? ocx : cols - 1;
    t->cy = ocy < rows ? ocy : rows - 1;
    t->pen_fg = t->fg_def;
    t->pen_bg = t->bg_def;
    t->pen_attr = 0;
    lv_obj_invalidate(t->obj);
}

void term_destroy(term_t *t)
{
    if (!t) {
        return;
    }
    if (t->obj) {
        lv_obj_del(t->obj);
    }
    if (t->cells) {
        heap_caps_free(t->cells);
    }
    if (t->cells_alt) {
        heap_caps_free(t->cells_alt);
    }
    heap_caps_free(t->hist);
    proc_free(t);
    free(t);
}

int term_cols(const term_t *t)
{
    return t ? t->cols : 0;
}

/* Sim-only: dump the screen grid as plain text (diff harness). */
void term_dump_grid(const term_t *t)
{
    if (!t) {
        return;
    }
    cell_t *s = t->alt ? t->cells_alt : t->cells;
    for (int y = 0; y < t->rows; y++) {
        char line[512];
        int n = 0;
        for (int x = 0; x < t->cols && n < 500; x++) {
            uint16_t c = s[y * t->cols + x].ch;
            line[n++] = c >= 0x20 && c < 0x7f ? (char)c : '?';
        }
        while (n > 0 && line[n - 1] == ' ') {
            n--;
        }
        line[n] = '\0';
        if (n) {
            printf("%s\n", line);
        }
    }
}

int term_rows(const term_t *t)
{
    return t ? t->rows : 0;
}

lv_obj_t *term_obj(const term_t *t)
{
    return t ? t->obj : NULL;
}

/* ---------- scrollback API ---------- */

int term_hist_depth(const term_t *t)
{
    return t ? t->hist_count : 0;
}

bool term_hist_active(const term_t *t)
{
    return t && t->hist_off > 0 && t->hist_count > 0;
}

int term_hist_offset(const term_t *t)
{
    return t ? t->hist_off : 0;
}

/* PageUp from the live view: open the overlay at the most recent history
 * page (bottom of history at the viewport bottom). False = nothing stored. */
bool term_hist_open(term_t *t)
{
    if (!t || t->hist_count == 0) {
        return false;
    }
    t->hist_off = t->hist_count < t->rows ? t->hist_count : t->rows;
    lv_obj_invalidate(t->obj);
    return true;
}

void term_hist_close(term_t *t)
{
    if (!t || t->hist_off == 0) {
        return;
    }
    t->hist_off = 0;
    lv_obj_invalidate(t->obj);
}

/* Move the overlay view by delta lines (negative = towards older history).
 * Clamped to [0, depth]; reaching 0 closes the overlay (live view). */
void term_scroll(term_t *t, int delta_lines)
{
    if (!t) {
        return;
    }
    int off = t->hist_off - delta_lines;
    if (off < 0) {
        off = 0;
    }
    if (off > t->hist_count) {
        off = t->hist_count;
    }
    if (off == t->hist_off) {
        return;
    }
    t->hist_off = off;
    lv_obj_invalidate(t->obj);
}

/* Sim/test: dump the ring as plain text (oldest first). */
void term_hist_dump(const term_t *t)
{
    if (!t || !t->hist) {
        return;
    }
    for (int v = 0; v < t->hist_count; v++) {
        const cell_t *r = hist_row(t, v);
        char line[512];
        int n = 0;
        for (int x = 0; x < t->cols && n < 500; x++) {
            uint16_t c = r[x].ch;
            line[n++] = c >= 0x20 && c < 0x7f ? (char)c : '?';
        }
        while (n > 0 && line[n - 1] == ' ') {
            n--;
        }
        line[n] = '\0';
        printf("%s\n", line);
    }
}