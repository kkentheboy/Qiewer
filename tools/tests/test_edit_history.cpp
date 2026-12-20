#include "edit_session.h"
#include "annotation_raster_geometry.h"
#include "annotation_projection.h"
#include "thread_pool.h"
#include "restore_artifact_cache.h"
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <functional>
#include <iostream>
#include <limits>
#include <string>
#include <thread>
#include <utility>
#include <vector>
using namespace fasticc;

static std::uint8_t PremultiplyByte(float value, std::uint8_t alpha = 255u) {
    const float clamped = std::clamp(value, 0.0f, 1.0f);
    return static_cast<std::uint8_t>(std::clamp<long>(
        std::lround(clamped * static_cast<float>(alpha)), 0l, 255l));
}

static std::uint8_t ContrastOnlyByte(std::uint8_t value, float contrast) {
    const float amount = std::clamp(contrast, -100.0f, 100.0f) / 100.0f;
    const float slope = amount >= 0.0f ? 1.0f + 1.7f * amount : 1.0f + 0.75f * amount;
    const float normalized = static_cast<float>(value) / 255.0f;
    return static_cast<std::uint8_t>(std::clamp<long>(
        std::lround(std::clamp((normalized - 0.5f) * slope + 0.5f, 0.0f, 1.0f) * 255.0f),
        0l, 255l));
}

static void SetPbgraPixel(
    DecodedImage& image, std::uint32_t x, std::uint32_t y,
    float r, float g, float b, std::uint8_t alpha = 255u) {
    const std::size_t offset =
        (static_cast<std::size_t>(y) * image.width + x) * 4u;
    image.srgbPixels[offset + 0u] = PremultiplyByte(b, alpha);
    image.srgbPixels[offset + 1u] = PremultiplyByte(g, alpha);
    image.srgbPixels[offset + 2u] = PremultiplyByte(r, alpha);
    image.srgbPixels[offset + 3u] = alpha;
}

static DecodedImage MakeColorFixture(std::uint32_t width = 9u, std::uint32_t height = 9u) {
    DecodedImage image;
    image.width = image.sourceWidth = width;
    image.height = image.sourceHeight = height;
    image.srgbPixels.resize(static_cast<std::size_t>(width) * height * 4u);
    for (std::uint32_t y = 0u; y < height; ++y) {
        for (std::uint32_t x = 0u; x < width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(width);
            const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(height);
            const float checker = ((x + y) & 1u) ? 0.035f : -0.025f;
            SetPbgraPixel(image, x, y,
                0.12f + 0.72f * u,
                0.16f + 0.62f * v,
                0.22f + 0.42f * (0.65f * u + 0.35f * v) + checker);
        }
    }
    return image;
}

static DecodedImage MakeUniformFixture(
    std::uint32_t width, std::uint32_t height, std::uint8_t value) {
    DecodedImage image;
    image.width = image.sourceWidth = width;
    image.height = image.sourceHeight = height;
    image.srgbPixels.assign(static_cast<std::size_t>(width) * height * 4u, value);
    for (std::size_t offset = 3u; offset < image.srgbPixels.size(); offset += 4u) {
        image.srgbPixels[offset] = 255u;
    }
    return image;
}

static DecodedImage MakeImpulseFixture() {
    DecodedImage image = MakeUniformFixture(9u, 9u, 96u);
    SetPbgraPixel(image, 4u, 4u, 0.95f, 0.95f, 0.95f);
    return image;
}

static DecodedImage MakeFogFixture() {
    DecodedImage image;
    image.width = image.sourceWidth = 9u;
    image.height = image.sourceHeight = 9u;
    image.srgbPixels.resize(9u * 9u * 4u);
    // A synthetic atmospheric-veil image: the observed pixel is a scene color
    // attenuated by a spatially varying transmission plus bright airlight.
    // It gives a deterministic model witness without prescribing a commercial
    // dehaze look.
    for (std::uint32_t y = 0u; y < image.height; ++y) {
        for (std::uint32_t x = 0u; x < image.width; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / image.width;
            const float v = (static_cast<float>(y) + 0.5f) / image.height;
            const float transmission = 0.25f + 0.68f * u;
            const float sceneR = 0.12f + 0.68f * v;
            const float sceneG = 0.20f + 0.55f * u;
            const float sceneB = 0.10f + 0.70f * (1.0f - v);
            SetPbgraPixel(image, x, y,
                sceneR * transmission + 0.86f * (1.0f - transmission),
                sceneG * transmission + 0.90f * (1.0f - transmission),
                sceneB * transmission + 0.92f * (1.0f - transmission));
        }
    }
    return image;
}

static bool SamePixels(const DecodedImage& a, const DecodedImage& b) {
    return a.width == b.width && a.height == b.height && a.srgbPixels == b.srgbPixels;
}

static bool HasPixelChange(const DecodedImage& before, const DecodedImage& after) {
    return before.srgbPixels != after.srgbPixels;
}

static bool PremultipliedAndAlphaStable(
    const DecodedImage& source, const DecodedImage& rendered) {
    if (source.width != rendered.width || source.height != rendered.height ||
        source.srgbPixels.size() != rendered.srgbPixels.size()) return false;
    for (std::size_t offset = 0u; offset < source.srgbPixels.size(); offset += 4u) {
        const std::uint8_t sourceAlpha = source.srgbPixels[offset + 3u];
        if (rendered.srgbPixels[offset + 3u] != sourceAlpha ||
            rendered.srgbPixels[offset + 0u] > sourceAlpha ||
            rendered.srgbPixels[offset + 1u] > sourceAlpha ||
            rendered.srgbPixels[offset + 2u] > sourceAlpha) return false;
        if (sourceAlpha == 0u &&
            (rendered.srgbPixels[offset + 0u] != 0u ||
             rendered.srgbPixels[offset + 1u] != 0u ||
             rendered.srgbPixels[offset + 2u] != 0u)) return false;
    }
    return true;
}

static float StraightChannel(
    const DecodedImage& image, std::size_t pixel, std::size_t channel) {
    const std::size_t offset = pixel * 4u;
    if (offset + 3u >= image.srgbPixels.size() || channel > 2u) return 0.0f;
    const float alpha = image.srgbPixels[offset + 3u] / 255.0f;
    return alpha > 0.0f ? image.srgbPixels[offset + channel] / (255.0f * alpha) : 0.0f;
}

static float StraightLuma(const DecodedImage& image, std::size_t pixel) {
    return 0.0722f * StraightChannel(image, pixel, 0u) +
        0.7152f * StraightChannel(image, pixel, 1u) +
        0.2126f * StraightChannel(image, pixel, 2u);
}

static bool TestExposureByteAlphaDomain() {
    DecodedImage source;
    source.width = source.sourceWidth = 256u;
    source.height = source.sourceHeight = 256u;
    source.srgbPixels.resize(256u * 256u * 4u);
    for (unsigned alpha = 0u; alpha < 256u; ++alpha) {
        for (unsigned value = 0u; value < 256u; ++value) {
            const std::size_t offset = (alpha * 256u + value) * 4u;
            source.srgbPixels[offset] = static_cast<BYTE>(value);
            source.srgbPixels[offset + 1u] = static_cast<BYTE>((value * 13u + 7u) & 255u);
            source.srgbPixels[offset + 2u] = static_cast<BYTE>((value * 97u + 3u) & 255u);
            source.srgbPixels[offset + 3u] = static_cast<BYTE>(alpha);
        }
    }
    for (float ev : {-5.0f, -1.5f, -0.0001f, 0.0001f, 1.5f, 5.0f}) {
        EditSessionState state;
        state.color.exposureEv = ev;
        const auto rendered = RenderEditSession(source, state);
        if (!rendered) return false;
        const float gain = std::pow(2.0f, ev);
        for (std::size_t offset = 0u; offset < source.srgbPixels.size(); offset += 4u) {
            const BYTE alphaByte = source.srgbPixels[offset + 3u];
            if (rendered->srgbPixels[offset + 3u] != alphaByte) return false;
            const float alpha = alphaByte / 255.0f;
            for (std::size_t channel = 0u; channel < 3u; ++channel) {
                BYTE expected = 0u;
                if (alphaByte != 0u) {
                    const float encoded = std::clamp((source.srgbPixels[offset + channel] / 255.0f) / alpha, 0.0f, 1.0f);
                    const float linear = encoded <= 0.04045f ? encoded / 12.92f :
                        std::pow((encoded + 0.055f) / 1.055f, 2.4f);
                    const float exposed = std::clamp(linear * gain, 0.0f, 1.0f);
                    const float result = exposed <= 0.0031308f ? exposed * 12.92f :
                        1.055f * std::pow(exposed, 1.0f / 2.4f) - 0.055f;
                    expected = static_cast<BYTE>(std::lround(std::clamp(result, 0.0f, 1.0f) * alpha * 255.0f));
                }
                if (std::abs(static_cast<int>(rendered->srgbPixels[offset + channel]) - expected) > 1) {
                    std::cerr << "Exposure byte/alpha domain mismatch: ev=" << ev << " offset=" << offset << '\n';
                    return false;
                }
            }
        }
    }
    return true;
}

