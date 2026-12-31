#pragma once
#include <cassert>
#include <freertos/FreeRTOS.h>

struct StaticSemaphore_t { bool held = false; };
using SemaphoreHandle_t = StaticSemaphore_t*;
namespace fake {
inline bool busy = false;
inline unsigned locks = 0;
}
inline SemaphoreHandle_t xSemaphoreCreateMutexStatic(StaticSemaphore_t* handle) { return handle; }
inline int xSemaphoreTake(SemaphoreHandle_t handle, uint32_t) {
    assert(!handle->held);
    if (fake::busy) return 0;
    handle->held = true;
    ++fake::locks;
    return pdTRUE;
}
inline void xSemaphoreGive(SemaphoreHandle_t handle) {
    assert(handle->held && fake::locks);
    handle->held = false;
    --fake::locks;
}
