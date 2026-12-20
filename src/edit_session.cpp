#include "edit_session.h"
#include "annotation_projection.h"
#include "thread_pool.h"

#include <algorithm>
#include <atomic>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>
#include <string_view>
#include <utility>

namespace fasticc {
namespace {

std::atomic<std::uint64_t> g_nextMaskContentId{1u};

constexpr float kPi = 3.14159265358979323846f;

float Clamp01(float v) noexcept { return std::clamp(v, 0.0f, 1.0f); }
float ClampSigned100(float v) noexcept { return std::clamp(v, -100.0f, 100.0f); }

bool NearlyEqual(float a, float b, float epsilon = 1e-6f) noexcept {
    return std::fabs(a - b) <= epsilon;
}
bool NearlyEqual(double a, double b, double epsilon = 1e-9) noexcept {
    return std::fabs(a - b) <= epsilon;
}

class RenderSignatureBuilder final {
public:
    void AddBytes(const void* data, std::size_t size) noexcept {
        const auto* bytes = static_cast<const std::uint8_t*>(data);
        for (std::size_t i = 0u; i < size; ++i) {
            hash_ ^= bytes[i];
            hash_ *= 1099511628211ull;
        }
    }

    template <typename T>
    void Add(const T& value) noexcept {
        AddBytes(&value, sizeof(value));
    }

    void AddText(std::string_view value) noexcept {
        const std::uint64_t size = static_cast<std::uint64_t>(value.size());
        Add(size);
        AddBytes(value.data(), value.size());
    }

    void AddFloat(float value) noexcept {
        const auto quantized = static_cast<std::int64_t>(std::llround(
            static_cast<double>(value) * 1000000.0));
        Add(quantized);
    }

    std::uint64_t Finish() const noexcept { return hash_; }

private:
    std::uint64_t hash_ = 1469598103934665603ull;
};

void AddLegacyAutoOptimizeRenderInputs(
    RenderSignatureBuilder& signature,
    const AutoOptimizePlan& plan) noexcept {
    for (const float value : plan.shadowAb) signature.AddFloat(value);
    for (const float value : plan.midtoneAb) signature.AddFloat(value);
    for (const float value : plan.highlightAb) signature.AddFloat(value);
    signature.AddFloat(plan.blackPoint);
    signature.AddFloat(plan.whitePoint);
    signature.AddFloat(plan.shadowStrength);
    signature.AddFloat(plan.highlightStrength);
    signature.Add(plan.whiteBalanceApplied);
    signature.Add(plan.levelsApplied);
}

void AddAutoOptimizeRenderInputs(
    RenderSignatureBuilder& signature,
    const AutoOptimizePlan& plan) noexcept {
    signature.Add(plan.restoreEngineActive);
    if (plan.restoreEngineActive) {
        // Restore currently renders from source + SDK engine version. The
        // legacy analyzer fields below are provenance only and are excluded.
        signature.Add(kRestoreArtifactEngineVersion);
        signature.AddText(plan.mode);
        return;
    }
    AddLegacyAutoOptimizeRenderInputs(signature, plan);
}

bool AutoPlanEqual(const AutoOptimizePlan& a, const AutoOptimizePlan& b) noexcept {
    if (a.restoreEngineActive != b.restoreEngineActive) return false;
    // Restore analysis/provenance is intentionally not compared here. The
    // legacy comparator remains only for the non-Restore renderer.
    if (a.restoreEngineActive) return a.mode == b.mode;
    return a.shadowAb == b.shadowAb && a.midtoneAb == b.midtoneAb &&
        a.highlightAb == b.highlightAb && NearlyEqual(a.blackPoint, b.blackPoint) &&
        NearlyEqual(a.whitePoint, b.whitePoint) && NearlyEqual(a.shadowStrength, b.shadowStrength) &&
        NearlyEqual(a.highlightStrength, b.highlightStrength) &&
        a.whiteBalanceApplied == b.whiteBalanceApplied && a.levelsApplied == b.levelsApplied;
}

AutoOptimizeIntent EffectiveIntent(const AutoOptimizeState& state) noexcept {
    if (state.intentValid) return state.intent;
    return AutoOptimizeIntent{
        state.enabled,
        state.strength,
        state.colorStrength,
        state.luminanceStrength};
}

bool AutoStateIntentEqual(const AutoOptimizeState& a, const AutoOptimizeState& b) noexcept {
    const AutoOptimizeIntent ai = EffectiveIntent(a);
    const AutoOptimizeIntent bi = EffectiveIntent(b);
    if (ai.enabled != bi.enabled || a.planValid != b.planValid ||
        !NearlyEqual(ai.correctionStrength, bi.correctionStrength) ||
        !NearlyEqual(ai.denoiseStrength, bi.denoiseStrength) ||
        !NearlyEqual(ai.saturationStrength, bi.saturationStrength)) {
        return false;
    }
    if (!a.planValid) return true;

    // Restore is an artifact-producing SDK call. Its analysis/provenance
    // fields are not replay inputs: rendering calls RunRestore again instead
    // of applying this plan. They therefore cannot create a user history step
    // or make a saved recipe dirty. The engine selection itself does affect
    // the rendering path and remains part of the persisted edit intent.
    if (a.plan.restoreEngineActive != b.plan.restoreEngineActive) return false;
    if (a.plan.restoreEngineActive) {
        const RestoreArtifactRef& aa = a.restoreArtifact.Valid()
            ? a.restoreArtifact : a.plan.restoreArtifact;
        const RestoreArtifactRef& bb = b.restoreArtifact.Valid()
            ? b.restoreArtifact : b.plan.restoreArtifact;
        if (aa.Valid() || bb.Valid()) return RestoreArtifactSemanticEqual(aa, bb);
        return true;
    }

    // The non-Restore compatibility renderer still consumes its legacy plan.
    return AutoPlanEqual(a.plan, b.plan);
}

bool AutoStateIntentEqualIgnoringRestoreRuntime(
    const AutoOptimizeState& a,
    const AutoOptimizeState& b) noexcept {
    const AutoOptimizeIntent ai = EffectiveIntent(a);
    const AutoOptimizeIntent bi = EffectiveIntent(b);
    if (ai.enabled != bi.enabled || a.planValid != b.planValid ||
        !NearlyEqual(ai.correctionStrength, bi.correctionStrength) ||
        !NearlyEqual(ai.denoiseStrength, bi.denoiseStrength) ||
        !NearlyEqual(ai.saturationStrength, bi.saturationStrength)) {
        return false;
    }
    if (!a.planValid) return true;
    if (a.plan.restoreEngineActive != b.plan.restoreEngineActive) return false;
    // Restore artifacts and diagnostics are runtime metadata. The caller
    // needs to match the editable intent while deliberately ignoring those
    // fields, without copying the plan's strings/vectors in a noexcept path.
    if (a.plan.restoreEngineActive) return true;
    return AutoPlanEqual(a.plan, b.plan);
}

bool ColorStateEqual(const ColorAdjustmentState& a, const ColorAdjustmentState& b) noexcept {
    return NearlyEqual(a.exposureEv, b.exposureEv) && NearlyEqual(a.contrast, b.contrast) &&
        NearlyEqual(a.highlights, b.highlights) && NearlyEqual(a.shadows, b.shadows) &&
        NearlyEqual(a.temperature, b.temperature) && NearlyEqual(a.tint, b.tint) &&
        NearlyEqual(a.vibrance, b.vibrance) &&
        NearlyEqual(a.saturation, b.saturation) && NearlyEqual(a.hslHueDegrees, b.hslHueDegrees) &&
        NearlyEqual(a.hslSaturation, b.hslSaturation) && NearlyEqual(a.hslLightness, b.hslLightness) &&
        NearlyEqual(a.texture, b.texture) && NearlyEqual(a.clarity, b.clarity) &&
        NearlyEqual(a.dehaze, b.dehaze) && NearlyEqual(a.vignette, b.vignette) &&
        NearlyEqual(a.grain, b.grain) &&
        a.invert == b.invert && NearlyEqual(a.grainSize, b.grainSize);
}



bool AnnotationObjectEqual(const AnnotationObject& a, const AnnotationObject& b) noexcept {
    if (a.id != b.id || a.enabled != b.enabled || a.tool != b.tool || a.effect != b.effect ||
        !NearlyEqual(a.brushRadius, b.brushRadius) || a.points.size() != b.points.size()) return false;
    for (std::size_t i = 0; i < a.points.size(); ++i) {
        if (!NearlyEqual(a.points[i].u, b.points[i].u) || !NearlyEqual(a.points[i].v, b.points[i].v)) return false;
    }
    if (a.erasures.size()!=b.erasures.size()) return false;
    for (std::size_t i=0;i<a.erasures.size();++i) {
        const auto& aa=a.erasures[i];const auto& bb=b.erasures[i];
        if (!NearlyEqual(aa.radiusU,bb.radiusU)||!NearlyEqual(aa.radiusV,bb.radiusV)||
            aa.points.size()!=bb.points.size()) return false;
        for (std::size_t j=0;j<aa.points.size();++j)
            if (!NearlyEqual(aa.points[j].u,bb.points[j].u)||!NearlyEqual(aa.points[j].v,bb.points[j].v)) return false;
    }
    return true;
}

bool AnnotationStateEqual(const AnnotationState& a, const AnnotationState& b) noexcept {
    if (a.revision != b.revision || a.nextId != b.nextId || a.objects.size() != b.objects.size()) return false;
    for (std::size_t i = 0; i < a.objects.size(); ++i) {
        if (!AnnotationObjectEqual(a.objects[i], b.objects[i])) return false;
    }
    return true;
}

bool RestoreRuntimeStateEquivalent(
    const EditSessionState& a,
    const EditSessionState& b) noexcept {
    const bool sameBase = a.renderBaseState == b.renderBaseState ||
        (a.renderBaseState && b.renderBaseState &&
            RestoreRuntimeStateEquivalent(*a.renderBaseState, *b.renderBaseState));
    return sameBase &&
        a.convertToCmyk == b.convertToCmyk &&
        a.convertToRgb == b.convertToRgb &&
        AutoStateIntentEqualIgnoringRestoreRuntime(a.autoOptimize, b.autoOptimize) &&
        ColorStateEqual(a.color, b.color) && MaskStateEqual(a.mask, b.mask) &&
        MatteBackgroundEqual(a.matte, b.matte) &&
        CropStateEqual(a.crop, b.crop) && AnnotationStateEqual(a.annotation, b.annotation);
}

bool CanonicalRestoreState(const EditSessionState& state) noexcept {
    const AutoOptimizeIntent intent = EffectiveIntent(state.autoOptimize);
    return intent.enabled && state.autoOptimize.planValid &&
        state.autoOptimize.plan.restoreEngineActive &&
        !state.renderBaseState && state.mask.chromaOperations.empty();
}

bool RestoreRuntimeRefConflicts(
    const EditSessionState& state,
    const RestoreArtifactRef& ref) noexcept {
    if (state.autoOptimize.restoreArtifact.Valid() &&
        !RestoreArtifactSemanticEqual(state.autoOptimize.restoreArtifact, ref)) {
        return true;
    }
    return state.autoOptimize.plan.restoreArtifact.Valid() &&
        !RestoreArtifactSemanticEqual(state.autoOptimize.plan.restoreArtifact, ref);
}

void SetRestoreRuntimeMetadata(
    EditSessionState& state,
    const RestoreArtifactRef& ref,
    const RestoreDiagnostics& diagnostics) {
    state.autoOptimize.restoreArtifact = ref;
    state.autoOptimize.plan.restoreArtifact = ref;
    state.autoOptimize.restoreDiagnostics = diagnostics;
    state.autoOptimize.plan.restoreDiagnostics = diagnostics;
}

int RestoreStatusRank(RestoreSdkRunStatus status) noexcept {
    switch (status) {
        case RestoreSdkRunStatus::Cancelled: return 4;
        case RestoreSdkRunStatus::Failed: return 3;
        case RestoreSdkRunStatus::Unavailable: return 2;
        case RestoreSdkRunStatus::Success: return 1;
    }
    return 3;
}

void MergeRestoreRenderResult(
    EditSessionRenderResult& destination,
    const EditSessionRenderResult& source) {
    if (!source.restoreRequested) return;
    if (!destination.restoreRequested) {
        destination = source;
        return;
    }
    const int destinationRank = RestoreStatusRank(destination.restoreStatus);
    const int sourceRank = RestoreStatusRank(source.restoreStatus);
    destination.restoreDegraded = destination.restoreDegraded || source.restoreDegraded;
    destination.restoreArtifactEligible =
        destination.restoreArtifactEligible && source.restoreArtifactEligible;
    if (sourceRank >= destinationRank) {
        destination.restoreStatus = source.restoreStatus;
        destination.restoreDiagnostics = source.restoreDiagnostics;
        destination.restoreLuminance = source.restoreLuminance;
        destination.restoreColor = source.restoreColor;
    }
    if (destination.restoreDegraded) destination.restoreArtifactEligible = false;
}

void MergeAutoOptimizeResult(
    EditSessionRenderResult& destination,
    const AutoOptimizeComponentsResult& source,
    bool artifactEligible) {
    if (!source.requested) return;
    EditSessionRenderResult converted;
    converted.restoreRequested = true;
    converted.restoreStatus = source.status;
    converted.restoreDiagnostics = source.diagnostics;
    converted.restoreDegraded = source.degraded;
    converted.restoreArtifactEligible = artifactEligible && source.ArtifactEligible();
    converted.restoreLuminance = source.luminance;
    converted.restoreColor = source.color;
    MergeRestoreRenderResult(destination, converted);
}

void CopyMetadata(const DecodedImage& source, DecodedImage& target) {
    target.sourceWidth = source.sourceWidth;
    target.sourceHeight = source.sourceHeight;
    target.maximumDecodedEdge = source.maximumDecodedEdge;
    target.outputWidth = source.outputWidth;
    target.outputHeight = source.outputHeight;
    target.editPreview = source.editPreview;
    target.recipeRevision = source.recipeRevision;
    target.usedEmbeddedIcc = source.usedEmbeddedIcc;
    target.ignoredBrokenIcc = source.ignoredBrokenIcc;
    target.sourceCmyk = source.sourceCmyk;
    target.fromRawPreview = source.fromRawPreview;
    target.fromPsdPreview = source.fromPsdPreview;
    target.sequenceProxy = source.sequenceProxy;
    target.displayProxy = source.displayProxy;
    target.progressiveDraft = source.progressiveDraft;
    target.firstFrameOnly = source.firstFrameOnly;
    target.animationSource = source.animationSource;
}

std::shared_ptr<DecodedImage> CloneImage(const DecodedImage& source) {
    // Display-prepared bytes may contain the monitor transform. They cannot
    // become editable working pixels, including on the identity path.
    const std::size_t count = static_cast<std::size_t>(source.width) * source.height;
    if (!source.width || !source.height || count > std::numeric_limits<std::size_t>::max() / 4u ||
        source.srgbPixels.size() < count * 4u) return {};
    auto result = std::make_shared<DecodedImage>();
    result->width = source.width;
    result->height = source.height;
    CopyMetadata(source, *result);
    result->srgbPixels = source.srgbPixels;
    result->displayPixels.clear();
    return result;
}

float SrgbToLinear(float c) noexcept {
    c = Clamp01(c);
    return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f);
}

float LinearToSrgb(float c) noexcept {
    c = Clamp01(c);
    return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

struct Hsl { float h = 0.0f; float s = 0.0f; float l = 0.0f; };

Hsl RgbToHsl(float r, float g, float b) noexcept {
    const float maxv = std::max({r, g, b});
    const float minv = std::min({r, g, b});
    const float d = maxv - minv;
    Hsl out{};
    out.l = (maxv + minv) * 0.5f;
    if (d <= 1e-7f) return out;
    out.s = d / (1.0f - std::fabs(2.0f * out.l - 1.0f));
    if (maxv == r) out.h = std::fmod((g - b) / d, 6.0f);
    else if (maxv == g) out.h = (b - r) / d + 2.0f;
    else out.h = (r - g) / d + 4.0f;
    out.h *= 60.0f;
    if (out.h < 0.0f) out.h += 360.0f;
    return out;
}

float HueSection(float p, float q, float t) noexcept {
    if (t < 0.0f) t += 1.0f;
    if (t > 1.0f) t -= 1.0f;
    if (t < 1.0f / 6.0f) return p + (q - p) * 6.0f * t;
    if (t < 1.0f / 2.0f) return q;
    if (t < 2.0f / 3.0f) return p + (q - p) * (2.0f / 3.0f - t) * 6.0f;
    return p;
}

void HslToRgb(const Hsl& hsl, float& r, float& g, float& b) noexcept {
    if (hsl.s <= 1e-7f) {
        r = g = b = Clamp01(hsl.l);
        return;
    }
    const float q = hsl.l < 0.5f ? hsl.l * (1.0f + hsl.s)
        : hsl.l + hsl.s - hsl.l * hsl.s;
    const float p = 2.0f * hsl.l - q;
    const float h = hsl.h / 360.0f;
    r = HueSection(p, q, h + 1.0f / 3.0f);
    g = HueSection(p, q, h);
    b = HueSection(p, q, h - 1.0f / 3.0f);
}

// Separable, alpha-weighted box mean. Transparent neighbours contribute no
// colour; clipped windows are normalized by their actual coverage. Scratch
// storage belongs to this render, and cancellation is observed on both axes.
float InterleavedGradientNoise(unsigned x, unsigned y) noexcept {
    // Jimenez 2014 Interleaved Gradient Noise normalized to zero-mean [-0.49, +0.49] LSB.
    const float fx = static_cast<float>(x);
    const float fy = static_cast<float>(y);
    const float inner = 0.06711056f * fx + 0.00583715f * fy;
    const float fracInner = inner - std::floor(inner);
    const float outer = 52.9829189f * fracInner;
    const float ign = outer - std::floor(outer);
    return (ign - 0.5f) * 0.98f;
}

const std::array<float, 256>& ReciprocalAlphaLut() noexcept {
    static const std::array<float, 256> lut = [] {
        std::array<float, 256> values{};
        values[0] = 0.0f;
        for (std::size_t i = 1u; i < values.size(); ++i) {
            values[i] = 1.0f / static_cast<float>(i);
        }
        return values;
    }();
    return lut;
}

std::size_t SpatialRowsPerSlice(unsigned width, unsigned height) noexcept {
    return std::max<std::size_t>(
        (static_cast<std::size_t>(height) + 15u) / 16u,
        (65536u + std::max<unsigned>(width, 1u) - 1u) / std::max<unsigned>(width, 1u));
}

bool ParallelBoxMean(
    const float* values,
    const float* alphaPlane,
    unsigned w,
    unsigned h,
    unsigned radius,
    std::vector<float>& scratchSum,
    std::vector<float>& scratchWeight,
    std::vector<float>& mean,
    const std::function<bool()>& cancel) {
    const std::size_t count = static_cast<std::size_t>(w) * h;
    scratchSum.resize(count);
    scratchWeight.resize(count);
    mean.resize(count);

    std::atomic_bool cancelled{false};
    const std::size_t rowsPerSlice = SpatialRowsPerSlice(w, h);
    const auto horizPass = [&](std::size_t firstRow, std::size_t lastRow) {
        for (std::size_t y = firstRow; y < lastRow; ++y) {
            if ((y == firstRow || (y & 63u) == 0u) && cancel && cancel()) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            double sum = 0.0;
            double weight = 0.0;
            unsigned next = 0u;
            const std::size_t rowBase = y * w;
            for (unsigned x = 0u; x < w; ++x) {
                const auto end = static_cast<unsigned>(
                    std::min<std::uint64_t>(w, static_cast<std::uint64_t>(x) + radius + 1u));
                for (; next < end; ++next) {
                    const std::size_t idx = rowBase + next;
                    const float a = alphaPlane[idx];
                    sum += static_cast<double>(values[idx]) * a;
                    weight += a;
                }
                if (x > radius) {
                    const std::size_t outIdx = rowBase + (x - radius - 1u);
                    const float a = alphaPlane[outIdx];
                    sum -= static_cast<double>(values[outIdx]) * a;
                    weight -= a;
                }
                scratchSum[rowBase + x] = static_cast<float>(sum);
                scratchWeight[rowBase + x] = static_cast<float>(weight);
            }
        }
    };
    if (!ParallelFor(0u, h, rowsPerSlice, horizPass, cancel, TaskPriority::Interactive) ||
        cancelled.load(std::memory_order_relaxed)) {
        return false;
    }

    const std::size_t colsPerSlice = std::max<std::size_t>(
        (static_cast<std::size_t>(w) + 15u) / 16u,
        (65536u + std::max<unsigned>(h, 1u) - 1u) / std::max<unsigned>(h, 1u));
    const auto vertPass = [&](std::size_t firstCol, std::size_t lastCol) {
        for (std::size_t x = firstCol; x < lastCol; ++x) {
            if ((x == firstCol || (x & 63u) == 0u) && cancel && cancel()) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            double sum = 0.0;
            double weight = 0.0;
            unsigned next = 0u;
            for (unsigned y = 0u; y < h; ++y) {
                const auto end = static_cast<unsigned>(
                    std::min<std::uint64_t>(h, static_cast<std::uint64_t>(y) + radius + 1u));
                for (; next < end; ++next) {
                    const std::size_t idx = static_cast<std::size_t>(next) * w + x;
                    sum += scratchSum[idx];
                    weight += scratchWeight[idx];
                }
                if (y > radius) {
                    const std::size_t outIdx = static_cast<std::size_t>(y - radius - 1u) * w + x;
                    sum -= scratchSum[outIdx];
                    weight -= scratchWeight[outIdx];
                }
                const std::size_t dstIdx = static_cast<std::size_t>(y) * w + x;
                mean[dstIdx] = weight > 1e-8 ? static_cast<float>(sum / weight) : values[dstIdx];
            }
        }
    };
    return ParallelFor(0u, w, colsPerSlice, vertPass, cancel, TaskPriority::Interactive) &&
        !cancelled.load(std::memory_order_relaxed);
}

bool ParallelLocalMinimum(
    std::vector<float>& values,
    unsigned w,
    unsigned h,
    unsigned radius,
    const std::function<bool()>& cancel) {
    std::vector<float> scratch(values.size());
    std::atomic_bool cancelled{false};

    const std::size_t rowsPerSlice = SpatialRowsPerSlice(w, h);
    const auto horizMin = [&](std::size_t firstRow, std::size_t lastRow) {
        std::vector<unsigned> queue(w);
        for (std::size_t row = firstRow; row < lastRow; ++row) {
            if ((row == firstRow || (row & 63u) == 0u) && cancel && cancel()) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            const std::size_t base = row * w;
            unsigned head = 0u, tail = 0u, next = 0u;
            for (unsigned p = 0u; p < w; ++p) {
                const auto end = static_cast<unsigned>(
                    std::min<std::uint64_t>(w, static_cast<std::uint64_t>(p) + radius + 1u));
                for (; next < end; ++next) {
                    while (tail > head && values[base + queue[tail - 1u]] >= values[base + next]) --tail;
                    queue[tail++] = next;
                }
                while (tail > head && static_cast<std::uint64_t>(queue[head]) + radius < p) ++head;
                scratch[base + p] = values[base + queue[head]];
            }
        }
    };
    if (!ParallelFor(0u, h, rowsPerSlice, horizMin, cancel, TaskPriority::Interactive) ||
        cancelled.load(std::memory_order_relaxed)) {
        return false;
    }

    const std::size_t colsPerSlice = std::max<std::size_t>(
        (static_cast<std::size_t>(w) + 15u) / 16u,
        (65536u + std::max<unsigned>(h, 1u) - 1u) / std::max<unsigned>(h, 1u));
    const auto vertMin = [&](std::size_t firstCol, std::size_t lastCol) {
        std::vector<unsigned> queue(h);
        for (std::size_t col = firstCol; col < lastCol; ++col) {
            if ((col == firstCol || (col & 63u) == 0u) && cancel && cancel()) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            unsigned head = 0u, tail = 0u, next = 0u;
            for (unsigned p = 0u; p < h; ++p) {
                const auto end = static_cast<unsigned>(
                    std::min<std::uint64_t>(h, static_cast<std::uint64_t>(p) + radius + 1u));
                for (; next < end; ++next) {
                    while (tail > head &&
                           scratch[static_cast<std::size_t>(queue[tail - 1u]) * w + col] >=
                           scratch[static_cast<std::size_t>(next) * w + col]) {
                        --tail;
                    }
                    queue[tail++] = next;
                }
                while (tail > head && static_cast<std::uint64_t>(queue[head]) + radius < p) ++head;
                values[static_cast<std::size_t>(p) * w + col] =
                    scratch[static_cast<std::size_t>(queue[head]) * w + col];
            }
        }
    };
    return ParallelFor(0u, w, colsPerSlice, vertMin, cancel, TaskPriority::Interactive) &&
        !cancelled.load(std::memory_order_relaxed);
}

bool LocalGuidedFilter(
    const float* guide,
    const float* input,
    const float* alphaPlane,
    unsigned w,
    unsigned h,
    unsigned radius,
    float eps,
    std::vector<float>& output,
    const std::function<bool()>& cancel) {
    const std::size_t count = static_cast<std::size_t>(w) * h;
    const unsigned edge = std::max(w, h);
    unsigned secondRadius = radius;
    // On tiny fixtures (< 32px), keep total 2-pass footprint strictly less than
    // half-edge so distant impulses preserve locality.
    if (edge < 32u && edge > 4u) {
        const unsigned halfMinusOne = (edge - 1u) / 2u;
        if (radius + secondRadius >= halfMinusOne) {
            secondRadius = radius >= halfMinusOne
                ? 1u
                : std::min(radius, std::max(1u, halfMinusOne - 1u - radius));
        }
    }

    const bool selfGuided = (guide == input);
    std::vector<float> scratchSum;
    std::vector<float> scratchWeight;
    std::vector<float> meanI;
    std::vector<float> meanII;
    std::vector<float> prod(count);
    const std::size_t sliceItems = std::max<std::size_t>((count + 15u) / 16u, 65536u);

    if (!ParallelBoxMean(guide, alphaPlane, w, h, radius, scratchSum, scratchWeight, meanI, cancel)) {
        return false;
    }

    if (!ParallelFor(0u, count, sliceItems, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) prod[i] = guide[i] * guide[i];
        }, cancel, TaskPriority::Interactive)) {
        return false;
    }
    if (!ParallelBoxMean(prod.data(), alphaPlane, w, h, radius, scratchSum, scratchWeight, meanII, cancel)) {
        return false;
    }

