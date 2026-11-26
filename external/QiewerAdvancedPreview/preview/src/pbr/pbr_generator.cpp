#include <qiewer_preview/pbr/pbr_generator.h>

#include <algorithm>
#include <array>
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

inline float Smoothstep(float edge0, float edge1, float x) noexcept {
    if (edge1 <= edge0) return x >= edge1 ? 1.0f : 0.0f;
    const float t = Clamp01((x - edge0) / (edge1 - edge0));
    return t * t * (3.0f - 2.0f * t);
}

const std::array<float, 256>& SrgbToLinearLut() noexcept {
    static const std::array<float, 256> lut = [] {
        std::array<float, 256> table{};
        for (std::size_t i = 0; i < 256u; ++i) {
            const float s = static_cast<float>(i) / 255.0f;
            table[i] = (s <= 0.04045f)
                ? (s / 12.92f)
                : std::pow((s + 0.055f) / 1.055f, 2.4f);
        }
        return table;
    }();
    return lut;
}

inline float LinearToSrgb(float c) noexcept {
    c = Clamp01(c);
    if (c <= 0.0031308f) return c * 12.92f;
    return 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f;
}

inline int WrapIndex(int i, int n) noexcept {
    int r = i % n;
    return r < 0 ? r + n : r;
}

inline int ClampIndex(int i, int n) noexcept {
    return i < 0 ? 0 : (i >= n ? n - 1 : i);
}

inline int SampleIndex(int i, int n, bool wrap) noexcept {
    return wrap ? WrapIndex(i, n) : ClampIndex(i, n);
}

// Perceptually uniform continuous float lightness in [0, 1] (Rec.709 sRGB float,
// avoiding 8-bit quantization stepping while preserving intuitive brightness).
inline float SrgbBytesToPerceptualLuma(const std::uint8_t* rgba) noexcept {
    return (0.2126f * static_cast<float>(rgba[0]) +
            0.7152f * static_cast<float>(rgba[1]) +
            0.0722f * static_cast<float>(rgba[2])) / 255.0f;
}

struct FloatRgbaImage {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::vector<float> pixels; // interleaved linear R, G, B, straight A

    bool Empty() const noexcept { return pixels.empty() || width == 0u || height == 0u; }
};

struct FloatPlane {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
    std::vector<float> data;

    bool Empty() const noexcept { return data.empty() || width == 0u || height == 0u; }
};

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

bool Rgba8ViewToLinearFloat(const Rgba8View& src, FloatRgbaImage& dst, const CancelFn& cancelled) {
    const auto& lut = SrgbToLinearLut();
    dst.width = src.width;
    dst.height = src.height;
    dst.pixels.resize(static_cast<std::size_t>(src.width) * src.height * 4u);
    for (std::uint32_t y = 0; y < src.height; ++y) {
        if (cancelled && cancelled()) return false;
        const auto* s = src.pixels + static_cast<std::size_t>(y) * src.strideBytes;
        float* d = dst.pixels.data() + static_cast<std::size_t>(y) * src.width * 4u;
        for (std::uint32_t x = 0; x < src.width; ++x) {
            const std::size_t o = static_cast<std::size_t>(x) * 4u;
            d[o + 0u] = lut[s[o + 0u]];
            d[o + 1u] = lut[s[o + 1u]];
            d[o + 2u] = lut[s[o + 2u]];
            d[o + 3u] = FromByte(s[o + 3u]);
        }
    }
    return true;
}

bool LinearFloatToRgba8(const FloatRgbaImage& src, Rgba8Image& dst, const CancelFn& cancelled) {
    dst.width = src.width;
    dst.height = src.height;
    dst.pixels.resize(static_cast<std::size_t>(src.width) * src.height * 4u);
    for (std::uint32_t y = 0; y < src.height; ++y) {
        if (cancelled && cancelled()) return false;
        const float* s = src.pixels.data() + static_cast<std::size_t>(y) * src.width * 4u;
        auto* d = dst.pixels.data() + static_cast<std::size_t>(y) * src.width * 4u;
        for (std::uint32_t x = 0; x < src.width; ++x) {
            const std::size_t o = static_cast<std::size_t>(x) * 4u;
            d[o + 0u] = ToByte(LinearToSrgb(s[o + 0u]));
            d[o + 1u] = ToByte(LinearToSrgb(s[o + 1u]));
            d[o + 2u] = ToByte(LinearToSrgb(s[o + 2u]));
            d[o + 3u] = ToByte(s[o + 3u]);
        }
    }
    return true;
}

// Separable single-pass running-sum box blur in float using double accumulators
// to prevent precision drift on wide rows. Supports independent X/Y wrap modes.
bool BoxBlurPassFloat(
    const std::vector<float>& input,
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t radius,
    bool wrapX,
    bool wrapY,
    std::vector<float>& tmp,
    std::vector<float>& output,
    const CancelFn& cancelled) {
    const std::size_t count = static_cast<std::size_t>(width) * height;
    if (input.size() != count || width == 0u || height == 0u) return false;
    if (radius == 0u) {
        output = input;
        return true;
    }
    tmp.resize(count);
    output.resize(count);
    const int w = static_cast<int>(width);
    const int h = static_cast<int>(height);
    const int r = static_cast<int>(std::min<std::uint32_t>(radius, 512u));
    const double invWin = 1.0 / static_cast<double>(2 * r + 1);

    for (int y = 0; y < h; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * width;
        double sum = 0.0;
        for (int k = -r; k <= r; ++k) {
            sum += static_cast<double>(input[row + static_cast<std::size_t>(SampleIndex(k, w, wrapX))]);
        }
        tmp[row] = static_cast<float>(sum * invWin);
        for (int x = 1; x < w; ++x) {
            const int leave = SampleIndex(x - 1 - r, w, wrapX);
            const int enter = SampleIndex(x + r, w, wrapX);
            sum += static_cast<double>(input[row + static_cast<std::size_t>(enter)]) -
                   static_cast<double>(input[row + static_cast<std::size_t>(leave)]);
            tmp[row + static_cast<std::size_t>(x)] = static_cast<float>(sum * invWin);
        }
    }

    for (int x = 0; x < w; ++x) {
        if (cancelled && cancelled()) return false;
        double sum = 0.0;
        for (int k = -r; k <= r; ++k) {
            const std::size_t sy = static_cast<std::size_t>(SampleIndex(k, h, wrapY));
            sum += static_cast<double>(tmp[sy * width + static_cast<std::size_t>(x)]);
        }
        output[static_cast<std::size_t>(x)] = static_cast<float>(sum * invWin);
        for (int y = 1; y < h; ++y) {
            const std::size_t leave = static_cast<std::size_t>(SampleIndex(y - 1 - r, h, wrapY));
            const std::size_t enter = static_cast<std::size_t>(SampleIndex(y + r, h, wrapY));
            sum += static_cast<double>(tmp[enter * width + static_cast<std::size_t>(x)]) -
                   static_cast<double>(tmp[leave * width + static_cast<std::size_t>(x)]);
            output[static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)] =
                static_cast<float>(sum * invWin);
        }
    }
    return true;
}

// Exact small-kernel separable Gaussian blur for sigma <= 2.5, and 3-pass
// Kovesi/Kutskir box-blur Gaussian approximation for larger sigma (O(W*H)
// independent of radius, true isotropic Gaussian with no square ringing).
bool GaussianBlurFloat(
    const std::vector<float>& input,
    std::uint32_t width,
    std::uint32_t height,
    float sigma,
    bool wrapX,
    bool wrapY,
    std::vector<float>& output,
    const CancelFn& cancelled) {
    const std::size_t count = static_cast<std::size_t>(width) * height;
    if (input.size() != count || width == 0u || height == 0u) return false;
    if (sigma <= 0.1f) {
        output = input;
        return true;
    }

    if (sigma <= 2.5f) {
        const int radius = std::max(1, static_cast<int>(std::ceil(sigma * 2.5f)));
        std::vector<float> kernel(static_cast<std::size_t>(radius * 2 + 1));
        const float inv2Sig2 = 1.0f / (2.0f * sigma * sigma);
        float wSum = 0.0f;
        for (int k = -radius; k <= radius; ++k) {
            const float w = std::exp(-static_cast<float>(k * k) * inv2Sig2);
            kernel[static_cast<std::size_t>(k + radius)] = w;
            wSum += w;
        }
        const float invSum = 1.0f / wSum;
        for (float& w : kernel) w *= invSum;

        std::vector<float> tmp(count);
        output.resize(count);
        const int w = static_cast<int>(width);
        const int h = static_cast<int>(height);

        for (int y = 0; y < h; ++y) {
            if (cancelled && cancelled()) return false;
            const std::size_t row = static_cast<std::size_t>(y) * width;
            for (int x = 0; x < w; ++x) {
                float acc = 0.0f;
                for (int k = -radius; k <= radius; ++k) {
                    const int sx = SampleIndex(x + k, w, wrapX);
                    acc += input[row + static_cast<std::size_t>(sx)] * kernel[static_cast<std::size_t>(k + radius)];
                }
                tmp[row + static_cast<std::size_t>(x)] = acc;
            }
        }
        for (int y = 0; y < h; ++y) {
            if (cancelled && cancelled()) return false;
            const std::size_t row = static_cast<std::size_t>(y) * width;
            for (int x = 0; x < w; ++x) {
                float acc = 0.0f;
                for (int k = -radius; k <= radius; ++k) {
                    const int sy = SampleIndex(y + k, h, wrapY);
                    acc += tmp[static_cast<std::size_t>(sy) * width + static_cast<std::size_t>(x)] *
                           kernel[static_cast<std::size_t>(k + radius)];
                }
                output[row + static_cast<std::size_t>(x)] = acc;
            }
        }
        return true;
    }

    // 3-pass box blur matching target Gaussian variance sigma^2.
    const float clampedSigma = std::min(sigma, 256.0f);
    const float wIdeal = std::sqrt((12.0f * clampedSigma * clampedSigma / 3.0f) + 1.0f);
    int wl = static_cast<int>(std::floor(wIdeal));
    if ((wl & 1) == 0) --wl;
    wl = std::max(1, wl);
    const int wu = wl + 2;
    const float mIdeal = (12.0f * clampedSigma * clampedSigma - 3.0f * static_cast<float>(wl * wl) -
                          12.0f * static_cast<float>(wl) - 9.0f) /
                         static_cast<float>(-4 * wl - 4);
    const int m = static_cast<int>(std::lround(Clamp(mIdeal, 0.0f, 3.0f)));
    const std::array<std::uint32_t, 3> radii = {
        static_cast<std::uint32_t>((0 < m ? wl : wu) / 2),
        static_cast<std::uint32_t>((1 < m ? wl : wu) / 2),
        static_cast<std::uint32_t>((2 < m ? wl : wu) / 2),
    };

    std::vector<float> tmp;
    std::vector<float> ping;
    if (!BoxBlurPassFloat(input, width, height, radii[0], wrapX, wrapY, tmp, ping, cancelled)) return false;
    if (!BoxBlurPassFloat(ping, width, height, radii[1], wrapX, wrapY, tmp, output, cancelled)) return false;
    if (!BoxBlurPassFloat(output, width, height, radii[2], wrapX, wrapY, tmp, ping, cancelled)) return false;
    output = std::move(ping);
    return true;
}