static bool TestColorRenderSessionSemantics() {
    bool ok = true;
    const DecodedImage colorSource = MakeColorFixture();
    const auto baseline = RenderEditSession(colorSource, EditSessionState{});
    if (!baseline) {
        std::cerr << "Color RenderEditSession fixture did not render\n";
        return false;
    }

    // Every numeric color control must reach the production RenderEditSession
    // path, produce bounded premultiplied pixels, and preserve alpha.
    struct ParameterCase {
        const char* name;
        float value;
        std::function<void(ColorAdjustmentState&, float)> set;
    };
    const std::vector<ParameterCase> parameters = {
        {"exposure", 1.5f, [](auto& c, float v) { c.exposureEv = v; }},
        {"contrast", 60.0f, [](auto& c, float v) { c.contrast = v; }},
        {"highlights", 60.0f, [](auto& c, float v) { c.highlights = v; }},
        {"shadows", -60.0f, [](auto& c, float v) { c.shadows = v; }},
        {"temperature", 75.0f, [](auto& c, float v) { c.temperature = v; }},
        {"tint", -75.0f, [](auto& c, float v) { c.tint = v; }},
        {"vibrance", 60.0f, [](auto& c, float v) { c.vibrance = v; }},
        {"saturation", 60.0f, [](auto& c, float v) { c.saturation = v; }},
        {"hsl hue", 90.0f, [](auto& c, float v) { c.hslHueDegrees = v; }},
        {"hsl saturation", 60.0f, [](auto& c, float v) { c.hslSaturation = v; }},
        {"hsl lightness", 35.0f, [](auto& c, float v) { c.hslLightness = v; }},
        {"texture", 100.0f, [](auto& c, float v) { c.texture = v; }},
        {"clarity", 100.0f, [](auto& c, float v) { c.clarity = v; }},
        {"dehaze", 100.0f, [](auto& c, float v) { c.dehaze = v; }},
        {"vignette", 80.0f, [](auto& c, float v) { c.vignette = v; }},
        {"grain", 100.0f, [](auto& c, float v) { c.grain = v; }},
    };
    auto translucent = colorSource;
    for (std::size_t off = 0; off < translucent.srgbPixels.size(); off += 4u) {
        for (unsigned c = 0; c < 3u; ++c) translucent.srgbPixels[off + c] /= 2u;
        translucent.srgbPixels[off + 3u] = 128u;
    }
    std::fill(translucent.srgbPixels.begin(), translucent.srgbPixels.begin() + 4, 0u);
    for (const auto& parameter : parameters) {
        EditSessionState state;
        parameter.set(state.color, parameter.value);
        const auto rendered = RenderEditSession(colorSource, state);
        if (!rendered || !HasPixelChange(*baseline, *rendered) ||
            !PremultipliedAndAlphaStable(colorSource, *rendered)) {
            std::cerr << "Color parameter failed production render/bounds: "
                      << parameter.name << "\n";
            ok = false;
        }
        const float limit = std::string(parameter.name) == "exposure" ? 5.0f : 100.0f;
        for (float sign : {-1.0f, 1.0f}) {
            parameter.set(state.color, sign * limit);
            const auto atLimit = RenderEditSession(translucent, state);
            if (!atLimit || !PremultipliedAndAlphaStable(translucent, *atLimit)) {
                std::cerr << "Invalid translucent extreme: " << parameter.name << '\n'; ok = false;
            }
            if (std::string(parameter.name) == "hsl hue") continue;
            parameter.set(state.color, sign * 10000.0f);
            const auto pastLimit = RenderEditSession(translucent, state);
            if (!atLimit || !pastLimit || !SamePixels(*atLimit, *pastLimit)) {
                std::cerr << "Unclamped extreme: " << parameter.name << '\n'; ok = false;
            }
        }
    }

    const auto renderColor = [](const DecodedImage& source, float ColorAdjustmentState::* member, float value) {
        EditSessionState state;
        state.color.*member = value;
        return RenderEditSession(source, state);
    };
    const auto require = [&](bool passed, const char* name) {
        if (!passed) { ok = false; std::cerr << "Color direction failed: " << name << '\n'; }
    };

    // Exact-neutral exposure must not make the global pass perform an sRGB ->
    // linear -> sRGB round trip. Exact-neutral HSL must likewise bypass its
    // RGB/HSL conversion. The remaining contrast operation has a small CPU
    // reference here so this checks the byte-level difference, not only shape.
    DecodedImage directBypass = MakeUniformFixture(1u, 1u, 0u);
    directBypass.srgbPixels = {31u, 127u, 219u, 255u};
    EditSessionState contrastState;
    contrastState.color.contrast = 50.0f;
    const auto directContrast = RenderEditSession(directBypass, contrastState);
    require(directContrast &&
        directContrast->srgbPixels[0u] == ContrastOnlyByte(31u, 50.0f) &&
        directContrast->srgbPixels[1u] == ContrastOnlyByte(127u, 50.0f) &&
        directContrast->srgbPixels[2u] == ContrastOnlyByte(219u, 50.0f) &&
        directContrast->srgbPixels[3u] == 255u, "neutral exposure/HSL byte path");

    EditSessionState tinyAdjustment;
    tinyAdjustment.color.hslHueDegrees = 1.0e-7f;
    require(!tinyAdjustment.color.IsIdentity() &&
        RenderEditSession(directBypass, tinyAdjustment), "small non-zero HSL is not identity");

    // Spatial-only work takes the direct path while retaining the existing
    // transparent-PBGRA canonicalization and alpha contract.
    DecodedImage spatialAlpha = MakeUniformFixture(3u, 1u, 96u);
    spatialAlpha.srgbPixels[0u] = 220u;
    spatialAlpha.srgbPixels[1u] = 40u;
    spatialAlpha.srgbPixels[2u] = 10u;
    spatialAlpha.srgbPixels[3u] = 0u;
    EditSessionState spatialOnly;
    spatialOnly.color.texture = 100.0f;
    const auto spatialAlphaResult = RenderEditSession(spatialAlpha, spatialOnly);
    require(spatialAlphaResult && PremultipliedAndAlphaStable(spatialAlpha, *spatialAlphaResult) &&
        spatialAlphaResult->srgbPixels[0u] == 0u && spatialAlphaResult->srgbPixels[1u] == 0u &&
        spatialAlphaResult->srgbPixels[2u] == 0u && spatialAlphaResult->srgbPixels[3u] == 0u,
        "spatial-only transparent PBGRA");

    auto gray = MakeUniformFixture(2u, 1u, 64u);
    SetPbgraPixel(gray, 1u, 0u, 0.75f, 0.75f, 0.75f);
    for (const auto member : {&ColorAdjustmentState::exposureEv, &ColorAdjustmentState::highlights,
            &ColorAdjustmentState::shadows, &ColorAdjustmentState::hslLightness}) {
        const float value = member == &ColorAdjustmentState::exposureEv ? 1.0f : 50.0f;
        const auto up = renderColor(gray, member, value), down = renderColor(gray, member, -value);
        require(up && down && StraightLuma(*up, 0) > StraightLuma(gray, 0) &&
            StraightLuma(*down, 0) < StraightLuma(gray, 0), "tone sign");
        if (up && member == &ColorAdjustmentState::highlights)
            require(StraightLuma(*up, 1) - StraightLuma(gray, 1) >
                StraightLuma(*up, 0) - StraightLuma(gray, 0), "highlight selectivity");
        if (up && member == &ColorAdjustmentState::shadows)
            require(StraightLuma(*up, 0) - StraightLuma(gray, 0) >
                StraightLuma(*up, 1) - StraightLuma(gray, 1), "shadow selectivity");
    }
    const auto contrastUp = renderColor(gray, &ColorAdjustmentState::contrast, 50),
        contrastDown = renderColor(gray, &ColorAdjustmentState::contrast, -50);
    require(contrastUp && contrastDown && StraightLuma(*contrastUp, 0) < StraightLuma(gray, 0) &&
        StraightLuma(*contrastUp, 1) > StraightLuma(gray, 1) &&
        StraightLuma(*contrastDown, 0) > StraightLuma(gray, 0) &&
        StraightLuma(*contrastDown, 1) < StraightLuma(gray, 1), "contrast around midpoint");
    const auto warm = renderColor(gray, &ColorAdjustmentState::temperature, 100),
        cool = renderColor(gray, &ColorAdjustmentState::temperature, -100),
        magenta = renderColor(gray, &ColorAdjustmentState::tint, 100),
        green = renderColor(gray, &ColorAdjustmentState::tint, -100);
    require(warm && cool && StraightChannel(*warm, 0, 2) > StraightChannel(*warm, 0, 0) &&
        StraightChannel(*cool, 0, 2) < StraightChannel(*cool, 0, 0), "temperature red/blue");
    require(magenta && green && StraightChannel(*magenta, 0, 1) < StraightChannel(*magenta, 0, 2) &&
        StraightChannel(*green, 0, 1) > StraightChannel(*green, 0, 2), "tint green/magenta");
    auto red = MakeUniformFixture(1u, 1u, 0u);
    SetPbgraPixel(red, 0, 0, 0.7f, 0.3f, 0.3f);
    const auto chroma = [](const DecodedImage& image) {
        return std::max({image.srgbPixels[0], image.srgbPixels[1], image.srgbPixels[2]}) -
            std::min({image.srgbPixels[0], image.srgbPixels[1], image.srgbPixels[2]});
    };
    for (const auto member : {&ColorAdjustmentState::vibrance, &ColorAdjustmentState::saturation,
            &ColorAdjustmentState::hslSaturation}) {
        const auto up = renderColor(red, member, 50), down = renderColor(red, member, -50);
        require(up && down && chroma(*up) > chroma(red) && chroma(*down) < chroma(red), "chroma sign");
    }
    const auto rotatedHue = renderColor(red, &ColorAdjustmentState::hslHueDegrees, 120);
    require(rotatedHue && rotatedHue->srgbPixels[1] > rotatedHue->srgbPixels[2] &&
        rotatedHue->srgbPixels[1] > rotatedHue->srgbPixels[0], "hue red to green");

    // Negative vibrance is desaturation toward luma; it must not cross the
    // source hue or turn a B>G>R PBGRA sample into B<G<R.
    DecodedImage vibranceSource = MakeUniformFixture(1u, 1u, 0u);
    SetPbgraPixel(vibranceSource, 0u, 0u, 0.4f, 0.5f, 0.6f);
    EditSessionState negativeVibrance;
    negativeVibrance.color.vibrance = -100.0f;
    const auto desaturated = RenderEditSession(vibranceSource, negativeVibrance);
    if (!desaturated || !PremultipliedAndAlphaStable(vibranceSource, *desaturated)) {
        std::cerr << "Negative vibrance did not render a valid PBGRA sample\n";
        ok = false;
    } else {
        const int r = desaturated->srgbPixels[2u];
        const int g = desaturated->srgbPixels[1u];
        const int b = desaturated->srgbPixels[0u];
        if (!(r <= g && g <= b && b - r <= 52)) {
            std::cerr << "Negative vibrance reversed the B>G>R hue\n";
            ok = false;
        }
    }

    // Invert operates on straight color while retaining premultiplied alpha;
    // transparent RGB is canonicalized to zero rather than exposing garbage.
    DecodedImage invertSource = MakeUniformFixture(2u, 1u, 0u);
    SetPbgraPixel(invertSource, 0u, 0u, 0.4f, 0.5f, 0.6f, 128u);
    invertSource.srgbPixels[4u] = 220u;
    invertSource.srgbPixels[5u] = 40u;
    invertSource.srgbPixels[6u] = 10u;
    invertSource.srgbPixels[7u] = 0u;
    EditSessionState invertState;
    invertState.color.invert = true;
    const auto inverted = RenderEditSession(invertSource, invertState);
    const bool invertPbgraValid = inverted && PremultipliedAndAlphaStable(invertSource, *inverted) &&
        inverted->srgbPixels[0u] == PremultiplyByte(0.4f, 128u) &&
        inverted->srgbPixels[1u] == PremultiplyByte(0.5f, 128u) &&
        inverted->srgbPixels[2u] == PremultiplyByte(0.6f, 128u) &&
        inverted->srgbPixels[3u] == 128u && inverted->srgbPixels[4u] == 0u &&
        inverted->srgbPixels[5u] == 0u && inverted->srgbPixels[6u] == 0u &&
        inverted->srgbPixels[7u] == 0u;
    if (!invertPbgraValid) {
        std::cerr << "Invert did not preserve transparent PBGRA direction/range\n";
        ok = false;
    }

    // Texture and clarity are local operators with different support. A flat
    // gray field is invariant, while an impulse changes only nearby pixels.
    const auto uniform = MakeUniformFixture(9u, 9u, 160u);
    EditSessionState textureState;
    textureState.color.texture = 100.0f;
    EditSessionState clarityState;
    clarityState.color.clarity = 100.0f;
    const auto textureFlat = RenderEditSession(uniform, textureState);
    const auto clarityFlat = RenderEditSession(uniform, clarityState);
    if (!textureFlat || !clarityFlat || !SamePixels(uniform, *textureFlat) ||
        !SamePixels(uniform, *clarityFlat)) {
        std::cerr << "Texture/Clarity changed uniform gray\n";
        ok = false;
    }
    const auto impulse = MakeImpulseFixture();
    const auto impulseBase = RenderEditSession(impulse, EditSessionState{});
    const auto textureImpulse = RenderEditSession(impulse, textureState);
    const auto clarityImpulse = RenderEditSession(impulse, clarityState);
    const std::size_t farOffset = (0u * impulse.width + 0u) * 4u;
    const bool textureFarStable = textureImpulse && impulseBase &&
        textureImpulse->srgbPixels[farOffset] == impulseBase->srgbPixels[farOffset];
    const bool clarityFarStable = clarityImpulse && impulseBase &&
        clarityImpulse->srgbPixels[farOffset] == impulseBase->srgbPixels[farOffset];
    if (!impulseBase || !textureImpulse || !clarityImpulse || !textureFarStable ||
        !clarityFarStable || SamePixels(*textureImpulse, *clarityImpulse)) {
        std::cerr << "Texture/Clarity are not local or do not use distinct scales\n";
        ok = false;
    }
    for (const auto member : {&ColorAdjustmentState::texture, &ColorAdjustmentState::clarity}) {
        const auto up = renderColor(impulse, member, 100), down = renderColor(impulse, member, -100);
        require(up && down && StraightLuma(*up, 40) > StraightLuma(impulse, 40) &&
            StraightLuma(*down, 40) < StraightLuma(impulse, 40), "detail enhancement/smoothing");
    }
    // Verify Texture boosts real high-variance weave-like detail strongly without
    // guided-filter variance suppression or phase inversion on negative amounts.
    {
        DecodedImage weave;
        weave.width = weave.sourceWidth = 32u;
        weave.height = weave.sourceHeight = 32u;
        weave.srgbPixels.resize(32u * 32u * 4u);
        for (std::uint32_t y = 0u; y < 32u; ++y) {
            for (std::uint32_t x = 0u; x < 32u; ++x) {
                const bool bright = ((x + y) % 4u) < 2u;
                const float v = bright ? 0.45f : 0.25f;
                SetPbgraPixel(weave, x, y, v, v, v);
            }
        }
        const auto texUp = renderColor(weave, &ColorAdjustmentState::texture, 100.0f);
        const auto texDown = renderColor(weave, &ColorAdjustmentState::texture, -100.0f);
        require(texUp && texDown, "texture weave render");
        const std::size_t hiIdx = 16u * 32u + 16u;
        const std::size_t loIdx = 16u * 32u + 18u;
        const float baseSpan = StraightLuma(weave, hiIdx) - StraightLuma(weave, loIdx);
        const float upSpan = StraightLuma(*texUp, hiIdx) - StraightLuma(*texUp, loIdx);
        const float downSpan = StraightLuma(*texDown, hiIdx) - StraightLuma(*texDown, loIdx);
        require(baseSpan > 0.15f && upSpan > baseSpan * 1.8f && downSpan > 0.0f && downSpan < baseSpan * 0.6f,
            "texture weave boost and non-inverting smoothing");
    }
    EditSessionState cancelledEffects;
    cancelledEffects.color.texture = cancelledEffects.color.clarity = cancelledEffects.color.dehaze = 100;
    int cancellationChecks = 0;
    std::wstring cancellationError;
    EditSessionRenderResult cancelledExecution;
    require(!RenderEditSession(colorSource, cancelledEffects, {}, [&] { return ++cancellationChecks > 5; },
            &cancellationError, nullptr, &cancelledExecution) && cancellationChecks >= 6 &&
        cancellationError.empty() && cancelledExecution.restoreStatus == RestoreSdkRunStatus::Cancelled,
        "cancellation during direct spatial filtering");

    // Pixel-center coordinates keep a 1x1 vignette unchanged and make all
    // four samples of a 2x2 image geometrically symmetric.
    EditSessionState vignetteState;
    vignetteState.color.vignette = 100.0f;
    const auto oneByOne = MakeUniformFixture(1u, 1u, 128u);
    const auto vignetteOne = RenderEditSession(oneByOne, vignetteState);
    const auto twoByTwo = MakeUniformFixture(2u, 2u, 128u);
    const auto vignetteTwo = RenderEditSession(twoByTwo, vignetteState);
    bool vignetteSymmetric = vignetteOne && SamePixels(oneByOne, *vignetteOne) && vignetteTwo;
    if (vignetteSymmetric) {
        for (std::size_t offset = 4u; offset < vignetteTwo->srgbPixels.size(); offset += 4u) {
            vignetteSymmetric = vignetteSymmetric &&
                std::equal(vignetteTwo->srgbPixels.begin(), vignetteTwo->srgbPixels.begin() + 4,
                    vignetteTwo->srgbPixels.begin() + static_cast<std::ptrdiff_t>(offset));
        }
    }
    if (!vignetteSymmetric) {
        std::cerr << "Vignette failed pixel-center 1x1/2x2 symmetry\n";
        ok = false;
    }

    // Same input RGB in different neighbourhoods must receive different veil
    // estimates. Unlike a cross-product residual, this cannot pass merely
    // because a global affine transform rounds its output bytes differently.
    auto spatialFog = MakeUniformFixture(15u, 7u, 210u);
    SetPbgraPixel(spatialFog, 3, 3, 0.65f, 0.65f, 0.65f);
    SetPbgraPixel(spatialFog, 11, 3, 0.65f, 0.65f, 0.65f);
    SetPbgraPixel(spatialFog, 2, 3, 0.15f, 0.15f, 0.15f);
    const auto spatialResult = renderColor(spatialFog, &ColorAdjustmentState::dehaze, 100);
    require(spatialResult && std::abs(StraightLuma(*spatialResult, 3u * 15u + 3u) -
        StraightLuma(*spatialResult, 3u * 15u + 11u)) > 0.01f, "dehaze neighbourhood response");
    const auto fog = MakeFogFixture();
    EditSessionState dehazeState;
    dehazeState.color.dehaze = 100.0f;
    const auto dehazed = RenderEditSession(fog, dehazeState);
    const auto hazed = renderColor(fog, &ColorAdjustmentState::dehaze, -100);
    require(dehazed && hazed && StraightLuma(*dehazed, 4u * 9u + 7u) <
        StraightLuma(fog, 4u * 9u + 7u) && StraightLuma(*hazed, 4u * 9u + 7u) >
        StraightLuma(fog, 4u * 9u + 7u), "dehaze removes/adds veil");

    // Grain is sampled in normalized source space, so aligned proxy/native
    // pixels (including odd dimensions) receive the same deterministic noise.
    DecodedImage proxy = MakeUniformFixture(9u, 9u, 128u);
    proxy.sourceWidth = proxy.sourceHeight = 27u;
    proxy.maximumDecodedEdge = 9u;
    proxy.displayProxy = true;
    DecodedImage native = MakeUniformFixture(27u, 27u, 128u);
    EditSessionState grainState;
    grainState.color.grain = 100.0f;
    // The new 25-point default is the exact legacy field scale; other values
    // change particle diameter while preserving proxy/native image alignment.
    bool grainStable = true;
    for (const float size : {0.0f, 25.0f, 50.0f, 100.0f}) {
        EditSessionState sizeState = grainState;
        sizeState.color.grainSize = size;
        const auto grainProxy = RenderEditSession(proxy, sizeState);
        const auto grainNative = RenderEditSession(native, sizeState);
        grainStable = grainStable && grainProxy && grainNative;
        for (const auto& point : std::vector<std::pair<std::uint32_t, std::uint32_t>>{{2u, 2u}, {4u, 4u}}) {
            if (!grainStable) break;
            const auto [px, py] = point;
            const std::uint32_t nx = px * 3u + 1u;
            const std::uint32_t ny = py * 3u + 1u;
            const std::size_t proxyOffset =
                (static_cast<std::size_t>(py) * proxy.width + px) * 4u;
            const std::size_t nativeOffset =
                (static_cast<std::size_t>(ny) * native.width + nx) * 4u;
            grainStable = std::equal(
                grainProxy->srgbPixels.begin() + static_cast<std::ptrdiff_t>(proxyOffset),
                grainProxy->srgbPixels.begin() + static_cast<std::ptrdiff_t>(proxyOffset + 4u),
                grainNative->srgbPixels.begin() + static_cast<std::ptrdiff_t>(nativeOffset));
        }
    }
    if (!grainStable) {
        std::cerr << "Grain changed at aligned proxy/native coordinates\n";
        ok = false;
    }

    const auto grainDefaultSize = RenderEditSession(colorSource, grainState);
    EditSessionState explicitLegacyGrain = grainState;
    explicitLegacyGrain.color.grainSize = 25.0f;
    const auto grainExplicitLegacySize = RenderEditSession(colorSource, explicitLegacyGrain);
    EditSessionState fineGrain = grainState;
    fineGrain.color.grainSize = 0.0f;
    EditSessionState coarseGrain = grainState;
    coarseGrain.color.grainSize = 100.0f;
    const auto fineGrainResult = RenderEditSession(colorSource, fineGrain);
    const auto coarseGrainResult = RenderEditSession(colorSource, coarseGrain);
    if (!grainDefaultSize || !grainExplicitLegacySize ||
        !SamePixels(*grainDefaultSize, *grainExplicitLegacySize) ||
        !fineGrainResult || !coarseGrainResult ||
        SamePixels(*fineGrainResult, *coarseGrainResult)) {
        std::cerr << "Grain size default compatibility or particle scaling failed\n";
        ok = false;
    }

    // Size remains semantic Session state even at zero amount, but cannot add
    // pixels by itself. Copies used as render/save snapshots retain the size.
    EditSessionState sizeOnly;
    sizeOnly.color.grainSize = 100.0f;
    const EditSessionState sizeSnapshot = sizeOnly;
    const auto sizeOnlyResult = RenderEditSession(colorSource, sizeSnapshot);
    if (!sizeSnapshot.color.IsIdentity() || !sizeOnlyResult ||
        !SamePixels(colorSource, *sizeOnlyResult)) {
        std::cerr << "Grain size without grain amount changed rendered pixels\n";
        ok = false;
    }
    EditSessionState capturedGrainSnapshot = grainState;
    capturedGrainSnapshot.color.grainSize = 100.0f;
    const EditSessionState immutableGrainSnapshot = capturedGrainSnapshot;
    capturedGrainSnapshot.color.grainSize = 0.0f;
    const auto immutableSnapshotResult = RenderEditSession(colorSource, immutableGrainSnapshot);
    if (!immutableSnapshotResult || !coarseGrainResult ||
        !SamePixels(*immutableSnapshotResult, *coarseGrainResult)) {
        std::cerr << "Grain size was not carried by the immutable render snapshot\n";
        ok = false;
    }
    EditSessionState defaultGrainState;
    if (HistoryEquivalent(sizeOnly, defaultGrainState) ||
        PersistentEquivalent(sizeOnly, defaultGrainState)) {
        std::cerr << "Grain size was omitted from Session semantic equality\n";
        ok = false;
    }
    DocumentSession grainSizeSession;
    grainSizeSession.Begin(colorSource.width, colorSource.height);
    grainSizeSession.MarkSaved();
    grainSizeSession.MutableState().color.grainSize = 75.0f;
    if (!grainSizeSession.Checkpoint(L"颗粒大小") || !grainSizeSession.HasUnsavedChanges() ||
        !grainSizeSession.Undo() || grainSizeSession.HasUnsavedChanges() ||
        grainSizeSession.State().color.grainSize != 25.0f || !grainSizeSession.Redo() ||
        !grainSizeSession.HasUnsavedChanges() || grainSizeSession.State().color.grainSize != 75.0f) {
        std::cerr << "Grain size did not round-trip through DocumentSession history\n";
        ok = false;
    }

    // RenderEditSession consumes Working/sRGB pixels, never a display-only
    // prepared copy. It also preserves source/progressive provenance and
    // labels an optional display copy as unprepared Working/sRGB data.
    DecodedImage displayOnly;
    displayOnly.width = displayOnly.height = 1u;
    displayOnly.displayPixels = {1u, 2u, 3u, 255u};
    displayOnly.displayColor = {ColorState::DisplayPrepared, ColorEncoding::DisplayEncoded,
        {ColorProfileKind::Monitor, "monitor"}};
    EditSessionState displayOnlyEdit;
    displayOnlyEdit.color.exposureEv = 1.0f;
    if (RenderEditSession(displayOnly, displayOnlyEdit)) {
        std::cerr << "DisplayPrepared-only input was accepted as editable sRGB\n";
        ok = false;
    }
    DecodedImage provenance = MakeColorFixture(3u, 3u);
    provenance.sourceCmyk = true;
    provenance.firstFrameOnly = true;
    provenance.progressiveDraft = true;
    EditSessionState provenanceEdit;
    provenanceEdit.color.exposureEv = 0.25f;
    EditSessionRenderOptions displayOptions;
    displayOptions.produceDisplayPixels = true;
    const auto provenanceResult = RenderEditSession(provenance, provenanceEdit, displayOptions);
    if (!provenanceResult || !provenanceResult->sourceCmyk ||
        !provenanceResult->firstFrameOnly || !provenanceResult->progressiveDraft ||
        provenanceResult->displayPixels != provenanceResult->srgbPixels ||
        provenanceResult->displayColor.state != ColorState::Working ||
        provenanceResult->displayColor.encoding != ColorEncoding::SRGB) {
        std::cerr << "RenderEditSession lost source/progressive provenance or Working display label\n";
        ok = false;
    }
    provenanceEdit.crop.enabled = true;
    provenanceEdit.crop.right = 0.75f;
    AnnotationObject provenanceAnnotation;
    provenanceAnnotation.effect = RedactEffectKind::SolidWhite;
    provenanceAnnotation.tool = RedactToolKind::Rectangle;
    provenanceAnnotation.points = {{0.1f, 0.1f}, {0.6f, 0.6f}};
    provenanceEdit.annotation.Add(provenanceAnnotation);
    const auto provenanceRecipe = RenderEditSession(provenance, provenanceEdit);
    require(provenanceRecipe && provenanceRecipe->sourceCmyk && provenanceRecipe->firstFrameOnly &&
        provenanceRecipe->progressiveDraft, "crop and annotation retain source provenance");

    // Reset is a semantic edit and must round-trip through the same history
    // entry as the 16 numeric controls and invert, including dirty state.
    EditSession history;
    history.Begin(9u, 9u);
    history.State().color = ColorAdjustmentState{
        1.0f, 20.0f, 30.0f, -30.0f, 25.0f, -25.0f, 40.0f, 35.0f,
        90.0f, 30.0f, 20.0f, 40.0f, 55.0f, 45.0f, 60.0f, 70.0f, true};
    const EditSessionState edited = history.State();
    const bool editedCheckpoint = history.Checkpoint(L"all color controls");
    history.State().color.Reset();
    const bool resetCheckpoint = history.Checkpoint(L"reset color controls");
    if (!editedCheckpoint || !resetCheckpoint || !history.State().color.IsIdentity() ||
        history.HasUnsavedChanges() || !history.Undo() ||
        !PersistentEquivalent(history.State(), edited) || !history.HasUnsavedChanges() ||
        !history.Redo() || !history.State().color.IsIdentity() ||
        history.HasUnsavedChanges()) {
        std::cerr << "Color Reset/Undo/Redo did not restore semantic state\n";
        ok = false;
    }

    if (ok) std::cout << "PASS production color RenderEditSession semantics\n";
    return ok;
}