    std::vector<float> meanP;
    std::vector<float> meanIp;
    if (!selfGuided) {
        if (!ParallelBoxMean(input, alphaPlane, w, h, radius, scratchSum, scratchWeight, meanP, cancel)) {
            return false;
        }
        if (!ParallelFor(0u, count, sliceItems, [&](std::size_t begin, std::size_t end) {
                for (std::size_t i = begin; i < end; ++i) prod[i] = guide[i] * input[i];
            }, cancel, TaskPriority::Interactive)) {
            return false;
        }
        if (!ParallelBoxMean(prod.data(), alphaPlane, w, h, radius, scratchSum, scratchWeight, meanIp, cancel)) {
            return false;
        }
    }

    const std::vector<float>& refMeanP = selfGuided ? meanI : meanP;
    const std::vector<float>& refMeanIp = selfGuided ? meanII : meanIp;

    std::vector<float>& ak = prod;
    std::vector<float> bk(count);
    if (!ParallelFor(0u, count, sliceItems, [&](std::size_t begin, std::size_t end) {
            for (std::size_t i = begin; i < end; ++i) {
                const float mi = meanI[i];
                const float mp = refMeanP[i];
                const float varI = std::max(0.0f, meanII[i] - mi * mi);
                const float covIp = refMeanIp[i] - mi * mp;
                const float a = covIp / (varI + eps);
                ak[i] = a;
                bk[i] = mp - a * mi;
            }
        }, cancel, TaskPriority::Interactive)) {
        return false;
    }

    std::vector<float> meanA;
    std::vector<float> meanB;
    if (!ParallelBoxMean(ak.data(), alphaPlane, w, h, secondRadius, scratchSum, scratchWeight, meanA, cancel)) {
        return false;
    }
    if (!ParallelBoxMean(bk.data(), alphaPlane, w, h, secondRadius, scratchSum, scratchWeight, meanB, cancel)) {
        return false;
    }

    output.resize(count);
    return ParallelFor(0u, count, sliceItems, [&](std::size_t begin, std::size_t end) {
        for (std::size_t i = begin; i < end; ++i) {
            output[i] = Clamp01(meanA[i] * guide[i] + meanB[i]);
        }
    }, cancel, TaskPriority::Interactive);
}

