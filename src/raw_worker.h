#pragma once

#include <windows.h>
#include "region_request.h"
#include "raw_orientation.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace fasticc {

enum class RawWorkerFailureKind : std::uint8_t {
    None,
    ProcessFailure,
    OutputFailure,
    StableUnsupported,
};

enum class RawWorkerPreviewSource : std::uint8_t {
    Unknown = 0,
    EmbeddedJpeg,
    LibRawDeveloped,
    WicRawDeveloped,
};

struct RawWorkerResult {
    HRESULT result = E_FAIL;
    bool timedOut = false;
    bool cancelled = false;
    bool usedShellFallback = false;
    RawWorkerFailureKind failureKind = RawWorkerFailureKind::None;
    RawWorkerPreviewSource previewSource = RawWorkerPreviewSource::Unknown;
    UINT containerOrientation = 0u;
    std::uint64_t processCreateMs = 0;
    std::uint64_t workerWaitMs = 0;
    std::uint64_t outputReadMs = 0;
    std::uint64_t totalElapsedMs = 0;
    bool persistentCacheHit = false;
    std::vector<BYTE> encodedPreview;
};

// RAW has explicit preview and full worker paths today, but no true source
// region contract. Region stays false until a backend can honor RegionRequest.
inline constexpr ImageSourceCapabilities RawDecodeCapabilities() noexcept {
    return LegacyFullFrameCapabilities(true);
}

bool IsRawWorkerInvocation(int argc, wchar_t** argv);
int RunRawWorkerInvocation(int argc, wchar_t** argv);
bool ExtractEmbeddedRawPreview(
    const std::wstring& sourcePath,
    UINT requestedEdge,
    std::vector<BYTE>& encodedPreview,
    const std::function<bool()>& shouldCancel = {},
    UINT* actualEdge = nullptr,
    UINT* containerOrientation = nullptr);
RawWorkerResult DecodeRawPreviewIsolated(
    const std::wstring& sourcePath,
    int timeoutMs,
    bool allowShellFallback,
    UINT requestedEdge,
    std::uintmax_t maximumCacheBytes,
    bool backgroundLane,
    const std::function<bool()>& shouldCancel = {});
// A bounded production LibRaw development. This remains in the existing
// isolated RAW worker and deliberately uses LibRaw half-size processing rather
// than performing another full-resolution development then downscaling it.
RawWorkerResult DecodeRawColorDraftIsolated(
    const std::wstring& sourcePath,
    int timeoutMs,
    const std::function<bool()>& shouldCancel = {});
RawWorkerResult DecodeRawFullIsolated(
    const std::wstring& sourcePath,
    int timeoutMs,
    const std::function<bool()>& shouldCancel = {});
std::wstring ReadRawShootingMetadataIsolated(
    const std::wstring& sourcePath, const std::function<bool()>& shouldCancel = {},
    qiewer::raw::RawOrientedDimensions* dimensions = nullptr);
bool ClearRawPreviewCache();

namespace raw_worker_ops {
HRESULT DecodeRawPreviewInMemory(
    const std::wstring& sourcePath,
    bool allowShellFallback,
    UINT requestedEdge,
    std::vector<BYTE>& outBytes,
    RawWorkerPreviewSource& outSource,
    UINT& outContainerOrientation,
    RawWorkerFailureKind& outFailureKind);
HRESULT DecodeRawFullInMemory(
    const std::wstring& sourcePath,
    bool colorDraft,
    std::vector<BYTE>& outBytes,
    RawWorkerPreviewSource& outSource,
    RawWorkerFailureKind& outFailureKind);
bool ReadRawShootingMetadataInMemory(
    const std::wstring& sourcePath,
    std::vector<BYTE>& outBytes);
}  // namespace raw_worker_ops

}  // namespace fasticc