// 5-tap Burt-Adelson separable downsampling (kernel [1, 4, 6, 4, 1] / 16) for RGBA float.
bool DownsampleRgbaHalf(
    const FloatRgbaImage& src,
    bool wrapX,
    bool wrapY,
    FloatRgbaImage& dst,
    const CancelFn& cancelled) {
    const std::uint32_t dw = std::max(1u, (src.width + 1u) / 2u);
    const std::uint32_t dh = std::max(1u, (src.height + 1u) / 2u);
    const int sw = static_cast<int>(src.width);
    const int sh = static_cast<int>(src.height);
    constexpr float kW[5] = {0.0625f, 0.25f, 0.375f, 0.25f, 0.0625f};

    std::vector<float> horiz(static_cast<std::size_t>(dw) * src.height * 4u);
    for (int y = 0; y < sh; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t sRow = static_cast<std::size_t>(y) * src.width;
        const std::size_t hRow = static_cast<std::size_t>(y) * dw;
        for (std::uint32_t dx = 0; dx < dw; ++dx) {
            const int cx = static_cast<int>(dx * 2u);
            float acc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int k = -2; k <= 2; ++k) {
                const int sx = SampleIndex(cx + k, sw, wrapX);
                const float* p = src.pixels.data() + (sRow + static_cast<std::size_t>(sx)) * 4u;
                const float wt = kW[k + 2];
                for (int c = 0; c < 4; ++c) acc[c] += p[c] * wt;
            }
            float* o = horiz.data() + (hRow + dx) * 4u;
            for (int c = 0; c < 4; ++c) o[c] = acc[c];
        }
    }

    dst.width = dw;
    dst.height = dh;
    dst.pixels.resize(static_cast<std::size_t>(dw) * dh * 4u);
    for (std::uint32_t dy = 0; dy < dh; ++dy) {
        if (cancelled && cancelled()) return false;
        const int cy = static_cast<int>(dy * 2u);
        for (std::uint32_t dx = 0; dx < dw; ++dx) {
            float acc[4] = {0.0f, 0.0f, 0.0f, 0.0f};
            for (int k = -2; k <= 2; ++k) {
                const int sy = SampleIndex(cy + k, sh, wrapY);
                const float* p = horiz.data() + (static_cast<std::size_t>(sy) * dw + dx) * 4u;
                const float wt = kW[k + 2];
                for (int c = 0; c < 4; ++c) acc[c] += p[c] * wt;
            }
            float* o = dst.pixels.data() + (static_cast<std::size_t>(dy) * dw + dx) * 4u;
            for (int c = 0; c < 4; ++c) o[c] = acc[c];
        }
    }
    return true;
}

bool UpsampleRgbaTo(
    const FloatRgbaImage& src,
    std::uint32_t dstW,
    std::uint32_t dstH,
    bool wrapX,
    bool wrapY,
    FloatRgbaImage& dst,
    const CancelFn& cancelled) {
    dst.width = dstW;
    dst.height = dstH;
    dst.pixels.resize(static_cast<std::size_t>(dstW) * dstH * 4u);
    const int sw = static_cast<int>(src.width);
    const int sh = static_cast<int>(src.height);
    const float scaleX = static_cast<float>(src.width) / static_cast<float>(dstW);
    const float scaleY = static_cast<float>(src.height) / static_cast<float>(dstH);

    for (std::uint32_t y = 0; y < dstH; ++y) {
        if (cancelled && cancelled()) return false;
        const float fy = (static_cast<float>(y) + 0.5f) * scaleY - 0.5f;
        const int y0 = static_cast<int>(std::floor(fy));
        const float ty = fy - static_cast<float>(y0);
        const int sy0 = SampleIndex(y0, sh, wrapY);
        const int sy1 = SampleIndex(y0 + 1, sh, wrapY);
        const std::size_t r0 = static_cast<std::size_t>(sy0) * src.width;
        const std::size_t r1 = static_cast<std::size_t>(sy1) * src.width;
        for (std::uint32_t x = 0; x < dstW; ++x) {
            const float fx = (static_cast<float>(x) + 0.5f) * scaleX - 0.5f;
            const int x0 = static_cast<int>(std::floor(fx));
            const float tx = fx - static_cast<float>(x0);
            const int sx0 = SampleIndex(x0, sw, wrapX);
            const int sx1 = SampleIndex(x0 + 1, sw, wrapX);
            const float* p00 = src.pixels.data() + (r0 + static_cast<std::size_t>(sx0)) * 4u;
            const float* p10 = src.pixels.data() + (r0 + static_cast<std::size_t>(sx1)) * 4u;
            const float* p01 = src.pixels.data() + (r1 + static_cast<std::size_t>(sx0)) * 4u;
            const float* p11 = src.pixels.data() + (r1 + static_cast<std::size_t>(sx1)) * 4u;
            float* o = dst.pixels.data() + (static_cast<std::size_t>(y) * dstW + x) * 4u;
            for (int c = 0; c < 4; ++c) {
                const float top = p00[c] * (1.0f - tx) + p10[c] * tx;
                const float bot = p01[c] * (1.0f - tx) + p11[c] * tx;
                o[c] = top * (1.0f - ty) + bot * ty;
            }
        }
    }
    return true;
}

bool DownsamplePlaneHalf(
    const FloatPlane& src,
    bool wrapX,
    bool wrapY,
    FloatPlane& dst,
    const CancelFn& cancelled) {
    const std::uint32_t dw = std::max(1u, (src.width + 1u) / 2u);
    const std::uint32_t dh = std::max(1u, (src.height + 1u) / 2u);
    const int sw = static_cast<int>(src.width);
    const int sh = static_cast<int>(src.height);
    constexpr float kW[5] = {0.0625f, 0.25f, 0.375f, 0.25f, 0.0625f};

    std::vector<float> horiz(static_cast<std::size_t>(dw) * src.height);
    for (int y = 0; y < sh; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t sRow = static_cast<std::size_t>(y) * src.width;
        const std::size_t hRow = static_cast<std::size_t>(y) * dw;
        for (std::uint32_t dx = 0; dx < dw; ++dx) {
            const int cx = static_cast<int>(dx * 2u);
            float acc = 0.0f;
            for (int k = -2; k <= 2; ++k) {
                const int sx = SampleIndex(cx + k, sw, wrapX);
                acc += src.data[sRow + static_cast<std::size_t>(sx)] * kW[k + 2];
            }
            horiz[hRow + dx] = acc;
        }
    }

    dst.width = dw;
    dst.height = dh;
    dst.data.resize(static_cast<std::size_t>(dw) * dh);
    for (std::uint32_t dy = 0; dy < dh; ++dy) {
        if (cancelled && cancelled()) return false;
        const int cy = static_cast<int>(dy * 2u);
        for (std::uint32_t dx = 0; dx < dw; ++dx) {
            float acc = 0.0f;
            for (int k = -2; k <= 2; ++k) {
                const int sy = SampleIndex(cy + k, sh, wrapY);
                acc += horiz[static_cast<std::size_t>(sy) * dw + dx] * kW[k + 2];
            }
            dst.data[static_cast<std::size_t>(dy) * dw + dx] = acc;
        }
    }
    return true;
}

