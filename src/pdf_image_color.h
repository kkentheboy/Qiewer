#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace fasticc {

enum class PdfImageColorMode : std::uint8_t {
    Unknown = 0,
    NoImages,
    Rgb,
    Cmyk
};

struct PdfImageColorProbeResult {
    bool succeeded = false;
    PdfImageColorMode mode = PdfImageColorMode::Unknown;
    std::size_t totalImages = 0u;
    std::size_t cmykImages = 0u;
    std::size_t convertibleImages = 0u;
    std::wstring error;
};

struct PdfImageColorConvertResult {
    bool succeeded = false;
    std::size_t convertedCount = 0u;
    std::size_t skippedTransparentCount = 0u;
    std::size_t skippedOtherCount = 0u;
    std::wstring error;
};

// Probes whether a PDF contains image objects and whether any use CMYK
// (DeviceCMYK or CMYK ICCBased).
PdfImageColorProbeResult ProbePdfImageColorMode(
    const std::wstring& pdfPath,
    const std::atomic<bool>* cancel = nullptr);

// Converts eligible opaque image objects in `inputPdfPath` to CMYK
// (`targetCmyk == true`) or RGB (`targetCmyk == false`), writing the updated PDF
// to `outputPdfPath`. Transparent/masked images are skipped cleanly.
PdfImageColorConvertResult ConvertPdfImagesColorMode(
    const std::wstring& inputPdfPath,
    const std::wstring& outputPdfPath,
    bool targetCmyk,
    const std::vector<std::uint8_t>& cmykIccProfile,
    const std::atomic<bool>* cancel = nullptr);

} // namespace fasticc
