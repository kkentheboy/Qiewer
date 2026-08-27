#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace fasticc {

struct ApngDataSlice {
    std::size_t offset = 0u;
    std::size_t length = 0u;
};

struct ApngFramePayload {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::uint32_t left = 0u;
    std::uint32_t top = 0u;
    std::uint16_t delayNumerator = 1u;
    std::uint16_t delayDenominator = 10u;
    std::uint8_t disposeOp = 0u;
    std::uint8_t blendOp = 0u;
    std::vector<ApngDataSlice> idatSlices;
};

struct ApngSharedChunk {
    std::array<char, 4> type{};
    std::vector<std::uint8_t> data;
};

struct ApngParseResult {
    std::uint32_t canvasWidth = 0u;
    std::uint32_t canvasHeight = 0u;
    std::array<std::uint8_t, 13> ihdr{};
    std::vector<ApngSharedChunk> sharedChunks;
    std::vector<ApngFramePayload> frames;
};

// Structural APNG parsing only. IDAT/fdAT compressed payloads remain as slices
// into sourceFile, avoiding a second compressed-data copy during decode.
bool ParseApngPayloads(
    const std::vector<std::uint8_t>& sourceFile,
    ApngParseResult& result,
    std::size_t maximumFrames = 1000u);

// Builds one standalone PNG for a parsed APNG frame. This is useful for handing
// a frame's original PNG bitstream to an existing PNG decoder.
std::vector<std::uint8_t> BuildStandaloneApngFramePng(
    const std::vector<std::uint8_t>& sourceFile,
    const ApngParseResult& parsed,
    const ApngFramePayload& frame);

// Cheap memory sniff used by tests and callers that already have a prefix.
bool BufferHasAnimatedPngControlChunk(
    const std::uint8_t* data,
    std::size_t size,
    std::size_t maximumScanBytes = 16u * 1024u * 1024u) noexcept;

}  // namespace fasticc