inline float SamplePlaneBilinear(
    const FloatPlane& plane,
    float x,
    float y,
    bool wrapX,
    bool wrapY) noexcept {
    const int w = static_cast<int>(plane.width);
    const int h = static_cast<int>(plane.height);
    const int x0 = static_cast<int>(std::floor(x));
    const int y0 = static_cast<int>(std::floor(y));
    const float tx = x - static_cast<float>(x0);
    const float ty = y - static_cast<float>(y0);
    const int sx0 = SampleIndex(x0, w, wrapX);
    const int sx1 = SampleIndex(x0 + 1, w, wrapX);
    const int sy0 = SampleIndex(y0, h, wrapY);
    const int sy1 = SampleIndex(y0 + 1, h, wrapY);
    const float p00 = plane.data[static_cast<std::size_t>(sy0) * plane.width + static_cast<std::size_t>(sx0)];
    const float p10 = plane.data[static_cast<std::size_t>(sy0) * plane.width + static_cast<std::size_t>(sx1)];
    const float p01 = plane.data[static_cast<std::size_t>(sy1) * plane.width + static_cast<std::size_t>(sx0)];
    const float p11 = plane.data[static_cast<std::size_t>(sy1) * plane.width + static_cast<std::size_t>(sx1)];
    const float top = p00 * (1.0f - tx) + p10 * tx;
    const float bot = p01 * (1.0f - tx) + p11 * tx;
    return top * (1.0f - ty) + bot * ty;
}

// Computes perceptual squared RGB difference between two linear RGBA pixels.
inline float SeamColorCost(const float* a, const float* b) noexcept {
    const float dr = a[0] - b[0];
    const float dg = a[1] - b[1];
    const float db = a[2] - b[2];
    const float da = a[3] - b[3];
    // Perceptual weighting in linear space + alpha consistency.
    return 0.299f * dr * dr + 0.587f * dg * dg + 0.114f * db * db + 0.25f * da * da;
}

// Minimum-error vertical seam cut x(y) in [xMin, xMax] for y in [0, H-1].
bool FindVerticalMinSeam(
    const FloatRgbaImage& a,
    const FloatRgbaImage& b,
    std::uint32_t xMin,
    std::uint32_t xMax,
    std::vector<std::uint32_t>& cutX,
    const CancelFn& cancelled) {
    const std::uint32_t h = a.height;
    const std::uint32_t span = xMax - xMin + 1u;
    cutX.assign(h, xMin + span / 2u);
    if (span <= 1u || h == 0u) return true;

    std::vector<float> dpPrev(span, 0.0f);
    std::vector<float> dpCurr(span, 0.0f);
    std::vector<std::int8_t> back(static_cast<std::size_t>(h) * span, 0);
    const float mid = 0.5f * static_cast<float>(span - 1u);
    const float invMid = mid > 0.0f ? 1.0f / mid : 0.0f;

    for (std::uint32_t y = 0; y < h; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t rowOff = static_cast<std::size_t>(y) * a.width;
        for (std::uint32_t s = 0; s < span; ++s) {
            const std::uint32_t x = xMin + s;
            const std::size_t o = (rowOff + x) * 4u;
            const float normPos = (static_cast<float>(s) - mid) * invMid;
            const float cost = SeamColorCost(a.pixels.data() + o, b.pixels.data() + o) +
                               0.0015f * normPos * normPos;
            if (y == 0u) {
                dpCurr[s] = cost;
                back[s] = 0;
            } else {
                float best = dpPrev[s];
                std::int8_t step = 0;
                if (s > 0u && dpPrev[s - 1u] < best) {
                    best = dpPrev[s - 1u];
                    step = -1;
                }
                if (s + 1u < span && dpPrev[s + 1u] < best) {
                    best = dpPrev[s + 1u];
                    step = 1;
                }
                dpCurr[s] = cost + best;
                back[static_cast<std::size_t>(y) * span + s] = step;
            }
        }
        std::swap(dpPrev, dpCurr);
    }

    std::uint32_t bestS = 0u;
    float bestVal = dpPrev[0];
    for (std::uint32_t s = 1u; s < span; ++s) {
        if (dpPrev[s] < bestVal) {
            bestVal = dpPrev[s];
            bestS = s;
        }
    }
    for (std::uint32_t y = h; y-- > 0u;) {
        cutX[y] = xMin + bestS;
        if (y > 0u) {
            const int nextS = static_cast<int>(bestS) + static_cast<int>(back[static_cast<std::size_t>(y) * span + bestS]);
            bestS = static_cast<std::uint32_t>(std::max(0, std::min(static_cast<int>(span) - 1, nextS)));
        }
    }
    return true;
}

// Minimum-error horizontal seam cut y(x) in [yMin, yMax] for x in [0, W-1],
// wrapping smoothly across x = W-1 -> 0 so horizontal seamlessness is preserved.
bool FindHorizontalMinSeamPeriodic(
    const FloatRgbaImage& a,
    const FloatRgbaImage& b,
    std::uint32_t yMin,
    std::uint32_t yMax,
    std::vector<std::uint32_t>& cutY,
    const CancelFn& cancelled) {
    const std::uint32_t w = a.width;
    const std::uint32_t span = yMax - yMin + 1u;
    cutY.assign(w, yMin + span / 2u);
    if (span <= 1u || w == 0u) return true;

    const float mid = 0.5f * static_cast<float>(span - 1u);
    const float invMid = mid > 0.0f ? 1.0f / mid : 0.0f;
    const auto cellCost = [&](std::uint32_t x, std::uint32_t s) noexcept {
        const std::uint32_t y = yMin + s;
        const std::size_t o = (static_cast<std::size_t>(y) * a.width + x) * 4u;
        const float normPos = (static_cast<float>(s) - mid) * invMid;
        return SeamColorCost(a.pixels.data() + o, b.pixels.data() + o) + 0.0015f * normPos * normPos;
    };

    // Pass 1: unconstrained DP to choose a low-cost periodic anchor at x = 0.
    std::vector<float> dpPrev(span, 0.0f);
    std::vector<float> dpCurr(span, 0.0f);
    for (std::uint32_t x = 0; x < w; ++x) {
        if (cancelled && cancelled()) return false;
        for (std::uint32_t s = 0; s < span; ++s) {
            const float c = cellCost(x, s);
            if (x == 0u) {
                dpCurr[s] = c;
            } else {
                float best = dpPrev[s];
                if (s > 0u) best = std::min(best, dpPrev[s - 1u]);
                if (s + 1u < span) best = std::min(best, dpPrev[s + 1u]);
                dpCurr[s] = c + best;
            }
        }
        std::swap(dpPrev, dpCurr);
    }
    std::uint32_t anchorS = 0u;
    for (std::uint32_t s = 1u; s < span; ++s) {
        if (dpPrev[s] < dpPrev[anchorS]) anchorS = s;
    }

    // Pass 2: circular DP starting at x = 0 pinned to anchorS and ending within anchorS +/- 1.
    constexpr float kInf = 1e30f;
    std::fill(dpPrev.begin(), dpPrev.end(), kInf);
    dpPrev[anchorS] = cellCost(0u, anchorS);
    std::vector<std::int8_t> back(static_cast<std::size_t>(w) * span, 0);

    for (std::uint32_t x = 1u; x < w; ++x) {
        if (cancelled && cancelled()) return false;
        for (std::uint32_t s = 0; s < span; ++s) {
            float best = dpPrev[s];
            std::int8_t step = 0;
            if (s > 0u && dpPrev[s - 1u] < best) {
                best = dpPrev[s - 1u];
                step = -1;
            }
            if (s + 1u < span && dpPrev[s + 1u] < best) {
                best = dpPrev[s + 1u];
                step = 1;
            }
            dpCurr[s] = (best < kInf * 0.5f) ? (cellCost(x, s) + best) : kInf;
            back[static_cast<std::size_t>(x) * span + s] = step;
        }
        std::swap(dpPrev, dpCurr);
    }

    std::uint32_t bestS = anchorS;
    float bestVal = dpPrev[anchorS];
    if (anchorS > 0u && dpPrev[anchorS - 1u] < bestVal) {
        bestVal = dpPrev[anchorS - 1u];
        bestS = anchorS - 1u;
    }
    if (anchorS + 1u < span && dpPrev[anchorS + 1u] < bestVal) {
        bestS = anchorS + 1u;
    }

    for (std::uint32_t x = w; x-- > 0u;) {
        cutY[x] = yMin + bestS;
        if (x > 0u) {
            const int nextS = static_cast<int>(bestS) + static_cast<int>(back[static_cast<std::size_t>(x) * span + bestS]);
            bestS = static_cast<std::uint32_t>(std::max(0, std::min(static_cast<int>(span) - 1, nextS)));
        }
    }
    return true;
}

