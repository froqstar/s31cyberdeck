#pragma once
/* Linux shim for freertos/idf_additions.h — sshmgr includes it for the
 * FreeRTOS API; everything it uses lives in the base headers below. */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"

/* ESP-IDF task-with-caps API: same as the base task calls, the memory
 * capability only picks the allocation source — the shim ignores it. */
#define xTaskCreateWithCaps(fn, name, stack, arg, prio, out, caps) \
    xTaskCreate((fn), (name), (stack), (arg), (prio), (out))
#define vTaskDeleteWithCaps(t) vTaskDelete((t))