/* Perf measurement instrumentation (CONFIG_CYBERDECK_PERF). One stats task:
 * every 5 s log display fps (adapter counters), internal/PSRAM heap free+min
 * and terminal feed throughput. Line format (grep "PERF"):
 *   PERF fps=<f> int_free=<B> int_min=<B> psr_free=<B> psr_min=<B> feed=<B/s>
 * Feed bytes counted in term_feed via perf_feed_count (cheap counter). */

#include "perf.h"

#if CONFIG_CYBERDECK_PERF

#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#if CONFIG_ESP_LVGL_ADAPTER_ENABLE_FPS_STATS
#include "esp_lv_adapter.h"
#endif

static const char *TAG = "PERF";

static atomic_int s_feed_bytes;
static atomic_llong s_draw_us, s_draw_n;

void perf_feed_count(int len)
{
    atomic_fetch_add_explicit(&s_feed_bytes, len, memory_order_relaxed);
}

int64_t perf_feed_take(void)
{
    return atomic_exchange_explicit(&s_feed_bytes, 0, memory_order_relaxed);
}

void perf_draw_accum(int64_t us)
{
    atomic_fetch_add_explicit(&s_draw_us, us, memory_order_relaxed);
    atomic_fetch_add_explicit(&s_draw_n, 1, memory_order_relaxed);
}

void perf_draw_take(int64_t *us, int64_t *n)
{
    *us = atomic_exchange_explicit(&s_draw_us, 0, memory_order_relaxed);
    *n = atomic_exchange_explicit(&s_draw_n, 0, memory_order_relaxed);
}

static atomic_llong s_calls[PERF_C_N];

void perf_call_count(int which)
{
    atomic_fetch_add_explicit(&s_calls[which], 1, memory_order_relaxed);
}

void perf_call_take(int64_t out[PERF_C_N])
{
    for (int i = 0; i < PERF_C_N; i++) {
        out[i] = atomic_exchange_explicit(&s_calls[i], 0, memory_order_relaxed);
    }
}

static void stats_task(void *arg)
{
    for (;;) {
        int64_t b = perf_feed_take();
        int64_t dus = 0, dn = 0;
        perf_draw_take(&dus, &dn);
        int64_t cc[PERF_C_N];
        perf_call_take(cc);
#if CONFIG_ESP_LVGL_ADAPTER_ENABLE_FPS_STATS
        uint32_t fps = 0;
        esp_lv_adapter_get_fps(NULL, &fps); /* NULL = default display */
#else
        uint32_t fps = 0;
#endif
        ESP_LOGI(TAG,
                 "fps=%u int_free=%u int_min=%u int_largest=%u psr_free=%u "
                 "psr_min=%u feed=%lld draw_avg=%lldus draws=%lld/s "
                 "rect=%lld label=%lld proc=%lld run=%lld",
                 (unsigned)fps,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM),
                 (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM),
                 (long long)(b / 5),
                 (long long)(dn ? dus / dn : 0),
                 (long long)(dn / 5),
                 (long long)cc[PERF_C_RECT], (long long)cc[PERF_C_LABEL],
                 (long long)cc[PERF_C_PROC], (long long)cc[PERF_C_RUN]);
        /* Per-task CPU (one 5 s window; counters reset per call). Log the
         * hogs: where the 100% actually goes. */
        {
            static char rtbuf[2048];
            rtbuf[0] = '\0';
            vTaskGetRunTimeStats(rtbuf);
            ESP_LOGW(TAG, "TASKCPU raw len=%u [%s]", (unsigned)strlen(rtbuf), rtbuf);
            for (char *line = strtok(rtbuf, "\r\n"); line;
                 line = strtok(NULL, "\r\n")) {
                char *tab = strchr(line, '\t');
                if (!tab) {
                    continue;
                }
                *tab = '\0';
                char *pct_s = strrchr(line, '\t');
                int pct = pct_s ? atoi(pct_s + 1) : 0;
                if (pct >= 2 && strncmp(line, "IDLE", 4) != 0) {
                    ESP_LOGI(TAG, "TASKCPU %s %d%%", line, pct);
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(5000));
    }
}

void perf_init(void)
{
#if CONFIG_ESP_LVGL_ADAPTER_ENABLE_FPS_STATS
    esp_lv_adapter_fps_stats_enable(NULL, true);
#endif
    xTaskCreate(stats_task, "perf", 4096, NULL, 3, NULL);
}

#else /* !CONFIG_CYBERDECK_PERF */

void perf_init(void) {}
void perf_feed_count(int len) {}
int64_t perf_feed_take(void) { return 0; }
void perf_draw_accum(int64_t us) {}
void perf_draw_take(int64_t *us, int64_t *n) { *us = 0; *n = 0; }
void perf_call_count(int which) {}
void perf_call_take(int64_t out[PERF_C_N]) {}

#endif