// Burt-Adelson Multiband Laplacian Pyramid Blend between A (where mask=1) and
// B (where mask=0). Guarantees mask=0 along the seamless boundary edges at every
// pyramid level so the periodic seam of B stays 100% intact.
bool MultibandBlend(
    const FloatRgbaImage& a,
    const FloatRgbaImage& b,
    const FloatPlane& mask,
    int levels,
    bool wrapAX,
    bool wrapAY,
    bool wrapBX,
    bool wrapBY,
    bool zeroLeftRightMask,
    bool zeroTopBottomMask,
    FloatRgbaImage& out,
    const CancelFn& cancelled) {
    levels = std::max(1, levels);
    std::vector<FloatRgbaImage> gpA(static_cast<std::size_t>(levels));
    std::vector<FloatRgbaImage> gpB(static_cast<std::size_t>(levels));
    std::vector<FloatPlane> gpM(static_cast<std::size_t>(levels));
    gpA[0] = a;
    gpB[0] = b;
    gpM[0] = mask;

    // Slight pre-feather on level 0 mask (sigma = 0.85) prevents 1px hard aliasing
    // along the DP cut while staying crisp enough to prevent ghosting.
    {
        std::vector<float> smoothed;
        if (!GaussianBlurFloat(gpM[0].data, gpM[0].width, gpM[0].height, 0.85f,
                               wrapBX, wrapBY, smoothed, cancelled)) return false;
        gpM[0].data = std::move(smoothed);
    }

    const auto enforceMaskBorders = [&](FloatPlane& m) {
        if (zeroLeftRightMask && m.width >= 2u) {
            for (std::uint32_t y = 0; y < m.height; ++y) {
                m.data[static_cast<std::size_t>(y) * m.width] = 0.0f;
                m.data[static_cast<std::size_t>(y) * m.width + (m.width - 1u)] = 0.0f;
            }
        }
        if (zeroTopBottomMask && m.height >= 2u) {
            for (std::uint32_t x = 0; x < m.width; ++x) {
                m.data[x] = 0.0f;
                m.data[static_cast<std::size_t>(m.height - 1u) * m.width + x] = 0.0f;
            }
        }
    };
    enforceMaskBorders(gpM[0]);

    int actualLevels = 1;
    for (int l = 1; l < levels; ++l) {
        if (gpA[static_cast<std::size_t>(l - 1)].width < 6u ||
            gpA[static_cast<std::size_t>(l - 1)].height < 6u) break;
        if (!DownsampleRgbaHalf(gpA[static_cast<std::size_t>(l - 1)], wrapAX, wrapAY,
                                gpA[static_cast<std::size_t>(l)], cancelled)) return false;
        if (!DownsampleRgbaHalf(gpB[static_cast<std::size_t>(l - 1)], wrapBX, wrapBY,
                                gpB[static_cast<std::size_t>(l)], cancelled)) return false;
        if (!DownsamplePlaneHalf(gpM[static_cast<std::size_t>(l - 1)], wrapBX, wrapBY,
                                 gpM[static_cast<std::size_t>(l)], cancelled)) return false;
        enforceMaskBorders(gpM[static_cast<std::size_t>(l)]);
        actualLevels = l + 1;
    }

    // Build blended Laplacian pyramid from coarsest level upward.
    FloatRgbaImage accum;
    const int top = actualLevels - 1;
    accum.width = gpA[static_cast<std::size_t>(top)].width;
    accum.height = gpA[static_cast<std::size_t>(top)].height;
    accum.pixels.resize(gpA[static_cast<std::size_t>(top)].pixels.size());
    {
        const auto& ca = gpA[static_cast<std::size_t>(top)];
        const auto& cb = gpB[static_cast<std::size_t>(top)];
        const auto& cm = gpM[static_cast<std::size_t>(top)];
        const std::size_t n = static_cast<std::size_t>(accum.width) * accum.height;
        for (std::size_t i = 0; i < n; ++i) {
            const float m = Clamp01(cm.data[i]);
            const float invM = 1.0f - m;
            const std::size_t o = i * 4u;
            for (int c = 0; c < 4; ++c) {
                accum.pixels[o + static_cast<std::size_t>(c)] =
                    ca.pixels[o + static_cast<std::size_t>(c)] * m +
                    cb.pixels[o + static_cast<std::size_t>(c)] * invM;
            }
        }
    }

    FloatRgbaImage upA, upB, upAccum;
    for (int l = top - 1; l >= 0; --l) {
        const auto& ca = gpA[static_cast<std::size_t>(l)];
        const auto& cb = gpB[static_cast<std::size_t>(l)];
        const auto& cm = gpM[static_cast<std::size_t>(l)];
        if (!UpsampleRgbaTo(gpA[static_cast<std::size_t>(l + 1)], ca.width, ca.height,
                            wrapAX, wrapAY, upA, cancelled)) return false;
        if (!UpsampleRgbaTo(gpB[static_cast<std::size_t>(l + 1)], cb.width, cb.height,
                            wrapBX, wrapBY, upB, cancelled)) return false;
        if (!UpsampleRgbaTo(accum, ca.width, ca.height,
                            wrapBX, wrapBY, upAccum, cancelled)) return false;

        accum.width = ca.width;
        accum.height = ca.height;
        accum.pixels.resize(ca.pixels.size());
        const std::size_t n = static_cast<std::size_t>(ca.width) * ca.height;
        for (std::size_t i = 0; i < n; ++i) {
            if ((i & 4095u) == 0u && cancelled && cancelled()) return false;
            const float m = Clamp01(cm.data[i]);
            const float invM = 1.0f - m;
            const std::size_t o = i * 4u;
            for (int c = 0; c < 4; ++c) {
                const float lapA = ca.pixels[o + static_cast<std::size_t>(c)] -
                                   upA.pixels[o + static_cast<std::size_t>(c)];
                const float lapB = cb.pixels[o + static_cast<std::size_t>(c)] -
                                   upB.pixels[o + static_cast<std::size_t>(c)];
                accum.pixels[o + static_cast<std::size_t>(c)] =
                    upAccum.pixels[o + static_cast<std::size_t>(c)] + lapA * m + lapB * invM;
            }
        }
    }

    for (float& v : accum.pixels) v = Clamp01(v);
    out = std::move(accum);
    return true;
}

// Upgraded Seamless: 2-pass separable half-offset + DP minimum-error seam cut +
// Burt-Adelson multiband Laplacian pyramid blending in linear float space.
// Preserves exact resolution (zero stretching/resampling blur), eliminates
// double-vision ghosting, and guarantees X & Y edge continuity.
bool ApplySeamlessLinear(
    FloatRgbaImage& img,
    float blendPercent,
    const CancelFn& cancelled) {
    if (img.Empty()) return false;
    const float pct = Clamp(blendPercent, 0.0f, 45.0f) / 100.0f;
    if (pct <= 0.0001f || img.width < 8u || img.height < 8u) return true;

    const std::uint32_t w = img.width;
    const std::uint32_t h = img.height;

    // Pass 1: Horizontal seamlessness (shift X by W/2 so outer left/right are seamless,
    // cover center seam at X = W/2 with unshifted original via DP cut + multiband blend).
    {
        const std::uint32_t halfW = w / 2u;
        const std::uint32_t band = std::max<std::uint32_t>(
            2u, std::min<std::uint32_t>(halfW > 2u ? halfW - 2u : 1u,
                                        static_cast<std::uint32_t>(std::lround(static_cast<float>(w) * pct))));
        FloatRgbaImage shifted;
        shifted.width = w;
        shifted.height = h;
        shifted.pixels.resize(img.pixels.size());
        for (std::uint32_t y = 0; y < h; ++y) {
            if (cancelled && cancelled()) return false;
            const std::size_t row = static_cast<std::size_t>(y) * w;
            for (std::uint32_t x = 0; x < w; ++x) {
                const std::uint32_t sx = (x + halfW) % w;
                std::copy_n(img.pixels.data() + (row + sx) * 4u, 4u,
                            shifted.pixels.data() + (row + x) * 4u);
            }
        }

        const std::uint32_t leftMin = halfW - band;
        const std::uint32_t leftMax = halfW - 1u;
        const std::uint32_t rightMin = halfW;
        const std::uint32_t rightMax = std::min(w - 2u, halfW + band - 1u);
        std::vector<std::uint32_t> cutL, cutR;
        if (!FindVerticalMinSeam(img, shifted, leftMin, leftMax, cutL, cancelled)) return false;
        if (!FindVerticalMinSeam(img, shifted, rightMin, rightMax, cutR, cancelled)) return false;

        FloatPlane mask{w, h, std::vector<float>(static_cast<std::size_t>(w) * h, 0.0f)};
        for (std::uint32_t y = 0; y < h; ++y) {
            const std::size_t row = static_cast<std::size_t>(y) * w;
            const std::uint32_t xl = cutL[y];
            const std::uint32_t xr = cutR[y];
            for (std::uint32_t x = xl; x <= xr; ++x) {
                mask.data[row + x] = 1.0f;
            }
        }

        const int levels = std::max(2, std::min(6, static_cast<int>(std::floor(std::log2(static_cast<float>(band)))) + 1));
        FloatRgbaImage blended;
        if (!MultibandBlend(img, shifted, mask, levels,
                            /*wrapAX=*/false, /*wrapAY=*/false,
                            /*wrapBX=*/true, /*wrapBY=*/false,
                            /*zeroLeftRightMask=*/true, /*zeroTopBottomMask=*/false,
                            blended, cancelled)) return false;
        img = std::move(blended);
    }

    // Pass 2: Vertical seamlessness on the horizontally-seamless image (wrapping X everywhere).
    {
        const std::uint32_t halfH = h / 2u;
        const std::uint32_t band = std::max<std::uint32_t>(
            2u, std::min<std::uint32_t>(halfH > 2u ? halfH - 2u : 1u,
                                        static_cast<std::uint32_t>(std::lround(static_cast<float>(h) * pct))));
        FloatRgbaImage shifted;
        shifted.width = w;
        shifted.height = h;
        shifted.pixels.resize(img.pixels.size());
        for (std::uint32_t y = 0; y < h; ++y) {
            if (cancelled && cancelled()) return false;
            const std::uint32_t sy = (y + halfH) % h;
            std::copy_n(img.pixels.data() + static_cast<std::size_t>(sy) * w * 4u,
                        static_cast<std::size_t>(w) * 4u,
                        shifted.pixels.data() + static_cast<std::size_t>(y) * w * 4u);
        }

        const std::uint32_t topMin = halfH - band;
        const std::uint32_t topMax = halfH - 1u;
        const std::uint32_t botMin = halfH;
        const std::uint32_t botMax = std::min(h - 2u, halfH + band - 1u);
        std::vector<std::uint32_t> cutT, cutB;
        if (!FindHorizontalMinSeamPeriodic(img, shifted, topMin, topMax, cutT, cancelled)) return false;
        if (!FindHorizontalMinSeamPeriodic(img, shifted, botMin, botMax, cutB, cancelled)) return false;

        FloatPlane mask{w, h, std::vector<float>(static_cast<std::size_t>(w) * h, 0.0f)};
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::uint32_t yt = cutT[x];
            const std::uint32_t yb = cutB[x];
            for (std::uint32_t y = yt; y <= yb; ++y) {
                mask.data[static_cast<std::size_t>(y) * w + x] = 1.0f;
            }
        }

        const int levels = std::max(2, std::min(6, static_cast<int>(std::floor(std::log2(static_cast<float>(band)))) + 1));
        FloatRgbaImage blended;
        if (!MultibandBlend(img, shifted, mask, levels,
                            /*wrapAX=*/true, /*wrapAY=*/false,
                            /*wrapBX=*/true, /*wrapBY=*/true,
                            /*zeroLeftRightMask=*/false, /*zeroTopBottomMask=*/true,
                            blended, cancelled)) return false;
        img = std::move(blended);
    }

    return true;
}

