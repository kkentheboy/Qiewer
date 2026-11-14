#include "embedded_preview_decode.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <limits>
#include <new>
#include <string>
#include <string_view>


namespace fasticc {
namespace {

constexpr std::size_t kMaximumEmbeddedPreviewBytes = 128u * 1024u * 1024u;
constexpr std::size_t kMinimumUsefulEmbeddedJpegBytes = 32u * 1024u;

std::uint16_t ReadBigEndian16(const BYTE* bytes) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(bytes[0]) << 8u) | bytes[1]);
}

std::uint32_t ReadBigEndian32(const BYTE* bytes) noexcept {
    return (static_cast<std::uint32_t>(bytes[0]) << 24u) |
        (static_cast<std::uint32_t>(bytes[1]) << 16u) |
        (static_cast<std::uint32_t>(bytes[2]) << 8u) |
        static_cast<std::uint32_t>(bytes[3]);
}

}  // namespace

bool ReadPsdDimensionsFromBytes(const std::vector<BYTE>& bytes, UINT& width, UINT& height) noexcept {
    width = 0u;
    height = 0u;
    if (bytes.size() < 26u || std::memcmp(bytes.data(), "8BPS", 4u) != 0) return false;
    const UINT version = ReadBigEndian16(bytes.data() + 4u);
    if (version != 1u && version != 2u) return false;
    height = ReadBigEndian32(bytes.data() + 14u);
    width = ReadBigEndian32(bytes.data() + 18u);
    return width > 0u && height > 0u;
}

bool DecodePackBitsRow(
    const std::vector<BYTE>& compressed,
    std::size_t expectedBytes,
    std::vector<BYTE>& row) {
    row.clear();
    row.reserve(expectedBytes);
    std::size_t position = 0u;
    while (position < compressed.size() && row.size() < expectedBytes) {
        const std::int8_t control = static_cast<std::int8_t>(compressed[position++]);
        if (control >= 0) {
            const std::size_t count = static_cast<std::size_t>(control) + 1u;
            if (position + count > compressed.size() || row.size() + count > expectedBytes) return false;
            row.insert(row.end(), compressed.begin() + position, compressed.begin() + position + count);
            position += count;
        } else if (control >= -127) {
            if (position >= compressed.size()) return false;
            const std::size_t count = static_cast<std::size_t>(1 - control);
            if (row.size() + count > expectedBytes) return false;
            row.insert(row.end(), count, compressed[position++]);
        }
    }
    return row.size() == expectedBytes;
}

bool ExtractPsdThumbnailJpeg(const std::vector<BYTE>& psdBytes, std::vector<BYTE>& output) {
    output.clear();
    UINT ignoredWidth = 0u;
    UINT ignoredHeight = 0u;
    if (!ReadPsdDimensionsFromBytes(psdBytes, ignoredWidth, ignoredHeight) || psdBytes.size() < 34u) {
        return false;
    }
    std::size_t position = 26u;
    const auto readU32 = [&](std::uint32_t& value) {
        if (position + 4u > psdBytes.size()) return false;
        value = ReadBigEndian32(psdBytes.data() + position);
        position += 4u;
        return true;
    };
    std::uint32_t colorModeLength = 0u;
    if (!readU32(colorModeLength) || colorModeLength > psdBytes.size() - position) return false;
    position += colorModeLength;
    std::uint32_t resourcesLength = 0u;
    if (!readU32(resourcesLength) || resourcesLength == 0u ||
        resourcesLength > kMaximumEmbeddedPreviewBytes || resourcesLength > psdBytes.size() - position) {
        return false;
    }
    const std::size_t resourcesEnd = position + resourcesLength;
    while (position + 10u <= resourcesEnd) {
        if ((std::memcmp(psdBytes.data() + position, "8BIM", 4u) != 0) &&
            (std::memcmp(psdBytes.data() + position, "MeSa", 4u) != 0)) {
            break;
        }
        position += 4u;
        const UINT resourceId = (static_cast<UINT>(psdBytes[position]) << 8u) | psdBytes[position + 1u];
        position += 2u;
        const std::size_t nameLength = psdBytes[position];
        const std::size_t nameFieldLength = 1u + nameLength;
        if (nameFieldLength > resourcesEnd - position) return false;
        position += nameFieldLength;
        if ((nameFieldLength & 1u) != 0u) {
            if (position >= resourcesEnd) return false;
            ++position;
        }
        if (position + 4u > resourcesEnd) return false;
        const std::uint32_t dataLength = ReadBigEndian32(psdBytes.data() + position);
        position += 4u;
        if (dataLength > resourcesEnd - position) return false;
        if ((resourceId == 1033u || resourceId == 1036u) && dataLength > 28u) {
            const BYTE* resourceData = psdBytes.data() + position;
            const std::uint32_t format = ReadBigEndian32(resourceData);
            const std::uint32_t compressedSize = ReadBigEndian32(resourceData + 20u);
            const std::size_t jpegLength = std::min<std::size_t>(compressedSize, dataLength - 28u);
            if (format == 1u && jpegLength >= 4u && resourceData[28] == 0xFFu &&
                resourceData[29] == 0xD8u && jpegLength <= kMaximumEmbeddedPreviewBytes) {
                output.assign(resourceData + 28u, resourceData + 28u + jpegLength);
                return true;
            }
        }
        position += dataLength;
        if ((dataLength & 1u) != 0u) {
            if (position >= resourcesEnd) return false;
            ++position;
        }
    }
    return false;
}

