#include "chroma_key.h"
#ifdef FASTICC_HAVE_OPENCV
#include <opencv2/imgproc.hpp>
#endif
#include "preview_proxy.h"
#include "thread_pool.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <limits>
#include <new>
#include <vector>

namespace fasticc {
namespace {

struct RgbF {
    float r = 0.0f;
    float g = 0.0f;
    float b = 0.0f;
};

struct LabF {
    float l = 0.0f;
    float a = 0.0f;
    float b = 0.0f;
};

float Clamp01(float value) {
    return std::clamp(value, 0.0f, 1.0f);
}

const std::array<float, 256>& SrgbLinearLut() {
    static const std::array<float, 256> table = [] {
        std::array<float, 256> values{};
        for (std::size_t index = 0; index < values.size(); ++index) {
            const float value = static_cast<float>(index) / 255.0f;
            values[index] = value <= 0.04045f
                ? value / 12.92f
                : std::pow((value + 0.055f) / 1.055f, 2.4f);
        }
        return values;
    }();
    return table;
}

float SrgbToLinear(float value) {
    // Chroma distance generation used to execute pow() three times per pixel.
    // Interpolating a 256-entry transfer-function LUT keeps sub-byte accuracy
    // (important after premultiplied-alpha unmixing) while removing the hot pow.
    const float scaled = Clamp01(value) * 255.0f;
    const int low = std::clamp(static_cast<int>(scaled), 0, 255);
    const int high = std::min(low + 1, 255);
    const float fraction = scaled - static_cast<float>(low);
    const auto& table = SrgbLinearLut();
    return table[static_cast<std::size_t>(low)] +
        (table[static_cast<std::size_t>(high)] - table[static_cast<std::size_t>(low)]) * fraction;
}

const std::array<float, 4097>& CbrtLut() {
    static const std::array<float, 4097> table = [] {
        std::array<float, 4097> values{};
        for (std::size_t index = 0; index < values.size(); ++index) {
            values[index] = std::cbrt(static_cast<float>(index) / 4096.0f);
        }
        return values;
    }();
    return table;
}

float FastCbrt01(float value) {
    const float scaled = Clamp01(value) * 4096.0f;
    const int low = std::clamp(static_cast<int>(scaled), 0, 4096);
    const int high = std::min(low + 1, 4096);
    const float fraction = scaled - static_cast<float>(low);
    const auto& table = CbrtLut();
    return table[static_cast<std::size_t>(low)] +
        (table[static_cast<std::size_t>(high)] - table[static_cast<std::size_t>(low)]) * fraction;
}

LabF ToOklab(RgbF rgb) {
    const float r = SrgbToLinear(rgb.r);
    const float g = SrgbToLinear(rgb.g);
    const float b = SrgbToLinear(rgb.b);
    const float l = 0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b;
    const float m = 0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b;
    const float s = 0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b;
    const float l3 = FastCbrt01(l);
    const float m3 = FastCbrt01(m);
    const float s3 = FastCbrt01(s);
    return LabF{
        0.2104542553f * l3 + 0.7936177850f * m3 - 0.0040720468f * s3,
        1.9779984951f * l3 - 2.4285922050f * m3 + 0.4505937099f * s3,
        0.0259040371f * l3 + 0.7827717662f * m3 - 0.8086757660f * s3};
}

RgbF StraightRgbAt(const std::vector<BYTE>& pixels, std::size_t offset) {
    if (offset + 3u >= pixels.size()) return {};
    const float alpha = pixels[offset + 3u] / 255.0f;
    if (alpha <= 1.0f / 255.0f) return {};
    // Qiewer stores BGRA premultiplied pixels.
    return RgbF{
        Clamp01((pixels[offset + 2u] / 255.0f) / alpha),
        Clamp01((pixels[offset + 1u] / 255.0f) / alpha),
        Clamp01((pixels[offset + 0u] / 255.0f) / alpha)};
}

constexpr float kDistanceCacheRange = 0.5f;

float ColorDistance(const LabF& left, const LabF& right) {
    // Chroma is intentionally weighted more than lightness. This makes one
    // picked background color tolerate illumination variation without eating
    // similarly bright foreground colors as aggressively.
    const float dl = (left.l - right.l) * 0.58f;
    const float da = left.a - right.a;
    const float db = left.b - right.b;
    return std::sqrt(dl * dl + da * da + db * db);
}

float SmoothStep(float edge0, float edge1, float x) {
    if (edge1 <= edge0) return x >= edge1 ? 1.0f : 0.0f;
    const float t = Clamp01((x - edge0) / (edge1 - edge0));
    return t * t * (3.0f - 2.0f * t);
}

void SoftenMask(
    std::vector<std::uint8_t>& mask,
    std::uint32_t width,
    std::uint32_t height,
    int fixedRadius,
    bool adaptiveEdge,
    int maximumAdaptiveRadius,
    const std::vector<std::uint8_t>* localSelection = nullptr) {
    fixedRadius = std::clamp(fixedRadius, 1, 6);
    maximumAdaptiveRadius = std::clamp(maximumAdaptiveRadius, 1, 6);
    const int maximumRadius = adaptiveEdge ? maximumAdaptiveRadius : fixedRadius;
    const std::size_t count = static_cast<std::size_t>(width) * height;
    // Distance (low nibble) + the nearest boundary's adaptive radius (high
    // nibble) fit in one byte. This keeps the adaptive matte at the same memory
    // cost as the old fixed-radius distance field even for very large images.
    const std::uint8_t farDistance = static_cast<std::uint8_t>(
        std::min(15, maximumRadius + 2));
    const auto pack = [](std::uint8_t distance, std::uint8_t radius) noexcept {
        return static_cast<std::uint8_t>(
            (static_cast<unsigned>(std::clamp<int>(radius, 1, 6)) << 4) |
            (static_cast<unsigned>(distance) & 0x0Fu));
    };
    const auto packedDistance = [](std::uint8_t value) noexcept {
        return static_cast<std::uint8_t>(value & 0x0Fu);
    };
    const auto packedRadius = [](std::uint8_t value) noexcept {
        return static_cast<std::uint8_t>(std::max<unsigned>(1u, value >> 4));
    };
    std::vector<std::uint8_t> boundaryField(
        count, pack(farDistance, static_cast<std::uint8_t>(fixedRadius)));

    const auto isRemoved = [&](std::size_t index) noexcept {
        return mask[index] >= 128u;
    };
    const auto maskAt = [&](int x, int y) noexcept -> float {
        x = std::clamp(x, 0, static_cast<int>(width) - 1);
        y = std::clamp(y, 0, static_cast<int>(height) - 1);
        const std::size_t index = static_cast<std::size_t>(y) * width +
            static_cast<std::size_t>(x);
        if (localSelection && (*localSelection)[index] == 0u) {
            return 0.0f;
        }
        return mask[index] / 255.0f;
    };
    const auto estimateBoundaryRadius = [&](int x, int y) noexcept {
        if (!adaptiveEdge) return fixedRadius;
        // A steep mask gradient is an already-sharp edge and should stay around
        // 1px. A shallow transition is usually antialiasing, defocus or a
        // genuinely soft subject edge, so let the matte span farther. The mask
        // is evaluated before feathering, so this measures source edge softness
        // rather than our own blur.
        int intermediateSamples = 0;
        for (int dy = -1; dy <= 1; ++dy) {
            for (int dx = -1; dx <= 1; ++dx) {
                const float value = maskAt(x + dx, y + dy);
                if (value > 0.04f && value < 0.96f) ++intermediateSamples;
            }
        }
        // A purely binary 3x3 neighbourhood is a genuinely hard edge (including
        // diagonal/corner boundaries). Do not infer "soft" merely because a
        // central-difference gradient happens to cancel there.
        if (intermediateSamples == 0) return 1;
        const float gx = std::fabs(maskAt(x + 1, y) - maskAt(x - 1, y));
        const float gy = std::fabs(maskAt(x, y + 1) - maskAt(x, y - 1));
        const float gradient = std::min(1.0f, std::sqrt(gx * gx + gy * gy));
        int radius = 1;
        if (gradient < 0.17f) radius = 6;
        else if (gradient < 0.28f) radius = 5;
        else if (gradient < 0.42f) radius = 4;
        else if (gradient < 0.60f) radius = 3;
        else if (gradient < 0.78f) radius = 2;
        // A transition covering multiple neighbouring samples is visibly soft
        // even when the local central gradient is moderately steep. Use that
        // support width as a second signal so antialiased/defocused edges are
        // not collapsed back to a 1px matte.
        if (intermediateSamples >= 8) radius = std::max(radius, 5);
        else if (intermediateSamples >= 5) radius = std::max(radius, 4);
        else if (intermediateSamples >= 2) radius = std::max(radius, 2);
        return std::clamp(radius, 1, maximumAdaptiveRadius);
    };

    // Build a compact signed-distance field around the binary key boundary.
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t index = static_cast<std::size_t>(y) * width + x;
            if (localSelection && (*localSelection)[index] == 0u) continue;
            const bool removed = isRemoved(index);
            bool boundary = false;
            for (int dy = -1; dy <= 1 && !boundary; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    if (dx == 0 && dy == 0) continue;
                    const int nx = static_cast<int>(x) + dx;
                    const int ny = static_cast<int>(y) + dy;
                    if (nx < 0 || ny < 0 || nx >= static_cast<int>(width) ||
                        ny >= static_cast<int>(height)) continue;
                    const std::size_t next = static_cast<std::size_t>(ny) * width +
                        static_cast<std::uint32_t>(nx);
                    if (localSelection && (*localSelection)[next] == 0u) {
                        if (removed) boundary = true;
                        continue;
                    }
                    if (isRemoved(next) != removed) {
                        boundary = true;
                        break;
                    }
                }
            }
            if (boundary) {
                const int radius = estimateBoundaryRadius(
                    static_cast<int>(x), static_cast<int>(y));
                boundaryField[index] = pack(0u, static_cast<std::uint8_t>(radius));
            }
        }
    }

    const auto relaxFrom = [&](std::uint8_t current, std::uint8_t neighbour) noexcept {
        std::uint8_t bestDistance = packedDistance(current);
        std::uint8_t bestRadius = packedRadius(current);
        const std::uint8_t neighbourDistance = packedDistance(neighbour);
        const std::uint8_t candidateDistance = static_cast<std::uint8_t>(
            std::min<int>(farDistance, neighbourDistance + 1));
        const std::uint8_t candidateRadius = packedRadius(neighbour);
        if (candidateDistance < bestDistance ||
            (candidateDistance == bestDistance && candidateRadius > bestRadius)) {
            bestDistance = candidateDistance;
            bestRadius = candidateRadius;
        }
        return pack(bestDistance, bestRadius);
    };

    // Two-pass 8-neighbour chamfer propagation. The radius hint follows the
    // nearest boundary; ties prefer the softer edge so corners do not harden.
    for (std::uint32_t y = 0; y < height; ++y) {
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t index = static_cast<std::size_t>(y) * width + x;
            std::uint8_t best = boundaryField[index];
            if (x > 0) best = relaxFrom(best, boundaryField[index - 1u]);
            if (y > 0) {
                best = relaxFrom(best, boundaryField[index - width]);
                if (x > 0) best = relaxFrom(best, boundaryField[index - width - 1u]);
                if (x + 1u < width) best = relaxFrom(best, boundaryField[index - width + 1u]);
            }
            boundaryField[index] = best;
        }
    }
    for (std::uint32_t y = height; y-- > 0;) {
        for (std::uint32_t x = width; x-- > 0;) {
            const std::size_t index = static_cast<std::size_t>(y) * width + x;
            std::uint8_t best = boundaryField[index];
            if (x + 1u < width) best = relaxFrom(best, boundaryField[index + 1u]);
            if (y + 1u < height) {
                best = relaxFrom(best, boundaryField[index + width]);
                if (x > 0) best = relaxFrom(best, boundaryField[index + width - 1u]);
                if (x + 1u < width) best = relaxFrom(best, boundaryField[index + width + 1u]);
            }
            boundaryField[index] = best;
        }
    }

    for (std::size_t index = 0; index < count; ++index) {
        if (localSelection && (*localSelection)[index] == 0u) {
            mask[index] = 0u;
            continue;
        }
        const unsigned original = mask[index];
        const std::uint8_t distance = packedDistance(boundaryField[index]);
        const int radius = adaptiveEdge
            ? std::clamp<int>(packedRadius(boundaryField[index]), 1, maximumAdaptiveRadius)
            : fixedRadius;
        if (distance > static_cast<std::uint8_t>(radius)) continue;
        const float signedDistance = (static_cast<float>(distance) + 0.5f) *
            (isRemoved(index) ? 1.0f : -1.0f);
        const float spatial = SmoothStep(
            -static_cast<float>(radius), static_cast<float>(radius), signedDistance);
        const unsigned spatialByte = static_cast<unsigned>(std::lround(spatial * 255.0f));
        // Keep source colour-distance confidence dominant. The spatial term only
        // smooths the transition instead of washing out an otherwise certain key.
        const unsigned softened = (148u * original + 107u * spatialByte + 127u) / 255u;
        mask[index] = static_cast<std::uint8_t>(std::min(255u, softened));
    }
}

