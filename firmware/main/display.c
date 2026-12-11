/* Board display bring-up for JC1060F570C (ESP32-S31).
 * Pattern: Guition board_init example + their LVGL example (display.c),
 * trimmed to this board: generic RGB panel, no touch (keyboard-only deck),
 * no audio/SD init. Backlight = LEDC channel 1 (board yaml: gpio 52, 10-bit,
 * 20 kHz), duty 0 by default → we raise it to full here. */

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

    esp_lv_adapter_config_t ac = ESP_LV_ADAPTER_DEFAULT_CONFIG();
    ac.stack_in_psram = false;
    ESP_RETURN_ON_ERROR(esp_lv_adapter_init(&ac), TAG, "adapter init");
    s_disp = esp_lv_adapter_register_display(&dc);
    if (!s_disp) {
        esp_lv_adapter_deinit();
        return ESP_ERR_NO_MEM;
    }
    ESP_RETURN_ON_ERROR(esp_lv_adapter_start(), TAG, "adapter start");

    /* Backlight on: BMGR configured LEDC ch1 per the board yaml; raise duty. */
    if (esp_board_manager_check_name("lcd_brightness")) {
        ESP_RETURN_ON_ERROR(esp_board_manager_init_device_by_name("lcd_brightness"), TAG, "backlight init");
        ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1, 1023); /* 10-bit */
        ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_1);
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