namespace {

int Base64Value(char c) noexcept {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

bool DecodeBase64(std::string_view encoded, std::vector<BYTE>& output) {
    output.clear();
    std::string compact;
    compact.reserve(encoded.size());
    std::size_t index = 0;
    while (index < encoded.size()) {
        const char value = encoded[index];
        if (value == ' ' || value == '\t' || value == '\r' || value == '\n') {
            ++index;
            continue;
        }
        if (value == '&') {
            const std::size_t end = encoded.find(';', index);
            if (end == std::string_view::npos) return false;
            const std::string_view entity = encoded.substr(index, end - index + 1u);
            if (entity == "&#xA;" || entity == "&#xD;" || entity == "&#x9;" || entity == "&#32;") {
                // skip XML whitespace entity
            } else {
                return false;
            }
            index = end + 1u;
            continue;
        }
        if (Base64Value(value) >= 0 || value == '=') {
            compact.push_back(value);
            ++index;
            continue;
        }
        return false;
    }
    if (compact.size() < 4u || compact.size() % 4u != 0u) return false;
    try {
        output.reserve(compact.size() / 4u * 3u);
    } catch (...) {
        return false;
    }
    for (std::size_t i = 0; i < compact.size(); i += 4u) {
        const char a = compact[i];
        const char b = compact[i + 1u];
        const char c = compact[i + 2u];
        const char d = compact[i + 3u];
        const int va = Base64Value(a);
        const int vb = Base64Value(b);
        const int vc = c == '=' ? 0 : Base64Value(c);
        const int vd = d == '=' ? 0 : Base64Value(d);
        if (va < 0 || vb < 0 || vc < 0 || vd < 0) return false;
        if (c == '=' && d != '=') return false;
        if ((c == '=' || d == '=') && i + 4u != compact.size()) return false;
        const std::uint32_t block = (static_cast<std::uint32_t>(va) << 18u) |
            (static_cast<std::uint32_t>(vb) << 12u) |
            (static_cast<std::uint32_t>(vc) << 6u) |
            static_cast<std::uint32_t>(vd);
        output.push_back(static_cast<BYTE>((block >> 16u) & 0xFFu));
        if (c != '=') output.push_back(static_cast<BYTE>((block >> 8u) & 0xFFu));
        if (d != '=') output.push_back(static_cast<BYTE>(block & 0xFFu));
        if (output.size() > kMaximumEmbeddedPreviewBytes) return false;
    }
    return output.size() >= 4u && output[0] == 0xFFu && output[1] == 0xD8u;
}

} // namespace

bool ExtractAiXmpThumbnail(const std::vector<BYTE>& bytes, std::vector<BYTE>& output) {
    output.clear();
    constexpr std::size_t kMaxXmpScanBytes = 16u * 1024u * 1024u;
    const std::size_t limit = std::min<std::size_t>(bytes.size(), kMaxXmpScanBytes);
    if (limit < 30u) return false;
    const std::string_view view(reinterpret_cast<const char*>(bytes.data()), limit);
    const std::size_t marker = view.find("<xmpGImg:image");
    if (marker == std::string_view::npos) return false;
    const std::size_t start = view.find('>', marker);
    if (start == std::string_view::npos) return false;
    const std::size_t end = view.find("</xmpGImg:image>", start + 1u);
    if (end == std::string_view::npos || end <= start + 1u) return false;
    const std::string_view encoded = view.substr(start + 1u, end - start - 1u);
    return DecodeBase64(encoded, output);
}

bool ExtractLargestEmbeddedJpeg(const std::vector<BYTE>& bytes, std::vector<BYTE>& output) {
    output.clear();
    std::size_t bestStart = std::numeric_limits<std::size_t>::max();
    std::size_t bestLength = 0u;
    std::size_t position = 0u;
    std::size_t jpegStart = std::numeric_limits<std::size_t>::max();
    int soiDepth = 0;
    while (position + 1u < bytes.size()) {
        const void* found = std::memchr(bytes.data() + position, 0xFF, bytes.size() - position - 1u);
        if (!found) break;
        position = static_cast<const BYTE*>(found) - bytes.data();
        const BYTE marker = bytes[position + 1u];
        if (jpegStart == std::numeric_limits<std::size_t>::max() && marker == 0xD8u) {
            jpegStart = position;
            soiDepth = 1;
            position += 2u;
            continue;
        }
        if (jpegStart != std::numeric_limits<std::size_t>::max() && marker == 0xD8u) {
            ++soiDepth;
            position += 2u;
            continue;
        }
        if (jpegStart != std::numeric_limits<std::size_t>::max() && marker == 0xD9u) {
            --soiDepth;
            if (soiDepth <= 0) {
                const std::size_t candidateLength = position + 2u - jpegStart;
                if (candidateLength >= kMinimumUsefulEmbeddedJpegBytes &&
                    candidateLength <= kMaximumEmbeddedPreviewBytes && candidateLength > bestLength) {
                    bestStart = jpegStart;
                    bestLength = candidateLength;
                }
                jpegStart = std::numeric_limits<std::size_t>::max();
                soiDepth = 0;
                position += 2u;
                continue;
            }
        }
        ++position;
    }
    if (bestStart == std::numeric_limits<std::size_t>::max()) return false;
    output.assign(bytes.begin() + bestStart, bytes.begin() + bestStart + bestLength);
    return true;
}

bool StripAllJpegIccBlocks(const std::vector<BYTE>& bytes, std::vector<BYTE>& sanitized) {
    sanitized.clear();
    if (bytes.size() < 4u || bytes[0] != 0xFFu || bytes[1] != 0xD8u) return false;
    sanitized.reserve(bytes.size());
    sanitized.insert(sanitized.end(), bytes.begin(), bytes.begin() + 2);
    bool removed = false;
    std::size_t position = 2u;
    while (position + 1u < bytes.size()) {
        if (bytes[position] != 0xFFu) {
            sanitized.insert(sanitized.end(), bytes.begin() + position, bytes.end());
            break;
        }
        const std::size_t markerStart = position;
        while (position < bytes.size() && bytes[position] == 0xFFu) ++position;
        if (position >= bytes.size()) break;
        const BYTE marker = bytes[position++];
        if (marker == 0xDAu) {
            sanitized.insert(sanitized.end(), bytes.begin() + markerStart, bytes.end());
            break;
        }
        if (marker == 0xD9u) {
            sanitized.insert(sanitized.end(), bytes.begin() + markerStart, bytes.begin() + position);
            break;
        }
        if (marker == 0x01u || (marker >= 0xD0u && marker <= 0xD7u)) {
            sanitized.insert(sanitized.end(), bytes.begin() + markerStart, bytes.begin() + position);
            continue;
        }
        if (position + 2u > bytes.size()) return false;
        const std::size_t segmentLength =
            (static_cast<std::size_t>(bytes[position]) << 8u) | bytes[position + 1u];
        if (segmentLength < 2u || position + segmentLength > bytes.size()) return false;
        const std::size_t payloadStart = position + 2u;
        const std::size_t payloadLength = segmentLength - 2u;
        const std::size_t segmentEnd = position + segmentLength;
        const bool isIcc = marker == 0xE2u && payloadLength >= 14u &&
            std::memcmp(bytes.data() + payloadStart, "ICC_PROFILE\0", 12u) == 0;
        if (isIcc) {
            removed = true;
        } else {
            sanitized.insert(sanitized.end(), bytes.begin() + markerStart, bytes.begin() + segmentEnd);
        }
        position = segmentEnd;
    }
    if (!removed) sanitized.clear();
    return removed && sanitized.size() > 4u;
}

namespace {

// These thresholds deliberately err toward retaining pixels.  A preview is
// only cropped when the bars are opaque, every pixel in every removed row or
// column is near black, the source aspect ratio calls for the crop, and the
// retained area contains enough non-black content to reject a dark frame.
constexpr BYTE kNearBlackChannel = 16u;
constexpr BYTE kMinimumOpaqueAlpha = 224u;
constexpr BYTE kMinimumContentChannel = 32u;
constexpr UINT kMinimumCropPixels = 4u;
constexpr std::uint64_t kMinimumRetainedPercent = 70u;
constexpr double kAspectMismatchTolerance = 0.02;
constexpr double kAspectMatchTolerance = 0.025;

bool CheckedPbgraSize(
    const std::vector<BYTE>& pbgra,
    UINT width,
    UINT height,
    std::size_t& requiredBytes) noexcept {
    requiredBytes = 0u;
    if (width == 0u || height == 0u) return false;
    const std::uint64_t pixels = static_cast<std::uint64_t>(width) * height;
    if (pixels > (std::numeric_limits<std::uint64_t>::max)() / 4ull) return false;
    const std::uint64_t bytes = pixels * 4ull;
    if (bytes > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max()) ||
        bytes > pbgra.size()) {
        return false;
    }
    requiredBytes = static_cast<std::size_t>(bytes);
    return true;
}

BYTE PbgraMaximumChannel(const BYTE* pixel) noexcept {
    return (std::max)(pixel[0], (std::max)(pixel[1], pixel[2]));
}

bool IsOpaqueNearBlack(const BYTE* pixel) noexcept {
    return pixel[3] >= kMinimumOpaqueAlpha &&
        PbgraMaximumChannel(pixel) <= kNearBlackChannel;
}

bool IsNearBlackRow(
    const std::vector<BYTE>& pbgra,
    UINT width,
    UINT row) noexcept {
    const std::size_t rowOffset = static_cast<std::size_t>(row) * width * 4u;
    for (UINT x = 0u; x < width; ++x) {
        if (!IsOpaqueNearBlack(pbgra.data() + rowOffset + static_cast<std::size_t>(x) * 4u)) {
            return false;
        }
    }
    return true;
}

bool IsNearBlackColumn(
    const std::vector<BYTE>& pbgra,
    UINT width,
    UINT height,
    UINT column) noexcept {
    for (UINT y = 0u; y < height; ++y) {
        const std::size_t offset =
            (static_cast<std::size_t>(y) * width + column) * 4u;
        if (!IsOpaqueNearBlack(pbgra.data() + offset)) return false;
    }
    return true;
}

UINT CountNearBlackRowsFromTop(
    const std::vector<BYTE>& pbgra,
    UINT width,
    UINT height) noexcept {
    UINT count = 0u;
    while (count < height && IsNearBlackRow(pbgra, width, count)) ++count;
    return count;
}

UINT CountNearBlackRowsFromBottom(
    const std::vector<BYTE>& pbgra,
    UINT width,
    UINT height) noexcept {
    UINT count = 0u;
    while (count < height && IsNearBlackRow(pbgra, width, height - count - 1u)) ++count;
    return count;
}

UINT CountNearBlackColumnsFromLeft(
    const std::vector<BYTE>& pbgra,
    UINT width,
    UINT height) noexcept {
    UINT count = 0u;
    while (count < width && IsNearBlackColumn(pbgra, width, height, count)) ++count;
    return count;
}

UINT CountNearBlackColumnsFromRight(
    const std::vector<BYTE>& pbgra,
    UINT width,
    UINT height) noexcept {
    UINT count = 0u;
    while (count < width && IsNearBlackColumn(pbgra, width, height, width - count - 1u)) ++count;
    return count;
}

bool HasMeaningfulContent(
    const std::vector<BYTE>& pbgra,
    UINT thumbnailWidth,
    const EmbeddedPreviewCropRect& crop) noexcept {
    const std::uint64_t cropWidth = crop.right - crop.left;
    const std::uint64_t cropHeight = crop.bottom - crop.top;
    const std::uint64_t area = cropWidth * cropHeight;
    const std::uint64_t required = (std::max<std::uint64_t>)(8ull, area / 1000ull);
    std::uint64_t meaningful = 0u;
    for (UINT y = crop.top; y < crop.bottom; ++y) {
        const std::size_t rowOffset = static_cast<std::size_t>(y) * thumbnailWidth * 4u;
        for (UINT x = crop.left; x < crop.right; ++x) {
            const BYTE* pixel = pbgra.data() + rowOffset + static_cast<std::size_t>(x) * 4u;
            if (pixel[3] >= kMinimumOpaqueAlpha &&
                PbgraMaximumChannel(pixel) >= kMinimumContentChannel) {
                if (++meaningful >= required) return true;
            }
        }
    }
    return false;
}

bool IsAspectClose(UINT width, UINT height, UINT sourceWidth, UINT sourceHeight) noexcept {
    if (width == 0u || height == 0u || sourceWidth == 0u || sourceHeight == 0u) return false;
    const double actual = static_cast<double>(width) / static_cast<double>(height);
    const double expected = static_cast<double>(sourceWidth) / static_cast<double>(sourceHeight);
    return std::abs(actual - expected) / expected <= kAspectMatchTolerance;
}

bool RetainsEnoughImage(UINT width, UINT height, UINT originalWidth, UINT originalHeight) noexcept {
    return static_cast<std::uint64_t>(width) * 100ull >=
            static_cast<std::uint64_t>(originalWidth) * kMinimumRetainedPercent &&
        static_cast<std::uint64_t>(height) * 100ull >=
            static_cast<std::uint64_t>(originalHeight) * kMinimumRetainedPercent;
}

EmbeddedPreviewCropRect FullPreviewRect(UINT width, UINT height) noexcept {
    EmbeddedPreviewCropRect full;
    full.right = width;
    full.bottom = height;
    return full;
}

EmbeddedPreviewCropRect TryHorizontalCrop(
    const std::vector<BYTE>& pbgra,
    UINT width,
    UINT height,
    UINT sourceWidth,
    UINT sourceHeight,
    double thumbnailAspect,
    double sourceAspect) noexcept {
    EmbeddedPreviewCropRect full = FullPreviewRect(width, height);
    if (!(sourceAspect > thumbnailAspect * (1.0 + kAspectMismatchTolerance))) return full;

    const UINT topBars = CountNearBlackRowsFromTop(pbgra, width, height);
    const UINT bottomBars = CountNearBlackRowsFromBottom(pbgra, width, height);
    if (topBars == 0u || bottomBars == 0u ||
        (topBars > bottomBars && topBars - bottomBars > 1u) ||
        (bottomBars > topBars && bottomBars - topBars > 1u)) {
        return full;
    }

    // Use the measured bars rather than forcing a rounded source-sized
    // rectangle.  This keeps a one-pixel black row from surviving when a
    // thumbnail's integer dimensions round the source ratio upward.
    const UINT symmetricBars = (std::min)(topBars, bottomBars);
    if (symmetricBars < (kMinimumCropPixels + 1u) / 2u ||
        symmetricBars > (height - 1u) / 2u) {
        return full;
    }

    EmbeddedPreviewCropRect candidate;
    candidate.top = symmetricBars;
    candidate.right = width;
    candidate.bottom = height - symmetricBars;
    candidate.cropped = true;
    candidate.sourceGeometryVerified = true;
    const UINT candidateHeight = candidate.bottom - candidate.top;
    if (!RetainsEnoughImage(width, candidateHeight, width, height) ||
        !IsAspectClose(width, candidateHeight, sourceWidth, sourceHeight) ||
        !HasMeaningfulContent(pbgra, width, candidate)) {
        return full;
    }
    return candidate;
}

EmbeddedPreviewCropRect TryVerticalCrop(
    const std::vector<BYTE>& pbgra,
    UINT width,
    UINT height,
    UINT sourceWidth,
    UINT sourceHeight,
    double thumbnailAspect,
    double sourceAspect) noexcept {
    EmbeddedPreviewCropRect full = FullPreviewRect(width, height);
    if (!(sourceAspect < thumbnailAspect * (1.0 - kAspectMismatchTolerance))) return full;

    const UINT leftBars = CountNearBlackColumnsFromLeft(pbgra, width, height);
    const UINT rightBars = CountNearBlackColumnsFromRight(pbgra, width, height);
    if (leftBars == 0u || rightBars == 0u ||
        (leftBars > rightBars && leftBars - rightBars > 1u) ||
        (rightBars > leftBars && rightBars - leftBars > 1u)) {
        return full;
    }

    const UINT symmetricBars = (std::min)(leftBars, rightBars);
    if (symmetricBars < (kMinimumCropPixels + 1u) / 2u ||
        symmetricBars > (width - 1u) / 2u) {
        return full;
    }

    EmbeddedPreviewCropRect candidate;
    candidate.left = symmetricBars;
    candidate.right = width - symmetricBars;
    candidate.bottom = height;
    candidate.cropped = true;
    candidate.sourceGeometryVerified = true;
    const UINT candidateWidth = candidate.right - candidate.left;
    if (!RetainsEnoughImage(candidateWidth, height, width, height) ||
        !IsAspectClose(candidateWidth, height, sourceWidth, sourceHeight) ||
        !HasMeaningfulContent(pbgra, width, candidate)) {
        return full;
    }
    return candidate;
}

}  // namespace

