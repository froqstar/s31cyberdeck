#pragma once

#include <stdbool.h>

#include "term.h"

/* Build the full UI. When first-boot provisioning is required (tailnet
 * enabled and name/password/pairing missing from NVS), the fullscreen setup
 * wizard opens on top; ui_prov_active() then reports true and the SSH
 * manager + MicroLink stay deferred until the wizard completes. */
void ui_init(void);

/* True while the provisioning wizard covers the screen. */
bool ui_prov_active(void);

/* Device password lock screen: fullscreen, shown while a device password is
 * stored in NVS (prov.c) — on every boot (ui_init) and on wake from sleep via
 * ui_lock_show() (light sleep keeps RAM; deep sleep reboots, covered by the
 * boot check). Consumes all keyboard input until the password is confirmed
 * with Enter; wrong passwords clear the field. Provisioning wizard takes
 * precedence on first boot. */
bool ui_lock_active(void);
void ui_lock_show(void);

/* Open the SSH public-key panel (QR + authorized_keys line) as a centered
 * overlay. No-op if already open. Caller must hold the LVGL lock. */
void ui_show_sshkey(void);

/* Open the host dropdown over pane 0 as a centered overlay. No-op if a
 * dropdown is already open. Caller must hold the LVGL lock. */
void ui_show_host_dropdown(void);

/* UI sim only: split-view demo with two tabs (no SSH); returns the tab
 * count and prints the pane grid size. Content for each tab goes through
 * ui_sim_tab_term(idx) + term_feed(). */
int ui_sim_split_demo(const char *s0, const char *s1);
term_t *ui_sim_tab_term(int idx);

/* Sim-only: force a tab's grid (e.g. deck's 128x36) before feeding. */
void ui_sim_set_grid(int idx, int cols, int rows);

/* Sim-only: step the selected tab's terminal font size (12..20 px, same path
 * as the top-bar −/+ buttons). */
void ui_sim_step_font(int dir);

/* Sim-only: open the tmux session picker with `names` (n entries, no SSH). */
void ui_sim_sessions(const char *const *names, int n);

/* Sim-only: open the kill-confirm panel for `name` over the current screen. */
void ui_sim_kill_confirm(const char *name);

/* Sim-only: add a tab through the real add path (no SSH I/O in the harness)
 * and close the tab at idx through the real close path. */
void ui_sim_add_tab(int pane, const char *sess);
void ui_sim_close_tab(int idx);
/* Drive the scroll key path (dir -1/0/+1, page 0 line / 1 page / 2 Home / 3 End) */
void ui_sim_scroll(int dir, int page);