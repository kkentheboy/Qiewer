#pragma once

#include <windows.h>
#include "region_request.h"
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace fasticc {

struct RawWorkerResult {
    HRESULT result = E_FAIL;
    bool timedOut = false;
    bool cancelled = false;
    bool usedShellFallback = false;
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
    UINT* actualEdge = nullptr);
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
bool ClearRawPreviewCache();

}  // namespace fasticc