EmbeddedPreviewCropRect DetectEmbeddedPreviewCrop(
    const std::vector<BYTE>& pbgra,
    UINT thumbnailWidth,
    UINT thumbnailHeight,
    UINT sourceWidth,
    UINT sourceHeight) noexcept {
    std::size_t requiredBytes = 0u;
    const EmbeddedPreviewCropRect full = FullPreviewRect(thumbnailWidth, thumbnailHeight);
    if (thumbnailWidth == 0u || thumbnailHeight == 0u) return {};
    if (!CheckedPbgraSize(pbgra, thumbnailWidth, thumbnailHeight, requiredBytes) ||
        sourceWidth == 0u || sourceHeight == 0u) {
        return full;
    }

    const double thumbnailAspect = static_cast<double>(thumbnailWidth) /
        static_cast<double>(thumbnailHeight);
    const double sourceAspect = static_cast<double>(sourceWidth) /
        static_cast<double>(sourceHeight);
    if (!std::isfinite(thumbnailAspect) || !std::isfinite(sourceAspect) || sourceAspect <= 0.0) {
        return full;
    }
    if (IsAspectClose(thumbnailWidth, thumbnailHeight, sourceWidth, sourceHeight)) {
        auto verified = full;
        verified.sourceGeometryVerified = true;
        return verified;
    }
    if (sourceAspect > thumbnailAspect) {
        return TryHorizontalCrop(
            pbgra, thumbnailWidth, thumbnailHeight, sourceWidth, sourceHeight,
            thumbnailAspect, sourceAspect);
    }
    if (sourceAspect < thumbnailAspect) {
        return TryVerticalCrop(
            pbgra, thumbnailWidth, thumbnailHeight, sourceWidth, sourceHeight,
            thumbnailAspect, sourceAspect);
    }
    return full;
}

