#include "MemoryStats.hpp"
#include "LoopMeter.hpp"

#include <Arduino.h>
#include <esp_chip_info.h>
#include <esp_heap_caps.h>
#include <esp_system.h>
#include <esp_ota_ops.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>

namespace krax {

namespace {
LoadStats g_load{};
LoopMeter meter;
} // namespace

uint32_t currentFreeHeap() {
    return heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void recordLoopTick(uint32_t startUs, uint32_t endUs) {
    meter.record(startUs, endUs, g_load);
}

void recordVmLoad(bool active, uint32_t gasUsed, uint32_t peakGas, uint32_t frameUs, uint8_t loadPct) {
    g_load.vmActive = active;
    g_load.vmGasUsed = gasUsed;
    g_load.vmPeakGas = peakGas;
    g_load.vmFrameUs = frameUs;
    g_load.vmLoadPct = loadPct > 100u ? 100u : loadPct;
}

void clearVmLoad() {
    g_load.vmActive = false;
    g_load.vmLoadPct = 0;
    g_load.vmGasUsed = 0;
    g_load.vmPeakGas = 0;
    g_load.vmFrameUs = 0;
}

const LoadStats& currentLoadStats() {
    return g_load;
}

MemorySnapshot captureMemorySnapshot() {
    MemorySnapshot s{};
    esp_chip_info_t info{};
    esp_chip_info(&info);

    s.freeHeap = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s.totalHeap = heap_caps_get_total_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s.minFreeHeap = heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s.maxAllocBlock = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    s.flashSize = ESP.getFlashChipSize();
    // getFreeSketchSpace() returns the capacity of the next OTA slot.
    static const auto* running = esp_ota_get_running_partition();
    static const uint32_t used = ESP.getSketchSize();
    s.sketchUsed = used;
    s.sketchFree = running && running->size > used ? running->size - used : 0;
    s.cpuFreqMhz = ESP.getCpuFreqMHz();
    s.psramSize = ESP.getPsramSize();
    s.stackFreeBytes = static_cast<uint32_t>(uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t));
    s.chipCores = info.cores;
    s.chipRevision = info.revision;
    s.chipModel = ESP.getChipModel();
    s.uptimeSec = static_cast<uint32_t>(esp_timer_get_time() / 1000000);
    return s;
}

} // namespace krax