static bool TestChromaSessionReplay() {
    DecodedImage source;
    source.width = source.sourceWidth = 64u;
    source.height = source.sourceHeight = 48u;
    source.srgbPixels.resize(64u * 48u * 4u);
    for (unsigned y = 0; y < 48u; ++y) {
        for (unsigned x = 0; x < 64u; ++x) {
            const auto offset = (y * 64u + x) * 4u;
            source.srgbPixels[offset] = static_cast<unsigned char>(y * 3u);
            source.srgbPixels[offset + 1u] = static_cast<unsigned char>(255u - x * 3u);
            source.srgbPixels[offset + 2u] = static_cast<unsigned char>(x * 4u);
            source.srgbPixels[offset + 3u] = 255u;
        }
    }
    EditSessionState before;
    before.color.exposureEv = 0.2f;
    before.crop.enabled = true;
    before.crop.left = 0.125f;
    before.crop.right = 0.875f;
    before.crop.top = 0.125f;
    before.crop.bottom = 0.875f;
    before.crop.flipHorizontal = true;
    AnnotationObject annotation;
    annotation.tool = RedactToolKind::Rectangle;
    annotation.effect = RedactEffectKind::SolidWhite;
    annotation.points = {{0.35f, 0.3f}, {0.5f, 0.45f}};
    before.annotation.Add(annotation);
    auto input = RenderEditSession(source, before);
    if (!input) { std::cerr << "Chroma replay failure at check 29\n"; return false; }
    EditOperation operation;
    operation.kind = EditOperationKind::ChromaKey;
    operation.chromaSample = SampleChromaColor(*input, 0u, 0u);
    operation.chromaMode = ChromaKeySelectionMode::Global;
    operation.tolerance = 35;
    operation.seedU = operation.seedV = 0.0f;
    ChromaKeyOptions options;
    options.tolerance = operation.tolerance;
    options.hasSeed = true;
    auto expected = ApplyChromaKey(*input, operation.chromaSample, operation.chromaMode, options);
    EditSessionState keyed;
    keyed.renderBaseState = std::make_shared<const EditSessionState>(before);
    keyed.mask.AppendChromaOperation(operation);
    auto rendered = RenderEditSession(source, keyed);
    if (!expected || !rendered || expected->width != rendered->width ||
        expected->height != rendered->height || expected->srgbPixels != rendered->srgbPixels) { std::cerr << "Chroma replay failure at check 45\n"; return false; }

    // Alpha-only reconstruction loses edge RGB. This fixture must expose that
    // failure, rather than merely asserting that semantic payload is present.
    EditSessionState alphaOnly;
    auto& alpha = alphaOnly.mask.MutableAlpha(expected->width, expected->height);
    for (std::size_t i = 0; i < alpha.size(); ++i) alpha[i] = expected->srgbPixels[i * 4u + 3u];
    const auto alphaRendered = RenderEditSession(*input, alphaOnly);
    if (!alphaRendered || alphaRendered->srgbPixels == expected->srgbPixels) { std::cerr << "Chroma replay failure at check 53\n"; return false; }

    auto& additionalAlpha = keyed.mask.MutableAlpha(expected->width, expected->height);
    std::fill(additionalAlpha.begin(), additionalAlpha.end(), 255u);
    additionalAlpha.back() = 0u;
    auto manuallyMasked = RenderEditSession(source, keyed);
    if (!manuallyMasked || manuallyMasked->srgbPixels.back() != 0u) { std::cerr << "Chroma replay failure at check 59\n"; return false; }
    if (!std::equal(expected->srgbPixels.begin(), expected->srgbPixels.end() - 4,
                    manuallyMasked->srgbPixels.begin())) { std::cerr << "Chroma replay failure at check 61\n"; return false; }
    keyed.mask.alpha.reset();

    // Contiguous Add/Subtract shares the original group baseline, just as the
    // previous production recipe path did. Compare pixels, not helper tokens.
    operation.chromaCombineMode = ChromaKeyCombineMode::Subtract;
    keyed.mask.AppendChromaOperation(operation);
    EditRecipe legacy;
    legacy.operations = keyed.mask.chromaOperations;
    expected = ApplyEditRecipe(*input, legacy);
    rendered = RenderEditSession(source, keyed);
    if (!expected || !rendered || expected->srgbPixels != rendered->srgbPixels) { std::cerr << "Chroma replay failure at check 72\n"; return false; }

    DocumentSession session;
    session.Begin(source.width, source.height);
    session.State() = before;
    session.Checkpoint(L"crop and annotation");
    session.MarkSaved();
    session.State() = keyed;
    session.Checkpoint(L"chroma");
    if (!session.Undo() || !PersistentEquivalent(session.State(), before)) { std::cerr << "Chroma replay failure at check 81\n"; return false; }
    if (!session.Redo() || !PersistentEquivalent(session.State(), keyed)) { std::cerr << "Chroma replay failure at check 82\n"; return false; }
    ClearSessionMasks(session.State());
    if (!PersistentEquivalent(session.State(), before) || session.HasUnsavedChanges()) { std::cerr << "Chroma replay failure at check 84\n"; return false; }
    EditSessionState workspaceInput = before;
    workspaceInput.crop = {};
    workspaceInput.annotation = {};
    EditSessionState workspaceKeyed;
    workspaceKeyed.renderBaseState = std::make_shared<const EditSessionState>(workspaceInput);
    workspaceKeyed.crop = before.crop;
    workspaceKeyed.annotation = before.annotation;
    workspaceKeyed.mask.AppendChromaOperation(operation);
    ClearSessionMasks(workspaceKeyed);
    if (!PersistentEquivalent(workspaceKeyed, before)) {
        std::cerr << "Chroma clear changed saved workspace crop/annotation state\n";
        return false;
    }
    std::cout << "PASS Chroma RGB/crop/annotation replay, manual mask, Add/Subtract and saved Undo/Redo\n";
    return true;
}
static bool TestParallelColourMatchesSerialAndCancels() {
    auto source = MakeColorFixture(1024u, 513u);
    // Exercise all alpha rows, including zero and premultiplied partial alpha.
    for (std::size_t i = 0u; i < source.srgbPixels.size(); i += 4u) {
        const auto alpha = static_cast<std::uint8_t>((i / 4u) % 256u);
        for (std::size_t c = 0u; c < 3u; ++c) source.srgbPixels[i+c] =
            static_cast<std::uint8_t>(source.srgbPixels[i+c] * alpha / 255u);
        source.srgbPixels[i+3u] = alpha;
    }
    EditSessionState state;
    state.color.exposureEv = 0.75f;
    state.color.contrast = 13.0f;
    state.color.hslHueDegrees = 23.0f;
    state.color.vibrance = 18.0f;
    state.color.grain = 11.0f;
    state.color.vignette = -8.0f;
    state.color.invert = true;
    EditSessionRenderOptions options;
    options.produceDisplayPixels = false;
    const auto parallel = RenderEditSession(source, state, options);
    // The production pool's nested-work fallback executes the same kernels
    // serially, so this also checks the no-starvation path and exact bytes.
    const auto serial = GlobalThreadPool().Submit([&] { return RenderEditSession(source, state, options); }).get();
    if (!parallel || !serial || parallel->srgbPixels != serial->srgbPixels) return false;
    for (std::size_t i = 3u; i < source.srgbPixels.size(); i += 4u)
        if (parallel->srgbPixels[i] != source.srgbPixels[i]) return false;
    std::atomic<unsigned> checks{0u};
    std::wstring error;
    EditSessionRenderResult execution;
    const auto cancelled = RenderEditSession(source, state, options,
        [&] { return ++checks >= 25u; }, &error, nullptr, &execution);
    if (cancelled || checks < 25u || !error.empty() ||
        execution.restoreStatus != RestoreSdkRunStatus::Cancelled) return false;
    // A new request may cancel as early as the first colour-stage check.
    state.color = {};
    state.color.vibrance = 25.0f;
    checks = 0u;
    const auto earlyCancel = RenderEditSession(source, state, options,
        [&] { ++checks; return true; }, &error, nullptr, &execution);
    return !earlyCancel && checks > 0u && error.empty() &&
        execution.restoreStatus == RestoreSdkRunStatus::Cancelled;
}

static bool TestWholeImageQuarterTurn() {
    const auto source = MakeColorFixture(8u, 6u);
    EditSession session;
    session.Begin(source.width, source.height);
    for (int turn = 1; turn <= 4; ++turn) {
        session.State().crop.RotateQuarterTurn(true);
        if (!session.Checkpoint(L"quarter turn")) return false;
        const auto state = static_cast<const EditSession&>(session).State();
        EditSessionRenderOptions cropTool;
        cropTool.applyCropTransform = false;
        const auto output = RenderEditSession(source, state, cropTool);
        EditRecipe expectedRecipe;
        EditOperation rotation;
        rotation.kind = EditOperationKind::Rotate90;
        rotation.quarterTurns = turn;
        expectedRecipe.Append(rotation);
        const auto expected = ApplyEditRecipe(source, expectedRecipe);
        if (!output || !expected || output->width != expected->width || output->height != expected->height ||
            output->srgbPixels != expected->srgbPixels ||
            (output->outputWidth ? output->outputWidth : output->width) != expected->width ||
            (output->outputHeight ? output->outputHeight : output->height) != expected->height) return false;
        const auto mapped = MapRenderedPointToOriginal(0.2f, 0.3f, state.crop);
        const auto back = MapOriginalPointToRendered(mapped.u, mapped.v, state.crop);
        if (std::fabs(back.u - 0.2f) > 1e-5f || std::fabs(back.v - 0.3f) > 1e-5f) return false;
    }
    if (session.HasUnsavedChanges() || !session.Undo() || session.State().crop.quarterTurns != 3 ||
        !session.Redo() || session.HasUnsavedChanges()) return false;
    EditSessionState state;
    state.crop.enabled = true;
    state.crop.left = 0.125f; state.crop.right = 0.875f;
    state.crop.bottom = 0.5f;
    state.crop.flipHorizontal = true;
    const auto cropped = RenderEditSession(source, state);
    state.crop.RotateQuarterTurn(true);
    const auto rotated = RenderEditSession(source, state);
    EditRecipe recipe;
    EditOperation rotation; rotation.kind = EditOperationKind::Rotate90; rotation.quarterTurns = 1;
    recipe.Append(rotation);
    const auto expected = cropped ? ApplyEditRecipe(*cropped, recipe) : nullptr;
    if (!rotated || !expected || rotated->width != expected->width || rotated->height != expected->height ||
        rotated->srgbPixels != expected->srgbPixels) return false;
    state.crop.RotateQuarterTurn(false);
    const auto restored = RenderEditSession(source, state);
    return restored && cropped && restored->srgbPixels == cropped->srgbPixels &&
        !RenderEditSession(source, state, {}, [] { return true; });
}

