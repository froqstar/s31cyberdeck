/* Board display bring-up for JC1060F570C (ESP32-S31).
 * Pattern: Guition board_init example + their LVGL example (display.c),
 * trimmed to this board: generic RGB panel + GT911 touch (I2C), no audio/SD
 * init. Backlight = LEDC channel 1 (board yaml: gpio 52, 10-bit, 20 kHz),
 * duty 40% by default. Touch -> LVGL pointer indev (buttons/tabs/text fields
 * clickable; keyboard still the text-input path). */

#include <string.h>

#include "sdkconfig.h"
#include "esp_attr.h"
#include "esp_board_manager.h"
#include "esp_board_manager_includes.h"
#include "esp_check.h"
#include "esp_err.h"
#include "driver/ledc.h"
#include "esp_log.h"
#include "esp_lv_adapter.h"
#include "nvs_flash.h"

#include "display.h"

static const char *TAG = "display";
static lv_display_t *s_disp;

/* Backlight: LEDC ch1, 10-bit duty (board yaml: gpio 52, 20 kHz). */
#define BL_MAX_DUTY 1023
#define BL_MIN_PCT 10
#define BL_STEP_PCT 10
/* Persisted across boots: NVS namespace "bl", key "pct" (u8, percent). */
#define BL_NS "bl"
#define BL_KEY "pct"
static int s_bl_pct = 40; /* default: full duty adds load on a USB-only supply */
static bool s_bl_ready;

static void bl_nvs_load(void)
{
    nvs_handle_t h;
    if (nvs_open(BL_NS, NVS_READONLY, &h) == ESP_OK) {
        uint8_t p = 0;
        if (nvs_get_u8(h, BL_KEY, &p) == ESP_OK && p >= BL_MIN_PCT && p <= 100) {
            s_bl_pct = p;
        }
        nvs_close(h);
    }
}

