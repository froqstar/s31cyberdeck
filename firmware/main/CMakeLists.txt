idf_component_register(
    SRCS
        "main.c"
        "ml.c"
        "display.c"
        "net.c"
        "kbd.c"
        "usbkbd.c"
        "prov.c"
        "sess.c"
        "perf.c"
        "term.c"
        "sshmgr.c"
        "sshkey.c"
        "ui.c"
        "fonts/mdi.c"
        "fonts/mdi_big.c"
        "fonts/spleen12.c"
        "fonts/spleen14.c"
        "fonts/spleen16.c"
        "fonts/spleen18.c"
        "fonts/spleen20.c"
    INCLUDE_DIRS "."
    REQUIRES
        microlink
        esp_board_manager
        esp_lvgl_adapter
        lvgl
        libssh
        esp_wifi
        nvs_flash
        esp_netif
        esp_event
        esp_adc
        esp_driver_uart
        esp_driver_ledc
        esp_timer
        usb
        usb_host_hid
)

# lv_font_conv --format lvgl output includes "lvgl.h" when this is defined.
idf_build_set_property(COMPILE_DEFINITIONS "LV_LVGL_H_INCLUDE_SIMPLE" APPEND)