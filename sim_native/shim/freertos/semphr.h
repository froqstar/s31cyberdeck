#pragma once
/* Linux shim for freertos/semphr.h — mutexes over pthreads (sshmgr host list,
 * net scan cache). Single-process sim; blocking take/give only. */
#include <pthread.h>
#include <stdlib.h>

typedef pthread_mutex_t *SemaphoreHandle_t;

static inline SemaphoreHandle_t xSemaphoreCreateMutex(void)
{
    pthread_mutex_t *m = malloc(sizeof(*m));
    if (!m) {
        return NULL;
    }
    pthread_mutex_init(m, NULL);
    return m;
}

static inline int xSemaphoreTake(SemaphoreHandle_t s, TickType_t ticks)
{
    (void)ticks;
    return s && pthread_mutex_lock(s) == 0 ? pdTRUE : pdFALSE;
}

static inline int xSemaphoreGive(SemaphoreHandle_t s)
{
    return s && pthread_mutex_unlock(s) == 0 ? pdTRUE : pdFALSE;
}