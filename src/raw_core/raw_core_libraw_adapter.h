#pragma once

#include "raw_core/raw_core.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace fasticc::rawcore {

struct RawCoreShadowSnapshot {
    bool attempted = false;
    qiewer::raw::RawCoreStatus status = qiewer::raw::RawCoreStatus::Unsupported;
    qiewer::raw::RawCoreResult result;
    std::string detail;
    std::uint64_t captureMicros = 0;
    std::uint64_t coreMicros = 0;
};

struct RawCoreProductionSnapshot {
    bool attempted = false;
    qiewer::raw::RawCoreStatus status = qiewer::raw::RawCoreStatus::Unsupported;
    qiewer::raw::RawCoreResult result;
    std::string detail;
    std::uint64_t captureMicros = 0;
    std::uint64_t coreMicros = 0;
};

bool IsRawCoreShadowEnabled() noexcept;
bool IsRawCoreLegacyForced() noexcept;
bool IsRawCoreFaultInjectionEnabled() noexcept;

void RunRawCoreShadow(const void* libRawData, RawCoreShadowSnapshot& snapshot) noexcept;
void CompleteRawCoreShadow(
    const std::wstring& sourcePath,
    const RawCoreShadowSnapshot& snapshot,
    std::uint32_t legacyWidth,
    std::uint32_t legacyHeight,
    std::uint32_t legacyColors,
    std::uint32_t legacyBits,
    const unsigned char* legacyData,
    std::size_t legacyDataSize) noexcept;

void RunRawCoreProduction(const void* libRawData, RawCoreProductionSnapshot& snapshot) noexcept;
bool WriteRawCoreLegacyBitmap(const std::wstring& outputPath,
                              qiewer::raw::RawCoreResult& result,
                              std::uint32_t orientation = 1u) noexcept;

}  // namespace fasticc::rawcore