bool ApplySpatialColorEffects(
    std::vector<float>& work,
    std::vector<float>& alphaPlane,
    unsigned w,
    unsigned h,
    const ColorAdjustmentState& state,
    const std::function<bool()>& cancel) {
    const float dehaze = ClampSigned100(state.dehaze) / 100.0f;
    const float texture = ClampSigned100(state.texture) / 100.0f;
    const float clarity = ClampSigned100(state.clarity) / 100.0f;
    if (dehaze == 0.0f && texture == 0.0f && clarity == 0.0f) return true;
    if (cancel && cancel()) return false;

    const std::size_t count = static_cast<std::size_t>(w) * h;
    const unsigned edge = std::max(w, h);
    const std::size_t rowsPerSlice = SpatialRowsPerSlice(w, h);
    const std::size_t sliceCount = (static_cast<std::size_t>(h) + rowsPerSlice - 1u) / rowsPerSlice;

    std::vector<float> field(count);
    std::vector<float> filtered;
    std::atomic_bool cancelled{false};

    if (dehaze != 0.0f) {
        struct AirSliceStat {
            std::array<std::uint64_t, 256> darkHist{};
            float maxLuma = -1.0f;
            std::size_t bestIndex = std::numeric_limits<std::size_t>::max();
            std::array<float, 3> bestBgr{1.0f, 1.0f, 1.0f};
            std::uint64_t validCount = 0u;
        };
        std::vector<AirSliceStat> sliceStats(sliceCount);
        std::vector<float> guideLuma(count);

        const auto darkPass = [&](std::size_t firstRow, std::size_t lastRow) {
            const std::size_t sliceIdx = firstRow / rowsPerSlice;
            AirSliceStat& stat = sliceStats[sliceIdx];
            for (std::size_t y = firstRow; y < lastRow; ++y) {
                if ((y == firstRow || (y & 63u) == 0u) && cancel && cancel()) {
                    cancelled.store(true, std::memory_order_relaxed);
                    return;
                }
                for (unsigned x = 0u; x < w; ++x) {
                    const std::size_t i = y * w + x;
                    const std::size_t off = i * 4u;
                    const float a = work[off + 3u];
                    if (a <= 0.0f) {
                        field[i] = 1.0f;
                        guideLuma[i] = 0.0f;
                        continue;
                    }
                    const float b = work[off + 0u];
                    const float g = work[off + 1u];
                    const float r = work[off + 2u];
                    const float dark = std::min({b, g, r});
                    const float luma = 0.0722f * b + 0.7152f * g + 0.2126f * r;
                    field[i] = dark;
                    guideLuma[i] = luma;
                    if (a >= 0.5f) {
                        const auto bin = static_cast<unsigned>(std::clamp<long>(
                            std::lround(Clamp01(dark) * 255.0f), 0l, 255l));
                        ++stat.darkHist[bin];
                        ++stat.validCount;
                        if (luma > stat.maxLuma || (luma == stat.maxLuma && i < stat.bestIndex)) {
                            stat.maxLuma = luma;
                            stat.bestIndex = i;
                            stat.bestBgr = {b, g, r};
                        }
                    }
                }
            }
        };
        if (!ParallelFor(0u, h, rowsPerSlice, darkPass, cancel, TaskPriority::Interactive) ||
            cancelled.load(std::memory_order_relaxed)) {
            return false;
        }

        std::array<std::uint64_t, 256> totalHist{};
        std::uint64_t totalValid = 0u;
        float globalMaxLuma = -1.0f;
        std::array<float, 3> air{1.0f, 1.0f, 1.0f};
        for (const auto& s : sliceStats) {
            totalValid += s.validCount;
            for (std::size_t bin = 0u; bin < 256u; ++bin) totalHist[bin] += s.darkHist[bin];
            if (s.maxLuma > globalMaxLuma) {
                globalMaxLuma = s.maxLuma;
                air = {std::max(0.1f, s.bestBgr[0]), std::max(0.1f, s.bestBgr[1]), std::max(0.1f, s.bestBgr[2])};
            }
        }
        const std::uint64_t topCount = totalValid > 0u
            ? std::max<std::uint64_t>(1u, totalValid / 1000u)
            : 0u;
        if (topCount > 1u) {
            std::uint64_t acc = 0u;
            unsigned thresholdBin = 255u;
            for (unsigned bin = 256u; bin-- > 0u;) {
                acc += totalHist[bin];
                thresholdBin = bin;
                if (acc >= topCount) break;
            }
            const float darkThreshold = static_cast<float>(thresholdBin) / 255.0f;
            struct AirAvgSlice { double b = 0.0, g = 0.0, r = 0.0; std::uint64_t cnt = 0u; };
            std::vector<AirAvgSlice> avgSlices(sliceCount);
            if (!ParallelFor(0u, h, rowsPerSlice, [&](std::size_t firstRow, std::size_t lastRow) {
                    AirAvgSlice& dst = avgSlices[firstRow / rowsPerSlice];
                    for (std::size_t i = firstRow * w; i < lastRow * w; ++i) {
                        const std::size_t off = i * 4u;
                        if (work[off + 3u] >= 0.5f && field[i] >= darkThreshold) {
                            dst.b += work[off + 0u];
                            dst.g += work[off + 1u];
                            dst.r += work[off + 2u];
                            ++dst.cnt;
                        }
                    }
                }, cancel, TaskPriority::Interactive)) {
                return false;
            }
            double sb = 0.0, sg = 0.0, sr = 0.0;
            std::uint64_t sc = 0u;
            for (const auto& s : avgSlices) {
                sb += s.b; sg += s.g; sr += s.r; sc += s.cnt;
            }
            if (sc > 0u) {
                air = {
                    std::max(0.1f, static_cast<float>(sb / static_cast<double>(sc))),
                    std::max(0.1f, static_cast<float>(sg / static_cast<double>(sc))),
                    std::max(0.1f, static_cast<float>(sr / static_cast<double>(sc)))};
            }
        }

        const std::size_t sliceItems = std::max<std::size_t>((count + 15u) / 16u, 65536u);
        if (!ParallelFor(0u, count, sliceItems, [&](std::size_t begin, std::size_t end) {
                for (std::size_t i = begin; i < end; ++i) {
                    const std::size_t off = i * 4u;
                    if (work[off + 3u] <= 0.0f) {
                        field[i] = 1.0f;
                        continue;
                    }
                    field[i] = std::min({
                        work[off + 0u] / air[0],
                        work[off + 1u] / air[1],
                        work[off + 2u] / air[2],
                        1.0f});
                }
            }, cancel, TaskPriority::Interactive)) {
            return false;
        }
        if (!ParallelLocalMinimum(field, w, h, std::max(1u, edge / 128u), cancel)) return false;
        if (!LocalGuidedFilter(
                guideLuma.data(), field.data(), alphaPlane.data(), w, h,
                std::max(1u, edge / 64u), 0.002f, filtered, cancel)) {
            return false;
        }
        if (!ParallelFor(0u, h, rowsPerSlice, [&](std::size_t firstRow, std::size_t lastRow) {
                for (std::size_t y = firstRow; y < lastRow; ++y) {
                    if ((y == firstRow || (y & 63u) == 0u) && cancel && cancel()) {
                        cancelled.store(true, std::memory_order_relaxed);
                        return;
                    }
                    for (unsigned x = 0u; x < w; ++x) {
                        const std::size_t i = y * w + x;
                        const std::size_t off = i * 4u;
                        if (work[off + 3u] <= 0.0f) continue;
                        const float transmission = std::max(0.25f, 1.0f - 0.85f * std::abs(dehaze) * filtered[i]);
                        for (unsigned c = 0u; c < 3u; ++c) {
                            const float value = work[off + c];
                            const float adjusted = dehaze > 0.0f
                                ? (value - air[c]) / transmission + air[c]
                                : value * transmission + air[c] * (1.0f - transmission);
                            work[off + c] = Clamp01(adjusted);
                        }
                    }
                }
            }, cancel, TaskPriority::Interactive) || cancelled.load(std::memory_order_relaxed)) {
            return false;
        }
    }

    if (texture == 0.0f && clarity == 0.0f) return true;
    if (!ParallelFor(0u, h, rowsPerSlice, [&](std::size_t firstRow, std::size_t lastRow) {
            for (std::size_t y = firstRow; y < lastRow; ++y) {
                if ((y == firstRow || (y & 63u) == 0u) && cancel && cancel()) {
                    cancelled.store(true, std::memory_order_relaxed);
                    return;
                }
                for (unsigned x = 0u; x < w; ++x) {
                    const std::size_t i = y * w + x;
                    const std::size_t off = i * 4u;
                    field[i] = work[off + 3u] > 0.0f
                        ? (0.0722f * work[off + 0u] + 0.7152f * work[off + 1u] + 0.2126f * work[off + 2u])
                        : 0.0f;
                }
            }
        }, cancel, TaskPriority::Interactive) || cancelled.load(std::memory_order_relaxed)) {
        return false;
    }

    for (unsigned effect = 0u; effect < 2u; ++effect) {
        const float amount = effect == 0u ? texture : clarity;
        if (amount == 0.0f) continue;
        if (effect == 0u) {
            // Texture targets fine-to-medium surface structure (fabric weave,
            // pores, hair, foliage) with a compact 2-pass alpha-weighted box
            // mean (smooth tent kernel scaled with edge, capped so it stays
            // distinct from Clarity). Avoid self-guided filtering with a small
            // eps, which attenuates detail in high-variance textured patches.
            const unsigned radius = std::clamp(edge / 1536u, 1u, 3u);
            std::vector<float> scratchSum;
            std::vector<float> scratchWeight;
            std::vector<float> firstPass;
            if (!ParallelBoxMean(field.data(), alphaPlane.data(), w, h, radius,
                    scratchSum, scratchWeight, firstPass, cancel) ||
                !ParallelBoxMean(firstPass.data(), alphaPlane.data(), w, h, radius,
                    scratchSum, scratchWeight, filtered, cancel)) {
                return false;
            }
        } else {
            const unsigned radius = std::max(2u, edge / 64u);
            const float eps = 0.035f;
            if (!LocalGuidedFilter(
                    field.data(), field.data(), alphaPlane.data(), w, h,
                    radius, eps, filtered, cancel)) {
                return false;
            }
        }
        if (!ParallelFor(0u, h, rowsPerSlice, [&](std::size_t firstRow, std::size_t lastRow) {
                for (std::size_t y = firstRow; y < lastRow; ++y) {
                    if ((y == firstRow || (y & 63u) == 0u) && cancel && cancel()) {
                        cancelled.store(true, std::memory_order_relaxed);
                        return;
                    }
                    for (unsigned x = 0u; x < w; ++x) {
                        const std::size_t i = y * w + x;
                        const std::size_t off = i * 4u;
                        if (work[off + 3u] <= 0.0f) continue;
                        const float baseLuma = field[i];
                        const float detail = baseLuma - filtered[i];
                        float delta = 0.0f;
                        if (effect == 0u) {
                            const float absDetail = std::abs(detail);
                            if (amount >= 0.0f) {
                                // Smooth noise gate preserves clean skin/bokeh,
                                // while a rational halo limiter rolls off large
                                // step edges without suppressing weave contrast.
                                constexpr float kNoiseGate = 0.008f;
                                constexpr float kEdgeRollOff = 0.22f;
                                constexpr float kPositiveGain = 1.8f;
                                const float adSq = absDetail * absDetail;
                                const float gate = adSq / (adSq + kNoiseGate * kNoiseGate);
                                const float edgeNorm = absDetail / kEdgeRollOff;
                                const float limiter = 1.0f / (1.0f + edgeNorm * edgeNorm);
                                delta = amount * detail * kPositiveGain * gate * limiter;
                            } else {
                                // Keep negative Texture strictly smoothing
                                // (gain bounded within [-0.80, 0]) with no inversion.
                                constexpr float kNegativeEdgeRollOff = 0.35f;
                                constexpr float kNegativeGain = 0.80f;
                                const float edgeNorm = absDetail / kNegativeEdgeRollOff;
                                const float limiter = 1.0f / (1.0f + edgeNorm * edgeNorm);
                                delta = amount * detail * kNegativeGain * limiter;
                            }
                        } else {
                            const float midtone = 4.0f * baseLuma * (1.0f - baseLuma);
                            delta = amount * midtone * 0.8f * detail /
                                (1.0f + 8.0f * std::abs(detail));
                        }
                        const float curLuma =
                            0.0722f * work[off + 0u] + 0.7152f * work[off + 1u] + 0.2126f * work[off + 2u];
                        if (curLuma > 1.0e-4f) {
                            const float ratio = Clamp01(curLuma + delta) / curLuma;
                            for (unsigned c = 0u; c < 3u; ++c) work[off + c] = Clamp01(work[off + c] * ratio);
                        } else {
                            for (unsigned c = 0u; c < 3u; ++c) work[off + c] = Clamp01(work[off + c] + delta);
                        }
                    }
                }
            }, cancel, TaskPriority::Interactive) || cancelled.load(std::memory_order_relaxed)) {
            return false;
        }
    }
    return true;
}

float GrainSample(float x, float y) noexcept {
    const auto noise = [](unsigned px, unsigned py) {
        // Existing procedural grain mixer, now sampled in image coordinates.
        std::uint32_t h = px * 374761393u + py * 668265263u;
        h = (h ^ (h >> 13)) * 1274126177u;
        return (static_cast<float>(h & 0xFFFFu) / 65535.0f - 0.5f) * 2.0f;
    };
    const auto ix = static_cast<unsigned>(std::floor(x)), iy = static_cast<unsigned>(std::floor(y));
    const float fx = x - ix, fy = y - iy;
    const float top = noise(ix, iy) * (1.0f - fx) + noise(ix + 1u, iy) * fx;
    const float bottom = noise(ix, iy + 1u) * (1.0f - fx) + noise(ix + 1u, iy + 1u) * fx;
    return top * (1.0f - fy) + bottom * fy;
}

