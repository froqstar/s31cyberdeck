/* S31 cyberdeck UI mock — LVGL PC simulator.
 *
 * LEGACY: superseded by ../firmware/main/ui.c (real firmware UI) and
 * ../sim_native/ (headless harness over the real ui.c). Design reference only —
 * see README.md. Do not extend.
 *
 * Pure UI: hardcoded hosts, fake tmux sessions, no SSH/WG.
 * Interactive: ./cyberdeck_sim (needs a display; mouse + keyboard work)
 * Scripted:    SIM_SCRIPT=1 ./cyberdeck_sim (SDL dummy driver; writes shots/*.ppm)
 */
#define SDL_MAIN_HANDLED
#include "lvgl.h"
#include "lvgl/drivers/sdl/lv_sdl_window.h"
#include "lvgl/drivers/sdl/lv_sdl_mouse.h"
#include "lvgl/drivers/sdl/lv_sdl_mousewheel.h"
#include "lvgl/drivers/sdl/lv_sdl_keyboard.h"
#include "lvgl/draw/lv_snapshot.h"
#include "lvgl/font/lv_tiny_ttf.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <stdint.h>
#include <sys/stat.h>

#define HOR 1024
#define VER 600
#define TOPBAR_H 32
#define TABBAR_H 40
#define TAB_CAP 6 /* per pane; plus button hidden when reached */

/* ---- mock data (stands in for hardcoded hosts in firmware) ---- */
typedef struct { const char *name; const char *sessions[4]; int n; } host_t;
static const host_t HOSTS[] = {
    {"froqstation",   {"dev", "logs", "music"}, 3},
    {"homeassistant", {"ha"},                   1},
    {"p520",          {NULL},                   0},
};
#define N_HOSTS ((int)(sizeof(HOSTS) / sizeof(HOSTS[0])))

/* stable storage for user-typed session names */
#define NAME_SLOTS 16
static char NAME_STORE[NAME_SLOTS][32];
static int n_names = 0;
static const char *intern_name(const char *s) {
    if (n_names >= NAME_SLOTS) n_names = 0;
    snprintf(NAME_STORE[n_names], 32, "%s", s);
    return NAME_STORE[n_names++];
}

typedef struct { const char *host; const char *session; int pane; } tab_t;
static tab_t TABS[2 * TAB_CAP];
static int n_tabs = 0;
static int active_tab[2] = {-1, -1}; /* tab index per pane, -1 = none */
static bool split_mode = false;
static int cur_pane = 0;

/* ---- widgets ---- */
static lv_obj_t *root, *topbar, *content;
static lv_obj_t *pane[2], *term[2], *bar[2], *pane_line[2];
static lv_group_t *grp;

/* dropdown state */
static lv_obj_t *dd_win = NULL;
static int dd_hi = 0, dd_pane = 0;
/* prompt state */
static lv_obj_t *prompt_win = NULL, *prompt_area = NULL;
static int prompt_hi = 0, prompt_pane = 0;

/* forward declarations */
static void rebuild_bar(int p);
static void set_terminal(int p);
static void open_tmux_dropdown(int hi, int p);
static void open_prompt(int hi, int p);
static void add_tab(int hi, const char *session, int p);
static void host_pick(int hi);
static void sess_pick(int si);

/* forward declarations */
static void rebuild_bar(int p);
static void set_terminal(int p);
static void open_host_dropdown(int p);
static void open_tmux_dropdown(int hi, int p);
static void open_prompt(int hi, int p);
static void plus_click_cb(lv_event_t *e);

/* ---- theme: dark grey, white font, neon-green highlights ---- */
#define C_BG     lv_color_hex(0x24262a)
#define C_PANEL  lv_color_hex(0x2e3238)
#define C_BTN    lv_color_hex(0x3a4046)
#define C_TERM   lv_color_hex(0x101214)
#define C_FG     lv_color_hex(0xffffff)
#define C_ACCENT lv_color_hex(0x39ff14)
#define C_ON_ACC lv_color_hex(0x0c140a)

/* ---- fonts: Spleen pixel monospace (BSD-style license, fcambus) ----
 * UI/single-terminal: 8x16 grid; split terminals: 6x12 so a 512px pane
 * still gives >=80x24 cells (btop minimum). */
