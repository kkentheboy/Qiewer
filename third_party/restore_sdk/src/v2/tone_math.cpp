#include "v2/tone_math.h"

#include <opencv2/imgproc.hpp>

#include <xtensor/xadapt.hpp>
#include <xtensor/xmath.hpp>
#include <xtensor/xoperation.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

namespace restore::v2 {
namespace {

float linspace100(std::size_t i, std::size_t n) {
    if (n <= 1U) return 0.0f;
    // np.linspace(0,100,n,dtype=float32) computes the grid in double and
    // stores float32 values.
    return static_cast<float>(100.0 * static_cast<double>(i) /
                              static_cast<double>(n - 1U));
}

float numpyInterpUniform4096(float x, const std::vector<float>& lut) {
    const std::size_t n = lut.size();
    if (n == 0U) return 0.0f;
    if (n == 1U) return lut.front();
    const float first = 0.0f;
    const float last = 100.0f;
    if (x <= first) return lut.front();
    if (x >= last) return lut.back();

    // np.interp returns float64 even for float32 xp/fp.  Find the same
    // right-side interval on the float32 linspace, perform interpolation in
    // double, then cast back because Python immediately astype(float32).
    std::size_t i = static_cast<std::size_t>(std::floor(
        static_cast<double>(x) * static_cast<double>(n - 1U) / 100.0));
    i = std::min(i, n - 2U);
    while (i + 1U < n - 1U && x >= linspace100(i + 1U, n)) ++i;
    while (i > 0U && x < linspace100(i, n)) --i;

    const double x0 = static_cast<double>(linspace100(i, n));
    const double x1 = static_cast<double>(linspace100(i + 1U, n));
    const double y0 = static_cast<double>(lut[i]);
    const double y1 = static_cast<double>(lut[i + 1U]);
    const double f = (static_cast<double>(x) - x0) / std::max(x1 - x0, 1.0e-12);
    return static_cast<float>(y0 + (y1 - y0) * f);
}

void applyLargeUniformLutFloat32(const cv::Mat& low,
                                 const std::vector<float>& lut,
                                 cv::Mat& mapped) {
    CV_Assert(low.type() == CV_32F);
    const int n = static_cast<int>(lut.size());
    CV_Assert(n >= 2);
    mapped.create(low.size(), CV_32F);
    const float scale = static_cast<float>(static_cast<double>(n - 1) / 100.0);
    cv::parallel_for_(cv::Range(0, low.rows), [&](const cv::Range& r) {
        for (int y = r.start; y < r.end; ++y) {
            const float* src = low.ptr<float>(y);
            float* dst = mapped.ptr<float>(y);
            for (int x = 0; x < low.cols; ++x) {
                // Mirrors Python large-image path exactly: clip -> float32
                // multiply -> floor/int32 -> float32 fraction -> float32 blend.
                const float cl = std::min(100.0f, std::max(0.0f, src[x]));
                const float z = cl * scale;
                int i = static_cast<int>(std::floor(z));
                i = std::min(i, n - 2);
                const float f = static_cast<float>(z - static_cast<float>(i));
                dst[x] = static_cast<float>(lut[static_cast<std::size_t>(i)] +
                    (lut[static_cast<std::size_t>(i + 1)] - lut[static_cast<std::size_t>(i)]) * f);
            }
        }
    });
}

} // namespace

cv::Mat guidedFilterExact(const cv::Mat& guide,
                          const cv::Mat& src,
                          int radius,
                          float eps) {
    CV_Assert(guide.type() == CV_32F && src.type() == CV_32F);
    CV_Assert(guide.size() == src.size());
    radius = std::max(0, radius);
    const cv::Size k(2 * radius + 1, 2 * radius + 1);

    const bool sameInput = guide.data == src.data && guide.step == src.step &&
                           guide.rows == src.rows && guide.cols == src.cols &&
                           guide.type() == src.type();

    // The >4 MP Tone path calls guidedFilterExact(L, L, ...). Specialize only
    // that literal same-matrix case. Its guide*guide and guide*src products are
    // identical, as are meanI/meanP and meanGG/meanGS. Keep the same float32
    // formula, but compute the shared facts once. The (a,b) means are filtered
    // as a two-channel image so both channels still receive the same box kernel
    // and border semantics in one traversal.
    if (sameInput) {
        cv::Mat gg(guide.size(), CV_32F);
        cv::parallel_for_(cv::Range(0, guide.rows), [&](const cv::Range& r) {
            for (int y = r.start; y < r.end; ++y) {
                const float* g = guide.ptr<float>(y);
                float* q = gg.ptr<float>(y);
                for (int x = 0; x < guide.cols; ++x) q[x] = g[x] * g[x];
            }
        });

        cv::Mat meanI, meanGG;
        cv::boxFilter(guide, meanI, -1, k, cv::Point(-1,-1), true, cv::BORDER_REFLECT);
        cv::boxFilter(gg, meanGG, -1, k, cv::Point(-1,-1), true, cv::BORDER_REFLECT);

        cv::Mat ab(guide.size(), CV_32FC2);
        cv::parallel_for_(cv::Range(0, guide.rows), [&](const cv::Range& r) {
            for (int y = r.start; y < r.end; ++y) {
                const float* mi = meanI.ptr<float>(y);
                const float* mgg = meanGG.ptr<float>(y);
                cv::Vec2f* dst = ab.ptr<cv::Vec2f>(y);
                for (int x = 0; x < guide.cols; ++x) {
                    const float mean = mi[x];
                    const float varRaw = mgg[x] - mean * mean;
                    const float var = varRaw < 0.0f ? 0.0f : varRaw;
                    const float a = varRaw / (var + eps);
                    dst[x][0] = a;
                    dst[x][1] = mean - a * mean;
                }
            }
        });

        cv::Mat meanAB;
        cv::boxFilter(ab, meanAB, -1, k, cv::Point(-1,-1), true, cv::BORDER_REFLECT);
        cv::Mat out(guide.size(), CV_32F);
        cv::parallel_for_(cv::Range(0, guide.rows), [&](const cv::Range& r) {
            for (int y = r.start; y < r.end; ++y) {
                const float* g = guide.ptr<float>(y);
                const cv::Vec2f* mab = meanAB.ptr<cv::Vec2f>(y);
                float* dst = out.ptr<float>(y);
                for (int x = 0; x < guide.cols; ++x)
                    dst[x] = mab[x][0] * g[x] + mab[x][1];
            }
        });
        return out;
    }

    cv::Mat gs = guide.isContinuous() ? guide : guide.clone();
    cv::Mat ps = src.isContinuous() ? src : src.clone();
    const std::array<std::size_t,2> shape{
        static_cast<std::size_t>(guide.rows), static_cast<std::size_t>(guide.cols)};
    auto gx = xt::adapt(gs.ptr<float>(), gs.total(), xt::no_ownership(), shape);
    auto px = xt::adapt(ps.ptr<float>(), ps.total(), xt::no_ownership(), shape);

    // Python: gg=guide*guide; gs=guide*src. Keep NumPy-style pointwise
    // arithmetic in xtensor and OpenCV only for the box filters themselves.
    cv::Mat gg(guide.size(), CV_32F), gip(guide.size(), CV_32F);
    auto ggx = xt::adapt(gg.ptr<float>(), gg.total(), xt::no_ownership(), shape);
    auto gipx = xt::adapt(gip.ptr<float>(), gip.total(), xt::no_ownership(), shape);
    ggx = gx * gx;
    gipx = gx * px;

    cv::Mat meanI, meanP, meanGG, meanGS;
    cv::boxFilter(guide, meanI, -1, k, cv::Point(-1,-1), true, cv::BORDER_REFLECT);
    cv::boxFilter(src,   meanP, -1, k, cv::Point(-1,-1), true, cv::BORDER_REFLECT);
    cv::boxFilter(gg, meanGG, -1, k, cv::Point(-1,-1), true, cv::BORDER_REFLECT);
    cv::boxFilter(gip, meanGS, -1, k, cv::Point(-1,-1), true, cv::BORDER_REFLECT);

    cv::Mat a(guide.size(),CV_32F), b(guide.size(),CV_32F);
    auto mix = xt::adapt(meanI.ptr<float>(), meanI.total(), xt::no_ownership(), shape);
    auto mpx = xt::adapt(meanP.ptr<float>(), meanP.total(), xt::no_ownership(), shape);
    auto mggx = xt::adapt(meanGG.ptr<float>(), meanGG.total(), xt::no_ownership(), shape);
    auto mgsx = xt::adapt(meanGS.ptr<float>(), meanGS.total(), xt::no_ownership(), shape);
    auto ax = xt::adapt(a.ptr<float>(), a.total(), xt::no_ownership(), shape);
    auto bx = xt::adapt(b.ptr<float>(), b.total(), xt::no_ownership(), shape);
    const auto var_raw = mggx - mix * mix;
    const auto var = xt::where(var_raw < 0.0f, 0.0f, var_raw);
    const auto cov = mgsx - mix * mpx;
    ax = cov / (var + eps);
    bx = mpx - ax * mix;

    cv::Mat meanA, meanB;
    cv::boxFilter(a, meanA, -1, k, cv::Point(-1,-1), true, cv::BORDER_REFLECT);
    cv::boxFilter(b, meanB, -1, k, cv::Point(-1,-1), true, cv::BORDER_REFLECT);
    cv::Mat out(guide.size(),CV_32F);
    auto max = xt::adapt(meanA.ptr<float>(), meanA.total(), xt::no_ownership(), shape);
    auto mbx = xt::adapt(meanB.ptr<float>(), meanB.total(), xt::no_ownership(), shape);
    auto ox = xt::adapt(out.ptr<float>(), out.total(), xt::no_ownership(), shape);
    ox = max * gx + mbx;
    return out;
}

cv::Mat applyArchToneTarget(const cv::Mat& full_L,
                            const std::vector<float>& lut) {
    CV_Assert(full_L.type() == CV_32F);
    CV_Assert(lut.size() >= 2U);

    const int max_dim = std::max(full_L.rows, full_L.cols);
    // Python round() uses ties-to-even; nearbyint under the default FE_TONEAREST
    // reproduces that behavior for this positive scalar.
    const int radius = std::clamp(
        static_cast<int>(std::nearbyint(0.0045 * static_cast<double>(max_dim))),
        5, 10);

    cv::Mat low;
    if (full_L.total() > 4000000U) {
        // Python large path: native L* guide and eps scaled by 100^2.
        low = guidedFilterExact(full_L, full_L, radius, 9.0f);
    } else {
        // Python normal path: (L/100) guide, original L* source, eps=.0009.
        cv::Mat guide = full_L * 0.01f;
        low = guidedFilterExact(guide, full_L, radius, 0.0009f);
    }

    cv::Mat mapped(full_L.size(), CV_32F);
    if (full_L.total() > 4000000U) {
        applyLargeUniformLutFloat32(low, lut, mapped);
    } else {
        cv::parallel_for_(cv::Range(0, low.rows), [&](const cv::Range& r) {
            for (int y = r.start; y < r.end; ++y) {
                const float* src = low.ptr<float>(y);
                float* dst = mapped.ptr<float>(y);
                for (int x = 0; x < low.cols; ++x)
                    dst[x] = numpyInterpUniform4096(src[x], lut);
            }
        });
    }

    // NumPy array semantics for:
    // detail = L-low
    // endpoint_keep = .88 + .12*minimum(smoothstep(1,8,mapped), 1-smoothstep(94,99,mapped))
    // clip(mapped + detail*endpoint_keep, 0, 100)
    cv::Mat Ls = full_L.isContinuous() ? full_L : full_L.clone();
    cv::Mat lows = low.isContinuous() ? low : low.clone();
    cv::Mat maps = mapped.isContinuous() ? mapped : mapped.clone();
    const std::array<std::size_t,2> shape{
        static_cast<std::size_t>(full_L.rows), static_cast<std::size_t>(full_L.cols)};
    auto Lx = xt::adapt(Ls.ptr<float>(), Ls.total(), xt::no_ownership(), shape);
    auto lowx = xt::adapt(lows.ptr<float>(), lows.total(), xt::no_ownership(), shape);
    auto mx = xt::adapt(maps.ptr<float>(), maps.total(), xt::no_ownership(), shape);

    const auto t1raw = (mx - 1.0f) / 7.0f;
    const auto t1 = xt::where(t1raw < 0.0f, 0.0f, xt::where(t1raw > 1.0f, 1.0f, t1raw));
    const auto s1 = t1 * t1 * (3.0f - 2.0f * t1);
    const auto t2raw = (mx - 94.0f) / 5.0f;
    const auto t2 = xt::where(t2raw < 0.0f, 0.0f, xt::where(t2raw > 1.0f, 1.0f, t2raw));
    const auto s2 = t2 * t2 * (3.0f - 2.0f * t2);
    const auto endpoint = 0.88f + 0.12f * xt::minimum(s1, 1.0f - s2);
    const auto raw = mx + (Lx - lowx) * endpoint;
    mx = xt::where(raw < 0.0f, 0.0f, xt::where(raw > 100.0f, 100.0f, raw));

    if (maps.data != mapped.data) maps.copyTo(mapped);
    return mapped;
}

} // namespace restore::v2