// Upgraded Delight: Linear-space, log-domain Retinex illumination estimation with
// outlier-robust Gaussian illumination field, soft highlight roll-off (chromaticity
// preserving), and luminance-only Gaussian unsharp detail recovery.
bool ApplyDelightLinear(
    FloatRgbaImage& image,
    const Params& params,
    bool tileWrap,
    const CancelFn& cancelled) {
    if (!params.delightEnabled || image.Empty()) return true;
    const std::uint32_t w = image.width;
    const std::uint32_t h = image.height;
    const std::size_t count = static_cast<std::size_t>(w) * h;

    // 1. Compute log-luminance in linear light.
    std::vector<float> logLuma(count);
    double sumLog = 0.0;
    for (std::uint32_t y = 0; y < h; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * w;
        for (std::uint32_t x = 0; x < w; ++x) {
            const float* p = image.pixels.data() + (row + x) * 4u;
            const float yLin = 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2];
            const float ll = std::log(std::max(1e-4f, yLin));
            logLuma[row + x] = ll;
            sumLog += static_cast<double>(ll);
        }
    }
    const float meanLog = static_cast<float>(sumLog / static_cast<double>(std::max<std::size_t>(1u, count)));

    // 2. Softly damp extreme specular/pinhole outliers before blurring so bright
    // glints or tiny dark holes do not cause dark/bright halos around themselves.
    std::vector<float> clampedLog(count);
    for (std::size_t i = 0; i < count; ++i) {
        const float d = logLuma[i] - meanLog;
        clampedLog[i] = meanLog + std::tanh(d * 0.45f) * 2.2222f;
    }

    // 3. Multi-scale Gaussian illumination field (large scale + medium edge-damped scale).
    const float sigmaLarge = std::max(1.0f, static_cast<float>(params.delightRadius) * 0.55f);
    std::vector<float> illumLarge;
    if (!GaussianBlurFloat(clampedLog, w, h, sigmaLarge, tileWrap, tileWrap, illumLarge, cancelled)) return false;

    const float sigmaMid = std::max(1.0f, sigmaLarge * 0.40f);
    std::vector<float> illumMid;
    if (!GaussianBlurFloat(clampedLog, w, h, sigmaMid, tileWrap, tileWrap, illumMid, cancelled)) return false;

    // Local variance of clampedLog at mid scale tells us where strong intrinsic
    // albedo edges live; in flat/shadow-ramp areas we trust illumMid more, near
    // sharp albedo jumps we favor the smoother illumLarge to suppress halos.
    std::vector<float> sqDiff(count);
    for (std::size_t i = 0; i < count; ++i) {
        const float d = clampedLog[i] - illumMid[i];
        sqDiff[i] = d * d;
    }
    std::vector<float> localVar;
    if (!GaussianBlurFloat(sqDiff, w, h, sigmaMid, tileWrap, tileWrap, localVar, cancelled)) return false;

    const float shadow = Clamp01(params.delightShadowStrength);
    const float highlight = Clamp01(params.delightHighlightStrength);

    for (std::uint32_t y = 0; y < h; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * w;
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::size_t i = row + x;
            // Edge-adaptive illumination estimate: low variance -> tracks mid scale;
            // high variance (sharp albedo edges) -> relies on large scale (anti-halo).
            const float edgeWeight = localVar[i] / (localVar[i] + 0.12f);
            const float illum = illumLarge[i] * (0.65f + 0.35f * edgeWeight) +
                                illumMid[i] * (0.35f * (1.0f - edgeWeight));
            const float delta = illum - meanLog;
            const float strength = (delta < 0.0f) ? shadow : highlight;
            const float logGain = Clamp(-delta * strength, -2.5f, 2.5f);
            const float gain = std::exp(logGain);

            float* p = image.pixels.data() + i * 4u;
            // Chromaticity-preserving scaling with smooth highlight knee above 0.90
            // to prevent harsh channel clipping / hue shifts.
            float r = p[0] * gain;
            float g = p[1] * gain;
            float b = p[2] * gain;
            const float maxC = std::max({r, g, b});
            if (maxC > 0.90f) {
                const float compressed = 0.90f + 0.10f * std::tanh((maxC - 0.90f) * 5.0f);
                const float s = compressed / maxC;
                r *= s;
                g *= s;
                b *= s;
            }
            p[0] = Clamp01(r);
            p[1] = Clamp01(g);
            p[2] = Clamp01(b);
            // Alpha p[3] is preserved untouched.
        }
    }

    // 4. Chromaticity-preserving Gaussian unsharp mask on linear luminance.
    const float sharpen = Clamp(params.delightSharpen, 0.0f, 2.0f);
    if (sharpen <= 0.001f || w < 3u || h < 3u) return true;

    std::vector<float> yLin(count);
    for (std::size_t i = 0; i < count; ++i) {
        const float* p = image.pixels.data() + i * 4u;
        yLin[i] = 0.2126f * p[0] + 0.7152f * p[1] + 0.0722f * p[2];
    }
    std::vector<float> yBlur;
    if (!GaussianBlurFloat(yLin, w, h, 1.15f, tileWrap, tileWrap, yBlur, cancelled)) return false;

    for (std::uint32_t y = 0; y < h; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * w;
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::size_t i = row + x;
            const float baseY = yLin[i];
            const float detail = baseY - yBlur[i];
            const float targetY = Clamp01(baseY + detail * sharpen * 1.6f);
            float* p = image.pixels.data() + i * 4u;
            if (baseY > 1e-4f) {
                const float scale = Clamp(targetY / baseY, 0.25f, 3.0f);
                p[0] = Clamp01(p[0] * scale);
                p[1] = Clamp01(p[1] * scale);
                p[2] = Clamp01(p[2] * scale);
            } else {
                const float add = std::max(0.0f, targetY - baseY);
                p[0] = Clamp01(p[0] + add);
                p[1] = Clamp01(p[1] + add);
                p[2] = Clamp01(p[2] + add);
            }
        }
    }
    return true;
}

bool BuildContinuousLumaFromRgba8(
    const Rgba8View& source,
    FloatPlane& luma,
    const CancelFn& cancelled) {
    luma.width = source.width;
    luma.height = source.height;
    luma.data.resize(static_cast<std::size_t>(source.width) * source.height);
    for (std::uint32_t y = 0; y < source.height; ++y) {
        if (cancelled && cancelled()) return false;
        const auto* row = source.pixels + static_cast<std::size_t>(y) * source.strideBytes;
        float* dst = luma.data.data() + static_cast<std::size_t>(y) * source.width;
        for (std::uint32_t x = 0; x < source.width; ++x) {
            dst[x] = SrgbBytesToPerceptualLuma(row + static_cast<std::size_t>(x) * 4u);
        }
    }
    return true;
}

bool BuildContinuousLumaFromLinear(
    const FloatRgbaImage& source,
    FloatPlane& luma,
    const CancelFn& cancelled) {
    luma.width = source.width;
    luma.height = source.height;
    luma.data.resize(static_cast<std::size_t>(source.width) * source.height);
    for (std::uint32_t y = 0; y < source.height; ++y) {
        if (cancelled && cancelled()) return false;
        const float* row = source.pixels.data() + static_cast<std::size_t>(y) * source.width * 4u;
        float* dst = luma.data.data() + static_cast<std::size_t>(y) * source.width;
        for (std::uint32_t x = 0; x < source.width; ++x) {
            const float* p = row + static_cast<std::size_t>(x) * 4u;
            const float sr = LinearToSrgb(p[0]);
            const float sg = LinearToSrgb(p[1]);
            const float sb = LinearToSrgb(p[2]);
            dst[x] = 0.2126f * sr + 0.7152f * sg + 0.0722f * sb;
        }
    }
    return true;
}

bool BuildHeightFloat(
    const FloatPlane& luma,
    const Params& params,
    FloatPlane& heightField,
    const CancelFn& cancelled) {
    heightField.width = luma.width;
    heightField.height = luma.height;
    heightField.data.resize(luma.data.size());
    const float contrast = std::max(0.0f, params.heightContrast);
    const float brightness = Clamp(params.heightBrightness, -1.0f, 1.0f);
    for (std::uint32_t y = 0; y < luma.height; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * luma.width;
        for (std::uint32_t x = 0; x < luma.width; ++x) {
            float v = (luma.data[row + x] - 0.5f) * contrast + 0.5f + brightness;
            v = Clamp01(v);
            if (params.heightInvert) v = 1.0f - v;
            heightField.data[row + x] = v;
        }
    }
    return true;
}

