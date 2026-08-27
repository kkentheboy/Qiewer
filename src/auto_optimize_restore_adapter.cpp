#include "auto_optimize.h"
#include "restore_engine.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

namespace fasticc {

// The legacy analyzer remains compiled as a compatibility/provenance layer. It fills
// AutoOptimizePlan fields used by existing UI/tests and, critically, preserves Qiewer's
// alpha-aware sampling contract. Pixel output is still owned by Restore V13 below.
bool BuildLegacyAutoOptimizePlan(
    const DecodedImage& source,
    AutoOptimizePlan& plan,
    const std::function<bool()>& shouldCancel);

namespace {

inline float Clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }

inline float SrgbToLinear(float x) {
    x = Clamp01(x);
    return x <= 0.04045f ? x / 12.92f : std::pow((x + 0.055f) / 1.055f, 2.4f);
}
inline float LinearToSrgb(float x) {
    x = std::max(0.0f, x);
    return x <= 0.0031308f ? 12.92f * x : 1.055f * std::pow(x, 1.0f / 2.4f) - 0.055f;
}
inline BYTE UnpremultiplyByte(BYTE premultiplied, BYTE alpha) {
    if (alpha == 0) return 0;
    return static_cast<BYTE>(std::clamp(
        (static_cast<int>(premultiplied) * 255 + static_cast<int>(alpha) / 2) /
            static_cast<int>(alpha),
        0, 255));
}
inline BYTE PremultiplyByte(BYTE straight, BYTE alpha) {
    return static_cast<BYTE>((static_cast<unsigned>(straight) * alpha + 127u) / 255u);
}
inline float LinearChannel(BYTE premultiplied, BYTE alpha) {
    if (alpha == 0) return 0.0f;
    return SrgbToLinear(static_cast<float>(UnpremultiplyByte(premultiplied, alpha)) / 255.0f);
}
inline BYTE PremultiplyChannel(float srgb, BYTE alpha) {
    const int straight = static_cast<int>(std::lround(Clamp01(srgb) * 255.0f));
    return PremultiplyByte(static_cast<BYTE>(std::clamp(straight, 0, 255)), alpha);
}

void CopyStaticImageMetadata(const DecodedImage& source, DecodedImage& target) {
    target.width = source.width;
    target.height = source.height;
    target.sourceWidth = source.sourceWidth ? source.sourceWidth : source.width;
    target.sourceHeight = source.sourceHeight ? source.sourceHeight : source.height;
    target.maximumDecodedEdge = source.maximumDecodedEdge;
    target.outputWidth = source.outputWidth;
    target.outputHeight = source.outputHeight;
    target.editPreview = source.editPreview;
    target.recipeRevision = source.recipeRevision;
    target.usedEmbeddedIcc = source.usedEmbeddedIcc;
    target.ignoredBrokenIcc = source.ignoredBrokenIcc;
    target.fromRawPreview = source.fromRawPreview;
    target.fromPsdPreview = source.fromPsdPreview;
    target.sequenceProxy = source.sequenceProxy;
    target.displayProxy = source.displayProxy;
    target.animationSource = source.animationSource;
}

const std::vector<BYTE>* SourcePixels(const DecodedImage& source) {
    if (!source.srgbPixels.empty()) return &source.srgbPixels;
    if (!source.displayPixels.empty()) return &source.displayPixels;
    return nullptr;
}

bool ValidateSource(const DecodedImage& source) {
    const auto* pixels = SourcePixels(source);
    if (!pixels || source.width == 0 || source.height == 0) return false;
    const std::uint64_t required = static_cast<std::uint64_t>(source.width) * source.height * 4ull;
    return required <= static_cast<std::uint64_t>(SIZE_MAX) && pixels->size() == static_cast<std::size_t>(required);
}

struct VisibleRegion {
    BYTE alphaThreshold = 32u;
    cv::Rect bounds{};
    std::size_t visibleCount = 0u;
    bool fullFrame = false;
};

bool FindVisibleRegion(const DecodedImage& source, VisibleRegion& region) {
    region = VisibleRegion{};
    const auto* pixels = SourcePixels(source);
    if (!pixels || source.width == 0u || source.height == 0u) return false;
    std::size_t primaryCount = 0u;
    for (std::size_t o = 3u; o < pixels->size(); o += 4u) {
        if ((*pixels)[o] >= 32u) ++primaryCount;
    }
    if (primaryCount < 16u) return false;
    region.alphaThreshold = primaryCount >= 256u ? 32u : 2u;
    int minX = static_cast<int>(source.width), minY = static_cast<int>(source.height);
    int maxX = -1, maxY = -1;
    for (unsigned int y = 0; y < source.height; ++y) {
        const std::size_t row = static_cast<std::size_t>(y) * source.width * 4u;
        for (unsigned int x = 0; x < source.width; ++x) {
            const BYTE a = (*pixels)[row + static_cast<std::size_t>(x) * 4u + 3u];
            if (a < region.alphaThreshold) continue;
            ++region.visibleCount;
            minX = std::min(minX, static_cast<int>(x)); minY = std::min(minY, static_cast<int>(y));
            maxX = std::max(maxX, static_cast<int>(x)); maxY = std::max(maxY, static_cast<int>(y));
        }
    }
    if (region.visibleCount < 16u || maxX < minX || maxY < minY) return false;
    region.bounds = cv::Rect(minX, minY, maxX - minX + 1, maxY - minY + 1);
    region.fullFrame = region.bounds.x == 0 && region.bounds.y == 0 &&
        region.bounds.width == static_cast<int>(source.width) &&
        region.bounds.height == static_cast<int>(source.height) &&
        region.visibleCount == static_cast<std::size_t>(source.width) * source.height;
    return true;
}

cv::Mat ToStraightBgr8(const DecodedImage& source) {
    const auto* pixels = SourcePixels(source);
    if (!pixels) return {};
    cv::Mat out(static_cast<int>(source.height), static_cast<int>(source.width), CV_8UC3);
    for (int y = 0; y < out.rows; ++y) {
        cv::Vec3b* dst = out.ptr<cv::Vec3b>(y);
        const std::size_t row = static_cast<std::size_t>(y) * source.width * 4u;
        for (int x = 0; x < out.cols; ++x) {
            const std::size_t o = row + static_cast<std::size_t>(x) * 4u;
            const BYTE a = (*pixels)[o + 3u];
            dst[x][0] = UnpremultiplyByte((*pixels)[o + 0u], a);
            dst[x][1] = UnpremultiplyByte((*pixels)[o + 1u], a);
            dst[x][2] = UnpremultiplyByte((*pixels)[o + 2u], a);
        }
    }
    return out;
}

std::shared_ptr<DecodedImage> FromStraightBgr8(
    const DecodedImage& source,
    const cv::Mat& bgr,
    bool produceDisplayPixels) {
    if (bgr.empty() || bgr.type() != CV_8UC3 ||
        bgr.cols != static_cast<int>(source.width) || bgr.rows != static_cast<int>(source.height)) return nullptr;
    const auto* input = SourcePixels(source);
    if (!input) return nullptr;
    auto out = std::make_shared<DecodedImage>();
    CopyStaticImageMetadata(source, *out);
    out->srgbPixels.resize(input->size());
    for (int y = 0; y < bgr.rows; ++y) {
        const cv::Vec3b* src = bgr.ptr<cv::Vec3b>(y);
        const std::size_t row = static_cast<std::size_t>(y) * source.width * 4u;
        for (int x = 0; x < bgr.cols; ++x) {
            const std::size_t o = row + static_cast<std::size_t>(x) * 4u;
            const BYTE a = (*input)[o + 3u];
            out->srgbPixels[o + 0u] = PremultiplyByte(src[x][0], a);
            out->srgbPixels[o + 1u] = PremultiplyByte(src[x][1], a);
            out->srgbPixels[o + 2u] = PremultiplyByte(src[x][2], a);
            out->srgbPixels[o + 3u] = a;
        }
    }
    if (produceDisplayPixels) out->displayPixels = out->srgbPixels;
    return out;
}

cv::Mat ToFloatBgr(const cv::Mat& bgr8) {
    cv::Mat f;
    bgr8.convertTo(f, CV_32FC3, 1.0 / 255.0);
    return f;
}

cv::Mat MakeLuminanceOnlyTarget(const cv::Mat& sourceBgr8, const cv::Mat& targetBgr8) {
    cv::Mat srcLab, targetLab;
    cv::cvtColor(ToFloatBgr(sourceBgr8), srcLab, cv::COLOR_BGR2Lab);
    cv::cvtColor(ToFloatBgr(targetBgr8), targetLab, cv::COLOR_BGR2Lab);
    std::vector<cv::Mat> srcCh, targetCh;
    cv::split(srcLab, srcCh);
    cv::split(targetLab, targetCh);
    targetCh[0].copyTo(srcCh[0]);
    cv::merge(srcCh, srcLab);
    cv::Mat bgrFloat, bgr8;
    cv::cvtColor(srcLab, bgrFloat, cv::COLOR_Lab2BGR);
    bgrFloat.convertTo(bgr8, CV_8UC3, 255.0);
    return bgr8;
}

std::filesystem::path CascadeRoot() {
#ifdef _WIN32
    wchar_t modulePath[32768]{};
    const DWORD n = GetModuleFileNameW(nullptr, modulePath, static_cast<DWORD>(std::size(modulePath)));
    if (n > 0 && n < std::size(modulePath)) return std::filesystem::path(modulePath).parent_path() / L"haarcascades";
#endif
    return std::filesystem::current_path() / "haarcascades";
}

struct RestoreRun {
    cv::Mat sourceBgr;
    cv::Mat targetBgr;
    restore::ProcessStats stats;
};

bool RunRestore(
    const DecodedImage& source,
    const std::function<bool()>& shouldCancel,
    RestoreRun& run) {
    if (!ValidateSource(source)) return false;
    if (shouldCancel && shouldCancel()) return false;
    VisibleRegion visible;
    if (!FindVisibleRegion(source, visible)) return false;
    run.sourceBgr = ToStraightBgr8(source);
    if (run.sourceBgr.empty()) return false;

    cv::Mat restoreInput;
    cv::Mat validMask;
    if (visible.fullFrame) {
        restoreInput = run.sourceBgr;
    } else {
        // Do not let fully transparent canvas pixels own Tone/Scene/WB statistics. Crop to the
        // visible alpha bounds and fill holes below the legacy alpha threshold with the mean of
        // visible straight RGB. Those pixels are analysis padding only and are never committed.
        restoreInput = run.sourceBgr(visible.bounds).clone();
        validMask = cv::Mat(visible.bounds.height, visible.bounds.width, CV_8U, cv::Scalar(0));
        const auto* pixels = SourcePixels(source);
        cv::Vec3d sum(0.0, 0.0, 0.0);
        std::size_t count = 0u;
        for (int y = 0; y < visible.bounds.height; ++y) {
            cv::Vec3b* row = restoreInput.ptr<cv::Vec3b>(y);
            unsigned char* mask = validMask.ptr<unsigned char>(y);
            const int sy = visible.bounds.y + y;
            for (int x = 0; x < visible.bounds.width; ++x) {
                const int sx = visible.bounds.x + x;
                const std::size_t o = (static_cast<std::size_t>(sy) * source.width + static_cast<unsigned>(sx)) * 4u;
                if ((*pixels)[o + 3u] < visible.alphaThreshold) continue;
                mask[x] = 255u; sum += cv::Vec3d(row[x]); ++count;
            }
        }
        const cv::Vec3b fill = count ? cv::Vec3b(
            static_cast<unsigned char>(std::lround(sum[0] / count)),
            static_cast<unsigned char>(std::lround(sum[1] / count)),
            static_cast<unsigned char>(std::lround(sum[2] / count))) : cv::Vec3b(0,0,0);
        for (int y = 0; y < restoreInput.rows; ++y) {
            cv::Vec3b* row = restoreInput.ptr<cv::Vec3b>(y);
            const unsigned char* mask = validMask.ptr<unsigned char>(y);
            for (int x = 0; x < restoreInput.cols; ++x) if (mask[x] == 0u) row[x] = fill;
        }
    }

    restore::Options options;
    options.backend = restore::Backend::Auto;
    options.enable_skin_v5 = true;
    options.enable_scene = true;
    options.enable_gamut_guard = true;
    options.enable_chroma_only = true;
    options.cascade_root = CascadeRoot();
    options.stage_callback = [&](const char*) {
        if (shouldCancel && shouldCancel()) throw std::runtime_error("qiewer_auto_optimize_cancelled");
    };

    std::string error;
    // OpenCV's OpenCL enable flag is process-global. Keep Restore jobs serialized, but make waiting
    // cancellable so switching images cannot leave a stale edit blocked behind another large frame.
    static std::mutex restoreMutex;
    std::unique_lock<std::mutex> lock(restoreMutex, std::defer_lock);
    while (!lock.try_lock()) {
        if (shouldCancel && shouldCancel()) return false;
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
    }
    cv::Mat processed = restore::processImage(restoreInput, options, run.stats, error);
    if (shouldCancel && shouldCancel()) return false;
    if (processed.empty() || !error.empty()) return false;

    if (visible.fullFrame) {
        run.targetBgr = processed;
    } else {
        run.targetBgr = run.sourceBgr.clone();
        const auto* pixels = SourcePixels(source);
        for (int y = 0; y < visible.bounds.height; ++y) {
            const cv::Vec3b* src = processed.ptr<cv::Vec3b>(y);
            cv::Vec3b* dst = run.targetBgr.ptr<cv::Vec3b>(visible.bounds.y + y) + visible.bounds.x;
            const int sy = visible.bounds.y + y;
            for (int x = 0; x < visible.bounds.width; ++x) {
                const int sx = visible.bounds.x + x;
                const std::size_t o = (static_cast<std::size_t>(sy) * source.width + static_cast<unsigned>(sx)) * 4u;
                if ((*pixels)[o + 3u] >= visible.alphaThreshold) dst[x] = src[x];
            }
        }
    }
    return true;
}

std::shared_ptr<DecodedImage> ComposeLab(
    const DecodedImage& original,
    const DecodedImage& luminanceOptimized,
    const DecodedImage& colorOptimized,
    float luminanceStrength,
    float colorStrength,
    bool produceDisplayPixels) {
    if (!ValidateSource(original) || !ValidateSource(luminanceOptimized) || !ValidateSource(colorOptimized) ||
        original.width != luminanceOptimized.width || original.height != luminanceOptimized.height ||
        original.width != colorOptimized.width || original.height != colorOptimized.height) return nullptr;

    luminanceStrength = Clamp01(luminanceStrength);
    colorStrength = Clamp01(colorStrength);
    // Product default: exact Restore output. This fast path is deliberate: no second Lab round-trip
    // is allowed to change the V13 algorithm's bytes at 100%/100%.
    if (luminanceStrength >= 0.999999f && colorStrength >= 0.999999f) {
        auto exact = std::make_shared<DecodedImage>(colorOptimized);
        if (!produceDisplayPixels) exact->displayPixels.clear();
        else if (exact->displayPixels.empty()) exact->displayPixels = exact->srgbPixels;
        return exact;
    }

    const cv::Mat src8 = ToStraightBgr8(original);
    const cv::Mat lum8 = ToStraightBgr8(luminanceOptimized);
    const cv::Mat col8 = ToStraightBgr8(colorOptimized);
    if (src8.empty() || lum8.empty() || col8.empty()) return nullptr;
    cv::Mat srcLab, lumLab, colLab;
    cv::cvtColor(ToFloatBgr(src8), srcLab, cv::COLOR_BGR2Lab);
    cv::cvtColor(ToFloatBgr(lum8), lumLab, cv::COLOR_BGR2Lab);
    cv::cvtColor(ToFloatBgr(col8), colLab, cv::COLOR_BGR2Lab);
    cv::parallel_for_(cv::Range(0, srcLab.rows), [&](const cv::Range& r) {
        for (int y = r.start; y < r.end; ++y) {
            cv::Vec3f* s = srcLab.ptr<cv::Vec3f>(y);
            const cv::Vec3f* l = lumLab.ptr<cv::Vec3f>(y);
            const cv::Vec3f* c = colLab.ptr<cv::Vec3f>(y);
            for (int x = 0; x < srcLab.cols; ++x) {
                s[x][0] += (l[x][0] - s[x][0]) * luminanceStrength;
                s[x][1] += (c[x][1] - s[x][1]) * colorStrength;
                s[x][2] += (c[x][2] - s[x][2]) * colorStrength;
            }
        }
    });
    cv::Mat bgrFloat, bgr8;
    cv::cvtColor(srcLab, bgrFloat, cv::COLOR_Lab2BGR);
    bgrFloat.convertTo(bgr8, CV_8UC3, 255.0);
    return FromStraightBgr8(original, bgr8, produceDisplayPixels);
}

void BlendPixelBuffers(const std::vector<BYTE>& source, const std::vector<BYTE>& target,
                       float strength, std::vector<BYTE>& output) {
    output.resize(source.size());
    for (std::size_t offset = 0; offset + 3u < source.size(); offset += 4u) {
        const BYTE sa = source[offset + 3u], ta = target[offset + 3u];
        const BYTE oa = static_cast<BYTE>(std::lround(std::clamp(
            sa * (1.0f - strength) + ta * strength, 0.0f, 255.0f)));
        for (std::size_t channel = 0; channel < 3u; ++channel) {
            const float left = LinearChannel(source[offset + channel], sa);
            const float right = LinearChannel(target[offset + channel], ta);
            output[offset + channel] = PremultiplyChannel(
                LinearToSrgb(left * (1.0f - strength) + right * strength), oa);
        }
        output[offset + 3u] = oa;
    }
}

} // namespace

