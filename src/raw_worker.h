#pragma once

#include <windows.h>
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

bool IsRawWorkerInvocation(int argc, wchar_t** argv);
int RunRawWorkerInvocation(int argc, wchar_t** argv);
bool ExtractEmbeddedRawPreview(
    const std::wstring& sourcePath,
    UINT requestedEdge,
    std::vector<BYTE>& encodedPreview,
    const std::function<bool()>& shouldCancel = {});
RawWorkerResult DecodeRawPreviewIsolated(
    const std::wstring& sourcePath,
    int timeoutMs,
    bool allowShellFallback,
    UINT requestedEdge,
    std::uintmax_t maximumCacheBytes,
    bool backgroundLane,
    const std::function<bool()>& shouldCancel = {});
RawWorkerResult DecodeRawFullIsolated(
    const std::wstring& sourcePath,
    int timeoutMs,
    const std::function<bool()>& shouldCancel = {});
bool ClearRawPreviewCache();

}  // namespace fasticc
