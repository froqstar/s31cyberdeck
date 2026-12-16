#pragma once
/* Linux shim for esp_heap_caps.h — plain malloc; PSRAM caps are no-ops. */
#include <stdint.h>
#include <stdlib.h>

#define MALLOC_CAP_8BIT 0u
#define MALLOC_CAP_16BIT 0u
#define MALLOC_CAP_32BIT 0u
#define MALLOC_CAP_INTERNAL 0u
#define MALLOC_CAP_SPIRAM 0u
#define MALLOC_CAP_DEFAULT 0u

static inline void *heap_caps_malloc(size_t size, uint32_t caps)
{
    (void)caps;
    return malloc(size);
}

static inline void *heap_caps_realloc(void *ptr, size_t size, uint32_t caps)
{
    (void)caps;
    return realloc(ptr, size);
}

static inline void heap_caps_free(void *ptr)
{
    free(ptr);
}

/* Variadic "prefer" allocator: cap list is ignored, just malloc. */
static inline void *heap_caps_malloc_prefer(size_t size, size_t num, ...)
{
    (void)num;
    return malloc(size);
}

static inline size_t heap_caps_get_free_size(uint32_t caps)
{
    (void)caps;
    return 0;
}

static inline size_t heap_caps_get_total_size(uint32_t caps)
{
    (void)caps;
    return 0;
}