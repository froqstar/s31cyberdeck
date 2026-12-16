#pragma once
/* Linux shim for freertos/task.h — pthread-backed tasks. */
#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

BaseType_t xTaskCreate(TaskFunction_t pxTaskCode, const char *pcName,
                       uint32_t usStackDepth, void *pvParameters,
                       UBaseType_t uxPriority, TaskHandle_t *pxCreatedTask);
void vTaskDelete(TaskHandle_t xTaskToDelete);
void vTaskDelay(TickType_t xTicksToDelay);
void vTaskGetRunTimeStats(char *pcWriteBuffer);

#ifdef __cplusplus
}
#endif