std::shared_ptr<DecodedImage> ApplyColorAdjustments(
    const DecodedImage& source,
    const ColorAdjustmentState& state,
    const std::function<bool()>& shouldCancel) {
    if (shouldCancel && shouldCancel()) return {};
    if (state.IsIdentity()) return CloneImage(source);
    const auto& pixels = source.srgbPixels;
    const std::size_t count = static_cast<std::size_t>(source.width) * source.height;
    if (source.width == 0u || source.height == 0u || count > std::numeric_limits<std::size_t>::max() / 4u ||
        pixels.size() < count * 4u) return {};
    auto output = CloneImage(source);
    if (!output || output->srgbPixels.size() < count * 4u) return {};

    const bool exposureNeutral = state.exposureEv == 0.0f;
    const bool hslNeutral = state.hslHueDegrees == 0.0f &&
        state.hslSaturation == 0.0f && state.hslLightness == 0.0f;
    const bool globalColorNeutral = exposureNeutral && state.contrast == 0.0f &&
        state.highlights == 0.0f && state.shadows == 0.0f &&
        state.temperature == 0.0f && state.tint == 0.0f &&
        state.vibrance == 0.0f && state.saturation == 0.0f && hslNeutral;
    const float exposure = exposureNeutral
        ? 1.0f : std::pow(2.0f, std::clamp(state.exposureEv, -5.0f, 5.0f));
    const float contrast = ClampSigned100(state.contrast) / 100.0f;
    const float contrastSlope = contrast >= 0.0f ? (1.0f + 1.7f * contrast) : (1.0f + 0.75f * contrast);
    const float shadowAmount = ClampSigned100(state.shadows) / 100.0f;
    const float highlightAmount = ClampSigned100(state.highlights) / 100.0f;
    const float temperature = ClampSigned100(state.temperature) / 100.0f;
    const float tint = ClampSigned100(state.tint) / 100.0f;
    const float vibrance = ClampSigned100(state.vibrance) / 100.0f;
    const float saturationFactor = std::max(0.0f, 1.0f + ClampSigned100(state.saturation) / 100.0f);
    const float hslSaturationFactor = std::max(0.0f, 1.0f + ClampSigned100(state.hslSaturation) / 100.0f);
    const float lightnessAmount = ClampSigned100(state.hslLightness) / 100.0f;
    const float vignette = ClampSigned100(state.vignette) / 100.0f;
    const float grain = std::clamp(state.grain, 0.0f, 100.0f) / 100.0f;
    const float invW = source.width > 0 ? 1.0f / source.width : 0.0f;
    const float invH = source.height > 0 ? 1.0f / source.height : 0.0f;
    float hueShift = std::fmod(state.hslHueDegrees, 360.0f);
    if (hueShift > 180.0f) hueShift -= 360.0f;
    if (hueShift < -180.0f) hueShift += 360.0f;

    const bool hasSpatial = state.dehaze != 0.0f || state.texture != 0.0f || state.clarity != 0.0f;
    const bool hasContinuousAdjustment = !exposureNeutral || !hslNeutral ||
        shadowAmount != 0.0f || highlightAmount != 0.0f ||
        temperature != 0.0f || tint != 0.0f ||
        vibrance != 0.0f || saturationFactor != 1.0f ||
        vignette != 0.0f || hasSpatial;
    const bool applyIgnDither = (grain == 0.0f) && hasContinuousAdjustment &&
        (source.width > 2u || source.height > 2u);

    // Single contiguous straight-float [0..1] working buffer keeps exposure,
    // tonal curves, Guided-Filter spatial effects, and vignette/grain/invert
    // unquantized until the final IGN-dithered premultiplied pack.
    std::vector<float> work(count * 4u);
    std::vector<float> alphaPlane(hasSpatial ? count : 0u);
    const auto& invAlpha = ReciprocalAlphaLut();
    const std::size_t rowsPerSlice = SpatialRowsPerSlice(source.width, source.height);

    std::atomic_bool cancelled{false};
    const auto processRows = [&](std::size_t firstRow, std::size_t lastRow) {
        std::vector<float> exposureValues;
        std::array<bool, 256> exposureRows{};
        if (!exposureNeutral) exposureValues.resize(256u * 256u);
        for (std::size_t i = firstRow * source.width; i < lastRow * source.width; ++i) {
            if ((i % source.width == 0u || (i & 0xFFFu) == 0u) && shouldCancel && shouldCancel()) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            const std::size_t off = i * 4u;
            const BYTE alphaByte = pixels[off + 3u];
            if (alphaByte == 0u) {
                work[off + 0u] = 0.0f;
                work[off + 1u] = 0.0f;
                work[off + 2u] = 0.0f;
                work[off + 3u] = 0.0f;
                if (!alphaPlane.empty()) alphaPlane[i] = 0.0f;
                continue;
            }
            const float a = alphaByte * (1.0f / 255.0f);
            const float invA = invAlpha[alphaByte];
            float b = Clamp01(static_cast<float>(pixels[off + 0u]) * invA);
            float g = Clamp01(static_cast<float>(pixels[off + 1u]) * invA);
            float r = Clamp01(static_cast<float>(pixels[off + 2u]) * invA);

            if (!globalColorNeutral) {
                if (!exposureNeutral) {
                    float* row = exposureValues.data() + static_cast<std::size_t>(alphaByte) * 256u;
                    if (!exposureRows[alphaByte]) {
                        for (unsigned value = 0u; value < 256u; ++value) {
                            const float channel = Clamp01(static_cast<float>(value) * invA);
                            row[value] = LinearToSrgb(SrgbToLinear(channel) * exposure);
                        }
                        exposureRows[alphaByte] = true;
                    }
                    r = row[pixels[off + 2u]];
                    g = row[pixels[off + 1u]];
                    b = row[pixels[off + 0u]];
                }

                const float tempGain = 0.12f * temperature;
                const float tintGain = 0.10f * tint;
                r = Clamp01(r * (1.0f + tempGain + 0.35f * tintGain));
                g = Clamp01(g * (1.0f - 0.55f * tintGain));
                b = Clamp01(b * (1.0f - tempGain + 0.35f * tintGain));

                float luma = Clamp01(0.2126f * r + 0.7152f * g + 0.0722f * b);
                const float shadowWeight = (1.0f - luma) * (1.0f - luma);
                const float highlightWeight = luma * luma;
                const float toneLift = 0.32f * shadowAmount * shadowWeight +
                    0.32f * highlightAmount * highlightWeight;
                r = Clamp01(r + toneLift);
                g = Clamp01(g + toneLift);
                b = Clamp01(b + toneLift);

                r = Clamp01((r - 0.5f) * contrastSlope + 0.5f);
                g = Clamp01((g - 0.5f) * contrastSlope + 0.5f);
                b = Clamp01((b - 0.5f) * contrastSlope + 0.5f);

                luma = Clamp01(0.2126f * r + 0.7152f * g + 0.0722f * b);
                r = Clamp01(luma + (r - luma) * saturationFactor);
                g = Clamp01(luma + (g - luma) * saturationFactor);
                b = Clamp01(luma + (b - luma) * saturationFactor);

                if (vibrance != 0.0f) {
                    luma = Clamp01(0.2126f * r + 0.7152f * g + 0.0722f * b);
                    const float maxC = std::max({r, g, b});
                    const float minC = std::min({r, g, b});
                    const float chroma = maxC - minC;
                    float vWeight = 1.0f - chroma;
                    if (r > g && g >= b && chroma > 0.05f) {
                        vWeight *= 0.5f;
                    }
                    const float vFactor = 1.0f + vibrance * vWeight * (vibrance < 0.0f ? 1.0f : 1.5f);
                    r = Clamp01(luma + (r - luma) * vFactor);
                    g = Clamp01(luma + (g - luma) * vFactor);
                    b = Clamp01(luma + (b - luma) * vFactor);
                }

                if (!hslNeutral) {
                    Hsl hsl = RgbToHsl(r, g, b);
                    hsl.h = std::fmod(hsl.h + hueShift + 360.0f, 360.0f);
                    hsl.s = Clamp01(hsl.s * hslSaturationFactor);
                    if (lightnessAmount >= 0.0f) hsl.l += (1.0f - hsl.l) * lightnessAmount;
                    else hsl.l += hsl.l * lightnessAmount;
                    hsl.l = Clamp01(hsl.l);
                    HslToRgb(hsl, r, g, b);
                }
            }

            work[off + 0u] = b;
            work[off + 1u] = g;
            work[off + 2u] = r;
            work[off + 3u] = a;
            if (!alphaPlane.empty()) alphaPlane[i] = a;
        }
    };
    if (!ParallelFor(0u, source.height, rowsPerSlice, processRows, shouldCancel,
            TaskPriority::Interactive) || cancelled.load(std::memory_order_relaxed)) {
        return {};
    }

    if (hasSpatial &&
        !ApplySpatialColorEffects(work, alphaPlane, source.width, source.height, state, shouldCancel)) {
        return {};
    }
    alphaPlane.clear();
    alphaPlane.shrink_to_fit();

    const bool applyFinishEffects = vignette != 0.0f || grain != 0.0f || state.invert;
    const float grainSize = std::isfinite(state.grainSize)
        ? std::clamp(state.grainSize, kGrainSizeMinimum, kGrainSizeMaximum)
        : kGrainSizeDefault;
    const float grainDiameterMultiplier = grainSize == kGrainSizeDefault ? 1.0f :
        std::exp2((grainSize - kGrainSizeDefault) / kGrainSizePointsPerDoubling);
    const float grainScale = (1024.0f / static_cast<float>(std::max(source.width, source.height))) /
        grainDiameterMultiplier;

    cancelled.store(false, std::memory_order_relaxed);
    const auto finishRows = [&](std::size_t firstRow, std::size_t lastRow) {
        for (std::size_t y = firstRow; y < lastRow; ++y) {
            if ((y == firstRow || (y & 15u) == 0u) && shouldCancel && shouldCancel()) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            for (unsigned x = 0u; x < source.width; ++x) {
                const std::size_t i = y * source.width + x;
                const std::size_t off = i * 4u;
                const BYTE alphaByte = pixels[off + 3u];
                if (alphaByte == 0u) {
                    output->srgbPixels[off + 0u] = 0u;
                    output->srgbPixels[off + 1u] = 0u;
                    output->srgbPixels[off + 2u] = 0u;
                    output->srgbPixels[off + 3u] = 0u;
                    continue;
                }
                const float a = work[off + 3u];
                float b = work[off + 0u];
                float g = work[off + 1u];
                float r = work[off + 2u];

                if (applyFinishEffects) {
                    if (vignette != 0.0f) {
                        const float nx = ((static_cast<float>(x) + 0.5f) * invW - 0.5f) * 2.0f;
                        const float ny = ((static_cast<float>(y) + 0.5f) * invH - 0.5f) * 2.0f;
                        const float distSq = nx * nx + ny * ny;
                        if (distSq > 0.20f) {
                            const float vFalloff = std::clamp((distSq - 0.20f) / 1.5f, 0.0f, 1.0f);
                            const float vGain = 1.0f + vignette * 0.75f * vFalloff;
                            r = Clamp01(r * vGain);
                            g = Clamp01(g * vGain);
                            b = Clamp01(b * vGain);
                        }
                    }

                    if (grain != 0.0f) {
                        const float n = GrainSample(
                            (static_cast<float>(x) + 0.5f) * grainScale,
                            (static_cast<float>(y) + 0.5f) * grainScale);
                        const float luma = Clamp01(0.2126f * r + 0.7152f * g + 0.0722f * b);
                        const float gMid = 1.0f - 2.0f * std::abs(luma - 0.5f);
                        const float gNoise = n * grain * 0.18f * std::max(0.2f, gMid);
                        r = Clamp01(r + gNoise);
                        g = Clamp01(g + gNoise);
                        b = Clamp01(b + gNoise);
                    }

                    if (state.invert) {
                        r = 1.0f - r;
                        g = 1.0f - g;
                        b = 1.0f - b;
                    }
                }

                const float dither = applyIgnDither ? InterleavedGradientNoise(x, static_cast<unsigned>(y)) : 0.0f;
                const float scale = a * 255.0f;
                const auto packFinal = [scale, dither, alphaByte](float c) -> BYTE {
                    const float scaled = Clamp01(c) * scale + dither;
                    return static_cast<BYTE>(std::clamp<long>(
                        std::lround(scaled), 0l, static_cast<long>(alphaByte)));
                };
                output->srgbPixels[off + 0u] = packFinal(b);
                output->srgbPixels[off + 1u] = packFinal(g);
                output->srgbPixels[off + 2u] = packFinal(r);
                output->srgbPixels[off + 3u] = alphaByte;
            }
        }
    };
    if (!ParallelFor(0u, source.height, rowsPerSlice, finishRows, shouldCancel,
            TaskPriority::Interactive) || cancelled.load(std::memory_order_relaxed)) {
        return {};
    }
    output->displayPixels.clear();
    return output;
}

std::shared_ptr<DecodedImage> ApplyMaskState(
    const DecodedImage& source,
    const MaskState& mask,
    const std::function<bool()>& shouldCancel) {
    const auto* alpha = mask.Alpha();
    if (!alpha || alpha->empty() || mask.width == 0u || mask.height == 0u ||
        std::all_of(alpha->begin(), alpha->end(), [](std::uint8_t value) { return value == 255u; })) {
        return CloneImage(source);
    }
    const auto& pixels = source.srgbPixels;
    const std::size_t count = static_cast<std::size_t>(source.width) * source.height;
    if (pixels.size() < count * 4u) return {};
    auto output = CloneImage(source);
    if (!output) return {};
    for (std::uint32_t y = 0u; y < source.height; ++y) {
        if ((y & 63u) == 0u && shouldCancel && shouldCancel()) return {};
        const std::uint32_t my = std::min(mask.height - 1u,
            static_cast<std::uint32_t>((static_cast<std::uint64_t>(y) * mask.height) / std::max<std::uint32_t>(1u, source.height)));
        for (std::uint32_t x = 0u; x < source.width; ++x) {
            const std::uint32_t mx = std::min(mask.width - 1u,
                static_cast<std::uint32_t>((static_cast<std::uint64_t>(x) * mask.width) / std::max<std::uint32_t>(1u, source.width)));
            const std::uint8_t keep = (*alpha)[static_cast<std::size_t>(my) * mask.width + mx];
            if (keep == 255u) continue;
            const std::size_t off = (static_cast<std::size_t>(y) * source.width + x) * 4u;
            for (int channel = 0; channel < 4; ++channel) {
                output->srgbPixels[off + static_cast<std::size_t>(channel)] =
                    static_cast<std::uint8_t>((static_cast<unsigned>(output->srgbPixels[off + static_cast<std::size_t>(channel)]) * keep + 127u) / 255u);
            }
        }
    }
    output->displayPixels.clear();
    return output;
}

std::shared_ptr<DecodedImage> ApplyMatteBackground(
    const DecodedImage& source,
    const MatteBackgroundState& matte,
    const std::function<bool()>& shouldCancel) {
    if (!matte.enabled) return CloneImage(source);
    const std::size_t count = static_cast<std::size_t>(source.width) * source.height;
    if (source.srgbPixels.size() < count * 4u) return {};
    auto output = CloneImage(source);
    if (!output) return {};
    // srgbPixels is premultiplied BGRA: out = src + (1 - a) * bg, alpha = 255.
    const unsigned bgR = (matte.rgb >> 16) & 0xffu;
    const unsigned bgG = (matte.rgb >> 8) & 0xffu;
    const unsigned bgB = matte.rgb & 0xffu;
    auto& px = output->srgbPixels;
    for (std::size_t i = 0u; i < count; ++i) {
        if ((i & 0xffffu) == 0u && shouldCancel && shouldCancel()) return {};
        std::uint8_t* p = &px[i * 4u];
        const unsigned inv = 255u - p[3];
        if (inv == 0u) continue;
        p[0] = static_cast<std::uint8_t>(std::min(255u, p[0] + (bgB * inv + 127u) / 255u));
        p[1] = static_cast<std::uint8_t>(std::min(255u, p[1] + (bgG * inv + 127u) / 255u));
        p[2] = static_cast<std::uint8_t>(std::min(255u, p[2] + (bgR * inv + 127u) / 255u));
        p[3] = 255u;
    }
    output->displayPixels.clear();
    return output;
}

std::shared_ptr<DecodedImage> ApplyAnnotations(
    const DecodedImage& source,
    const AnnotationState& annotations,
    const std::function<bool()>& shouldCancel,
    std::wstring* errorMessage) {
    if (annotations.Empty()) return CloneImage(source);
    EditRecipe recipe;
    for (const AnnotationObject& object : annotations.objects) {
        if (!object.enabled || object.points.empty()) continue;
        EditOperation op;
        op.kind = EditOperationKind::Redact;
        op.redactTool = object.tool;
        op.redactEffect = object.effect;
        op.redactBrushRadius = object.brushRadius;
        op.redactPoints = object.points;
        op.redactErasures = object.erasures;
        recipe.Append(std::move(op));
    }
    if (recipe.Empty()) return CloneImage(source);
    return ApplyEditRecipe(source, recipe, shouldCancel, errorMessage,
        nullptr, nullptr, RedactBrushRasterMode::Annotation);
}

EditRecipe BuildCropBaseRecipe(const CropTransformState& crop, bool applyCrop) {
    EditRecipe recipe;
    if (crop.quarterTurns % 4 != 0) {
        EditOperation rotate;
        rotate.kind = EditOperationKind::Rotate90;
        rotate.quarterTurns = crop.quarterTurns;
        recipe.Append(rotate);
    }
    if (applyCrop && crop.enabled) {
        EditOperation cropOp;
        cropOp.kind = EditOperationKind::Crop;
        cropOp.left = crop.left;
        cropOp.top = crop.top;
        cropOp.right = crop.right;
        cropOp.bottom = crop.bottom;
        cropOp.cropRotationDegrees = crop.rotationDegrees;
        recipe.Append(cropOp);
    }
    if (crop.flipHorizontal) {
        EditOperation flipOp;
        flipOp.kind = EditOperationKind::FlipHorizontal;
        recipe.Append(flipOp);
    }
    if (crop.flipVertical) {
        EditOperation flipOp;
        flipOp.kind = EditOperationKind::FlipVertical;
        recipe.Append(flipOp);
    }
    if (applyCrop && crop.scale > 1.000001) {
        EditOperation scale;
        scale.kind = EditOperationKind::Scale;
        scale.scaleFactor = crop.scale;
        recipe.Append(scale);
    }
    return recipe;
}

RecipeDimensions ResolveCanvasExpandDimensions(
    std::uint32_t logicalW, std::uint32_t logicalH, const CropTransformState& crop) noexcept {
    if (logicalW == 0u || logicalH == 0u) return {};
    if (!crop.HasExpand()) return {logicalW, logicalH};
    const std::uint64_t w = static_cast<std::uint64_t>(logicalW) + crop.expandLeftPx + crop.expandRightPx;
    const std::uint64_t h = static_cast<std::uint64_t>(logicalH) + crop.expandTopPx + crop.expandBottomPx;
    if (w > std::numeric_limits<std::uint32_t>::max() ||
        h > std::numeric_limits<std::uint32_t>::max() ||
        !CanScaleImageToDimensions(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h))) return {};
    return {static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h)};
}

RecipeDimensions ResolveCanvasOutputFromBase(
    RecipeDimensions base, const CropTransformState& crop) noexcept {
    if (base.width == 0u || base.height == 0u) return {};
    if (crop.HasResize()) {
        if (!CanScaleImageToDimensions(crop.resizeWidthPx, crop.resizeHeightPx)) return {};
        base = {crop.resizeWidthPx, crop.resizeHeightPx};
    }
    return ResolveCanvasExpandDimensions(base.width, base.height, crop);
}