static uint8_t f8_buf[131072], f6_buf[131072];
static size_t f8_sz, f6_sz;
static lv_font_t *f_ui = NULL, *f_term_split = NULL;
/* Material Design Icons (Apache 2.0, Pictogrammers) via tiny_ttf */
#define MDI_PLUS         0xF0415
#define MDI_ARROW_LEFT   0xF004D
#define MDI_ARROW_RIGHT  0xF0054
#define MDI_VIEW_SPLIT_V 0xF0BCC
#define MDI_WIFI_1     0xF091F
#define MDI_WIFI_2     0xF0922
#define MDI_WIFI_3     0xF0925
#define MDI_WIFI_4     0xF0928
/* simulated sensor values for the top-right indicators */
static int   sim_rssi = -67;    /* dBm */
static float sim_volt = 3.9f;   /* 1S Li-ion pack (3.0-4.2 V) */
#define MDI_MINUS     0xF0374
/* WiFi scan (fake): known = saved network, gets a forget button */
typedef struct { const char *name; int known; } net_t;
static net_t NETS[] = {
    {"home-lan", 1}, {"fritz!Box 7590", 1},
    {"guest-net", 0}, {"upc-4f2a", 0},
};
#define N_NETS 4
static const char *sim_ssid = "home-lan";
static lv_obj_t *ssid_lbl = NULL;
static uint32_t wifi_cp(void) {
    if (sim_rssi >= -55) return MDI_WIFI_4;
    if (sim_rssi >= -65) return MDI_WIFI_3;
    if (sim_rssi >= -75) return MDI_WIFI_2;
    return MDI_WIFI_1;
}
static uint8_t fmdi_buf[1400000];
static size_t fmdi_sz;
static lv_font_t *f_icons = NULL;

static void utf8_of(uint32_t cp, char *out) {
    if (cp < 0x80) { out[0] = (char)cp; out[1] = 0; }
    else if (cp < 0x800) { out[0] = (char)(0xC0 | (cp >> 6)); out[1] = (char)(0x80 | (cp & 0x3F)); out[2] = 0; }
    else if (cp < 0x10000) { out[0] = (char)(0xE0 | (cp >> 12)); out[1] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[2] = (char)(0x80 | (cp & 0x3F)); out[3] = 0; }
    else { /* MDI codepoints live in plane 15 (U+F0000+) -> 4-byte UTF-8 */
        out[0] = (char)(0xF0 | (cp >> 18)); out[1] = (char)(0x80 | ((cp >> 12) & 0x3F));
        out[2] = (char)(0x80 | ((cp >> 6) & 0x3F)); out[3] = (char)(0x80 | (cp & 0x3F)); out[4] = 0;
    }
}

static void load_fonts(void) {
    FILE *f = fopen("fonts/spleen-8x16.otf", "rb");
    if (f) { f8_sz = fread(f8_buf, 1, sizeof(f8_buf), f); fclose(f); }
    f = fopen("fonts/spleen-6x12.otf", "rb");
    if (f) { f6_sz = fread(f6_buf, 1, sizeof(f6_buf), f); fclose(f); }
    f = fopen("fonts/mdi.ttf", "rb");
    if (f) { fmdi_sz = fread(fmdi_buf, 1, sizeof(fmdi_buf), f); fclose(f); }
    if (!f8_sz || !f6_sz) { printf("FONT FILES MISSING\n"); return; }
    f_ui = lv_tiny_ttf_create_data(f8_buf, f8_sz, 16);
    f_term_split = lv_tiny_ttf_create_data(f6_buf, f6_sz, 12);
    if (fmdi_sz) f_icons = lv_tiny_ttf_create_data(fmdi_buf, fmdi_sz, 20);
    if (!f_ui || !f_term_split) { printf("FONT LOAD FAILED\n"); return; }
    lv_font_glyph_dsc_t d1, d2;
    lv_font_get_glyph_dsc(f_ui, &d1, 'M', 'M');
    lv_font_get_glyph_dsc(f_term_split, &d2, 'M', 'M');
    printf("fonts: 8x16 adv=%d line=%d | 6x12 adv=%d line=%d\n",
           d1.adv_w, lv_font_get_line_height(f_ui),
           d2.adv_w, lv_font_get_line_height(f_term_split));
}
static lv_font_t *ui_font(void) { return f_ui ? f_ui : &lv_font_montserrat_14; }
static lv_font_t *term_font(int p) {
    return (split_mode && f_term_split) ? f_term_split : ui_font();
}