// Compute 3x3 rotationally-isotropic Scharr derivative (dh/dx, dh/dy) in pixel units.
// Divisor 32 normalizes the kernel so a unit slope h(x) = x yields dx = 1.0.
inline void SampleScharrGradient(
    const FloatPlane& plane,
    int x,
    int y,
    bool wrap,
    float& dx,
    float& dy) noexcept {
    const int w = static_cast<int>(plane.width);
    const int h = static_cast<int>(plane.height);
    const int xm1 = SampleIndex(x - 1, w, wrap);
    const int xp1 = SampleIndex(x + 1, w, wrap);
    const int ym1 = SampleIndex(y - 1, h, wrap);
    const int yp1 = SampleIndex(y + 1, h, wrap);

    const std::size_t r0 = static_cast<std::size_t>(ym1) * plane.width;
    const std::size_t r1 = static_cast<std::size_t>(y) * plane.width;
    const std::size_t r2 = static_cast<std::size_t>(yp1) * plane.width;

    const float tl = plane.data[r0 + static_cast<std::size_t>(xm1)];
    const float t  = plane.data[r0 + static_cast<std::size_t>(x)];
    const float tr = plane.data[r0 + static_cast<std::size_t>(xp1)];
    const float l  = plane.data[r1 + static_cast<std::size_t>(xm1)];
    const float r  = plane.data[r1 + static_cast<std::size_t>(xp1)];
    const float bl = plane.data[r2 + static_cast<std::size_t>(xm1)];
    const float b  = plane.data[r2 + static_cast<std::size_t>(x)];
    const float br = plane.data[r2 + static_cast<std::size_t>(xp1)];

    constexpr float kInv32 = 1.0f / 32.0f;
    dx = ((3.0f * tr + 10.0f * r + 3.0f * br) - (3.0f * tl + 10.0f * l + 3.0f * bl)) * kInv32;
    dy = ((3.0f * bl + 10.0f * b + 3.0f * br) - (3.0f * tl + 10.0f * t + 3.0f * tr)) * kInv32;
}

// Upgraded Normal Map:
// - Full 32-bit float intermediate computation (eliminates 8-bit slope stepping).
// - NormalFilter::Sobel uses a 4-octave Multi-Scale Gaussian Pyramid + Scharr
//   rotationally-isotropic gradient fusion (combines fine micro-detail, medium
//   bevels, and large macro-volume with minimal noise and angular error).
// - NormalFilter::Simple uses crisp float central-difference gradient.
// - Toroidal wrapping when seamlessEnabled is active.
bool GenerateNormalFloat(
    const FloatPlane& luma,
    const Params& params,
    bool tileWrap,
    Rgba8Image& out,
    const CancelFn& cancelled) {
    const std::uint32_t w = luma.width;
    const std::uint32_t h = luma.height;
    const std::size_t count = static_cast<std::size_t>(w) * h;

    // Optional unsharp micro-detail enhancement in float (no 8-bit clipping halos).
    FloatPlane fineSource = luma;
    if (params.normalSharpen && w >= 3u && h >= 3u) {
        std::vector<float> blurred;
        if (!GaussianBlurFloat(luma.data, w, h, 1.0f, tileWrap, tileWrap, blurred, cancelled)) return false;
        for (std::size_t i = 0; i < count; ++i) {
            fineSource.data[i] = Clamp01(luma.data[i] + (luma.data[i] - blurred[i]) * 1.25f);
        }
    }

    out.width = w;
    out.height = h;
    out.pixels.resize(count * 4u);
    const float strength = std::max(0.001f, params.normalStrength);

    if (params.normalFilter == NormalFilter::Simple) {
        const int iw = static_cast<int>(w);
        const int ih = static_cast<int>(h);
        for (int y = 0; y < ih; ++y) {
            if (cancelled && cancelled()) return false;
            const std::size_t row = static_cast<std::size_t>(y) * w;
            const std::size_t ym1 = static_cast<std::size_t>(SampleIndex(y - 1, ih, tileWrap)) * w;
            const std::size_t yp1 = static_cast<std::size_t>(SampleIndex(y + 1, ih, tileWrap)) * w;
            for (int x = 0; x < iw; ++x) {
                const std::size_t xm1 = static_cast<std::size_t>(SampleIndex(x - 1, iw, tileWrap));
                const std::size_t xp1 = static_cast<std::size_t>(SampleIndex(x + 1, iw, tileWrap));
                const float dx = (fineSource.data[row + xp1] - fineSource.data[row + xm1]) * strength;
                const float dy = (fineSource.data[yp1 + static_cast<std::size_t>(x)] -
                                  fineSource.data[ym1 + static_cast<std::size_t>(x)]) * strength;
                float nx = -dx, ny = -dy, nz = 1.0f;
                const float inv = 1.0f / std::sqrt(nx * nx + ny * ny + nz * nz);
                nx *= inv; ny *= inv; nz *= inv;
                if (params.invertNormalX) nx = -nx;
                if (params.invertNormalY) ny = -ny;
                const std::size_t o = (row + static_cast<std::size_t>(x)) * 4u;
                out.pixels[o + 0u] = ToByte(nx * 0.5f + 0.5f);
                out.pixels[o + 1u] = ToByte(ny * 0.5f + 0.5f);
                out.pixels[o + 2u] = ToByte(nz * 0.5f + 0.5f);
                out.pixels[o + 3u] = 255u;
            }
        }
        return true;
    }

    // Multi-scale Scharr pyramid (4 octaves):
    // Octave 0: fine full-res (fineSource)
    // Octave 1: smoothed full-res (sigma = 1.35 px)
    // Octave 2: 2x downsampled pyramid (captures 3..6 px bevels/mortar)
    // Octave 3: 4x downsampled pyramid (captures 8..16 px macro form)
    FloatPlane oct1{w, h, {}};
    if (!GaussianBlurFloat(luma.data, w, h, 1.35f, tileWrap, tileWrap, oct1.data, cancelled)) return false;

    const bool useOct2 = (w >= 8u && h >= 8u);
    const bool useOct3 = (w >= 16u && h >= 16u);
    FloatPlane oct2, oct3;
    FloatPlane oct2Dx, oct2Dy, oct3Dx, oct3Dy;

    const auto buildLevelGradients = [&](const FloatPlane& lvl, FloatPlane& gx, FloatPlane& gy) -> bool {
        gx.width = lvl.width; gx.height = lvl.height; gx.data.resize(lvl.data.size());
        gy.width = lvl.width; gy.height = lvl.height; gy.data.resize(lvl.data.size());
        const int lw = static_cast<int>(lvl.width);
        const int lh = static_cast<int>(lvl.height);
        for (int y = 0; y < lh; ++y) {
            if (cancelled && cancelled()) return false;
            const std::size_t row = static_cast<std::size_t>(y) * lvl.width;
            for (int x = 0; x < lw; ++x) {
                float dx = 0.0f, dy = 0.0f;
                SampleScharrGradient(lvl, x, y, tileWrap, dx, dy);
                gx.data[row + static_cast<std::size_t>(x)] = dx;
                gy.data[row + static_cast<std::size_t>(x)] = dy;
            }
        }
        return true;
    };

    if (useOct2) {
        if (!DownsamplePlaneHalf(luma, tileWrap, tileWrap, oct2, cancelled)) return false;
        if (!buildLevelGradients(oct2, oct2Dx, oct2Dy)) return false;
    }
    if (useOct3) {
        if (!DownsamplePlaneHalf(oct2, tileWrap, tileWrap, oct3, cancelled)) return false;
        if (!buildLevelGradients(oct3, oct3Dx, oct3Dy)) return false;
    }

    // Frequency weights sum to 1.0 so uniform slopes keep calibrated strength,
    // while multi-scale structures gain strong 3D volume without 1px noise dominance.
    float w0 = params.normalSharpen ? 0.56f : 0.36f;
    float w1 = params.normalSharpen ? 0.24f : 0.30f;
    float w2 = useOct2 ? (params.normalSharpen ? 0.13f : 0.22f) : 0.0f;
    float w3 = useOct3 ? (params.normalSharpen ? 0.07f : 0.12f) : 0.0f;
    const float wNorm = 1.0f / (w0 + w1 + w2 + w3);
    w0 *= wNorm; w1 *= wNorm; w2 *= wNorm; w3 *= wNorm;

    // 8.0f matches the intuitive response of the legacy Sobel normalStrength slider.
    const float gain = 8.0f * strength;
    const float scaleX2 = useOct2 ? static_cast<float>(oct2.width) / static_cast<float>(w) : 0.0f;
    const float scaleY2 = useOct2 ? static_cast<float>(oct2.height) / static_cast<float>(h) : 0.0f;
    const float scaleX3 = useOct3 ? static_cast<float>(oct3.width) / static_cast<float>(w) : 0.0f;
    const float scaleY3 = useOct3 ? static_cast<float>(oct3.height) / static_cast<float>(h) : 0.0f;

    const int iw = static_cast<int>(w);
    const int ih = static_cast<int>(h);
    for (int y = 0; y < ih; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * w;
        const float fy2 = (static_cast<float>(y) + 0.5f) * scaleY2 - 0.5f;
        const float fy3 = (static_cast<float>(y) + 0.5f) * scaleY3 - 0.5f;
        for (int x = 0; x < iw; ++x) {
            float dx0 = 0.0f, dy0 = 0.0f;
            float dx1 = 0.0f, dy1 = 0.0f;
            SampleScharrGradient(fineSource, x, y, tileWrap, dx0, dy0);
            SampleScharrGradient(oct1, x, y, tileWrap, dx1, dy1);

            float dx = dx0 * w0 + dx1 * w1;
            float dy = dy0 * w0 + dy1 * w1;

            if (useOct2) {
                const float fx2 = (static_cast<float>(x) + 0.5f) * scaleX2 - 0.5f;
                // Coarse-level derivatives represent larger physical spans (2x/4x),
                // giving strong macro relief without over-steepening micro noise.
                dx += SamplePlaneBilinear(oct2Dx, fx2, fy2, tileWrap, tileWrap) * (w2 * 0.85f);
                dy += SamplePlaneBilinear(oct2Dy, fx2, fy2, tileWrap, tileWrap) * (w2 * 0.85f);
            }
            if (useOct3) {
                const float fx3 = (static_cast<float>(x) + 0.5f) * scaleX3 - 0.5f;
                dx += SamplePlaneBilinear(oct3Dx, fx3, fy3, tileWrap, tileWrap) * (w3 * 0.70f);
                dy += SamplePlaneBilinear(oct3Dy, fx3, fy3, tileWrap, tileWrap) * (w3 * 0.70f);
            }

            float nx = -dx * gain;
            float ny = -dy * gain;
            float nz = 1.0f;
            const float inv = 1.0f / std::sqrt(nx * nx + ny * ny + nz * nz);
            nx *= inv; ny *= inv; nz *= inv;
            if (params.invertNormalX) nx = -nx;
            if (params.invertNormalY) ny = -ny;

            const std::size_t o = (row + static_cast<std::size_t>(x)) * 4u;
            out.pixels[o + 0u] = ToByte(nx * 0.5f + 0.5f);
            out.pixels[o + 1u] = ToByte(ny * 0.5f + 0.5f);
            out.pixels[o + 2u] = ToByte(nz * 0.5f + 0.5f);
            out.pixels[o + 3u] = 255u;
        }
    }
    return true;
}