static bool TestAnnotationRasterSweep() {
    using namespace annotation_raster;
    using P = RedactPoint;
    const std::vector<P> rect{{.29f,.29f},{.71f,.71f}};
    if (!SweepHit(Shape::Rectangle,rect,std::vector<P>{{.2f,.2f}},11,11,0,.01f)) return false;
    if (SweepHit(Shape::Rectangle,rect,std::vector<P>{{.1f,.2f}},11,11,0,.5f)) return false;
    const std::vector<P> poly{{.1f,.1f},{.9f,.1f},{.9f,.3f},{.3f,.3f},{.3f,.9f},{.1f,.9f}};
    if (SweepHit(Shape::Lasso,poly,std::vector<P>{{.6f,.6f},{.8f,.8f}},101,101,0,1)) return false;
    // Verify the clipped visitor against the un-clipped renderer spans and a
    // separate brute-force segment distance oracle, including narrow masks.
    for (auto shape:{Shape::Rectangle,Shape::Lasso,Shape::Brush}) {
        for (unsigned w:{1u,11u,37u}) for (unsigned h:{1u,17u,28u}) {
            const auto& object=shape==Shape::Rectangle?rect:poly;
            for (float br:{0.f,.03f,.19f}) {
                std::vector<bool> mask(static_cast<std::size_t>(w)*h);
                VisitRows(shape,object,w,h,br,ImageClip(w,h),[&](int y,int l,int r) {
                    for (int x=l;x<=r;++x) mask[static_cast<std::size_t>(y)*w+x]=true;
                    return false;
                });
                for (int n=0;n<45;++n) {
                    const std::vector<P> path{{(n%11)/10.f,((n*3)%11)/10.f},
                        {((n*7+1)%11)/10.f,((n*9+2)%11)/10.f}};
                    const auto a=ToPixel(path[0],w,h),b=ToPixel(path[1],w,h);
                    for (float er:{0.f,.5f,1.5f,4.f}) {
                        bool expected=false;
                        for (unsigned y=0;y<h;++y) for (unsigned x=0;x<w;++x)
                            if (mask[static_cast<std::size_t>(y)*w+x]&&DistanceSquared(x,y,a,b)<=static_cast<double>(er)*er) expected=true;
                        if (SweepHit(shape,object,path,w,h,br,er)!=expected) return false;
                    }
                }
            }
        }
    }
    // A 100k-pixel stroke outside a narrow query must not enumerate its
    // full stamp sequence; the near endpoint must still be reachable.
    const std::vector<P> longStroke{{0,.1f},{1,.1f},{1,.9f}};
    if (!SweepHit(Shape::Brush,longStroke,std::vector<P>{{.95f,.1f}},100001,1001,0,1) ||
        SweepHit(Shape::Brush,longStroke,std::vector<P>{{.5f,.5f}},100001,1001,0,1)) return false;

    // The usual-size clipped raster remains pixel-exact after widening the
    // sample indices: a 0.5px stroke covers every integer center in the row.
    const EraseFrame frame{0,0,1,1};
    EraseStroke<P> ordinaryHole{};
    ordinaryHole.radiusU=.5f/100.0f;
    ordinaryHole.radiusV=.5f;
    ordinaryHole.points={{0,0},{1,0}};
    const auto ordinaryFull=ErasedRows(frame,std::vector<EraseStroke<P>>{ordinaryHole},
        101u,1u,ImageClip(101u,1u));
    const auto ordinaryClip=ErasedRows(frame,std::vector<EraseStroke<P>>{ordinaryHole},
        101u,1u,{49,0,51,0});
    if (ordinaryFull.size()!=1u || ordinaryFull[0].size()!=1u ||
        ordinaryFull[0][0]!=std::pair<int,int>{0,100} || ordinaryClip.size()!=1u ||
        ordinaryClip[0].size()!=1u || ordinaryClip[0][0]!=std::pair<int,int>{49,51}) return false;

    // This accepted geometry range needs >INT_MAX half-pixel samples overall,
    // while the clipped query should still enumerate only the nearby indices.
    constexpr std::uint32_t hugeWidth=1'100'000'000u;
    constexpr int middle=550'000'000;
    EraseStroke<P> hugeHole{};
    hugeHole.radiusU=.5f/static_cast<float>(hugeWidth-1u);
    hugeHole.radiusV=.5f;
    hugeHole.points={{0,0},{1,0}};
    const auto hugeClip=ErasedRows(frame,std::vector<EraseStroke<P>>{hugeHole},
        hugeWidth,1u,{middle-2,0,middle+2,0});
    return hugeClip.size()==1u && std::any_of(hugeClip[0].begin(),hugeClip[0].end(),[](const auto& span) {
        return span.first<=middle && span.second>=middle;
    });
}

static bool TestCanvasTransformCommitBoundary() {
    EditSession session;
    session.Begin(100,50);
    const auto& read=static_cast<const EditSession&>(session);
    const auto initialDraft=session.BeginCanvasTransformDraft();
    if (!initialDraft) return false;
    auto base=std::make_shared<EditSessionState>();
    auto oldest=std::make_shared<EditSessionState>();
    oldest->crop.resizeEnabled=true;oldest->crop.resizeWidthPx=60;oldest->crop.resizeHeightPx=30;
    base->renderBaseState=oldest;
    base->crop.enabled=true;base->crop.right=.5f;
    base->crop.expandEnabled=true;base->crop.expandLeftPx=10;
    session.State().renderBaseState=base;
    if (!session.Checkpoint(L"historical output")) return false;
    const auto input=ResolveRenderGroupInputDimensions({100,50},read.State());
    if (input.width!=40||input.height!=30) return false;
    const auto version=session.StateVersion(),node=session.CurrentHistoryNodeId();
    const auto count=session.History().size();
    const auto captured=session.BeginCanvasTransformDraft();
    if (!captured || captured->InputDimensions().width!=40 ||
        captured->InputDimensions().height!=30) return false;
    auto draft=read.State().crop;
    const auto commit=[&](const CropTransformState& crop, const wchar_t* label) {
        auto proposal=*captured;
        proposal.crop=crop;
        return session.CommitCanvasTransformDraft(proposal,label);
    };
    draft.resizeEnabled=true;draft.resizeWidthPx=20000;draft.resizeHeightPx=20000;
    if (commit(draft,L"invalid") ||
        session.StateVersion()!=version||session.CurrentHistoryNodeId()!=node||
        session.History().size()!=count||read.State().crop.HasResize()) return false;
    draft.resizeWidthPx=100;draft.resizeHeightPx=50;
    draft.expandEnabled=true;draft.expandLeftPx=20000;draft.expandTopPx=20000;
    if (commit(draft,L"invalid combined") ||
        session.StateVersion()!=version||session.History().size()!=count) return false;
    draft.expandEnabled=false;draft.expandLeftPx=0;draft.expandTopPx=0;
    const auto reject=[&](const CropTransformState& invalid) {
        return !commit(invalid,L"invalid") &&
            session.StateVersion()==version && session.CurrentHistoryNodeId()==node &&
            session.History().size()==count && CropStateEqual(read.State().crop,CropTransformState{});
    };
    auto invalid=draft;
    invalid.outputDpi=2401u;
    if (!reject(invalid)) return false;
    invalid=draft;invalid.resizeWidthPx=0u;
    if (!reject(invalid)) return false;
    invalid=draft;invalid.resizeFitMode=static_cast<CanvasResizeFitMode>(255);
    if (!reject(invalid)) return false;
    invalid=draft;invalid.expandEnabled=true;
    invalid.expandLeftPx=(std::numeric_limits<std::uint32_t>::max)();
    invalid.expandRightPx=1u;
    if (!reject(invalid)) return false;
    invalid=draft;invalid.resizeWidthPx=65501u;invalid.resizeHeightPx=1u;
    if (!reject(invalid)) return false;
    invalid=draft;invalid.enabled=true;
    invalid.left=std::numeric_limits<float>::quiet_NaN();
    if (!reject(invalid)) return false;
    invalid=draft;invalid.enabled=true;invalid.left=.75f;invalid.right=.25f;
    if (!reject(invalid)) return false;
    invalid=draft;invalid.enabled=true;invalid.scale=10000.0;
    if (!reject(invalid)) return false;
    invalid=draft;invalid.scale=std::numeric_limits<double>::infinity();
    if (!reject(invalid)) return false;
    const auto proposal=ProjectCanvasResizeDraft(input,read.State().crop,100,50,
        CanvasResizeFitMode::Cover,false,0xffffffu,2400u);
    if (!proposal || session.StateVersion()!=version || session.History().size()!=count) return false;
    // All three pure projections use the same validation and preserve the
    // committed fields outside their own stage.
    const auto cropped=ProjectCanvasCropDraft(input,*proposal,.1f,.2f,.9f,.8f,0.f,1.0);
    if (!cropped||!cropped->HasResize()||cropped->outputDpi!=2400u||
        ProjectCanvasCropDraft(input,*proposal,.9f,0.f,.1f,1.f,0.f,1.0)) return false;
    const auto expanded=ProjectCanvasExpandDraft(input,*cropped,3,4,5,6,false,0xffffffu);
    if (!expanded||!expanded->HasResize()||!expanded->enabled||expanded->outputDpi!=2400u||
        expanded->expandLeftPx!=3u||expanded->expandBottomPx!=6u) return false;
    auto badInherited=*proposal;badInherited.outputDpi=2401u;
    if (ProjectCanvasExpandDraft(input,badInherited,1,1,1,1,false,0u)||
        ProjectCanvasResizeDraft(input,read.State().crop,40,30,
            static_cast<CanvasResizeFitMode>(255),false,0u,0u)) return false;
    auto stale=*initialDraft;stale.crop=draft;
    // Discarding the value proposals must not change the Session.
    if (session.CommitCanvasTransformDraft(stale,L"stale") ||
        session.StateVersion()!=version||session.History().size()!=count) return false;
    if (!commit(draft,L"confirmed") ||
        session.StateVersion()!=version+1u || session.History().size()!=count+1||
        read.State().crop.resizeWidthPx!=100) return false;
    const auto confirmedVersion=session.StateVersion();
    const auto duplicate=session.BeginCanvasTransformDraft();
    if (!duplicate || session.CommitCanvasTransformDraft(*duplicate,L"duplicate") ||
        commit(draft,L"duplicate old token") ||
        session.StateVersion()!=confirmedVersion||session.History().size()!=count+1) return false;
    if (!session.Undo()||read.State().crop.HasResize()||!session.Redo()||
        read.State().crop.resizeWidthPx!=100) return false;
    // Reproduce a live, uncheckpointed edit whose reversal equals the last
    // history node. A false return must not write the candidate or advance version.
    auto& pending=session.MutableState().crop;
    const auto pendingDraft=session.BeginCanvasTransformDraft();
    if (!pendingDraft) return false;
    pending.resizeWidthPx=120;
    const auto pendingVersion=session.StateVersion();
    const auto pendingNode=session.CurrentHistoryNodeId();
    auto reversal=*pendingDraft;reversal.crop=draft;
    if (session.BeginCanvasTransformDraft() ||
        session.CommitCanvasTransformDraft(reversal,L"pending") ||
        session.StateVersion()!=pendingVersion||session.CurrentHistoryNodeId()!=pendingNode||
        session.History().size()!=count+1||read.State().crop.resizeWidthPx!=120) return false;
    return true;
}

static bool TestClearAppliedCropPreservesTransforms() {
    EditSession session;
    session.Begin(100,80);
    const auto& read=static_cast<const EditSession&>(session);
    auto draft=session.BeginCanvasTransformDraft();
    if (!draft) return false;
    draft->crop.enabled=true; draft->crop.left=.1f; draft->crop.right=.9f;
    draft->crop.rotationDegrees=2.0f; draft->crop.quarterTurns=1;
    draft->crop.flipHorizontal=true; draft->crop.flipVertical=true;
    draft->crop.resizeEnabled=true; draft->crop.resizeWidthPx=80; draft->crop.resizeHeightPx=60;
    draft->crop.expandEnabled=true; draft->crop.expandLeftPx=4; draft->crop.outputDpi=300;
    const auto before=draft->crop;
    if (!session.CommitCanvasTransformDraft(*draft,L"crop + transforms")) return false;
    auto clear=session.BeginCanvasTransformDraft();
    if (!clear) return false;
    clear->crop.ClearSelection();
    const auto expected=clear->crop;
    if (expected.enabled || expected.quarterTurns!=1 || !expected.flipHorizontal || !expected.flipVertical ||
        !expected.HasResize() || !expected.HasExpand() || expected.outputDpi!=300) return false;
    const auto count=session.History().size();
    if (!session.CommitCanvasTransformDraft(*clear,L"clear selection") || session.History().size()!=count+1 ||
        !CropStateEqual(read.State().crop,expected)) return false;
    return session.Undo() && CropStateEqual(read.State().crop,before) &&
        session.Redo() && CropStateEqual(read.State().crop,expected);
}

static bool TestCanvasDraftLifetime() {
    EditSession session;
    if (session.BeginCanvasTransformDraft()) return false;
    session.Begin(100,50);
    auto old=session.BeginCanvasTransformDraft();
    if (!old || !session.IsCanvasTransformDraftCurrent(*old)) return false;
    old->crop.resizeEnabled=true;
    old->crop.resizeWidthPx=80;old->crop.resizeHeightPx=40;
    const auto snapshot=session.CaptureSnapshot();
    const auto unchanged=[&](const EditSession& owner) {
        return owner.StateVersion()==snapshot.stateVersion &&
            owner.History().size()==1u && owner.State().crop.IsIdentity();
    };
    EditSession other;other.Begin(100,50);
    if (other.IsCanvasTransformDraftCurrent(*old) || other.CommitCanvasTransformDraft(*old,L"other document")||!unchanged(other)) return false;
    session.Reset();
    if (session.CommitCanvasTransformDraft(*old,L"inactive")||session.BeginCanvasTransformDraft()) return false;
    session.Begin(100,50);
    if (session.IsCanvasTransformDraftCurrent(*old) || session.CommitCanvasTransformDraft(*old,L"new document")||!unchanged(session)) return false;
    auto restored=session.BeginCanvasTransformDraft();
    if (!restored) return false;
    restored->crop=old->crop;
    if (!session.RestoreSnapshot(snapshot)||
        session.IsCanvasTransformDraftCurrent(*restored) ||
        session.CommitCanvasTransformDraft(*restored,L"old snapshot draft")||!unchanged(session)) return false;
    auto fresh=session.BeginCanvasTransformDraft();
    if (!fresh) return false;
    fresh->crop=old->crop;
    if (!session.IsCanvasTransformDraftCurrent(*fresh) ||
        !session.CommitCanvasTransformDraft(*fresh,L"fresh")||session.History().size()!=2u||
        session.IsCanvasTransformDraftCurrent(*fresh) ||
        !session.Undo()||session.CommitCanvasTransformDraft(*fresh,L"undo stale")||
        !session.CanRedo()||!session.Redo()) return false;
    return static_cast<const EditSession&>(session).State().crop.resizeWidthPx==80u;
}