static lv_obj_t *mk_label(lv_obj_t *parent, const char *s) {
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, s);
    lv_obj_set_style_text_color(l, C_FG, 0);
    lv_obj_set_style_text_font(l, ui_font(), 0);
    return l;
}
/* flat look: square corners, no shadows */
static void flat(lv_obj_t *o) {
    lv_obj_set_style_radius(o, 0, 0);
    lv_obj_set_style_shadow_width(o, 0, 0);
}
static lv_obj_t *mk_btn(lv_obj_t *parent, const char *s, lv_color_t bg, lv_color_t fg,
                        lv_event_cb_t cb, void *data) {
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_style_bg_color(b, bg, 0);
    lv_obj_set_style_bg_opa(b, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(b, fg, 0);
    flat(b);
    lv_obj_t *l = mk_label(b, s);
    lv_obj_set_style_text_color(l, fg, 0);
    lv_obj_center(l);
    if (cb)    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
    return b;
}
static lv_obj_t *mk_icon_btn(lv_obj_t *parent, uint32_t cp, lv_color_t bg, lv_color_t fg,
                             lv_event_cb_t cb, void *data, int pad) {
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
    lv_obj_set_style_text_font(l, f_icons ? f_icons : ui_font(), 0);
    lv_obj_center(l);
    if (cb) lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, data);
    return b;
}
static lv_obj_t *mk_icon_label(lv_obj_t *parent, uint32_t cp, lv_color_t fg) {
    lv_obj_t *l = lv_label_create(parent);
    char txt[8];
    utf8_of(cp, txt);
    lv_label_set_text(l, txt);
    lv_obj_set_style_text_color(l, fg, 0);
    lv_obj_set_style_text_font(l, f_icons ? f_icons : ui_font(), 0);
    return l;
}
static void style_list(lv_obj_t *list) {
    lv_obj_set_style_bg_color(list, C_PANEL, 0);
    lv_obj_set_style_bg_opa(list, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(list, 0, 0);
    flat(list);
}
static lv_obj_t *style_row(lv_obj_t *row) {
    lv_obj_set_style_bg_color(row, C_PANEL, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
    lv_obj_set_style_text_color(row, C_FG, 0);
    flat(row);
    return row;
}

static void update_active_pane(void); /* defined near split toggle */

/* ---------- terminal mock ---------- */
static void set_terminal(int p) {
    static char buf[600];
    lv_obj_set_style_text_font(term[p], term_font(p), 0);
    int idx = active_tab[p];
    if (idx < 0 || idx >= n_tabs) { lv_label_set_text(term[p], ""); return; }
    lv_font_glyph_dsc_t d;
    lv_font_get_glyph_dsc(term_font(p), &d, 'M', 'M');
    int cols = (split_mode ? HOR / 2 : HOR) / d.adv_w;
    int rows = (VER - TOPBAR_H - TABBAR_H) / lv_font_get_line_height(term_font(p));
    snprintf(buf, sizeof(buf),
        "%s:%s\n"
        "\n"
        "$ tmux new -A -s %s\n"
        "[mock terminal - grid %dx%d, pty resize sent to channel]\n"
        "\n"
        "user@%s:~$ _",
        TABS[idx].host, TABS[idx].session, TABS[idx].session, cols, rows, TABS[idx].host);
    lv_label_set_text(term[p], buf);
}

/* ---------- tab bar ---------- */
static void tab_click_cb(lv_event_t *e) {
    int idx = (int)(intptr_t)lv_event_get_user_data(e);
    int p = TABS[idx].pane;
    if (active_tab[p] == idx) {
        /* close tab: drop it, last tab of a host would drop the SSH conn */
        memmove(&TABS[idx], &TABS[idx + 1], (n_tabs - idx - 1) * sizeof(tab_t));
        n_tabs--;
        for (int q = 0; q < 2; q++) {
            if (active_tab[q] == idx) active_tab[q] = -1;
            else if (active_tab[q] > idx) active_tab[q]--;
        }
        rebuild_bar(0); rebuild_bar(1); set_terminal(0); set_terminal(1);
    } else {
        cur_pane = p;
        active_tab[p] = idx;
        rebuild_bar(p); set_terminal(p);
        update_active_pane();
    }
}

static void rebuild_bar(int p) {
    lv_obj_clean(bar[p]);
    int count = 0;
    for (int i = 0; i < n_tabs; i++) {
        if (TABS[i].pane != p) continue;
        char t[80];
        snprintf(t, sizeof(t), "%s:%s", TABS[i].host, TABS[i].session);
        bool act = (active_tab[p] == i);
        mk_btn(bar[p], t, act ? C_ACCENT : C_BTN, act ? C_ON_ACC : C_FG,
               tab_click_cb, (void *)(intptr_t)i);
        count++;
    }
    if (count < TAB_CAP) { /* plus hidden when bar is full */
        lv_obj_t *plus = mk_icon_btn(bar[p], MDI_PLUS, C_BTN, C_FG, plus_click_cb, (void *)(intptr_t)p, 4);
        lv_obj_set_style_bg_opa(plus, LV_OPA_TRANSP, 0);
        lv_obj_set_style_align(plus, LV_ALIGN_CENTER, 0);
    }
}

static void plus_click_cb(lv_event_t *e);
static void plus_click_cb(lv_event_t *e) {
    cur_pane = (int)(intptr_t)lv_event_get_user_data(e);
    update_active_pane();
    open_host_dropdown(cur_pane);
}

/* ---------- actions ---------- */
static void add_tab(int hi, const char *session, int p) {
    /* one tab per tmux session: if already open, activate it instead */
    for (int i = 0; i < n_tabs; i++) {
        if (TABS[i].pane == p && strcmp(TABS[i].host, HOSTS[hi].name) == 0 &&
            strcmp(TABS[i].session, session) == 0) {
            cur_pane = p;
            active_tab[p] = i;
            rebuild_bar(p); set_terminal(p);
            return;
        }
    }
    if (n_tabs >= 2 * TAB_CAP) return;
    TABS[n_tabs].host = HOSTS[hi].name;
    TABS[n_tabs].session = session;
    TABS[n_tabs].pane = p;
    cur_pane = p;
    active_tab[p] = n_tabs;
    n_tabs++;
    rebuild_bar(p); set_terminal(p);
    update_active_pane();
}

static void tmux_timer_cb(lv_timer_t *t) {
    int hi = (int)(intptr_t)lv_timer_get_user_data(t);
    open_tmux_dropdown(hi, dd_pane);
}

static void host_pick(int hi) {
    if (dd_win) { lv_obj_del(dd_win); dd_win = NULL; }
    dd_hi = hi;
    static char msg[128];
    snprintf(msg, sizeof(msg), "connecting to %s ...", HOSTS[hi].name);
    lv_label_set_text(term[dd_pane], msg);
    lv_timer_t *t = lv_timer_create(tmux_timer_cb, 400, (void *)(intptr_t)hi);
    lv_timer_set_repeat_count(t, 1);
}

/* floating panel (dropdown/prompt container) */
static lv_obj_t *make_panel(int w, int h) {
    lv_obj_t *p = lv_obj_create(lv_screen_active());
    lv_obj_set_size(p, w, h);
    lv_obj_center(p);
    lv_obj_set_style_bg_color(p, C_PANEL, 0);
    flat(p);
    lv_obj_set_style_border_width(p, 1, 0);
    lv_obj_set_style_border_color(p, C_ACCENT, 0);
    return p;
}

/* ---------- dropdowns ---------- */
static void dd_row_host_cb(lv_event_t *e) {
    host_pick((int)(intptr_t)lv_event_get_user_data(e));
}

static void sess_pick(int si) {
    if (dd_win) { lv_obj_del(dd_win); dd_win = NULL; }
    add_tab(dd_hi, HOSTS[dd_hi].sessions[si], dd_pane);
}
static void dd_row_sess_cb(lv_event_t *e) {
    sess_pick((int)(intptr_t)lv_event_get_user_data(e));
}

static void dd_plug_cb(lv_event_t *e) {
    if (dd_win) { lv_obj_del(dd_win); dd_win = NULL; }
    open_prompt(dd_hi, dd_pane);
}

static void open_host_dropdown(int p) {
    dd_pane = p;
    dd_win = make_panel(320, 320);
    lv_obj_t *list = lv_list_create(dd_win);
    lv_obj_set_size(list, LV_PCT(100), LV_PCT(100));
    style_list(list);
    for (int i = 0; i < N_HOSTS; i++)
        lv_obj_add_event_cb(style_row(lv_list_add_btn(list, NULL, HOSTS[i].name)),
                            dd_row_host_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
}

static void dd_back_cb(lv_event_t *e) {
    if (dd_win) { lv_obj_del(dd_win); dd_win = NULL; }
    open_host_dropdown(dd_pane);
}

static void open_tmux_dropdown(int hi, int p) {
    dd_hi = hi; dd_pane = p;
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
    lv_obj_t *hdr_lbl = mk_label(hdr, HOSTS[hi].name);
    lv_obj_set_flex_grow(hdr_lbl, 1);
    lv_obj_set_style_align(hdr_lbl, LV_ALIGN_LEFT_MID, 0);
    lv_obj_t *list = lv_list_create(dd_win);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    style_list(list);
    if (HOSTS[hi].n == 0)
        style_row(lv_list_add_btn(list, NULL, "(no tmux sessions)"));
    for (int i = 0; i < HOSTS[hi].n; i++)
        lv_obj_add_event_cb(style_row(lv_list_add_btn(list, NULL, HOSTS[hi].sessions[i])),
                            dd_row_sess_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    lv_obj_t *plug = mk_btn(dd_win, "new tmux session", C_BTN, C_ACCENT,
                            dd_plug_cb, NULL);
    lv_obj_set_width(plug, LV_PCT(100));
    lv_obj_set_height(plug, 40);
}

/* ---------- new-session name prompt ---------- */
static void create_session_cb(lv_event_t *e) {
    /* copy BEFORE deleting: get_text points into the textarea's buffer */
    char name_buf[32];
    lv_snprintf(name_buf, sizeof(name_buf), "%s", lv_textarea_get_text(prompt_area));
    if (name_buf[0] == '\0') return;
    lv_obj_del(prompt_win); prompt_win = NULL; prompt_area = NULL;
    add_tab(prompt_hi, intern_name(name_buf), prompt_pane);
}
static void cancel_session_cb(lv_event_t *e) {
    if (prompt_win) { lv_obj_del(prompt_win); prompt_win = NULL; prompt_area = NULL; }
}
static void open_prompt(int hi, int p) {
    prompt_hi = hi; prompt_pane = p;
    prompt_win = make_panel(380, 170);
    lv_obj_t *lbl = mk_label(prompt_win, "New tmux session name:");
    lv_obj_align(lbl, LV_ALIGN_TOP_MID, 0, 8);
    prompt_area = lv_textarea_create(prompt_win);
    lv_textarea_set_one_line(prompt_area, true);
    lv_obj_set_size(prompt_area, 300, 40);
    lv_obj_center(prompt_area);
    lv_obj_set_style_bg_color(prompt_area, C_TERM, 0);
    lv_obj_set_style_bg_opa(prompt_area, LV_OPA_COVER, 0);
    flat(prompt_area);
    lv_obj_set_style_text_color(prompt_area, C_FG, 0);
    lv_obj_set_style_text_font(prompt_area, ui_font(), 0);
    lv_group_add_obj(grp, prompt_area);
    lv_group_focus_obj(prompt_area);
    lv_obj_t *row = lv_obj_create(prompt_win);
    lv_obj_set_width(row, LV_PCT(100));
    lv_obj_set_height(row, 44);
    lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(row, 0, 0);
    lv_obj_set_style_bg_opa(row, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(row, 0, 0);
    lv_obj_align(row, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_t *ok = mk_btn(row, "Create", C_BTN, C_ACCENT, create_session_cb, NULL);
    lv_obj_t *no = mk_btn(row, "Cancel", C_BTN, C_FG, cancel_session_cb, NULL);
    lv_obj_set_flex_grow(ok, 1);
    lv_obj_set_flex_grow(no, 1);
}

/* ---------- WiFi picker + password dialog ---------- */
static lv_obj_t *wifi_win = NULL, *wifi_pwd_win = NULL, *wifi_pwd_area = NULL;
static int wifi_pwd_i = -1;
static void wifi_pick_cb(lv_event_t *e);
static void wifi_forget_cb(lv_event_t *e);
static void open_wifi_pwd(int i);

static void open_wifi_dialog(void) {
    wifi_win = make_panel(360, 400);
    lv_obj_set_flex_flow(wifi_win, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(wifi_win, 8, 0);
    lv_obj_t *hdr = mk_label(wifi_win, "wifi networks");
    lv_obj_set_width(hdr, LV_PCT(100));
    lv_obj_t *list = lv_obj_create(wifi_win);
    lv_obj_set_width(list, LV_PCT(100));
    lv_obj_set_flex_grow(list, 1);
    lv_obj_set_style_bg_opa(list, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(list, 0, 0);
    lv_obj_set_style_pad_all(list, 0, 0);
    lv_obj_set_flex_flow(list, LV_FLEX_FLOW_COLUMN);
    for (int i = 0; i < N_NETS; i++) {
        lv_obj_t *row = lv_obj_create(list);
        lv_obj_set_width(row, LV_PCT(100));
        lv_obj_set_height(row, 40);
        lv_obj_set_flex_flow(row, LV_FLEX_FLOW_ROW);
        lv_obj_set_style_bg_color(row, C_PANEL, 0);
        lv_obj_set_style_bg_opa(row, LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(row, 0, 0);
        lv_obj_set_style_pad_all(row, 4, 0);
        flat(row);
        lv_obj_t *nm = mk_label(row, NETS[i].name);
        lv_obj_set_flex_grow(nm, 1);
        lv_obj_set_style_align(nm, LV_ALIGN_LEFT_MID, 0);
        lv_obj_add_flag(row, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_add_event_cb(row, wifi_pick_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
        if (NETS[i].known) {
            lv_obj_t *del = mk_icon_btn(row, MDI_MINUS, C_BTN, C_FG,
                                        wifi_forget_cb, (void *)(intptr_t)i, 4);
            lv_obj_set_style_bg_opa(del, LV_OPA_TRANSP, 0);
        }
    }
}

static void wifi_forget_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    NETS[i].known = 0;
    if (wifi_win) { lv_obj_del(wifi_win); wifi_win = NULL; }
    open_wifi_dialog();
}
static void wifi_pick_cb(lv_event_t *e) {
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (wifi_win) { lv_obj_del(wifi_win); wifi_win = NULL; }
    if (NETS[i].known) {
        /* known network: try to connect */
        sim_ssid = NETS[i].name;
        if (ssid_lbl) lv_label_set_text(ssid_lbl, sim_ssid);
    } else {
        open_wifi_pwd(i);
    }
}
static void wifi_open_cb(lv_event_t *e) { open_wifi_dialog(); }

static void wifi_pwd_connect_cb(lv_event_t *e) {
    char pw[32];
    lv_snprintf(pw, sizeof(pw), "%s", lv_textarea_get_text(wifi_pwd_area));
    (void)pw; /* sim: password not used */
    NETS[wifi_pwd_i].known = 1;
    sim_ssid = NETS[wifi_pwd_i].name;
    if (wifi_pwd_win) { lv_obj_del(wifi_pwd_win); wifi_pwd_win = NULL; }
    wifi_pwd_area = NULL;
    if (ssid_lbl) lv_label_set_text(ssid_lbl, sim_ssid);
}
static void wifi_pwd_cancel_cb(lv_event_t *e) {
    if (wifi_pwd_win) { lv_obj_del(wifi_pwd_win); wifi_pwd_win = NULL; wifi_pwd_area = NULL; }
}
static void open_wifi_pwd(int i) {
    wifi_pwd_i = i;
    wifi_pwd_win = make_panel(360, 200);
    lv_obj_set_flex_flow(wifi_pwd_win, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(wifi_pwd_win, 8, 0);
    lv_obj_t *hdr = mk_label(wifi_pwd_win, NETS[i].name);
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
    lv_group_add_obj(grp, wifi_pwd_area);
    lv_group_focus_obj(wifi_pwd_area);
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
}

/* ---------- top bar ---------- */
/* active-pane highlight: 3 px line between terminal and tab bar (flex child);
   green on the active pane in split mode, terminal colour otherwise */
static void update_active_pane(void) {
    for (int q = 0; q < 2; q++) {
        lv_obj_set_style_bg_color(pane_line[q],
                                  (split_mode && q == cur_pane) ? C_ACCENT : C_TERM, 0);
    }
}
static void split_toggle_cb(lv_event_t *e) {
    split_mode = !split_mode;
    if (!split_mode) {
        for (int i = 0; i < n_tabs; i++) TABS[i].pane = 0; /* merge back */
    }
    active_tab[1] = -1;
    if (split_mode) lv_obj_clear_flag(pane[1], LV_OBJ_FLAG_HIDDEN);
    else lv_obj_add_flag(pane[1], LV_OBJ_FLAG_HIDDEN);
    rebuild_bar(0); rebuild_bar(1); set_terminal(0); set_terminal(1);
    update_active_pane();
}

static void move_tab(int dir) {
    int p = cur_pane;
    int act = active_tab[p];
    if (act < 0) return;
    int pos = -1, cnt = 0;
    for (int i = 0; i < n_tabs; i++) {
        if (TABS[i].pane != p) continue;
        if (i == act) pos = cnt;
        cnt++;
    }
    int to_other = ((dir < 0 && pos == 0) || (dir > 0 && pos == cnt - 1));
    if (!to_other) {
        tab_t tmp = TABS[act + dir];
        TABS[act + dir] = TABS[act];
        TABS[act] = tmp;
        active_tab[p] = act + dir;
        rebuild_bar(p); set_terminal(p);
        return;
    }
    if (!split_mode) return; /* no other view */
    tab_t t = TABS[act];
    memmove(&TABS[act], &TABS[act + 1], (n_tabs - act - 1) * sizeof(tab_t));
    n_tabs--;
    t.pane = 1 - p;
    TABS[n_tabs++] = t;
    active_tab[p] = -1;
    active_tab[1 - p] = n_tabs - 1;
    cur_pane = 1 - p;
    rebuild_bar(0); rebuild_bar(1); set_terminal(0); set_terminal(1);
    update_active_pane();
}
static void arrow_left_cb(lv_event_t *e)  { move_tab(-1); }
static void arrow_right_cb(lv_event_t *e) { move_tab(+1); }

/* ---------- build UI ---------- */
static void build_ui(void) {
    root = lv_obj_create(lv_screen_active());
    lv_obj_set_size(root, HOR, VER);
    lv_obj_set_style_pad_all(root, 0, 0);
    lv_obj_set_style_bg_color(root, C_BG, 0);
    lv_obj_set_style_border_width(root, 0, 0);
    lv_obj_set_flex_flow(root, LV_FLEX_FLOW_COLUMN);

    topbar = lv_obj_create(root);
    lv_obj_set_size(topbar, LV_PCT(100), TOPBAR_H);
    lv_obj_set_style_pad_all(topbar, 0, 0);
    lv_obj_set_style_pad_hor(topbar, 4, 0);
    lv_obj_set_style_bg_color(topbar, C_BG, 0);
    lv_obj_set_style_border_width(topbar, 0, 0);
    lv_obj_set_flex_flow(topbar, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(topbar, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    lv_obj_t *tb_btns[3];
    tb_btns[0] = mk_icon_btn(topbar, MDI_VIEW_SPLIT_V, C_BTN, C_FG, split_toggle_cb, NULL, 4);
    tb_btns[1] = mk_icon_btn(topbar, MDI_ARROW_LEFT, C_BTN, C_FG, arrow_left_cb, NULL, 4);
    tb_btns[2] = mk_icon_btn(topbar, MDI_ARROW_RIGHT, C_BTN, C_FG, arrow_right_cb, NULL, 4);
    /* flat: top-bar icon buttons have no background at all */
    for (int i = 0; i < 3; i++) lv_obj_set_style_bg_opa(tb_btns[i], LV_OPA_TRANSP, 0);

    lv_obj_t *spacer = lv_obj_create(topbar);
    lv_obj_set_size(spacer, 0, 0);
    lv_obj_set_flex_grow(spacer, 1);
    lv_obj_set_style_bg_opa(spacer, LV_OPA_TRANSP, 0);
    lv_obj_set_style_border_width(spacer, 0, 0);
    lv_obj_set_style_pad_all(spacer, 0, 0);

    ssid_lbl = mk_label(topbar, sim_ssid);
    lv_obj_t *wifi_btn = mk_icon_btn(topbar, wifi_cp(), C_BTN, C_FG, wifi_open_cb, NULL, 4);
    lv_obj_set_style_bg_opa(wifi_btn, LV_OPA_TRANSP, 0);
    {
        char vb[16];
        lv_snprintf(vb, sizeof(vb), "%d.%dV", (int)sim_volt, (int)((int)(sim_volt * 10) % 10));
        mk_label(topbar, vb);
    }

    content = lv_obj_create(root);
    lv_obj_set_size(content, LV_PCT(100), LV_PCT(100));
    lv_obj_set_flex_grow(content, 1);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_ROW);
    lv_obj_set_style_pad_all(content, 0, 0);
    lv_obj_set_style_border_width(content, 0, 0);
    lv_obj_set_style_bg_color(content, C_BG, 0);

    for (int i = 0; i < 2; i++) {
        pane[i] = lv_obj_create(content);
        lv_obj_set_size(pane[i], LV_PCT(100), LV_PCT(100));
        lv_obj_set_flex_grow(pane[i], 1);
        lv_obj_set_flex_flow(pane[i], LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_all(pane[i], 0, 0);
        lv_obj_set_style_pad_row(pane[i], 0, 0);
        lv_obj_set_style_bg_color(pane[i], C_BG, 0);
        lv_obj_set_style_border_width(pane[i], 0, 0);

        term[i] = lv_label_create(pane[i]);
        lv_obj_set_flex_grow(term[i], 1);
        lv_obj_set_width(term[i], LV_PCT(100));
        lv_obj_set_style_bg_color(term[i], C_TERM, 0);
        lv_obj_set_style_text_color(term[i], C_FG, 0);
        lv_obj_set_style_border_width(term[i], 0, 0);
        lv_obj_set_style_pad_all(term[i], 10, 0);
        lv_obj_set_style_text_font(term[i], &lv_font_montserrat_14, 0);

        /* bottom strip: fixed 43 px column holding line + tab bar, so flex
           slack can never open a gap between line and bar */
        lv_obj_t *bottom = lv_obj_create(pane[i]);
        lv_obj_set_size(bottom, LV_PCT(100), 3 + TABBAR_H);
        lv_obj_set_flex_flow(bottom, LV_FLEX_FLOW_COLUMN);
        lv_obj_set_style_pad_all(bottom, 0, 0);
        lv_obj_set_style_pad_row(bottom, 0, 0);
        lv_obj_set_style_bg_color(bottom, C_BG, 0);
        lv_obj_set_style_border_width(bottom, 0, 0);

        pane_line[i] = lv_obj_create(bottom);
        lv_obj_set_size(pane_line[i], LV_PCT(100), 3);
        lv_obj_set_style_bg_color(pane_line[i], C_TERM, 0);
        lv_obj_set_style_bg_opa(pane_line[i], LV_OPA_COVER, 0);
        lv_obj_set_style_border_width(pane_line[i], 0, 0);
        lv_obj_set_style_radius(pane_line[i], 0, 0);
        lv_obj_set_style_pad_all(pane_line[i], 0, 0);

        bar[i] = lv_obj_create(bottom);
        lv_obj_set_size(bar[i], LV_PCT(100), TABBAR_H);
        lv_obj_set_flex_flow(bar[i], LV_FLEX_FLOW_ROW);
        lv_obj_set_flex_align(bar[i], LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_all(bar[i], 0, 0);
        lv_obj_set_style_bg_color(bar[i], C_BG, 0);
        lv_obj_set_style_border_width(bar[i], 0, 0);
    }
    lv_obj_add_flag(pane[1], LV_OBJ_FLAG_HIDDEN);
    rebuild_bar(0);
}

/* ---------- scripted screenshot mode ---------- */
static void pump(int ms) {
    int t = 0;
    while (t < ms) { lv_timer_handler(); lv_delay_ms(5); t += 5; }
}
static void shot(const char *name) {
    lv_draw_buf_t *buf = lv_snapshot_take(lv_screen_active(), LV_COLOR_FORMAT_RGB888);
    if (!buf) { printf("snapshot failed\n"); return; }
    char path[128];
    snprintf(path, sizeof(path), "shots/%s.ppm", name);
    FILE *f = fopen(path, "wb");
    if (f) {
        fprintf(f, "P6\n%d %d\n255\n", buf->header.w, buf->header.h);
        size_t stride = buf->header.stride ? buf->header.stride
                                           : lv_draw_buf_width_to_stride(buf->header.w, buf->header.cf);
        bool swap_rb = (buf->header.cf == LV_COLOR_FORMAT_RGB888); /* LVGL emits BGR-ordered bytes; verified via pixel probe */
        for (int y = 0; y < buf->header.h; y++) {
            char *row = (char *)buf->data + y * stride;
            if (!swap_rb) {
                fwrite(row, 1, buf->header.w * 3, f);
            } else {
                for (int x = 0; x < buf->header.w; x++) {
                    fputc(row[x * 3 + 2], f);
                    fputc(row[x * 3 + 1], f);
                    fputc(row[x * 3 + 0], f);
                }
            }
        }
        fclose(f);
        printf("wrote %s\n", path);
    }
    lv_draw_buf_destroy(buf);
}

static void run_script(void) {

    mkdir("shots", 0755);
    pump(300); shot("1_empty_single");


    open_host_dropdown(0); pump(200); shot("2_hosts");

    host_pick(0); pump(700); shot("3_tmux_list");

    dd_plug_cb(NULL); /* closes tmux dropdown, opens name prompt */
    lv_textarea_set_text(prompt_area, "work");
    pump(200); shot("4_prompt");

    create_session_cb(NULL); pump(200); shot("5_one_tab");

    open_tmux_dropdown(0, 0); pump(150);
    sess_pick(0); pump(200); shot("6_two_tabs");

    split_toggle_cb(NULL); pump(200); shot("7_split_empty_right");

    open_host_dropdown(1); pump(200);
    host_pick(1); pump(700);
    sess_pick(0); pump(200); shot("8_split_both");

    open_wifi_dialog(); pump(200); shot("9_wifi_picker");
    lv_obj_del(wifi_win); wifi_win = NULL; /* as wifi_pick_cb would */
    open_wifi_pwd(2); pump(200); shot("10_wifi_pwd");

    printf("script done\n");
}

int main(void) {
    lv_init();
    if (getenv("SIM_SCRIPT")) setenv("SDL_VIDEODRIVER", "dummy", 1);
    lv_sdl_window_create(HOR, VER);
    lv_sdl_mouse_create();
    lv_sdl_mousewheel_create();
    lv_sdl_keyboard_create();

    grp = lv_group_create();
    lv_group_set_default(grp);

    load_fonts();
    build_ui();

    if (getenv("SIM_SCRIPT")) {
        run_script();
        return 0;
    }
    printf("interactive: 1024x600 window; mouse clicks + keyboard\n");
    while (1) {
        lv_timer_handler();
        lv_delay_ms(5);
    }
    return 0;
}