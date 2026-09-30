#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace restore::hardware {
struct HardwareProfile {
    int logical_processors = 0;
    int performance_threads = 0;
    int preferred_threads = 0;
    bool hybrid_cpu = false;
    bool opencl_available = false;
    bool auto_guided_opencl = false;
    bool auto_chroma_opencl = false;
    bool cache_hit = false;
    std::uintptr_t performance_affinity_mask = 0;
    std::string opencl_device;
    std::string fingerprint;
};
// Preserve the previously validated CPU runtime for forced CPU/GPU and parity paths.
const HardwareProfile& initializePerformancePolicy();
bool shouldUseOpenClForGuided(std::size_t pixels);
bool shouldUseOpenClForChroma(std::size_t pixels);
std::string adaptiveBackendLabel();
std::string adaptiveDeviceLabel();
} // namespace restore::hardware
