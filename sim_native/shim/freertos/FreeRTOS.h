#pragma once
/* Linux shim for freertos/FreeRTOS.h — types + constants used by sshmgr/term. */
#include <stdint.h>
#include <stdlib.h>

typedef uint32_t TickType_t;
typedef int BaseType_t;
typedef unsigned int UBaseType_t;

#define pdTRUE ((BaseType_t)1)
#define pdFALSE ((BaseType_t)0)
#define pdPASS ((BaseType_t)1)
#define pdFAIL ((BaseType_t)0)

#define portMAX_DELAY ((TickType_t)0xFFFFFFFFu)
#define portTICK_PERIOD_MS ((TickType_t)1)

/* ticks == ms in this shim */
#define pdMS_TO_TICKS(ms) ((TickType_t)(ms))

typedef void *QueueHandle_t;
typedef void *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);

/* Complete enough for sizeof() in xQueueCreateStatic callers. */
typedef struct {
    uint32_t opaque[16];
} StaticQueue_t;
typedef StaticQueue_t StaticSemaphore_t;