#include <qiewer_preview/pbr/pbr_generator.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <utility>
#include <vector>

namespace qiewer::preview::pbr {
namespace {

inline float Clamp01(float v) noexcept { return std::max(0.0f, std::min(1.0f, v)); }
inline float Clamp(float v, float lo, float hi) noexcept { return std::max(lo, std::min(hi, v)); }
inline std::uint8_t ToByte(float v01) noexcept {
    return static_cast<std::uint8_t>(std::lround(Clamp01(v01) * 255.0f));
}
inline float FromByte(std::uint8_t v) noexcept { return static_cast<float>(v) / 255.0f; }
inline float ByteLuma(const std::uint8_t* rgba) noexcept {
    return (0.2126f * rgba[0] + 0.7152f * rgba[1] + 0.0722f * rgba[2]) / 255.0f;
}

bool CopySource(const Rgba8View& src, Rgba8Image& dst, const CancelFn& cancelled) {
    dst.width = src.width;
    dst.height = src.height;
    dst.pixels.resize(static_cast<std::size_t>(src.width) * src.height * 4u);
    for (std::uint32_t y = 0; y < src.height; ++y) {
        if (cancelled && cancelled()) return false;
        const auto* s = src.pixels + static_cast<std::size_t>(y) * src.strideBytes;
        auto* d = dst.pixels.data() + static_cast<std::size_t>(y) * src.width * 4u;
        std::copy_n(s, static_cast<std::size_t>(src.width) * 4u, d);
    }
    return true;
}

inline std::uint8_t BilinearChannel(
    const std::vector<std::uint8_t>& src,
    std::uint32_t width,
    std::uint32_t height,
    float x,
    float y,
    std::uint32_t channel) noexcept {
    x = Clamp(x, 0.0f, static_cast<float>(width - 1u));
    y = Clamp(y, 0.0f, static_cast<float>(height - 1u));
    const auto x0 = static_cast<std::uint32_t>(std::floor(x));
    const auto y0 = static_cast<std::uint32_t>(std::floor(y));
    const auto x1 = std::min(width - 1u, x0 + 1u);
    const auto y1 = std::min(height - 1u, y0 + 1u);
    const float tx = x - static_cast<float>(x0);
    const float ty = y - static_cast<float>(y0);
    const auto at = [&](std::uint32_t sx, std::uint32_t sy) {
        return static_cast<float>(src[(static_cast<std::size_t>(sy) * width + sx) * 4u + channel]);
    };
    const float a = at(x0, y0) * (1.0f - tx) + at(x1, y0) * tx;
    const float b = at(x0, y1) * (1.0f - tx) + at(x1, y1) * tx;
    return static_cast<std::uint8_t>(std::lround(a * (1.0f - ty) + b * ty));
}

bool GenerateSeamless(
    const Rgba8View& src,
    float blendPercent,
    Rgba8Image& dst,
    const CancelFn& cancelled) {
    if (!src.Valid()) return false;
    const float pct = Clamp(blendPercent, 0.0f, 49.0f) / 100.0f;
    if (pct <= 0.0001f || src.width < 2u || src.height < 2u) return CopySource(src, dst, cancelled);

    const std::uint32_t blendX = std::min(src.width - 1u,
        static_cast<std::uint32_t>(std::floor(static_cast<float>(src.width) * pct)));
    const std::uint32_t blendY = std::min(src.height - 1u,
        static_cast<std::uint32_t>(std::floor(static_cast<float>(src.height) * pct)));
    if (blendX == 0u || blendY == 0u) return CopySource(src, dst, cancelled);

    const std::uint32_t smallW = src.width - blendX;
    const std::uint32_t smallH = src.height - blendY;
    std::vector<std::uint8_t> small(static_cast<std::size_t>(smallW) * smallH * 4u);
    const auto srcPx = [&](std::uint32_t x, std::uint32_t y, std::uint32_t c) -> float {
        return static_cast<float>(src.pixels[static_cast<std::size_t>(y) * src.strideBytes + static_cast<std::size_t>(x) * 4u + c]);
    };

    for (std::uint32_t y = 0; y < smallH; ++y) {
        if (cancelled && cancelled()) return false;
        const float ay = y < blendY ? 1.0f - static_cast<float>(y) / static_cast<float>(blendY) : 0.0f;
        for (std::uint32_t x = 0; x < smallW; ++x) {
            const float ax = x < blendX ? 1.0f - static_cast<float>(x) / static_cast<float>(blendX) : 0.0f;
            for (std::uint32_t c = 0; c < 4u; ++c) {
                float v = srcPx(x, y, c);
                if (ax > 0.0f) {
                    v = v * (1.0f - ax) + srcPx(x + smallW, y, c) * ax;
                }
                if (ay > 0.0f) {
                    float bottom = srcPx(x, y + smallH, c);
                    if (ax > 0.0f) {
                        bottom = bottom * (1.0f - ax) + srcPx(x + smallW, y + smallH, c) * ax;
                    }
                    v = v * (1.0f - ay) + bottom * ay;
                }
                small[(static_cast<std::size_t>(y) * smallW + x) * 4u + c] =
                    static_cast<std::uint8_t>(std::lround(Clamp(v, 0.0f, 255.0f)));
            }
        }
    }

    dst.width = src.width;
    dst.height = src.height;
    dst.pixels.resize(static_cast<std::size_t>(src.width) * src.height * 4u);
    const float sxScale = src.width > 1u ? static_cast<float>(smallW - 1u) / static_cast<float>(src.width - 1u) : 0.0f;
    const float syScale = src.height > 1u ? static_cast<float>(smallH - 1u) / static_cast<float>(src.height - 1u) : 0.0f;
    for (std::uint32_t y = 0; y < src.height; ++y) {
        if (cancelled && cancelled()) return false;
        const float sy = static_cast<float>(y) * syScale;
        for (std::uint32_t x = 0; x < src.width; ++x) {
            const float sx = static_cast<float>(x) * sxScale;
            const std::size_t o = (static_cast<std::size_t>(y) * src.width + x) * 4u;
            for (std::uint32_t c = 0; c < 4u; ++c) {
                dst.pixels[o + c] = BilinearChannel(small, smallW, smallH, sx, sy, c);
            }
        }
    }
    return true;
}

bool BuildLuma(const Rgba8Image& source, std::vector<std::uint8_t>& luma, const CancelFn& cancelled) {
    const std::size_t count = static_cast<std::size_t>(source.width) * source.height;
    luma.resize(count);
    for (std::uint32_t y = 0; y < source.height; ++y) {
        if (cancelled && cancelled()) return false;
        for (std::uint32_t x = 0; x < source.width; ++x) {
            const auto* p = source.pixels.data() + (static_cast<std::size_t>(y) * source.width + x) * 4u;
            luma[static_cast<std::size_t>(y) * source.width + x] = ToByte(ByteLuma(p));
        }
    }
    return true;
}

bool BoxBlur8(
    const std::vector<std::uint8_t>& input,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t radius,
    std::vector<std::uint8_t>& output,
    const CancelFn& cancelled) {
    if (input.size() != static_cast<std::size_t>(width) * height || width == 0u || height == 0u) return false;
    if (radius == 0u) { output = input; return true; }
    radius = std::min<std::uint32_t>(radius, 512u);
    std::vector<std::uint8_t> tmp(input.size());
    output.resize(input.size());

    for (std::uint32_t y = 0; y < height; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * width;
        std::uint64_t sum = 0u;
        std::uint32_t right = std::min(width - 1u, radius);
        for (std::uint32_t i = 0; i <= right; ++i) sum += input[row + i];
        std::uint32_t left = 0u;
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::uint32_t count = right - left + 1u;
            tmp[row + x] = static_cast<std::uint8_t>((sum + count / 2u) / count);
            const std::uint32_t nextX = x + 1u;
            if (nextX >= width) break;
            const std::uint32_t nextLeft = nextX > radius ? nextX - radius : 0u;
            const std::uint32_t nextRight = std::min(width - 1u, nextX + radius);
            while (left < nextLeft) { sum -= input[row + left]; ++left; }
            while (right < nextRight) { ++right; sum += input[row + right]; }
        }
    }

