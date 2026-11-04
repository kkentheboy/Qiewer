#include "edit_session.h"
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
        AutoStateIntentEqualIgnoringRestoreRuntime(a.autoOptimize, b.autoOptimize) &&
        ColorStateEqual(a.color, b.color) && MaskStateEqual(a.mask, b.mask) &&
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
bool LocalMean(const DecodedImage& image, const std::vector<float>& values,
    unsigned radius, std::vector<float>& mean, const std::function<bool()>& cancel) {
    const auto w = image.width, h = image.height;
    std::vector<std::array<float, 2>> rows(values.size());
    mean.resize(values.size());
    for (unsigned y = 0; y < h; ++y) {
        if (cancel && cancel()) return false;
        double sum = 0.0, weight = 0.0;
        unsigned next = 0;
        for (unsigned x = 0; x < w; ++x) {
            const auto end = static_cast<unsigned>(std::min<std::uint64_t>(w, std::uint64_t(x) + radius + 1u));
            for (; next < end; ++next) {
                const auto i = std::size_t(y) * w + next;
                const float a = image.srgbPixels[i * 4u + 3u] / 255.0f;
                sum += values[i] * a; weight += a;
            }
            if (x > radius) {
                const auto i = std::size_t(y) * w + x - radius - 1u;
                const float a = image.srgbPixels[i * 4u + 3u] / 255.0f;
                sum -= values[i] * a; weight -= a;
            }
            rows[std::size_t(y) * w + x] = {static_cast<float>(sum), static_cast<float>(weight)};
        }
    }
    for (unsigned x = 0; x < w; ++x) {
        if (cancel && cancel()) return false;
        double sum = 0.0, weight = 0.0;
        unsigned next = 0;
        for (unsigned y = 0; y < h; ++y) {
            const auto end = static_cast<unsigned>(std::min<std::uint64_t>(h, std::uint64_t(y) + radius + 1u));
            for (; next < end; ++next) {
                const auto& row = rows[std::size_t(next) * w + x];
                sum += row[0]; weight += row[1];
            }
            if (y > radius) {
                const auto& row = rows[std::size_t(y - radius - 1u) * w + x];
                sum -= row[0]; weight -= row[1];
            }
            const auto i = std::size_t(y) * w + x;
            mean[i] = weight > 1e-8 ? static_cast<float>(sum / weight) : values[i];
        }
    }
    return true;
}

bool LocalMinimum(std::vector<float>& values, unsigned w, unsigned h,
    unsigned radius, const std::function<bool()>& cancel) {
    std::vector<float> scratch(values.size());
    std::vector<unsigned> queue(std::max(w, h));
    for (unsigned axis = 0; axis < 2u; ++axis) {
        const unsigned lines = axis == 0 ? h : w, length = axis == 0 ? w : h;
        const auto index = [=](unsigned line, unsigned p) {
            return axis == 0 ? std::size_t(line) * w + p : std::size_t(p) * w + line;
        };
        for (unsigned line = 0; line < lines; ++line) {
            if (cancel && cancel()) return false;
            unsigned head = 0, tail = 0, next = 0;
            for (unsigned p = 0; p < length; ++p) {
                const auto end = static_cast<unsigned>(std::min<std::uint64_t>(length, std::uint64_t(p) + radius + 1u));
                for (; next < end; ++next) {
                    while (tail > head && values[index(line, queue[tail - 1u])] >= values[index(line, next)]) --tail;
                    queue[tail++] = next;
                }
                while (tail > head && std::uint64_t(queue[head]) + radius < p) ++head;
                scratch[index(line, p)] = values[index(line, queue[head])];
            }
        }
        values.swap(scratch);
    }
    return true;
}

