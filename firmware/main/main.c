/* Cyberdeck firmware entry point.
 *
 * Boot order: NVS → network (WiFi STA + known networks) → display (BMGR
 * devices, LVGL adapter, backlight) → UI → keyboard → SSH manager.
 * See ../README.md and ../UI.md.
 */

#include "esp_log.h"
#include "nvs_flash.h"

#include <stdlib.h>
#include <time.h>

#include "display.h"
#include "kbd.h"
#include "ml.h"
#include "net.h"
#include "perf.h"
#include "prov.h"
#include "sshmgr.h"
#include "ui.h"

static const char *TAG = "main";

void app_main(void)
{
    esp_err_t ret = nvs_flash_init();
    if (ret == ESP_ERR_NVS_NO_FREE_PAGES || ret == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_LOGW(TAG, "NVS corrupt, erasing");
        ESP_ERROR_CHECK(nvs_flash_erase());
        ESP_ERROR_CHECK(nvs_flash_init());
    }

    prov_init();
    /* Local timezone for the top-bar clock (lwIP SNTP sets UTC system time;
     * newlib applies TZ on localtime). Germany: CET, EU DST rules. */
    setenv("TZ", "CET-2CEST,M3.5.0/2,M10.5.0/3", 1);
    tzset();
    ESP_ERROR_CHECK(net_init());
    ESP_ERROR_CHECK(display_init());

    ui_init();
    kbd_start();

    if (ui_prov_active()) {
        /* First-boot wizard: SSH manager + MicroLink start once the tailnet
         * has been joined (the wizard needs the provisioned device name). */
        ESP_LOGI(TAG, "provisioning required — SSH/MicroLink deferred");
    } else {
        sshm_init();
        ml_init();
    }

    perf_init();
    ESP_LOGI(TAG, "cyberdeck up");
}