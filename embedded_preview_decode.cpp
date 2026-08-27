#include "embedded_preview_decode.h"

#include <algorithm>
#include <cstring>
#include <limits>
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

}  // namespace fasticc