bool BuildAutoOptimizePlan(const DecodedImage& source, AutoOptimizePlan& plan,
                           const std::function<bool()>& shouldCancel) {
    if (!ValidateSource(source) || (shouldCancel && shouldCancel())) return false;
    // Preserve the established alpha-aware plan contract and compatibility fields. Restore V13
    // owns actual output generation; the legacy plan remains metadata/UI provenance only.
    if (!BuildLegacyAutoOptimizePlan(source, plan, shouldCancel)) return false;
    plan.restoreEngineActive = true;
    plan.mode = "restore_v13_cpp";
    return true;
}

bool BuildAutoOptimizeComponents(const DecodedImage& source, const AutoOptimizePlan& plan,
                                 std::shared_ptr<DecodedImage>& luminanceOptimized,
                                 std::shared_ptr<DecodedImage>& colorOptimized,
                                 const std::function<bool()>& shouldCancel,
                                 bool produceDisplayPixels) {
    luminanceOptimized.reset();
    colorOptimized.reset();
    if (!plan.restoreEngineActive) return false;
    RestoreRun run;
    if (!RunRestore(source, shouldCancel, run)) return false;
    colorOptimized = FromStraightBgr8(source, run.targetBgr, produceDisplayPixels);
    if (!colorOptimized) return false;
    const cv::Mat lumTarget = MakeLuminanceOnlyTarget(run.sourceBgr, run.targetBgr);
    luminanceOptimized = FromStraightBgr8(source, lumTarget, produceDisplayPixels);
    return static_cast<bool>(luminanceOptimized);
}

