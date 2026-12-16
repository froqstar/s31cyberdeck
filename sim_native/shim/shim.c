/* Linux shim implementation: FreeRTOS queues (pthread ring buffer) + tasks
 * (pthreads). Only the API subset used by sshmgr.c is provided. */
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    pthread_mutex_t m;
    pthread_cond_t cv;
    uint8_t *ring;
    uint32_t item_size;
    uint32_t cap;
    uint32_t count;
    uint32_t head; /* write index */
    uint32_t tail; /* read index */
} shim_queue_t;

static shim_queue_t *q_from(QueueHandle_t h)
{
    return (shim_queue_t *)h;
}

QueueHandle_t xQueueCreate(UBaseType_t len, UBaseType_t item_size)
{
    shim_queue_t *q = calloc(1, sizeof(*q));
    if (!q) {
        return NULL;
    }
    q->ring = calloc(len ? len : 1, item_size ? item_size : 1);
    q->item_size = item_size ? item_size : 1;
    q->cap = len ? len : 1;
    pthread_mutex_init(&q->m, NULL);
    pthread_cond_init(&q->cv, NULL);
    return (QueueHandle_t)q;
}

/* Static variant: the caller-provided storage is ignored (a test harness),
 * so the queue is malloc'd internally. The storage the caller allocated is
 * leaked — a few KB, acceptable for a simulation. */
QueueHandle_t xQueueCreateStatic(UBaseType_t len, UBaseType_t item_size,
                                 uint8_t *pucQueueStorage, StaticQueue_t *pxQueueBuffer)
{
    (void)pucQueueStorage;
    (void)pxQueueBuffer;
    return xQueueCreate(len, item_size);
}

static void abs_after_ms(struct timespec *ts, uint32_t ms)
{
    clock_gettime(CLOCK_REALTIME, ts);
    ts->tv_sec += (time_t)(ms / 1000);
    ts->tv_nsec += (long)(ms % 1000) * 1000000L;
    if (ts->tv_nsec >= 1000000000L) {
        ts->tv_sec += 1;
        ts->tv_nsec -= 1000000000L;
    }
}

BaseType_t xQueueSend(QueueHandle_t h, const void *item, TickType_t timeout)
{
    shim_queue_t *q = q_from(h);
    if (!q) {
        return pdFAIL;
    }
    pthread_mutex_lock(&q->m);
    while (q->count == q->cap) {
        if (timeout == 0) {
            pthread_mutex_unlock(&q->m);
            return pdFALSE;
        }
        if (timeout == portMAX_DELAY) {
            pthread_cond_wait(&q->cv, &q->m);
        } else {
            struct timespec ts;
            abs_after_ms(&ts, (uint32_t)timeout);
            int rc = pthread_cond_timedwait(&q->cv, &q->m, &ts);
            if (rc != 0) { /* ETIMEDOUT: honor the timeout like FreeRTOS */
                pthread_mutex_unlock(&q->m);
                return pdFALSE;
            }
        }
    }
    memcpy(q->ring + (size_t)q->head * q->item_size, item, q->item_size);
    q->head = (q->head + 1) % q->cap;
    q->count++;
    pthread_cond_signal(&q->cv);
    pthread_mutex_unlock(&q->m);
    return pdTRUE;
}

BaseType_t xQueueReceive(QueueHandle_t h, void *buf, TickType_t timeout)
{
    shim_queue_t *q = q_from(h);
    if (!q) {
        return pdFAIL;
    }
    pthread_mutex_lock(&q->m);
    while (q->count == 0) {
        if (timeout == 0) {
            pthread_mutex_unlock(&q->m);
            return pdFALSE;
        }
        if (timeout == portMAX_DELAY) {
            pthread_cond_wait(&q->cv, &q->m);
        } else {
            struct timespec ts;
            abs_after_ms(&ts, (uint32_t)timeout);
            int rc = pthread_cond_timedwait(&q->cv, &q->m, &ts);
            if (rc != 0) { /* ETIMEDOUT: honor the timeout like FreeRTOS */
                pthread_mutex_unlock(&q->m);
                return pdFALSE;
            }
        }
    }
    memcpy(buf, q->ring + (size_t)q->tail * q->item_size, q->item_size);
    q->tail = (q->tail + 1) % q->cap;
    q->count--;
    pthread_cond_signal(&q->cv);
    pthread_mutex_unlock(&q->m);
    return pdTRUE;
}

UBaseType_t uxQueueMessagesWaiting(QueueHandle_t h)
{
    shim_queue_t *q = q_from(h);
    if (!q) {
        return 0;
    }
    pthread_mutex_lock(&q->m);
    uint32_t n = q->count;
    pthread_mutex_unlock(&q->m);
    return (UBaseType_t)n;
}

/* ---------- tasks ---------- */

typedef struct {
    TaskFunction_t fn;
    void *arg;
} task_arg_t;

static void *task_trampoline(void *p)
{
    task_arg_t *a = (task_arg_t *)p;
    TaskFunction_t fn = a->fn;
    void *arg = a->arg;
    free(a);
    fn(arg);
    return NULL;
}

BaseType_t xTaskCreate(TaskFunction_t fn, const char *name, uint32_t stack,
                       void *arg, UBaseType_t prio, TaskHandle_t *out)
{
    (void)name;
    (void)stack;
    (void)prio;
    pthread_t *pt = malloc(sizeof(pthread_t));
    if (!pt) {
        return pdFAIL;
    }
    task_arg_t *a = malloc(sizeof(*a));
    if (!a) {
        free(pt);
        return pdFAIL;
    }
    a->fn = fn;
    a->arg = arg;
    if (pthread_create(pt, NULL, task_trampoline, a) != 0) {
        free(pt);
        free(a);
        return pdFAIL;
    }
    if (out) {
        *out = (TaskHandle_t)pt;
    }
    return pdPASS;
}

void vTaskDelete(TaskHandle_t t)
{
    (void)t;
    pthread_exit(NULL);
}

void vTaskDelay(TickType_t ticks)
{
    /* ticks == ms in this shim */
    if (ticks == portMAX_DELAY) {
        for (;;) {
            sleep(1);
        }
    }
    usleep((useconds_t)ticks * 1000u);
}

/* Run-time stats shim: idle counters grow with wall time => ui.c computes
 * ~0% load (the deck's render loop is the only real work here). */
void vTaskGetRunTimeStats(char *buf)
{
    static int64_t last_us;
    static unsigned long long idle_us;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    int64_t now = (int64_t)ts.tv_sec * 1000000LL + ts.tv_nsec / 1000;
    if (last_us) {
        idle_us += (unsigned long long)(now - last_us);
    }
    last_us = now;
    snprintf(buf, 2048, "IDLE0\t%llu\t\t 100.00 %%\nIDLE1\t%llu\t\t 100.00 %%\n",
             idle_us, idle_us);
}