RgbF Lerp(RgbF a, RgbF b, float t) {
    t = Clamp01(t);
    return RgbF{
        a.r + (b.r - a.r) * t,
        a.g + (b.g - a.g) * t,
        a.b + (b.b - a.b) * t};
}

RgbF EstimateForeground(
    RgbF mixed,
    RgbF background,
    RgbF interior,
    bool hasInterior,
    float keepFraction,
    float removal) {
    keepFraction = std::max(0.08f, keepFraction);
    RgbF unmixed{
        Clamp01((mixed.r - (1.0f - keepFraction) * background.r) / keepFraction),
        Clamp01((mixed.g - (1.0f - keepFraction) * background.g) / keepFraction),
        Clamp01((mixed.b - (1.0f - keepFraction) * background.b) / keepFraction)};
    if (!hasInterior) {
        return Lerp(mixed, unmixed, std::min(0.68f, removal));
    }

    // Edge pixels from JPEGs/screenshots are often not a clean two-colour mix:
    // ringing, sharpening and resampling can create pale/grey fringes.  In that
    // case inverse compositing alone can amplify the fringe (especially when the
    // key colour is black).  Fit the observed pixel to the line between the key
    // colour and a robust retained-foreground sample.  A large residual means the
    // pixel contains contamination that the two-colour model cannot explain, so
    // trust the nearby retained foreground much more strongly.
    const float vr = interior.r - background.r;
    const float vg = interior.g - background.g;
    const float vb = interior.b - background.b;
    const float denominator = vr * vr + vg * vg + vb * vb;
    float residual = 0.0f;
    if (denominator > 1e-6f) {
        const float projection = Clamp01(((mixed.r - background.r) * vr +
            (mixed.g - background.g) * vg + (mixed.b - background.b) * vb) / denominator);
        const RgbF predicted{
            background.r + vr * projection,
            background.g + vg * projection,
            background.b + vb * projection};
        const float dr = mixed.r - predicted.r;
        const float dg = mixed.g - predicted.g;
        const float db = mixed.b - predicted.b;
        residual = std::sqrt(dr * dr + dg * dg + db * db);
    }

    const float contamination = Clamp01(residual / 0.14f);
    // The alpha transition already carries the edge softness. Once a trustworthy
    // retained colour exists, edge RGB should follow that foreground rather than
    // keep a pale/grey JPEG halo. This is deliberately strong: on a red glyph
    // over black, a pink anti-aliased fringe becomes red with lower alpha instead
    // of remaining opaque-looking pink.
    const float interiorWeight = Clamp01(
        0.78f + 0.18f * Clamp01(removal) + 0.04f * contamination);
    const RgbF reconstructed = Lerp(unmixed, interior, interiorWeight);
    return Lerp(reconstructed, interior, 0.45f * contamination);
}

}  // namespace

