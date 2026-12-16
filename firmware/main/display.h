#pragma once

#include "esp_err.h"

/* Board display (BMGR display_lcd, generic RGB 1024x600) + LVGL adapter +
 * backlight (LEDC ch1 / GPIO52). Call before any LVGL use. */
esp_err_t display_init(void);

/* Backlight brightness in percent (10..100, default 40), persisted in NVS.
 * set clamps, step moves by 10 in one direction. No-ops when the backlight
 * device is absent. */
int display_brightness_pct(void);
void display_set_brightness_pct(int pct);
void display_step_brightness(int dir);

/* Take/release the LVGL lock around UI mutations from non-LVGL tasks. */
bool lvgl_display_lock(int timeout_ms);
void lvgl_display_unlock(void);