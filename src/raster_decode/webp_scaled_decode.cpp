#include "scaled_raster_decode.h"
#include "../wic_image_decode.h"

#include <webp/decode.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

namespace fasticc {
namespace {

constexpr std::uint64_t kMaximumEncodedWebpBytes = 64ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaximumOutputBytes = 128ull * 1024ull * 1024ull;
constexpr DWORD kIoChunkBytes = 64u * 1024u;

HRESULT CancelledResult() noexcept {
    return HRESULT_FROM_WIN32(ERROR_CANCELLED);
}

template <typename T>
void ReleaseCom(T*& value) noexcept {
    if (value) {
        value->Release();
        value = nullptr;
    }
}

class ScopedHandle final {
public:
    explicit ScopedHandle(HANDLE value = INVALID_HANDLE_VALUE) noexcept : value_(value) {}
    ~ScopedHandle() {
        if (value_ != INVALID_HANDLE_VALUE && value_ != nullptr) CloseHandle(value_);
    }

    ScopedHandle(const ScopedHandle&) = delete;
    ScopedHandle& operator=(const ScopedHandle&) = delete;

    HANDLE get() const noexcept { return value_; }

private:
    HANDLE value_ = INVALID_HANDLE_VALUE;
};

class ScopedWebpDecoder final {
public:
    explicit ScopedWebpDecoder(WebPIDecoder* value = nullptr) noexcept : value_(value) {}
    ~ScopedWebpDecoder() {
        if (value_) WebPIDelete(value_);
    }

    ScopedWebpDecoder(const ScopedWebpDecoder&) = delete;
    ScopedWebpDecoder& operator=(const ScopedWebpDecoder&) = delete;