    for (std::uint32_t x = 0; x < width; ++x) {
        if (cancelled && cancelled()) return false;
        std::uint64_t sum = 0u;
        std::uint32_t bottom = std::min(height - 1u, radius);
        for (std::uint32_t i = 0; i <= bottom; ++i) sum += tmp[static_cast<std::size_t>(i) * width + x];
        std::uint32_t top = 0u;
        for (std::uint32_t y = 0; y < height; ++y) {
            const std::uint32_t count = bottom - top + 1u;
            output[static_cast<std::size_t>(y) * width + x] = static_cast<std::uint8_t>((sum + count / 2u) / count);
            const std::uint32_t nextY = y + 1u;
            if (nextY >= height) break;
            const std::uint32_t nextTop = nextY > radius ? nextY - radius : 0u;
            const std::uint32_t nextBottom = std::min(height - 1u, nextY + radius);
            while (top < nextTop) { sum -= tmp[static_cast<std::size_t>(top) * width + x]; ++top; }
            while (bottom < nextBottom) { ++bottom; sum += tmp[static_cast<std::size_t>(bottom) * width + x]; }
        }
    }
    return true;
}

bool ApplyDelight(Rgba8Image& image, const Params& params, const CancelFn& cancelled) {
    if (!params.delightEnabled || image.Empty()) return true;
    std::vector<std::uint8_t> luma;
    if (!BuildLuma(image, luma, cancelled)) return false;
    std::vector<std::uint8_t> blurred;
    if (!BoxBlur8(luma, image.width, image.height, std::max<std::uint32_t>(1u, params.delightRadius), blurred, cancelled)) return false;

    double total = 0.0;
    std::size_t samples = 0u;
    for (std::size_t i = 0u; i < blurred.size(); i += 20u) { total += blurred[i]; ++samples; }
    const float mean = static_cast<float>(samples ? total / static_cast<double>(samples) : 127.5);
    const float safeMean = Clamp(mean, 10.0f, 245.0f);
    const float shadow = Clamp01(params.delightShadowStrength);
    const float highlight = Clamp01(params.delightHighlightStrength);

    for (std::uint32_t y = 0; y < image.height; ++y) {
        if (cancelled && cancelled()) return false;
        for (std::uint32_t x = 0; x < image.width; ++x) {
            const std::size_t pi = static_cast<std::size_t>(y) * image.width + x;
            float ratio = static_cast<float>(blurred[pi]) / safeMean;
            ratio = ratio < 1.0f ? 1.0f + (ratio - 1.0f) * shadow
                                 : 1.0f + (ratio - 1.0f) * highlight;
            ratio = std::max(0.01f, ratio);
            auto* p = image.pixels.data() + pi * 4u;
            for (int c = 0; c < 3; ++c) {
                p[c] = static_cast<std::uint8_t>(std::lround(Clamp(static_cast<float>(p[c]) / ratio, 0.0f, 255.0f)));
            }
        }
    }

    const float sharpen = Clamp(params.delightSharpen, 0.0f, 2.0f);
    if (sharpen <= 0.0f || image.width < 3u || image.height < 3u) return true;
    std::vector<std::uint8_t> src = image.pixels;
    for (std::uint32_t y = 1u; y + 1u < image.height; ++y) {
        if (cancelled && cancelled()) return false;
        for (std::uint32_t x = 1u; x + 1u < image.width; ++x) {
            const std::size_t i = (static_cast<std::size_t>(y) * image.width + x) * 4u;
            const std::size_t t = (static_cast<std::size_t>(y - 1u) * image.width + x) * 4u;
            const std::size_t b = (static_cast<std::size_t>(y + 1u) * image.width + x) * 4u;
            const std::size_t l = (static_cast<std::size_t>(y) * image.width + x - 1u) * 4u;
            const std::size_t r = (static_cast<std::size_t>(y) * image.width + x + 1u) * 4u;
            for (int c = 0; c < 3; ++c) {
                const float center = src[i + c];
                const float neighbors = (src[t + c] + src[b + c] + src[l + c] + src[r + c]) * 0.25f;
                const float v = center + (center - neighbors) * sharpen * 4.0f;
                image.pixels[i + c] = static_cast<std::uint8_t>(std::lround(Clamp(v, 0.0f, 255.0f)));
            }
        }
    }
    return true;
}

bool BuildHeight(
    const std::vector<std::uint8_t>& luma,
    std::uint32_t width,
    std::uint32_t height,
    const Params& params,
    std::vector<std::uint8_t>& heightField,
    const CancelFn& cancelled) {
    heightField.resize(luma.size());
    const float contrast = std::max(0.0f, params.heightContrast);
    const float brightness = Clamp(params.heightBrightness, -1.0f, 1.0f);
    for (std::uint32_t y = 0; y < height; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * width;
        for (std::uint32_t x = 0; x < width; ++x) {
            float v = (FromByte(luma[row + x]) - 0.5f) * contrast + 0.5f + brightness;
            v = Clamp01(v);
            if (params.heightInvert) v = 1.0f - v;
            heightField[row + x] = ToByte(v);
        }
    }
    return true;
}

bool GenerateNormal(
    const std::vector<std::uint8_t>& luma,
    std::uint32_t width,
    std::uint32_t height,
    const Params& params,
    Rgba8Image& out,
    const CancelFn& cancelled) {
    std::vector<std::uint8_t> sharpened;
    const std::vector<std::uint8_t>* source = &luma;
    if (params.normalSharpen && width >= 3u && height >= 3u) {
        sharpened = luma;
        for (std::uint32_t y = 1u; y + 1u < height; ++y) {
            if (cancelled && cancelled()) return false;
            for (std::uint32_t x = 1u; x + 1u < width; ++x) {
                const std::size_t i = static_cast<std::size_t>(y) * width + x;
                const int v = static_cast<int>(luma[i]) * 5
                    - static_cast<int>(luma[i - width]) - static_cast<int>(luma[i + width])
                    - static_cast<int>(luma[i - 1u]) - static_cast<int>(luma[i + 1u]);
                sharpened[i] = static_cast<std::uint8_t>(std::max(0, std::min(255, v)));
            }
        }
        source = &sharpened;
    }

    const auto sample = [&](int x, int y) noexcept {
        x = std::max(0, std::min(static_cast<int>(width) - 1, x));
        y = std::max(0, std::min(static_cast<int>(height) - 1, y));
        return FromByte((*source)[static_cast<std::size_t>(y) * width + static_cast<std::uint32_t>(x)]);
    };
    out.width = width;
    out.height = height;
    out.pixels.resize(static_cast<std::size_t>(width) * height * 4u);
    const float strength = std::max(0.001f, params.normalStrength);

    for (std::uint32_t y = 0; y < height; ++y) {
        if (cancelled && cancelled()) return false;
        for (std::uint32_t x = 0; x < width; ++x) {
            const int ix = static_cast<int>(x), iy = static_cast<int>(y);
            float dx = 0.0f, dy = 0.0f;
            if (params.normalFilter == NormalFilter::Simple) {
                dx = (sample(ix + 1, iy) - sample(ix - 1, iy)) * strength;
                dy = (sample(ix, iy + 1) - sample(ix, iy - 1)) * strength;
            } else {
                const float tl = sample(ix - 1, iy - 1), t = sample(ix, iy - 1), tr = sample(ix + 1, iy - 1);
                const float l = sample(ix - 1, iy), r = sample(ix + 1, iy);
                const float bl = sample(ix - 1, iy + 1), b = sample(ix, iy + 1), br = sample(ix + 1, iy + 1);
                dx = ((tr + 2.0f * r + br) - (tl + 2.0f * l + bl)) * strength;
                dy = ((bl + 2.0f * b + br) - (tl + 2.0f * t + tr)) * strength;
            }
            float nx = -dx, ny = -dy, nz = 1.0f;
            const float inv = 1.0f / std::sqrt(nx * nx + ny * ny + nz * nz);
            nx *= inv; ny *= inv; nz *= inv;
            if (params.invertNormalX) nx = -nx;
            if (params.invertNormalY) ny = -ny;
            const std::size_t o = (static_cast<std::size_t>(y) * width + x) * 4u;
            out.pixels[o] = ToByte(nx * 0.5f + 0.5f);
            out.pixels[o + 1u] = ToByte(ny * 0.5f + 0.5f);
            out.pixels[o + 2u] = ToByte(nz * 0.5f + 0.5f);
            out.pixels[o + 3u] = 255u;
        }
    }
    return true;
}

bool GenerateRoughness(
    const std::vector<std::uint8_t>& luma,
    std::uint32_t width,
    std::uint32_t height,
    const Params& params,
    Gray8Image& out,
    const CancelFn& cancelled) {
    std::vector<std::uint8_t> local;
    const float detailWeight = Clamp(params.roughnessDetail, 0.0f, 2.0f);
    if (detailWeight > 0.0f && !BoxBlur8(luma, width, height, 2u, local, cancelled)) return false;
    out.width = width; out.height = height; out.uniform = false; out.uniformValue = 0u;
    out.pixels.resize(luma.size());
    const float bias = Clamp(params.roughnessBias, -1.0f, 1.0f);
    for (std::uint32_t y = 0; y < height; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * width;
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t i = row + x;
            const float lum = FromByte(luma[i]);
            float v = params.roughnessInvertLuma ? 1.0f - lum : lum;
            if (detailWeight > 0.0f) v += std::fabs(lum - FromByte(local[i])) * detailWeight;
            out.pixels[i] = ToByte(v + bias);
        }
    }
    return true;
}

