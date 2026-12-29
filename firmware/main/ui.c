/* Cyberdeck UI: port of ../sim/main.c to the firmware.
 *
 * Differences vs the sim: embedded bitmap fonts instead of tiny_ttf, real
 * term_t widgets instead of label mocks, sshmgr events instead of fake tmux
 * lists, net.c WiFi instead of fake networks. All mutations happen either in
 * LVGL callbacks (adapter task) or in ui_task under the display lock.
 */

#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "lvgl.h"
#include "microlink.h"

#include "display.h"
#include "kbd.h"
#include "ml.h"
#include "net.h"
#include "prov.h"
#include "sess.h"
#include "sshkey.h"
#include "sshmgr.h"
#include "term.h"

extern const lv_font_t font_spleen16;
extern const lv_font_t font_spleen14;
extern const lv_font_t font_spleen18;
extern const lv_font_t font_spleen20;
extern const lv_font_t font_spleen12;
extern const lv_font_t font_mdi;
extern const lv_font_t font_mdi_big;

#define HOR 1024
#define VER 600
#define TOPBAR_H 32
/* black strip between top bar and content (theme pad_row = 10 px; halved,
 * the freed half went into the top bar height) */
#define TB_GAP   5
#define TB_ICON_DY 0 /* top-bar glyph nudge; set per panel calibration */
#define TABBAR_H 40
#define TAB_CAP 6 /* per pane; plus button hidden when reached */
#define MAX_TABS (2 * TAB_CAP)
/* internal padding of the terminal area: the active-view outline (§3.4)
 * strokes the termbox edge, so terminal content must not reach it */
#define TERM_PAD 5
#define SSHKEY_LINE_MAX 256 /* ed25519 authorized_keys line (~90 chars) */

/* ---- theme: dark grey, white font, neon-green highlights ---- */
#define C_BG     lv_color_hex(0x24262a)
#define C_PANEL  lv_color_hex(0x2e3238)
#define C_BTN    lv_color_hex(0x3a4046)
#define C_TERM   lv_color_hex(0x000000)
#define C_FG     lv_color_hex(0xffffff)
#define C_ACCENT lv_color_hex(0x39ff14)
#define C_ON_ACC lv_color_hex(0x0c140a)

/* Material Design Icons (Apache 2.0, Pictogrammers); plane 15 → 4-byte UTF-8 */
#define MDI_PLUS         0xF0415
#define MDI_ARROW_LEFT   0xF004D
#define MDI_ARROW_RIGHT  0xF0054
#define MDI_VIEW_SPLIT_V 0xF0BCC

#define MDI_MINUS        0xF0374
#define MDI_KEY          0xF0306

/* ---- state ---- */
typedef struct {
    int host; /* index into the runtime host list (tailnet peers) */
    int tid;  /* stable id passed to sshmgr */
    char sess[SSHM_SESS_LEN];
    int pane;
    term_t *term;
    bool tmux; /* false = plain ssh shell: closes without the kill prompt */
    uint8_t font_px; /* terminal font size; persisted per tab (sess.c) */
} tab_t;

static tab_t tabs[MAX_TABS];
static int n_tabs = 0;
static int active_tab[2] = {-1, -1}; /* shown tab per pane, -1 = none */
static int sel_tab = -1;             /* single selected (green) tab across both
                                      * panes; click again = close. -1 = none */
static bool split_mode = false;
static int cur_pane = 0;
static int next_tid = 1;

/* Keyboard routing snapshot: host/tab that terminal-mode keystrokes go to.
 * Mutated by route_update() from the UI event handlers (under the display
 * lock, microseconds) and read by kbd_term_cb on the kbd/USB task. The kbd
 * path must NOT take the display lock: btop render bursts hold it far longer
 * than any sane wait, and a dropped keystroke never re-fires (the HID report
 * diff only emits transitions — a held key stays held). */
static SemaphoreHandle_t s_route_mutex;
static struct {
    int host;
    int tid;
    bool hist; /* scrollback overlay open on the routed tab: the next typed
                * key closes it first (kbd_term_cb resume rule) */
} s_route = {-1, -1, false};

static void route_update(void)
{
    int p = cur_pane;
    int idx = active_tab[p];
    int host = -1, tid = -1;
    bool hist = false;
    if (idx >= 0 && idx < n_tabs) {
        host = tabs[idx].host;
        tid = tabs[idx].tid;
        hist = term_hist_active(tabs[idx].term);
    }
    xSemaphoreTake(s_route_mutex, portMAX_DELAY);
    s_route.host = host;
    s_route.tid = tid;
    s_route.hist = hist;
    xSemaphoreGive(s_route_mutex);
}

static lv_obj_t *root, *topbar, *content;
static lv_obj_t *pane[2], *termbox[2], *bar[2], *pane_line[2];
static lv_obj_t *sel_tab_btn = NULL; /* the selected tab's button (outline) */
static lv_group_t *grp;
static lv_obj_t *ssid_lbl = NULL, *wifi_lbl = NULL, *volt_lbl = NULL;
static lv_obj_t *cpu_lbl = NULL;
static lv_obj_t *bright_lbl = NULL;
static lv_obj_t *font_lbl = NULL;
static lv_obj_t *clock_lbl = NULL;

/* dropdown state */
typedef enum { DD_HOSTS, DD_AWAIT, DD_SESS } dd_state_t;
static lv_obj_t *dd_win = NULL;
static dd_state_t dd_state = DD_HOSTS;
static int dd_hi = 0, dd_pane = 0;
static char s_sessions[SSHM_SESS_MAX][SSHM_SESS_LEN];
static int s_n_sessions = 0;

/* session-kill confirm state (picker delete + tmux tab-close prompt) */
typedef enum { KC_KILL, KC_TABKILL } kill_ctx_t;
static lv_obj_t *kill_win = NULL;
static kill_ctx_t kill_ctx;
static int kill_host = -1, kill_tab = -1; /* KC_TABKILL: tab tid to close */
static char kill_sess[SSHM_SESS_LEN];
static char kill_pending[SSHM_SESS_LEN]; /* session with a kill in flight */

/* prompt state */
static lv_obj_t *prompt_win = NULL, *prompt_area = NULL;
static int prompt_hi = 0, prompt_pane = 0;

/* wifi state */
static lv_obj_t *wifi_win = NULL, *wifi_list = NULL;
static lv_obj_t *wifi_pwd_win = NULL, *wifi_pwd_area = NULL;
static int wifi_pwd_i = -1;
static char wifi_pwd_ssid[33] = "";
#define WIFI_SCAN_MAX NET_SCAN_MAX
static char s_scan_ssids[WIFI_SCAN_MAX][33];
static bool s_scan_known[WIFI_SCAN_MAX];
static int s_scan_n = 0;

/* error dialog */
static lv_obj_t *err_win = NULL;

/* ssh public key panel */
static lv_obj_t *sshkey_win = NULL;

static void utf8_of(uint32_t cp, char *out)
{
    if (cp < 0x80) {
        out[0] = (char)cp;
        out[1] = 0;
    } else if (cp < 0x800) {
        out[0] = (char)(0xC0 | (cp >> 6));
        out[1] = (char)(0x80 | (cp & 0x3F));
        out[2] = 0;
    } else if (cp < 0x10000) {
        out[0] = (char)(0xE0 | (cp >> 12));
        out[1] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[2] = (char)(0x80 | (cp & 0x3F));
        out[3] = 0;
    } else { /* MDI codepoints live in plane 15 (U+F0000+) → 4-byte UTF-8 */
        out[0] = (char)(0xF0 | (cp >> 18));
        out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F));
        out[3] = (char)(0x80 | (cp & 0x3F));
        out[4] = 0;
    }
}

static lv_font_t *ui_font(void)
{
    return (lv_font_t *)&font_spleen16;
}
static lv_font_t *icons_font(void)
{
    return (lv_font_t *)&font_mdi;
}
static lv_font_t *icons_font_big(void)
{
    return (lv_font_t *)&font_mdi_big;
}
static lv_font_t *term_font(int p)
{
    return (split_mode) ? (lv_font_t *)&font_spleen12 : ui_font();
}

/* Terminal font sizes a tab can be set to. 14/18/20 are rasterized from the
 * 8x16 Spleen outlines (uniform 0.875/1.125/1.25 scale → 7x14/9x18/10x20). */
typedef struct {
    uint8_t px;
    const lv_font_t *font;
} term_font_t;
static const term_font_t TERM_FONTS[] = {
    {12, &font_spleen12}, {14, &font_spleen14}, {16, &font_spleen16},
    {18, &font_spleen18}, {20, &font_spleen20},
};
#define TERM_FONT_COUNT ((int)(sizeof(TERM_FONTS) / sizeof(TERM_FONTS[0])))

static const lv_font_t *font_for_px(uint8_t px)
{
    for (int i = 0; i < TERM_FONT_COUNT; i++) {
        if (TERM_FONTS[i].px == px) {
            return TERM_FONTS[i].font;
        }
    }
    return &font_spleen16;
}

static const lv_font_t *tab_font(int idx)
{
    if (idx < 0 || idx >= n_tabs) {
        return term_font(0);
    }
    return font_for_px(tabs[idx].font_px);
}

static uint8_t default_font_px(void)
{
    return split_mode ? 12 : 16; /* keep the old pane-wide behaviour */
}

static void term_grid_font(int pane, const lv_font_t *f, int *cols, int *rows)
{
    /* Measure BOTH dimensions from the ACTUAL widget: the constant arithmetic
     * (HOR/2, VER - bars) drifts from the real flex layout — content came out
     * 557 not 568 (rows hid behind the tab bar) and 507 not 512 (the last
     * column clipped: hermes' box right border cut off). Force layout first
     * so mid-toggle relayout is measured, not guessed. Content box: the
     * termbox has TERM_PAD internal padding (the active-view outline
     * strokes its edge) and the term widget fills the content area. */
    lv_font_glyph_dsc_t d;
    lv_font_get_glyph_dsc(f, &d, 'M', 'M');
    int cw = d.adv_w > 0 ? d.adv_w : 8;
    int lh = lv_font_get_line_height(f);
    lv_obj_update_layout(termbox[pane]);
    int w = lv_obj_get_content_width(termbox[pane]);
    *cols = w > 0 ? w / cw : (split_mode ? HOR / 2 : HOR) / cw;
    int h = lv_obj_get_content_height(termbox[pane]);
    *rows = h > 0 ? h / lh : (VER - TOPBAR_H - TB_GAP - TABBAR_H - 3) / lh;
}

/* ---- widget helpers (flat: square corners, no shadows) ---- */

static void flat(lv_obj_t *o)
{
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
}

static lv_obj_t *mk_label(lv_obj_t *parent, const char *s)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, s);
    lv_obj_set_style_text_color(l, C_FG, 0);
    lv_obj_set_style_text_font(l, ui_font(), 0);
    return l;
}

static lv_obj_t *mk_btn(lv_obj_t *parent, const char *s, lv_color_t bg, lv_color_t fg,
                        lv_event_cb_t cb, void *data)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(b, fg, 0);
    flat(b);
    lv_obj_t *l = mk_label(b, s);
    lv_obj_set_style_text_color(l, fg, 0);
    lv_obj_center(l);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
    }
    if (grp) {
        lv_group_add_obj(grp, b);
    }
    return b;
}

static lv_obj_t *mk_icon_btn_f(lv_obj_t *parent, uint32_t cp, lv_color_t bg, lv_color_t fg,
                               lv_event_cb_t cb, void *data, int pad, const lv_font_t *font)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_all(b, pad, 0);
    flat(b);
    char txt[8];
    utf8_of(cp, txt);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, fg, 0);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_center(l);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
    }
    if (grp) {
        lv_group_add_obj(grp, b);
    }
    return b;
}

static lv_obj_t *mk_icon_btn(lv_obj_t *parent, uint32_t cp, lv_color_t bg, lv_color_t fg,
                             lv_event_cb_t cb, void *data, int pad)
{
    return mk_icon_btn_f(parent, cp, bg, fg, cb, data, pad, icons_font());
}

/* Top-bar variant: 1.5× glyphs (font_mdi_big), same padding. */
static lv_obj_t *mk_icon_btn_big(lv_obj_t *parent, uint32_t cp, lv_color_t bg, lv_color_t fg,
                                 lv_event_cb_t cb, void *data, int pad)
{
    return mk_icon_btn_f(parent, cp, bg, fg, cb, data, pad, icons_font_big());
}

static void style_list(lv_obj_t *list)
{
    lv_obj_set_style_bg_color(list, C_PANEL, 0);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(list, 0, 0);
    flat(list);
}

static lv_obj_t *style_row(lv_obj_t *row)
{
    lv_obj_set_style_bg_color(row, C_PANEL, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(row, C_FG, 0);
    flat(row);
    return row;
}

/* floating panel (dropdown/prompt container) */
static lv_obj_t *make_panel(int w, int h)
{
    lv_obj_t *p = lv_obj_create(lv_screen_active());
    lv_obj_set_size(p, w, h);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, C_PANEL, 0);
    flat(p);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_border_color(p, C_ACCENT, 0);
    return p;
}

/* WiFi strength percent: linear, -100 dBm → 0 %, -50 dBm → 100 %;
 * INT_MIN when not connected. */
static int wifi_pct(void)
{
    int rssi = net_current_rssi();
    if (rssi == INT_MIN) {
        return INT_MIN;
    }
    int pct = (rssi + 100) * 2;
    return pct < 0 ? 0 : (pct > 100 ? 100 : pct);
}

/* ---- forward declarations ---- */
static void rebuild_bar(int p);
static void show_term(int p);
static void update_active_pane(void);
static void open_host_dropdown(int p);
static void open_tmux_dropdown(int hi, int p);
static void open_prompt(int hi, int p);
static void open_wifi_dialog(void);
static void rebuild_wifi_list(void);
static void open_wifi_pwd(int i, const char *ssid);
static void show_error(const char *msg);
static void add_tab(int hi, const char *session, int p, bool tmux,
                    uint8_t font_px);
static void activate_tab(int idx);
static void close_tab(int idx);
static int find_tab_by_tid(int host, int tid);
static void set_overlay(bool on);
static void close_selected(void);
static void cycle_tab(int dir);
static void kbd_scroll_cb(int dir, int page);
static void switch_view(void);
static void dd_back_cb(lv_event_t *e);
static void font_lbl_update(void);
static void open_kill_confirm(kill_ctx_t ctx, int host, const char *sess, int tab);

/* ---- active view outline ----
 * One continuous accent line around the ACTIVE pane's terminal and its
 * selected tab: a rounded rectangle that dips down at the tab and wraps it
 * (the tab's black bg merges with the terminal, so the outline reads as one
 * shape connecting view and tab). Drawn in the pane's LV_EVENT_DRAW_POST —
 * after the terminal and tab-bar children — as one lv_draw_line polyline.
 * Corners are 90° arcs sampled through fixed-point sin/cos tables. */
#define OUTLINE_W  2 /* stroke width px */
#define OUTLINE_R  10 /* corner radius, convex corners */
#define OUTLINE_RC 6 /* corner radius, concave (tab notch) */
#define ARC_N     6  /* samples per 90° corner arc */
/* Diagonal gradient: bright top-left → dark bottom-right, derived from the
 * GLOBAL coords (x+y over the screen diagonal). The line dsc carries one
 * color per call, so the path is chunked; OUTLINE_CHUNK is the banding
 * period (px of path per color chunk). */
#define OUTLINE_CHUNK 24
#define OUTLINE_GB 0xc014ff /* neon purple end (top left) */
#define OUTLINE_GD 0xff8a1a /* red-leaning orange end (bottom right) */