bool CropEmbeddedPreviewPbgra(
    const std::vector<BYTE>& pbgra,
    UINT thumbnailWidth,
    UINT thumbnailHeight,
    const EmbeddedPreviewCropRect& crop,
    std::vector<BYTE>& output,
    UINT& outputWidth,
    UINT& outputHeight) noexcept {
    outputWidth = 0u;
    outputHeight = 0u;

    std::size_t requiredBytes = 0u;
    if (!CheckedPbgraSize(pbgra, thumbnailWidth, thumbnailHeight, requiredBytes) ||
        crop.left >= crop.right || crop.top >= crop.bottom ||
        crop.right > thumbnailWidth || crop.bottom > thumbnailHeight) {
        output.clear();
        return false;
    }
    const UINT width = crop.right - crop.left;
    const UINT height = crop.bottom - crop.top;
    const std::uint64_t outputPixels64 = static_cast<std::uint64_t>(width) * height;
    if (outputPixels64 > (std::numeric_limits<std::uint64_t>::max)() / 4ull) {
        output.clear();
        return false;
    }
    const std::uint64_t outputBytes64 = outputPixels64 * 4ull;
    if (outputBytes64 > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max())) {
        output.clear();
        return false;
    }

    try {
        // Supporting the same vector as input and output keeps this helper
        // useful at the decode boundary without requiring a second owner.
        std::vector<BYTE> sourceCopy;
        const std::vector<BYTE>* source = &pbgra;
        if (&pbgra == &output) {
            sourceCopy = pbgra;
            source = &sourceCopy;
        }
        output.clear();
        output.resize(static_cast<std::size_t>(outputBytes64));
        const std::size_t outputStride = static_cast<std::size_t>(width) * 4u;
        for (UINT y = 0u; y < height; ++y) {
            const std::size_t sourceOffset =
                (static_cast<std::size_t>(crop.top + y) * thumbnailWidth + crop.left) * 4u;
            const std::size_t outputOffset = static_cast<std::size_t>(y) * outputStride;
            std::copy_n(source->data() + sourceOffset, outputStride, output.data() + outputOffset);
        }
    } catch (const std::bad_alloc&) {
        output.clear();
        return false;
    } catch (...) {
        output.clear();
        return false;
    }
    outputWidth = width;
    outputHeight = height;
    return true;
}

}  // namespace fasticc