bool ApplySpatialColorEffects(DecodedImage& image, const ColorAdjustmentState& state,
    const std::function<bool()>& cancel) {
    const float dehaze = ClampSigned100(state.dehaze) / 100.0f;
    const float texture = ClampSigned100(state.texture) / 100.0f;
    const float clarity = ClampSigned100(state.clarity) / 100.0f;
    if (dehaze == 0.0f && texture == 0.0f && clarity == 0.0f) return true;
    const auto count = std::size_t(image.width) * image.height;
    const unsigned edge = std::max(image.width, image.height);
    std::vector<float> field(count), filtered;
    if (dehaze != 0.0f) {
        // A bounded dark-channel atmospheric model, in the existing sRGB
        // working representation. Estimate airlight from the brightest visible
        // sample. A transmission floor bounds amplification/noise near white.
        std::array<float, 3> air{1.0f, 1.0f, 1.0f};
        float brightest = -1.0f;
        for (std::size_t i = 0; i < count; ++i) {
            if ((i & 0x7FFFu) == 0u && cancel && cancel()) return false;
            const auto off = i * 4u;
            const float a = image.srgbPixels[off + 3u] / 255.0f;
            if (a < 0.5f) continue;
            const float b = image.srgbPixels[off] / (255.0f * a);
            const float g = image.srgbPixels[off + 1u] / (255.0f * a);
            const float r = image.srgbPixels[off + 2u] / (255.0f * a);
            const float luma = 0.0722f * b + 0.7152f * g + 0.2126f * r;
            if (luma > brightest) {
                brightest = luma;
                air = {std::max(0.1f, b), std::max(0.1f, g), std::max(0.1f, r)};
            }
        }
        for (std::size_t i = 0; i < count; ++i) {
            if ((i & 0x7FFFu) == 0u && cancel && cancel()) return false;
            const auto off = i * 4u;
            const float a = image.srgbPixels[off + 3u] / 255.0f;
            field[i] = 1.0f;
            if (a <= 0.0f) {
                image.srgbPixels[off + 0u] = 0u;
                image.srgbPixels[off + 1u] = 0u;
                image.srgbPixels[off + 2u] = 0u;
                image.srgbPixels[off + 3u] = 0u;
                continue;
            }
            if (a > 0.0f) for (unsigned c = 0; c < 3u; ++c)
                field[i] = std::min(field[i], image.srgbPixels[off + c] / (255.0f * a * air[c]));
        }
        if (!LocalMinimum(field, image.width, image.height, std::max(1u, edge / 128u), cancel)) return false;
        // Smooth patch transitions before reconstructing RGB to limit halos.
        if (!LocalMean(image, field, std::max(1u, edge / 256u), filtered, cancel)) return false;
        for (std::size_t i = 0; i < count; ++i) {
            if ((i & 0x7FFFu) == 0u && cancel && cancel()) return false;
            const auto off = i * 4u;
            const float a = image.srgbPixels[off + 3u] / 255.0f;
            if (a <= 0.0f) continue;
            const float transmission = std::max(0.25f, 1.0f - 0.85f * std::abs(dehaze) * filtered[i]);
            for (unsigned c = 0; c < 3u; ++c) {
                const float value = image.srgbPixels[off + c] / (255.0f * a);
                const float adjusted = dehaze > 0.0f ? (value - air[c]) / transmission + air[c]
                    : value * transmission + air[c] * (1.0f - transmission);
                image.srgbPixels[off + c] = static_cast<BYTE>(std::lround(Clamp01(adjusted) * a * 255.0f));
            }
        }
    }
    if (texture == 0.0f && clarity == 0.0f) return true;
    for (std::size_t i = 0; i < count; ++i) {
        if ((i & 0x7FFFu) == 0u && cancel && cancel()) return false;
        const auto off = i * 4u;
        const float a = image.srgbPixels[off + 3u] / 255.0f;
        if (a <= 0.0f) {
            image.srgbPixels[off + 0u] = 0u;
            image.srgbPixels[off + 1u] = 0u;
            image.srgbPixels[off + 2u] = 0u;
            image.srgbPixels[off + 3u] = 0u;
            field[i] = 0.0f;
            continue;
        }
        field[i] = a > 0.0f ? (0.0722f * image.srgbPixels[off] +
            0.7152f * image.srgbPixels[off + 1u] + 0.2126f * image.srgbPixels[off + 2u]) / (255.0f * a) : 0.0f;
    }
    for (unsigned effect = 0; effect < 2u; ++effect) {
        const float amount = effect == 0 ? texture : clarity;
        if (amount == 0.0f) continue;
        const unsigned radius = effect == 0 ? std::max(1u, edge / 512u) : std::max(2u, edge / 64u);
        if (!LocalMean(image, field, radius, filtered, cancel)) return false;
        for (std::size_t i = 0; i < count; ++i) {
            if ((i & 0x7FFFu) == 0u && cancel && cancel()) return false;
            const auto off = i * 4u;
            const float a = image.srgbPixels[off + 3u] / 255.0f;
            if (a <= 0.0f) continue;
            const float detail = field[i] - filtered[i];
            const float midtone = effect == 0 ? 1.0f : 4.0f * field[i] * (1.0f - field[i]);
            const float delta = amount * midtone * (effect == 0 ? 0.65f : 0.8f) * detail /
                (1.0f + 8.0f * std::abs(detail));
            for (unsigned c = 0; c < 3u; ++c) {
                const float value = image.srgbPixels[off + c] / (255.0f * a);
                image.srgbPixels[off + c] = static_cast<BYTE>(std::lround(Clamp01(value + delta) * a * 255.0f));
            }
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

    // The working buffer has a finite byte/alpha domain. Reuse the exact
    // floating-point exposure equations within this render invocation, lazily
    // evaluating only alpha rows actually present. Values stay float until the
    // original final pack; no intermediate 8-bit quantization is introduced.
    const std::size_t rowsPerSlice = std::max<std::size_t>(
        (source.height + 15u) / 16u, (65536u + source.width - 1u) / source.width);
    if (!globalColorNeutral) {
        const auto processRows = [&](std::size_t firstRow, std::size_t lastRow) {
            // Each slice owns its lazy alpha/exposure table. No worker writes
            // another slice's table or pixels; the original float math is kept.
            std::vector<float> exposureValues;
            std::array<bool, 256> exposureRows{};
            if (!exposureNeutral) exposureValues.resize(256u * 256u);
            for (std::size_t i = firstRow * source.width; i < lastRow * source.width; ++i) {
                if ((i % source.width == 0u || (i & 0xFFFu) == 0u) && shouldCancel && shouldCancel()) return;
                const std::size_t off = i * 4u;
                const float a = pixels[off + 3u] / 255.0f;
                if (a <= 0.0f) {
                    output->srgbPixels[off + 0u] = 0u;
                    output->srgbPixels[off + 1u] = 0u;
                    output->srgbPixels[off + 2u] = 0u;
                    output->srgbPixels[off + 3u] = 0u;
                    continue;
                }
                float b = Clamp01((pixels[off + 0u] / 255.0f) / a);
                float g = Clamp01((pixels[off + 1u] / 255.0f) / a);
                float r = Clamp01((pixels[off + 2u] / 255.0f) / a);

                // Exposure in linear light. Keep the exact neutral path in its
                // original sRGB bytes; the round trip is not an identity for all
                // 8-bit values.
                if (!exposureNeutral) {
                    const BYTE alphaByte = pixels[off + 3u];
                    float* row = exposureValues.data() + static_cast<std::size_t>(alphaByte) * 256u;
                    if (!exposureRows[alphaByte]) {
                        for (unsigned value = 0u; value < 256u; ++value) {
                            const float channel = Clamp01((value / 255.0f) / a);
                            row[value] = LinearToSrgb(SrgbToLinear(channel) * exposure);
                        }
                        exposureRows[alphaByte] = true;
                    }
                    r = row[pixels[off + 2u]];
                    g = row[pixels[off + 1u]];
                    b = row[pixels[off + 0u]];
                }

                // Temperature/tint are intentionally conservative global white-balance
                // nudges. They preserve neutral density better than a raw channel offset.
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

                const auto pack = [a](float c) -> BYTE {
                    return static_cast<BYTE>(std::lround(Clamp01(c) * a * 255.0f));
                };
                output->srgbPixels[off] = pack(b);
                output->srgbPixels[off + 1u] = pack(g);
                output->srgbPixels[off + 2u] = pack(r);
            }
        };
        if (!ParallelFor(0u, source.height, rowsPerSlice, processRows, shouldCancel,
                TaskPriority::Interactive)) return {};
    }

    if (!ApplySpatialColorEffects(*output, state, shouldCancel)) return {};
    if (vignette == 0.0f && grain == 0.0f && !state.invert) return output;
    const float grainSize = std::isfinite(state.grainSize)
        ? std::clamp(state.grainSize, kGrainSizeMinimum, kGrainSizeMaximum)
        : kGrainSizeDefault;
    const float grainDiameterMultiplier = grainSize == kGrainSizeDefault ? 1.0f :
        std::exp2((grainSize - kGrainSizeDefault) / kGrainSizePointsPerDoubling);
    const float grainScale = (1024.0f / static_cast<float>(std::max(source.width, source.height))) /
        grainDiameterMultiplier;
    const auto finishRows = [&](std::size_t firstRow, std::size_t lastRow) {
        for (std::size_t i = firstRow * source.width; i < lastRow * source.width; ++i) {
            if ((i % source.width == 0u || (i & 0xFFFu) == 0u) && shouldCancel && shouldCancel()) return;
            const auto off = i * 4u;
            const float a = output->srgbPixels[off + 3u] / 255.0f;
            if (a <= 0.0f) {
                output->srgbPixels[off + 0u] = 0u;
                output->srgbPixels[off + 1u] = 0u;
                output->srgbPixels[off + 2u] = 0u;
                output->srgbPixels[off + 3u] = 0u;
                continue;
            }
            float b = Clamp01(output->srgbPixels[off] / (255.0f * a));
            float g = Clamp01(output->srgbPixels[off + 1u] / (255.0f * a));
            float r = Clamp01(output->srgbPixels[off + 2u] / (255.0f * a));

            if (vignette != 0.0f) {
                const float nx = ((static_cast<float>(i % source.width) + 0.5f) * invW - 0.5f) * 2.0f;
                const float ny = ((static_cast<float>(i / source.width) + 0.5f) * invH - 0.5f) * 2.0f;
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
                const float n = GrainSample((static_cast<float>(i % source.width) + 0.5f) * grainScale,
                    (static_cast<float>(i / source.width) + 0.5f) * grainScale);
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

            const auto premultiply = [a](float c) -> std::uint8_t {
                return static_cast<std::uint8_t>(std::clamp<long>(std::lround(Clamp01(c) * a * 255.0f), 0, 255));
            };
            output->srgbPixels[off + 0u] = premultiply(b);
            output->srgbPixels[off + 1u] = premultiply(g);
            output->srgbPixels[off + 2u] = premultiply(r);
            output->srgbPixels[off + 3u] = static_cast<std::uint8_t>(std::clamp<long>(std::lround(a * 255.0f), 0, 255));
        }
    };
    if (!ParallelFor(0u, source.height, rowsPerSlice, finishRows, shouldCancel,
            TaskPriority::Interactive)) return {};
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
        recipe.Append(std::move(op));
    }
    if (recipe.Empty()) return CloneImage(source);
    return ApplyEditRecipe(source, recipe, shouldCancel, errorMessage);
}

std::shared_ptr<DecodedImage> ApplyCropTransform(
    const DecodedImage& source,
    const CropTransformState& crop,
    const std::function<bool()>& shouldCancel,
    std::wstring* errorMessage,
    bool applyCropAndFlips = true) {
    if (crop.IsIdentity()) return CloneImage(source);
    EditRecipe recipe;
    if (crop.quarterTurns % 4 != 0) {
        EditOperation rotate;
        rotate.kind = EditOperationKind::Rotate90;
        rotate.quarterTurns = crop.quarterTurns;
        recipe.Append(rotate);
    }
    if (applyCropAndFlips && crop.enabled) {
        EditOperation cropOp;
        cropOp.kind = EditOperationKind::Crop;
        cropOp.left = crop.left;
        cropOp.top = crop.top;
        cropOp.right = crop.right;
        cropOp.bottom = crop.bottom;
        cropOp.cropRotationDegrees = crop.rotationDegrees;
        recipe.Append(cropOp);
    }
    if (applyCropAndFlips && crop.flipHorizontal) {
        EditOperation flipOp;
        flipOp.kind = EditOperationKind::FlipHorizontal;
        recipe.Append(flipOp);
    }
    if (applyCropAndFlips && crop.flipVertical) {
        EditOperation flipOp;
        flipOp.kind = EditOperationKind::FlipVertical;
        recipe.Append(flipOp);
    }
    if (applyCropAndFlips && crop.scale > 1.000001) {
        EditOperation scale;
        scale.kind = EditOperationKind::Scale;
        scale.scaleFactor = crop.scale;
        recipe.Append(scale);
    }
    auto output = ApplyEditRecipe(source, recipe, shouldCancel, errorMessage);
    if (output) {
        const auto dimensions = ResolveEditRecipeDimensions(
            source.outputWidth ? source.outputWidth : (source.sourceWidth ? source.sourceWidth : source.width),
            source.outputHeight ? source.outputHeight : (source.sourceHeight ? source.sourceHeight : source.height), recipe);
        output->outputWidth = dimensions.width;
        output->outputHeight = dimensions.height;
    }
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
    if (quarterTurns % 4 != 0 || flipHorizontal || flipVertical) return false;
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
    if (a.enabled != b.enabled) return false;
    return NearlyEqual(a.left, b.left) && NearlyEqual(a.top, b.top) &&
        NearlyEqual(a.right, b.right) && NearlyEqual(a.bottom, b.bottom) &&
        NearlyEqual(a.scale, b.scale) && NearlyEqual(a.rotationDegrees, b.rotationDegrees);
}

bool HistoryEquivalent(const EditSessionState& a, const EditSessionState& b) noexcept {
    const bool sameBase = a.renderBaseState == b.renderBaseState ||
        (a.renderBaseState && b.renderBaseState && HistoryEquivalent(*a.renderBaseState, *b.renderBaseState));
    return sameBase && AutoStateIntentEqual(a.autoOptimize, b.autoOptimize) && ColorStateEqual(a.color, b.color) &&
        MaskStateEqual(a.mask, b.mask) && CropStateEqual(a.crop, b.crop) &&
        AnnotationStateEqual(a.annotation, b.annotation);
}

void ClearSessionMasks(EditSessionState& state) {
    state.mask = {};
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
    return sameBase && AutoStateIntentEqual(a.autoOptimize, b.autoOptimize) && ColorStateEqual(a.color, b.color) &&
        MaskStateEqual(a.mask, b.mask) && CropStateEqual(a.crop, b.crop) &&
        AnnotationStateEqual(a.annotation, b.annotation);
}

bool EditSessionStateEqual(const EditSessionState& a, const EditSessionState& b) noexcept {
    return PersistentEquivalent(a, b);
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

    if (options.applyAnnotations) {
        current = ApplyAnnotations(*current, state.annotation, shouldCancel, errorMessage);
        if (!current) return {};
    }

    // The crop tool hides only the pending crop/fine-angle projection. An
    // accepted whole-image orientation remains visible without leaving the tool.
    current = ApplyCropTransform(*current, state.crop, shouldCancel, errorMessage,
        options.applyCropTransform);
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
