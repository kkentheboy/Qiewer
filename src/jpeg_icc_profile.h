#pragma once

#include "image_types.h"

#include <array>
#include <cstddef>
#include <cstring>
#include <vector>

namespace fasticc {

inline bool ExtractJpegIccProfileBytes(
    const std::vector<BYTE>& jpeg,
    std::vector<BYTE>& profile) {
    profile.clear();
    if (jpeg.size() < 4u || jpeg[0] != 0xFFu || jpeg[1] != 0xD8u) return false;

    std::array<std::vector<BYTE>, 255u> chunks{};
    UINT expectedChunks = 0u;
    std::size_t totalBytes = 0u;
    std::size_t position = 2u;

    while (position + 1u < jpeg.size()) {
        if (jpeg[position] != 0xFFu) return false;
        while (position < jpeg.size() && jpeg[position] == 0xFFu) ++position;
        if (position >= jpeg.size()) return false;
        const BYTE marker = jpeg[position++];
        if (marker == 0xDAu || marker == 0xD9u) break;
        if (marker == 0x01u || (marker >= 0xD0u && marker <= 0xD7u)) continue;
        if (position + 2u > jpeg.size()) return false;
        const std::size_t segmentLength =
            (static_cast<std::size_t>(jpeg[position]) << 8u) | jpeg[position + 1u];
        if (segmentLength < 2u || position + segmentLength > jpeg.size()) return false;
        const std::size_t payloadStart = position + 2u;
        const std::size_t payloadLength = segmentLength - 2u;

        if (marker == 0xE2u && payloadLength >= 14u &&
            std::memcmp(jpeg.data() + payloadStart, "ICC_PROFILE\0", 12u) == 0) {
            const UINT sequence = jpeg[payloadStart + 12u];
            const UINT count = jpeg[payloadStart + 13u];
            if (sequence == 0u || count == 0u || sequence > count || count > chunks.size()) return false;
            if (expectedChunks == 0u) expectedChunks = count;
            if (expectedChunks != count || !chunks[sequence - 1u].empty()) return false;
            const std::size_t chunkStart = payloadStart + 14u;
            const std::size_t chunkLength = payloadLength - 14u;
            if (chunkLength == 0u || totalBytes > 16u * 1024u * 1024u - chunkLength) return false;
            chunks[sequence - 1u].assign(
                jpeg.begin() + static_cast<std::ptrdiff_t>(chunkStart),
                jpeg.begin() + static_cast<std::ptrdiff_t>(chunkStart + chunkLength));
            totalBytes += chunkLength;
        }
        position += segmentLength;
    }

    if (expectedChunks == 0u || totalBytes == 0u) return false;
    try {
        profile.reserve(totalBytes);
        for (UINT index = 0u; index < expectedChunks; ++index) {
            if (chunks[index].empty()) {
                profile.clear();
                return false;
            }
            profile.insert(profile.end(), chunks[index].begin(), chunks[index].end());
        }
    } catch (...) {
        profile.clear();
        return false;
    }
    return profile.size() == totalBytes;
}

}  // namespace fasticc
