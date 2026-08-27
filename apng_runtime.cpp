#include "apng_runtime.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace fasticc {
namespace {

constexpr std::uint8_t kPngSignature[8] = {137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};

std::uint32_t ReadBigEndian32(const std::uint8_t* data) noexcept {
    return (static_cast<std::uint32_t>(data[0]) << 24u) |
        (static_cast<std::uint32_t>(data[1]) << 16u) |
        (static_cast<std::uint32_t>(data[2]) << 8u) |
        static_cast<std::uint32_t>(data[3]);
}

std::uint16_t ReadBigEndian16(const std::uint8_t* data) noexcept {
    return static_cast<std::uint16_t>(
        (static_cast<std::uint16_t>(data[0]) << 8u) | data[1]);
}

void AppendBigEndian32(std::vector<std::uint8_t>& output, std::uint32_t value) {
    output.push_back(static_cast<std::uint8_t>((value >> 24u) & 0xffu));
    output.push_back(static_cast<std::uint8_t>((value >> 16u) & 0xffu));
    output.push_back(static_cast<std::uint8_t>((value >> 8u) & 0xffu));
    output.push_back(static_cast<std::uint8_t>(value & 0xffu));
}

std::uint32_t PngChunkCrc(const std::uint8_t* data, std::size_t size) noexcept {
    std::uint32_t crc = 0xffffffffu;
    for (std::size_t i = 0u; i < size; ++i) {
        crc ^= data[i];
        for (unsigned int bit = 0u; bit < 8u; ++bit) {
            crc = (crc >> 1u) ^ ((crc & 1u) ? 0xedb88320u : 0u);
        }
    }
    return crc ^ 0xffffffffu;
}

bool AppendPngChunk(
    std::vector<std::uint8_t>& output,
    const char type[4],
    const std::uint8_t* data,
    std::size_t size) {
    if (size > std::numeric_limits<std::uint32_t>::max()) return false;
    AppendBigEndian32(output, static_cast<std::uint32_t>(size));
    const std::size_t crcStart = output.size();
    output.insert(output.end(), reinterpret_cast<const std::uint8_t*>(type),
        reinterpret_cast<const std::uint8_t*>(type) + 4u);
    if (size > 0u) {
        if (!data) return false;
        output.insert(output.end(), data, data + size);
    }
    AppendBigEndian32(output, PngChunkCrc(output.data() + crcStart, 4u + size));
    return true;
}

bool ChunkTypeEquals(const char* type, const char (&literal)[5]) noexcept {
    return std::memcmp(type, literal, 4u) == 0;
}

}  // namespace

bool BufferHasAnimatedPngControlChunk(
    const std::uint8_t* data,
    std::size_t size,
    std::size_t maximumScanBytes) noexcept {
    if (!data || size < sizeof(kPngSignature) ||
        std::memcmp(data, kPngSignature, sizeof(kPngSignature)) != 0) {
        return false;
    }
    const std::size_t scanLimit = std::min(size, maximumScanBytes);
    std::size_t cursor = sizeof(kPngSignature);
    for (std::size_t chunkIndex = 0u; chunkIndex < 4096u && cursor + 12u <= scanLimit; ++chunkIndex) {
        const std::uint32_t length = ReadBigEndian32(data + cursor);
        if (static_cast<std::size_t>(length) > scanLimit - cursor - 12u) return false;
        const char* type = reinterpret_cast<const char*>(data + cursor + 4u);
        if (ChunkTypeEquals(type, "acTL")) return length == 8u;
        if (ChunkTypeEquals(type, "IDAT") || ChunkTypeEquals(type, "IEND")) return false;
        cursor += 12u + static_cast<std::size_t>(length);
    }
    return false;
}

