#include "png_structure.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <limits>
#include <string_view>

namespace fasticc {
namespace {

constexpr std::array<unsigned char, 8> kPngSignature{
    137u, 80u, 78u, 71u, 13u, 10u, 26u, 10u};

std::uint32_t ReadBigEndian32(const unsigned char* bytes) noexcept {
    return (static_cast<std::uint32_t>(bytes[0]) << 24u) |
        (static_cast<std::uint32_t>(bytes[1]) << 16u) |
        (static_cast<std::uint32_t>(bytes[2]) << 8u) |
        static_cast<std::uint32_t>(bytes[3]);
}

std::uint32_t UpdateCrc(std::uint32_t crc, const unsigned char* data, std::size_t size) noexcept {
    static const std::array<std::uint32_t, 256> table = [] {
        std::array<std::uint32_t, 256> values{};
        for (std::uint32_t n = 0; n < values.size(); ++n) {
            std::uint32_t c = n;
            for (int bit = 0; bit < 8; ++bit) {
                c = (c & 1u) != 0u ? 0xEDB88320u ^ (c >> 1u) : c >> 1u;
            }
            values[n] = c;
        }
        return values;
    }();
    for (std::size_t index = 0; index < size; ++index) {
        crc = table[(crc ^ data[index]) & 0xFFu] ^ (crc >> 8u);
    }
    return crc;
}

bool IsAsciiLetter(unsigned char value) noexcept {
    return (value >= static_cast<unsigned char>('A') && value <= static_cast<unsigned char>('Z')) ||
        (value >= static_cast<unsigned char>('a') && value <= static_cast<unsigned char>('z'));
}

bool Equals(const std::array<char, 4>& type, std::string_view text) noexcept {
    return text.size() == type.size() &&
        std::memcmp(type.data(), text.data(), type.size()) == 0;
}

bool IsKnownCritical(const std::array<char, 4>& type) noexcept {
    return Equals(type, "IHDR") || Equals(type, "PLTE") ||
        Equals(type, "IDAT") || Equals(type, "IEND");
}

bool IsKnownAncillary(const std::array<char, 4>& type) noexcept {
    // PNG Third Edition + the long-standing registered public extensions.
    // Registered/public ancillary chunks are recognized here. dSIG is
    // explicitly refused below because changing IDAT invalidates its signature.
    static constexpr std::array<std::string_view, 31> known{
        "bKGD", "cHRM", "gAMA", "hIST", "iCCP", "iTXt", "pHYs", "sBIT",
        "sPLT", "sRGB", "tEXt", "tIME", "tRNS", "zTXt", "eXIf",
        "cICP", "mDCV", "cLLI",
        "acTL", "fcTL", "fdAT",
        "oFFs", "pCAL", "sCAL", "gIFg", "gIFs", "gIFt", "gIFx", "sTER",
        "fRAc", "dSIG"
    };
    return std::find_if(known.begin(), known.end(), [&](std::string_view value) {
        return Equals(type, value);
    }) != known.end();
}

bool IsAnimatedChunk(const std::array<char, 4>& type) noexcept {
    return Equals(type, "acTL") || Equals(type, "fcTL") || Equals(type, "fdAT");
}

bool ValidIhdr(const std::array<unsigned char, 13>& ihdr) noexcept {
    const std::uint32_t width = ReadBigEndian32(ihdr.data());
    const std::uint32_t height = ReadBigEndian32(ihdr.data() + 4);
    const unsigned char bitDepth = ihdr[8];
    const unsigned char colorType = ihdr[9];
    if (width == 0u || height == 0u || ihdr[10] != 0u || ihdr[11] != 0u || ihdr[12] > 1u) {
        return false;
    }
    switch (colorType) {
        case 0u: return bitDepth == 1u || bitDepth == 2u || bitDepth == 4u || bitDepth == 8u || bitDepth == 16u;
        case 2u: return bitDepth == 8u || bitDepth == 16u;
        case 3u: return bitDepth == 1u || bitDepth == 2u || bitDepth == 4u || bitDepth == 8u;
        case 4u: return bitDepth == 8u || bitDepth == 16u;
        case 6u: return bitDepth == 8u || bitDepth == 16u;
        default: return false;
    }
}

} // namespace

PngStructureStatus ReadValidatedPngStructure(
    std::istream& stream,
    PngStructureInfo& info,
    const std::function<bool()>& cancelled) {
    info = {};
    if (!stream) return PngStructureStatus::IoError;

    std::array<unsigned char, 8> signature{};
    stream.read(reinterpret_cast<char*>(signature.data()), static_cast<std::streamsize>(signature.size()));
    if (!stream) return PngStructureStatus::IoError;
    if (signature != kPngSignature) return PngStructureStatus::BadSignature;

    bool sawIhdr = false;
    bool sawPlte = false;
    bool sawIdat = false;
    bool idatRunEnded = false;
    bool sawIend = false;
    std::vector<unsigned char> payloadBuffer(64u * 1024u);

    for (std::size_t chunkIndex = 0; chunkIndex < 100000u; ++chunkIndex) {
        if (cancelled && cancelled()) return PngStructureStatus::Cancelled;
        const std::streampos position = stream.tellg();
        if (position == std::streampos(-1)) return PngStructureStatus::IoError;

        std::array<unsigned char, 8> header{};
        stream.read(reinterpret_cast<char*>(header.data()), static_cast<std::streamsize>(header.size()));
        if (!stream) return PngStructureStatus::IoError;
        const std::uint32_t length = ReadBigEndian32(header.data());
        if (length > 0x7FFFFFFFu) return PngStructureStatus::InvalidChunk;

        PngChunkRecord record;
        record.length = length;
        record.offset = static_cast<std::uint64_t>(static_cast<std::streamoff>(position));
        for (std::size_t index = 0; index < record.type.size(); ++index) {
            const unsigned char byte = header[4u + index];
            if (!IsAsciiLetter(byte)) return PngStructureStatus::InvalidChunk;
            record.type[index] = static_cast<char>(byte);
        }
        // The third chunk-name byte is reserved and must be uppercase in PNG 3.
        if ((static_cast<unsigned char>(record.type[2]) & 0x20u) != 0u) {
            return PngStructureStatus::InvalidChunk;
        }

        const bool critical = (static_cast<unsigned char>(record.type[0]) & 0x20u) == 0u;
        const bool safeToCopy = (static_cast<unsigned char>(record.type[3]) & 0x20u) != 0u;
        const bool knownCritical = IsKnownCritical(record.type);
        const bool knownAncillary = IsKnownAncillary(record.type);
        if (critical && !knownCritical) return PngStructureStatus::UnknownCriticalChunk;
        if (!critical && !knownAncillary && !safeToCopy) {
            return PngStructureStatus::UnsafeUnknownAncillaryChunk;
        }
        // dSIG is public but cannot survive an IDAT byte-level rewrite without
        // invalidating its signature, so treat it like unsupported unsafe data.
        if (Equals(record.type, "dSIG")) return PngStructureStatus::UnsafeUnknownAncillaryChunk;

        const bool isIhdr = Equals(record.type, "IHDR");
        const bool isPlte = Equals(record.type, "PLTE");
        const bool isIdat = Equals(record.type, "IDAT");
        const bool isIend = Equals(record.type, "IEND");

        if (chunkIndex == 0u && !isIhdr) return PngStructureStatus::InvalidOrdering;
        if (isIhdr) {
            if (sawIhdr || length != info.ihdr.size() || chunkIndex != 0u) {
                return PngStructureStatus::InvalidOrdering;
            }
            sawIhdr = true;
        }
        if (isPlte) {
            if (!sawIhdr || sawPlte || sawIdat) return PngStructureStatus::InvalidOrdering;
            sawPlte = true;
        }
        if (isIdat) {
            if (!sawIhdr || idatRunEnded) return PngStructureStatus::InvalidOrdering;
            sawIdat = true;
        } else if (sawIdat && !sawIend) {
            idatRunEnded = true;
        }
        if (isIend && (length != 0u || !sawIdat || sawIend)) {
            return PngStructureStatus::InvalidOrdering;
        }
        if (IsAnimatedChunk(record.type)) info.animated = true;

        std::uint32_t crc = 0xFFFFFFFFu;
        crc = UpdateCrc(crc, header.data() + 4u, 4u);
        std::uint64_t remaining = length;
        std::size_t ihdrCopied = 0u;
        while (remaining > 0u) {
            if (cancelled && cancelled()) return PngStructureStatus::Cancelled;
            const std::size_t count = static_cast<std::size_t>(std::min<std::uint64_t>(
                remaining, payloadBuffer.size()));
            stream.read(reinterpret_cast<char*>(payloadBuffer.data()), static_cast<std::streamsize>(count));
            if (stream.gcount() != static_cast<std::streamsize>(count)) return PngStructureStatus::IoError;
            crc = UpdateCrc(crc, payloadBuffer.data(), count);
            if (isIhdr) {
                const std::size_t copyCount = std::min<std::size_t>(count, info.ihdr.size() - ihdrCopied);
                std::memcpy(info.ihdr.data() + ihdrCopied, payloadBuffer.data(), copyCount);
                ihdrCopied += copyCount;
            }
            remaining -= count;
        }

        std::array<unsigned char, 4> storedCrcBytes{};
        stream.read(reinterpret_cast<char*>(storedCrcBytes.data()), static_cast<std::streamsize>(storedCrcBytes.size()));
        if (!stream) return PngStructureStatus::IoError;
        const std::uint32_t storedCrc = ReadBigEndian32(storedCrcBytes.data());
        if ((crc ^ 0xFFFFFFFFu) != storedCrc) return PngStructureStatus::CrcMismatch;

        info.chunks.push_back(record);
        if (isIhdr && !ValidIhdr(info.ihdr)) return PngStructureStatus::InvalidChunk;
        if (isIend) {
            sawIend = true;
            char trailing = 0;
            stream.read(&trailing, 1);
            if (stream.gcount() != 0) return PngStructureStatus::InvalidOrdering;
            if (!stream.eof()) return PngStructureStatus::IoError;
            break;
        }
    }

    if (!sawIhdr || !sawIdat || !sawIend) return PngStructureStatus::InvalidOrdering;
    const unsigned char colorType = info.ihdr[9];
    if (colorType == 3u && !sawPlte) return PngStructureStatus::InvalidOrdering;
    if ((colorType == 0u || colorType == 4u) && sawPlte) return PngStructureStatus::InvalidOrdering;
    return PngStructureStatus::Ok;
}

PngStructureStatus ReadValidatedPngStructure(
    const std::filesystem::path& path,
    PngStructureInfo& info,
    const std::function<bool()>& cancelled) {
    std::ifstream stream(path, std::ios::binary);
    if (!stream) {
        info = {};
        return PngStructureStatus::IoError;
    }
    return ReadValidatedPngStructure(stream, info, cancelled);
}

} // namespace fasticc