bool GenerateMetallic(
    const std::vector<std::uint8_t>& luma,
    std::uint32_t width,
    std::uint32_t height,
    const Params& params,
    Gray8Image& out,
    const CancelFn& cancelled) {
    out.width = width; out.height = height; out.pixels.clear(); out.uniformValue = 0u;
    if (!params.inferMetallic) { out.uniform = true; return true; }
    out.uniform = false;
    out.pixels.resize(luma.size());
    const float threshold = Clamp01(params.metallicThreshold);
    const float transition = std::max(0.001f, std::min(0.5f, params.metallicTransition));
    const float lo = threshold - transition, hi = threshold + transition;
    for (std::uint32_t y = 0; y < height; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * width;
        for (std::uint32_t x = 0; x < width; ++x) {
            const float value = FromByte(luma[row + x]);
            float t = value >= hi ? 1.0f : value <= lo ? 0.0f : (value - lo) / (hi - lo);
            // Keep the source tool's linear transition rather than inventing a hidden curve.
            out.pixels[row + x] = ToByte(t);
        }
    }
    return true;
}

bool GenerateAo(
    const std::vector<std::uint8_t>& heightField,
    std::uint32_t width,
    std::uint32_t height,
    const Params& params,
    Gray8Image& out,
    const CancelFn& cancelled) {
    std::vector<std::uint8_t> neighborhood;
    if (!BoxBlur8(heightField, width, height, std::max<std::uint32_t>(1u, params.aoRadius), neighborhood, cancelled)) return false;
    out.width = width; out.height = height; out.uniform = false; out.uniformValue = 0u;
    out.pixels.resize(heightField.size());
    const float strength = Clamp(params.aoStrength, 0.0f, 4.0f);
    const float power = Clamp(params.aoPower, 0.05f, 8.0f);
    for (std::uint32_t y = 0; y < height; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * width;
        for (std::uint32_t x = 0; x < width; ++x) {
            const std::size_t i = row + x;
            const float cavity = std::max(0.0f, FromByte(neighborhood[i]) - FromByte(heightField[i]));
            const float ao = Clamp01(1.0f - cavity * strength * 2.0f);
            out.pixels[i] = ToByte(std::pow(ao, power));
        }
    }
    return true;
}

} // namespace