ChromaKeySample SampleChromaColor(
    const DecodedImage& image,
    std::uint32_t x,
    std::uint32_t y) {
    const auto& pixels = image.srgbPixels.empty() ? image.displayPixels : image.srgbPixels;
    if (image.width == 0 || image.height == 0 || x >= image.width || y >= image.height ||
        pixels.size() < static_cast<std::size_t>(image.width) * image.height * 4u) {
        return {};
    }
    const std::size_t offset = (static_cast<std::size_t>(y) * image.width + x) * 4u;
    const BYTE alphaByte = pixels[offset + 3u];
    if (alphaByte == 0u) return {};
    const RgbF rgb = StraightRgbAt(pixels, offset);
    return ChromaKeySample{
        static_cast<std::uint8_t>(std::lround(Clamp01(rgb.r) * 255.0f)),
        static_cast<std::uint8_t>(std::lround(Clamp01(rgb.g) * 255.0f)),
        static_cast<std::uint8_t>(std::lround(Clamp01(rgb.b) * 255.0f)),
        true};
}

std::shared_ptr<ChromaKeyDistanceCache> BuildChromaKeyDistanceCache(
    const DecodedImage& source,
    ChromaKeySample sample,
    std::wstring* errorMessage,
    const std::function<bool()>& shouldCancel) {
    if (errorMessage) errorMessage->clear();
    if (!sample.valid || source.width == 0 || source.height == 0) {
        if (errorMessage) *errorMessage = L"无效的抠像取样。";
        return {};
    }
    const auto& pixels = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
    const std::size_t count = static_cast<std::size_t>(source.width) * source.height;
    if (count > std::numeric_limits<std::size_t>::max() / 4u || pixels.size() < count * 4u) {
        if (errorMessage) *errorMessage = L"图像像素数据不完整。";
        return {};
    }
    try {
        auto cache = std::make_shared<ChromaKeyDistanceCache>();
        cache->width = source.width;
        cache->height = source.height;
        cache->sample = sample;
        cache->distanceQ.assign(count, std::numeric_limits<std::uint16_t>::max());
        const LabF target = ToOklab(RgbF{
            sample.red / 255.0f, sample.green / 255.0f, sample.blue / 255.0f});
        constexpr float scale = 65535.0f / kDistanceCacheRange;
        std::atomic_bool cancelled{false};
        auto processRows = [&](std::size_t firstRow, std::size_t lastRow) {
            for (std::size_t y = firstRow; y < lastRow; ++y) {
                if ((y & 31u) == 0u && shouldCancel && shouldCancel()) {
                    cancelled.store(true);
                    return;
                }
                for (std::uint32_t x = 0; x < source.width; ++x) {
                    const std::size_t index = y * source.width + x;
                    const std::size_t offset = index * 4u;
                    if (pixels[offset + 3u] == 0u) continue;
                    const float distance = std::min(kDistanceCacheRange,
                        ColorDistance(ToOklab(StraightRgbAt(pixels, offset)), target));
                    cache->distanceQ[index] = static_cast<std::uint16_t>(std::clamp<int>(
                        static_cast<int>(std::lround(distance * scale)), 0, 65535));
                }
            }
        };
        ParallelFor(0u, source.height, 32u, processRows, shouldCancel);
        if (cancelled.load() || (shouldCancel && shouldCancel())) {
            if (errorMessage) *errorMessage = L"抠像任务已取消。";
            return {};
        }
        return cache;
    } catch (const std::bad_alloc&) {
        if (errorMessage) *errorMessage = L"内存不足，无法建立抠像颜色缓存。";
        return {};
    } catch (...) {
        if (errorMessage) *errorMessage = L"建立抠像颜色缓存时发生异常。";
        return {};
    }
}

