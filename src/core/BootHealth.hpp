#pragma once

#include <cstdint>

namespace krax {

struct BootHealth {
    const char* runningSlot = "";
    const char* bootSlot = "";
    const char* lastInvalidSlot = "";
    const char* imageState = "unknown";
    const char* resetReason = "unknown";
    char elfSha256[65]{};
    uint32_t updateCapacity = 0;
    bool pending = false;
    bool ready = false;
    bool confirmedNow = false;
};

const BootHealth& bootHealth();
// Called only after the kernel has rendered Home and completed its first tick,
// or immediately after a fatal HAL failure.
bool finishStartup(bool kernelReady);

} // namespace krax
