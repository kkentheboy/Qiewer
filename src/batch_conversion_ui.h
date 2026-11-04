#pragma once

#include <windows.h>

#include <array>
#include <cstdint>
#include <functional>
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

struct BatchConversionOptions {
    bool psdAutoExport = false; // Full composite: meaningful alpha -> PNG, otherwise JPEG.
    BatchConversionFormat format = BatchConversionFormat::Jpeg;
    int quality = 95; // Used by JPEG; kept in the shared options for callbacks.
    std::uint32_t maxLongEdge = 0u; // Zero preserves the source dimensions.
    std::uint32_t maxKilobytes = 0u; // Zero means no hard file size limit (KB).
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
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint64_t bytes = 0u;
    std::wstring error;
};

using BatchConversionCancellationProbe = std::function<bool()>;

struct BatchConversionCallbacks {
    // Callbacks must be self-contained and thread-safe.  They must not capture
    // ViewerApp or touch HWND/UI state.  The UI invokes them serially from its
    // worker and observes only the returned value on the window thread.
    std::function<BatchConversionPreview(
        const std::wstring&, const BatchConversionCancellationProbe&)> inspect;
    std::function<BatchConversionResult(
        const std::wstring&, const BatchConversionOptions&,
        const BatchConversionCancellationProbe&)> convert;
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
    bool psdAutoExport = false);

} // namespace fasticc
