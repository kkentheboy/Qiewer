#include "scaled_raster_decode.h"

#include "diagnostics.h"

#include <tiffio.h>

#include <algorithm>
#include <cstdint>
#include <limits>
#include <new>
#include <vector>

namespace fasticc {
namespace {

// This is an execution-only adapter.  The caller decides whether a small
// result is appropriate for the current request and owns all generation,
// cache, colour-management, orientation and presentation state.
constexpr std::uint64_t kMaximumOutputBytes = 128ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaximumStripBytes = 64ull * 1024ull * 1024ull;

HRESULT CancelledResult() noexcept {
    return HRESULT_FROM_WIN32(ERROR_CANCELLED);
}

bool IsCancelled(const std::function<bool()>& shouldCancel) {
    return shouldCancel && shouldCancel();
}

class ScopedTiff final {
public:
    explicit ScopedTiff(TIFF* value = nullptr) noexcept : value_(value) {}
    ~ScopedTiff() {
        if (value_) TIFFClose(value_);
    }

    ScopedTiff(const ScopedTiff&) = delete;
    ScopedTiff& operator=(const ScopedTiff&) = delete;

    TIFF* get() const noexcept { return value_; }

private:
    TIFF* value_ = nullptr;
};

class ScopedTiffOpenOptions final {
public:
    explicit ScopedTiffOpenOptions(TIFFOpenOptions* value = nullptr) noexcept : value_(value) {}
    ~ScopedTiffOpenOptions() {
        if (value_) TIFFOpenOptionsFree(value_);
    }

    ScopedTiffOpenOptions(const ScopedTiffOpenOptions&) = delete;
    ScopedTiffOpenOptions& operator=(const ScopedTiffOpenOptions&) = delete;

    TIFFOpenOptions* get() const noexcept { return value_; }

private:
    TIFFOpenOptions* value_ = nullptr;
};

int IgnoreTiffMessage(TIFF*, void*, const char*, const char*, va_list) noexcept {
    return 1;
}

struct TiffInfo final {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint32_t samples = 0u;
    std::uint32_t bits = 0u;
    std::uint32_t sampleFormat = SAMPLEFORMAT_UINT;
    std::uint32_t photometric = 0u;
    std::uint32_t planar = PLANARCONFIG_CONTIG;
    std::uint32_t compression = COMPRESSION_NONE;
    std::uint32_t rowsPerStrip = 0u;
    std::uint32_t stripCount = 0u;
};

bool IsSupportedCompression(std::uint32_t compression) noexcept {
    // These codecs are independently decodable per strip in the libtiff
    // build used by Qiewer.  Other codecs are deliberately declined until a
    // measured, real-file capability is established.
    return compression == COMPRESSION_NONE ||
        compression == COMPRESSION_LZW ||
        compression == COMPRESSION_DEFLATE ||
        compression == COMPRESSION_ADOBE_DEFLATE;
}

bool ReadTiffInfo(TIFF* tif, TiffInfo& info) noexcept {
    if (!tif) return false;

    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint16_t samples = 1u;
    std::uint16_t bits = 1u;
    std::uint16_t sampleFormat = SAMPLEFORMAT_UINT;
    std::uint16_t photometric = 0u;
    std::uint16_t planar = PLANARCONFIG_CONTIG;
    std::uint16_t compression = COMPRESSION_NONE;
    std::uint32_t rowsPerStrip = 0u;
    if (!TIFFGetField(tif, TIFFTAG_IMAGEWIDTH, &width) ||
        !TIFFGetField(tif, TIFFTAG_IMAGELENGTH, &height) ||
        width == 0u || height == 0u) {
        return false;
    }
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLESPERPIXEL, &samples);
    TIFFGetFieldDefaulted(tif, TIFFTAG_BITSPERSAMPLE, &bits);
    TIFFGetFieldDefaulted(tif, TIFFTAG_SAMPLEFORMAT, &sampleFormat);
    TIFFGetFieldDefaulted(tif, TIFFTAG_PHOTOMETRIC, &photometric);
    TIFFGetFieldDefaulted(tif, TIFFTAG_PLANARCONFIG, &planar);
    TIFFGetFieldDefaulted(tif, TIFFTAG_COMPRESSION, &compression);
    TIFFGetFieldDefaulted(tif, TIFFTAG_ROWSPERSTRIP, &rowsPerStrip);