// Upgraded Roughness: continuous float luminance + multi-scale local surface
// standard deviation (microfacet roughness proxy) + user bias/detail controls.
bool GenerateRoughnessFloat(
    const FloatPlane& luma,
    const Params& params,
    bool tileWrap,
    Gray8Image& out,
    const CancelFn& cancelled) {
    const std::uint32_t w = luma.width;
    const std::uint32_t h = luma.height;
    const std::size_t count = static_cast<std::size_t>(w) * h;

    // Compute multi-scale local standard deviation of surface luminance (fine + medium).
    std::vector<float> meanFine, meanMid, sq(count), sqFine, sqMid;
    for (std::size_t i = 0; i < count; ++i) sq[i] = luma.data[i] * luma.data[i];

    if (!GaussianBlurFloat(luma.data, w, h, 1.5f, tileWrap, tileWrap, meanFine, cancelled)) return false;
    if (!GaussianBlurFloat(sq, w, h, 1.5f, tileWrap, tileWrap, sqFine, cancelled)) return false;

    const float detailWeight = Clamp(params.roughnessDetail, 0.0f, 2.0f);
    const bool computeMid = (w >= 8u && h >= 8u);
    if (computeMid) {
        if (!GaussianBlurFloat(luma.data, w, h, 4.0f, tileWrap, tileWrap, meanMid, cancelled)) return false;
        if (!GaussianBlurFloat(sq, w, h, 4.0f, tileWrap, tileWrap, sqMid, cancelled)) return false;
    }

    out.width = w;
    out.height = h;
    out.uniform = false;
    out.uniformValue = 0u;
    out.pixels.resize(count);
    const float bias = Clamp(params.roughnessBias, -1.0f, 1.0f);
    // Subtle physically-grounded baseline micro-roughness even when detailWeight == 0,
    // plus full responsive boost from the user's roughnessDetail slider.
    const float microGain = 0.35f + detailWeight * 1.15f;

    for (std::uint32_t y = 0; y < h; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * w;
        for (std::uint32_t x = 0; x < w; ++x) {
            const std::size_t i = row + x;
            const float lum = luma.data[i];
            float v = params.roughnessInvertLuma ? (1.0f - lum) : lum;
            const float varFine = std::max(0.0f, sqFine[i] - meanFine[i] * meanFine[i]);
            float microStd = std::sqrt(varFine);
            if (computeMid) {
                const float varMid = std::max(0.0f, sqMid[i] - meanMid[i] * meanMid[i]);
                microStd = 0.65f * microStd + 0.35f * std::sqrt(varMid);
            }
            v += microStd * microGain;
            out.pixels[i] = ToByte(v + bias);
        }
    }
    return true;
}

// Upgraded Metallic: opt-in (uniform 0 when disabled). When enabled, computes a
// float chroma-aware metallic score (penalizing vivid non-metallic dielectric hues
// like foliage/paint while allowing neutral metals and warm gold/copper/brass),
// lightly denoised and mapped via smooth Hermite transition.
bool GenerateMetallicFloat(
    const FloatPlane& luma,
    const Rgba8View* rawSrgb,
    const FloatRgbaImage* linearRgb,
    const Params& params,
    bool tileWrap,
    Gray8Image& out,
    const CancelFn& cancelled) {
    const std::uint32_t w = luma.width;
    const std::uint32_t h = luma.height;
    out.width = w;
    out.height = h;
    out.pixels.clear();
    out.uniformValue = 0u;
    if (!params.inferMetallic) {
        out.uniform = true;
        return true;
    }

    const std::size_t count = static_cast<std::size_t>(w) * h;
    std::vector<float> score(count);

    for (std::uint32_t y = 0; y < h; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * w;
        for (std::uint32_t x = 0; x < w; ++x) {
            float r = 0.0f, g = 0.0f, b = 0.0f;
            if (linearRgb && !linearRgb->Empty()) {
                const float* p = linearRgb->pixels.data() + (row + x) * 4u;
                r = LinearToSrgb(p[0]);
                g = LinearToSrgb(p[1]);
                b = LinearToSrgb(p[2]);
            } else if (rawSrgb) {
                const auto* p = rawSrgb->pixels + static_cast<std::size_t>(y) * rawSrgb->strideBytes +
                                static_cast<std::size_t>(x) * 4u;
                r = FromByte(p[0]);
                g = FromByte(p[1]);
                b = FromByte(p[2]);
            }
            const float cMax = std::max({r, g, b});
            const float cMin = std::min({r, g, b});
            const float delta = cMax - cMin;
            const float sat = (cMax > 1e-4f) ? (delta / cMax) : 0.0f;

            // Compute hue in degrees [0, 360) only when saturated.
            float warmMetalAllowance = 0.0f;
            if (delta > 1e-4f) {
                float hue = 0.0f;
                if (cMax == r) {
                    hue = 60.0f * std::fmod((g - b) / delta + 6.0f, 6.0f);
                } else if (cMax == g) {
                    hue = 60.0f * ((b - r) / delta + 2.0f);
                } else {
                    hue = 60.0f * ((r - g) / delta + 4.0f);
                }
                // Gold / brass / copper occupy roughly 15..62 degrees.
                const float lo = Smoothstep(10.0f, 22.0f, hue);
                const float hi = 1.0f - Smoothstep(52.0f, 68.0f, hue);
                warmMetalAllowance = lo * hi;
            }

            // Attenuate strongly saturated non-warm dielectric colors (blue/green/purple/red paint),
            // leaving grayscale/silver/steel and warm gold/copper/brass intact.
            const float dielectricPenalty = Smoothstep(0.28f, 0.72f, sat) * (1.0f - 0.85f * warmMetalAllowance);
            score[row + x] = luma.data[row + x] * (1.0f - 0.65f * dielectricPenalty);
        }
    }

    // Light Gaussian denoise removes isolated 1px speckles in metallic mask.
    std::vector<float> smoothScore;
    if (!GaussianBlurFloat(score, w, h, 0.85f, tileWrap, tileWrap, smoothScore, cancelled)) return false;

    out.uniform = false;
    out.pixels.resize(count);
    const float threshold = Clamp01(params.metallicThreshold);
    const float transition = std::max(0.001f, std::min(0.5f, params.metallicTransition));
    const float lo = threshold - transition;
    const float hi = threshold + transition;

    for (std::size_t i = 0; i < count; ++i) {
        out.pixels[i] = ToByte(Smoothstep(lo, hi, smoothScore[i]));
    }
    return true;
}

