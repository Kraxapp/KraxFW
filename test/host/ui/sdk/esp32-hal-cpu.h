#pragma once
#include <cstdint>

namespace fake { inline uint32_t cpu = 240; }
inline void setCpuFrequencyMhz(uint32_t mhz) { fake::cpu = mhz; }