std::shared_ptr<DecodedImage> ApplyCanvasResizeTransform(
    const DecodedImage& source,
    const CropTransformState& crop,
    bool isFullResolution,
    bool boundedCanvasDraftPreview,
    std::uint32_t& logicalW,
    std::uint32_t& logicalH,
    const std::function<bool()>& shouldCancel,
    std::wstring* errorMessage) {
    if (!crop.HasResize()) return CloneImage(source);
    // A bounded preview must not admit an output that full-resolution replay rejects.
    if (!CanScaleImageToDimensions(crop.resizeWidthPx, crop.resizeHeightPx)) {
        if (errorMessage) *errorMessage = L"缩放后的图片超过安全尺寸或内存限制。";
        return {};
    }
    std::shared_ptr<DecodedImage> input = CloneImage(source);
    if (!input) return {};

    std::uint32_t targetW = crop.resizeWidthPx;
    std::uint32_t targetH = crop.resizeHeightPx;
    if (!isFullResolution) {
        const std::uint32_t maxProxyEdge = boundedCanvasDraftPreview ? 2560u :
            std::max<std::uint32_t>(2560u, std::max(source.width, source.height));
        const std::uint32_t maxTargetEdge = std::max(targetW, targetH);
        if (maxTargetEdge > maxProxyEdge) {
            const double k = static_cast<double>(maxProxyEdge) / static_cast<double>(maxTargetEdge);
            targetW = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(std::llround(targetW * k)));
            targetH = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(std::llround(targetH * k)));
        }
    }

    const std::uint32_t curW = input->width;
    const std::uint32_t curH = input->height;
    if (curW == 0u || curH == 0u || logicalW == 0u || logicalH == 0u) return {};
    // A rounded proxy can have a different aspect ratio from the logical source.
    // Decide and place the fit in logical space, then project it to the frame.
    const bool ratioMatches = !CanvasResizeNeedsFitChoice(
        logicalW, logicalH, crop.resizeWidthPx, crop.resizeHeightPx);

    if (!ratioMatches && crop.resizeFitMode == CanvasResizeFitMode::Contain) {
        const auto fittedSize = annotation_projection::ContainSize(
            {logicalW,logicalH}, {crop.resizeWidthPx,crop.resizeHeightPx}, {targetW,targetH});
        const std::uint32_t fitW = fittedSize.w, fitH = fittedSize.h;

        ImageScaleOptions fitScaleOpts{};
        fitScaleOpts.produceDisplayPixels = false;
        fitScaleOpts.lightDering = (fitW > curW || fitH > curH);
        fitScaleOpts.sharpenAmount = fitScaleOpts.lightDering ? 0.60f : 0.0f;
        auto fitted = (fitW == curW && fitH == curH)
            ? std::move(input)
            : ScaleImageToDimensions(*input, fitW, fitH, fitScaleOpts, errorMessage, shouldCancel);
        if (!fitted) return {};

        const std::uint64_t outPixels = static_cast<std::uint64_t>(targetW) * static_cast<std::uint64_t>(targetH);
        if (outPixels == 0ull ||
            outPixels > static_cast<std::uint64_t>(fitScaleOpts.maximumOutputPixels) ||
            outPixels > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max() / 4u)) {
            if (errorMessage) *errorMessage = L"目标画布尺寸超过安全限制。";
            return {};
        }

        auto canvas = std::make_shared<DecodedImage>();
        canvas->width = targetW;
        canvas->height = targetH;
        CopyMetadata(*fitted, *canvas);
        const std::size_t totalBytes = static_cast<std::size_t>(outPixels) * 4u;
        canvas->srgbPixels.resize(totalBytes, 0u);

        const std::uint8_t bgB = static_cast<std::uint8_t>(crop.resizeBackgroundRgb & 0xffu);
        const std::uint8_t bgG = static_cast<std::uint8_t>((crop.resizeBackgroundRgb >> 8) & 0xffu);
        const std::uint8_t bgR = static_cast<std::uint8_t>((crop.resizeBackgroundRgb >> 16) & 0xffu);
        if (crop.resizeBackgroundEnabled) {
            for (std::size_t off = 0u; off + 3u < totalBytes; off += 4u) {
                canvas->srgbPixels[off + 0u] = bgB;
                canvas->srgbPixels[off + 1u] = bgG;
                canvas->srgbPixels[off + 2u] = bgR;
                canvas->srgbPixels[off + 3u] = 255u;
            }
        }

        const std::uint32_t offX = (targetW - fitW) / 2u;
        const std::uint32_t offY = (targetH - fitH) / 2u;
        const std::size_t fitRowBytes = static_cast<std::size_t>(fitW) * 4u;
        for (std::uint32_t y = 0u; y < fitH; ++y) {
            if ((y & 63u) == 0u && shouldCancel && shouldCancel()) return {};
            const std::uint8_t* srcRow = fitted->srgbPixels.data() + static_cast<std::size_t>(y) * fitRowBytes;
            std::uint8_t* dstRow = canvas->srgbPixels.data() +
                (static_cast<std::size_t>(offY + y) * targetW + offX) * 4u;
            if (!crop.resizeBackgroundEnabled) {
                std::memcpy(dstRow, srcRow, fitRowBytes);
            } else {
                for (std::uint32_t x = 0u; x < fitW; ++x) {
                    const std::size_t off = static_cast<std::size_t>(x) * 4u;
                    const unsigned alpha = srcRow[off + 3u];
                    const unsigned inv = 255u - alpha;
                    if (inv == 0u) {
                        dstRow[off + 0u] = srcRow[off + 0u];
                        dstRow[off + 1u] = srcRow[off + 1u];
                        dstRow[off + 2u] = srcRow[off + 2u];
                        dstRow[off + 3u] = 255u;
                    } else {
                        dstRow[off + 0u] = static_cast<std::uint8_t>(std::min(255u, srcRow[off + 0u] + (bgB * inv + 127u) / 255u));
                        dstRow[off + 1u] = static_cast<std::uint8_t>(std::min(255u, srcRow[off + 1u] + (bgG * inv + 127u) / 255u));
                        dstRow[off + 2u] = static_cast<std::uint8_t>(std::min(255u, srcRow[off + 2u] + (bgR * inv + 127u) / 255u));
                        dstRow[off + 3u] = 255u;
                    }
                }
            }
        }
        logicalW = crop.resizeWidthPx;
        logicalH = crop.resizeHeightPx;
        return canvas;
    }

    if (!ratioMatches && curW > 0u && curH > 0u) {
        const auto box = annotation_projection::CoverBox(
            {logicalW,logicalH}, {crop.resizeWidthPx,crop.resizeHeightPx}, {curW,curH});
        const std::uint32_t cropX=box.l,cropY=box.t,cropW=box.r-box.l,cropH=box.b-box.t;
        if (cropW < curW || cropH < curH) {
            auto cropped = std::make_shared<DecodedImage>();
            cropped->width = cropW;
            cropped->height = cropH;
            CopyMetadata(*input, *cropped);
            const std::size_t rowBytes = static_cast<std::size_t>(cropW) * 4u;
            cropped->srgbPixels.resize(static_cast<std::size_t>(cropH) * rowBytes);
            for (std::uint32_t y = 0u; y < cropH; ++y) {
                if ((y & 63u) == 0u && shouldCancel && shouldCancel()) return {};
                const std::size_t srcOff = (static_cast<std::size_t>(cropY + y) * curW + cropX) * 4u;
                std::memcpy(
                    cropped->srgbPixels.data() + static_cast<std::size_t>(y) * rowBytes,
                    input->srgbPixels.data() + srcOff,
                    rowBytes);
            }
            input = std::move(cropped);
        }
    }

    ImageScaleOptions scaleOpts{};
    scaleOpts.produceDisplayPixels = false;
    scaleOpts.lightDering = (targetW > input->width || targetH > input->height);
    scaleOpts.sharpenAmount = scaleOpts.lightDering ? 0.60f : 0.0f;
    auto scaled = ScaleImageToDimensions(*input, targetW, targetH, scaleOpts, errorMessage, shouldCancel);
    if (!scaled) return {};
    logicalW = crop.resizeWidthPx;
    logicalH = crop.resizeHeightPx;
    return scaled;
}

std::shared_ptr<DecodedImage> ApplyCanvasExpandTransform(
    const DecodedImage& source,
    const CropTransformState& crop,
    bool isFullResolution,
    std::uint32_t& logicalW,
    std::uint32_t& logicalH,
    const std::function<bool()>& shouldCancel,
    std::wstring* errorMessage) {
    if (!crop.HasExpand()) return CloneImage(source);
    const auto nextLogical = ResolveCanvasExpandDimensions(logicalW, logicalH, crop);
    if (nextLogical.width == 0u || nextLogical.height == 0u) {
        if (errorMessage) *errorMessage = L"扩展后的画布尺寸超过安全限制。";
        return {};
    }
    std::shared_ptr<DecodedImage> inner = CloneImage(source);
    if (!inner) return {};

    std::uint32_t padL = crop.expandLeftPx;
    std::uint32_t padT = crop.expandTopPx;
    std::uint32_t padR = crop.expandRightPx;
    std::uint32_t padB = crop.expandBottomPx;
    if (!isFullResolution || inner->width != logicalW || inner->height != logicalH) {
        const double scaleX = static_cast<double>(inner->width) / static_cast<double>(std::max<std::uint32_t>(1u, logicalW));
        const double scaleY = static_cast<double>(inner->height) / static_cast<double>(std::max<std::uint32_t>(1u, logicalH));
        padL = static_cast<std::uint32_t>(std::llround(static_cast<double>(crop.expandLeftPx) * scaleX));
        padT = static_cast<std::uint32_t>(std::llround(static_cast<double>(crop.expandTopPx) * scaleY));
        padR = static_cast<std::uint32_t>(std::llround(static_cast<double>(crop.expandRightPx) * scaleX));
        padB = static_cast<std::uint32_t>(std::llround(static_cast<double>(crop.expandBottomPx) * scaleY));
        const std::uint64_t rawW = static_cast<std::uint64_t>(inner->width) + padL + padR;
        const std::uint64_t rawH = static_cast<std::uint64_t>(inner->height) + padT + padB;
        const std::uint64_t maxEdge = std::max(rawW, rawH);
        if (maxEdge > 4096ull) {
            const double k = 4096.0 / static_cast<double>(maxEdge);
            const std::uint32_t scaledInnerW = std::max<std::uint32_t>(
                1u, static_cast<std::uint32_t>(std::llround(static_cast<double>(inner->width) * k)));
            const std::uint32_t scaledInnerH = std::max<std::uint32_t>(
                1u, static_cast<std::uint32_t>(std::llround(static_cast<double>(inner->height) * k)));
            ImageScaleOptions previewScale{};
            previewScale.produceDisplayPixels = false;
            previewScale.lightDering = false;
            previewScale.sharpenAmount = 0.0f;
            inner = ScaleImageToDimensions(*inner, scaledInnerW, scaledInnerH, previewScale, errorMessage, shouldCancel);
            if (!inner) return {};
            padL = static_cast<std::uint32_t>(std::llround(static_cast<double>(padL) * k));
            padT = static_cast<std::uint32_t>(std::llround(static_cast<double>(padT) * k));
            padR = static_cast<std::uint32_t>(std::llround(static_cast<double>(padR) * k));
            padB = static_cast<std::uint32_t>(std::llround(static_cast<double>(padB) * k));
        }
    }

    const std::uint64_t outW64 = static_cast<std::uint64_t>(inner->width) + padL + padR;
    const std::uint64_t outH64 = static_cast<std::uint64_t>(inner->height) + padT + padB;
    const ImageScaleOptions limits{};
    if (outW64 == 0ull || outH64 == 0ull ||
        outW64 > limits.maximumDimension || outH64 > limits.maximumDimension ||
        outW64 * outH64 > static_cast<std::uint64_t>(limits.maximumOutputPixels) ||
        outW64 * outH64 > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max() / 4u)) {
        if (errorMessage) *errorMessage = L"扩展后的画布尺寸超过安全限制。";
        return {};
    }

    const std::uint32_t outW = static_cast<std::uint32_t>(outW64);
    const std::uint32_t outH = static_cast<std::uint32_t>(outH64);
    auto expanded = std::make_shared<DecodedImage>();
    expanded->width = outW;
    expanded->height = outH;
    CopyMetadata(*inner, *expanded);
    const std::size_t totalBytes = static_cast<std::size_t>(outW) * static_cast<std::size_t>(outH) * 4u;
    expanded->srgbPixels.resize(totalBytes, 0u);

    const std::uint8_t bgB = static_cast<std::uint8_t>(crop.expandBackgroundRgb & 0xffu);
    const std::uint8_t bgG = static_cast<std::uint8_t>((crop.expandBackgroundRgb >> 8) & 0xffu);
    const std::uint8_t bgR = static_cast<std::uint8_t>((crop.expandBackgroundRgb >> 16) & 0xffu);
    if (crop.expandBackgroundEnabled) {
        for (std::size_t off = 0u; off + 3u < totalBytes; off += 4u) {
            expanded->srgbPixels[off + 0u] = bgB;
            expanded->srgbPixels[off + 1u] = bgG;
            expanded->srgbPixels[off + 2u] = bgR;
            expanded->srgbPixels[off + 3u] = 255u;
        }
    }

    const std::uint32_t innerW = inner->width;
    const std::uint32_t innerH = inner->height;
    const std::size_t innerRowBytes = static_cast<std::size_t>(innerW) * 4u;
    for (std::uint32_t y = 0u; y < innerH; ++y) {
        if ((y & 63u) == 0u && shouldCancel && shouldCancel()) return {};
        const std::uint8_t* srcRow = inner->srgbPixels.data() + static_cast<std::size_t>(y) * innerRowBytes;
        std::uint8_t* dstRow = expanded->srgbPixels.data() +
            (static_cast<std::size_t>(padT + y) * outW + padL) * 4u;
        if (!crop.expandBackgroundEnabled) {
            std::memcpy(dstRow, srcRow, innerRowBytes);
        } else {
            for (std::uint32_t x = 0u; x < innerW; ++x) {
                const std::size_t off = static_cast<std::size_t>(x) * 4u;
                const unsigned alpha = srcRow[off + 3u];
                const unsigned inv = 255u - alpha;
                if (inv == 0u) {
                    dstRow[off + 0u] = srcRow[off + 0u];
                    dstRow[off + 1u] = srcRow[off + 1u];
                    dstRow[off + 2u] = srcRow[off + 2u];
                    dstRow[off + 3u] = 255u;
                } else {
                    dstRow[off + 0u] = static_cast<std::uint8_t>(std::min(255u, srcRow[off + 0u] + (bgB * inv + 127u) / 255u));
                    dstRow[off + 1u] = static_cast<std::uint8_t>(std::min(255u, srcRow[off + 1u] + (bgG * inv + 127u) / 255u));
                    dstRow[off + 2u] = static_cast<std::uint8_t>(std::min(255u, srcRow[off + 2u] + (bgR * inv + 127u) / 255u));
                    dstRow[off + 3u] = 255u;
                }
            }
        }
    }

    logicalW = nextLogical.width;
    logicalH = nextLogical.height;
    return expanded;
}

std::shared_ptr<DecodedImage> ApplyCropTransform(
    const DecodedImage& source,
    const CropTransformState& crop,
    const std::function<bool()>& shouldCancel,
    std::wstring* errorMessage,
    bool applyCrop = true,
    bool boundedCanvasDraftPreview = false) {
    if (crop.IsIdentity()) return CloneImage(source);
    const EditRecipe recipe = BuildCropBaseRecipe(crop, applyCrop);
    const std::uint32_t sourceLogicalW = source.outputWidth
        ? source.outputWidth : (source.sourceWidth ? source.sourceWidth : source.width);
    const std::uint32_t sourceLogicalH = source.outputHeight
        ? source.outputHeight : (source.sourceHeight ? source.sourceHeight : source.height);
    const auto baseDims = applyCrop
        ? ResolveCropBaseDimensions(sourceLogicalW, sourceLogicalH, crop)
        : ResolveEditRecipeDimensions(sourceLogicalW, sourceLogicalH, recipe);
    if (applyCrop && (!baseDims.width || !baseDims.height)) {
        if (errorMessage) *errorMessage = L"裁剪或缩放尺寸无效或超过安全限制。";
        return {};
    }
    // Reject the whole resize/expand chain before allocating an intermediate
    // resized frame. The same logical result also drives the Inspector.
    if (applyCrop && (crop.HasResize() || crop.HasExpand())) {
        const auto finalDims = ResolveCanvasOutputFromBase(baseDims, crop);
        if (finalDims.width == 0u || finalDims.height == 0u) {
            if (errorMessage) *errorMessage = L"缩放或扩展后的画布尺寸超过安全限制。";
            return {};
        }
    }
    std::shared_ptr<DecodedImage> output = recipe.Empty()
        ? CloneImage(source)
        : ApplyEditRecipe(source, recipe, shouldCancel, errorMessage);
    if (!output) return {};
    std::uint32_t logicalW = baseDims.width ? baseDims.width : output->width;
    std::uint32_t logicalH = baseDims.height ? baseDims.height : output->height;
    // Source dimensions retain provenance after an earlier full-resolution
    // transform. Compare against this frame's logical output, not its origin.
    const bool isFullResolution = !boundedCanvasDraftPreview && annotation_projection::IsFullResolution(
        {source.width,source.height}, {sourceLogicalW,sourceLogicalH}, source.displayProxy);

    if (applyCrop && crop.HasResize()) {
        output = ApplyCanvasResizeTransform(
            *output, crop, isFullResolution, boundedCanvasDraftPreview,
            logicalW, logicalH, shouldCancel, errorMessage);
        if (!output) return {};
    }
    if (applyCrop && crop.HasExpand()) {
        output = ApplyCanvasExpandTransform(
            *output, crop, isFullResolution, logicalW, logicalH, shouldCancel, errorMessage);
        if (!output) return {};
    }

    output->outputWidth = logicalW;
    output->outputHeight = logicalH;
    output->displayProxy = (output->width < logicalW || output->height < logicalH);
    output->displayPixels.clear();
    return output;
}

} // namespace