bool ParseApngPayloads(
    const std::vector<std::uint8_t>& sourceFile,
    ApngParseResult& result,
    std::size_t maximumFrames) {
    result = {};
    if (sourceFile.size() < 33u ||
        std::memcmp(sourceFile.data(), kPngSignature, sizeof(kPngSignature)) != 0 ||
        maximumFrames < 2u) {
        return false;
    }

    std::uint32_t declaredFrames = 0u;
    bool sawAnimation = false;
    bool sawIdat = false;
    bool sawIend = false;
    bool defaultImageParticipates = false;
    bool haveCurrent = false;
    ApngFramePayload current;
    std::size_t cursor = sizeof(kPngSignature);
    while (cursor + 12u <= sourceFile.size()) {
        const std::uint32_t length = ReadBigEndian32(sourceFile.data() + cursor);
        if (static_cast<std::size_t>(length) > sourceFile.size() - cursor - 12u) return false;
        const char* type = reinterpret_cast<const char*>(sourceFile.data() + cursor + 4u);
        const std::uint8_t* data = sourceFile.data() + cursor + 8u;
        const std::size_t next = cursor + 12u + static_cast<std::size_t>(length);

        if (ChunkTypeEquals(type, "IHDR")) {
            if (length != 13u) return false;
            std::copy(data, data + 13u, result.ihdr.begin());
            result.canvasWidth = ReadBigEndian32(data);
            result.canvasHeight = ReadBigEndian32(data + 4u);
        } else if (ChunkTypeEquals(type, "acTL")) {
            if (length != 8u || sawIdat) return false;
            declaredFrames = ReadBigEndian32(data);
            sawAnimation = declaredFrames > 1u && declaredFrames <= maximumFrames;
            if (!sawAnimation) return false;
        } else if (ChunkTypeEquals(type, "fcTL")) {
            if (length != 26u || !sawAnimation) return false;
            if (haveCurrent) {
                if (current.idatSlices.empty()) return false;
                result.frames.push_back(std::move(current));
                if (result.frames.size() >= maximumFrames) return false;
                current = {};
            } else if (!sawIdat) {
                defaultImageParticipates = true;
            }
            current.width = ReadBigEndian32(data + 4u);
            current.height = ReadBigEndian32(data + 8u);
            current.left = ReadBigEndian32(data + 12u);
            current.top = ReadBigEndian32(data + 16u);
            current.delayNumerator = ReadBigEndian16(data + 20u);
            current.delayDenominator = ReadBigEndian16(data + 22u);
            current.disposeOp = data[24u];
            current.blendOp = data[25u];
            if (current.width == 0u || current.height == 0u ||
                current.disposeOp > 2u || current.blendOp > 1u) {
                return false;
            }
            haveCurrent = true;
        } else if (ChunkTypeEquals(type, "IDAT")) {
            sawIdat = true;
            if (haveCurrent && defaultImageParticipates) {
                current.idatSlices.push_back(ApngDataSlice{
                    static_cast<std::size_t>(data - sourceFile.data()),
                    static_cast<std::size_t>(length)});
            }
        } else if (ChunkTypeEquals(type, "fdAT")) {
            if (!haveCurrent || length < 4u) return false;
            current.idatSlices.push_back(ApngDataSlice{
                static_cast<std::size_t>(data + 4u - sourceFile.data()),
                static_cast<std::size_t>(length - 4u)});
        } else if (ChunkTypeEquals(type, "IEND")) {
            if (haveCurrent) {
                if (current.idatSlices.empty()) return false;
                result.frames.push_back(std::move(current));
                haveCurrent = false;
            }
            sawIend = true;
            break;
        } else if (!sawIdat &&
                   !ChunkTypeEquals(type, "acTL") &&
                   !ChunkTypeEquals(type, "fcTL") &&
                   !ChunkTypeEquals(type, "fdAT")) {
            ApngSharedChunk chunk;
            std::copy(type, type + 4u, chunk.type.begin());
            chunk.data.assign(data, data + length);
            result.sharedChunks.push_back(std::move(chunk));
        }
        cursor = next;
    }

    if (!sawAnimation || !sawIend || result.canvasWidth == 0u || result.canvasHeight == 0u ||
        result.frames.size() <= 1u || result.frames.size() != declaredFrames) {
        return false;
    }
    for (const auto& frame : result.frames) {
        if (frame.left >= result.canvasWidth || frame.top >= result.canvasHeight ||
            frame.width > result.canvasWidth - frame.left ||
            frame.height > result.canvasHeight - frame.top) {
            return false;
        }
        for (const auto& slice : frame.idatSlices) {
            if (slice.offset > sourceFile.size() || slice.length > sourceFile.size() - slice.offset) {
                return false;
            }
        }
    }
    return true;
}

std::vector<std::uint8_t> BuildStandaloneApngFramePng(
    const std::vector<std::uint8_t>& sourceFile,
    const ApngParseResult& parsed,
    const ApngFramePayload& frame) {
    if (parsed.canvasWidth == 0u || parsed.canvasHeight == 0u ||
        frame.width == 0u || frame.height == 0u) {
        return {};
    }
    std::vector<std::uint8_t> png(kPngSignature, kPngSignature + sizeof(kPngSignature));
    std::array<std::uint8_t, 13> ihdr = parsed.ihdr;
    ihdr[0] = static_cast<std::uint8_t>((frame.width >> 24u) & 0xffu);
    ihdr[1] = static_cast<std::uint8_t>((frame.width >> 16u) & 0xffu);
    ihdr[2] = static_cast<std::uint8_t>((frame.width >> 8u) & 0xffu);
    ihdr[3] = static_cast<std::uint8_t>(frame.width & 0xffu);
    ihdr[4] = static_cast<std::uint8_t>((frame.height >> 24u) & 0xffu);
    ihdr[5] = static_cast<std::uint8_t>((frame.height >> 16u) & 0xffu);
    ihdr[6] = static_cast<std::uint8_t>((frame.height >> 8u) & 0xffu);
    ihdr[7] = static_cast<std::uint8_t>(frame.height & 0xffu);
    if (!AppendPngChunk(png, "IHDR", ihdr.data(), ihdr.size())) return {};
    for (const auto& chunk : parsed.sharedChunks) {
        if (chunk.type == std::array<char, 4>{'I','H','D','R'} ||
            chunk.type == std::array<char, 4>{'I','E','N','D'}) {
            continue;
        }
        if (!AppendPngChunk(png, chunk.type.data(), chunk.data.data(), chunk.data.size())) return {};
    }
    for (const auto& slice : frame.idatSlices) {
        if (slice.offset > sourceFile.size() || slice.length > sourceFile.size() - slice.offset) return {};
        if (!AppendPngChunk(png, "IDAT", sourceFile.data() + slice.offset, slice.length)) return {};
    }
    if (!AppendPngChunk(png, "IEND", nullptr, 0u)) return {};
    return png;
}

}  // namespace fasticc
