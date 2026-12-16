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

#include "display.h"

static const char *TAG = "display";
static lv_display_t *s_disp;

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
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 409); /* 40% of 1023 */
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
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