bool RestoreArtifactSemanticEqual(
    const RestoreArtifactRef& left,
    const RestoreArtifactRef& right) noexcept {
    if (left.Valid() != right.Valid()) return false;
    if (!left.Valid()) return true;
    return left.sourceIdentity == right.sourceIdentity &&
        left.sourceRevision == right.sourceRevision &&
        left.engineVersion == right.engineVersion &&
        left.inputColorContractVersion == right.inputColorContractVersion &&
        left.renderSignature == right.renderSignature;
}

AutoOptimizeRenderKey BuildAutoOptimizeRenderKey(
    const AutoOptimizeState& state,
    std::uint64_t sourceRevision) noexcept {
    RenderSignatureBuilder signature;
    const AutoOptimizeIntent intent = EffectiveIntent(state);
    signature.Add(intent.enabled);
    signature.Add(state.planValid);
    signature.Add(QuantizeStrength(intent.correctionStrength));
    signature.Add(QuantizeStrength(intent.denoiseStrength));
    signature.Add(QuantizeStrength(intent.saturationStrength));
    if (state.planValid) AddAutoOptimizeRenderInputs(signature, state.plan);
    const RestoreArtifactRef artifact = state.restoreArtifact.Valid()
        ? state.restoreArtifact : state.plan.restoreArtifact;
    if (artifact.Valid()) {
        signature.Add(artifact.sourceIdentity);
        signature.Add(artifact.sourceRevision);
        signature.Add(artifact.engineVersion);
        signature.Add(artifact.inputColorContractVersion);
        signature.Add(artifact.renderSignature);
    }
    return AutoOptimizeRenderKey{sourceRevision, signature.Finish()};
}

bool ColorAdjustmentState::IsIdentity() const noexcept {
    return exposureEv == 0.0f && contrast == 0.0f &&
        highlights == 0.0f && shadows == 0.0f &&
        temperature == 0.0f && tint == 0.0f &&
        vibrance == 0.0f && saturation == 0.0f &&
        hslHueDegrees == 0.0f && hslSaturation == 0.0f &&
        hslLightness == 0.0f && texture == 0.0f && clarity == 0.0f &&
        dehaze == 0.0f && vignette == 0.0f && grain == 0.0f && !invert;
}

void ColorAdjustmentState::Reset() noexcept { *this = {}; }

bool MaskState::IsIdentity() const noexcept {
    if (!chromaOperations.empty()) return false;
    if (!alpha || alpha->empty()) return true;
    return std::all_of(alpha->begin(), alpha->end(), [](std::uint8_t v) { return v == 255u; });
}

const std::vector<std::uint8_t>* MaskState::Alpha() const noexcept { return alpha ? alpha.get() : nullptr; }

std::vector<std::uint8_t>& MaskState::MutableAlpha(std::uint32_t newWidth, std::uint32_t newHeight) {
    const std::size_t count = static_cast<std::size_t>(newWidth) * newHeight;
    if (!alpha || width != newWidth || height != newHeight) {
        width = newWidth;
        height = newHeight;
        alpha = std::make_shared<std::vector<std::uint8_t>>(count, static_cast<std::uint8_t>(255));
    } else if (alpha.use_count() > 1) {
        alpha = std::make_shared<std::vector<std::uint8_t>>(*alpha);
    }
    ++revision;
    contentId = g_nextMaskContentId.fetch_add(1u, std::memory_order_relaxed);
    return *alpha;
}

void MaskState::AppendChromaOperation(EditOperation operation) {
    chromaOperations.push_back(std::move(operation));
    ++revision;
    contentId = g_nextMaskContentId.fetch_add(1u, std::memory_order_relaxed);
}

void MaskState::Reset() noexcept {
    width = height = 0u;
    alpha.reset();
    chromaOperations.clear();
    ++revision;
    contentId = 0u;
}

bool CropTransformState::IsIdentity() const noexcept {
    if (quarterTurns % 4 != 0 || flipHorizontal || flipVertical ||
        HasResize() || HasExpand() || outputDpi != 0u) {
        return false;
    }
    return !enabled || (NearlyEqual(left, 0.0f) && NearlyEqual(top, 0.0f) &&
        NearlyEqual(right, 1.0f) && NearlyEqual(bottom, 1.0f) &&
        NearlyEqual(scale, 1.0) && NearlyEqual(rotationDegrees, 0.0f));
}

void CropTransformState::RotateQuarterTurn(bool clockwise) noexcept {
    quarterTurns = (quarterTurns + (clockwise ? 1 : 3)) % 4;
    if (quarterTurns < 0) quarterTurns += 4;
    const float oldLeft = left, oldTop = top, oldRight = right, oldBottom = bottom;
    if (clockwise) {
        left = 1.0f - oldBottom; top = oldLeft;
        right = 1.0f - oldTop; bottom = oldRight;
    } else {
        left = oldTop; top = 1.0f - oldRight;
        right = oldBottom; bottom = 1.0f - oldLeft;
    }
    std::swap(flipHorizontal, flipVertical);
}

void CropTransformState::Reset() noexcept { *this = {}; }

RecipeDimensions ResolveCropBaseDimensions(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    const CropTransformState& crop) noexcept {
    if (sourceWidth == 0u || sourceHeight == 0u ||
        !std::isfinite(crop.scale) || crop.scale <= 0.0 ||
        (crop.enabled && (!std::isfinite(crop.left) || !std::isfinite(crop.top) ||
            !std::isfinite(crop.right) || !std::isfinite(crop.bottom) ||
            !std::isfinite(crop.rotationDegrees)))) return {};
    const auto dimensions = ResolveEditRecipeDimensions(
        sourceWidth, sourceHeight, BuildCropBaseRecipe(crop, true));
    // The legacy scale stage allocates before any later resize/expand.
    if (crop.scale > 1.000001 &&
        !CanScaleImageToDimensions(dimensions.width, dimensions.height)) return {};
    return dimensions;
}

RecipeDimensions ResolveCropResizeDimensions(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    const CropTransformState& crop) noexcept {
    const auto base = ResolveCropBaseDimensions(sourceWidth, sourceHeight, crop);
    if (base.width == 0u || base.height == 0u) return {};
    if (crop.HasResize()) return {crop.resizeWidthPx, crop.resizeHeightPx};
    return base;
}

RecipeDimensions ResolveCropOutputDimensions(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    const CropTransformState& crop) noexcept {
    return ResolveCanvasOutputFromBase(ResolveCropBaseDimensions(sourceWidth, sourceHeight, crop), crop);
}

RecipeDimensions ResolveRenderGroupInputDimensions(
    RecipeDimensions original, const EditSessionState& state) noexcept {
    if (!original.width || !original.height) return {};
    std::array<const EditSessionState*, 65> groups{};
    std::size_t count = 0;
    for (auto group = state.renderBaseState.get(); group; group = group->renderBaseState.get()) {
        if (count == groups.size()) return {};
        groups[count++] = group;
    }
    while (count) {
        original = ResolveCropOutputDimensions(original.width, original.height, groups[--count]->crop);
        if (!original.width || !original.height) return {};
    }
    return original;
}

namespace {

bool ValidCanvasDraft(RecipeDimensions input, const CropTransformState& candidate) noexcept {
    if (candidate.outputDpi > 2400u ||
        !std::isfinite(candidate.scale) || candidate.scale < 1.0 ||
        (candidate.enabled && (!std::isfinite(candidate.left) ||
            !std::isfinite(candidate.top) || !std::isfinite(candidate.right) ||
            !std::isfinite(candidate.bottom) || !std::isfinite(candidate.rotationDegrees) ||
            candidate.left < 0.0f || candidate.top < 0.0f ||
            candidate.right > 1.0f || candidate.bottom > 1.0f ||
            candidate.left >= candidate.right || candidate.top >= candidate.bottom)) ||
        (candidate.resizeEnabled && (!candidate.HasResize() ||
            (candidate.resizeFitMode != CanvasResizeFitMode::Contain &&
             candidate.resizeFitMode != CanvasResizeFitMode::Cover)))) return false;
    const auto output = ResolveCropOutputDimensions(input.width, input.height, candidate);
    return CanScaleImageToDimensions(output.width, output.height);
}

} // namespace

std::optional<DocumentSession::CanvasTransformDraft> DocumentSession::BeginCanvasTransformDraft() const {
    if (!Active() || !canvasDraftEpoch_ || undo_.empty() ||
        !HistoryEquivalent(undo_.back().state, state_)) return std::nullopt;
    const auto input = ResolveRenderGroupInputDimensions({sourceWidth_, sourceHeight_}, state_);
    if (!input.width || !input.height) return std::nullopt;
    CanvasTransformDraft draft;
    draft.owner_ = this;
    draft.epoch_ = canvasDraftEpoch_;
    draft.version_ = StateVersion();
    draft.input_ = input;
    draft.crop = state_.crop;
    return draft;
}

bool DocumentSession::IsCanvasTransformDraftCurrent(const CanvasTransformDraft& draft) const noexcept {
    return Active() && canvasDraftEpoch_ && draft.owner_ == this &&
        draft.epoch_.lock() == canvasDraftEpoch_ && StateVersion() == draft.version_ &&
        !undo_.empty() && HistoryEquivalent(undo_.back().state, state_);
}

bool DocumentSession::CommitCanvasTransformDraft(const CanvasTransformDraft& draft,
    const std::wstring& label) {
    if (!IsCanvasTransformDraftCurrent(draft) || CropStateEqual(state_.crop, draft.crop) ||
        !ValidCanvasDraft(draft.input_, draft.crop)) return false;
    auto proposed = state_;
    proposed.crop = draft.crop;
    if (HistoryEquivalent(undo_.back().state, proposed)) return false;
    state_.crop = draft.crop;
    return Checkpoint(label);
}

std::optional<CropTransformState> ProjectCanvasCropDraft(
    RecipeDimensions source, const CropTransformState& committed,
    float left, float top, float right, float bottom,
    float rotationDegrees, double scale) noexcept {
    auto draft = committed;
    draft.enabled = true;
    draft.left = left;
    draft.top = top;
    draft.right = right;
    draft.bottom = bottom;
    draft.rotationDegrees = rotationDegrees;
    draft.scale = scale;
    if (!ValidCanvasDraft(source, draft)) return std::nullopt;
    return draft;
}

std::optional<CropTransformState> ProjectCanvasResizeDraft(
    RecipeDimensions source, const CropTransformState& committed,
    std::uint32_t width, std::uint32_t height, CanvasResizeFitMode fit,
    bool backgroundEnabled, std::uint32_t backgroundRgb, std::uint32_t outputDpi) noexcept {
    const auto base = ResolveCropBaseDimensions(source.width, source.height, committed);
    if (!base.width || !base.height || !width || !height ||
        (fit != CanvasResizeFitMode::Contain && fit != CanvasResizeFitMode::Cover)) return std::nullopt;
    auto draft = committed;
    draft.resizeEnabled = width != base.width || height != base.height;
    draft.resizeWidthPx = draft.resizeEnabled ? width : 0u;
    draft.resizeHeightPx = draft.resizeEnabled ? height : 0u;
    draft.resizeFitMode = fit;
    draft.resizeBackgroundEnabled = backgroundEnabled;
    draft.resizeBackgroundRgb = backgroundRgb;
    draft.outputDpi = outputDpi;
    if (!ValidCanvasDraft(source, draft)) return std::nullopt;
    return draft;
}

std::optional<CropTransformState> ProjectCanvasExpandDraft(
    RecipeDimensions source, const CropTransformState& committed,
    std::uint32_t left, std::uint32_t top, std::uint32_t right, std::uint32_t bottom,
    bool backgroundEnabled, std::uint32_t backgroundRgb) noexcept {
    auto draft = committed;
    draft.expandLeftPx = left;
    draft.expandTopPx = top;
    draft.expandRightPx = right;
    draft.expandBottomPx = bottom;
    draft.expandEnabled = left || top || right || bottom;
    draft.expandBackgroundEnabled = backgroundEnabled;
    draft.expandBackgroundRgb = backgroundRgb;
    if (!ValidCanvasDraft(source, draft)) return std::nullopt;
    return draft;
}

bool TryRoundCanvasInput(double value, std::uint32_t minimum, std::uint32_t maximum,
    std::uint32_t& pixels) noexcept {
    if (minimum > maximum || !std::isfinite(value) ||
        value < static_cast<double>(minimum) || value > static_cast<double>(maximum)) return false;
    // std::round returns a double; the bounded uint32 conversion is safe even
    // on Windows, where long is only 32 bits.
    pixels = static_cast<std::uint32_t>(std::round(value));
    return true;
}

bool ResolveCenteredCanvasMargins(std::uint32_t baseEdge, std::uint32_t totalEdge,
    std::uint32_t& leading, std::uint32_t& trailing) noexcept {
    if (baseEdge == 0u || totalEdge < baseEdge ||
        !CanScaleImageToDimensions(totalEdge, 1u)) return false;
    const auto extra = totalEdge - baseEdge;
    leading = extra / 2u;
    trailing = extra - leading;
    return true;
}

bool ResolveCenteredCanvasExpandMargins(
    RecipeDimensions base, RecipeDimensions target, CanvasExpandMargins& margins) noexcept {
    if (base.width == 0u || base.height == 0u ||
        target.width < base.width || target.height < base.height ||
        !CanScaleImageToDimensions(target.width, target.height)) return false;
    CanvasExpandMargins candidate{};
    if (!ResolveCenteredCanvasMargins(base.width, target.width, candidate.left, candidate.right) ||
        !ResolveCenteredCanvasMargins(base.height, target.height, candidate.top, candidate.bottom)) return false;
    margins = candidate;
    return true;
}

bool CanvasResizeNeedsFitChoice(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    std::uint32_t targetWidth,
    std::uint32_t targetHeight) noexcept {
    return annotation_projection::NeedsFit({sourceWidth,sourceHeight},{targetWidth,targetHeight});
}

void AnnotationState::Reset() noexcept {
    objects.clear();
    nextId = 1u;
    ++revision;
}

std::uint64_t AnnotationState::Add(AnnotationObject object) {
    if (object.id == 0u) object.id = nextId++;
    else nextId = std::max(nextId, object.id + 1u);
    const std::uint64_t id = object.id;
    objects.push_back(std::move(object));
    ++revision;
    return id;
}

bool AnnotationState::Remove(std::uint64_t id) {
    const auto it = std::find_if(objects.begin(), objects.end(), [id](const AnnotationObject& object) {
        return object.id == id;
    });
    if (it == objects.end()) return false;
    objects.erase(it);
    ++revision;
    return true;
}

