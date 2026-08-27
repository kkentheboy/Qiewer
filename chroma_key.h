#pragma once

#include "image_types.h"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace fasticc {

enum class ChromaKeySelectionMode {
    Global,
    Local
};

struct ChromaKeySample {
    std::uint8_t red = 0;
    std::uint8_t green = 0;
    std::uint8_t blue = 0;
    bool valid = false;
};

struct ChromaKeyOptions {
    int tolerance = 30;   // 0..100
    int edgeRadius = 2;   // fixed fallback radius when adaptiveEdge is disabled
    bool adaptiveEdge = true;
    int maximumAdaptiveEdgeRadius = 6; // sharp 1px, normal 2-3px, soft/defocused up to 6px
    int connectivityStrictness = 50; // 0..100, local-mode flood-fill gate
    std::uint32_t seedX = 0;
    std::uint32_t seedY = 0;
    bool hasSeed = false;
    bool fastPreview = false;
};

// Quantized OKLab distance to one sampled key color.  The cache is tied to
// the source dimensions + sample and lets tolerance scrubbing avoid repeating
// the expensive sRGB -> linear -> OKLab conversion for every pixel.
struct ChromaKeyDistanceCache {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    ChromaKeySample sample{};
    std::vector<std::uint16_t> distanceQ;
};

ChromaKeySample SampleChromaColor(
    const DecodedImage& image,
    std::uint32_t x,
    std::uint32_t y);

std::shared_ptr<ChromaKeyDistanceCache> BuildChromaKeyDistanceCache(
    const DecodedImage& source,
    ChromaKeySample sample,
    std::wstring* errorMessage = nullptr,
    const std::function<bool()>& shouldCancel = {});

bool ChromaKeyDistanceCacheMatches(
    const ChromaKeyDistanceCache& cache,
    const DecodedImage& source,
    ChromaKeySample sample) noexcept;

std::shared_ptr<DecodedImage> BuildChromaKeyPreviewProxy(
    const DecodedImage& source,
    std::uint32_t maximumEdge = 2048,
    const std::function<bool()>& shouldCancel = {});

std::shared_ptr<DecodedImage> ApplyChromaKey(
    const DecodedImage& source,
    ChromaKeySample sample,
    ChromaKeySelectionMode mode,
    ChromaKeyOptions options = {},
    std::wstring* errorMessage = nullptr,
    const std::function<bool()>& shouldCancel = {},
    const ChromaKeyDistanceCache* distanceCache = nullptr);

// Restores the pixels selected by the same chroma-key rules from an immutable
// baseline into the current keyed image.  This is the inverse operation used by
// the interactive "-" tool; deriving the restore weight from a baseline key pass
// keeps feathering/local-connectivity identical to the normal removal path.
std::shared_ptr<DecodedImage> RestoreChromaKeySelection(
    const DecodedImage& current,
    const DecodedImage& baseline,
    ChromaKeySample sample,
    ChromaKeySelectionMode mode,
    ChromaKeyOptions options = {},
    std::wstring* errorMessage = nullptr,
    const std::function<bool()>& shouldCancel = {});

}  // namespace fasticc