/* sin/cos of 0,5,...,355° ×1000 */
static const int16_t s_sin72[72] = {
        0,    87,   174,   259,   342,   423,   500,   574,   643,   707,
   766,   819,   866,   906,   940,   966,   985,   996,  1000,   996,
   985,   966,   940,   906,   866,   819,   766,   707,   643,   574,
   500,   423,   342,   259,   174,    87,     0,   -87,  -174,  -259,
  -342,  -423,  -500,  -574,  -643,  -707,  -766,  -819,  -866,  -906,
  -940,  -966,  -985,  -996, -1000,  -996,  -985,  -966,  -940,  -906,
  -866,  -819,  -766,  -707,  -643,  -574,  -500,  -423,  -342,  -259,
  -174,   -87,
};
static const int16_t s_cos72[72] = {
  1000,   996,   985,   966,   940,   906,   866,   819,   766,   707,
   643,   574,   500,   423,   342,   259,   174,    87,     0,   -87,
  -174,  -259,  -342,  -423,  -500,  -574,  -643,  -707,  -766,  -819,
  -866,  -906,  -940,  -966,  -985,  -996, -1000,  -996,  -985,  -966,
  -940,  -906,  -866,  -819,  -766,  -707,  -643,  -574,  -500,  -423,
  -342,  -259,  -174,   -87,     0,    87,   174,   259,   342,   423,
   500,   574,   643,   707,   766,   819,   866,   906,   940,   966,
   985,   996,
};

static int sgn_i(int v)
{
    return (v > 0) - (v < 0);
}

/* quadrant angle (0/90/180/270°) of an axis-aligned direction */
static int dir_angle(int dx, int dy)
{
    if (dx > 0) {
        return 0;
    }
    if (dy > 0) {
        return 90;
    }
    if (dx < 0) {
        return 180;
    }
    return 270;
}

/* Append one rounded 90° corner to pts: the arc from (P - d1*r) to
 * (P + d2*r) around the fitted centre. A/P/B are consecutive polyline
 * vertices (P is the corner). */
static void outline_corner(lv_point_precise_t *pts, int *n,
                           lv_point_precise_t A, lv_point_precise_t P,
                           lv_point_precise_t B, int r)
{
    int d1x = sgn_i(P.x - A.x), d1y = sgn_i(P.y - A.y);
    int d2x = sgn_i(B.x - P.x), d2y = sgn_i(B.y - P.y);
    int cross = d1x * d2y - d1y * d2x;
    if (cross == 0) {
        /* Collinear neighbours — a tab flush against a terminal edge merged
         * the notch into this corner: straight pass-through, no arc (the
         * 90° arc formula with cross=0 would swing the line sideways). */
        pts[*n] = P;
        (*n)++;
        return;
    }
    int sgn = cross > 0 ? 1 : -1;
    lv_point_precise_t s = {P.x - d1x * r, P.y - d1y * r}; /* arc start */
    lv_point_precise_t c = {s.x + sgn * -d1y * r,
                            s.y + sgn * d1x * r}; /* centre */
    int a0 = dir_angle(s.x - c.x, s.y - c.y);
    int delta = cross > 0 ? 90 : -90;
    for (int i = 0; i <= ARC_N; i++) {
        int t = ((a0 + delta * i / ARC_N) % 360 + 360) % 360;
        int k = t / 5;
        pts[*n].x = c.x + (int32_t)r * s_cos72[k] / 1000;
        pts[*n].y = c.y + (int32_t)r * s_sin72[k] / 1000;
        (*n)++;
    }
}

static lv_color_t outline_color_at(int32_t x, int32_t y)
{
    int32_t span = HOR + VER;
    int32_t t = x + y;
    if (t < 0) {
        t = 0;
    }
    if (t > span) {
        t = span;
    }
    t = (t * 256) / span; /* 0..256 */
    int br = (OUTLINE_GB >> 16) & 0xFF, bg = (OUTLINE_GB >> 8) & 0xFF,
        bb = OUTLINE_GB & 0xFF;
    int dr = (OUTLINE_GD >> 16) & 0xFF, dg = (OUTLINE_GD >> 8) & 0xFF,
        db = OUTLINE_GD & 0xFF;
    lv_color_t o;
    o.red = (uint8_t)(br + (dr - br) * t / 256);
    o.green = (uint8_t)(bg + (dg - bg) * t / 256);
    o.blue = (uint8_t)(bb + (db - bb) * t / 256);
    return o;
}

/* One gradient chunk: color sampled at the chunk midpoint. */
static void outline_chunk_draw(lv_layer_t *layer, lv_obj_t *obj,
                               lv_point_precise_t *pts, int cnt)
{
    lv_draw_line_dsc_t dsc;
    lv_draw_line_dsc_init(&dsc);
    dsc.base.obj = obj;
    dsc.points = pts;
    dsc.point_cnt = cnt;
    dsc.width = OUTLINE_W;
    dsc.color = outline_color_at((pts[0].x + pts[cnt - 1].x) / 2,
                                 (pts[0].y + pts[cnt - 1].y) / 2);
    lv_draw_line(layer, &dsc);
}

static void pane_outline_cb(lv_event_t *e)
{
    int p = (int)(intptr_t)lv_event_get_user_data(e);
    if (sel_tab < 0 || sel_tab >= n_tabs || tabs[sel_tab].pane != p ||
        !sel_tab_btn) {
        return;
    }
    lv_area_t ta, ba;
    lv_obj_get_coords(termbox[p], &ta);
    lv_obj_get_coords(sel_tab_btn, &ba);
    int half = OUTLINE_W / 2;
    int tx0 = ta.x1 + half, ty0 = ta.y1 + half;
    int tx1 = ta.x2 - half, ty1 = ta.y2 - half;
    int bx0 = ba.x1 + half, bx1 = ba.x2 - half, by1 = ba.y2 - half;
    if (bx1 <= bx0 || by1 <= ty1) {
        return;
    }
    /* clockwise corners: terminal TL, TR, BR, notch right, tab BR, tab BL,
     * notch left, terminal BL */
    lv_point_precise_t cp[8] = {
        {tx0, ty0}, {tx1, ty0}, {tx1, ty1}, {bx1, ty1},
        {bx1, by1}, {bx0, by1}, {bx0, ty1}, {tx0, ty1},
    };
    int radii[8] = {OUTLINE_R, OUTLINE_R, OUTLINE_R, OUTLINE_RC,
                    OUTLINE_R, OUTLINE_R, OUTLINE_RC, OUTLINE_R};
    /* drop coincident corners (tab flush against a terminal edge) */
    int keep[8], kc = 0;
    for (int i = 0; i < 8; i++) {
        int j = (i + 1) % 8;
        if (cp[i].x == cp[j].x && cp[i].y == cp[j].y) {
            continue;
        }
        keep[kc++] = i;
    }
    lv_point_precise_t pts[8 * (ARC_N + 1) + 1];
    int n = 0;
    for (int i = 0; i < kc; i++) {
        int ai = keep[(i + kc - 1) % kc], bi = keep[(i + 1) % kc];
        lv_point_precise_t A = cp[ai], P = cp[i], B = cp[bi];
        int r = radii[i];
        int la = abs(P.x - A.x) + abs(P.y - A.y);
        int lb = abs(B.x - P.x) + abs(B.y - P.y);
        if (r > la / 2) {
            r = la / 2;
        }
        if (r > lb / 2) {
            r = lb / 2;
        }
        if (r < 1) { /* degenerate: plain corner point */
            pts[n++] = P;
            continue;
        }
        outline_corner(pts, &n, A, P, B, r);
    }
    if (n == 0) {
        return; /* degenerate path: nothing emitted */
    }
    pts[n++] = pts[0]; /* close the loop */

    /* Chunk the path into ~OUTLINE_CHUNK px pieces (the line dsc carries one
     * color per call); long straight segments are single edges in the point
     * list, so split them at chunk boundaries. Chunks share their boundary
     * point so the joins stay sealed. */
    lv_point_precise_t tmp[96];
    int tn = 0;
    int32_t cum = 0;
    lv_point_precise_t prev = pts[0];
    tmp[tn++] = prev;
    lv_layer_t *layer = lv_event_get_layer(e);
    for (int i = 1; i < n; i++) {
        lv_point_precise_t cur = pts[i];
        int32_t dx = cur.x - prev.x, dy = cur.y - prev.y;
        int32_t L = abs(dx) + abs(dy);
        while (L > 0 && cum + L >= OUTLINE_CHUNK) {
            int32_t need = OUTLINE_CHUNK - cum;
            lv_point_precise_t s = {
                prev.x + (int32_t)((int64_t)dx * need / L),
                prev.y + (int32_t)((int64_t)dy * need / L),
            };
            tmp[tn++] = s;
            outline_chunk_draw(layer, pane[p], tmp, tn);
            tn = 0;
            tmp[tn++] = s;
            cum = 0;
            prev = s;
            dx = cur.x - prev.x;
            dy = cur.y - prev.y;
            L = abs(dx) + abs(dy);
        }
        tmp[tn++] = cur;
        cum += L;
        prev = cur;
    }
    if (tn > 1) {
        outline_chunk_draw(layer, pane[p], tmp, tn);
    }
}

/* ---- tab bar ---- */

static void plus_click_cb(lv_event_t *e)
{
    cur_pane = (int)(intptr_t)lv_event_get_user_data(e);
    route_update();
    update_active_pane();
    open_host_dropdown(cur_pane);
}

static void tab_click_cb(lv_event_t *e)
{
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    if (idx < 0 || idx >= n_tabs) {
        return;
    }
    if (idx == sel_tab) {
        close_selected();
    } else {
        activate_tab(idx);
    }
}

/* Close the SELECTED tab: tmux sessions ask detach-vs-kill (shell tabs close
 * silently — nothing remote to kill); last tab of a host drops the SSH conn
 * via the refcount. Shared by the tab click (2nd click) and Ctrl+W. */
static void close_selected(void)
{
    int idx = sel_tab;
    if (idx < 0 || idx >= n_tabs) {
        return;
    }
    if (tabs[idx].tmux) {
        open_kill_confirm(KC_TABKILL, tabs[idx].host, tabs[idx].sess,
                          tabs[idx].tid);
    } else {
        close_tab(idx);
    }
}

/* Cycle the tab of the FOCUSED view (cur_pane) with wrap-around —
 * Ctrl+Tab / Ctrl+Shift+Tab. Starts from the selected tab when it is in the
 * focused pane, else from that pane's shown tab. */
static void cycle_tab(int dir)
{
    int p = cur_pane;
    int idx[MAX_TABS], cnt = 0;
    for (int i = 0; i < n_tabs; i++) {
        if (tabs[i].pane == p) {
            idx[cnt++] = i;
        }
    }
    if (cnt == 0) {
        return;
    }
    int pos = 0; /* default: first tab of the pane */
    for (int k = 0; k < cnt; k++) {
        if (idx[k] == sel_tab || idx[k] == active_tab[p]) {
            pos = k;
            break;
        }
    }
    int np = (pos + dir) % cnt;
    if (np < 0) {
        np += cnt;
    }
    activate_tab(idx[np]);
}

/* Alt+Tab: focus the OTHER view in split mode (no-op in single view). The
 * focus moves so Ctrl+Tab / Ctrl+T / Ctrl+W act on it. */
static void switch_view(void)
{
    if (!split_mode) {
        return;
    }
    int p = 1 - cur_pane;
    int idx = active_tab[p];
    if (idx >= 0) {
        activate_tab(idx); /* sets cur_pane, sel_tab, route, bars */
        return;
    }
    /* empty pane: focus it, nothing selected */
    cur_pane = p;
    sel_tab = -1;
    route_update();
    rebuild_bar(0);
    rebuild_bar(1);
    update_active_pane();
    font_lbl_update();
}

static void rebuild_bar(int p)
{
    lv_obj_clean(bar[p]);
    if (sel_tab >= 0 && tabs[sel_tab].pane == p) {
        sel_tab_btn = NULL; /* re-set below if the selected tab survives */
    }
    int count = 0;
    for (int i = 0; i < n_tabs; i++) {
        if (tabs[i].pane != p) {
            continue;
        }
        ssh_host_t hc;
        bool hc_ok = sshm_host_copy(tabs[i].host, &hc);
        char t[96]; /* name(63) + ':' + sess(23) + NUL = 88 max */
        snprintf(t, sizeof(t), "%s:%s", hc_ok ? hc.name : "?", tabs[i].sess);
        bool act = (sel_tab == i);
        /* active tab: black bg so it merges with the terminal above;
         * selection is conveyed by the bg alone (white label). Full bar
         * height: no strip of bar bg between terminal and tab */
        lv_obj_t *b = mk_btn(bar[p], t, act ? C_TERM : C_BTN, C_FG,
                             tab_click_cb, (void *)(intptr_t)i);
        lv_obj_set_height(b, TABBAR_H);
        if (act) {
            sel_tab_btn = b;
        }
        count++;
    }
    if (count < TAB_CAP) { /* plus hidden when bar is full */
        lv_obj_t *plus =
            mk_icon_btn_big(bar[p], MDI_PLUS, C_BTN, C_FG, plus_click_cb, (void *)(intptr_t)p, 4);
        lv_obj_set_style_bg_opa(plus, LV_OPA_TRANSP, 0);
        lv_obj_set_style_align(plus, LV_ALIGN_CENTER, 0);
    }
}

static void show_term(int p)
{
    for (int i = 0; i < n_tabs; i++) {
        if (tabs[i].pane != p || !tabs[i].term) {
            continue;
        }
        if (active_tab[p] == i) {
            lv_obj_clear_flag(term_obj(tabs[i].term), LV_OBJ_FLAG_HIDDEN);
        } else {
            lv_obj_add_flag(term_obj(tabs[i].term), LV_OBJ_FLAG_HIDDEN);
        }
    }
}

/* Select a tab: show it in its pane and make it the single green (selected)
 * tab across both panes — only one tab is selected at a time, so clicking a
 * tab in the other pane re-selects it instead of closing it. */
static void activate_tab(int idx)
{
    int p = tabs[idx].pane;
    /* Tab switch closes any open scrollback overlay (live view on return) —
     * keeps the overlay state per-view, not preserved across switches. */
    for (int i = 0; i < n_tabs; i++) {
        if (tabs[i].term) {
            term_hist_close(tabs[i].term);
        }
    }
    cur_pane = p;
    active_tab[p] = idx;
    route_update();
    sel_tab = idx;
    rebuild_bar(0);
    rebuild_bar(1);
    show_term(p);
    update_active_pane();
    font_lbl_update();
}

static void close_tab(int idx)
{
    if (idx < 0 || idx >= n_tabs) {
        return;
    }
    int p = tabs[idx].pane;
    sshm_close_tab(tabs[idx].host, tabs[idx].tid);
    ssh_host_t hc;
    if (sshm_host_copy(tabs[idx].host, &hc)) {
        sess_remove(hc.name, tabs[idx].sess);
    }
    if (tabs[idx].term) {
        term_destroy(tabs[idx].term);
        tabs[idx].term = NULL;
    }
    memmove(&tabs[idx], &tabs[idx + 1], (n_tabs - idx - 1) * sizeof(tab_t));
    n_tabs--;
    for (int q = 0; q < 2; q++) {
        if (active_tab[q] == idx) {
            active_tab[q] = -1;
        } else if (active_tab[q] > idx) {
            active_tab[q]--;
        }
    }
    route_update();
    bool was_sel = (sel_tab == idx);
    if (sel_tab == idx) {
        sel_tab = -1;
    } else if (sel_tab > idx) {
        sel_tab--;
    }
    /* the closed tab was the pane's shown one: fall back to the next tab
     * still in the pane so it doesn't stay black until the next click */
    if (active_tab[p] < 0 && n_tabs > 0) {
        int fb = -1;
        for (int i = idx; i < n_tabs; i++) {
            if (tabs[i].pane == p) {
                fb = i;
                break;
            }
        }
        if (fb < 0) { /* closed tab was the pane's last: use the one before */
            for (int i = n_tabs - 1; i >= 0; i--) {
                if (tabs[i].pane == p) {
                    fb = i;
                    break;
                }
            }
        }
        if (fb >= 0) {
            active_tab[p] = fb;
            if (was_sel) {
                sel_tab = fb;
            }
        } else {
            /* pane emptied: overdraw the destroyed widget's old pixels */
            lv_obj_invalidate(termbox[p]);
        }
    }
    rebuild_bar(0);
    rebuild_bar(1);
    show_term(0);
    show_term(1);
    update_active_pane();
    font_lbl_update();
}