std::shared_ptr<DecodedImage> ComposeAutoOptimizeComponents(
    const DecodedImage& original, const DecodedImage& luminanceOptimized,
    const DecodedImage& colorOptimized, float luminanceStrength, float colorStrength,
    bool produceDisplayPixels) {
    return ComposeLab(original, luminanceOptimized, colorOptimized,
                      luminanceStrength, colorStrength, produceDisplayPixels);
}

std::shared_ptr<DecodedImage> ApplyAutoOptimizeSplit(
    const DecodedImage& source, const AutoOptimizePlan& plan,
    float luminanceStrength, float colorStrength,
    const std::function<bool()>& shouldCancel, bool produceDisplayPixels) {
    std::shared_ptr<DecodedImage> lum, color;
    if (!BuildAutoOptimizeComponents(source, plan, lum, color, shouldCancel, produceDisplayPixels)) return nullptr;
    if (shouldCancel && shouldCancel()) return nullptr;
    return ComposeLab(source, *lum, *color, luminanceStrength, colorStrength, produceDisplayPixels);
}

std::shared_ptr<DecodedImage> ApplyAutoOptimize(
    const DecodedImage& source, const AutoOptimizePlan& plan, float strength,
    const std::function<bool()>& shouldCancel, bool produceDisplayPixels) {
    return ApplyAutoOptimizeSplit(source, plan, strength, strength, shouldCancel, produceDisplayPixels);
}

std::shared_ptr<DecodedImage> BlendImages(const DecodedImage& original, const DecodedImage& optimized,
                                          float strength, bool produceDisplayPixels) {
    if (original.width != optimized.width || original.height != optimized.height) return nullptr;
    const auto* source = SourcePixels(original);
    const auto* target = SourcePixels(optimized);
    if (!source || !target || source->size() != target->size()) return nullptr;
    auto result = std::make_shared<DecodedImage>();
    CopyStaticImageMetadata(original, *result);
    strength = Clamp01(strength);
    BlendPixelBuffers(*source, *target, strength, result->srgbPixels);
    if (produceDisplayPixels) result->displayPixels = result->srgbPixels;
    return result;
}

} // namespace fasticc