bool ChromaOperationEqual(const EditOperation& a, const EditOperation& b) noexcept {
    if (a.kind != b.kind) return false;
    switch (a.kind) {
        case EditOperationKind::Crop:
            return NearlyEqual(a.left, b.left) && NearlyEqual(a.top, b.top) &&
                NearlyEqual(a.right, b.right) && NearlyEqual(a.bottom, b.bottom) &&
                NearlyEqual(a.cropRotationDegrees, b.cropRotationDegrees);
        case EditOperationKind::Scale:
            return NearlyEqual(a.scaleFactor, b.scaleFactor);
        case EditOperationKind::FlipHorizontal:
        case EditOperationKind::FlipVertical:
            return true;
        case EditOperationKind::ChromaKey:
            return a.chromaSample.red == b.chromaSample.red &&
                a.chromaSample.green == b.chromaSample.green &&
                a.chromaSample.blue == b.chromaSample.blue &&
                a.chromaSample.valid == b.chromaSample.valid &&
                a.chromaMode == b.chromaMode &&
                a.chromaCombineMode == b.chromaCombineMode &&
                a.tolerance == b.tolerance && a.edgeRadius == b.edgeRadius &&
                a.connectivityStrictness == b.connectivityStrictness &&
                NearlyEqual(a.seedU, b.seedU) && NearlyEqual(a.seedV, b.seedV);
        default:
            return false;
    }
}

bool MaskStateEqual(const MaskState& a, const MaskState& b) noexcept {
    if (a.width != b.width || a.height != b.height || a.revision != b.revision) return false;
    if (a.contentId != b.contentId) return false;
    if (a.chromaOperations.size() != b.chromaOperations.size()) return false;
    for (std::size_t index = 0u; index < a.chromaOperations.size(); ++index) {
        if (!ChromaOperationEqual(a.chromaOperations[index], b.chromaOperations[index])) return false;
    }
    if (a.alpha == b.alpha) return true;
    if (!a.alpha || !b.alpha) return !a.alpha && !b.alpha;
    return true;
}

bool MatteBackgroundEqual(const MatteBackgroundState& a, const MatteBackgroundState& b) noexcept {
    return a.enabled == b.enabled && (!a.enabled || a.rgb == b.rgb);
}

bool CropStateEqual(const CropTransformState& a, const CropTransformState& b) noexcept {
    // A full-frame crop with no rotation/flip/scale has the same rendered and
    // persistent meaning as the default state, regardless of the legacy
    // `enabled` bit.  Production quick-flip used to set that bit on the first
    // operation and leave it set after the inverse operation, so comparing the
    // raw flag made an identity edit stay dirty.  Compare canonical identity
    // before the legacy representation fields.
    const bool aIdentity = a.IsIdentity();
    const bool bIdentity = b.IsIdentity();
    if (aIdentity || bIdentity) return aIdentity && bIdentity;
    if ((a.quarterTurns % 4 + 4) % 4 != (b.quarterTurns % 4 + 4) % 4) return false;
    if (a.flipHorizontal != b.flipHorizontal || a.flipVertical != b.flipVertical) return false;
    if (a.outputDpi != b.outputDpi) return false;
    if (a.HasResize() != b.HasResize()) return false;
    if (a.HasResize()) {
        if (a.resizeWidthPx != b.resizeWidthPx || a.resizeHeightPx != b.resizeHeightPx ||
            a.resizeFitMode != b.resizeFitMode ||
            a.resizeBackgroundEnabled != b.resizeBackgroundEnabled) {
            return false;
        }
        if (a.resizeBackgroundEnabled && a.resizeBackgroundRgb != b.resizeBackgroundRgb) {
            return false;
        }
    }
    if (a.HasExpand() != b.HasExpand()) return false;
    if (a.HasExpand()) {
        if (a.expandLeftPx != b.expandLeftPx || a.expandTopPx != b.expandTopPx ||
            a.expandRightPx != b.expandRightPx || a.expandBottomPx != b.expandBottomPx ||
            a.expandBackgroundEnabled != b.expandBackgroundEnabled) {
            return false;
        }
        if (a.expandBackgroundEnabled && a.expandBackgroundRgb != b.expandBackgroundRgb) {
            return false;
        }
    }
    // Compare the crop stage independently of subsequent resize/expand and
    // density. Confirming a neutral full-frame selection must not create a
    // history entry just because another transform is already non-identity.
    const auto hasSelection = [](const CropTransformState& crop) {
        return crop.enabled && (!NearlyEqual(crop.left, 0.0f) ||
            !NearlyEqual(crop.top, 0.0f) || !NearlyEqual(crop.right, 1.0f) ||
            !NearlyEqual(crop.bottom, 1.0f) || !NearlyEqual(crop.rotationDegrees, 0.0f));
    };
    const bool aSelection = hasSelection(a);
    const bool bSelection = hasSelection(b);
    if (aSelection != bSelection || !NearlyEqual(a.scale, b.scale)) return false;
    if (!aSelection) return true;
    return NearlyEqual(a.left, b.left) && NearlyEqual(a.top, b.top) &&
        NearlyEqual(a.right, b.right) && NearlyEqual(a.bottom, b.bottom) &&
        NearlyEqual(a.rotationDegrees, b.rotationDegrees);
}

bool HistoryEquivalent(const EditSessionState& a, const EditSessionState& b) noexcept {
    const bool sameBase = a.renderBaseState == b.renderBaseState ||
        (a.renderBaseState && b.renderBaseState && HistoryEquivalent(*a.renderBaseState, *b.renderBaseState));
    return sameBase && a.convertToCmyk == b.convertToCmyk &&
        a.convertToRgb == b.convertToRgb &&
        AutoStateIntentEqual(a.autoOptimize, b.autoOptimize) && ColorStateEqual(a.color, b.color) &&
        MaskStateEqual(a.mask, b.mask) && MatteBackgroundEqual(a.matte, b.matte) &&
        CropStateEqual(a.crop, b.crop) && AnnotationStateEqual(a.annotation, b.annotation);
}

bool HasSessionMasks(const EditSessionState& state) noexcept {
    if (!state.mask.IsIdentity()) return true;
    return state.renderBaseState && HasSessionMasks(*state.renderBaseState);
}

void ClearSessionMasks(EditSessionState& state) {
    state.mask = {};
    state.matte = {};
    if (state.renderBaseState) {
        auto base = std::make_shared<EditSessionState>(*state.renderBaseState);
        ClearSessionMasks(*base);
        state.renderBaseState = std::move(base);
    }
    if (state.renderBaseState && AutoStateIntentEqual(state.autoOptimize, AutoOptimizeState{}) &&
        state.color.IsIdentity()) {
        const auto& base = *state.renderBaseState;
        const bool mergeCrop = state.crop.IsIdentity() || base.crop.IsIdentity();
        // An output annotation cannot be moved before a cropped base image.
        // Workspace Mask input excludes its live crop/annotations, so that
        // ordinary carry-through can merge back to the exact saved state.
        const bool mergeAnnotations = state.annotation.Empty() ||
            (base.annotation.Empty() && base.crop.IsIdentity());
        if (mergeCrop && mergeAnnotations) {
            EditSessionState restored = base;
            if (state.convertToCmyk) restored.convertToCmyk = true;
            if (state.convertToRgb) restored.convertToRgb = true;
            if (!state.crop.IsIdentity()) restored.crop = state.crop;
            if (!state.annotation.Empty()) restored.annotation = state.annotation;
            state = std::move(restored);
        }
    }
}

bool PersistentEquivalent(const EditSessionState& a, const EditSessionState& b) noexcept {
    // Keep a dedicated persistence seam even though the currently persisted
    // raster recipe has the same editable payload as history. Restore
    // diagnostics remain runtime provenance, not saved recipe content.
    const bool sameBase = a.renderBaseState == b.renderBaseState ||
        (a.renderBaseState && b.renderBaseState && PersistentEquivalent(*a.renderBaseState, *b.renderBaseState));
    return sameBase && a.convertToCmyk == b.convertToCmyk &&
        a.convertToRgb == b.convertToRgb &&
        AutoStateIntentEqual(a.autoOptimize, b.autoOptimize) && ColorStateEqual(a.color, b.color) &&
        MaskStateEqual(a.mask, b.mask) && MatteBackgroundEqual(a.matte, b.matte) &&
        CropStateEqual(a.crop, b.crop) && AnnotationStateEqual(a.annotation, b.annotation);
}

bool EditSessionStateEqual(const EditSessionState& a, const EditSessionState& b) noexcept {
    return PersistentEquivalent(a, b);
}

namespace {

bool CropSelectionEqual(const CropTransformState& a, const CropTransformState& b) noexcept {
    const auto hasSelection = [](const CropTransformState& crop) {
        return crop.enabled && (!NearlyEqual(crop.left, 0.0f) ||
            !NearlyEqual(crop.top, 0.0f) || !NearlyEqual(crop.right, 1.0f) ||
            !NearlyEqual(crop.bottom, 1.0f) || !NearlyEqual(crop.rotationDegrees, 0.0f));
    };
    const bool aSelection = hasSelection(a);
    const bool bSelection = hasSelection(b);
    if (aSelection != bSelection || !NearlyEqual(a.scale, b.scale)) return false;
    if (!aSelection) return true;
    return NearlyEqual(a.left, b.left) && NearlyEqual(a.top, b.top) &&
        NearlyEqual(a.right, b.right) && NearlyEqual(a.bottom, b.bottom) &&
        NearlyEqual(a.rotationDegrees, b.rotationDegrees);
}

bool CanvasSizeEqual(const CropTransformState& a, const CropTransformState& b) noexcept {
    if (a.outputDpi != b.outputDpi) return false;
    if (a.HasResize() != b.HasResize()) return false;
    if (a.HasResize()) {
        if (a.resizeWidthPx != b.resizeWidthPx || a.resizeHeightPx != b.resizeHeightPx ||
            a.resizeFitMode != b.resizeFitMode ||
            a.resizeBackgroundEnabled != b.resizeBackgroundEnabled) {
            return false;
        }
        if (a.resizeBackgroundEnabled && a.resizeBackgroundRgb != b.resizeBackgroundRgb) {
            return false;
        }
    }
    if (a.HasExpand() != b.HasExpand()) return false;
    if (a.HasExpand()) {
        if (a.expandLeftPx != b.expandLeftPx || a.expandTopPx != b.expandTopPx ||
            a.expandRightPx != b.expandRightPx || a.expandBottomPx != b.expandBottomPx ||
            a.expandBackgroundEnabled != b.expandBackgroundEnabled) {
            return false;
        }
        if (a.expandBackgroundEnabled && a.expandBackgroundRgb != b.expandBackgroundRgb) {
            return false;
        }
    }
    return true;
}

int TotalQuarterTurns(const EditSessionState& state) noexcept {
    int total = state.crop.quarterTurns;
    if (state.renderBaseState) total += TotalQuarterTurns(*state.renderBaseState);
    return (total % 4 + 4) % 4;
}

bool AnyCmykConverted(const EditSessionState& state) noexcept {
    return state.convertToCmyk ||
        (state.renderBaseState && AnyCmykConverted(*state.renderBaseState));
}

bool AnyRgbConverted(const EditSessionState& state) noexcept {
    return state.convertToRgb ||
        (state.renderBaseState && AnyRgbConverted(*state.renderBaseState));
}

bool AnyBaseDiffers(
    const std::shared_ptr<const EditSessionState>& a,
    const std::shared_ptr<const EditSessionState>& b) noexcept {
    if (a == b) return false;
    if (!a || !b) return true;
    return !PersistentEquivalent(*a, *b);
}

void CollectUnsavedCategoriesRecursive(
    const EditSessionState& current,
    const EditSessionState& saved,
    std::vector<UnsavedEditSummaryItem>& items) {
    const auto addUnique = [&](UnsavedEditCategory cat, std::wstring single, std::wstring shortPhrase) {
        for (const auto& existing : items) {
            if (existing.category == cat) return;
        }
        items.push_back(UnsavedEditSummaryItem{cat, std::move(single), std::move(shortPhrase)});
    };

    if (AnyCmykConverted(current) != AnyCmykConverted(saved)) {
        addUnique(UnsavedEditCategory::ConvertToCmyk,
            L"图片已转换为 CMYK，尚未保存。",
            L"已转换为 CMYK");
    }
    if (AnyRgbConverted(current) != AnyRgbConverted(saved)) {
        addUnique(UnsavedEditCategory::ConvertToRgb,
            L"图片已转换为 RGB，尚未保存。",
            L"已转换为 RGB");
    }

    const int deltaTurns = ((TotalQuarterTurns(current) - TotalQuarterTurns(saved)) % 4 + 4) % 4;
    if (deltaTurns == 1) {
        addUnique(UnsavedEditCategory::Rotate,
            L"图片已顺时针旋转 90°，尚未保存。",
            L"已旋转 90°");
    } else if (deltaTurns == 2) {
        addUnique(UnsavedEditCategory::Rotate,
            L"图片已旋转 180°，尚未保存。",
            L"已旋转 180°");
    } else if (deltaTurns == 3) {
        addUnique(UnsavedEditCategory::Rotate,
            L"图片已逆时针旋转 90°，尚未保存。",
            L"已逆时针旋转 90°");
    }

    const bool flipHChanged = current.crop.flipHorizontal != saved.crop.flipHorizontal;
    const bool flipVChanged = current.crop.flipVertical != saved.crop.flipVertical;
    if (flipHChanged && flipVChanged) {
        addUnique(UnsavedEditCategory::Flip, L"图片已翻转，尚未保存。", L"已翻转");
    } else if (flipHChanged) {
        addUnique(UnsavedEditCategory::Flip, L"图片已水平翻转，尚未保存。", L"已水平翻转");
    } else if (flipVChanged) {
        addUnique(UnsavedEditCategory::Flip, L"图片已垂直翻转，尚未保存。", L"已垂直翻转");
    }

    if (!CropSelectionEqual(current.crop, saved.crop)) {
        addUnique(UnsavedEditCategory::Crop, L"图片已裁切，尚未保存。", L"已裁切");
    }
    if (!CanvasSizeEqual(current.crop, saved.crop)) {
        addUnique(UnsavedEditCategory::CanvasSize, L"图片已调整画布尺寸，尚未保存。", L"已调整画布尺寸");
    }
    if (!AutoStateIntentEqual(current.autoOptimize, saved.autoOptimize)) {
        addUnique(UnsavedEditCategory::AutoOptimize, L"图片已应用自动优化，尚未保存。", L"已应用自动优化");
    }
    if (!ColorStateEqual(current.color, saved.color)) {
        addUnique(UnsavedEditCategory::ColorAdjustment, L"图片已调整颜色，尚未保存。", L"已调整颜色");
    }
    if (!MaskStateEqual(current.mask, saved.mask) ||
        !MatteBackgroundEqual(current.matte, saved.matte) ||
        AnyBaseDiffers(current.renderBaseState, saved.renderBaseState)) {
        addUnique(UnsavedEditCategory::MaskOrMatte, L"图片已修改蒙版或背景，尚未保存。", L"已修改蒙版或背景");
    }
    if (!AnnotationStateEqual(current.annotation, saved.annotation)) {
        addUnique(UnsavedEditCategory::Annotation, L"图片已添加标注，尚未保存。", L"已添加标注");
    }

    if (AnyBaseDiffers(current.renderBaseState, saved.renderBaseState)) {
        static const EditSessionState kEmptyState{};
        const EditSessionState& curBase = current.renderBaseState ? *current.renderBaseState : kEmptyState;
        const EditSessionState& savBase = saved.renderBaseState ? *saved.renderBaseState : kEmptyState;
        CollectUnsavedCategoriesRecursive(curBase, savBase, items);
    }
}

} // namespace

std::vector<UnsavedEditSummaryItem> SummarizeUnsavedEditCategories(
    const EditSessionState& current,
    const EditSessionState& saved) {
    std::vector<UnsavedEditSummaryItem> items;
    if (PersistentEquivalent(current, saved)) return items;
    CollectUnsavedCategoriesRecursive(current, saved, items);
    return items;
}