Params DefaultParams() noexcept { return Params{}; }

Params ParamsForPreset(Preset preset) noexcept {
    Params p;
    switch (preset) {
    case Preset::Default:
        break;
    case Preset::Rock:
        p.delightEnabled = true; p.delightRadius = 80u; p.delightShadowStrength = 0.6f;
        p.delightHighlightStrength = 0.3f; p.delightSharpen = 0.5f;
        p.normalStrength = 2.5f; p.normalFilter = NormalFilter::Sobel; p.normalSharpen = true;
        p.heightContrast = 1.3f; p.roughnessBias = 10.0f / 255.0f; p.aoRadius = 6u; p.aoPower = 1.5f;
        break;
    case Preset::Organic:
        p.delightEnabled = true; p.delightRadius = 40u; p.delightShadowStrength = 0.5f;
        p.delightHighlightStrength = 0.2f; p.delightSharpen = 0.0f;
        p.normalStrength = 1.2f; p.normalFilter = NormalFilter::Simple;
        p.heightContrast = 0.9f; p.roughnessBias = 30.0f / 255.0f; p.aoRadius = 3u; p.aoPower = 0.8f;
        break;
    case Preset::Metal:
        p.normalStrength = 1.0f; p.normalFilter = NormalFilter::Sobel; p.normalSharpen = true;
        p.roughnessBias = -30.0f / 255.0f; p.inferMetallic = true; p.metallicThreshold = 0.45f;
        p.metallicTransition = 0.15f; p.aoRadius = 4u; p.aoPower = 1.0f;
        break;
    case Preset::Ground:
        p.seamlessEnabled = true; p.seamlessBlendPercent = 20.0f;
        p.delightEnabled = true; p.delightRadius = 100u; p.delightShadowStrength = 0.8f;
        p.delightHighlightStrength = 0.2f; p.delightSharpen = 0.4f;
        p.normalStrength = 1.8f; p.normalFilter = NormalFilter::Sobel;
        p.heightContrast = 1.2f; p.roughnessBias = 15.0f / 255.0f; p.aoRadius = 5u; p.aoPower = 1.2f;
        break;
    case Preset::Smooth:
        p.delightSharpen = 0.0f; p.normalStrength = 0.5f; p.normalFilter = NormalFilter::Simple;
        p.heightContrast = 0.7f; p.roughnessBias = -40.0f / 255.0f; p.aoRadius = 4u; p.aoPower = 0.5f;
        break;
    }
    return p;
}