static void bl_nvs_save(void)
{
    nvs_handle_t h;
    if (nvs_open(BL_NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_set_u8(h, BL_KEY, (uint8_t)s_bl_pct);
        nvs_commit(h);
        nvs_close(h);
    }
}

esp_err_t display_init(void)
{
    if (s_disp) {
        return ESP_ERR_INVALID_STATE;
    }

    ESP_RETURN_ON_ERROR(esp_board_manager_init_device_by_name("display_lcd"), TAG, "display_lcd init");

    dev_display_lcd_handles_t *lcd = NULL;
    dev_display_lcd_config_t *lcd_cfg = NULL;
    ESP_RETURN_ON_ERROR(esp_board_manager_get_device_handle("display_lcd", (void **)&lcd), TAG, "handles");
    ESP_RETURN_ON_ERROR(esp_board_manager_get_device_config("display_lcd", (void **)&lcd_cfg), TAG, "config");
    ESP_RETURN_ON_FALSE(lcd && lcd->panel_handle && lcd_cfg, ESP_ERR_INVALID_STATE, TAG, "LCD not ready");

    if (strncmp(lcd_cfg->sub_type, ESP_BOARD_DEVICE_LCD_SUB_TYPE_RGB, 3) != 0) {
        ESP_LOGE(TAG, "unexpected LCD sub_type '%s' (expected rgb)", lcd_cfg->sub_type);
        return ESP_ERR_NOT_SUPPORTED;
    }

    esp_lv_adapter_display_config_t dc =
        ESP_LV_ADAPTER_DISPLAY_RGB_DEFAULT_CONFIG(lcd->panel_handle, lcd->io_handle,
                                                 lcd_cfg->lcd_width, lcd_cfg->lcd_height,
                                                 ESP_LV_ADAPTER_ROTATE_0);
    dc.profile.use_psram = true;
    dc.profile.buffer_height = lcd_cfg->lcd_height;
    /* DOUBLE_DIRECT: render only dirty regions in place into the back panel FB
     * (PSRAM, scanned out directly by the RGB DMA — bounce_buffer_size_px=0),
     * flip on vsync. No full-screen re-render (DOUBLE_FULL/FULL cost ~340 ms
     * software render/frame, lvgl ~92% core0 during btop) and no strip→FB copy
     * (DOUBLE_PARTIAL corrupts: copy races the scanout). */
    dc.tear_avoid_mode = ESP_LV_ADAPTER_TEAR_AVOID_MODE_DOUBLE_DIRECT;

    esp_lv_adapter_config_t ac = ESP_LV_ADAPTER_DEFAULT_CONFIG();
    /* 16 KB in PSRAM: the lv_draw_image path (glyph bitmap cache) overflows
     * the 8 KB internal default — overflow corrupts adjacent heap (tlsf
     * crash on btop load). Adapter falls back to internal if PSRAM is short. */
    ac.stack_in_psram = true;
    ac.task_stack_size = 16 * 1024;
    /* Core 1: lwIP/wifi run on core 0; isolating the render task keeps its
     * cache/PSRAM-bus usage away from packet processing. */
    ac.task_core_id = 1;
    ESP_RETURN_ON_ERROR(esp_lv_adapter_init(&ac), TAG, "adapter init");
    s_disp = esp_lv_adapter_register_display(&dc);
    if (!s_disp) {
        esp_lv_adapter_deinit();
        return ESP_ERR_NO_MEM;
    }
    ESP_RETURN_ON_ERROR(esp_lv_adapter_start(), TAG, "adapter start");

    /* Backlight on: BMGR configured LEDC ch1 per the board yaml. Duty 40%
     * (409/1023, 10-bit) — full duty adds load on a USB-only supply. */
    if (esp_board_manager_check_name("lcd_brightness")) {
        ESP_RETURN_ON_ERROR(esp_board_manager_init_device_by_name("lcd_brightness"), TAG, "backlight init");
        bl_nvs_load();
        s_bl_ready = true;
        display_set_brightness_pct(s_bl_pct);
    }

    /* Touch: GT911 over I2C (BMGR device lcd_touch) -> LVGL pointer indev.
     * Controller range == panel range (1024x600), so scale is 1:1. No INT
     * GPIO -> the adapter polls the controller on every LVGL scan. */
    if (esp_board_manager_check_name("lcd_touch")) {
        ESP_RETURN_ON_ERROR(esp_board_manager_init_device_by_name("lcd_touch"), TAG, "touch init");
        dev_lcd_touch_handles_t *tp = NULL;
        ESP_RETURN_ON_ERROR(esp_board_manager_get_device_handle("lcd_touch", (void **)&tp), TAG, "touch handles");
        ESP_RETURN_ON_FALSE(tp && tp->touch_handle, ESP_ERR_INVALID_STATE, TAG, "touch not ready");
        esp_lv_adapter_touch_config_t tc = ESP_LV_ADAPTER_TOUCH_DEFAULT_CONFIG(s_disp, tp->touch_handle);
        ESP_RETURN_ON_FALSE(esp_lv_adapter_register_touch(&tc), ESP_ERR_NO_MEM, TAG, "touch indev");
        ESP_LOGI(TAG, "touch indev registered");
    }

    ESP_LOGI(TAG, "display up: %dx%d rgb565", lcd_cfg->lcd_width, lcd_cfg->lcd_height);
    return ESP_OK;
}

bool lvgl_display_lock(int timeout_ms)
{
    return esp_lv_adapter_lock(timeout_ms) == ESP_OK;
}

void lvgl_display_unlock(void)
{
    esp_lv_adapter_unlock();
}

int display_brightness_pct(void)
{
    return s_bl_pct;
}

void display_set_brightness_pct(int pct)
{
    if (pct < BL_MIN_PCT) {
        pct = BL_MIN_PCT;
    }
    if (pct > 100) {
        pct = 100;
    }
    s_bl_pct = pct;
    if (!s_bl_ready) {
        return;
    }
    /* plain set+update (NOT ledc_set_duty_and_update: that is the fade API and
     * needs ledc_fade_func_install, which nothing here calls -> ESP_FAIL).
     * Single writer: LVGL callbacks on the adapter task. */
    esp_err_t err = ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1,
                                  (uint32_t)pct * BL_MAX_DUTY / 100);
    if (err == ESP_OK) {
        err = ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
    }
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "bl duty %d%% rejected: %s", pct, esp_err_to_name(err));
    }
    bl_nvs_save();
}

void display_step_brightness(int dir)
{
    display_set_brightness_pct(s_bl_pct + dir * BL_STEP_PCT);
}