    info.width = width;
    info.height = height;
    info.samples = samples;
    info.bits = bits;
    info.sampleFormat = sampleFormat;
    info.photometric = photometric;
    info.planar = planar;
    info.compression = compression;
    // libtiff represents an omitted RowsPerStrip as UINT32_MAX.  That is the
    // legal single-strip default, so normalize it to the image height before
    // doing strip-count and row-range arithmetic.
    info.rowsPerStrip = rowsPerStrip == 0u || rowsPerStrip == UINT_MAX
        ? height : rowsPerStrip;
    info.stripCount = TIFFNumberOfStrips(tif);
    return info.stripCount != 0u;
}

bool HasNoExtraSamples(TIFF* tif) noexcept {
    std::uint16_t extraCount = 0u;
    std::uint16_t* extraSamples = nullptr;
    if (!TIFFGetField(tif, TIFFTAG_EXTRASAMPLES, &extraCount, &extraSamples)) {
        return true;
    }
    return extraCount == 0u && extraSamples == nullptr;
}

bool HasCmykInkSet(TIFF* tif) noexcept {
    std::uint16_t inkSet = INKSET_CMYK;
    // InkSet is optional for Separated images.  When present, only the
    // standard CMYK ink set is accepted; a missing tag is handled by the
    // PhotometricInterpretation + four-sample check below.
    if (!TIFFGetField(tif, TIFFTAG_INKSET, &inkSet)) return true;
    return inkSet == INKSET_CMYK;
}

bool IsSupportedLayout(TIFF* tif, const TiffInfo& info) noexcept {
    if (TIFFIsTiled(tif) != 0 || info.bits != 8u ||
        info.sampleFormat != SAMPLEFORMAT_UINT ||
        info.planar != PLANARCONFIG_CONTIG || info.rowsPerStrip == 0u ||
        info.rowsPerStrip > info.height || !IsSupportedCompression(info.compression) ||
        !HasNoExtraSamples(tif)) {
        return false;
    }
    if (info.photometric == PHOTOMETRIC_RGB) {
        return info.samples == 3u;
    }
    if (info.photometric == PHOTOMETRIC_SEPARATED) {
        return info.samples == 4u && HasCmykInkSet(tif);
    }
    return false;
}

bool IsSafeProduct(std::uint64_t left, std::uint64_t right,
                   std::uint64_t& value) noexcept {
    if (left != 0u && right > std::numeric_limits<std::uint64_t>::max() / left) {
        return false;
    }
    value = left * right;
    return true;
}

bool IsSafeOutputSize(std::uint32_t width, std::uint32_t height,
                      std::uint32_t bytesPerPixel,
                      std::uint64_t& stride, std::uint64_t& bytes) noexcept {
    std::uint64_t pixelsPerRow = 0u;
    if (!IsSafeProduct(width, bytesPerPixel, pixelsPerRow) ||
        !IsSafeProduct(pixelsPerRow, height, bytes)) {
        return false;
    }
    stride = pixelsPerRow;
    return width != 0u && height != 0u && stride <= UINT_MAX &&
        bytes <= UINT_MAX && bytes <= kMaximumOutputBytes && bytes <= SIZE_MAX;
}

bool IsSafeSourceRowSize(const TiffInfo& info, std::uint64_t& rowBytes) noexcept {
    if (!IsSafeProduct(info.width, info.samples, rowBytes)) return false;
    return rowBytes != 0u && rowBytes <= kMaximumStripBytes && rowBytes <= SIZE_MAX;
}

bool IsSafeStripSize(TIFF* tif, std::uint32_t strip,
                     std::uint64_t& decodedBytes) noexcept {
    decodedBytes = TIFFStripSize64(tif);
    const std::uint64_t encodedBytes = TIFFRawStripSize64(tif, strip);
    if (decodedBytes == 0u || decodedBytes > kMaximumStripBytes ||
        encodedBytes == 0u || encodedBytes > kMaximumStripBytes ||
        decodedBytes > static_cast<std::uint64_t>(SIZE_MAX)) {
        return false;
    }
    return true;
}

bool ComputeSourceCoordinate(std::uint32_t outputCoordinate,
                             std::uint32_t outputExtent,
                             std::uint32_t sourceExtent,
                             std::uint32_t& sourceCoordinate) noexcept {
    if (outputExtent == 0u || sourceExtent == 0u) return false;
    const std::uint64_t mapped =
        (static_cast<std::uint64_t>(outputCoordinate) * sourceExtent +
            outputExtent / 2u) / outputExtent;
    if (mapped >= sourceExtent) {
        sourceCoordinate = sourceExtent - 1u;
    } else {
        sourceCoordinate = static_cast<std::uint32_t>(mapped);
    }
    return true;
}

void LogWholeSourceStrip() noexcept {
    // A single strip can still be decoded through this adapter, but every
    // source row is necessarily inflated.  Keep this marker explicit so a
    // caller cannot mistake a whole-source decode for independent-strip
    // sampling in first-frame diagnostics.
    AppendDiagnosticLog(
        L"TIFF_SAMPLE",
        L"single strip; whole-source decode, no partial strip sampling");
}

}  // namespace