bool ChromaKeyDistanceCacheMatches(
    const ChromaKeyDistanceCache& cache,
    const DecodedImage& source,
    ChromaKeySample sample) noexcept {
    return sample.valid && cache.sample.valid && cache.width == source.width &&
        cache.height == source.height && cache.distanceQ.size() ==
            static_cast<std::size_t>(source.width) * source.height &&
        cache.sample.red == sample.red && cache.sample.green == sample.green &&
        cache.sample.blue == sample.blue;
}

std::shared_ptr<DecodedImage> BuildChromaKeyPreviewProxy(
    const DecodedImage& source,
    std::uint32_t maximumEdge,
    const std::function<bool()>& shouldCancel) {
    auto proxy = BuildPreviewProxy(source, maximumEdge, shouldCancel);
    if (!proxy) return {};
    proxy->animationSrgbFrames.clear();
    proxy->animationDisplayFrames.clear();
    proxy->animationDelaysMs.clear();
    return proxy;
}

std::shared_ptr<DecodedImage> ApplyChromaKey(
    const DecodedImage& source,
    ChromaKeySample sample,
    ChromaKeySelectionMode mode,
    ChromaKeyOptions options,
    std::wstring* errorMessage,
    const std::function<bool()>& shouldCancel,
    const ChromaKeyDistanceCache* distanceCache) {
    if (errorMessage) errorMessage->clear();
    if (!sample.valid || source.width == 0 || source.height == 0) {
        if (errorMessage) *errorMessage = L"无效的抠像取样。";
        return {};
    }
    const auto& pixels = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
    const std::size_t count = static_cast<std::size_t>(source.width) * source.height;
    if (count > std::numeric_limits<std::size_t>::max() / 4u || pixels.size() < count * 4u) {
        if (errorMessage) *errorMessage = L"图像像素数据不完整。";
        return {};
    }

    options.tolerance = std::clamp(options.tolerance, 0, 100);
    options.edgeRadius = std::clamp(options.edgeRadius, 1, 6);
    options.maximumAdaptiveEdgeRadius = std::clamp(options.maximumAdaptiveEdgeRadius, 1, 6);
    options.connectivityStrictness = std::clamp(options.connectivityStrictness, 0, 100);
    const int edgeSearchRadius = options.adaptiveEdge
        ? options.maximumAdaptiveEdgeRadius
        : options.edgeRadius;
    const float normalizedTolerance = options.tolerance / 100.0f;
    const float coreThreshold = 0.006f + 0.190f * normalizedTolerance;
    const float softThreshold = coreThreshold + 0.010f + 0.080f * normalizedTolerance;
    // Local connectivity is intentionally stricter than removal itself. At 0
    // the old behaviour is preserved; at 100 only strongly key-coloured pixels
    // may bridge the flood fill. Soft edge pixels are still recovered later by
    // the distance-field feather, so strictness does not make the matte jagged.
    const float strictness = options.connectivityStrictness / 100.0f;
    const float connectivityThreshold = softThreshold -
        (softThreshold - coreThreshold) * (0.90f * strictness);

    std::shared_ptr<ChromaKeyDistanceCache> ownedDistanceCache;
    if (!distanceCache || !ChromaKeyDistanceCacheMatches(*distanceCache, source, sample)) {
        ownedDistanceCache = BuildChromaKeyDistanceCache(source, sample, errorMessage, shouldCancel);
        if (!ownedDistanceCache) return {};
        distanceCache = ownedDistanceCache.get();
    }
    constexpr float distanceScale = kDistanceCacheRange / 65535.0f;

    try {
        std::vector<std::uint8_t> removal(count, 0u);
        // Local mode reuses one byte per pixel as both eligibility and flood
        // state: 0=not eligible, 1=eligible/unvisited, 2=connected.
        std::vector<std::uint8_t> eligible;
        if (mode == ChromaKeySelectionMode::Local) eligible.assign(count, 0u);

        std::atomic_bool cancelled{false};
        auto buildMaskRows = [&](std::size_t firstRow, std::size_t lastRow) {
            for (std::size_t y = firstRow; y < lastRow; ++y) {
                if ((y & 31u) == 0u && shouldCancel && shouldCancel()) {
                    cancelled.store(true);
                    return;
                }
                for (std::uint32_t x = 0; x < source.width; ++x) {
                    const std::size_t index = y * source.width + x;
                    const std::size_t offset = index * 4u;
                    if (pixels[offset + 3u] == 0u) continue;
                    const float distance = distanceCache->distanceQ[index] * distanceScale;
                    const float remove = 1.0f - SmoothStep(coreThreshold, softThreshold, distance);
                    removal[index] = static_cast<std::uint8_t>(std::clamp<int>(
                        static_cast<int>(std::lround(remove * 255.0f)), 0, 255));
                    if (!eligible.empty() && distance <= connectivityThreshold) eligible[index] = 1u;
                }
            }
        };
        ParallelFor(0u, source.height, 32u, buildMaskRows, shouldCancel);
        if (cancelled.load() || (shouldCancel && shouldCancel())) {
            if (errorMessage) *errorMessage = L"抠像任务已取消。";
            return {};
        }

        if (mode == ChromaKeySelectionMode::Local) {
            std::size_t seed = 0u;
            if (options.hasSeed && options.seedX < source.width && options.seedY < source.height) {
                seed = static_cast<std::size_t>(options.seedY) * source.width + options.seedX;
            } else {
                float best = std::numeric_limits<float>::max();
                for (std::size_t index = 0; index < count; ++index) {
                    if (!eligible[index]) continue;
                    const RgbF rgb = StraightRgbAt(pixels, index * 4u);
                    const float dr = rgb.r - sample.red / 255.0f;
                    const float dg = rgb.g - sample.green / 255.0f;
                    const float db = rgb.b - sample.blue / 255.0f;
                    const float score = dr * dr + dg * dg + db * db;
                    if (score < best) {
                        best = score;
                        seed = index;
                        if (score < 1e-9f) break;
                    }
                }
            }
            if (!eligible[seed]) {
                if (errorMessage) *errorMessage = L"取样点不在当前容差范围内。";
                return {};
            }
            bool connectedByOpenCv = false;
#ifdef FASTICC_HAVE_OPENCV
            // connectedComponents gives the same 8-connected ownership as the legacy queue,
            // but is substantially faster on ordinary-size images. Keep the packed queue for
            // very large frames and as an allocation/runtime fallback.
            if (count <= 8000000u) {
                try {
                    cv::Mat eligibleMat(static_cast<int>(source.height), static_cast<int>(source.width),
                                        CV_8U, eligible.data());
                    cv::Mat labels;
                    cv::connectedComponents(eligibleMat, labels, 8, CV_32S);
                    if (shouldCancel && shouldCancel()) {
                        if (errorMessage) *errorMessage = L"抠像任务已取消。";
                        return {};
                    }
                    const int seedLabel = labels.at<int>(static_cast<int>(seed / source.width),
                                                         static_cast<int>(seed % source.width));
                    if (seedLabel > 0) {
                        for (std::uint32_t y = 0; y < source.height; ++y) {
                            const int* lr = labels.ptr<int>(static_cast<int>(y));
                            for (std::uint32_t x = 0; x < source.width; ++x) {
                                const std::size_t index = static_cast<std::size_t>(y) * source.width + x;
                                const bool connected = lr[x] == seedLabel;
                                eligible[index] = connected ? 2u : 0u;
                                if (!connected) removal[index] = 0u;
                            }
                        }
                        connectedByOpenCv = true;
                    }
                } catch (const cv::Exception&) {
                    connectedByOpenCv = false;
                } catch (const std::bad_alloc&) {
                    connectedByOpenCv = false;
                }
            }
#endif
            if (!connectedByOpenCv) {
                std::vector<std::uint32_t> queue;
                queue.reserve(std::min<std::size_t>(count, 1024u * 1024u));
                eligible[seed] = 2u;
                queue.push_back(static_cast<std::uint32_t>(seed));
                std::size_t head = 0;
                while (head < queue.size()) {
                    if (shouldCancel && (head & 4095u) == 0u && shouldCancel()) {
                        if (errorMessage) *errorMessage = L"抠像任务已取消。";
                        return {};
                    }
                    const std::uint32_t current = queue[head++];
                    const int cx = static_cast<int>(current % source.width);
                    const int cy = static_cast<int>(current / source.width);
                    for (int dy = -1; dy <= 1; ++dy) {
                        for (int dx = -1; dx <= 1; ++dx) {
                            if (dx == 0 && dy == 0) continue;
                            const int nx = cx + dx;
                            const int ny = cy + dy;
                            if (nx < 0 || ny < 0 || nx >= static_cast<int>(source.width) ||
                                ny >= static_cast<int>(source.height)) continue;
                            const std::size_t next = static_cast<std::size_t>(ny) * source.width +
                                static_cast<std::size_t>(nx);
                            if (eligible[next] != 1u) continue;
                            eligible[next] = 2u;
                            queue.push_back(static_cast<std::uint32_t>(next));
                        }
                    }
                }
                for (std::size_t index = 0; index < count; ++index) {
                    const bool connected = eligible[index] == 2u;
                    eligible[index] = connected ? 1u : 0u;
                    if (!connected) removal[index] = 0u;
                }
            } else {
                for (std::size_t index = 0; index < count; ++index)
                    eligible[index] = eligible[index] == 2u ? 1u : 0u;
            }
        }

        SoftenMask(
            removal, source.width, source.height, options.edgeRadius,
            options.adaptiveEdge,
            options.fastPreview
                ? std::min(options.maximumAdaptiveEdgeRadius, 4)
                : options.maximumAdaptiveEdgeRadius,
            mode == ChromaKeySelectionMode::Local ? &eligible : nullptr);

        auto output = std::make_shared<DecodedImage>();
        output->width = source.width;
        output->height = source.height;
        output->usedEmbeddedIcc = source.usedEmbeddedIcc;
        output->ignoredBrokenIcc = source.ignoredBrokenIcc;
        output->fromRawPreview = source.fromRawPreview;
        output->fromPsdPreview = source.fromPsdPreview;
        output->displayProxy = false;
        output->sequenceProxy = false;
        output->srgbPixels.assign(count * 4u, 0u);
        const RgbF background{
            sample.red / 255.0f,
            sample.green / 255.0f,
            sample.blue / 255.0f};

        cancelled.store(false);
        auto writeRows = [&](std::size_t firstRow, std::size_t lastRow) {
            for (std::size_t y = firstRow; y < lastRow; ++y) {
                if ((y & 31u) == 0u && shouldCancel && shouldCancel()) {
                    cancelled.store(true);
                    return;
                }
            for (std::uint32_t x = 0; x < source.width; ++x) {
                const std::size_t index = static_cast<std::size_t>(y) * source.width + x;
                const std::size_t offset = index * 4u;
                const float oldAlpha = pixels[offset + 3u] / 255.0f;
                if (oldAlpha <= 0.0f) continue;
                const float remove = removal[index] / 255.0f;
                const float keep = 1.0f - remove;
                const float newAlpha = oldAlpha * keep;
                if (newAlpha <= 0.5f / 255.0f) continue;

                RgbF rgb = StraightRgbAt(pixels, offset);
                if (remove > 0.02f && keep < 0.985f) {
                    const auto maskAt = [&](int px, int py) {
                        px = std::clamp(px, 0, static_cast<int>(source.width) - 1);
                        py = std::clamp(py, 0, static_cast<int>(source.height) - 1);
                        return removal[static_cast<std::size_t>(py) * source.width +
                            static_cast<std::size_t>(px)] / 255.0f;
                    };
                    const float gx = maskAt(static_cast<int>(x) + 1, static_cast<int>(y)) -
                        maskAt(static_cast<int>(x) - 1, static_cast<int>(y));
                    const float gy = maskAt(static_cast<int>(x), static_cast<int>(y) + 1) -
                        maskAt(static_cast<int>(x), static_cast<int>(y) - 1);
                    const float length = std::sqrt(gx * gx + gy * gy);
                    RgbF interior{};
                    float interiorWeight = 0.0f;
                    const auto accumulateInterior = [&](int sx, int sy, float geometricWeight) {
                        if (sx < 0 || sy < 0 || sx >= static_cast<int>(source.width) ||
                            sy >= static_cast<int>(source.height)) return;
                        const std::size_t sampleIndex = static_cast<std::size_t>(sy) * source.width +
                            static_cast<std::size_t>(sx);
                        const float sampleRemoval = removal[sampleIndex] / 255.0f;
                        const std::size_t sampleOffset = sampleIndex * 4u;
                        const float sampleAlpha = pixels[sampleOffset + 3u] / 255.0f;
                        // Only sample pixels that are confidently retained.  This is
                        // the colour that will be extended/tinted into the soft edge.
                        if (sampleRemoval > 0.22f || sampleAlpha < 0.35f) return;
                        const float weight = geometricWeight *
                            (1.0f - sampleRemoval) * (0.35f + 0.65f * sampleAlpha);
                        if (weight <= 1e-6f) return;
                        const RgbF candidate = StraightRgbAt(pixels, sampleOffset);
                        interior.r += candidate.r * weight;
                        interior.g += candidate.g * weight;
                        interior.b += candidate.b * weight;
                        interiorWeight += weight;
                    };

                    if (length > 1e-5f) {
                        const float inwardX = -gx / length;
                        const float inwardY = -gy / length;
                        const float tangentX = -inwardY;
                        const float tangentY = inwardX;
                        // Interactive preview uses a short fan so the visible edge
                        // already has the correct foreground hue. Confirmation/save
                        // uses the wider robust fan below.
                        const int maxStep = options.fastPreview ? 4 : (7 + edgeSearchRadius);
                        const int maxLateral = options.fastPreview ? 1 : 2;
                        for (int step = 1; step <= maxStep; ++step) {
                            for (int lateral = -maxLateral; lateral <= maxLateral; ++lateral) {
                                const float lateralScale = static_cast<float>(lateral) * 0.75f;
                                const int sx = static_cast<int>(std::lround(
                                    static_cast<float>(x) + inwardX * step + tangentX * lateralScale));
                                const int sy = static_cast<int>(std::lround(
                                    static_cast<float>(y) + inwardY * step + tangentY * lateralScale));
                                const float geometricWeight = 1.0f /
                                    (0.75f + 0.38f * static_cast<float>(step) +
                                     0.28f * static_cast<float>(std::abs(lateral)));
                                accumulateInterior(sx, sy, geometricWeight);
                            }
                            if (interiorWeight > (options.fastPreview ? 1.5f : 3.0f) && step >= 2) break;
                        }
                    }
                    // Very flat/noisy mattes can make the gradient direction
                    // unreliable. Fall back to a retained-neighbour ring so thin
                    // glyph corners still inherit the correct foreground hue.
                    if (interiorWeight <= 1e-5f) {
                        const int maxRadius = options.fastPreview ? 4 : (6 + edgeSearchRadius);
                        for (int radius = 1; radius <= maxRadius && interiorWeight <= 1e-5f; ++radius) {
                            for (int dy = -radius; dy <= radius; ++dy) {
                                for (int dx = -radius; dx <= radius; ++dx) {
                                    if (std::max(std::abs(dx), std::abs(dy)) != radius) continue;
                                    const float distance = std::sqrt(static_cast<float>(dx * dx + dy * dy));
                                    accumulateInterior(
                                        static_cast<int>(x) + dx, static_cast<int>(y) + dy,
                                        1.0f / (0.8f + distance));
                                }
                            }
                        }
                    }
                    const bool hasInterior = interiorWeight > 1e-5f;
                    if (hasInterior) {
                        interior.r /= interiorWeight;
                        interior.g /= interiorWeight;
                        interior.b /= interiorWeight;
                    }
                    rgb = EstimateForeground(rgb, background, interior, hasInterior, keep, remove);
                }

                const BYTE alphaByte = static_cast<BYTE>(std::clamp<int>(
                    static_cast<int>(std::lround(newAlpha * 255.0f)), 0, 255));
                output->srgbPixels[offset + 0u] = static_cast<BYTE>(std::clamp<int>(
                    static_cast<int>(std::lround(rgb.b * alphaByte)), 0, alphaByte));
                output->srgbPixels[offset + 1u] = static_cast<BYTE>(std::clamp<int>(
                    static_cast<int>(std::lround(rgb.g * alphaByte)), 0, alphaByte));
                output->srgbPixels[offset + 2u] = static_cast<BYTE>(std::clamp<int>(
                    static_cast<int>(std::lround(rgb.r * alphaByte)), 0, alphaByte));
                output->srgbPixels[offset + 3u] = alphaByte;
            }
            }
        };
        ParallelFor(0u, source.height, 16u, writeRows, shouldCancel);
        if (cancelled.load() || (shouldCancel && shouldCancel())) {
            if (errorMessage) *errorMessage = L"抠像任务已取消。";
            return {};
        }
        // Release temporary masks before duplicating the final sRGB pixels for
        // the current display profile. This keeps large-image peak memory much
        // lower than holding masks plus both final pixel planes at once.
        std::vector<std::uint8_t>().swap(removal);
        std::vector<std::uint8_t>().swap(eligible);
        // Leave displayPixels empty here. The UI rebuilds it for the current
        // monitor profile before creating the preview bitmap. Avoiding a second
        // full-size copy here materially lowers the peak for 8K images.
        output->displayPixels.clear();
        return output;
    } catch (const std::bad_alloc&) {
        if (errorMessage) *errorMessage = L"内存不足，无法生成抠像结果。";
        return {};
    } catch (...) {
        if (errorMessage) *errorMessage = L"生成抠像结果时发生异常。";
        return {};
    }
}

