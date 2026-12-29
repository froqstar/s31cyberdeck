# Applied AFTER the BMGR board defaults so these win.
# The jc1060f570c board defaults enable freetype + FS adapters (for the vendor
# LVGL demo). This firmware uses embedded bitmap fonts (lv_font_conv output)
# and no filesystem-backed fonts/decoders, so disable them to save flash/RAM.
# CONFIG_ESP_LVGL_ADAPTER_ENABLE_FS is not set
# CONFIG_ESP_LVGL_ADAPTER_ENABLE_FREETYPE is not set
# CONFIG_ESP_LVGL_ADAPTER_ENABLE_DECODER is not set
# CONFIG_ESP_LVGL_ADAPTER_ENABLE_BUTTON is not set
# CONFIG_LV_USE_FREETYPE is not set
# CONFIG_LV_USE_FS_POSIX is not set
# CONFIG_LV_USE_FS_MEMFS is not set
# Tailscale via MicroLink (camm2325/microlink). lwIP/mbedTLS tuning mirrors
# the component's basic_connect example; the component's own sdkconfig.defaults
# are not applied to consumer projects, so the required bits go here.
CONFIG_CYBERDECK_TAILSCALE=y
CONFIG_MBEDTLS_CHACHA20_C=y
CONFIG_MBEDTLS_POLY1305_C=y
CONFIG_MBEDTLS_CHACHAPOLY_C=y
CONFIG_MBEDTLS_HKDF_C=y
CONFIG_LWIP_MAX_SOCKETS=16
CONFIG_LWIP_SO_RCVBUF=y
CONFIG_LWIP_TCPIP_RECVMBOX_SIZE=64
CONFIG_LWIP_TCP_SND_BUF_DEFAULT=32768
CONFIG_LWIP_TCP_WND_DEFAULT=32768
# TLS handshakes to the DERP/control plane can exceed the 5 s task WDT.
CONFIG_ESP_TASK_WDT_TIMEOUT_S=30
# Nearest DERP region for Bronnzell: 4 = Frankfurt (controlplane.tailscale.com/derpmap/default).
CONFIG_ML_DERP_REGION=4
# Small tailnet: shrink the NVS peer cache (24 KiB NVS partition is shared
# with the known-WiFi store; 16 peers ≈ 1.5 KiB blob).
CONFIG_ML_NVS_MAX_PEERS=16
# sys_evt (default event loop) task stack: the WiFi event handlers here run
# deep chains (esp_wifi_connect etc.); IDF default 2304 overflowed on first
# hardware boot (stack protection fault in on_wifi_event).
CONFIG_ESP_SYSTEM_EVENT_TASK_STACK_SIZE=6144
# Skip the boot-time PSRAM memtest: saves seconds of boot; the corruption
# check is traded for startup speed (PSRAM is exercised by normal use anyway).
# CONFIG_SPIRAM_MEMTEST is not set
# QR widget for the tailnet pairing panel (LVGL built-in).
CONFIG_LV_USE_QRCODE=y
# mdi.c (lv_font_conv --format lvgl) uses RLE-compressed glyph bitmaps
# (.bitmap_format = 1); without this LVGL refuses the glyphs -> blank icons.
CONFIG_LV_USE_FONT_COMPRESSED=y
# Perf: -O2 over -Og; LVGL stays out of IRAM (FAST_MEM_USE_IRAM collides
# with lvgl's own .iram1 section attributes -> -Werror=attributes).
# LVGL SW ASM: measured SLOWER (~145 ms/draw vs ~100 with plain C blends),
# off by default.
CONFIG_COMPILER_OPTIMIZATION_PERF=y
# Per-task run-time stats: top-bar CPU load (idle-task share). esp_timer clock.
CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS=y
# OTA over the tailnet (docs/ota-feasibility.md): MicroLink's config HTTPD
# with the firmware-upload endpoint. Bound to the deck's own VPN address
# (tailnet-only, HTTP Basic auth). PATCHED (tools/patch_managed_components.sh):
# empty ML_CONFIG_HTTPD_PASSWORD => auth off, no generated password (tailnet
# membership is the trust boundary, same call as SSH host-key verification).
# POST /api/ota streams the .bin into the inactive bank (chip + SHA-256
# checked); bootloader rollback + ML_OTA_ROLLBACK (default y, 300 s confirm)
# drop an image that cannot rejoin the tailnet. Push: firmware/tools/ota.sh.
CONFIG_ML_ENABLE_CONFIG_HTTPD=y
CONFIG_ML_CONFIG_HTTPD_OTA=y
CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE=y
# Top-bar clock: lwIP SNTP (started explicitly in net.c — IDF 6.1 has no
# LWIP_SNTP_ENABLED Kconfig; the sntp module is compiled but never started
# without esp_netif_sntp_init). Server = pool.ntp.org, set in net.c too.
