#pragma once

#include <array>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <istream>
#include <vector>

namespace fasticc {

struct PngChunkRecord {
    std::array<char, 4> type{};
    std::uint32_t length = 0u;
    std::uint64_t offset = 0u; // Offset of the four-byte length field.
};

enum class PngStructureStatus {
    Ok,
    Cancelled,
    IoError,
    BadSignature,
    InvalidChunk,
    CrcMismatch,
    UnknownCriticalChunk,
    UnsafeUnknownAncillaryChunk,
    InvalidOrdering,
};

struct PngStructureInfo {
    std::vector<PngChunkRecord> chunks;
    std::array<unsigned char, 13> ihdr{};
    bool animated = false;

    bool interlaced() const noexcept { return ihdr[12] == 1u; }
};

PngStructureStatus ReadValidatedPngStructure(
    std::istream& stream,
    PngStructureInfo& info,
    const std::function<bool()>& cancelled = {});

PngStructureStatus ReadValidatedPngStructure(
    const std::filesystem::path& path,
    PngStructureInfo& info,
    const std::function<bool()>& cancelled = {});

} // namespace fasticc
