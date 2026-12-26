#pragma once

#include <windows.h>

#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fasticc {

// The format table is the single UI/validation source for the initial batch
// conversion targets.  Callers can derive the combo-box labels and suffixes
// from this table without maintaining another list.
enum class BatchConversionFormat : std::uint8_t {
    Jpeg,
    Png,
    Bmp,
    Tiff,
};

struct BatchConversionFormatInfo {
    BatchConversionFormat format;
    const wchar_t* label;
    const wchar_t* extension;
};

inline constexpr std::array<BatchConversionFormatInfo, 4> kBatchConversionFormats = {{
    {BatchConversionFormat::Jpeg, L"JPG",  L".jpg"},
    {BatchConversionFormat::Png,  L"PNG",  L".png"},
    {BatchConversionFormat::Bmp,  L"BMP",  L".bmp"},
    {BatchConversionFormat::Tiff, L"TIFF", L".tiff"},
}};

enum class ImageOutputIntent : std::uint8_t {
    ManualConvert,
    AutoExportImage,
};

struct BatchConversionOptions {
    ImageOutputIntent intent = ImageOutputIntent::ManualConvert;
    BatchConversionFormat format = BatchConversionFormat::Jpeg;
    int quality = 95; // Used by JPEG; kept in the shared options for callbacks.
    std::uint32_t maxLongEdge = 0u; // Zero preserves the source dimensions.
    std::uint64_t maxOutputBytes = 0u; // Zero means no hard file size limit.
    std::wstring outputDirectory; // Empty means the source file's directory.
};

// The inspect callback runs on the dialog's bounded serial worker.  When it
// returns a thumbnail, ownership transfers to the dialog; the dialog deletes
// it with DeleteObject when the row is replaced or removed.
struct BatchConversionPreview {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint64_t bytes = 0u;
    HBITMAP thumbnail = nullptr;
    std::wstring error;
};

struct BatchConversionResult {
    bool success = false;
    bool cancelled = false;
    std::wstring outputPath;
    std::vector<std::wstring> outputPaths;
    std::uint64_t sourceBytes = 0u;
    std::uint32_t sourceWidth = 0u;
    std::uint32_t sourceHeight = 0u;
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint64_t bytes = 0u;
    std::wstring error;
};

using BatchConversionCancellationProbe = std::function<bool()>;

struct BatchConversionCallbacks {
    // Callbacks must be self-contained and thread-safe.  They must not capture
    // ViewerApp or touch HWND/UI state.  The UI invokes them from its bounded
    // worker pool and observes only the returned values on the window thread.
    std::function<BatchConversionPreview(
        const std::wstring&, const BatchConversionCancellationProbe&)> inspect;
    std::function<BatchConversionResult(
        const std::wstring&, const BatchConversionOptions&,
        const BatchConversionCancellationProbe&)> convert;
    // Optional per-worker-thread RAII context (e.g. reused COM/WIC factory).
    std::function<std::shared_ptr<void>()> createWorkerThreadContext;
};

struct BatchConversionOnboardingTip {
    bool enabled = false;
    std::wstring title;
    std::vector<std::wstring> bullets;
    std::wstring footerHint;
    std::function<void()> onAcknowledged;
};

// Shows an independent, resizable batch conversion window and runs its own
// message loop until the window is closed.  Returns false only when the window
// could not be created or the required callbacks were not supplied; cancelling
// the run or closing after completed work still returns true.
bool ShowBatchConversionDialog(
    HWND owner,
    HINSTANCE instance,
    const std::vector<std::wstring>& initialPaths,
    BatchConversionCallbacks callbacks,
    ImageOutputIntent intent = ImageOutputIntent::ManualConvert,
    BatchConversionOnboardingTip onboardingTip = {});

} // namespace fasticc
