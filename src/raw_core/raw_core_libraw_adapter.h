#pragma once

#include "raw_core/raw_core.h"

#include <cstddef>
#include <cstdint>
#include <string>

namespace fasticc::rawcore {

struct RawCoreInputDiagnostics {
    std::uint32_t cfaFilters = 0u;
    std::uint32_t colors = 0u;
    bool classicBayer = false;
    bool cameraWhiteBalanceValid = false;
    bool fallbackWhiteBalanceValid = false;
    bool cameraMatrixUsable = false;
};

struct RawCoreShadowSnapshot {
    bool attempted = false;
    qiewer::raw::RawCoreStatus status = qiewer::raw::RawCoreStatus::Unsupported;
    qiewer::raw::RawCoreResult result;
    std::string detail;
    std::uint64_t captureMicros = 0;
    std::uint64_t coreMicros = 0;
    RawCoreInputDiagnostics input;
};

struct RawCoreProductionSnapshot {
    bool attempted = false;
    qiewer::raw::RawCoreStatus status = qiewer::raw::RawCoreStatus::Unsupported;
    qiewer::raw::RawCoreResult result;
    std::string detail;
    std::uint64_t captureMicros = 0;
    std::uint64_t coreMicros = 0;
    RawCoreInputDiagnostics input;
};

bool IsRawCoreShadowEnabled() noexcept;
bool IsRawCoreLegacyForced() noexcept;
bool IsRawCoreFaultInjectionEnabled() noexcept;
std::uint32_t LibRawSourceOrientation(const void* libRawData) noexcept;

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
bool EncodeRawCoreLegacyBitmapToMemory(qiewer::raw::RawCoreResult& result,
                                      std::uint32_t orientation,
                                      std::vector<unsigned char>& outBitmapBytes) noexcept;
bool WriteRawCoreLegacyBitmap(const std::wstring& outputPath,
                              qiewer::raw::RawCoreResult& result,
                              std::uint32_t orientation = 1u) noexcept;

}  // namespace fasticc::rawcore