bool Generate(
    const Rgba8View& baseColor,
    Map requested,
    const Params& params,
    Result& out,
    const CancelFn& cancelled) {
    out = {};
    if (!baseColor.Valid() || !Any(requested)) return false;
    if (cancelled && cancelled()) return false;

    Rgba8Image processed;
    if (params.seamlessEnabled) {
        if (!GenerateSeamless(baseColor, params.seamlessBlendPercent, processed, cancelled)) return false;
    } else if (!CopySource(baseColor, processed, cancelled)) {
        return false;
    }
    if (!ApplyDelight(processed, params, cancelled)) return false;

    std::vector<std::uint8_t> luma;
    if (!BuildLuma(processed, luma, cancelled)) return false;

    const bool needsHeight = Any(requested & (Map::Height | Map::Ao));
    std::vector<std::uint8_t> heightField;
    if (needsHeight && !BuildHeight(luma, baseColor.width, baseColor.height, params, heightField, cancelled)) return false;

    if (Any(requested & Map::Normal) &&
        !GenerateNormal(luma, baseColor.width, baseColor.height, params, out.normal, cancelled)) return false;
    if (Any(requested & Map::Roughness) &&
        !GenerateRoughness(luma, baseColor.width, baseColor.height, params, out.roughness, cancelled)) return false;
    if (Any(requested & Map::Metallic) &&
        !GenerateMetallic(luma, baseColor.width, baseColor.height, params, out.metallic, cancelled)) return false;
    if (Any(requested & Map::Ao) &&
        !GenerateAo(heightField, baseColor.width, baseColor.height, params, out.ao, cancelled)) return false;
    if (Any(requested & Map::Height)) {
        out.height.width = baseColor.width; out.height.height = baseColor.height;
        out.height.uniform = false; out.height.uniformValue = 0u; out.height.pixels = std::move(heightField);
    }
    if (Any(requested & Map::Diffuse)) out.diffuse = std::move(processed);
    return !(cancelled && cancelled());
}

} // namespace qiewer::preview::pbr