static int find_tab_by_tid(int host, int tid)
{
    for (int i = 0; i < n_tabs; i++) {
        if (tabs[i].host == host && tabs[i].tid == tid) {
            return i;
        }
    }
    return -1;
}

static void add_tab(int hi, const char *session, int p, bool tmux,
                    uint8_t font_px)
{
    ssh_host_t hc;
    bool hc_ok = sshm_host_copy(hi, &hc);
    /* one tab per tmux session: if already open, activate it instead */
    if (tmux) {
        for (int i = 0; i < n_tabs; i++) {
            if (tabs[i].pane == p && tabs[i].host == hi && hc_ok &&
                strcmp(tabs[i].sess, session) == 0) {
                activate_tab(i);
                return;
            }
        }
    }
    if (n_tabs >= MAX_TABS) {
        return;
    }
    tabs[n_tabs].host = hi;
    tabs[n_tabs].tid = next_tid++;
    tabs[n_tabs].pane = p;
    tabs[n_tabs].term = NULL;
    tabs[n_tabs].tmux = tmux;
    snprintf(tabs[n_tabs].sess, sizeof(tabs[n_tabs].sess), "%s",
             tmux ? session : "shell");
    tabs[n_tabs].font_px = font_px ? font_px : default_font_px();
    int cols, rows;
    term_grid_font(p, tab_font(n_tabs), &cols, &rows);
    tabs[n_tabs].term = term_create(termbox[p], cols, rows, tab_font(n_tabs));
    n_tabs++;
    activate_tab(n_tabs - 1);
    if (!sshm_open_tab(hi, tabs[n_tabs - 1].tid, tmux ? session : NULL, cols,
                       rows, tmux)) {
        ESP_LOGW("ui", "open_tab queue failed (host %d)", hi);
    }
    if (hc_ok) {
        sess_add(hc.name, tabs[n_tabs - 1].sess, tmux,
                 tabs[n_tabs - 1].font_px);
    }
}

/* Session restore (sess.h): after a host-list change, re-open every saved
 * tab whose host is online — flat list in pane 0, no layout state. Entries
 * whose host is offline stay logged and retry on the next host-list change;
 * a saved tab the user already has open is skipped. */
static void restore_sessions(void)
{
    for (int i = 0; i < sess_count(); i++) {
        sess_ent_t e;
        if (!sess_get(i, &e)) {
            continue;
        }
        bool open = false;
        for (int t = 0; t < n_tabs; t++) {
            ssh_host_t hc;
            if (tabs[t].tmux == e.tmux && strcmp(tabs[t].sess, e.sess) == 0 &&
                sshm_host_copy(tabs[t].host, &hc) &&
                strcmp(hc.name, e.host) == 0) {
                open = true;
                break;
            }
        }
        if (open) {
            continue;
        }
        int hi = -1;
        for (int h = 0; h < sshm_host_count(); h++) {
            ssh_host_t hc;
            if (sshm_host_copy(h, &hc) && strcmp(hc.name, e.host) == 0) {
                hi = h;
                break;
            }
        }
        if (hi < 0) {
            continue; /* host offline: retry on the next host-list change */
        }
        ESP_LOGI("ui", "restore: %s/%s (%dpx)", e.host, e.sess, e.font_px);
        add_tab(hi, e.tmux ? e.sess : NULL, 0, e.tmux, e.font_px);
    }
}

/* ---- split / active pane ---- */

static void update_active_pane(void)
{
    /* pane accent line removed (blends into the bottom strip): keep both
     * lines at strip background so nothing draws under the terminal */
    for (int q = 0; q < 2; q++) {
        lv_obj_set_style_bg_color(pane_line[q], C_BG, 0);
        lv_obj_invalidate(pane[q]); /* outline follows the selected tab */
    }
}

static void split_toggle_cb(lv_event_t *e)
{
    split_mode = !split_mode;
    if (!split_mode) {
        for (int i = 0; i < n_tabs; i++) {
            tabs[i].pane = 0;
        }
    }
    active_tab[1] = -1;
    sel_tab = active_tab[0];
    route_update();
    if (split_mode) {
        lv_obj_clear_flag(pane[1], LV_OBJ_FLAG_HIDDEN);
    } else {
        lv_obj_add_flag(pane[1], LV_OBJ_FLAG_HIDDEN);
    }
    int cols, rows;
    for (int i = 0; i < n_tabs; i++) {
        term_grid_font(tabs[i].pane, tab_font(i), &cols, &rows);
        if (!split_mode) {
            lv_obj_set_parent(term_obj(tabs[i].term), termbox[0]);
        }
        term_set_grid(tabs[i].term, cols, rows, tab_font(i));
        sshm_resize_tab(tabs[i].host, tabs[i].tid, cols, rows);
    }
    rebuild_bar(0);
    rebuild_bar(1);
    show_term(0);
    show_term(1);
    update_active_pane();
    font_lbl_update();
}

/* ---- UI sim hook ---- */

/* Split-view demo for the headless render harness: two tabs (one per pane),
 * no SSH — content goes in via ui_sim_tab_term(). Prints the pane grid size.
 * Not reachable on-device. */
int ui_sim_split_demo(const char *s0, const char *s1)
{
    if (!s0 || !s1) {
        return -1;
    }
    split_mode = true;
    lv_obj_clear_flag(pane[1], LV_OBJ_FLAG_HIDDEN);
    int hn = sshm_host_count();
    for (int q = 0; q < 2; q++) {
        int i = n_tabs;
        if (i >= MAX_TABS) {
            break;
        }
        tabs[i].host = (q == 1 && hn > 1) ? 1 : 0;
        tabs[i].tid = next_tid++;
        tabs[i].pane = q;
        tabs[i].term = NULL;
        tabs[i].tmux = true; /* demo tabs are named tmux sessions */
        snprintf(tabs[i].sess, sizeof(tabs[i].sess), "%s", q ? s1 : s0);
        tabs[i].font_px = default_font_px();
        int cols, rows;
        term_grid_font(q, tab_font(i), &cols, &rows);
        tabs[i].term = term_create(termbox[q], cols, rows, tab_font(i));
        n_tabs++;
    }
    active_tab[0] = 0;
    active_tab[1] = (n_tabs > 1) ? 1 : -1;
    sel_tab = (n_tabs > 0) ? 0 : -1;
    cur_pane = 0;
    route_update();
    rebuild_bar(0);
    rebuild_bar(1);
    show_term(0);
    show_term(1);
    update_active_pane();
    font_lbl_update();
    int c, r;
    term_grid_font(0, tab_font(0), &c, &r);
    fprintf(stderr, "sim split demo: %d tabs, grid %dx%d\n", n_tabs, c, r);
    return n_tabs;
}

term_t *ui_sim_tab_term(int idx)
{
    return (idx >= 0 && idx < n_tabs) ? tabs[idx].term : NULL;
}

void ui_sim_set_grid(int idx, int cols, int rows)
{
    if (idx < 0 || idx >= n_tabs || !tabs[idx].term) {
        return;
    }
    term_grid_font(tabs[idx].pane, tab_font(idx), &cols, &rows);
    term_set_grid(tabs[idx].term, cols, rows, tab_font(idx));
}

/* Sim-only: fill the session list and open the tmux dropdown (host 0, pane 0)
 * without SSH — renders the session picker incl. the delete buttons. */
void ui_sim_sessions(const char *const *names, int n)
{
    if (n > SSHM_SESS_MAX) {
        n = SSHM_SESS_MAX;
    }
    s_n_sessions = n;
    for (int i = 0; i < n; i++) {
        snprintf(s_sessions[i], SSHM_SESS_LEN, "%s", names[i]);
    }
    open_tmux_dropdown(0, 0);
}

/* Sim-only: open the kill-confirm panel over whatever is on screen. */
void ui_sim_kill_confirm(const char *name)
{
    open_kill_confirm(KC_KILL, dd_hi, name ? name : "main", -1);
}

/* Sim-only: add/close tabs through the real paths (add_tab queues an
 * sshm_open_tab the harness never services; close_tab drops the refcount). */
void ui_sim_add_tab(int pane, const char *sess)
{
    add_tab(0, sess ? sess : "shell", pane, true, 0);
}

void ui_sim_close_tab(int idx)
{
    close_tab(idx);
}

/* Sim/test: drive the real scroll key path (kbd.c → kbd_scroll_cb) without
 * a keyboard. dir: -1 up / 0 jump / +1 down; page: 0 line, 1 page,
 * 2 Home (oldest), 3 End (newest). */
void ui_sim_scroll(int dir, int page)
{
    kbd_scroll_cb(dir, page);
}

static void move_tab(int dir)
{
    int p = cur_pane;
    int act = active_tab[p];
    if (act < 0) {
        return;
    }
    int pos = -1, cnt = 0;
    for (int i = 0; i < n_tabs; i++) {
        if (tabs[i].pane != p) {
            continue;
        }
        if (i == act) {
            pos = cnt;
        }
        cnt++;
    }
    int to_other = ((dir < 0 && pos == 0) || (dir > 0 && pos == cnt - 1));
    if (!to_other) {
        tab_t tmp = tabs[act + dir];
        tabs[act + dir] = tabs[act];
        tabs[act] = tmp;
        activate_tab(act + dir);
        return;
    }
    if (!split_mode) {
        return; /* no other view */
    }
    tab_t t = tabs[act];
    memmove(&tabs[act], &tabs[act + 1], (n_tabs - act - 1) * sizeof(tab_t));
    n_tabs--;
    t.pane = 1 - p;
    tabs[n_tabs++] = t;
    int cols, rows;
    term_grid_font(1 - p, tab_font(act), &cols, &rows);
    lv_obj_set_parent(term_obj(t.term), termbox[1 - p]);
    term_set_grid(t.term, cols, rows, tab_font(act));
    sshm_resize_tab(t.host, t.tid, cols, rows);
    active_tab[p] = -1;
    /* fall back to the next tab still in the source pane, if any */
    for (int i = 0; i < n_tabs; i++) {
        if (tabs[i].pane == p) {
            active_tab[p] = i;
            break;
        }
    }
    active_tab[1 - p] = n_tabs - 1;
    sel_tab = n_tabs - 1;
    cur_pane = 1 - p;
    route_update();
    rebuild_bar(0);
    rebuild_bar(1);
    show_term(0);
    show_term(1);
    update_active_pane();
    font_lbl_update();
    if (active_tab[p] < 0) {
        /* pane emptied: invalidate so its background overdraws the
         * moved widget's old pixels (no ghost content left behind) */
        lv_obj_invalidate(termbox[p]);
    }
}

static void arrow_left_cb(lv_event_t *e)
{
    move_tab(-1);
}
static void arrow_right_cb(lv_event_t *e)
{
    move_tab(+1);
}

static void bright_lbl_update(void)
{
    if (!bright_lbl) {
        return;
    }
    char b[8];
    snprintf(b, sizeof(b), "%d%%", display_brightness_pct());
    lv_label_set_text(bright_lbl, b);
}

static void font_lbl_update(void)
{
    if (!font_lbl) {
        return;
    }
    char b[8];
    int idx = sel_tab;
    if (idx >= 0 && idx < n_tabs) {
        snprintf(b, sizeof(b), "%dpx", tabs[idx].font_px);
    } else {
        snprintf(b, sizeof(b), "--");
    }
    lv_label_set_text(font_lbl, b);
}

/* Step the SELECTED tab's terminal font one size (clamped at both ends),
 * re-grid it and push the new PTY size so the remote repaints. */
static void font_step(int dir)
{
    int idx = sel_tab;
    if (idx < 0 || idx >= n_tabs || !tabs[idx].term) {
        return;
    }
    int cur = 0;
    for (int i = 0; i < TERM_FONT_COUNT; i++) {
        if (TERM_FONTS[i].px == tabs[idx].font_px) {
            cur = i;
            break;
        }
    }
    cur += dir;
    if (cur < 0) {
        cur = 0;
    }
    if (cur >= TERM_FONT_COUNT) {
        cur = TERM_FONT_COUNT - 1;
    }
    if (TERM_FONTS[cur].px == tabs[idx].font_px) {
        return; /* clamped: nothing to do */
    }
    tabs[idx].font_px = TERM_FONTS[cur].px;
    ssh_host_t hc;
    if (sshm_host_copy(tabs[idx].host, &hc)) {
        sess_set_font(hc.name, tabs[idx].sess, tabs[idx].font_px);
    }
    int cols, rows;
    term_grid_font(tabs[idx].pane, TERM_FONTS[cur].font, &cols, &rows);
    term_set_grid(tabs[idx].term, cols, rows, TERM_FONTS[cur].font);
    sshm_resize_tab(tabs[idx].host, tabs[idx].tid, cols, rows);
    font_lbl_update();
}

/* Sim only: step the selected tab's font size (same path as the top bar). */
void ui_sim_step_font(int dir)
{
    font_step(dir);
}

static void font_down_cb(lv_event_t *e)
{
    (void)e;
    font_step(-1);
}
static void font_up_cb(lv_event_t *e)
{
    (void)e;
    font_step(+1);
}

static void bright_down_cb(lv_event_t *e)
{
    display_step_brightness(-1);
    bright_lbl_update();
}
static void bright_up_cb(lv_event_t *e)
{
    display_step_brightness(+1);
    bright_lbl_update();
}

/* ---- overlay mode helper ---- */
static void set_overlay(bool on)
{
    kbd_set_overlay_mode(on);
}

/* ---- dropdowns ---- */

static void close_dd(void)
{
    if (dd_win) {
        lv_obj_del(dd_win);
        dd_win = NULL;
    }
    dd_state = DD_HOSTS;
    set_overlay(false);
}