// Render an immutable draft, then publish through the same owner used by the
// ViewerApp. Compare real output pixels and prove that preview/discard does
// not alter the committed history, version or dirty state.
static bool TestCanvasDraftRenderIsolation() {
    const auto source = MakeUniformFixture(100u, 50u, 96u);
    EditSession session;
    session.Begin(100u, 50u);
    const auto& read = static_cast<const EditSession&>(session);
    const auto version = session.StateVersion();
    auto draft = session.BeginCanvasTransformDraft();
    if (!draft) return false;
    const auto resize = ProjectCanvasResizeDraft(draft->InputDimensions(), draft->crop,
        80u, 40u, CanvasResizeFitMode::Contain, false, 0u, 300u);
    if (!resize) return false;
    const auto expand = ProjectCanvasExpandDraft(draft->InputDimensions(), *resize,
        5u, 3u, 7u, 9u, false, 0u);
    if (!expand) return false;
    draft->crop = *expand;
    auto previewState = read.State();
    previewState.crop = draft->crop;
    const auto preview = RenderEditSession(source, previewState);
    if (!preview || preview->width != 92u || preview->height != 52u ||
        preview->outputWidth != 92u || preview->outputHeight != 52u ||
        session.StateVersion() != version || session.History().size() != 1u ||
        session.HasUnsavedChanges() || !read.State().crop.IsIdentity()) return false;
    auto discarded = draft;
    discarded.reset();
    if (session.StateVersion() != version || session.HasUnsavedChanges()) return false;
    if (!session.CommitCanvasTransformDraft(*draft, L"confirm") ||
        session.StateVersion() != version + 1u || session.History().size() != 2u ||
        !session.HasUnsavedChanges()) return false;
    const auto committed = RenderEditSession(source, read.State());
    if (!committed || committed->srgbPixels != preview->srgbPixels ||
        committed->outputWidth != preview->outputWidth || committed->outputHeight != preview->outputHeight ||
        read.State().crop.outputDpi != 300u) return false;
    if (!session.Undo() || !read.State().crop.IsIdentity() || session.HasUnsavedChanges() ||
        !session.Redo() || !CropStateEqual(read.State().crop, draft->crop)) return false;
    return true;
}

// A full-sized source still needs a bounded draft output when the user
// requests a large resize or canvas. Confirmed/export replay stays exact.
static bool TestBoundedCanvasDraftPreview() {
    const auto source = MakeUniformFixture(32u, 16u, 96u);
    EditSession session;
    session.Begin(32u, 16u);
    const auto& read = static_cast<const EditSession&>(session);
    const auto version = session.StateVersion();
    auto state = read.State();
    auto resize = ProjectCanvasResizeDraft({32u,16u}, state.crop,
        6000u, 3000u, CanvasResizeFitMode::Contain, false, 0u, 96u);
    if (!resize) return false;
    state.crop = *resize;
    EditSessionRenderOptions options;
    options.boundedCanvasDraftPreview = true;
    auto image = RenderEditSession(source, state, options);
    if (!image || image->width != 2560u || image->height != 1280u ||
        image->outputWidth != 6000u || image->outputHeight != 3000u || !image->displayProxy) return false;
    auto expand = ProjectCanvasExpandDraft({32u,16u}, read.State().crop,
        2984u, 1492u, 2984u, 1492u, false, 0u);
    if (!expand) return false;
    state.crop = *expand;
    image = RenderEditSession(source, state, options);
    if (!image || image->width > 4097u || image->height > 4097u ||
        image->outputWidth != 6000u || image->outputHeight != 3000u || !image->displayProxy) return false;
    resize = ProjectCanvasResizeDraft({32u,16u}, read.State().crop,
        3000u, 24u, CanvasResizeFitMode::Contain, false, 0u, 96u);
    if (!resize) return false;
    state.crop = *resize;
    image = RenderEditSession(source, state);
    if (!image || image->width != 3000u || image->height != 24u || image->displayProxy) return false;
    return session.StateVersion() == version && session.History().size() == 1u &&
        !session.HasUnsavedChanges() && read.State().crop.IsIdentity();
}

// Repeated orientation previews use a discardable snapshot. Check actual pixels
// and prove that cancel/confirm preserves the settled state and history boundary.
static bool TestCropOrientationDraftIsolation() {
    auto source = MakeUniformFixture(24u, 16u, 0u);
    for (std::uint32_t y = 0; y < source.height; ++y) {
        for (std::uint32_t x = 0; x < source.width; ++x) {
            const auto offset = (static_cast<std::size_t>(y) * source.width + x) * 4u;
            source.srgbPixels[offset] = static_cast<std::uint8_t>(x * 7u);
            source.srgbPixels[offset + 1u] = static_cast<std::uint8_t>(y * 11u);
        }
    }
    EditSession session;
    session.Begin(source.width, source.height);
    const auto& read = static_cast<const EditSession&>(session);
    const auto version = session.StateVersion();
    auto draft = session.BeginCanvasTransformDraft();
    if (!draft) return false;
    EditSessionRenderOptions options{};
    options.applyCropTransform = false;
    options.produceDisplayPixels = false;
    for (unsigned i = 0; i < 64u; ++i) {
        const bool h = (i & 1u) != 0u, v = (i & 2u) != 0u;
        draft->crop.flipHorizontal = h;
        draft->crop.flipVertical = v;
        auto snapshot = read.State();
        snapshot.crop = draft->crop;
        const auto preview = RenderEditSession(source, snapshot, options);
        if (!preview || preview->width != source.width || preview->height != source.height ||
            session.StateVersion() != version || session.History().size() != 1u ||
            session.HasUnsavedChanges() || !read.State().crop.IsIdentity()) return false;
        for (std::uint32_t y = 0; y < source.height; ++y) {
            for (std::uint32_t x = 0; x < source.width; ++x) {
                const auto sx = h ? source.width - 1u - x : x;
                const auto sy = v ? source.height - 1u - y : y;
                const auto dst = (static_cast<std::size_t>(y) * source.width + x) * 4u;
                const auto src = (static_cast<std::size_t>(sy) * source.width + sx) * 4u;
                for (unsigned channel = 0; channel < 4u; ++channel)
                    if (preview->srgbPixels[dst + channel] != source.srgbPixels[src + channel]) return false;
            }
        }
    }
    draft.reset();
    if (session.HasUnsavedChanges() || session.StateVersion() != version) return false;
    draft = session.BeginCanvasTransformDraft();
    if (!draft) return false;
    draft->crop.flipHorizontal = true;
    auto proposal = ProjectCanvasCropDraft(draft->InputDimensions(), draft->crop,
        .25f, .25f, .75f, .75f, 0.0f, 1.0);
    if (!proposal) return false;
    draft->crop = *proposal;
    auto snapshot = read.State();
    snapshot.crop = *proposal;
    const auto expected = RenderEditSession(source, snapshot);
    if (!expected || !session.CommitCanvasTransformDraft(*draft, L"crop and flip") ||
        session.StateVersion() != version + 1u || session.History().size() != 2u ||
        session.CommitCanvasTransformDraft(*draft, L"duplicate")) return false;
    const auto actual = RenderEditSession(source, read.State());
    if (!actual || actual->srgbPixels != expected->srgbPixels || actual->width != 12u || actual->height != 8u) return false;
    auto reset = session.BeginCanvasTransformDraft();
    if (!reset) return false;
    reset->crop.flipHorizontal = false;
    reset.reset();
    if (!read.State().crop.flipHorizontal || session.History().size() != 2u) return false;
    return session.Undo() && read.State().crop.IsIdentity() && !session.HasUnsavedChanges() &&
        session.Redo() && CropStateEqual(read.State().crop, *proposal);
}

static bool TestLegacyRedactBrushRaster() {
    const auto source=MakeUniformFixture(360,180,96);
    // Compare the actual legacy recipe renderer against the old integer
    // disk and sampling oracle, not the new visitor's own spans.
    const std::vector<std::vector<RedactPoint>> strokes{
        {{.2f,.2f}},{{.2f,.2f},{.8f,.63f}},
        {{0.f,0.f}},{{1.f,1.f}},{{-0.1f,.5f},{.4f,.5f},{1.1f,1.f}},
        {{.5f,.5f},{.5f,.5f},{.51f,.49f}}
    };
    for (float normalized:{.025f,.0001f,.25f}) {
        for (const auto& stroke:strokes) {
            EditOperation op{};
            op.kind=EditOperationKind::Redact;
            op.redactTool=RedactToolKind::Brush;
            op.redactEffect=RedactEffectKind::SolidBlack;
            op.redactBrushRadius=normalized;
            op.redactPoints=stroke;
            EditRecipe recipe;recipe.Append(op);
            auto rendered=ApplyEditRecipe(source,recipe);
            if (!rendered||rendered->srgbPixels.size()!=source.srgbPixels.size()) return false;
            std::vector<bool> mask(static_cast<std::size_t>(source.width)*source.height);
            const float radiusF=std::clamp(normalized,.002f,.25f)*180.f;
            const int radius=(std::max)(2,static_cast<int>(std::lround(radiusF)));
            const auto stamp=[&](float x,float y) {
                const int cx=static_cast<int>(std::lround(x)),cy=static_cast<int>(std::lround(y));
                for (int dy=-radius;dy<=radius;++dy) {
                    const int span=static_cast<int>(std::floor(std::sqrt(static_cast<float>(radius*radius-dy*dy))));
                    for (int dx=-span;dx<=span;++dx) {
                        const int px=cx+dx,py=cy+dy;
                        if (px>=0 && py>=0 && px<static_cast<int>(source.width) && py<static_cast<int>(source.height))
                            mask[static_cast<std::size_t>(py)*source.width+static_cast<std::size_t>(px)]=true;
                    }
                }
            };
            const auto toX=[](float u){return 359.f*std::clamp(u,0.f,1.f);};
            const auto toY=[](float v){return 179.f*std::clamp(v,0.f,1.f);};
            float ax=toX(stroke.front().u),ay=toY(stroke.front().v);
            stamp(ax,ay);
            for (std::size_t j=1;j<stroke.size();++j) {
                const float x=toX(stroke[j].u),y=toY(stroke[j].v);
                const float dx=x-ax,dy=y-ay;
                const int steps=(std::max)(1,static_cast<int>(std::ceil(std::sqrt(dx*dx+dy*dy)/(std::max)(1.f,radiusF*.45f))));
                for (int i=1;i<=steps;++i) {
                    const float t=static_cast<float>(i)/steps;
                    stamp(ax+dx*t,ay+dy*t);
                }
                ax=x;ay=y;
            }
            for (std::size_t i=0;i<mask.size();++i) {
                const auto offset=i*4;
                if (rendered->srgbPixels[offset]!=(mask[i]?0u:96u) ||
                    rendered->srgbPixels[offset+3]!=255u) return false;
            }
        }
    }
    // At radius 4097, the original float sqrt rounds sqrt(r*r-1)
    // to 4097. The fractional Annotation path must keep its double result.
    // Exercise the real row visitor without allocating a 268M-pixel fixture.
    constexpr std::uint32_t edge=16388u;
    constexpr int centre=8194, radius=4097, row=centre+1;
    const std::vector<RedactPoint> point{{.5f,.5f}};
    using namespace annotation_raster;
    for (bool legacy:{false,true}) {
        const int span=legacy?radius:radius-1;
        const auto check=[&](Clip clip) {
            bool matched=false;
            Brush(point,edge,edge,.25f,clip,[&](int y,int l,int rr) {
                if (y!=row) return false;
                matched=l==centre-span && rr==centre+span;
                return true;
            },legacy);
            return matched;
        };
        if (!check(ImageClip(edge,edge)) || !check({0,row,static_cast<int>(edge)-1,row})) return false;
    }
    return true;
}

static bool TestAnnotationProjection() {
    using namespace annotation_projection;
    const auto verify=[](const Mapping& m,double u,double v) {
        if (!m.valid||!m.IsVisibleSource(u,v)) return false;
        const auto p=m.Project(u,v);
        const auto q=m.Unproject(p.x,p.y);
        return q&&std::fabs(q->x-u)<1e-5&&std::fabs(q->y-v)<1e-5;
    };
    CropTransformState crop;
    auto m=Build({1000,500},{1000,500},true,crop);
    if (!verify(m,.2,.8)) return false;
    crop.expandEnabled=true;crop.expandLeftPx=1000;
    m=Build({1000,500},{1000,500},true,crop);
    if (!verify(m,.5,.5)||std::fabs(m.Project(.5,.5).x-.75)>1e-5||m.Unproject(.25,.5)) return false;
    const auto h0=m.UnprojectResizePointer(.25,.5),h1=m.UnprojectResizePointer(.35,.5);
    if (!h0||!h1||h0->x>=0||std::fabs(h1->x-h0->x-200.0/999.0)>1e-8) return false;
    if (m.UnprojectResizePointer(std::numeric_limits<double>::infinity(),.5)) return false;
    crop={};crop.resizeEnabled=true;crop.resizeWidthPx=1000;crop.resizeHeightPx=1000;
    crop.resizeFitMode=CanvasResizeFitMode::Contain;
    m=Build({1000,500},{1000,500},true,crop);
    if (!verify(m,.2,.8)||m.Unproject(.5,.1)||m.Unproject(.5,.9)) return false;
    const auto topHandle=m.UnprojectResizePointer(.5,.1);
    const auto bottomHandle=m.UnprojectResizePointer(.5,.9);
    if (!topHandle||!bottomHandle||topHandle->y>=0||bottomHandle->y<=1) return false;
    crop.resizeFitMode=CanvasResizeFitMode::Cover;
    m=Build({1000,500},{1000,500},true,crop);
    if (!verify(m,.5,.5)||m.IsVisibleSource(.05,.5)) return false;
    for (int turn=0;turn<4;++turn) {
        crop={};crop.enabled=true;crop.left=.2f;crop.top=.25f;crop.right=.8f;crop.bottom=.75f;
        crop.quarterTurns=turn;crop.rotationDegrees=27;crop.flipHorizontal=true;crop.flipVertical=turn%2;
        m=Build({1000,500},{1000,500},true,crop);
        if (!verify(m,.5,.5)||!verify(m,.51,.48)) return false;
        const auto axes=m.CircleAxes(10,{1000,500});
        if (std::fabs(axes.first.y)<1e-6||std::fabs(axes.second.x)<1e-6) return false;
    }
    // A rounded proxy is not the aspect-fit authority. Matching logical
    // ratios fill the target even when the proxy is 3:2 instead of 2:1.
    auto roundedProxy=MakeUniformFixture(3,2,120);
    roundedProxy.sourceWidth=100;roundedProxy.sourceHeight=50;roundedProxy.displayProxy=true;
    for (auto fit:{CanvasResizeFitMode::Contain,CanvasResizeFitMode::Cover}) {
        crop={};crop.resizeEnabled=true;crop.resizeWidthPx=40;crop.resizeHeightPx=20;crop.resizeFitMode=fit;
        m=Build({3,2},{100,50},false,crop);
        const auto rendered=RenderCropTransformPreview(roundedProxy,crop);
        if (!rendered||!m.valid||rendered->width!=40||rendered->height!=20||
            !m.Unproject(.01,.01)||!m.Unproject(.99,.99)||!verify(m,.2,.8)) return false;
        for (std::size_t i=3;i<rendered->srgbPixels.size();i+=4)
            if (rendered->srgbPixels[i]!=255u) return false;
        // With genuinely different logical ratios, compare the geometry to
        // every alpha pixel of the rendered transparent contain canvas.
        crop.resizeWidthPx=40;crop.resizeHeightPx=40;
        m=Build({3,2},{100,50},false,crop);
        const auto square=RenderCropTransformPreview(roundedProxy,crop);
        if (!square||!m.valid||!verify(m,.5,.5)) return false;
        if (fit==CanvasResizeFitMode::Contain) {
            for (unsigned y=0;y<40;++y) for (unsigned x=0;x<40;++x) {
                const bool visible=m.Unproject((x+.5)/40,(y+.5)/40).has_value();
                if (visible!=(square->srgbPixels[(y*40+x)*4+3]!=0)) return false;
            }
        } else {
            // Logical cover maps to two of the three proxy columns. Odd
            // remainder is removed from the trailing edge, as in rendering.
            if (!m.IsVisibleSource(0,.5)||m.IsVisibleSource(1,.5)) return false;
            if (std::fabs(m.Project(0,.5).x-.25)>1e-5) return false;
        }
    }
    // A full-resolution historical output can differ from the disk dimensions.
    // The next resize must not be silently capped to the 2560px proxy edge.
    const auto original=MakeUniformFixture(100,50,120);
    EditSessionState history{};
    auto base=std::make_shared<EditSessionState>();
    base->crop.resizeEnabled=true;base->crop.resizeWidthPx=40;base->crop.resizeHeightPx=20;
    history.renderBaseState=base;
    history.crop.resizeEnabled=true;history.crop.resizeWidthPx=2600;history.crop.resizeHeightPx=2;
    history.crop.resizeFitMode=CanvasResizeFitMode::Contain;
    Extent frame{100,50},logical{100,50};bool proxy=false;
    if (!ReplayGroupInput(*history.renderBaseState,frame,logical,proxy)||
        frame.w!=40||frame.h!=20||!IsFullResolution(frame,logical,proxy)) return false;
    m=Build(frame,logical,IsFullResolution(frame,logical,proxy),history.crop);
    const auto historyRender=RenderEditSession(original,history);
    if (!historyRender||!m.valid||m.output.w!=2600||m.output.h!=2||
        historyRender->width!=m.output.w||historyRender->height!=m.output.h||!verify(m,.5,.5)) return false;
    // Multi-group replay: resize and crop/expand the earlier groups, then
    // compare live-group projection with actual pixels for both fit modes.
    auto first=std::make_shared<EditSessionState>();
    first->crop.resizeEnabled=true;first->crop.resizeWidthPx=60;first->crop.resizeHeightPx=30;
    auto second=std::make_shared<EditSessionState>();
    second->renderBaseState=first;
    second->crop.enabled=true;second->crop.right=.5f;
    second->crop.expandEnabled=true;second->crop.expandLeftPx=10;
    history.renderBaseState=second;
    for (auto fit:{CanvasResizeFitMode::Contain,CanvasResizeFitMode::Cover}) {
        frame={100,50};logical={100,50};proxy=false;
        if (!ReplayGroupInput(*second,frame,logical,proxy)||frame.w!=40||frame.h!=30||
            logical.w!=40||logical.h!=30||proxy) return false;
        const auto group=ResolveRenderGroupInputDimensions({100,50},history);
        if (group.width!=logical.w||group.height!=logical.h) return false;
        history.crop={};history.crop.resizeEnabled=true;
        history.crop.resizeWidthPx=70;history.crop.resizeHeightPx=70;history.crop.resizeFitMode=fit;
        history.crop.expandEnabled=true;history.crop.expandLeftPx=3;history.crop.expandTopPx=5;
        m=Build(frame,logical,true,history.crop);
        const auto rendered=RenderEditSession(original,history);
        if (!rendered||!m.valid||rendered->width!=73u||rendered->height!=75u||
            rendered->width!=m.output.w||rendered->height!=m.output.h||!verify(m,.5,.5)||
            m.Unproject(1.0/73.0,1.0/75.0)) return false;
        if (fit==CanvasResizeFitMode::Contain&&m.Unproject(35.0/73.0,6.0/75.0)) return false;
        if (fit==CanvasResizeFitMode::Cover&&m.IsVisibleSource(0,.5)) return false;
    }
    // Compare actual renderer dimensions for the full and proxy branches.
    for (bool full:{false,true}) {
        auto source=MakeUniformFixture(120,80,120);
        if (!full) {source.sourceWidth=600;source.sourceHeight=400;source.displayProxy=true;}
        for (auto fit:{CanvasResizeFitMode::Contain,CanvasResizeFitMode::Cover}) {
            crop={};crop.quarterTurns=1;crop.enabled=true;crop.left=.15f;crop.top=.1f;
            crop.right=.85f;crop.bottom=.9f;crop.rotationDegrees=8;crop.flipHorizontal=true;
            crop.resizeEnabled=true;crop.resizeWidthPx=170;crop.resizeHeightPx=95;crop.resizeFitMode=fit;
            crop.expandEnabled=true;crop.expandLeftPx=21;crop.expandTopPx=13;crop.expandBottomPx=9;
            m=Build({source.width,source.height},{source.sourceWidth,source.sourceHeight},full,crop);
            auto rendered=RenderCropTransformPreview(source,crop);
            if (!rendered||!m.valid||rendered->width!=m.output.w||rendered->height!=m.output.h||
                rendered->outputWidth!=m.logical.w||rendered->outputHeight!=m.logical.h||!verify(m,.5,.5)) return false;
        }
    }
    return true;
}