HRESULT CreateTiffSampledSource(
    IWICImagingFactory* factory,
    const std::wstring& path,
    UINT expectedWidth,
    UINT expectedHeight,
    UINT targetWidth,
    UINT targetHeight,
    std::vector<BYTE>& backingPixels,
    IWICBitmapSource** output,
    const std::function<bool()>& shouldCancel) {
    backingPixels.clear();
    if (output) *output = nullptr;
    if (!factory || !output) return E_INVALIDARG;
    if (path.empty() || expectedWidth == 0u || expectedHeight == 0u ||
        targetWidth == 0u || targetHeight == 0u) {
        return S_FALSE;
    }
    if (IsCancelled(shouldCancel)) return CancelledResult();

    // TIFFOpenW keeps the production path correct for non-ASCII Windows
    // paths.  The first IFD is the current directory after opening; this
    // adapter intentionally does not walk SubIFDs or later directories.
    ScopedTiffOpenOptions options(TIFFOpenOptionsAlloc());
    if (!options.get()) return S_FALSE;
    TIFFOpenOptionsSetMaxSingleMemAlloc(
        options.get(), static_cast<tmsize_t>(kMaximumStripBytes));
    TIFFOpenOptionsSetMaxCumulatedMemAlloc(
        options.get(), static_cast<tmsize_t>(2u * kMaximumStripBytes));
    TIFFOpenOptionsSetErrorHandlerExtR(options.get(), IgnoreTiffMessage, nullptr);
    TIFFOpenOptionsSetWarningHandlerExtR(options.get(), IgnoreTiffMessage, nullptr);
    ScopedTiff tif(TIFFOpenWExt(path.c_str(), "r", options.get()));
    if (!tif.get()) return S_FALSE;

    TiffInfo info;
    if (!ReadTiffInfo(tif.get(), info) ||
        info.width != expectedWidth || info.height != expectedHeight ||
        !IsSupportedLayout(tif.get(), info)) {
        return S_FALSE;
    }

    // Native/full and an already-native request have no sampling work to do.
    // The caller should continue through its existing full-quality route.
    if (targetWidth > info.width || targetHeight > info.height ||
        (targetWidth == info.width && targetHeight == info.height)) {
        return S_FALSE;
    }

    const std::uint32_t bytesPerPixel =
        info.photometric == PHOTOMETRIC_RGB ? 3u : 4u;
    std::uint64_t outputStride = 0u;
    std::uint64_t outputBytes = 0u;
    if (!IsSafeOutputSize(targetWidth, targetHeight, bytesPerPixel,
                          outputStride, outputBytes)) {
        return E_OUTOFMEMORY;
    }

    std::uint64_t sourceRowBytes = 0u;
    if (!IsSafeSourceRowSize(info, sourceRowBytes)) return S_FALSE;

    const std::uint64_t expectedStripCount =
        (static_cast<std::uint64_t>(info.height) + info.rowsPerStrip - 1u) /
        info.rowsPerStrip;
    if (expectedStripCount == 0u || expectedStripCount > UINT_MAX ||
        info.stripCount != static_cast<std::uint32_t>(expectedStripCount)) {
        return S_FALSE;
    }

    // Cache one source coordinate per output column/row.  Output rows and
    // source rows are monotonic, which lets the decode loop retire each strip
    // before moving to the next one and bounds memory independently of image
    // height.
    std::vector<std::uint32_t> sourceX;
    std::vector<std::uint32_t> sourceY;
    try {
        sourceX.resize(targetWidth);
        sourceY.resize(targetHeight);
        for (UINT x = 0u; x < targetWidth; ++x) {
            if (!ComputeSourceCoordinate(x, targetWidth, info.width, sourceX[x])) {
                return S_FALSE;
            }
        }
        for (UINT y = 0u; y < targetHeight; ++y) {
            if (IsCancelled(shouldCancel)) return CancelledResult();
            if (!ComputeSourceCoordinate(y, targetHeight, info.height, sourceY[y])) {
                return S_FALSE;
            }
        }
        backingPixels.resize(static_cast<std::size_t>(outputBytes));
    } catch (const std::bad_alloc&) {
        backingPixels.clear();
        return E_OUTOFMEMORY;
    }

    const bool wholeSource = info.stripCount == 1u;
    if (wholeSource) LogWholeSourceStrip();

    std::vector<BYTE> decodedStrip;
    for (UINT outputY = 0u; outputY < targetHeight;) {
        if (IsCancelled(shouldCancel)) {
            backingPixels.clear();
            return CancelledResult();
        }
        const std::uint32_t sourceYCoordinate = sourceY[outputY];
        const std::uint32_t strip = sourceYCoordinate / info.rowsPerStrip;
        if (strip >= info.stripCount) {
            backingPixels.clear();
            return S_FALSE;
        }

        std::uint64_t decodedBytes = 0u;
        if (!IsSafeStripSize(tif.get(), strip, decodedBytes) ||
            decodedBytes > static_cast<std::uint64_t>(std::numeric_limits<tmsize_t>::max())) {
            backingPixels.clear();
            return S_FALSE;
        }
        try {
            decodedStrip.resize(static_cast<std::size_t>(decodedBytes));
        } catch (const std::bad_alloc&) {
            backingPixels.clear();
            return E_OUTOFMEMORY;
        }
        const tmsize_t read = TIFFReadEncodedStrip(
            tif.get(), strip, decodedStrip.data(), static_cast<tmsize_t>(decodedBytes));
        if (read <= 0 || static_cast<std::uint64_t>(read) > decodedBytes) {
            backingPixels.clear();
            return S_FALSE;
        }

        const std::uint64_t stripFirstRow =
            static_cast<std::uint64_t>(strip) * info.rowsPerStrip;
        const std::uint64_t stripLastRow = std::min<std::uint64_t>(
            info.height, stripFirstRow + info.rowsPerStrip);
        while (outputY < targetHeight &&
               sourceY[outputY] >= stripFirstRow &&
               sourceY[outputY] < stripLastRow) {
            if (IsCancelled(shouldCancel)) {
                backingPixels.clear();
                return CancelledResult();
            }
            const std::uint64_t localRow = sourceY[outputY] - stripFirstRow;
            const std::uint64_t rowOffset = localRow * sourceRowBytes;
            const std::uint64_t destinationOffset =
                static_cast<std::uint64_t>(outputY) * outputStride;
            if (rowOffset > static_cast<std::uint64_t>(read) ||
                destinationOffset + outputStride > outputBytes) {
                backingPixels.clear();
                return S_FALSE;
            }

            BYTE* destination = backingPixels.data() +
                static_cast<std::size_t>(destinationOffset);
            const BYTE* sourceRow = decodedStrip.data() +
                static_cast<std::size_t>(rowOffset);
            for (UINT outputX = 0u; outputX < targetWidth; ++outputX) {
                const std::uint64_t sourceOffset =
                    static_cast<std::uint64_t>(sourceX[outputX]) * info.samples;
                if (sourceOffset + bytesPerPixel > sourceRowBytes ||
                    rowOffset + sourceOffset + bytesPerPixel >
                        static_cast<std::uint64_t>(read)) {
                    backingPixels.clear();
                    return S_FALSE;
                }
                const BYTE* sourcePixel = sourceRow +
                    static_cast<std::size_t>(sourceOffset);
                std::copy_n(sourcePixel, bytesPerPixel,
                            destination + static_cast<std::size_t>(outputX) * bytesPerPixel);
            }
            ++outputY;
        }
        // A malformed strip map can otherwise leave outputY unchanged and
        // loop forever.  It is a declined capability, not a partial result.
        if (outputY < targetHeight && sourceY[outputY] < stripLastRow) {
            backingPixels.clear();
            return S_FALSE;
        }
    }
    if (IsCancelled(shouldCancel)) {
        backingPixels.clear();
        return CancelledResult();
    }

    const WICPixelFormatGUID pixelFormat =
        info.photometric == PHOTOMETRIC_RGB
            ? GUID_WICPixelFormat24bppRGB
            : GUID_WICPixelFormat32bppCMYK;
    IWICBitmap* bitmap = nullptr;
    const HRESULT hr = factory->CreateBitmapFromMemory(
        targetWidth, targetHeight, pixelFormat,
        static_cast<UINT>(outputStride), static_cast<UINT>(outputBytes),
        backingPixels.data(), &bitmap);
    if (FAILED(hr) || !bitmap) {
        if (bitmap) bitmap->Release();
        backingPixels.clear();
        return S_FALSE;
    }
    *output = bitmap;
    return S_OK;
}

}  // namespace fasticc