static void dd_row_host_cb(lv_event_t *e)
{
    int hi = (int)(intptr_t)lv_event_get_user_data(e);
    dd_hi = hi;
    dd_state = DD_AWAIT;
    /* replace the list with a "connecting ..." state; sshmgr pushes SESSIONS */
    lv_obj_clean(dd_win);
    lv_obj_set_flex_flow(dd_win, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(dd_win, 8, 0);
    lv_obj_t *hdr = lv_obj_create(dd_win);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_pad_all(hdr, 0, 0);
    lv_obj_t *back = mk_icon_btn(hdr, MDI_ARROW_LEFT, C_BTN, C_FG, dd_back_cb, NULL, 4);
    lv_obj_set_style_bg_opa(back, LV_OPA_TRANSP, 0);
    ssh_host_t hc;
    bool hc_ok = sshm_host_copy(hi, &hc);
    const char *host_name = hc_ok ? hc.name : "?";
    mk_label(hdr, host_name);
    lv_obj_t *status = lv_obj_create(dd_win);
    lv_obj_set_width(status, LV_PCT(100));
    lv_obj_set_height(status, 60);
    lv_obj_set_style_bg_opa(status, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(status, 0, 0);
    lv_obj_set_style_pad_all(status, 0, 0);
    char msg[96];
    snprintf(msg, sizeof(msg), "connecting to %s ...", host_name);
    lv_obj_t *l = mk_label(status, msg);
    lv_obj_center(l);
    sshm_list_sessions(hi);
}

static void dd_back_cb(lv_event_t *e)
{
    close_dd();
    open_host_dropdown(dd_pane);
}

static void dd_row_sess_cb(lv_event_t *e)
{
    /* the row's minus child bubbles its CLICKED up to the row: only act on
     * a click that landed on the row itself, not on the delete button */
    if (lv_event_get_target(e) != lv_event_get_current_target(e)) {
        return;
    }
    int si = (int)(intptr_t)lv_event_get_user_data(e);
    if (si < 0 || si >= s_n_sessions) {
        return;
    }
    close_dd();
    add_tab(dd_hi, s_sessions[si], dd_pane, true, 0);
}

static void dd_del_sess_cb(lv_event_t *e)
{
    int si = (int)(intptr_t)lv_event_get_user_data(e);
    if (si < 0 || si >= s_n_sessions) {
        return;
    }
    if (strcmp(s_sessions[si], kill_pending) == 0) {
        return; /* kill already in flight for this session */
    }
    open_kill_confirm(KC_KILL, dd_hi, s_sessions[si], -1);
}

static void dd_plug_cb(lv_event_t *e)
{
    close_dd();
    open_prompt(dd_hi, dd_pane);
}

static void dd_hosts_close_cb(lv_event_t *e)
{
    (void)e;
    close_dd();
}

static void open_host_dropdown(int p)
{
    dd_pane = p;
    dd_state = DD_HOSTS;
    dd_win = make_panel(320, 320);
    lv_obj_set_flex_flow(dd_win, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(dd_win, 8, 0);
    /* header row: back arrow (closes) + title — same pattern as the wifi /
     * ssh key panels; without it the picker had no way to leave. */
    lv_obj_t *hdr = lv_obj_create(dd_win);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_pad_all(hdr, 0, 0);
    lv_obj_t *back = mk_icon_btn(hdr, MDI_ARROW_LEFT, C_BTN, C_FG, dd_hosts_close_cb, NULL, 4);
    lv_obj_set_style_bg_opa(back, LV_OPA_TRANSP, 0);
    lv_obj_t *title = mk_label(hdr, "hosts");
    lv_obj_set_flex_grow(title, 1);
    lv_obj_set_style_align(title, LV_ALIGN_LEFT_MID, 0);
    int n = sshm_host_count();
    if (n == 0) {
        /* No tailnet peers yet: hint instead of an empty list (plan B4). */
        lv_obj_t *l1 = mk_label(dd_win, "no tailnet peers yet");
        lv_obj_t *l2 = mk_label(dd_win, "join tailnet, then reopen");
        lv_obj_align(l1, LV_ALIGN_CENTER, 0, -14);
        lv_obj_align(l2, LV_ALIGN_CENTER, 0, 10);
        set_overlay(true);
        if (grp) {
            lv_group_focus_obj(back);
        }
        return;
    }
    lv_obj_t *list = lv_list_create(dd_win);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    style_list(list);
    lv_obj_t *first = NULL;
    for (int i = 0; i < n; i++) {
        ssh_host_t hc;
        bool hc_ok = sshm_host_copy(i, &hc);
        lv_obj_t *row = style_row(lv_list_add_btn(list, NULL, hc_ok ? hc.name : "?"));
        lv_obj_add_event_cb(row, dd_row_host_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        if (!first) {
            first = row;
        }
    }
    set_overlay(true);
    if (first && grp) {
        lv_group_focus_obj(first);
    }
}

void ui_show_host_dropdown(void)
{
    if (dd_win) {
        return; /* dropdown already open */
    }
    open_host_dropdown(0);
}

static void dd_row_ssh_cb(lv_event_t *e)
{
    close_dd();
    add_tab(dd_hi, NULL, dd_pane, false, 0);
}

static void open_tmux_dropdown(int hi, int p)
{
    dd_hi = hi;
    dd_pane = p;
    dd_state = DD_SESS;
    if (dd_win) {
        lv_obj_del(dd_win);
    }
    dd_win = make_panel(320, 320);
    lv_obj_set_flex_flow(dd_win, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(dd_win, 8, 0);
    /* header row: back arrow (→ host picker) + selected host label */
    lv_obj_t *hdr = lv_obj_create(dd_win);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_pad_all(hdr, 0, 0);
    lv_obj_t *back = mk_icon_btn(hdr, MDI_ARROW_LEFT, C_BTN, C_FG, dd_back_cb, NULL, 4);
    lv_obj_set_style_bg_opa(back, LV_OPA_TRANSP, 0);
    ssh_host_t hc;
    bool hc_ok = sshm_host_copy(hi, &hc);
    lv_obj_t *hdr_lbl = mk_label(hdr, hc_ok ? hc.name : "?");
    lv_obj_set_flex_grow(hdr_lbl, 1);
    lv_obj_set_style_align(hdr_lbl, LV_ALIGN_LEFT_MID, 0);
    lv_obj_t *list = lv_list_create(dd_win);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    style_list(list);
    /* first entry: plain ssh shell, no tmux */
    lv_obj_t *ssh_row = style_row(lv_list_add_btn(list, NULL, "ssh session"));
    lv_obj_add_event_cb(ssh_row, dd_row_ssh_cb, LV_EVENT_CLICKED, NULL);
    lv_obj_t *first = ssh_row;
    if (s_n_sessions == 0) {
        style_row(lv_list_add_btn(list, NULL, "(no tmux sessions)"));
    }
    for (int i = 0; i < s_n_sessions; i++) {
        lv_obj_t *row = lv_list_add_btn(list, NULL, s_sessions[i]);
        style_row(row);
        /* label grows, minus (kill) pinned right — wifi-picker row pattern */
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_pad_all(row, 4, 0);
        lv_obj_t *lbl = lv_obj_get_child(row, 0);
        lv_obj_set_flex_grow(lbl, 1);
        lv_obj_set_style_align(lbl, LV_ALIGN_LEFT_MID, 0);
        lv_obj_add_event_cb(row, dd_row_sess_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        lv_obj_t *del = mk_icon_btn(row, MDI_MINUS, C_BTN, C_FG, dd_del_sess_cb,
                                    (void *)(intptr_t)i, 4);
        lv_obj_set_style_bg_opa(del, LV_OPA_TRANSP, 0);
    }
    lv_obj_t *plug = mk_btn(dd_win, "new tmux session", C_BTN, C_ACCENT, dd_plug_cb, NULL);
    lv_obj_set_width(plug, LV_PCT(100));
    lv_obj_set_height(plug, 40);
    set_overlay(true);
    if (first && grp) {
        lv_group_focus_obj(first);
    }
}

/* ---- new-session name prompt ---- */

static void sanitize_name(char *s)
{
    for (char *p = s; *p; p++) {
        char c = *p;
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') ||
              c == '.' || c == '_' || c == '-')) {
            *p = '_';
        }
    }
}

static void create_session_cb(lv_event_t *e)
{
    /* copy BEFORE deleting: get_text points into the textarea's buffer */
    char name_buf[32];
    lv_snprintf(name_buf, sizeof(name_buf), "%s", lv_textarea_get_text(prompt_area));
    sanitize_name(name_buf);
    if (name_buf[0] == '\0') {
        return;
    }
    int hi = prompt_hi, p = prompt_pane;
    lv_obj_del(prompt_win);
    prompt_win = NULL;
    prompt_area = NULL;
    set_overlay(false);
    add_tab(hi, name_buf, p, true, 0);
}

static void cancel_session_cb(lv_event_t *e)
{
    if (prompt_win) {
        lv_obj_del(prompt_win);
        prompt_win = NULL;
        prompt_area = NULL;
    }
    set_overlay(false);
}

static void open_prompt(int hi, int p)
{
    prompt_hi = hi;
    prompt_pane = p;
    prompt_win = make_panel(380, 170);
    lv_obj_set_flex_flow(prompt_win, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(prompt_win, 8, 0);
    lv_obj_t *lbl = mk_label(prompt_win, "New tmux session name:");
    lv_obj_set_width(lbl, LV_PCT(100));
    prompt_area = lv_textarea_create(prompt_win);
    lv_textarea_set_one_line(prompt_area, true);
    lv_obj_set_width(prompt_area, LV_PCT(100));
    lv_obj_set_height(prompt_area, 40);
    lv_obj_set_style_bg_color(prompt_area, C_TERM, 0);
    lv_obj_set_style_bg_opa(prompt_area, LV_OPA_COVER, 0);
    flat(prompt_area);
    lv_obj_set_style_text_color(prompt_area, C_FG, 0);
    lv_obj_set_style_text_font(prompt_area, ui_font(), 0);
    if (grp) {
        lv_group_add_obj(grp, prompt_area);
        lv_group_focus_obj(prompt_area);
    }
    lv_obj_t *spacer = lv_obj_create(prompt_win); /* pin button row to bottom */
    lv_obj_set_flex_grow(spacer, 1);
    lv_obj_set_style_bg_opa(spacer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(spacer, 0, 0);
    lv_obj_set_style_pad_all(spacer, 0, 0);
    lv_obj_t *row = lv_obj_create(prompt_win);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, 44);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_t *ok = mk_btn(row, "Create", C_BTN, C_ACCENT, create_session_cb, NULL);
    lv_obj_t *no = mk_btn(row, "Cancel", C_BTN, C_FG, cancel_session_cb, NULL);
    lv_obj_set_flex_grow(ok, 1);
    lv_obj_set_flex_grow(no, 1);
    set_overlay(true);
}

/* ---- session-kill confirm (picker delete + tmux tab-close prompt) ---- */

static void kill_panel_close(void)
{
    if (kill_win) {
        lv_obj_del(kill_win);
        kill_win = NULL;
    }
    /* the dropdown may still be open behind the panel (picker flow) */
    set_overlay(dd_win != NULL);
}

static void kill_yes_cb(lv_event_t *e)
{
    char sess[SSHM_SESS_LEN];
    snprintf(sess, sizeof(sess), "%s", kill_sess);
    int host = kill_host, tab = kill_tab;
    kill_ctx_t ctx = kill_ctx;
    kill_panel_close();
    snprintf(kill_pending, sizeof(kill_pending), "%s", sess);
    if (ctx == KC_TABKILL) {
        /* Kill queued FIRST: host_task runs CMD_KILL before CMD_CLOSE, so the
         * kill still executes when this was the host's last tab (refcount 0
         * would drop the connection; reversed order loses the kill). */
        sshm_kill_session(host, sess);
        int idx = find_tab_by_tid(host, tab);
        if (idx >= 0) {
            close_tab(idx);
        }
    } else {
        sshm_kill_session(host, sess);
    }
    (void)e;
}

static void kill_no_cb(lv_event_t *e)
{
    int host = kill_host, tab = kill_tab;
    kill_ctx_t ctx = kill_ctx;
    kill_panel_close();
    if (ctx == KC_TABKILL) {
        int idx = find_tab_by_tid(host, tab);
        if (idx >= 0) {
            close_tab(idx); /* detach only: session keeps running */
        }
    }
    (void)e;
}

/* Esc on either button = the safe action (cancel / detach). */
static void kill_esc_cb(lv_event_t *e)
{
    lv_indev_t *indev = lv_indev_get_act();
    if (indev && lv_indev_get_key(indev) == LV_KEY_ESC) {
        kill_no_cb(e);
    }
}

static void open_kill_confirm(kill_ctx_t ctx, int host, const char *sess, int tab)
{
    kill_panel_close();
    kill_ctx = ctx;
    kill_host = host;
    kill_tab = tab;
    snprintf(kill_sess, sizeof(kill_sess), "%s", sess);
    kill_win = make_panel(400, 170);
    lv_obj_set_flex_flow(kill_win, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(kill_win, 8, 0);
    char msg[SSHM_SESS_LEN + 16];
    snprintf(msg, sizeof(msg), ctx == KC_KILL ? "kill %s?" : "close %s?", sess);
    lv_obj_t *lbl = mk_label(kill_win, msg);
    lv_obj_set_width(lbl, LV_PCT(100));
    lv_obj_t *spacer = lv_obj_create(kill_win); /* pin button row to bottom */
    lv_obj_set_flex_grow(spacer, 1);
    lv_obj_set_style_bg_opa(spacer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(spacer, 0, 0);
    lv_obj_set_style_pad_all(spacer, 0, 0);
    lv_obj_t *row = lv_obj_create(kill_win);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, 44);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_t *no = mk_btn(row, ctx == KC_KILL ? "Cancel" : "Detach", C_BTN, C_FG,
                          kill_no_cb, NULL);
    lv_obj_t *yes = mk_btn(row, ctx == KC_KILL ? "Kill" : "Detach + kill", C_BTN,
                           C_ACCENT, kill_yes_cb, NULL);
    lv_obj_set_flex_grow(no, 1);
    lv_obj_set_flex_grow(yes, 1);
    lv_obj_add_event_cb(no, kill_esc_cb, LV_EVENT_KEY, NULL);
    lv_obj_add_event_cb(yes, kill_esc_cb, LV_EVENT_KEY, NULL);
    set_overlay(true);
    if (grp) {
        /* focus the safe default: Detach on the tab prompt, Kill on delete */
        lv_group_focus_obj(ctx == KC_KILL ? yes : no);
    }
}

/* ---- error dialog ---- */

static void err_ok_cb(lv_event_t *e)
{
    if (err_win) {
        lv_obj_del(err_win);
        err_win = NULL;
    }
    set_overlay(false);
}

static void show_error(const char *msg)
{
    if (err_win) {
        lv_obj_del(err_win);
    }
    err_win = make_panel(420, 160);
    lv_obj_set_flex_flow(err_win, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(err_win, 8, 0);
    lv_obj_t *l = mk_label(err_win, msg);
    lv_obj_set_width(l, LV_PCT(100));
    lv_obj_center(l);
    lv_obj_t *spacer = lv_obj_create(err_win);
    lv_obj_set_flex_grow(spacer, 1);
    lv_obj_set_style_bg_opa(spacer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(spacer, 0, 0);
    lv_obj_set_style_pad_all(spacer, 0, 0);
    lv_obj_t *ok = mk_btn(err_win, "OK", C_BTN, C_ACCENT, err_ok_cb, NULL);
    lv_obj_set_width(ok, LV_PCT(100));
    lv_obj_set_height(ok, 40);
    set_overlay(true);
}

/* ---- first-boot provisioning wizard ----
 * Fullscreen, 3 pages: identity (device name + password, cleartext fields),
 * WiFi (ssid + password), tailnet pairing (QR of MicroLink's interactive
 * login). Shown while ANY of {device name, password, tailnet pairing} is
 * missing from NVS; fields are pre-filled from the store (restored on every
 * boot). The screen can only be dismissed once the tailnet has been joined —
 * then "paired" is written and later boots skip the wizard. SSH manager +
 * MicroLink stay deferred until then (MicroLink needs the provisioned
 * device name, so it inits when the wizard reaches page 3). */
#define PROV_FIELD_W        640
#define PROV_QR_AREA        380
#define PROV_WIFI_TIMEOUT_S 30

enum { PROV_IDENTITY = 1, PROV_WIFI, PROV_TAILNET };

static bool s_prov_active = false;
static int s_prov_page = 0;
static lv_obj_t *s_prov_win = NULL;
static lv_group_t *s_prov_grp = NULL;
static lv_obj_t *prov_name_in = NULL, *prov_pw_in = NULL;
static lv_obj_t *prov_ssid_in = NULL, *prov_wpw_in = NULL;
static lv_obj_t *prov_err_lbl = NULL;
static lv_obj_t *prov_status_lbl = NULL; /* container */
static lv_obj_t *prov_status_txt = NULL; /* label inside the container */
static lv_obj_t *prov_qr_area = NULL;
static lv_obj_t *prov_qr = NULL;
static char s_prov_qr_url[MICROLINK_AUTH_URL_MAX] = "";
static int64_t prov_wifi_t0 = 0;
static bool prov_wifi_tried = false;
static lv_indev_t *s_indev = NULL;

bool ui_prov_active(void)
{
    return s_prov_active;
}

/* wizard-local widget helpers — buttons live in the wizard's own group so
 * the keypad indev can never focus widgets hidden behind the overlay */
static lv_obj_t *prov_label(lv_obj_t *parent, const char *text, lv_color_t col)
{
    lv_obj_t *l = mk_label(parent, text);
    lv_obj_set_width(l, PROV_FIELD_W);
    lv_obj_set_style_text_color(l, col, 0);
    return l;
}

static lv_obj_t *prov_field(lv_obj_t *parent, const char *pre)
{
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_text(ta, (pre && *pre) ? pre : "");
    lv_obj_set_size(ta, PROV_FIELD_W, 48);
    lv_obj_set_style_bg_color(ta, C_TERM, 0);
    lv_obj_set_style_bg_opa(ta, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(ta, C_FG, 0);
    lv_obj_set_style_text_font(ta, ui_font(), 0);
    flat(ta);
    if (s_prov_grp) {
        lv_group_add_obj(s_prov_grp, ta);
    }
    return ta;
}

static lv_obj_t *prov_btn(lv_obj_t *parent, const char *text, lv_color_t fg,
                          lv_event_cb_t cb, void *data)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, C_BTN, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(b, fg, 0);
    flat(b);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, fg, 0);
    lv_obj_set_style_text_font(l, ui_font(), 0);
    lv_obj_center(l);
    lv_obj_set_size(b, 200, 44);
    if (cb) {
        lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
    }
    if (s_prov_grp) {
        lv_group_add_obj(s_prov_grp, b);
    }
    return b;
}

static lv_obj_t *prov_spacer(lv_obj_t *parent)
{
    lv_obj_t *sp = lv_obj_create(parent);
    lv_obj_set_flex_grow(sp, 1);
    lv_obj_set_style_bg_opa(sp, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(sp, 0, 0);
    lv_obj_set_style_pad_all(sp, 0, 0);
    return sp;
}

static lv_obj_t *prov_row(lv_obj_t *parent)
{
    lv_obj_t *row = lv_obj_create(parent);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, 44);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(row, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_pad_column(row, 16, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    return row;
}

static void prov_layout(lv_obj_t *win, const char *title)
{
    lv_obj_set_flex_flow(win, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(win, 24, 0);
    lv_obj_set_style_pad_row(win, 12, 0);
    lv_obj_set_flex_align(win, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_t *t = prov_label(win, title, C_FG);
    lv_obj_set_width(t, LV_PCT(100));
}

static void prov_show_err(const char *msg)
{
    if (!prov_err_lbl) {
        return;
    }
    lv_obj_t *l = lv_obj_get_child(prov_err_lbl, 0);
    if (l) {
        lv_label_set_text(l, msg);
    }
    lv_obj_clear_flag(prov_err_lbl, LV_OBJ_FLAG_HIDDEN);
}

static void prov_goto(int page);
static void prov_close(void);

/* ---- page 1: device identity ---- */
static void prov_identity_next_cb(lv_event_t *e)
{
    char name[PROV_NAME_MAX + 1];
    char pw[PROV_PW_MAX + 1];
    lv_snprintf(name, sizeof(name), "%s", lv_textarea_get_text(prov_name_in));
    lv_snprintf(pw, sizeof(pw), "%s", lv_textarea_get_text(prov_pw_in));
    if (!name[0] || !pw[0]) {
        prov_show_err("both fields are required");
        return;
    }
    prov_set_device_name(name);
    prov_set_password(pw);
    prov_goto(PROV_WIFI);
}

static void prov_build_identity(void)
{
    lv_obj_t *win = s_prov_win;
    prov_layout(win, "cyberdeck setup   1/3   device");
    prov_label(win, "device name", C_FG);
    prov_name_in = prov_field(win, prov_device_name());
    prov_label(win, "password", C_FG);
    /* cleartext on purpose (user decision 2026-12-10) — no masking */
    prov_pw_in = prov_field(win, prov_password());
    prov_label(win,
               "stored on the device (NVS); the password is kept for later logins",
               lv_color_hex(0x9aa0a6));
    prov_err_lbl = lv_obj_create(win);
    lv_obj_set_width(prov_err_lbl, PROV_FIELD_W);
    lv_obj_set_height(prov_err_lbl, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(prov_err_lbl, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(prov_err_lbl, 0, 0);
    lv_obj_set_style_pad_all(prov_err_lbl, 0, 0);
    lv_obj_add_flag(prov_err_lbl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *msg = mk_label(prov_err_lbl, "");
    lv_obj_set_style_text_color(msg, lv_color_hex(0xff6666), 0);
    prov_spacer(win);
    lv_obj_t *row = prov_row(win);
    prov_btn(row, "Next", C_ACCENT, prov_identity_next_cb, NULL);
    lv_group_focus_obj(prov_name_in);
}

/* ---- page 2: WiFi ---- */
static void prov_next_cb(lv_event_t *e)
{
    prov_goto(PROV_TAILNET);
}

static void prov_back_identity_cb(lv_event_t *e)
{
    prov_goto(PROV_IDENTITY);
}

static void prov_back_wifi_cb(lv_event_t *e)
{
    prov_goto(PROV_WIFI);
}

static void prov_wifi_connect_cb(lv_event_t *e)
{
    char ssid[33];
    char pw[65];
    lv_snprintf(ssid, sizeof(ssid), "%s", lv_textarea_get_text(prov_ssid_in));
    lv_snprintf(pw, sizeof(pw), "%s", lv_textarea_get_text(prov_wpw_in));
    if (!ssid[0]) {
        prov_show_err("ssid is required");
        return;
    }
    net_connect(ssid, pw);
    prov_wifi_tried = true;
    prov_wifi_t0 = esp_timer_get_time();
    if (prov_status_txt) {
        lv_label_set_text(prov_status_txt, "connecting...");
        lv_obj_clear_flag(prov_status_lbl, LV_OBJ_FLAG_HIDDEN);
    }
}

static void prov_build_wifi(void)
{
    lv_obj_t *win = s_prov_win;
    prov_layout(win, "cyberdeck setup   2/3   wifi");
    const char *cur = net_current_ssid();
    if (cur && *cur) {
        /* known network already up: skip straight to pairing */
        char msg[48];
        snprintf(msg, sizeof(msg), "connected to %s", cur);
        lv_obj_t *l = prov_label(win, msg, C_ACCENT);
        lv_obj_set_width(l, LV_PCT(100));
        prov_spacer(win);
        lv_obj_t *row = prov_row(win);
        lv_obj_t *next = prov_btn(row, "Next", C_ACCENT, prov_next_cb, NULL);
        lv_group_focus_obj(next);
        return;
    }
    prov_label(win, "wifi ssid", C_FG);
    prov_ssid_in = prov_field(win, "");
    prov_label(win, "wifi password", C_FG);
    prov_wpw_in = prov_field(win, ""); /* cleartext, like page 1 */
    prov_err_lbl = lv_obj_create(win);
    lv_obj_set_width(prov_err_lbl, PROV_FIELD_W);
    lv_obj_set_height(prov_err_lbl, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(prov_err_lbl, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(prov_err_lbl, 0, 0);
    lv_obj_set_style_pad_all(prov_err_lbl, 0, 0);
    lv_obj_add_flag(prov_err_lbl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *msg = mk_label(prov_err_lbl, "");
    lv_obj_set_style_text_color(msg, lv_color_hex(0xff6666), 0);
    prov_status_lbl = lv_obj_create(win);
    lv_obj_set_width(prov_status_lbl, PROV_FIELD_W);
    lv_obj_set_height(prov_status_lbl, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(prov_status_lbl, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(prov_status_lbl, 0, 0);
    lv_obj_set_style_pad_all(prov_status_lbl, 0, 0);
    lv_obj_add_flag(prov_status_lbl, LV_OBJ_FLAG_HIDDEN);
    lv_obj_t *st = mk_label(prov_status_lbl, "");
    lv_obj_set_style_text_color(st, lv_color_hex(0x9aa0a6), 0);
    prov_status_txt = st;
    prov_spacer(win);
    lv_obj_t *row = prov_row(win);
    prov_btn(row, "Back", C_FG, prov_back_identity_cb, NULL);
    prov_btn(row, "Connect", C_ACCENT, prov_wifi_connect_cb, NULL);
    lv_group_focus_obj(prov_ssid_in);
}

/* ---- page 3: tailnet pairing ---- */
static void prov_done_cb(lv_event_t *e)
{
    if (!ml_connected()) {
        if (prov_status_txt) {
            lv_label_set_text(prov_status_txt,
                              "tailnet not joined yet - scan the QR first");
        }
        return;
    }
    prov_set_paired();
    prov_close();
}

static void prov_build_tailnet(void)
{
    lv_obj_t *win = s_prov_win;
    prov_layout(win, "cyberdeck setup   3/3   tailscale");
    /* QR area: the code appears here once MicroLink has a login URL */
    prov_qr_area = lv_obj_create(win);
    lv_obj_set_size(prov_qr_area, PROV_QR_AREA, PROV_QR_AREA);
    lv_obj_set_style_bg_opa(prov_qr_area, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(prov_qr_area, 0, 0);
    lv_obj_set_style_pad_all(prov_qr_area, 0, 0);
    lv_obj_set_flex_flow(prov_qr_area, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(prov_qr_area, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    prov_status_lbl = lv_obj_create(win);
    lv_obj_set_width(prov_status_lbl, PROV_FIELD_W);
    lv_obj_set_height(prov_status_lbl, LV_SIZE_CONTENT);
    lv_obj_set_style_bg_opa(prov_status_lbl, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(prov_status_lbl, 0, 0);
    lv_obj_set_style_pad_all(prov_status_lbl, 0, 0);
    lv_obj_t *st = mk_label(prov_status_lbl, "waiting for the tailnet login link...");
    lv_obj_set_style_text_color(st, lv_color_hex(0x9aa0a6), 0);
    prov_status_txt = st;
    prov_spacer(win);
    lv_obj_t *row = prov_row(win);
    prov_btn(row, "Back", C_FG, prov_back_wifi_cb, NULL);
    lv_obj_t *done = prov_btn(row, "Done", C_ACCENT, prov_done_cb, NULL);
    lv_group_focus_obj(done);
}

static void prov_close(void)
{
    if (s_prov_win) {
        lv_obj_del(s_prov_win);
        s_prov_win = NULL;
    }
    if (s_indev) {
        lv_indev_set_group(s_indev, grp);
    }
    if (s_prov_grp) {
        lv_group_del(s_prov_grp);
        s_prov_grp = NULL;
    }
    kbd_set_overlay_mode(false);
    s_prov_active = false;
    sshm_init(); /* deferred while the wizard was up */
}

static void prov_goto(int page)
{
    if (s_prov_win) {
        lv_obj_del(s_prov_win);
        s_prov_win = NULL;
    }
    prov_name_in = prov_pw_in = prov_ssid_in = prov_wpw_in = NULL;
    prov_err_lbl = prov_status_lbl = prov_status_txt = NULL;
    prov_qr_area = prov_qr = NULL;
    s_prov_qr_url[0] = '\0';
    s_prov_page = page;

    s_prov_win = lv_obj_create(lv_screen_active());
    lv_obj_set_size(s_prov_win, HOR, VER);
    lv_obj_set_pos(s_prov_win, 0, 0);
    lv_obj_set_style_bg_color(s_prov_win, C_BG, 0);
    lv_obj_set_style_bg_opa(s_prov_win, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(s_prov_win, 0, 0);
    lv_obj_set_style_pad_all(s_prov_win, 0, 0);
    flat(s_prov_win);

    switch (page) {
    case PROV_IDENTITY:
        prov_build_identity();
        break;
    case PROV_WIFI:
        prov_wifi_tried = false;
        prov_build_wifi();
        break;
    case PROV_TAILNET:
        /* MicroLink needs the provisioned device name — init it now. */
        ml_init();
        prov_build_tailnet();
        break;
    }
}

/* Poll from the ui task (2 s cadence, under the display lock): drive page
 * transitions and refresh the QR / status. */
static void prov_poll(void)
{
    if (!s_prov_active) {
        return;
    }
    if (s_prov_page == PROV_WIFI) {
        const char *ssid = net_current_ssid();
        if (ssid && *ssid) {
            prov_goto(PROV_TAILNET); /* WiFi up -> pairing page */
            return;
        }
        if (prov_wifi_tried &&
            esp_timer_get_time() - prov_wifi_t0 >
                (int64_t)PROV_WIFI_TIMEOUT_S * 1000000LL) {
            prov_wifi_tried = false;
            if (prov_status_txt) {
                lv_label_set_text(prov_status_txt,
                                  "connection failed - check ssid and password");
            }
        }
    } else if (s_prov_page == PROV_TAILNET) {
        if (ml_connected()) {
            uint32_t ip = ml_vpn_ip(); /* host byte order: A=(ip>>24).. */
            char msg[48];
            snprintf(msg, sizeof(msg), "tailnet joined - %u.%u.%u.%u",
                     (unsigned)((ip >> 24) & 0xFF), (unsigned)((ip >> 16) & 0xFF),
                     (unsigned)((ip >> 8) & 0xFF), (unsigned)(ip & 0xFF));
            if (prov_status_txt) {
                lv_label_set_text(prov_status_txt, msg);
            }
            if (prov_qr) {
                lv_obj_del(prov_qr);
                prov_qr = NULL;
            }
            return;
        }
        char url[MICROLINK_AUTH_URL_MAX];
        if (ml_pairing_url(url, sizeof(url))) {
            if (strcmp(url, s_prov_qr_url) != 0) {
                snprintf(s_prov_qr_url, sizeof(s_prov_qr_url), "%s", url);
                if (prov_qr) {
                    lv_obj_del(prov_qr);
                }
                prov_qr = lv_qrcode_create(prov_qr_area);
                lv_qrcode_set_size(prov_qr, PROV_QR_AREA - 20);
                lv_qrcode_set_data(prov_qr, url);
            }
            if (prov_status_txt) {
                lv_label_set_text(prov_status_txt,
                                  "scan to join your tailnet "
                                  "(the link is a credential until used)");
            }
        }
    }
}

/* ---- device password lock screen ----
 * Shown on every boot (and on wake from sleep via ui_lock_show()) while a
 * device password is stored in NVS. Fullscreen, covers the whole UI, and
 * consumes all keyboard input until the password is confirmed with Enter.
 *
 * Design: no visible text field — a password mask would leak the character
 * count. Instead a grey ring with ONE lit 23% (83°) accent segment. The ring
 * starts empty; the first keypress lights the first segment and every
 * keypress after (chars and backspace alike) jumps the segment to a new
 * random angle, so each keystroke gets feedback without revealing length or
 * position. The chars live in an invisible one-line textarea (input sink,
 * password mode) that stays focused; Enter verifies against NVS.
 * Wrong password: the field clears (segment stays lit).
 * Touch is not a concern: the deck has no touch input device.
 */

#define LOCK_FIELD_W 320   /* invisible textarea: input sink only */
#define LOCK_SEG_DEG 83    /* lit segment: 23% of 360° */
#define LOCK_RING_R   120  /* outer radius, px */
#define LOCK_RING_W   13   /* ring thickness, px */
#define LOCK_TRACK    lv_color_hex(0x555a61) /* unlit ring, grey */

/* Printable ASCII only — the textarea would otherwise insert control chars
 * (e.g. ESC) into the password buffer. */
static const char LOCK_ACCEPTED[] =
    " !\"#$%&'()*+,-./0123456789:;<=>?"
    "@ABCDEFGHIJKLMNOPQRSTUVWXYZ[\\]^_`"
    "abcdefghijklmnopqrstuvwxyz{|}~";

static bool s_lock_active = false;
static lv_obj_t *lock_win = NULL;
static lv_obj_t *lock_in = NULL;
static lv_obj_t *lock_ring = NULL;
static lv_group_t *s_lock_grp = NULL;
static int32_t lock_seg_start = -1; /* lit segment start angle, deg; -1 = none yet */

bool ui_lock_active(void)
{
    return s_lock_active;
}

/* Enter pressed: correct password closes the lock, wrong one clears the field. */
static void lock_ready_cb(lv_event_t *e)
{
    char entered[PROV_PW_MAX + 1];
    lv_snprintf(entered, sizeof(entered), "%s", lv_textarea_get_text(lock_in));
    if (strcmp(entered, prov_password()) == 0) {
        if (lock_win) {
            lv_obj_del(lock_win);
            lock_win = NULL;
        }
        if (lock_ring) {
            lv_obj_del(lock_ring);
            lock_ring = NULL;
        }
        if (s_lock_grp) {
            lv_group_del(s_lock_grp);
            s_lock_grp = NULL;
        }
        if (s_indev) {
            lv_indev_set_group(s_indev, grp);
        }
        kbd_set_overlay_mode(false); /* terminal input lives again */
        s_lock_active = false;
    } else {
        lv_textarea_set_text(lock_in, "");
    }
}

/* Grey track + one lit segment around the 1px ring anchor (screen coords;
 * the anchor flex-centers, so it sits at the screen center). */
static void lock_draw_cb(lv_event_t *e)
{
    lv_layer_t *layer = lv_event_get_layer(e);
    lv_obj_t *anchor = lv_event_get_target(e);
    lv_area_t a;
    lv_obj_get_content_coords(anchor, &a);
    int32_t cx = (a.x1 + a.x2 + 1) / 2;
    int32_t cy = (a.y1 + a.y2 + 1) / 2;

    lv_draw_arc_dsc_t dsc;
    lv_draw_arc_dsc_init(&dsc);
    dsc.base.obj = anchor;
    dsc.center.x = cx;
    dsc.center.y = cy;
    dsc.radius = LOCK_RING_R;
    dsc.width = LOCK_RING_W;

    dsc.color = LOCK_TRACK; /* full grey circle */
    dsc.start_angle = 0;
    dsc.end_angle = 360;
    lv_draw_arc(layer, &dsc);

    if (lock_seg_start >= 0) { /* empty ring until the first keypress */
        dsc.color = C_ACCENT; /* the lit 23% segment (renderer wraps past 360°) */
        dsc.start_angle = lock_seg_start;
        dsc.end_angle = lock_seg_start + LOCK_SEG_DEG;
        lv_draw_arc(layer, &dsc);
    }
}

/* Any keypress (except Enter) jumps the lit segment to a random angle. */
static void lock_key_cb(lv_event_t *e)
{
    if (lv_event_get_key(e) == (uint32_t)LV_KEY_ENTER) {
        return; /* submit — keep the current segment */
    }
    lock_seg_start = rand() % 360;
    lv_obj_invalidate(lock_ring);
}

/* Caller holds the display lock. */
static void lock_open(void)
{
    lock_seg_start = -1; /* empty ring: the unlock session's segment must not
                          * survive into a re-lock (wake from sleep) */
    lock_win = lv_obj_create(lv_screen_active());
    lv_obj_set_size(lock_win, HOR, VER);
    lv_obj_set_pos(lock_win, 0, 0);
    lv_obj_set_style_bg_color(lock_win, C_BG, 0);
    lv_obj_set_style_bg_opa(lock_win, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(lock_win, 0, 0);
    lv_obj_set_style_pad_all(lock_win, 0, 0);
    flat(lock_win);
    lv_obj_set_flex_flow(lock_win, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(lock_win, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);

    s_lock_grp = lv_group_create();
    lock_in = lv_textarea_create(lock_win);
    lv_textarea_set_one_line(lock_in, true);
    lv_textarea_set_password_mode(lock_in, true);
    lv_textarea_set_password_show_time(lock_in, 0); /* never reveal typed chars */
    lv_textarea_set_accepted_chars(lock_in, LOCK_ACCEPTED);
    lv_textarea_set_max_length(lock_in, PROV_PW_MAX);
    lv_obj_set_size(lock_in, LOCK_FIELD_W, 48);
    /* Invisible input sink: no bg/border, text + caret painted in bg colour
     * so mask chars and cursor never show through the ring. */
    lv_obj_set_style_bg_color(lock_in, C_BG, 0);
    lv_obj_set_style_bg_opa(lock_in, LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_color(lock_in, C_BG, 0);
    lv_obj_set_style_border_width(lock_in, 0, 0);
    lv_obj_set_style_text_font(lock_in, ui_font(), 0);
    lv_obj_set_style_bg_opa(lock_in, LV_OPA_TRANSP, LV_PART_CURSOR);
    lv_obj_set_style_border_width(lock_in, 0, LV_PART_CURSOR);
    flat(lock_in);
    lv_group_add_obj(s_lock_grp, lock_in);
    lv_obj_add_event_cb(lock_in, lock_ready_cb, LV_EVENT_READY, NULL);
    lv_obj_add_event_cb(lock_in, lock_key_cb, LV_EVENT_KEY, NULL);

    /* Ring: child of the SCREEN, not of lock_win's flex column (a flex child
     * stacks below the textarea and the pair's combined box no longer centres
     * on screen). Absolute-positioned at the ring's bounding box — draw tasks
     * clip to the object's bounds — and created last so it paints over the
     * lock window. */
    lock_ring = lv_obj_create(lv_screen_active());
    lv_obj_set_size(lock_ring, 2 * LOCK_RING_R + 20, 2 * LOCK_RING_R + 20);
    lv_obj_set_pos(lock_ring, (HOR - (2 * LOCK_RING_R + 20)) / 2,
                   (VER - (2 * LOCK_RING_R + 20)) / 2);
    lv_obj_set_style_bg_opa(lock_ring, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(lock_ring, 0, 0);
    flat(lock_ring);
    lv_obj_add_event_cb(lock_ring, lock_draw_cb, LV_EVENT_DRAW_MAIN, NULL);

    static bool lock_seeded = false;
    if (!lock_seeded) {
        lock_seeded = true;
        srand((unsigned)esp_timer_get_time()); /* newlib rand() is deterministic */
    }
    lv_indev_set_group(s_indev, s_lock_grp);
    lv_group_focus_obj(lock_in);
    kbd_set_overlay_mode(true); /* keys go to LVGL only; terminal input dead */
    s_lock_active = true;
    ESP_LOGI("ui", "lock screen active (device password set)");
}

void ui_lock_show(void)
{
#if CONFIG_CYBERDECK_PERF
    /* Perf autotest builds run unattended — never show the lock screen so
     * the autotest gate (!ui_lock_active()) passes without a password. */
    return;
#endif
    if (!lvgl_display_lock(300)) {
        return;
    }
    /* Boot check + wake-from-sleep hook. The provisioning wizard takes
     * precedence (it already covers the screen on first boot). */
    if (!s_lock_active && !s_prov_active && prov_password()[0] != '\0') {
        lock_open();
    }
    lvgl_display_unlock();
}

/* ---- wifi picker ---- */

static int find_known_idx(const char *ssid)
{
    for (int i = 0; i < net_known_count(); i++) {
        char s[33];
        char pw[64];
        if (net_known_get(i, s, sizeof(s), pw, sizeof(pw)) == ESP_OK &&
            strcmp(s, ssid) == 0) {
            return i;
        }
    }
    return -1;
}

static void wifi_pick_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_scan_n) {
        return;
    }
    char ssid[33];
    snprintf(ssid, sizeof(ssid), "%s", s_scan_ssids[i]);
    lv_obj_del(wifi_win);
    wifi_win = NULL;
    wifi_list = NULL;
    set_overlay(false);
    if (s_scan_known[i]) {
        net_connect(ssid, NULL); /* stored password */
    } else {
        open_wifi_pwd(i, ssid);
    }
}

static void wifi_forget_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < 0 || i >= s_scan_n) {
        return;
    }
    int kidx = find_known_idx(s_scan_ssids[i]);
    if (kidx >= 0) {
        net_forget(kidx);
    }
    rebuild_wifi_list();
}

static void wifi_close_cb(lv_event_t *e)
{
    (void)e;
    if (wifi_win) {
        lv_obj_del(wifi_win);
        wifi_win = NULL;
        wifi_list = NULL;
    }
    set_overlay(false);
}

static void wifi_open_cb(lv_event_t *e)
{
    if (wifi_win) {
        return; /* picker already open */
    }
    open_wifi_dialog();
}

static void wifi_pwd_connect_cb(lv_event_t *e)
{
    char pw[64];
    lv_snprintf(pw, sizeof(pw), "%s", lv_textarea_get_text(wifi_pwd_area));
    char ssid[33];
    snprintf(ssid, sizeof(ssid), "%s", wifi_pwd_ssid);
    lv_obj_del(wifi_pwd_win);
    wifi_pwd_win = NULL;
    wifi_pwd_area = NULL;
    set_overlay(false);
    net_connect(ssid, pw);
}

static void wifi_pwd_cancel_cb(lv_event_t *e)
{
    if (wifi_pwd_win) {
        lv_obj_del(wifi_pwd_win);
        wifi_pwd_win = NULL;
        wifi_pwd_area = NULL;
    }
    set_overlay(false);
}

static void open_wifi_pwd(int i, const char *ssid)
{
    wifi_pwd_i = i;
    snprintf(wifi_pwd_ssid, sizeof(wifi_pwd_ssid), "%s", ssid);
    wifi_pwd_win = make_panel(360, 200);
    lv_obj_set_flex_flow(wifi_pwd_win, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(wifi_pwd_win, 8, 0);
    lv_obj_t *hdr = mk_label(wifi_pwd_win, ssid);
    lv_obj_set_width(hdr, LV_PCT(100));
    wifi_pwd_area = lv_textarea_create(wifi_pwd_win);
    lv_textarea_set_one_line(wifi_pwd_area, true);
    lv_textarea_set_password_mode(wifi_pwd_area, true);
    lv_obj_set_width(wifi_pwd_area, LV_PCT(100));
    lv_obj_set_height(wifi_pwd_area, 40);
    flat(wifi_pwd_area);
    lv_obj_set_style_bg_color(wifi_pwd_area, C_TERM, 0);
    lv_obj_set_style_bg_opa(wifi_pwd_area, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(wifi_pwd_area, C_FG, 0);
    lv_obj_set_style_text_font(wifi_pwd_area, ui_font(), 0);
    if (grp) {
        lv_group_add_obj(grp, wifi_pwd_area);
        lv_group_focus_obj(wifi_pwd_area);
    }
    lv_obj_t *spacer = lv_obj_create(wifi_pwd_win); /* pin button row to bottom */
    lv_obj_set_flex_grow(spacer, 1);
    lv_obj_set_style_bg_opa(spacer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(spacer, 0, 0);
    lv_obj_set_style_pad_all(spacer, 0, 0);
    lv_obj_t *row = lv_obj_create(wifi_pwd_win);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, 44);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_t *ok = mk_btn(row, "Connect", C_BTN, C_ACCENT, wifi_pwd_connect_cb, NULL);
    lv_obj_t *no = mk_btn(row, "Cancel", C_BTN, C_FG, wifi_pwd_cancel_cb, NULL);
    lv_obj_set_flex_grow(ok, 1);
    lv_obj_set_flex_grow(no, 1);
    set_overlay(true);
}

static void rebuild_wifi_list(void)
{
    if (!wifi_win || !wifi_list) {
        return;
    }
    static const char *tmp_ptr[WIFI_SCAN_MAX];
    static int tmp_rssi[WIFI_SCAN_MAX];
    s_scan_n = net_scan_results(tmp_ptr, tmp_rssi, s_scan_known, WIFI_SCAN_MAX);
    for (int i = 0; i < s_scan_n; i++) {
        snprintf(s_scan_ssids[i], sizeof(s_scan_ssids[i]), "%s", tmp_ptr[i]);
    }
    lv_obj_clean(wifi_list);
    for (int i = 0; i < s_scan_n; i++) {
        lv_obj_t *row = lv_obj_create(wifi_list);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, 40);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_bg_color(row, C_PANEL, 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 4, 0);
        flat(row);
        lv_obj_t *nm = mk_label(row, s_scan_ssids[i]);
        lv_obj_set_flex_grow(nm, 1);
        lv_obj_set_style_align(nm, LV_ALIGN_LEFT_MID, 0);
        /* Row carries the click (plain lv_obj/label are not clickable);
         * the minus button child takes precedence where it overlaps. */
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, wifi_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        if (s_scan_known[i]) {
            lv_obj_t *del =
                mk_icon_btn(row, MDI_MINUS, C_BTN, C_FG, wifi_forget_cb, (void *)(intptr_t)i, 4);
            lv_obj_set_style_bg_opa(del, LV_OPA_TRANSP, 0);
        }
    }
}

static void open_wifi_dialog(void)
{
    wifi_win = make_panel(360, 400);
    lv_obj_set_flex_flow(wifi_win, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(wifi_win, 8, 0);
    /* header row: back arrow (closes) + title — same pattern as the ssh key
     * panel; without it the picker had no way to leave without connecting. */
    lv_obj_t *hdr = lv_obj_create(wifi_win);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_pad_all(hdr, 0, 0);
    lv_obj_t *back = mk_icon_btn(hdr, MDI_ARROW_LEFT, C_BTN, C_FG, wifi_close_cb, NULL, 4);
    lv_obj_set_style_bg_opa(back, LV_OPA_TRANSP, 0);
    lv_obj_t *title = mk_label(hdr, "wifi networks");
    lv_obj_set_flex_grow(title, 1);
    lv_obj_set_style_align(title, LV_ALIGN_LEFT_MID, 0);
    wifi_list = lv_obj_create(wifi_win);
    lv_obj_set_width(wifi_list, LV_PCT(100));
    lv_obj_set_flex_grow(wifi_list, 1);
    lv_obj_set_style_bg_opa(wifi_list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(wifi_list, 0, 0);
    lv_obj_set_style_pad_all(wifi_list, 0, 0);
    lv_obj_set_flex_flow(wifi_list, LV_FLEX_FLOW_COLUMN);
    rebuild_wifi_list();
    net_scan_start(); /* refresh cache; list rebuilds every 2 s while open */
    set_overlay(true);
    if (grp) {
        lv_group_focus_obj(back);
    }
}

/* ---- ssh public key panel ---- */

static void sshkey_close_cb(lv_event_t *e)
{
    (void)e;
    if (sshkey_win) {
        lv_obj_del(sshkey_win);
        sshkey_win = NULL;
    }
    set_overlay(false);
}

void ui_show_sshkey(void)
{
    if (sshkey_win) {
        return; /* already open */
    }
    char line[SSHKEY_LINE_MAX];
    if (sshkey_authorized_keys_line(line, sizeof(line)) <= 0) {
        sshkey_load(); /* first use: generate + persist to NVS */
        if (sshkey_authorized_keys_line(line, sizeof(line)) <= 0) {
            show_error("ssh key not ready");
            return;
        }
    }
    sshkey_win = make_panel(700, 520);
    lv_obj_set_flex_flow(sshkey_win, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(sshkey_win, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_all(sshkey_win, 12, 0);

    /* header: back arrow + title */
    lv_obj_t *hdr = lv_obj_create(sshkey_win);
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_set_height(hdr, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(hdr, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_bg_opa(hdr, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(hdr, 0, 0);
    lv_obj_set_style_pad_all(hdr, 0, 0);
    lv_obj_t *back = mk_icon_btn(hdr, MDI_ARROW_LEFT, C_BTN, C_FG, sshkey_close_cb, NULL, 4);
    lv_obj_set_style_bg_opa(back, LV_OPA_TRANSP, 0);
    lv_obj_t *title = mk_label(hdr, "ssh public key");
    lv_obj_set_flex_grow(title, 1);
    lv_obj_set_style_align(title, LV_ALIGN_LEFT_MID, 0);

    /* QR of the authorized_keys line */
    lv_obj_t *qr = lv_qrcode_create(sshkey_win);
    lv_qrcode_set_size(qr, 360);
    lv_qrcode_set_data(qr, line);

    lv_obj_t *hint = mk_label(sshkey_win,
                              "scan to copy, then paste into ~/.ssh/authorized_keys");
    lv_obj_set_width(hint, LV_PCT(100));
    lv_label_set_long_mode(hint, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_align(hint, LV_TEXT_ALIGN_CENTER, 0);

    /* raw authorized_keys line as a text fallback */
    lv_obj_t *raw = mk_label(sshkey_win, line);
    lv_obj_set_width(raw, LV_PCT(100));
    lv_label_set_long_mode(raw, LV_LABEL_LONG_WRAP);
    lv_obj_set_style_text_color(raw, lv_color_hex(0x9aa0a6), 0);

    set_overlay(true);
    if (grp) {
        lv_group_focus_obj(back);
    }
}

static void sshkey_open_cb(lv_event_t *e)
{
    (void)e;
    ui_show_sshkey();
}

/* ---- top bar refresh ---- */

/* Per-core CPU load %: FreeRTOS run-time stats (CONFIG_FREERTOS_
 * GENERATE_RUN_TIME_STATS, esp_timer clock => runtime in us). IDF's counters
 * are CUMULATIVE since boot (vTaskGetRunTimeStats never resets them — the
 * % column is share-of-uptime), so load = 100 - idle DELTA * 100 / window.
 * The lock can fail under load, stretching windows: measure the real one. */
static void cpu_core_pct(int *c0, int *c1)
{
    static char buf[2048];
    static int64_t win_start;
    static unsigned long long prev_idle0, prev_idle1;
    static bool base_init;
    int64_t now = esp_timer_get_time();
    int64_t win = base_init ? now - win_start : 1000000LL;
    unsigned long long idle0 = 0, idle1 = 0;
    win_start = now;
    if (win < 1000) {
        win = 1000;
    }
    vTaskGetRunTimeStats(buf);
    for (char *line = strtok(buf, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        /* "name\truntime\t\tpct" */
        char *name = line;
        char *tab = strchr(line, '\t');
        if (!tab) {
            continue;
        }
        *tab = '\0';
        unsigned long long rt = strtoull(tab + 1, NULL, 10);
        if (strncmp(name, "IDLE0", 5) == 0) {
            idle0 = rt;
        } else if (strncmp(name, "IDLE1", 5) == 0) {
            idle1 = rt;
        }
    }
    if (!base_init) { /* first call: baseline only */
        base_init = true;
        prev_idle0 = idle0;
        prev_idle1 = idle1;
        *c0 = 0;
        *c1 = 0;
        return;
    }
    int b0 = (int)(100 - (long long)((idle0 - prev_idle0) * 100 /
                                     (unsigned long long)win));
    int b1 = (int)(100 - (long long)((idle1 - prev_idle1) * 100 /
                                     (unsigned long long)win));
    prev_idle0 = idle0;
    prev_idle1 = idle1;
    *c0 = b0 < 0 ? 0 : (b0 > 100 ? 100 : b0);
    *c1 = b1 < 0 ? 0 : (b1 > 100 ? 100 : b1);
}

/* Called every 1 s from ui_task (own branch, not the 5 s top-bar pass). */
static void refresh_cpu(void)
{
    if (!cpu_lbl) {
        return;
    }
    int c0, c1;
    cpu_core_pct(&c0, &c1);
    int pfree = (int)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    int ptotal = (int)heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
    int pused = ptotal > 0 ? (100 * (ptotal - pfree)) / ptotal : 0;
    char cb[24];
    snprintf(cb, sizeof(cb), "CPU %d/%d%% RAM %d%%", c0, c1, pused);
    lv_label_set_text(cpu_lbl, cb);
}

static void refresh_topbar(void)
{
    if (ssid_lbl) {
        const char *ssid = net_current_ssid();
        lv_label_set_text(ssid_lbl, (ssid && *ssid) ? ssid : "--");
    }
    if (wifi_lbl) {
        char txt[12];
        int pct = wifi_pct();
        if (pct == INT_MIN) {
            snprintf(txt, sizeof(txt), "WiFi --");
        } else {
            snprintf(txt, sizeof(txt), "WiFi %d%%", pct);
        }
        lv_label_set_text(wifi_lbl, txt);
    }
    if (volt_lbl) {
        char vb[16];
        int mv = net_battery_mv();
        if (mv >= 0) {
            snprintf(vb, sizeof(vb), "%d.%dV", mv / 1000, (mv / 100) % 10);
        } else {
            snprintf(vb, sizeof(vb), "--");
        }
        lv_label_set_text(volt_lbl, vb);
    }
}

/* 24 h clock, far right of the top bar. time() is the SNTP-synced system
 * clock (net.c starts lwIP SNTP; it sets UTC). Rendered with localtime()
 * and no TZ set => UTC for now (a timezone setting is a future item).
 * Before any sync time() sits at ~1970, so show a placeholder instead of
 * a bogus 00:00. */
static void refresh_clock(void)
{
    if (!clock_lbl) {
        return;
    }
    time_t t = time(NULL);
    if (t < 1700000000) { /* pre-2023-11 = unsynced */
        lv_label_set_text(clock_lbl, "--:--");
        return;
    }
    struct tm tm;
    localtime_r(&t, &tm);
    char cb[24];
    strftime(cb, sizeof(cb), "%H:%M:%S UTC", &tm);
    lv_label_set_text(clock_lbl, cb);
}

/* ---- keyboard indev ---- */

/* ESC closes the topmost open dialog. Order = likely stacking, deepest last
 * (a kill confirm can sit on the host dropdown; the dropdown survives the
 * close via kill_panel_close). The lock screen and the provisioning wizard
 * are NOT dialogs: while they own the keyboard, ESC must fall through (the
 * lock consumes it as a typed char, the wizard ignores it). */
static bool esc_close_dialog(void)
{
    if (s_lock_active || s_prov_active) {
        return false;
    }
    if (err_win) {
        err_ok_cb(NULL);
        return true;
    }
    if (sshkey_win) {
        sshkey_close_cb(NULL);
        return true;
    }
    if (wifi_pwd_win) {
        wifi_pwd_cancel_cb(NULL);
        return true;
    }
    if (kill_win) {
        kill_no_cb(NULL); /* safe action: cancel / detach */
        return true;
    }
    if (prompt_win) {
        cancel_session_cb(NULL);
        return true;
    }
    if (wifi_win) {
        wifi_close_cb(NULL);
        return true;
    }
    if (dd_win) {
        close_dd();
        return true;
    }
    return false;
}

/* LVGL only counts a keypad press on a RELEASED->PRESSED transition, so two
 * keys popped on consecutive PRESSED cycles would lose the second one. Emit
 * the release in between and hold the new key for the next cycle. */
static uint32_t s_kbd_hold = 0;
static bool s_kbd_hold_valid = false;
static bool s_kbd_pressed = false;

static void indev_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    (void)indev;
    uint32_t key = 0;
    QueueHandle_t q = kbd_key_queue();
    bool press = false;

    if (s_kbd_hold_valid) {
        /* previous cycle was a release: press the held key (no pop) */
        key = s_kbd_hold;
        s_kbd_hold_valid = false;
        press = true;
    } else if (s_kbd_pressed) {
        /* previous cycle was a press: LVGL needs a release in between —
         * report it now and queue the next key for the cycle after it */
        key = 0;
        if (q && xQueueReceive(q, &key, 0) == pdTRUE) {
            s_kbd_hold = key;
            s_kbd_hold_valid = true;
        }
    } else if (q && xQueueReceive(q, &key, 0) == pdTRUE) {
        press = true;
    }

    /* ESC with a dialog open: close it and swallow the key (it never has to
     * reach LVGL — the dialog is gone by the time the event would dispatch) */
    if (key == LV_KEY_ESC && esc_close_dialog()) {
        key = 0;
        press = false;
        s_kbd_hold = 0;
        s_kbd_hold_valid = false;
    }

    s_kbd_pressed = press;
    data->key = key;
    data->state = press ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
}

/* ---- build UI ---- */

static void build_ui(void)
{
    /* LVGL's default theme paints the screen white; the rounded panel
     * corners then show white slivers. Force the screen black. */
    lv_obj_set_style_bg_color(lv_screen_active(), lv_color_black(), 0);
    lv_obj_set_style_bg_opa(lv_screen_active(), LV_OPA_COVER, 0);

    root = lv_obj_create(lv_screen_active());
    lv_obj_set_size(root, HOR, VER);
    lv_obj_set_style_pad_all(root, 0, 0);
    lv_obj_set_style_pad_row(root, TB_GAP, 0); /* theme injects 10; halved */
    lv_obj_set_style_bg_color(root, C_TERM, 0); /* gap strip reads black */
    lv_obj_set_style_border_width(root, 0, 0);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);

    topbar = lv_obj_create(root);
    lv_obj_set_size(topbar, LV_PCT(100), TOPBAR_H + TB_GAP); /* freed half of the old gap */
    lv_obj_set_style_radius(topbar, 0, 0); /* theme card rounds the corners */
    lv_obj_set_style_pad_all(topbar, 0, 0);
    lv_obj_set_style_pad_hor(topbar, 4, 0);
    lv_obj_set_style_bg_color(topbar, C_TERM, 0); /* plain black */
    lv_obj_set_style_border_width(topbar, 0, 0);
    lv_obj_set_flex_flow(topbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(topbar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                          LV_FLEX_ALIGN_CENTER);
    /* the bar is packed edge to edge: when the children ever exceed the
     * width LVGL would make it scrollable and paint a tiny scrollbar at
     * the right edge — kill scrolling on it outright */
    lv_obj_set_scroll_dir(topbar, LV_DIR_NONE);
    lv_obj_set_scrollbar_mode(topbar, LV_SCROLLBAR_MODE_OFF);

    lv_obj_t *tb_btns[3];
    tb_btns[0] = mk_icon_btn_big(topbar, MDI_VIEW_SPLIT_V, C_TERM, C_FG, split_toggle_cb, NULL, 4);
    tb_btns[1] = mk_icon_btn_big(topbar, MDI_ARROW_LEFT, C_TERM, C_FG, arrow_left_cb, NULL, 4);
    tb_btns[2] = mk_icon_btn_big(topbar, MDI_ARROW_RIGHT, C_TERM, C_FG, arrow_right_cb, NULL, 4);
    /* flat: top-bar icon buttons have no background at all */
    for (int i = 0; i < 3; i++) {
        lv_obj_set_style_bg_opa(tb_btns[i], LV_OPA_TRANSP, 0);
    }

    lv_obj_t *spacer = lv_obj_create(topbar);
    lv_obj_set_size(spacer, 0, 0);
    lv_obj_set_flex_grow(spacer, 1);
    lv_obj_set_style_bg_opa(spacer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(spacer, 0, 0);
    lv_obj_set_style_pad_all(spacer, 0, 0);

    cpu_lbl = mk_label(topbar, "--");
    /* WiFi strength as "WiFiNN%" (was a glyph button), next to the
     * CPU/PSRAM load label; the button still opens the WiFi picker */
    lv_obj_t *wifi_btn = mk_btn(topbar, "WiFi --", C_TERM, C_FG, wifi_open_cb, NULL);
    lv_obj_set_style_bg_opa(wifi_btn, LV_OPA_TRANSP, 0);
    wifi_lbl = lv_obj_get_child(wifi_btn, 0);
    ssid_lbl = mk_label(topbar, "--");
    /* per-tab terminal font size: smaller / larger + px label (sel_tab) */
    lv_obj_t *f_dn = mk_icon_btn_big(topbar, MDI_MINUS, C_TERM, C_FG, font_down_cb, NULL, 4);
    lv_obj_set_style_bg_opa(f_dn, LV_OPA_TRANSP, 0);
    font_lbl = mk_label(topbar, "--");
    lv_obj_t *f_up = mk_icon_btn_big(topbar, MDI_PLUS, C_TERM, C_FG, font_up_cb, NULL, 4);
    lv_obj_set_style_bg_opa(f_up, LV_OPA_TRANSP, 0);
    /* backlight brightness: dim / bright buttons + percent label */
    lv_obj_t *b_dn = mk_icon_btn_big(topbar, MDI_MINUS, C_TERM, C_FG, bright_down_cb, NULL, 4);
    lv_obj_set_style_bg_opa(b_dn, LV_OPA_TRANSP, 0);
    char bb[8];
    snprintf(bb, sizeof(bb), "%d%%", display_brightness_pct());
    bright_lbl = mk_label(topbar, bb);
    lv_obj_t *b_up = mk_icon_btn_big(topbar, MDI_PLUS, C_TERM, C_FG, bright_up_cb, NULL, 4);
    lv_obj_set_style_bg_opa(b_up, LV_OPA_TRANSP, 0);
    /* nudge the top-bar glyphs down (they render ~2px high on the panel) */
    for (int i = 0; i < 3; i++) {
        lv_obj_align(lv_obj_get_child(tb_btns[i], 0), LV_ALIGN_CENTER, 0, TB_ICON_DY);
    }
    lv_obj_align(lv_obj_get_child(b_dn, 0), LV_ALIGN_CENTER, 0, TB_ICON_DY);
    lv_obj_align(lv_obj_get_child(b_up, 0), LV_ALIGN_CENTER, 0, TB_ICON_DY);
    lv_obj_align(lv_obj_get_child(f_dn, 0), LV_ALIGN_CENTER, 0, TB_ICON_DY);
    lv_obj_align(lv_obj_get_child(f_up, 0), LV_ALIGN_CENTER, 0, TB_ICON_DY);
    int mv = net_battery_mv();
    char vb[16];
    if (mv >= 0) {
        snprintf(vb, sizeof(vb), "%d.%dV", mv / 1000, (mv / 100) % 10);
    } else {
        snprintf(vb, sizeof(vb), "--");
    }
    volt_lbl = mk_label(topbar, vb);
    /* ssh key icon: right end of the bar */
    lv_obj_t *key_btn = mk_icon_btn_big(topbar, MDI_KEY, C_TERM, C_FG, sshkey_open_cb, NULL, 4);
    lv_obj_set_style_bg_opa(key_btn, LV_OPA_TRANSP, 0);
    lv_obj_align(lv_obj_get_child(key_btn, 0), LV_ALIGN_CENTER, 0, TB_ICON_DY);
    /* 24 h clock: very last child = far right of the bar */
    clock_lbl = mk_label(topbar, "--:--");

    content = lv_obj_create(root);
    lv_obj_set_size(content, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_grow(content, 1);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(content, 0, 0);
    lv_obj_set_style_border_width(content, 0, 0);
    lv_obj_set_style_bg_color(content, C_BG, 0);
    /* no divider between split panes: panes touch (theme injects pad_col,
     * so reset it explicitly) */
    lv_obj_set_style_pad_column(content, 0, 0);

    for (int i = 0; i < 2; i++) {
        pane[i] = lv_obj_create(content);
        /* grow-only width: equal split minus the gap; LV_PCT(100) here made
         * both panes overflow and the shrink math left an odd 11px band */
        lv_obj_set_size(pane[i], 0, LV_PCT(100));
        lv_obj_set_flex_grow(pane[i], 1);
        lv_obj_set_flex_flow(pane[i], LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_all(pane[i], 0, 0);
        lv_obj_set_style_pad_row(pane[i], 0, 0);
        lv_obj_set_style_bg_color(pane[i], C_BG, 0);
        lv_obj_set_style_border_width(pane[i], 0, 0);

        /* terminal area: term_t widgets are added here per tab */
        termbox[i] = lv_obj_create(pane[i]);
        lv_obj_set_flex_grow(termbox[i], 1);
        lv_obj_set_width(termbox[i], LV_PCT(100));
        lv_obj_set_style_bg_color(termbox[i], C_TERM, 0);
        lv_obj_set_style_border_width(termbox[i], 0, 0);
        lv_obj_set_style_pad_all(termbox[i], TERM_PAD, 0);
        lv_obj_set_style_radius(termbox[i], 0, 0); /* theme card radius rounds
                                                    * the terminal's corners */

        /* bottom strip: fixed TABBAR_H so flex slack can't open a gap */
        lv_obj_t *bottom = lv_obj_create(pane[i]);
        lv_obj_set_size(bottom, LV_PCT(100), TABBAR_H);
        lv_obj_set_flex_flow(bottom, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_all(bottom, 0, 0);
        lv_obj_set_style_pad_row(bottom, 0, 0);
        lv_obj_set_style_bg_color(bottom, C_BG, 0);
        lv_obj_set_style_border_width(bottom, 0, 0);

        /* accent line retired: hidden, tabs sit directly on the terminal */
        pane_line[i] = lv_obj_create(bottom);
        lv_obj_add_flag(pane_line[i], LV_OBJ_FLAG_HIDDEN);

        bar[i] = lv_obj_create(bottom);
        lv_obj_set_size(bar[i], LV_PCT(100), TABBAR_H);
        lv_obj_set_flex_flow(bar[i], LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(bar[i], LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER,
                              LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_all(bar[i], 0, 0);
        lv_obj_set_style_bg_color(bar[i], C_BG, 0);
        lv_obj_set_style_border_width(bar[i], 0, 0);

        /* active-view outline: drawn after the pane's children */
        lv_obj_add_event_cb(pane[i], pane_outline_cb, LV_EVENT_DRAW_POST,
                            (void *)(intptr_t)i);
    }
    lv_obj_add_flag(pane[1], LV_OBJ_FLAG_HIDDEN);
    rebuild_bar(0);
    rebuild_bar(1);
}

/* ---- ui task: events, top bar, wifi refresh ---- */

#if CONFIG_CYBERDECK_PERF
/* Perf autotest: once tailnet peers are visible and no overlay covers the
 * screen, split the view and auto-open a DIRECT ssh shell (no tmux) in each
 * pane running btop — two concurrent full-repaint TUIs, the harshest render
 * load, no human in the loop. Stats land in the perf task's PERF lines. */
static bool s_perf_started;
static int s_perf_host = -1;
static int s_perf_tids[2];
static bool s_perf_sent[2];
#endif

static void handle_event(const sshm_ev_t *ev)
{
    switch (ev->type) {
    case SSHM_CONNECTED:
        break;
    case SSHM_LOST: {
        /* Session dropped; sshmgr auto-reconnects and re-attaches the open
         * tabs. The relogged-in shell (direct) does NOT repaint stale
         * content, so blank that host's terminals now. */
        for (int i = 0; i < n_tabs; i++) {
            if (tabs[i].term && tabs[i].host == ev->host) {
                term_clear(tabs[i].term);
            }
        }
        break;
    }
    case SSHM_FAILED:
        if (ev->tab >= 0) {
            int idx = find_tab_by_tid(ev->host, ev->tab);
            if (idx >= 0) {
                close_tab(idx);
            }
            show_error("failed to open tmux session");
        } else if (ev->err == -10) {
            kill_pending[0] = '\0';
            show_error("kill session failed");
        } else {
            if (dd_state == DD_AWAIT && ev->host == dd_hi) {
                close_dd();
                show_error("connection failed");
            }
        }
        break;
    case SSHM_SESSIONS:
        ESP_LOGI("ui", "sessions ev: host=%d n=%d (dd_hi=%d state=%d)",
                 ev->host, ev->n_sessions, dd_hi, (int)dd_state);
        if (ev->host == dd_hi && dd_state == DD_AWAIT) {
            s_n_sessions = ev->n_sessions;
            for (int i = 0; i < s_n_sessions; i++) {
                snprintf(s_sessions[i], SSHM_SESS_LEN, "%s", ev->sessions[i]);
            }
            open_tmux_dropdown(ev->host, dd_pane);
        }
        break;
    case SSHM_DATA: {
        int idx = find_tab_by_tid(ev->host, ev->tab);
        if (idx >= 0 && tabs[idx].term) {
            term_feed(tabs[idx].term, ev->data, ev->data_len);
        }
        break;
    }
    case SSHM_EOF: {
        int idx = find_tab_by_tid(ev->host, ev->tab);
        if (idx >= 0) {
            close_tab(idx);
        }
        break;
    }
    case SSHM_TAB_OPEN:
#if CONFIG_CYBERDECK_PERF
        if (s_perf_started && ev->host == s_perf_host) {
            for (int i = 0; i < 2; i++) {
                if (s_perf_tids[i] == ev->tab && !s_perf_sent[i]) {
                    s_perf_sent[i] = true;
                    sshm_send_input(ev->host, ev->tab, (const uint8_t *)"btop\r", 5);
                    ESP_LOGI("perf", "autotest: btop sent to tab %d", ev->tab);
                }
            }
        }
#endif
        break;
    case SSHM_KILLED: {
        kill_pending[0] = '\0';
        /* a tab attached to the dead session closes (channel is dead anyway) */
        for (int i = 0; i < n_tabs; i++) {
            if (tabs[i].host == ev->host && strcmp(tabs[i].sess, ev->sessions[0]) == 0) {
                close_tab(i);
                break;
            }
        }
        if (dd_win && dd_state == DD_SESS && ev->host == dd_hi) {
            /* re-list: the SESSIONS branch redraws via open_tmux_dropdown */
            dd_state = DD_AWAIT;
            sshm_list_sessions(dd_hi);
        }
        break;
    }
    default:
        break;
    }
}

static void ui_task(void *arg)
{
    /* sshm_ev_t is ~4 KB: keep it off the 8 KB task stack (single consumer). */
    static sshm_ev_t ev;
    int64_t last_topbar = 0;
    int64_t last_cpu = 0;
    int64_t last_wifi = 0;
    int64_t last_prov = 0;
#if CONFIG_CYBERDECK_PERF
    int64_t last_perf = 0;
#endif
    for (;;) {
        bool got = sshm_next_event(&ev, 50);
        if (got) {
            /* never drop: terminal data is sequential (a plain shell has no
             * tmux-style full-pane redraw to heal lost chunks) — block until
             * the worker releases the lock. Drain the WHOLE queue under one
             * lock: per-event lock/unlock lets the adapter render between
             * chunks of one btop burst (full-widget redraw per chunk → lock
             * held long → queue backs up → drops). One batch, one render.
             * Yield between tries: a bare spin at our priority would starve
             * idle (and the lock holder) if the adapter ever wedges. */
            while (!lvgl_display_lock(100)) {
                vTaskDelay(pdMS_TO_TICKS(1));
            }
            handle_event(&ev);
            while (sshm_next_event(&ev, 0)) {
                handle_event(&ev);
            }
            lvgl_display_unlock();
        }
        if (ml_hosts_changed()) {
            /* peers came or went: retry session restore (sess.h) */
            if (lvgl_display_lock(100)) {
                restore_sessions();
                lvgl_display_unlock();
            }
        }
        int64_t now = esp_timer_get_time();
        if (now - last_cpu > 1000000LL) {
            last_cpu = now;
            if (lvgl_display_lock(100)) {
                refresh_cpu();
                refresh_clock();
                lvgl_display_unlock();
            }
        }
        if (now - last_topbar > 5000000LL) {
            last_topbar = now;
            if (lvgl_display_lock(100)) {
                refresh_topbar();
                lvgl_display_unlock();
            }
        }
        if (now - last_wifi > 2000000LL) {
            last_wifi = now;
            if (lvgl_display_lock(100)) {
                /* wifi_win is written by adapter-task callbacks under the
                 * same lock — check it here, not outside. */
                if (wifi_win) {
                    rebuild_wifi_list();
                }
                lvgl_display_unlock();
            }
        }
        if (now - last_prov > 2000000LL) {
            last_prov = now;
            if (lvgl_display_lock(100)) {
                prov_poll();
                lvgl_display_unlock();
            }
        }
#if CONFIG_CYBERDECK_PERF
        if (!s_perf_started && now - last_perf > 1000000LL &&
            sshm_host_count() > 0 && !ui_prov_active() && !ui_lock_active()) {
            last_perf = now;
            if (lvgl_display_lock(300)) {
                if (!split_mode) {
                    split_mode = true;
                    lv_obj_clear_flag(pane[1], LV_OBJ_FLAG_HIDDEN);
                    int cc, rr;
                    for (int i = 0; i < n_tabs; i++) {
                        term_grid_font(tabs[i].pane, tab_font(i), &cc, &rr);
                        term_set_grid(tabs[i].term, cc, rr, tab_font(i));
                        sshm_resize_tab(tabs[i].host, tabs[i].tid, cc, rr);
                    }
                    rebuild_bar(0);
                    rebuild_bar(1);
                    show_term(0);
                    show_term(1);
                    update_active_pane();
                }
                add_tab(0, NULL, 0, false, 0); /* direct shell, pane 0 */
                s_perf_tids[0] = n_tabs ? tabs[n_tabs - 1].tid : -1;
                add_tab(0, NULL, 1, false, 0); /* direct shell, pane 1 */
                s_perf_tids[1] = n_tabs ? tabs[n_tabs - 1].tid : -1;
                s_perf_sent[0] = s_perf_sent[1] = false;
                s_perf_host = 0;
                s_perf_started = true;
                ESP_LOGI("perf", "autotest: split + 2 shell tabs tids %d,%d",
                         s_perf_tids[0], s_perf_tids[1]);
                lvgl_display_unlock();
            }
        }
#endif
    }
}

/* keyboard terminal bytes → active tab */
static void kbd_term_cb(const uint8_t *data, int len)
{
    /* Runs on the kbd/USB task: copy the route under s_route_mutex — held
     * microseconds by UI event handlers, never during rendering. No display
     * lock here: render bursts (btop) hold it long past any sane kbd wait,
     * and a dropped keystroke never re-fires. sshmgr's queue is thread-safe.
     * Exception: the scrollback resume rule takes the lock, but only on the
     * first key after opening the overlay (once per entry). */
    int host, tid;
    bool hist;
    xSemaphoreTake(s_route_mutex, portMAX_DELAY);
    host = s_route.host;
    tid = s_route.tid;
    hist = s_route.hist;
    xSemaphoreGive(s_route_mutex);
    if (host < 0 || tid < 0) {
        return;
    }
    if (hist) {
        /* Typing anything resumes the live view: close the overlay on the
         * routed tab (tid scan under the display lock — close_tab mutates
         * tabs[] there too), then deliver the key normally. */
        if (lvgl_display_lock(100)) {
            for (int i = 0; i < n_tabs; i++) {
                if (tabs[i].tid == tid && tabs[i].term) {
                    term_hist_close(tabs[i].term);
                }
            }
            lvgl_display_unlock();
        }
        xSemaphoreTake(s_route_mutex, portMAX_DELAY);
        s_route.hist = false;
        xSemaphoreGive(s_route_mutex);
    }
    sshm_send_input(host, tid, data, len);
}

/* PgUp/PgDn (+ Shift+arrows line scroll, Home/End jumps) → scroll the active
 * tab's scrollback overlay. Called from the kbd task: display lock first.
 * page: 0 = line, 1 = page, 2 = Home (oldest), 3 = End (newest/live). */
static void kbd_scroll_cb(int dir, int page)
{
    if (!lvgl_display_lock(100)) {
        return;
    }
    int p = cur_pane;
    int idx = active_tab[p];
    if (idx >= 0 && idx < n_tabs && tabs[idx].term) {
        term_t *t = tabs[idx].term;
        int depth = term_hist_depth(t);
        if (page == 2) { /* Home: oldest */
            term_scroll(t, -depth);
        } else if (page == 3) { /* End: newest = live view */
            term_scroll(t, depth);
        } else {
            int lines = page == 1 ? term_rows(t) : 1;
            bool opened = false;
            if (dir < 0 && !term_hist_active(t)) {
                opened = term_hist_open(t);
                if (!opened) {
                    lvgl_display_unlock(); /* empty ring: no-op, key not sent */
                    return;
                }
                /* opened: stay at the most recent history page — the opening
                 * press must NOT also page up (off-by-one: it used to open at
                 * the oldest page, needing one extra PgDn to reach live) */
            }
            if (!opened) {
                term_scroll(t, dir * lines);
            }
        }
        xSemaphoreTake(s_route_mutex, portMAX_DELAY);
        s_route.hist = term_hist_active(t);
        xSemaphoreGive(s_route_mutex);
    }
    lvgl_display_unlock();
}

/* Global shortcuts (kbd task, like kbd_scroll_cb): Super+L lock, Ctrl+T new
 * tab dropdown in the focused view, Ctrl+W close selected tab, Ctrl(+Shift)
 * +Tab cycle the focused view's tabs, Alt+Tab switch view. Terminal mode
 * only — a prompt/dropdown/lock sets overlay mode, so it swallows the chords
 * first. */
static void kbd_shortcut_cb(kbd_shortcut_t sc)
{
    if (sc == KBD_SC_LOCK) {
        /* ui_lock_show() takes the display lock itself */
        ui_lock_show();
        return;
    }
    if (!lvgl_display_lock(100)) {
        return;
    }
    switch (sc) {
    case KBD_SC_NEW_TAB:
        route_update();
        update_active_pane();
        open_host_dropdown(cur_pane);
        break;
    case KBD_SC_CLOSE_TAB:
        close_selected();
        break;
    case KBD_SC_TAB_NEXT:
        cycle_tab(+1);
        break;
    case KBD_SC_TAB_PREV:
        cycle_tab(-1);
        break;
    case KBD_SC_SWITCH_VIEW:
        switch_view();
        break;
    case KBD_SC_FONT_DEC:
        font_step(-1);
        break;
    case KBD_SC_FONT_INC:
        font_step(+1);
        break;
    default:
        break;
    }
    lvgl_display_unlock();
}

void ui_init(void)
{
    /* The lvgl worker is already live (display_init started it): build the
     * whole UI under the display lock, else the worker's lv_timer_handler
     * renders the half-built tree (style/obj corruption at boot). */
    if (!lvgl_display_lock(-1)) {
        ESP_LOGE("ui", "display lock failed at init — UI not built");
        return;
    }
    s_route_mutex = xSemaphoreCreateMutex();
    grp = lv_group_create();
    lv_group_set_default(grp);

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_KEYPAD);
    lv_indev_set_read_cb(indev, indev_read_cb);
    lv_indev_set_group(indev, grp);
    s_indev = indev;

    kbd_set_term_cb(kbd_term_cb);
    kbd_set_scroll_cb(kbd_scroll_cb);
    kbd_set_shortcut_cb(kbd_shortcut_cb);

    build_ui();
    refresh_clock(); /* show the time immediately; ui_task keeps it current */

#if CONFIG_CYBERDECK_TAILSCALE
    if (!prov_complete()) {
        /* First boot (or pairing lost): fullscreen setup wizard on top of
         * the built UI; SSH manager + MicroLink stay deferred until it
         * completes (main.c checks ui_prov_active()). */
        s_prov_active = true;
        s_prov_grp = lv_group_create();
        lv_indev_set_group(indev, s_prov_grp);
        kbd_set_overlay_mode(true);
        prov_goto(prov_has_identity() ? PROV_WIFI : PROV_IDENTITY);
    }
#endif

    /* Lock screen: boot check while a device password is stored. */
    ui_lock_show();
    lvgl_display_unlock();

    /* Priority 6 = the LVGL worker's: the event drain (batch feed + resize)
     * must never queue behind rendering during btop bursts. */
    if (xTaskCreate(ui_task, "ui", 8192, NULL, 6, NULL) != pdPASS) {
        ESP_LOGE("ui", "ui task create failed");
    }
}