#pragma once

#include "esp_err.h"

/* Board display (BMGR display_lcd, generic RGB 1024x600) + LVGL adapter +
 * backlight (LEDC ch1 / GPIO52). Call before any LVGL use. */
esp_err_t display_init(void);

/* Take/release the LVGL lock around UI mutations from non-LVGL tasks. */
bool lvgl_display_lock(int timeout_ms);
void lvgl_display_unlock(void);