    WebPIDecoder* get() const noexcept { return value_; }

private:
    WebPIDecoder* value_ = nullptr;
};

class ScopedWebpBuffer final {
public:
    explicit ScopedWebpBuffer(WebPDecBuffer& value) noexcept : value_(value) {}
    ~ScopedWebpBuffer() { WebPFreeDecBuffer(&value_); }
private:
    WebPDecBuffer& value_;
};

bool IsCancelled(const std::function<bool()>& shouldCancel) {
    return shouldCancel && shouldCancel();
}

HRESULT ReadEncodedWebp(
    const std::wstring& path,
    const std::function<bool()>& shouldCancel,
    std::vector<BYTE>& encoded) {
    encoded.clear();
    if (IsCancelled(shouldCancel)) return CancelledResult();

    ScopedHandle file(CreateFileW(
        path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr));
    if (file.get() == INVALID_HANDLE_VALUE) return S_FALSE;

    LARGE_INTEGER fileSize{};
    if (!GetFileSizeEx(file.get(), &fileSize) || fileSize.QuadPart <= 0) return S_FALSE;
    const std::uint64_t byteCount = static_cast<std::uint64_t>(fileSize.QuadPart);
    if (byteCount > kMaximumEncodedWebpBytes ||
        byteCount > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        return S_FALSE;
    }

    try {
        encoded.resize(static_cast<std::size_t>(byteCount));
    } catch (...) {
        encoded.clear();
        return S_FALSE;
    }

    std::size_t offset = 0u;
    while (offset < encoded.size()) {
        if (IsCancelled(shouldCancel)) {
            encoded.clear();
            return CancelledResult();
        }
        const DWORD requested = static_cast<DWORD>(std::min<std::size_t>(
            kIoChunkBytes, encoded.size() - offset));
        DWORD read = 0u;
        if (!ReadFile(file.get(), encoded.data() + offset, requested, &read, nullptr) ||
            read != requested) {
            encoded.clear();
            return S_FALSE;
        }
        offset += static_cast<std::size_t>(read);
    }
    if (IsCancelled(shouldCancel)) {
        encoded.clear();
        return CancelledResult();
    }
    return S_OK;
}

bool IsSafeOutputSize(UINT width, UINT height, std::uint64_t& stride, std::uint64_t& bytes) noexcept {
    stride = static_cast<std::uint64_t>(width) * 4ull;
    bytes = stride * static_cast<std::uint64_t>(height);
    return width != 0u && height != 0u && stride <= UINT_MAX &&
        bytes <= UINT_MAX && bytes <= kMaximumOutputBytes &&
        bytes <= static_cast<std::uint64_t>(SIZE_MAX);
}

HRESULT DecodeScaledIncrementally(
    const std::vector<BYTE>& encoded,
    const WebPBitstreamFeatures& features,
    UINT targetWidth,
    UINT targetHeight,
    const std::function<bool()>& shouldCancel,
    std::vector<BYTE>& outputPixels) {
    outputPixels.clear();
    if (encoded.empty() || targetWidth == 0u || targetHeight == 0u) return S_FALSE;

    WebPDecoderConfig config{};
    if (!WebPInitDecoderConfig(&config)) return S_FALSE;
    // NewDecoder can point params.output at config.output instead of its own
    // output. WebPIDelete alone does not free that caller-owned buffer.
    ScopedWebpBuffer bufferOwner(config.output);
    config.input = features;
    config.options.use_scaling = 1;
    config.options.scaled_width = static_cast<int>(targetWidth);
    config.options.scaled_height = static_cast<int>(targetHeight);
    config.options.use_threads = 1;
    // MODE_bgrA is libwebp's premultiplied B,G,R,A output. Keeping the
    // premultiplied form makes the WIC source contract exactly 32bppPBGRA;
    // alpha/color management remains the caller's existing responsibility.
    config.output.colorspace = MODE_bgrA;
    if (!WebPValidateDecoderConfig(&config)) return S_FALSE;

    // Supplying no initial data is intentional: input arrives through bounded
    // WebPIAppend calls so the owner can retire this work between chunks.
    ScopedWebpDecoder decoder(WebPIDecode(nullptr, 0u, &config));
    if (!decoder.get()) {
        return S_FALSE;
    }

    bool complete = false;
    for (std::size_t offset = 0u; offset < encoded.size();) {
        if (IsCancelled(shouldCancel)) return CancelledResult();
        const std::size_t chunk = std::min<std::size_t>(
            static_cast<std::size_t>(kIoChunkBytes), encoded.size() - offset);
        const VP8StatusCode status = WebPIAppend(
            decoder.get(), encoded.data() + offset, chunk);
        offset += chunk;
        if (status == VP8_STATUS_OK) {
            complete = true;
            break;
        }
        if (status != VP8_STATUS_SUSPENDED) return S_FALSE;
        if (IsCancelled(shouldCancel)) return CancelledResult();
    }
    if (!complete || IsCancelled(shouldCancel)) {
        return IsCancelled(shouldCancel) ? CancelledResult() : S_FALSE;
    }

    const WebPDecBuffer& decoded = config.output;
    const int decodedWidth = decoded.width;
    const int decodedHeight = decoded.height;
    const int decodedStride = decoded.u.RGBA.stride;
    if (decodedWidth <= 0 || decodedHeight <= 0 || decodedStride <= 0 ||
        decodedWidth != static_cast<int>(targetWidth) ||
        decodedHeight != static_cast<int>(targetHeight) ||
        decoded.u.RGBA.rgba == nullptr) {
        return S_FALSE;
    }
    const std::uint64_t decodedBytes = static_cast<std::uint64_t>(decodedStride) *
        static_cast<std::uint64_t>(decodedHeight);
    if (decodedBytes > decoded.u.RGBA.size || decodedBytes > SIZE_MAX) return S_FALSE;

    std::uint64_t outputStride = 0u;
    std::uint64_t outputBytes = 0u;
    if (!IsSafeOutputSize(targetWidth, targetHeight, outputStride, outputBytes)) {
        return S_FALSE;
    }
    if (static_cast<std::uint64_t>(decodedStride) < outputStride) return S_FALSE;
    try {
        outputPixels.resize(static_cast<std::size_t>(outputBytes));
    } catch (...) {
        outputPixels.clear();
        return S_FALSE;
    }
    for (UINT row = 0u; row < targetHeight; ++row) {
        if (IsCancelled(shouldCancel)) {
            outputPixels.clear();
            return CancelledResult();
        }
        const BYTE* source = decoded.u.RGBA.rgba +
            static_cast<std::size_t>(decodedStride) * row;
        BYTE* destination = outputPixels.data() +
            static_cast<std::size_t>(outputStride) * row;
        std::memcpy(destination, source, static_cast<std::size_t>(outputStride));
    }
    if (IsCancelled(shouldCancel)) {
        outputPixels.clear();
        return CancelledResult();
    }
    return S_OK;
}

}  // namespace

HRESULT CreateWebpScaledSource(
    IWICImagingFactory* factory,
    const std::wstring& path,
    UINT expectedWidth,
    UINT expectedHeight,
    UINT targetWidth,
    UINT targetHeight,
    std::vector<BYTE>& backingPixels,
    IWICBitmapSource** output,
    const std::function<bool()>& shouldCancel,
    bool metadataExposesColorContext) {
    backingPixels.clear();
    if (output) *output = nullptr;
    if (!factory || !output) return E_INVALIDARG;
    if (path.empty() || expectedWidth == 0u || expectedHeight == 0u ||
        targetWidth == 0u || targetHeight == 0u) {
        return S_FALSE;
    }
    // Validate before libwebp allocates its output. VP8L (also used by ALPH)
    // retains source-sized working buffers even for a small scaled output.
    // Decline that optional route when its source workspace is too large.
    std::uint64_t targetStride = 0u, targetBytes = 0u;
    if (!IsSafeOutputSize(targetWidth, targetHeight, targetStride, targetBytes)) return S_FALSE;
    if (IsCancelled(shouldCancel)) return CancelledResult();

    std::vector<BYTE> encoded;
    HRESULT hr = ReadEncodedWebp(path, shouldCancel, encoded);
    if (hr != S_OK) return hr;

    // libwebp does not apply ICC. A profile that the metadata owner cannot
    // expose must retain the original codec's color/fallback route.
    for (std::size_t offset = 12u; offset <= encoded.size() && encoded.size() - offset >= 8u;) {
        const BYTE* chunk = encoded.data() + offset;
        const std::uint32_t length = static_cast<std::uint32_t>(chunk[4]) |
            (static_cast<std::uint32_t>(chunk[5]) << 8u) |
            (static_cast<std::uint32_t>(chunk[6]) << 16u) |
            (static_cast<std::uint32_t>(chunk[7]) << 24u);
        if (static_cast<std::uint64_t>(length) > encoded.size() - offset - 8u) return S_FALSE;
        if (std::memcmp(chunk, "ICCP", 4u) == 0 && !metadataExposesColorContext) return S_FALSE;
        const std::uint64_t advance = 8ull + length + (length & 1u);
        if (advance > encoded.size() - offset) return S_FALSE;
        offset += static_cast<std::size_t>(advance);
    }

    WebPBitstreamFeatures features{};
    const VP8StatusCode featureStatus = WebPGetFeatures(
        encoded.data(), encoded.size(), &features);
    if (featureStatus != VP8_STATUS_OK || features.width <= 0 || features.height <= 0 ||
        (features.format != 1 && features.format != 2) || features.has_animation != 0) {
        return S_FALSE;
    }
    const std::uint64_t sourceArgbBytes = static_cast<std::uint64_t>(features.width) *
        static_cast<std::uint64_t>(features.height) * 4ull;
    if ((features.format == 2 || features.has_alpha != 0) && sourceArgbBytes > kMaximumOutputBytes) {
        return S_FALSE;
    }

    // WIC metadata is the caller's admission check. Do not let a stale or
    // mismatched file decode into a source that can be committed to another
    // identity, and do not apply orientation in this execution-only adapter.
    if (static_cast<UINT>(features.width) != expectedWidth ||
        static_cast<UINT>(features.height) != expectedHeight ||
        targetWidth > expectedWidth || targetHeight > expectedHeight ||
        (targetWidth == expectedWidth && targetHeight == expectedHeight)) {
        return S_FALSE;
    }

    std::vector<BYTE> decodedPixels;
    hr = DecodeScaledIncrementally(
        encoded, features, targetWidth, targetHeight, shouldCancel, decodedPixels);
    if (hr != S_OK) return hr;

    std::uint64_t stride = 0u;
    std::uint64_t bytes = 0u;
    if (!IsSafeOutputSize(targetWidth, targetHeight, stride, bytes) ||
        decodedPixels.size() != static_cast<std::size_t>(bytes)) {
        return S_FALSE;
    }
    if (IsCancelled(shouldCancel)) return CancelledResult();

    // Transfer storage to caller-owned backingPixels first, then wrap with a
    // zero-copy read-only IWICBitmapSource instead of duplicating the image.
    backingPixels.swap(decodedPixels);
    IWICBitmapSource* source = nullptr;
    hr = CreateReadOnlyMemoryBitmapSource(
        targetWidth, targetHeight, GUID_WICPixelFormat32bppPBGRA,
        static_cast<UINT>(stride), static_cast<UINT>(bytes), backingPixels.data(), &source);
    if (FAILED(hr) || !source) {
        ReleaseCom(source);
        backingPixels.clear();
        return S_FALSE;
    }
    *output = source;
    return S_OK;
}

}  // namespace fasticc