std::shared_ptr<DecodedImage> RestoreChromaKeySelection(
    const DecodedImage& current,
    const DecodedImage& baseline,
    ChromaKeySample sample,
    ChromaKeySelectionMode mode,
    ChromaKeyOptions options,
    std::wstring* errorMessage,
    const std::function<bool()>& shouldCancel) {
    if (errorMessage) errorMessage->clear();
    if (current.width == 0u || current.height == 0u ||
        current.width != baseline.width || current.height != baseline.height) {
        if (errorMessage) *errorMessage = L"抠像恢复基准与当前图像尺寸不一致。";
        return {};
    }

    const auto& currentPixels = current.srgbPixels.empty() ? current.displayPixels : current.srgbPixels;
    const auto& baselinePixels = baseline.srgbPixels.empty() ? baseline.displayPixels : baseline.srgbPixels;
    const std::size_t count = static_cast<std::size_t>(current.width) * current.height;
    if (count > std::numeric_limits<std::size_t>::max() / 4u ||
        currentPixels.size() < count * 4u || baselinePixels.size() < count * 4u) {
        if (errorMessage) *errorMessage = L"抠像恢复像素数据不完整。";
        return {};
    }

    // Key the immutable baseline only to recover the exact soft selection mask.
    // The resulting RGB values are intentionally ignored; the alpha ratio
    // encodes the selection after local flood fill and adaptive feathering.
    auto selected = ApplyChromaKey(
        baseline, sample, mode, options, errorMessage, shouldCancel, nullptr);
    if (!selected) return {};
    const auto& selectedPixels = selected->srgbPixels.empty()
        ? selected->displayPixels
        : selected->srgbPixels;
    if (selectedPixels.size() < count * 4u) {
        if (errorMessage) *errorMessage = L"无法生成抠像恢复选择。";
        return {};
    }

    try {
        auto output = std::make_shared<DecodedImage>();
        output->width = current.width;
        output->height = current.height;
        output->usedEmbeddedIcc = current.usedEmbeddedIcc;
        output->ignoredBrokenIcc = current.ignoredBrokenIcc;
        output->fromRawPreview = current.fromRawPreview;
        output->fromPsdPreview = current.fromPsdPreview;
        output->displayProxy = false;
        output->sequenceProxy = false;
        output->srgbPixels.resize(count * 4u);

        std::atomic_bool cancelled{false};
        auto restoreRows = [&](std::size_t firstRow, std::size_t lastRow) {
            for (std::size_t y = firstRow; y < lastRow; ++y) {
                if ((y & 31u) == 0u && shouldCancel && shouldCancel()) {
                    cancelled.store(true);
                    return;
                }
                for (std::uint32_t x = 0; x < current.width; ++x) {
                    const std::size_t offset =
                        (y * static_cast<std::size_t>(current.width) + x) * 4u;
                    const float baselineAlpha = baselinePixels[offset + 3u] / 255.0f;
                    float restore = 0.0f;
                    if (baselineAlpha > 1e-6f) {
                        const float currentAlpha = currentPixels[offset + 3u] / 255.0f;
                        const float selectedAlpha = selectedPixels[offset + 3u] / 255.0f;
                        // Treat alpha loss as the accumulated chroma-selection mask.
                        // Subtraction is set subtraction (M := max(0, M - S)), not
                        // another multiplicative blend.  Converting the amount to
                        // a lerp fraction makes subtracting the same soft selection
                        // restore the baseline exactly, including feathered pixels.
                        const float currentRemoval = std::clamp(
                            1.0f - currentAlpha / baselineAlpha, 0.0f, 1.0f);
                        const float subtractRemoval = std::clamp(
                            1.0f - selectedAlpha / baselineAlpha, 0.0f, 1.0f);
                        if (currentRemoval > 1e-6f) {
                            restore = std::clamp(subtractRemoval / currentRemoval, 0.0f, 1.0f);
                        }
                    }
                    for (std::size_t channel = 0; channel < 4u; ++channel) {
                        const float value = currentPixels[offset + channel] * (1.0f - restore) +
                            baselinePixels[offset + channel] * restore;
                        output->srgbPixels[offset + channel] = static_cast<BYTE>(
                            std::clamp<int>(static_cast<int>(std::lround(value)), 0, 255));
                    }
                }
            }
        };
        ParallelFor(0u, current.height, 32u, restoreRows, shouldCancel);
        if (cancelled.load() || (shouldCancel && shouldCancel())) {
            if (errorMessage) *errorMessage = L"抠像恢复任务已取消。";
            return {};
        }
        output->displayPixels.clear();
        return output;
    } catch (const std::bad_alloc&) {
        if (errorMessage) *errorMessage = L"内存不足，无法恢复抠像区域。";
        return {};
    } catch (...) {
        if (errorMessage) *errorMessage = L"恢复抠像区域时发生异常。";
        return {};
    }
}

}  // namespace fasticc
