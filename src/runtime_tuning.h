#pragma once

#include "region_request.h"
#include "resource_budget.h"

#include <cstddef>

namespace fasticc::runtime {

inline constexpr double kSequenceBufferSeconds = 3.0;
inline constexpr std::size_t kMaximumCacheMegabytes = 768;
// RAW speculative work is intentionally one-file-ahead only. Full/native RAW
// rendering belongs to the current target and must not compete with N+2..N+4.
inline constexpr std::size_t kRawPrefetchAhead = 1;
// Normal folder browsing still uses one raster lane. Two extra raster lanes
// wake for sequence proxies and explicitly foreground thumbnail walls, allowing
// those short visible bursts to fill in parallel without making ordinary
// speculative browsing more aggressive.
inline constexpr std::size_t kSequenceRasterPrefetchWorkerCount = 3;
inline constexpr std::size_t kRawCacheMegabytes = 1024;
inline constexpr int kRawBackgroundTimeoutMs = 1800;
inline constexpr int kRawForegroundTimeoutMs = 3200;
inline constexpr int kUndoSteps = 20;

} // namespace fasticc::runtime
