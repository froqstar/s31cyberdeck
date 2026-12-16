/* USB HID keyboard input: boot-protocol reports from any USB keyboard on the
 * board's HS OTG Type-C port. VBUS is hardwired to USB5V_IN (no switch), and
 * the ESP32-S31 OTG host enumerates LS/FS/HS devices.
 *
 * espressif/usb_host_hid on top of the espressif/usb host library:
 *  - this task installs the host library + HID driver (background task on),
 *    then pumps usb_host_lib_handle_events() until power-off;
 *  - driver callback opens only boot-protocol keyboard interfaces (subclass
 *    0x01 / protocol 0x01), forces BOOT protocol + idle 0, starts reporting;
 *  - interface callback hands each raw 8-byte report to kbd_feed_report().
 */

#include "esp_intr_alloc.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "usb/hid_host.h"
#include "usb/usb_host.h"

#include "kbd.h"
#include "usbkbd.h"

static const char *TAG = "usbkbd";

/* 8 KB: the key path runs queue_cmd → ensure_task → xTaskCreate (+ ESP_LOGE
 * failure path) straight in this task's context; 4 KB overflowed the HW stack
 * guard on the first ensure_task that actually created a task. */
#define USBKBD_TASK_STACK 8192

static void usbkbd_iface_cb(hid_host_device_handle_t handle,
                            const hid_host_interface_event_t event, void *arg)
{
    hid_host_dev_params_t p;
    if (hid_host_device_get_params(handle, &p) != ESP_OK) {
        return;
    }
    switch (event) {
    case HID_HOST_INTERFACE_EVENT_INPUT_REPORT: {
        uint8_t r[8];
        size_t len = 0;
        if (hid_host_device_get_raw_input_report_data(handle, r, sizeof(r), &len) == ESP_OK &&
            len >= sizeof(r)) {
            kbd_feed_report(r);
        }
        break;
    }
    case HID_HOST_INTERFACE_EVENT_DISCONNECTED:
        ESP_LOGI(TAG, "keyboard iface %d disconnected", p.iface_num);
        hid_host_device_close(handle);
        break;
    case HID_HOST_INTERFACE_EVENT_TRANSFER_ERROR:
        ESP_LOGW(TAG, "transfer error on iface %d", p.iface_num);
        break;
    default:
        break;
    }
}

static void usbkbd_dev_cb(hid_host_device_handle_t handle,
                          const hid_host_driver_event_t event, void *arg)
{
    if (event != HID_HOST_DRIVER_EVENT_CONNECTED) {
        return;
    }
    hid_host_dev_params_t p;
    if (hid_host_device_get_params(handle, &p) != ESP_OK) {
        return;
    }
    hid_host_dev_info_t info;
    if (hid_host_get_device_info(handle, &info) == ESP_OK) {
        ESP_LOGI(TAG, "HID %04X:%04X iface %d subclass %02X protocol %02X",
                 info.VID, info.PID, p.iface_num, p.sub_class, p.proto);
    }
    if (p.sub_class != HID_SUBCLASS_BOOT_INTERFACE || p.proto != HID_PROTOCOL_KEYBOARD) {
        return; /* mouse / vendor interfaces: ignore */
    }
    const hid_host_device_config_t cfg = {
        .callback = usbkbd_iface_cb,
        .callback_arg = NULL,
    };
    if (hid_host_device_open(handle, &cfg) != ESP_OK) {
        ESP_LOGE(TAG, "open failed (iface %d)", p.iface_num);
        return;
    }
    esp_err_t e = hid_class_request_set_protocol(handle, HID_REPORT_PROTOCOL_BOOT);
    esp_err_t e2 = hid_class_request_set_idle(handle, 0, 0);
    if (e != ESP_OK || e2 != ESP_OK) {
        ESP_LOGW(TAG, "boot-protocol/idle request failed: %s / %s",
                 esp_err_to_name(e), esp_err_to_name(e2));
    }
    if (hid_host_device_start(handle) != ESP_OK) {
        ESP_LOGE(TAG, "start failed (iface %d)", p.iface_num);
        hid_host_device_close(handle);
    }
}

static void usbkbd_task(void *arg)
{
    const usb_host_config_t host_cfg = {
        .skip_phy_setup = false,
        /* root_port_unpowered=false: hub_root_start() powers the root port at
         * the DWC2 level (no GPIO involved); physical VBUS is hardwired to
         * USB5V_IN. Skipping it (true) leaves the root hub unstarted → no
         * enumeration. */
        .intr_flags = ESP_INTR_FLAG_LOWMED,
    };
    if (usb_host_install(&host_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "usb_host_install failed — USB keyboard disabled");
        vTaskDelete(NULL);
        return;
    }
    const hid_host_driver_config_t hid_cfg = {
        .create_background_task = true,
        .task_priority = 5,
        .stack_size = USBKBD_TASK_STACK,
        .callback = usbkbd_dev_cb,
        .callback_arg = NULL,
    };
    if (hid_host_install(&hid_cfg) != ESP_OK) {
        ESP_LOGE(TAG, "hid_host_install failed — USB keyboard disabled");
        usb_host_uninstall();
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "USB HID keyboard host up (HS OTG port)");
    uint32_t flags;
    while (1) {
        usb_host_lib_handle_events(portMAX_DELAY, &flags);
    }
}

void usbkbd_start(void)
{
    if (xTaskCreate(usbkbd_task, "usbkbd", USBKBD_TASK_STACK, NULL, 2, NULL) != pdPASS) {
        ESP_LOGE(TAG, "usbkbd task create failed — USB keyboard disabled");
    }
}