std::wstring FormatUnsavedEditsSummary(
    const EditSessionState& current,
    const EditSessionState& saved) {
    const std::vector<UnsavedEditSummaryItem> items = SummarizeUnsavedEditCategories(current, saved);
    if (items.empty()) return {};
    if (items.size() == 1u) return items[0].singleSentence;
    if (items.size() <= 3u) {
        std::wstring result;
        for (std::size_t i = 0u; i < items.size(); ++i) {
            if (i > 0u) result += L"、";
            result += items[i].shortPhrase;
        }
        result += L"，尚未保存。";
        return result;
    }
    return L"图片经过多项修改，尚未保存。";
}

// Edit history first node created during DocumentSession::Begin:
// HistoryEntry{state_, L"原始状态", revision_}

bool EditSession::Checkpoint(const std::wstring& label) {
    if (!active_) return false;
    if (!undo_.empty() && HistoryEquivalent(undo_.back().state, state_)) return false;
    ++revision_;
    ++stateVersion_;
    currentHistoryNodeId_ = nextHistoryNodeId_++;
    undo_.push_back(HistoryEntry{state_, label, revision_, currentHistoryNodeId_});
    constexpr std::size_t kHistoryLimit = 160u;
    if (undo_.size() > kHistoryLimit) undo_.erase(undo_.begin() + 1u);
    redo_.clear();
    lastHistoryLabel_ = label;
    return true;
}

bool EditSession::CanUndo() const noexcept { return active_ && undo_.size() > 1u; }
bool EditSession::CanRedo() const noexcept { return active_ && !redo_.empty(); }

bool EditSession::Undo() {
    if (!CanUndo()) return false;
    redo_.push_back(std::move(undo_.back()));
    undo_.pop_back();
    state_ = undo_.back().state;
    revision_ = undo_.back().revision;
    currentHistoryNodeId_ = undo_.back().historyNodeId;
    lastHistoryLabel_ = undo_.back().label;
    ++stateVersion_;
    return true;
}

bool EditSession::Redo() {
    if (!CanRedo()) return false;
    HistoryEntry entry = std::move(redo_.back());
    redo_.pop_back();
    state_ = entry.state;
    revision_ = entry.revision;
    currentHistoryNodeId_ = entry.historyNodeId;
    lastHistoryLabel_ = entry.label;
    undo_.push_back(std::move(entry));
    ++stateVersion_;
    return true;
}

std::vector<EditSession::HistoryItem> EditSession::History() const {
    std::vector<HistoryItem> result;
    result.reserve(undo_.size() + redo_.size());
    for (const HistoryEntry& entry : undo_) {
        result.push_back({entry.label, entry.revision, entry.historyNodeId});
    }
    // redo_ is a stack: its back is the immediately next chronological state.
    for (auto it = redo_.rbegin(); it != redo_.rend(); ++it) {
        result.push_back({it->label, it->revision, it->historyNodeId});
    }
    return result;
}

std::size_t EditSession::CurrentHistoryIndex() const noexcept {
    return undo_.empty() ? 0u : undo_.size() - 1u;
}

bool EditSession::JumpToHistory(std::size_t index) {
    if (!active_ || index >= undo_.size() + redo_.size()) return false;
    const std::size_t currentIndex = CurrentHistoryIndex();
    if (currentIndex == index) return true;
    if (currentIndex > index) {
        const std::size_t count = currentIndex - index;
        redo_.reserve(redo_.size() + count);
        for (std::size_t i = 0u; i < count; ++i) {
            redo_.push_back(std::move(undo_.back()));
            undo_.pop_back();
        }
    } else {
        const std::size_t count = index - currentIndex;
        undo_.reserve(undo_.size() + count);
        for (std::size_t i = 0u; i < count; ++i) {
            undo_.push_back(std::move(redo_.back()));
            redo_.pop_back();
        }
    }
    state_ = undo_.back().state;
    revision_ = undo_.back().revision;
    currentHistoryNodeId_ = undo_.back().historyNodeId;
    lastHistoryLabel_ = undo_.back().label;
    ++stateVersion_;
    return true;
}

bool EditSession::JumpToHistoryNode(std::uint64_t historyNodeId) {
    if (!active_ || historyNodeId == 0u) return false;
    for (std::size_t index = 0u; index < undo_.size(); ++index) {
        if (undo_[index].historyNodeId == historyNodeId) return JumpToHistory(index);
    }
    std::size_t chronologicalIndex = undo_.size();
    for (auto it = redo_.rbegin(); it != redo_.rend(); ++it, ++chronologicalIndex) {
        if (it->historyNodeId == historyNodeId) return JumpToHistory(chronologicalIndex);
    }
    return false;
}

void EditSession::MarkSaved() {
    if (!active_) return;
    savedState_ = state_;
    savedRevision_ = revision_;
}

void EditSession::MarkSavedState(const EditSessionState& state, std::uint64_t revision) {
    if (!active_) return;
    savedState_ = state;
    savedRevision_ = revision;
}

bool EditSession::AttachRestoreRuntimeMetadata(
    const RestoreArtifactRef& ref,
    const RestoreDiagnostics& diagnostics) {
    if (!active_ || !ref.Valid() || !CanonicalRestoreState(state_)) return false;

    bool hasMatch = false;
    bool conflict = false;
    const auto inspect = [&](const EditSessionState& candidate) {
        if (!RestoreRuntimeStateEquivalent(candidate, state_)) return;
        hasMatch = true;
        conflict = conflict || RestoreRuntimeRefConflicts(candidate, ref);
    };
    inspect(state_);
    inspect(savedState_);
    for (const HistoryEntry& entry : undo_) inspect(entry.state);
    for (const HistoryEntry& entry : redo_) inspect(entry.state);
    if (!hasMatch || conflict) return false;

    const auto attach = [&](EditSessionState& candidate) {
        if (RestoreRuntimeStateEquivalent(candidate, state_)) {
            SetRestoreRuntimeMetadata(candidate, ref, diagnostics);
        }
    };
    attach(state_);
    attach(savedState_);
    for (HistoryEntry& entry : undo_) attach(entry.state);
    for (HistoryEntry& entry : redo_) attach(entry.state);
    return true;
}

bool EditSession::HasUnsavedChanges() const {
    return active_ && !PersistentEquivalent(state_, savedState_);
}

std::shared_ptr<DecodedImage> RenderEditSession(
    const DecodedImage& original,
    const EditSessionState& state,
    const EditSessionRenderOptions& options,
    const std::function<bool()>& shouldCancel,
    std::wstring* errorMessage,
    RestoreExecutionService* restoreService,
    EditSessionRenderResult* renderResult) {
    if (errorMessage) errorMessage->clear();
    if (renderResult) *renderResult = {};
    const EditSessionRenderOptions baseOptions{};
    EditSessionRenderResult baseResult;
    std::shared_ptr<DecodedImage> current = state.renderBaseState
        ? RenderEditSession(
            original, *state.renderBaseState, baseOptions, shouldCancel,
            errorMessage, restoreService, renderResult ? &baseResult : nullptr)
        : CloneImage(original);
    if (renderResult) MergeRestoreRenderResult(*renderResult, baseResult);
    if (!current) return {};
    if (!renderResult && baseResult.restoreDegraded) {
        if (errorMessage && errorMessage->empty()) {
            *errorMessage = L"Restore SDK 不可用，无法确认自动优化结果。";
        }
        return {};
    }

    // The group's input is immutable. Subsequent edits act on its output;
    // replaying Chroma before the live controls preserves chronological color,
    // annotation and crop semantics without storing preview-resolution pixels.
    if (!state.mask.chromaOperations.empty()) {
        EditRecipe chromaRecipe;
        chromaRecipe.operations = state.mask.chromaOperations;
        chromaRecipe.revision = state.mask.revision;
        current = ApplyEditRecipe(*current, chromaRecipe, shouldCancel, errorMessage);
        if (!current) return {};
    }

    const AutoOptimizeIntent autoIntent = EffectiveIntent(state.autoOptimize);
    if (autoIntent.enabled && state.autoOptimize.planValid) {
        const float master = std::clamp(autoIntent.correctionStrength, 0.0f, 1.0f);
        const bool canonicalInput = !state.renderBaseState &&
            state.mask.chromaOperations.empty();
        const bool hasCachedComponents = canonicalInput &&
            state.autoOptimize.plan.restoreEngineActive &&
            options.restoreLuminance && options.restoreColor;
        AutoOptimizeComponentsResult restoreResult;
        if (hasCachedComponents) {
            restoreResult.requested = true;
            restoreResult.status = RestoreSdkRunStatus::Success;
            restoreResult.luminance = options.restoreLuminance;
            restoreResult.color = options.restoreColor;
        } else {
            current = ApplyAutoOptimizeSplit(
                *current, state.autoOptimize.plan,
                std::clamp(autoIntent.denoiseStrength, 0.0f, 1.0f) * master,
                std::clamp(autoIntent.saturationStrength, 0.0f, 1.0f) * master,
                shouldCancel, false, restoreService, errorMessage,
                renderResult ? &restoreResult : nullptr);
        }
        if (renderResult) {
            MergeAutoOptimizeResult(
                *renderResult, restoreResult,
                canonicalInput && !state.renderBaseState &&
                    state.mask.chromaOperations.empty());
        }
        // Cache components are only valid for the raw source. If this state
        // has a baseline/chroma replay, ignore injected components and use the
        // normal execution path above; never expose them as artifact-eligible.
        if (hasCachedComponents) {
            current = ComposeAutoOptimizeComponents(
                *current, *restoreResult.luminance, *restoreResult.color,
                std::clamp(autoIntent.denoiseStrength, 0.0f, 1.0f) * master,
                std::clamp(autoIntent.saturationStrength, 0.0f, 1.0f) * master,
                false);
            if (!current && renderResult) {
                renderResult->restoreStatus = RestoreSdkRunStatus::Failed;
                renderResult->restoreDiagnostics.error =
                    "Unable to compose cached Restore components";
                renderResult->restoreArtifactEligible = false;
                renderResult->restoreLuminance.reset();
                renderResult->restoreColor.reset();
            }
        }
        if (!current) {
            if (errorMessage && errorMessage->empty()) {
                *errorMessage = L"无法生成自动优化状态。";
            }
            return {};
        }
    }

    current = ApplyColorAdjustments(*current, state.color, shouldCancel);
    if (!current) {
        if (shouldCancel && shouldCancel()) {
            if (errorMessage) errorMessage->clear();
            if (renderResult) renderResult->restoreStatus = RestoreSdkRunStatus::Cancelled;
        } else if (errorMessage) *errorMessage = L"无法生成颜色调整状态。";
        return {};
    }

    current = ApplyMaskState(*current, state.mask, shouldCancel);
    if (!current) {
        if (errorMessage) *errorMessage = L"无法生成抠像 Mask 状态。";
        return {};
    }
    if (state.matte.enabled) {
        current = ApplyMatteBackground(*current, state.matte, shouldCancel);
        if (!current) {
            if (errorMessage) *errorMessage = L"无法生成抠像背景。";
            return {};
        }
    }

    if (options.applyAnnotations) {
        current = ApplyAnnotations(*current, state.annotation, shouldCancel, errorMessage);
        if (!current) return {};
    }

    // The crop tool hides only the pending crop/fine-angle projection. An
    // accepted whole-image orientation remains visible without leaving the tool.
    current = ApplyCropTransform(*current, state.crop, shouldCancel, errorMessage,
        options.applyCropTransform, options.boundedCanvasDraftPreview);
    if (!current) return {};

    current->editPreview = true;
    if (options.produceDisplayPixels) {
        current->displayPixels = current->srgbPixels;
        current->displayColor = {ColorState::Working, ColorEncoding::SRGB,
            {ColorProfileKind::StandardSRGB, "sRGB"}};
    } else current->displayPixels.clear();
    if (renderResult && (state.renderBaseState || !state.mask.chromaOperations.empty())) {
        renderResult->restoreArtifactEligible = false;
        renderResult->restoreLuminance.reset();
        renderResult->restoreColor.reset();
    }
    if (renderResult && renderResult->restoreDegraded) {
        renderResult->restoreArtifactEligible = false;
        renderResult->restoreLuminance.reset();
        renderResult->restoreColor.reset();
    }
    return current;
}

std::shared_ptr<DecodedImage> RenderCropTransformPreview(
    const DecodedImage& source,
    const CropTransformState& crop,
    const std::function<bool()>& shouldCancel,
    std::wstring* errorMessage) {
    if (errorMessage) errorMessage->clear();
    return ApplyCropTransform(source, crop, shouldCancel, errorMessage);
}

RedactPoint MapRenderedPointToOriginal(float renderedU, float renderedV, const CropTransformState& crop) noexcept {
    renderedU = Clamp01(renderedU);
    renderedV = Clamp01(renderedV);
    if (crop.flipHorizontal) renderedU = 1.0f - renderedU;
    if (crop.flipVertical) renderedV = 1.0f - renderedV;
    if (crop.IsIdentity()) return {renderedU, renderedV};
    const float left = std::clamp(std::min(crop.left, crop.right), 0.0f, 1.0f);
    const float right = std::clamp(std::max(crop.left, crop.right), 0.0f, 1.0f);
    const float top = std::clamp(std::min(crop.top, crop.bottom), 0.0f, 1.0f);
    const float bottom = std::clamp(std::max(crop.top, crop.bottom), 0.0f, 1.0f);
    const float width = std::max(1e-6f, right - left);
    const float height = std::max(1e-6f, bottom - top);
    float x = (renderedU - 0.5f) * width;
    float y = (renderedV - 0.5f) * height;
    const float radians = crop.rotationDegrees * kPi / 180.0f;
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    const float rx = x * c - y * s;
    const float ry = x * s + y * c;
    const float u = Clamp01((left + right) * 0.5f + rx);
    const float v = Clamp01((top + bottom) * 0.5f + ry);
    switch ((crop.quarterTurns % 4 + 4) % 4) {
        case 1: return {v, 1.0f - u};
        case 2: return {1.0f - u, 1.0f - v};
        case 3: return {1.0f - v, u};
        default: return {u, v};
    }
}

RedactPoint MapOriginalPointToRendered(float originalU, float originalV, const CropTransformState& crop) noexcept {
    originalU = Clamp01(originalU);
    originalV = Clamp01(originalV);
    if (crop.IsIdentity()) return {originalU, originalV};
    const float sourceU = originalU, sourceV = originalV;
    switch ((crop.quarterTurns % 4 + 4) % 4) {
        case 1: originalU = 1.0f - sourceV; originalV = sourceU; break;
        case 2: originalU = 1.0f - sourceU; originalV = 1.0f - sourceV; break;
        case 3: originalU = sourceV; originalV = 1.0f - sourceU; break;
        default: break;
    }
    const float left = std::clamp(std::min(crop.left, crop.right), 0.0f, 1.0f);
    const float right = std::clamp(std::max(crop.left, crop.right), 0.0f, 1.0f);
    const float top = std::clamp(std::min(crop.top, crop.bottom), 0.0f, 1.0f);
    const float bottom = std::clamp(std::max(crop.top, crop.bottom), 0.0f, 1.0f);
    const float width = std::max(1e-6f, right - left);
    const float height = std::max(1e-6f, bottom - top);
    const float x = originalU - (left + right) * 0.5f;
    const float y = originalV - (top + bottom) * 0.5f;
    const float radians = -crop.rotationDegrees * kPi / 180.0f;
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    const float rx = x * c - y * s;
    const float ry = x * s + y * c;
    float u = rx / width + 0.5f;
    float v = ry / height + 0.5f;
    if (crop.flipHorizontal) u = 1.0f - u;
    if (crop.flipVertical) v = 1.0f - v;
    return {Clamp01(u), Clamp01(v)};
}

} // namespace fasticc