// Upgraded AO: 8-Direction Mipmapped Horizon-Based Heightfield Ambient Occlusion (HBAO)
// fused with smooth Gaussian micro-cavity, computed in full 32-bit float with toroidal
// wrap support when Seamless is active.
bool GenerateAoHbaoFloat(
    const FloatPlane& heightField,
    const Params& params,
    bool tileWrap,
    Gray8Image& out,
    const CancelFn& cancelled) {
    const std::uint32_t w = heightField.width;
    const std::uint32_t h = heightField.height;
    const std::size_t count = static_cast<std::size_t>(w) * h;

    const float radiusPx = std::max(1.0f, static_cast<float>(std::min<std::uint32_t>(params.aoRadius, 64u)));

    // Build 2x and 4x height mips for cache-friendly, alias-free wide-radius horizon marching.
    const bool hasMip1 = (w >= 8u && h >= 8u);
    const bool hasMip2 = (w >= 16u && h >= 16u);
    FloatPlane mip1, mip2;
    if (hasMip1 && !DownsamplePlaneHalf(heightField, tileWrap, tileWrap, mip1, cancelled)) return false;
    if (hasMip2 && !DownsamplePlaneHalf(mip1, tileWrap, tileWrap, mip2, cancelled)) return false;

    // Smooth Gaussian cavity complement (captures tight sub-radius creases cleanly).
    std::vector<float> gaussBlur;
    if (!GaussianBlurFloat(heightField.data, w, h, std::max(0.75f, radiusPx * 0.65f),
                           tileWrap, tileWrap, gaussBlur, cancelled)) return false;

    out.width = w;
    out.height = h;
    out.uniform = false;
    out.uniformValue = 0u;
    out.pixels.resize(count);

    const float strength = Clamp(params.aoStrength, 0.0f, 4.0f);
    const float power = Clamp(params.aoPower, 0.05f, 8.0f);

    // 8 evenly spaced horizon directions.
    constexpr float kDiag = 0.70710678f;
    constexpr std::array<std::pair<float, float>, 8> kDirs = {{
        { 1.0f,  0.0f},
        { kDiag, kDiag},
        { 0.0f,  1.0f},
        {-kDiag, kDiag},
        {-1.0f,  0.0f},
        {-kDiag,-kDiag},
        { 0.0f, -1.0f},
        { kDiag,-kDiag},
    }};

    // 5 exponentially spaced march distances from 1px out to ~2.4 * aoRadius.
    const float maxReach = std::max(2.0f, radiusPx * 2.4f);
    constexpr int kSteps = 5;
    std::array<float, kSteps> stepDist{};
    std::array<float, kSteps> stepAtten{};
    for (int s = 0; s < kSteps; ++s) {
        const float t = static_cast<float>(s + 1) / static_cast<float>(kSteps);
        const float dist = std::max(1.0f, maxReach * (t * t));
        stepDist[static_cast<std::size_t>(s)] = dist;
        const float ratio = dist / (maxReach * 1.15f);
        stepAtten[static_cast<std::size_t>(s)] = std::max(0.0f, 1.0f - ratio * ratio);
    }

    // Physical height-to-pixel elevation ratio calibrated to aoRadius so steeper
    // relief produces realistic hemisphere horizon angles.
    const float heightScale = std::max(3.0f, radiusPx * 2.2f);
    const float scaleX1 = hasMip1 ? static_cast<float>(mip1.width) / static_cast<float>(w) : 0.0f;
    const float scaleY1 = hasMip1 ? static_cast<float>(mip1.height) / static_cast<float>(h) : 0.0f;
    const float scaleX2 = hasMip2 ? static_cast<float>(mip2.width) / static_cast<float>(w) : 0.0f;
    const float scaleY2 = hasMip2 ? static_cast<float>(mip2.height) / static_cast<float>(h) : 0.0f;

    const auto sampleHeightAt = [&](float fx, float fy, float dist) noexcept -> float {
        if (hasMip2 && dist >= 8.0f) {
            return SamplePlaneBilinear(mip2, (fx + 0.5f) * scaleX2 - 0.5f,
                                       (fy + 0.5f) * scaleY2 - 0.5f, tileWrap, tileWrap);
        }
        if (hasMip1 && dist >= 3.5f) {
            return SamplePlaneBilinear(mip1, (fx + 0.5f) * scaleX1 - 0.5f,
                                       (fy + 0.5f) * scaleY1 - 0.5f, tileWrap, tileWrap);
        }
        return SamplePlaneBilinear(heightField, fx, fy, tileWrap, tileWrap);
    };

    const int iw = static_cast<int>(w);
    const int ih = static_cast<int>(h);
    for (int y = 0; y < ih; ++y) {
        if (cancelled && cancelled()) return false;
        const std::size_t row = static_cast<std::size_t>(y) * w;
        const float fy = static_cast<float>(y);
        for (int x = 0; x < iw; ++x) {
            const std::size_t i = row + static_cast<std::size_t>(x);
            const float h0 = heightField.data[i];
            const float fx = static_cast<float>(x);

            float dirOcclusionSum = 0.0f;
            for (const auto& dir : kDirs) {
                float maxSinH = 0.0f;
                for (int s = 0; s < kSteps; ++s) {
                    const float dist = stepDist[static_cast<std::size_t>(s)];
                    const float hs = sampleHeightAt(fx + dir.first * dist, fy + dir.second * dist, dist);
                    const float dh = (hs - h0) * heightScale;
                    if (dh > 1e-6f) {
                        const float sinH = (dh / std::sqrt(dh * dh + dist * dist)) *
                                           stepAtten[static_cast<std::size_t>(s)];
                        if (sinH > maxSinH) maxSinH = sinH;
                    }
                }
                dirOcclusionSum += maxSinH;
            }

            const float hbaoOcc = dirOcclusionSum * (1.0f / 8.0f);
            const float cavity = std::max(0.0f, gaussBlur[i] - h0);
            const float combinedOcc = 0.78f * hbaoOcc + 0.55f * cavity;
            const float ao = Clamp01(1.0f - combinedOcc * strength);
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
        p.heightContrast = 1.3f; p.roughnessBias = 10.0f / 255.0f; p.roughnessDetail = 0.45f;
        p.aoRadius = 6u; p.aoPower = 1.5f;
        break;
    case Preset::Organic:
        p.delightEnabled = true; p.delightRadius = 40u; p.delightShadowStrength = 0.5f;
        p.delightHighlightStrength = 0.2f; p.delightSharpen = 0.0f;
        p.normalStrength = 1.2f; p.normalFilter = NormalFilter::Simple;
        p.heightContrast = 0.9f; p.roughnessBias = 30.0f / 255.0f; p.roughnessDetail = 0.25f;
        p.aoRadius = 3u; p.aoPower = 0.8f;
        break;
    case Preset::Metal:
        p.normalStrength = 1.0f; p.normalFilter = NormalFilter::Sobel; p.normalSharpen = true;
        p.roughnessBias = -30.0f / 255.0f; p.roughnessDetail = 0.15f;
        p.inferMetallic = true; p.metallicThreshold = 0.45f;
        p.metallicTransition = 0.15f; p.aoRadius = 4u; p.aoPower = 1.0f;
        break;
    case Preset::Ground:
        p.seamlessEnabled = true; p.seamlessBlendPercent = 20.0f;
        p.delightEnabled = true; p.delightRadius = 100u; p.delightShadowStrength = 0.8f;
        p.delightHighlightStrength = 0.2f; p.delightSharpen = 0.4f;
        p.normalStrength = 1.8f; p.normalFilter = NormalFilter::Sobel;
        p.heightContrast = 1.2f; p.roughnessBias = 15.0f / 255.0f; p.roughnessDetail = 0.40f;
        p.aoRadius = 5u; p.aoPower = 1.2f;
        break;
    case Preset::Smooth:
        p.delightSharpen = 0.0f; p.normalStrength = 0.5f; p.normalFilter = NormalFilter::Simple;
        p.heightContrast = 0.7f; p.roughnessBias = -40.0f / 255.0f; p.roughnessDetail = 0.0f;
        p.aoRadius = 4u; p.aoPower = 0.5f;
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

    const bool hasPreprocess = params.seamlessEnabled || params.delightEnabled;
    const bool tileWrap = params.seamlessEnabled;

    FloatRgbaImage linearProcessed;
    if (hasPreprocess) {
        if (!Rgba8ViewToLinearFloat(baseColor, linearProcessed, cancelled)) return false;
        if (params.seamlessEnabled) {
            if (!ApplySeamlessLinear(linearProcessed, params.seamlessBlendPercent, cancelled)) return false;
        }
        if (params.delightEnabled) {
            if (!ApplyDelightLinear(linearProcessed, params, tileWrap, cancelled)) return false;
        }
        if (Any(requested & Map::Diffuse)) {
            if (!LinearFloatToRgba8(linearProcessed, out.diffuse, cancelled)) return false;
        }
    } else if (Any(requested & Map::Diffuse)) {
        // Default preprocessing remains bit-for-bit lossless.
        if (!CopySource(baseColor, out.diffuse, cancelled)) return false;
    }

    const bool needsDerived = Any(requested & (Map::Height | Map::Normal | Map::Roughness | Map::Metallic | Map::Ao));
    if (!needsDerived) return !(cancelled && cancelled());

    FloatPlane luma;
    if (hasPreprocess) {
        if (!BuildContinuousLumaFromLinear(linearProcessed, luma, cancelled)) return false;
    } else {
        if (!BuildContinuousLumaFromRgba8(baseColor, luma, cancelled)) return false;
    }

    const bool needsHeight = Any(requested & (Map::Height | Map::Ao));
    FloatPlane heightField;
    if (needsHeight && !BuildHeightFloat(luma, params, heightField, cancelled)) return false;

    if (Any(requested & Map::Normal) &&
        !GenerateNormalFloat(luma, params, tileWrap, out.normal, cancelled)) return false;
    if (Any(requested & Map::Roughness) &&
        !GenerateRoughnessFloat(luma, params, tileWrap, out.roughness, cancelled)) return false;
    if (Any(requested & Map::Metallic) &&
        !GenerateMetallicFloat(luma, hasPreprocess ? nullptr : &baseColor,
                               hasPreprocess ? &linearProcessed : nullptr,
                               params, tileWrap, out.metallic, cancelled)) return false;
    if (Any(requested & Map::Ao) &&
        !GenerateAoHbaoFloat(heightField, params, tileWrap, out.ao, cancelled)) return false;
    if (Any(requested & Map::Height)) {
        out.height.width = heightField.width;
        out.height.height = heightField.height;
        out.height.uniform = false;
        out.height.uniformValue = 0u;
        out.height.pixels.resize(heightField.data.size());
        for (std::size_t i = 0; i < heightField.data.size(); ++i) {
            out.height.pixels[i] = ToByte(heightField.data[i]);
        }
    }
    return !(cancelled && cancelled());
}

} // namespace qiewer::preview::pbr