int main(){
    if (!TestAnnotationProjection()) { std::cerr << "annotation projection FAILED\n"; return 1; }
    if (!TestAnnotationRasterSweep()) { std::cerr << "annotation raster sweep FAILED\n"; return 1; }
    if (!TestLegacyRedactBrushRaster()) { std::cerr << "legacy Redact brush raster FAILED\n"; return 1; }
    if (!TestCanvasTransformCommitBoundary()) { std::cerr << "canvas transform commit boundary FAILED\n"; return 1; }
    if (!TestClearAppliedCropPreservesTransforms()) { std::cerr << "clear applied crop FAILED\n"; return 1; }
    if (!TestCanvasDraftLifetime()) { std::cerr << "canvas draft lifetime FAILED\n"; return 1; }
    if (!TestCanvasDraftRenderIsolation()) { std::cerr << "canvas draft render isolation FAILED\n"; return 1; }
    if (!TestBoundedCanvasDraftPreview()) { std::cerr << "bounded canvas draft preview FAILED\n"; return 1; }
    if (!TestCropOrientationDraftIsolation()) { std::cerr << "crop orientation draft isolation FAILED\n"; return 1; }
    if (!TestParallelColourMatchesSerialAndCancels()) {
        std::cerr << "parallel colour regression FAILED\n"; return 1;
    }
    bool ok=TestColorRenderSessionSemantics();
    ok &= TestWholeImageQuarterTurn();
    ok &= TestExposureByteAlphaDomain();
    ok &= TestChromaSessionReplay(); EditSession s; s.Begin(4000,3000);
    ok &= s.CurrentHistoryNodeId() == 1u && s.StateVersion() >= 1u;
    auto h=s.History(); ok &= h.size()==1 && h[0].label==L"原始状态" && h[0].historyNodeId == 1u && s.CurrentHistoryIndex()==0 && !s.CanUndo();
    const auto v0 = s.StateVersion();
    s.State().color.exposureEv=0.5f; ok &= s.Checkpoint(L"曝光 +0.50");
    ok &= s.CurrentHistoryNodeId() == 2u && s.StateVersion() > v0;
    s.State().crop.enabled=true; s.State().crop.left=.1f; s.State().crop.right=.9f; ok &= s.Checkpoint(L"裁剪");
    ok &= s.CurrentHistoryNodeId() == 3u;
    s.State().annotation.revision=1; ok &= s.Checkpoint(L"打码");
    ok &= s.CurrentHistoryNodeId() == 4u;
    h=s.History(); ok &= h.size()==4 && s.CurrentHistoryIndex()==3 && h[1].label==L"曝光 +0.50" && h[1].historyNodeId == 2u && h[3].label==L"打码" && h[3].historyNodeId == 4u;
    const auto vBeforeJump = s.StateVersion();
    ok &= s.JumpToHistory(1); ok &= s.CurrentHistoryIndex()==1 && s.CurrentHistoryNodeId() == 2u && s.StateVersion() > vBeforeJump && s.State().color.exposureEv==0.5f && !s.State().crop.enabled && s.CanRedo();
    ok &= s.Redo(); ok &= s.CurrentHistoryIndex()==2 && s.CurrentHistoryNodeId() == 3u && s.State().crop.enabled;
    ok &= s.Undo(); ok &= s.CurrentHistoryIndex()==1 && s.CurrentHistoryNodeId() == 2u;
    // New edit from old node must discard redo branch.
    s.State().color.contrast=20.0f; ok &= s.Checkpoint(L"对比度 +20");
    h=s.History(); ok &= h.size()==3 && s.CurrentHistoryIndex()==2 && !s.CanRedo() && h.back().label==L"对比度 +20" && h.back().historyNodeId == 5u;
    // Modal tools retain a stable node ID rather than a numeric index. The
    // old crop node (3) was discarded by the branch rewrite, while node 2
    // remains addressable regardless of its current numeric position.
    ok &= s.JumpToHistoryNode(2u) && s.CurrentHistoryNodeId()==2u &&
        s.CurrentHistoryIndex()==1u && s.State().color.exposureEv==0.5f;
    ok &= !s.JumpToHistoryNode(3u) && s.CurrentHistoryNodeId()==2u;
    ok &= s.JumpToHistoryNode(5u) && s.CurrentHistoryNodeId()==5u &&
        s.State().color.contrast==20.0f;
    // Repeated identical checkpoint should not create garbage.
    ok &= !s.Checkpoint(L"重复"); ok &= s.History().size()==3;

    // Mask content identity verification:
    MaskState m1;
    m1.MutableAlpha(32, 32);
    ok &= m1.ContentId() != 0u;
    MaskState m2 = m1;
    ok &= MaskStateEqual(m1, m2);
    m2.MutableAlpha(32, 32);
    ok &= m2.ContentId() != m1.ContentId();
    ok &= !MaskStateEqual(m1, m2);
    m2.Reset();
    ok &= m2.ContentId() == 0u;

    // Restore diagnostics are SDK provenance, not replay inputs. They cannot
    // create undo entries or make a saved recipe dirty.
    EditSession restore; restore.Begin(64,64);
    auto& autoState=restore.State().autoOptimize;
    autoState.enabled=true;
    autoState.planValid=true;
    autoState.plan.restoreEngineActive=true;
    ok &= restore.Checkpoint(L"Restore baseline");
    restore.MarkSaved();
    const auto expectDiagnosticOnly=[&](const wchar_t* label, auto mutate){
        const auto before=restore.History().size();
        mutate(restore.State().autoOptimize.plan);
        const bool changed=restore.Checkpoint(label);
        ok &= !changed && restore.History().size()==before && !restore.HasUnsavedChanges();
    };
    expectDiagnosticOnly(L"scene active", [](AutoOptimizePlan& p){ p.sceneActive=!p.sceneActive; });
    expectDiagnosticOnly(L"scene coverage", [](AutoOptimizePlan& p){ p.sceneCoverage+=0.25f; });
    expectDiagnosticOnly(L"scene strength", [](AutoOptimizePlan& p){ p.sceneStrength+=0.25f; });
    expectDiagnosticOnly(L"linear gains active", [](AutoOptimizePlan& p){ p.linearGainsActive=!p.linearGainsActive; });
    expectDiagnosticOnly(L"linear gain", [](AutoOptimizePlan& p){ p.linearGains[0]+=0.125f; });
    expectDiagnosticOnly(L"chroma nr active", [](AutoOptimizePlan& p){ p.chromaNrActive=!p.chromaNrActive; });
    expectDiagnosticOnly(L"chroma nr strength", [](AutoOptimizePlan& p){ p.chromaNrStrength+=0.125f; });
    expectDiagnosticOnly(L"chroma noise p90", [](AutoOptimizePlan& p){ p.chromaNoiseP90+=0.125f; });
    expectDiagnosticOnly(L"guide luma noise p90", [](AutoOptimizePlan& p){ p.guideLumaNoiseP90+=0.125f; });
    expectDiagnosticOnly(L"guide dark fraction", [](AutoOptimizePlan& p){ p.guideDarkFraction+=0.125f; });
    {
        const auto before = restore.History().size();
        restore.State().autoOptimize.restoreDiagnostics.backend = "cuda";
        restore.State().autoOptimize.restoreDiagnostics.totalMs = 42.0;
        ok &= !restore.Checkpoint(L"Restore backend diagnostics") &&
            restore.History().size() == before && !restore.HasUnsavedChanges();
    }
    const auto expectIntentChange=[&](const wchar_t* label, auto mutate){
        const auto before=restore.History().size();
        mutate(restore.State().autoOptimize);
        const bool changed=restore.Checkpoint(label);
        ok &= changed && restore.History().size()==before+1u && restore.HasUnsavedChanges();
        restore.MarkSaved();
    };
    expectIntentChange(L"correction strength", [](AutoOptimizeState& s){ s.strength-=0.10f; });
    expectIntentChange(L"saturation strength", [](AutoOptimizeState& s){ s.colorStrength-=0.10f; });
    expectIntentChange(L"denoise strength", [](AutoOptimizeState& s){ s.luminanceStrength-=0.10f; });

    restore.State().autoOptimize.restoreArtifact = RestoreArtifactRef{17u, 11u, 7u, 1u, 1u, 99u};
    ok &= restore.Checkpoint(L"Restore artifact A");
    restore.MarkSaved();
    restore.State().autoOptimize.restoreArtifact = RestoreArtifactRef{18u, 11u, 7u, 1u, 1u, 100u};
    ok &= restore.Checkpoint(L"Restore artifact B") && restore.HasUnsavedChanges();

    // The legacy path does use its plan as renderer input, so its plan changes
    // must still create history and persistence changes.
    EditSession legacy; legacy.Begin(64,64);
    auto& legacyState=legacy.State().autoOptimize;
    legacyState.enabled=true; legacyState.planValid=true;
    ok &= legacy.Checkpoint(L"legacy baseline");
    legacy.MarkSaved();
    legacy.State().autoOptimize.plan.blackPoint=0.10f;
    ok &= legacy.Checkpoint(L"legacy black point") && legacy.HasUnsavedChanges();

    // Render identity is a separate seam: diagnostics do not invalidate a
    // Restore render, while user strengths, source revision, and legacy
    // renderer inputs do.
    AutoOptimizeState renderState;
    renderState.enabled = true;
    renderState.planValid = true;
    renderState.strength = 1.0f;
    renderState.luminanceStrength = 1.0f;
    renderState.colorStrength = 1.0f;
    renderState.plan.restoreEngineActive = true;
    renderState.plan.mode = "restore_sdk_1_1";
    const auto restoreRenderKey = BuildAutoOptimizeRenderKey(renderState, 7u);
    renderState.plan.sceneCoverage = 0.75f;
    ok &= BuildAutoOptimizeRenderKey(renderState, 7u) == restoreRenderKey;
    renderState.colorStrength = 0.90f;
    ok &= BuildAutoOptimizeRenderKey(renderState, 7u) != restoreRenderKey;
    renderState.colorStrength = 1.0f;
    ok &= BuildAutoOptimizeRenderKey(renderState, 8u) != restoreRenderKey;
    renderState.plan.restoreEngineActive = false;
    renderState.plan.blackPoint = 0.10f;
    const auto legacyRenderKey = BuildAutoOptimizeRenderKey(renderState, 7u);
    renderState.plan.blackPoint = 0.20f;
    ok &= BuildAutoOptimizeRenderKey(renderState, 7u) != legacyRenderKey;

    RestoreArtifactCache artifactCache;
    const auto artifactKey = RestoreArtifactCache::MakeKey(11u, 7u, 1u, 0.5f, 0.8f, 0.9f);
    auto artifactLum = std::make_shared<DecodedImage>();
    auto artifactColor = std::make_shared<DecodedImage>();
    const auto artifactRef = artifactCache.Store(artifactKey, artifactLum, artifactColor);
    ok &= artifactRef.Valid() && artifactCache.Size() == 1u;
    const auto equivalentArtifactKey = RestoreArtifactCache::MakeKey(11u, 7u, 1u, 0.50004f, 0.80004f, 0.90004f);
    const auto artifactHit = artifactCache.Find(equivalentArtifactKey);
    ok &= artifactHit && artifactHit->ref == artifactRef && artifactHit->luminance != artifactLum;

    // Runtime ids are not semantic identity. Different ids with the same
    // source/revision/engine/color-contract/signature must remain history- and
    // render-equivalent even when the runtime ids differ.
    const RestoreArtifactRef semanticA{17u, 11u, 7u, 1u, 1u, 99u};
    const RestoreArtifactRef semanticB{18u, 11u, 7u, 1u, 1u, 99u};
    const RestoreArtifactRef semanticSourceChange{18u, 12u, 7u, 1u, 1u, 99u};
    const RestoreArtifactRef semanticSignatureChange{18u, 11u, 7u, 1u, 1u, 100u};
    const RestoreArtifactRef semanticEngineChange{18u, 11u, 7u, 2u, 1u, 99u};
    const RestoreArtifactRef semanticColorContractChange{18u, 11u, 7u, 1u, 2u, 99u};
    ok &= RestoreArtifactSemanticEqual(semanticA, semanticB);
    ok &= !RestoreArtifactSemanticEqual(semanticA, semanticSourceChange);
    ok &= !RestoreArtifactSemanticEqual(semanticA, semanticSignatureChange);
    ok &= !RestoreArtifactSemanticEqual(semanticA, semanticEngineChange);
    ok &= !RestoreArtifactSemanticEqual(semanticA, semanticColorContractChange);
    ok &= !RestoreArtifactSemanticEqual(semanticA, RestoreArtifactRef{});
    ok &= RestoreArtifactSemanticEqual(RestoreArtifactRef{}, RestoreArtifactRef{});
    EditSessionState semanticStateA{};
    EditSessionState semanticStateB{};
    semanticStateA.autoOptimize.enabled = semanticStateB.autoOptimize.enabled = true;
    semanticStateA.autoOptimize.planValid = semanticStateB.autoOptimize.planValid = true;
    semanticStateA.autoOptimize.plan.restoreEngineActive = semanticStateB.autoOptimize.plan.restoreEngineActive = true;
    semanticStateA.autoOptimize.restoreArtifact = semanticA;
    semanticStateB.autoOptimize.restoreArtifact = semanticB;
    ok &= HistoryEquivalent(semanticStateA, semanticStateB);
    ok &= PersistentEquivalent(semanticStateA, semanticStateB);
    semanticStateB.autoOptimize.restoreArtifact = semanticSourceChange;
    ok &= !HistoryEquivalent(semanticStateA, semanticStateB);
    ok &= !PersistentEquivalent(semanticStateA, semanticStateB);
    semanticStateB.autoOptimize.restoreArtifact = semanticSignatureChange;
    ok &= !HistoryEquivalent(semanticStateA, semanticStateB);

    AutoOptimizeState renderA{};
    AutoOptimizeState renderB{};
    renderA.enabled = renderB.enabled = true;
    renderA.planValid = renderB.planValid = true;
    renderA.plan.restoreEngineActive = renderB.plan.restoreEngineActive = true;
    renderA.restoreArtifact = semanticA;
    renderB.restoreArtifact = semanticB;
    ok &= BuildAutoOptimizeRenderKey(renderA, 7u) == BuildAutoOptimizeRenderKey(renderB, 7u);
    renderB.restoreArtifact = semanticSourceChange;
    ok &= BuildAutoOptimizeRenderKey(renderA, 7u) != BuildAutoOptimizeRenderKey(renderB, 7u);
    renderB.restoreArtifact = semanticColorContractChange;
    ok &= BuildAutoOptimizeRenderKey(renderA, 7u) != BuildAutoOptimizeRenderKey(renderB, 7u);

    // Restore execution is composition-owned: a Restore plan with no service
    // is an explicit caller-contract failure, while legacy plans preserve
    // their existing no-service behavior.
    DecodedImage restoreSource;
    restoreSource.width = 4u;
    restoreSource.height = 4u;
    restoreSource.srgbPixels.assign(64u, 127u);
    for (std::size_t offset = 3u; offset < restoreSource.srgbPixels.size(); offset += 4u) {
        restoreSource.srgbPixels[offset] = 255u;
    }
    AutoOptimizePlan restoreActivePlan;
    restoreActivePlan.restoreEngineActive = true;
    std::wstring restoreError;
    ok &= !ApplyAutoOptimizeSplit(
        restoreSource, restoreActivePlan, 1.0f, 1.0f, {}, false, nullptr, &restoreError);
    ok &= restoreError == L"Restore 自动优化需要由 ViewerApp 持有的 RestoreExecutionService。";
    EditSession restoreNullService;
    restoreNullService.Begin(4u, 4u);
    restoreNullService.State().autoOptimize.enabled = true;
    restoreNullService.State().autoOptimize.planValid = true;
    restoreNullService.State().autoOptimize.plan.restoreEngineActive = true;
    restoreError.clear();
    ok &= !RenderEditSession(
        restoreSource, restoreNullService.State(), {}, {}, &restoreError, nullptr);
    ok &= restoreError == L"Restore 自动优化需要由 ViewerApp 持有的 RestoreExecutionService。";
    EditSession legacyNullService;
    legacyNullService.Begin(4u, 4u);
    legacyNullService.State().color.exposureEv = 0.25f;
    restoreError.clear();
    ok &= RenderEditSession(
        restoreSource, legacyNullService.State(), {}, {}, &restoreError, nullptr) != nullptr;
    ok &= restoreError.empty();

    // Typed Restore execution keeps SDK degradation visible to an opted-in
    // preview caller. Exact-source fallback is composeable, but it cannot be
    // mistaken for a successful artifact and legacy callers without a result
    // sink fail closed.
    DecodedImage degradedSource = restoreSource;
    for (std::size_t offset = 3u; offset < degradedSource.srgbPixels.size(); offset += 4u) {
        degradedSource.srgbPixels[offset] = 0u;
    }
    RestoreExecutionService typedRestoreService;
    AutoOptimizeComponentsResult typedComponents;
    restoreError.clear();
    const auto degradedPreview = ApplyAutoOptimizeSplit(
        degradedSource, restoreActivePlan, 0.35f, 0.65f, {}, false,
        &typedRestoreService, &restoreError, &typedComponents);
    ok &= degradedPreview != nullptr && typedComponents.requested &&
        typedComponents.status == RestoreSdkRunStatus::Failed &&
        typedComponents.degraded && typedComponents.HasComponents() &&
        !typedComponents.ArtifactEligible() && restoreError.empty();
    restoreError.clear();
    ok &= !ApplyAutoOptimizeSplit(
        degradedSource, restoreActivePlan, 0.35f, 0.65f, {}, false,
        &typedRestoreService, &restoreError, nullptr) && !restoreError.empty();

    EditSessionRenderResult degradedRenderResult;
    EditSession degradedRenderSession;
    degradedRenderSession.Begin(4u, 4u);
    degradedRenderSession.State().autoOptimize.enabled = true;
    degradedRenderSession.State().autoOptimize.planValid = true;
    degradedRenderSession.State().autoOptimize.plan = restoreActivePlan;
    restoreError.clear();
    const auto degradedRendered = RenderEditSession(
        degradedSource, degradedRenderSession.State(), {}, {}, &restoreError,
        &typedRestoreService, &degradedRenderResult);
    ok &= degradedRendered != nullptr && degradedRenderResult.restoreRequested &&
        degradedRenderResult.restoreStatus == RestoreSdkRunStatus::Failed &&
        degradedRenderResult.restoreDegraded &&
        !degradedRenderResult.restoreArtifactEligible && restoreError.empty();
    restoreError.clear();
    ok &= !RenderEditSession(
        degradedSource, degradedRenderSession.State(), {}, {}, &restoreError,
        &typedRestoreService, nullptr) && !restoreError.empty();
    EditSessionState degradedNestedState = degradedRenderSession.State();
    EditSessionState degradedOuterState;
    degradedOuterState.renderBaseState =
        std::make_shared<const EditSessionState>(degradedNestedState);
    restoreError.clear();
    ok &= !RenderEditSession(
        degradedSource, degradedOuterState, {}, {}, &restoreError,
        &typedRestoreService, nullptr) && !restoreError.empty();

    EditRecipe degradedRecipe;
    EditOperation degradedOperation;
    degradedOperation.kind = EditOperationKind::AutoOptimize;
    degradedOperation.autoPlan = restoreActivePlan;
    degradedOperation.luminanceStrength = 0.35f;
    degradedOperation.colorStrength = 0.65f;
    degradedRecipe.Append(degradedOperation);
    AutoOptimizeComponentsResult recipeExecution;
    restoreError.clear();
    const auto degradedRecipePreview = ApplyEditRecipe(
        degradedSource, degradedRecipe, {}, &restoreError,
        &typedRestoreService, &recipeExecution);
    ok &= degradedRecipePreview != nullptr && recipeExecution.requested &&
        recipeExecution.status == RestoreSdkRunStatus::Failed &&
        recipeExecution.degraded && restoreError.empty();
    restoreError.clear();
    ok &= !ApplyEditRecipe(
        degradedSource, degradedRecipe, {}, &restoreError,
        &typedRestoreService, nullptr) && !restoreError.empty();

    // Runtime artifact metadata is attached to the existing semantic state
    // without creating a history entry, changing revision/stateVersion, or
    // making a saved state dirty. The matching undo entry and saved snapshot
    // receive the same immutable semantic reference; a different color state
    // in the redo branch remains untouched.
    DocumentSession metadataSession;
    metadataSession.Begin(64u, 64u);
    metadataSession.State().autoOptimize.enabled = true;
    metadataSession.State().autoOptimize.planValid = true;
    metadataSession.State().autoOptimize.plan.restoreEngineActive = true;
    ok &= metadataSession.Checkpoint(L"Restore metadata state");
    metadataSession.MarkSaved();
    metadataSession.State().color.exposureEv = 0.2f;
    ok &= metadataSession.Checkpoint(L"Later color state");
    ok &= metadataSession.Undo();
    const auto metadataHistorySize = metadataSession.History().size();
    const auto metadataRevision = metadataSession.Revision();
    const auto metadataStateVersion = metadataSession.StateVersion();
    const RestoreArtifactRef metadataRef{71u, 11u, 17u,
        kRestoreArtifactEngineVersion, 1u, 101u};
    RestoreDiagnostics metadataDiagnostics;
    metadataDiagnostics.backend = "cpu";
    metadataDiagnostics.totalMs = 12.5;
    ok &= metadataSession.AttachRestoreRuntimeMetadata(metadataRef, metadataDiagnostics);
    ok &= metadataSession.History().size() == metadataHistorySize &&
        metadataSession.Revision() == metadataRevision &&
        metadataSession.StateVersion() == metadataStateVersion &&
        !metadataSession.HasUnsavedChanges();
    const auto& metadataCurrent = static_cast<const DocumentSession&>(metadataSession).State();
    ok &= metadataCurrent.autoOptimize.restoreArtifact == metadataRef &&
        metadataCurrent.autoOptimize.plan.restoreArtifact == metadataRef;
    ok &= metadataSession.Redo() && metadataSession.HasUnsavedChanges();
    ok &= metadataSession.Undo() && !metadataSession.HasUnsavedChanges();
    const auto clearRevision = metadataSession.Revision();
    const auto clearStateVersion = metadataSession.StateVersion();
    ok &= metadataSession.ClearRestoreRuntimeMetadata() &&
        metadataSession.Revision() == clearRevision &&
        metadataSession.StateVersion() == clearStateVersion &&
        !metadataSession.HasUnsavedChanges();
    const auto& clearedMetadata = static_cast<const DocumentSession&>(metadataSession).State();
    ok &= !clearedMetadata.autoOptimize.restoreArtifact.Valid() &&
        !clearedMetadata.autoOptimize.plan.restoreArtifact.Valid();
    DocumentSession nonCanonicalMetadata;
    nonCanonicalMetadata.Begin(64u, 64u);
    nonCanonicalMetadata.State().autoOptimize.enabled = true;
    nonCanonicalMetadata.State().autoOptimize.planValid = true;
    nonCanonicalMetadata.State().autoOptimize.plan.restoreEngineActive = true;
    nonCanonicalMetadata.State().renderBaseState =
        std::make_shared<const EditSessionState>();
    ok &= !nonCanonicalMetadata.AttachRestoreRuntimeMetadata(metadataRef, metadataDiagnostics);

    // Explicit intent remains authoritative even when every value equals its
    // neutral default; it must not fall back to the legacy scalar view.
    EditSessionState explicitIntent{};
    explicitIntent.autoOptimize.intentValid = true;
    explicitIntent.autoOptimize.intent = AutoOptimizeIntent{false, 1.0f, 1.0f, 1.0f};
    explicitIntent.autoOptimize.enabled = true;
    explicitIntent.autoOptimize.strength = 0.5f;
    EditSessionState legacyIntent = explicitIntent;
    legacyIntent.autoOptimize.intentValid = false;
    ok &= !HistoryEquivalent(explicitIntent, legacyIntent);

    // Same semantic key is immutable, while a different key gets a new
    // runtime id. Find(ref) also rejects a matching id with wrong semantics.
    artifactCache.Clear();
    auto firstLum = std::make_shared<DecodedImage>();
    auto firstColor = std::make_shared<DecodedImage>();
    firstLum->srgbPixels = {1u, 2u, 3u, 4u};
    firstColor->srgbPixels = {5u, 6u, 7u, 8u};
    const auto immutableRef = artifactCache.Store(artifactKey, firstLum, firstColor);
    firstLum->srgbPixels[0] = 99u;
    firstColor->srgbPixels[0] = 88u;
    const auto frozenHit = artifactCache.Find(immutableRef);
    ok &= frozenHit && frozenHit->luminance != firstLum && frozenHit->color != firstColor &&
        frozenHit->luminance->srgbPixels[0] == 1u && frozenHit->color->srgbPixels[0] == 5u;
    auto matchingLum = std::make_shared<DecodedImage>();
    auto matchingColor = std::make_shared<DecodedImage>();
    matchingLum->srgbPixels = {1u, 2u, 3u, 4u};
    matchingColor->srgbPixels = {5u, 6u, 7u, 8u};
    bool matchingDeterminismMismatch = true;
    ok &= artifactCache.Store(artifactKey, matchingLum, matchingColor,
        &matchingDeterminismMismatch).artifactId == immutableRef.artifactId;
    ok &= !matchingDeterminismMismatch;
    auto replacementLum = std::make_shared<DecodedImage>();
    auto replacementColor = std::make_shared<DecodedImage>();
    replacementLum->srgbPixels = {9u, 9u, 9u, 9u};
    replacementColor->srgbPixels = {10u, 10u, 10u, 10u};
    bool determinismMismatch = false;
    ok &= artifactCache.Store(artifactKey, replacementLum, replacementColor, &determinismMismatch).artifactId == immutableRef.artifactId;
    ok &= determinismMismatch;
    const auto immutableHit = artifactCache.Find(immutableRef);
    ok &= immutableHit && immutableHit->luminance->srgbPixels[0] == 1u &&
        immutableHit->color->srgbPixels[0] == 5u;
    ok &= !artifactCache.Find(RestoreArtifactRef{
        immutableRef.artifactId, immutableRef.sourceIdentity, 999u,
        immutableRef.engineVersion, immutableRef.inputColorContractVersion,
        immutableRef.renderSignature});
    auto animatedLum = std::make_shared<DecodedImage>();
    auto animatedColor = std::make_shared<DecodedImage>();
    animatedLum->animationSrgbFrames = {{1u, 2u, 3u, 4u}};
    ok &= !artifactCache.Store(artifactKey, animatedLum, animatedColor).Valid();
    const auto secondKey = RestoreArtifactCache::MakeKey(12u, 7u, 1u, 0.5f, 0.8f, 0.9f);
    const auto secondRef = artifactCache.Store(secondKey, firstLum, firstColor);
    ok &= secondRef.Valid() && secondRef.artifactId != immutableRef.artifactId;
    artifactCache.SetBudgetBytes(8u);
    ok &= artifactCache.UsageBytes() <= 8u && artifactCache.Size() == 1u;
    artifactCache.Clear();
    ok &= !artifactCache.Find(secondRef);
    const auto afterClearRef = artifactCache.Store(artifactKey, firstLum, firstColor);
    ok &= afterClearRef.Valid() && afterClearRef.artifactId != immutableRef.artifactId;

    // LRU ordering is based on successful Find/Store use, not unordered-map
    // iteration. Touch A, then trim three entries to two: B is the victim.
    artifactCache.Clear();
    artifactCache.SetBudgetBytes(1024u * 1024u);
    const auto keyA = RestoreArtifactCache::MakeKey(101u, 1u, 1u, 1.0f, 1.0f, 1.0f);
    const auto keyB = RestoreArtifactCache::MakeKey(102u, 1u, 1u, 1.0f, 1.0f, 1.0f);
    const auto keyC = RestoreArtifactCache::MakeKey(103u, 1u, 1u, 1.0f, 1.0f, 1.0f);
    const auto refA = artifactCache.Store(keyA, firstLum, firstColor);
    const auto refB = artifactCache.Store(keyB, firstLum, firstColor);
    const auto refC = artifactCache.Store(keyC, firstLum, firstColor);
    ok &= static_cast<bool>(artifactCache.Find(keyA));
    artifactCache.Trim(2u);
    ok &= artifactCache.Find(refA) && artifactCache.Find(refC) && !artifactCache.Find(refB);

    // Internal locking must make mixed operations safe and leave accounting
    // consistent. The test intentionally uses independent keys per worker.
    artifactCache.Clear();
    artifactCache.SetBudgetBytes(1024u * 1024u);
    std::atomic<bool> concurrentOk{true};
    std::vector<std::thread> workers;
    for (std::uint64_t worker = 0u; worker < 4u; ++worker) {
        workers.emplace_back([&artifactCache, &concurrentOk, worker]() {
            for (std::uint64_t item = 0u; item < 32u; ++item) {
                const auto key = RestoreArtifactCache::MakeKey(
                    1000u + worker * 100u + item, 2u, 1u, 1.0f, 1.0f, 1.0f);
                auto luminance = std::make_shared<DecodedImage>();
                auto color = std::make_shared<DecodedImage>();
                luminance->srgbPixels.resize(16u, 1u);
                color->srgbPixels.resize(16u, 2u);
                const auto ref = artifactCache.Store(key, std::move(luminance), std::move(color));
                if (!ref.Valid() || !artifactCache.Find(ref)) concurrentOk.store(false);
                if ((item & 7u) == 0u) artifactCache.TrimToBytes(1024u * 1024u);
            }
        });
    }
    for (auto& worker : workers) worker.join();
    ok &= concurrentOk.load() && artifactCache.UsageBytes() <= artifactCache.BudgetBytes();

    // A single artifact larger than the soft budget remains available; a
    // repeated Store of the same key must not evict and immediately recompute it.
    artifactCache.Clear();
    artifactCache.SetBudgetBytes(8u);
    auto oversizedLum = std::make_shared<DecodedImage>();
    auto oversizedColor = std::make_shared<DecodedImage>();
    oversizedLum->srgbPixels.resize(16u, 3u);
    oversizedColor->srgbPixels.resize(16u, 4u);
    const auto oversizedRef = artifactCache.Store(keyA, oversizedLum, oversizedColor);
    ok &= oversizedRef.Valid() && artifactCache.Size() == 1u && artifactCache.UsageBytes() > 8u;
    ok &= artifactCache.Store(keyA, firstLum, firstColor).artifactId == oversizedRef.artifactId;
    ok &= artifactCache.Find(oversizedRef) != nullptr;

    // C2: CropTransformState flips & point mapping
    CropTransformState cropFlip{};
    ok &= cropFlip.IsIdentity();
    cropFlip.flipHorizontal = true;
    cropFlip.flipVertical = true;
    ok &= !cropFlip.IsIdentity();
    CropTransformState cropFlip2 = cropFlip;
    ok &= CropStateEqual(cropFlip, cropFlip2);
    cropFlip2.flipHorizontal = false;
    ok &= !CropStateEqual(cropFlip, cropFlip2);
    // Production FlipCurrent historically left enabled=true after the inverse
    // flip.  A full-frame, zero-rotation crop is still the canonical identity
    // and must compare equal to the default state for history/dirty purposes.
    CropTransformState productionIdentity{};
    productionIdentity.enabled = true;
    ok &= productionIdentity.IsIdentity() && CropStateEqual(productionIdentity, CropTransformState{});
    const auto mappedOrig = MapRenderedPointToOriginal(0.2f, 0.3f, cropFlip);
    const auto mappedBack = MapOriginalPointToRendered(mappedOrig.u, mappedOrig.v, cropFlip);
    ok &= std::fabs(mappedBack.u - 0.2f) < 1e-4f && std::fabs(mappedBack.v - 0.3f) < 1e-4f;

    // C2: Session reversible flips & inverts (clean toggle-back)
    EditSession sessionFlip;
    sessionFlip.Begin(100, 100);
    ok &= !sessionFlip.HasUnsavedChanges();
    sessionFlip.State().crop.flipHorizontal = true;
    ok &= sessionFlip.Checkpoint(L"水平翻转");
    ok &= sessionFlip.HasUnsavedChanges();
    sessionFlip.State().crop.flipHorizontal = false;
    ok &= sessionFlip.Checkpoint(L"水平翻转");
    ok &= !sessionFlip.HasUnsavedChanges();

    EditSession productionFlip;
    productionFlip.Begin(100, 100);
    productionFlip.State().crop.flipHorizontal = true;
    productionFlip.State().crop.enabled = true;
    ok &= productionFlip.Checkpoint(L"生产水平翻转");
    productionFlip.State().crop.flipHorizontal = false;
    // Keep enabled=true as the production handler did; canonical comparison
    // must still recognize the returned full-frame identity.
    ok &= productionFlip.Checkpoint(L"生产水平翻转");
    ok &= !productionFlip.HasUnsavedChanges();

    sessionFlip.State().color.invert = true;
    ok &= sessionFlip.Checkpoint(L"反相");
    ok &= sessionFlip.HasUnsavedChanges();
    sessionFlip.State().color.invert = false;
    ok &= sessionFlip.Checkpoint(L"反相");
    ok &= !sessionFlip.HasUnsavedChanges();

    // C2: S1/S2 late save completion & undo semantics
    EditSession sessionSave;
    sessionSave.Begin(100, 100);
    sessionSave.State().color.exposureEv = 1.0f;
    ok &= sessionSave.Checkpoint(L"S1");
    const auto stateS1 = sessionSave.State();
    const auto revS1 = sessionSave.Revision();
    sessionSave.State().color.exposureEv = 2.0f;
    ok &= sessionSave.Checkpoint(L"S2");
    ok &= sessionSave.HasUnsavedChanges();

    // Late completion of S1 save: current state is S2, so must remain dirty!
    sessionSave.MarkSavedState(stateS1, revS1);
    ok &= sessionSave.HasUnsavedChanges();

    // Undo back to S1: matches saved state, so clean!
    ok &= sessionSave.Undo();
    ok &= !sessionSave.HasUnsavedChanges();

    // Redo to S2: dirty again!
    ok &= sessionSave.Redo();
    ok &= sessionSave.HasUnsavedChanges();

    // P1-1: DocumentSession::CaptureSnapshot / RestoreSnapshot preserves full undo/redo tree,
    // revisions, saved state, and node identities, and rejects corrupted snapshots cleanly.
    {
        DocumentSession multiStep;
        multiStep.Begin(200, 120);
        multiStep.State().crop.quarterTurns = 1;
        multiStep.State().crop.enabled = true;
        ok &= multiStep.Checkpoint(L"顺时针旋转 90°");
        const auto nodeR1 = multiStep.CurrentHistoryNodeId();
        multiStep.State().crop.quarterTurns = 2;
        ok &= multiStep.Checkpoint(L"顺时针旋转 90°");
        const auto nodeR2 = multiStep.CurrentHistoryNodeId();
        multiStep.State().color.exposureEv = 0.75f;
        ok &= multiStep.Checkpoint(L"调整亮度");
        const auto nodeBrightness = multiStep.CurrentHistoryNodeId();
        multiStep.State().color.contrast = 20.0f;
        ok &= multiStep.Checkpoint(L"调整对比度");
        ok &= multiStep.Undo(); // place contrast in redo stack while current is brightness

        const auto capturedHistory = multiStep.History();
        const auto capturedIndex = multiStep.CurrentHistoryIndex();
        const auto capturedRev = multiStep.Revision();
        const auto capturedNode = multiStep.CurrentHistoryNodeId();
        const auto snapshot = multiStep.CaptureSnapshot();
        ok &= snapshot.IsValid();

        DocumentSession restored;
        restored.Begin(200, 120);
        ok &= restored.RestoreSnapshot(snapshot);
        ok &= restored.Revision() == capturedRev;
        ok &= restored.CurrentHistoryNodeId() == capturedNode;
        ok &= restored.CurrentHistoryIndex() == capturedIndex;
        ok &= restored.History().size() == capturedHistory.size();
        for (std::size_t i = 0; i < capturedHistory.size(); ++i) {
            ok &= restored.History()[i].historyNodeId == capturedHistory[i].historyNodeId &&
                  restored.History()[i].revision == capturedHistory[i].revision &&
                  restored.History()[i].label == capturedHistory[i].label;
        }
        ok &= restored.State().crop.quarterTurns == 2;
        ok &= std::abs(restored.State().color.exposureEv - 0.75f) < 1e-5f;
        ok &= restored.HasUnsavedChanges();
        ok &= restored.CanRedo();

        ok &= restored.Redo();
        ok &= std::abs(restored.State().color.contrast - 20.0f) < 1e-5f;
        ok &= restored.Undo();
        ok &= restored.CurrentHistoryNodeId() == nodeBrightness;
        ok &= restored.Undo();
        ok &= restored.CurrentHistoryNodeId() == nodeR2;
        ok &= restored.State().crop.quarterTurns == 2 && restored.State().color.exposureEv == 0.0f;
        ok &= restored.HasUnsavedChanges();
        ok &= restored.Undo();
        ok &= restored.CurrentHistoryNodeId() == nodeR1;
        ok &= restored.State().crop.quarterTurns == 1;
        ok &= restored.HasUnsavedChanges();
        ok &= restored.Undo();
        ok &= restored.State().crop.quarterTurns == 0 && !restored.HasUnsavedChanges();

        // Corrupt snapshot must fail without clobbering existing active session.
        auto badSnapshot = snapshot;
        badSnapshot.undo.clear();
        ok &= !restored.RestoreSnapshot(badSnapshot);
        ok &= restored.Active() && restored.State().crop.quarterTurns == 0 && !restored.HasUnsavedChanges();
        auto badNodeSnapshot = snapshot;
        badNodeSnapshot.nextHistoryNodeId = badNodeSnapshot.currentHistoryNodeId;
        ok &= !restored.RestoreSnapshot(badNodeSnapshot);
        ok &= restored.Active() && restored.State().crop.quarterTurns == 0;
    }

    // CropTransform live flip preview: applyCropTransform=false preserves
    // horizontal/vertical flips while hiding the pending sub-crop, and a
    // mirrored crop selection confirmed back to pre-flip Session space matches
    // cropping directly on the flipped preview pixel-for-pixel.
    {
        DecodedImage img{};
        img.width = 16u;
        img.height = 12u;
        img.sourceWidth = 16u;
        img.sourceHeight = 12u;
        img.srgbPixels.resize(static_cast<std::size_t>(img.width) * img.height * 4u);
        for (std::uint32_t y = 0u; y < img.height; ++y) {
            for (std::uint32_t x = 0u; x < img.width; ++x) {
                const std::size_t off = (static_cast<std::size_t>(y) * img.width + x) * 4u;
                img.srgbPixels[off + 0u] = static_cast<BYTE>(x * 15u);
                img.srgbPixels[off + 1u] = static_cast<BYTE>(y * 20u);
                img.srgbPixels[off + 2u] = static_cast<BYTE>((x + y) * 8u);
                img.srgbPixels[off + 3u] = 255u;
            }
        }
        EditSessionState st{};
        st.crop.enabled = true;
        st.crop.flipHorizontal = true;
        st.crop.flipVertical = false;
        // User selects [0.25, 0.25] -> [0.75, 0.75] with +12 deg on the
        // horizontally flipped canvas; mapped to pre-flip Session space:
        // left' = 1 - 0.75 = 0.25, right' = 1 - 0.25 = 0.75, rot' = -12 deg.
        // Use asymmetric box [0.125, 0.25] -> [0.625, 0.75] on flipped canvas:
        // pre-flip is [0.375, 0.25] -> [0.875, 0.75], rot = -12 deg.
        st.crop.left = 0.375f;
        st.crop.top = 0.25f;
        st.crop.right = 0.875f;
        st.crop.bottom = 0.75f;
        st.crop.rotationDegrees = -12.0f;

        EditSessionRenderOptions toolPreviewOpts{};
        toolPreviewOpts.applyCropTransform = false;
        const auto toolPreview = RenderEditSession(img, st, toolPreviewOpts);
        ok &= toolPreview != nullptr && toolPreview->width == img.width && toolPreview->height == img.height;
        if (toolPreview) {
            // Top-left pixel of horizontally flipped preview must match top-right of original.
            const std::size_t srcTopRight = static_cast<std::size_t>(img.width - 1u) * 4u;
            ok &= toolPreview->srgbPixels[0] == img.srgbPixels[srcTopRight + 0u] &&
                  toolPreview->srgbPixels[1] == img.srgbPixels[srcTopRight + 1u] &&
                  toolPreview->srgbPixels[2] == img.srgbPixels[srcTopRight + 2u];

            EditSessionRenderOptions committedOpts{};
            committedOpts.applyCropTransform = true;
            const auto committed = RenderEditSession(img, st, committedOpts);
            EditRecipe directCrop;
            EditOperation cropOp;
            cropOp.kind = EditOperationKind::Crop;
            cropOp.left = 0.125f;
            cropOp.top = 0.25f;
            cropOp.right = 0.625f;
            cropOp.bottom = 0.75f;
            cropOp.cropRotationDegrees = 12.0f;
            directCrop.Append(cropOp);
            const auto expected = ApplyEditRecipe(*toolPreview, directCrop);
            ok &= committed != nullptr && expected != nullptr &&
                  committed->width == expected->width && committed->height == expected->height &&
                  committed->srgbPixels == expected->srgbPixels;
        }
    }

    // Production annotation renderer: a 1px brush click must not expand
    // with the original dimensions. Separate strokes must leave the gap clear.
    for (const std::uint32_t shortEdge : {180u, 512u}) {
        auto source = MakeUniformFixture(shortEdge * 2u, shortEdge, 96u);
        EditSessionState annotationState{};
        const auto point = [&](std::uint32_t x, std::uint32_t y) {
            return RedactPoint{static_cast<float>(x) / (source.width - 1u),
                static_cast<float>(y) / (source.height - 1u)};
        };
        AnnotationObject brush{};
        brush.tool = RedactToolKind::Brush;
        brush.effect = RedactEffectKind::SolidBlack;
        brush.brushRadius = 0.5f / static_cast<float>(shortEdge);
        brush.points = {point(10u, 10u)};
        annotationState.annotation.Add(brush);
        const auto dot = RenderEditSession(source, annotationState);
        const auto isBlack = [&](const DecodedImage& img, std::uint32_t x, std::uint32_t y) {
            const auto offset = (static_cast<std::size_t>(y) * img.width + x) * 4u;
            return img.srgbPixels[offset] == 0u && img.srgbPixels[offset + 1u] == 0u &&
                img.srgbPixels[offset + 2u] == 0u && img.srgbPixels[offset + 3u] == 255u;
        };
        if (!dot || dot->srgbPixels.size() != source.srgbPixels.size()) {
            ok = false;
            continue;
        }
        std::size_t changed = 0u;
        for (std::size_t p = 0u; p < source.srgbPixels.size(); p += 4u) {
            if (dot->srgbPixels[p] != source.srgbPixels[p]) ++changed;
        }
        ok &= changed == 1u && isBlack(*dot, 10u, 10u);
        brush.points = {point(20u, 20u), point(80u, 20u)};
        annotationState.annotation.Add(brush);
        brush.points = {point(20u, 22u), point(80u, 22u)};
        annotationState.annotation.Add(brush);
        const auto strokes = RenderEditSession(source, annotationState);
        if (!strokes || strokes->srgbPixels.size() != source.srgbPixels.size()) {
            ok = false;
            continue;
        }
        for (std::uint32_t x = 20u; x <= 80u; ++x) {
            ok &= isBlack(*strokes, x, 20u) && isBlack(*strokes, x, 22u) &&
                !isBlack(*strokes, x, 21u);
        }
        ok &= annotationState.annotation.objects.size() == 3u;
    }

    if(!ok){std::cerr<<"edit history self-test FAILED\n";return 1;} std::cout<<"edit history self-test PASSED\n"; return 0;
}
