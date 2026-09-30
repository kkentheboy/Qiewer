#include "numpy_compat.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>

namespace restore::npcompat {
namespace {

constexpr std::size_t kPairwiseBlockSize = 128;

float pairwiseSumFloat32(const float* a, std::size_t n) noexcept {
    if (n < 8) {
        // NumPy starts at -0.0 so a reduction containing only -0 preserves sign.
        float res = -0.0f;
        for (std::size_t i = 0; i < n; ++i) res += a[i];
        return res;
    }
    if (n <= kPairwiseBlockSize) {
        float r[8] = {a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7]};
        std::size_t i = 8;
        const std::size_t blockEnd = n - (n % 8);
        for (; i < blockEnd; i += 8) {
            r[0] += a[i + 0];
            r[1] += a[i + 1];
            r[2] += a[i + 2];
            r[3] += a[i + 3];
            r[4] += a[i + 4];
            r[5] += a[i + 5];
            r[6] += a[i + 6];
            r[7] += a[i + 7];
        }
        float res = ((r[0] + r[1]) + (r[2] + r[3])) +
                    ((r[4] + r[5]) + (r[6] + r[7]));
        for (; i < n; ++i) res += a[i];
        return res;
    }

    std::size_t n2 = n / 2;
    n2 -= n2 % 8;
    return pairwiseSumFloat32(a, n2) + pairwiseSumFloat32(a + n2, n - n2);
}

} // namespace

float clip(float x, float lo, float hi) noexcept {
    // NumPy applies the lower comparison first and the upper comparison second.
    // Therefore lo > hi maps every finite input to hi. NaN remains NaN.
    if (x < lo) x = lo;
    if (x > hi) x = hi;
    return x;
}

float percentile(std::vector<float> values, double q) {
    if (!(q >= 0.0 && q <= 100.0))
        throw std::domain_error("NumPy percentile q must be in [0,100]");
    if (values.empty())
        throw std::domain_error("NumPy percentile on empty input");
    for (float v : values)
        if (std::isnan(v)) return std::numeric_limits<float>::quiet_NaN();

    const double pos = (q / 100.0) * static_cast<double>(values.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(std::floor(pos));
    const std::size_t hi = static_cast<std::size_t>(std::ceil(pos));

    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(lo), values.end());
    const float vlo = values[lo];
    if (hi == lo) return vlo;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(hi), values.end());
    const float vhi = values[hi];

    // NumPy 2.x preserves float32 dtype for float32 percentile input. Position
    // selection is float64, then the interpolation is rounded back to float32.
    const float f = static_cast<float>(pos - static_cast<double>(lo));
    return static_cast<float>(vlo + (vhi - vlo) * f);
}

double percentileVectorQ64(std::vector<float> values, double q) {
    if (!(q >= 0.0 && q <= 100.0))
        throw std::domain_error("NumPy percentile q must be in [0,100]");
    if (values.empty())
        throw std::domain_error("NumPy percentile on empty input");
    for (float v : values)
        if (std::isnan(v)) return std::numeric_limits<double>::quiet_NaN();

    const double pos = (q / 100.0) * static_cast<double>(values.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(std::floor(pos));
    const std::size_t hi = static_cast<std::size_t>(std::ceil(pos));
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(lo), values.end());
    const double vlo = static_cast<double>(values[lo]);
    if (hi == lo) return vlo;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(hi), values.end());
    const double vhi = static_cast<double>(values[hi]);
    const double f = pos - static_cast<double>(lo);
    return vlo + (vhi - vlo) * f;
}

std::vector<double> percentilesVectorQ64(std::vector<float> values,
                                                 const double* qs,
                                                 std::size_t count) {
    if (count != 0 && qs == nullptr)
        throw std::invalid_argument("NumPy percentile q array is null");
    std::vector<double> out(count);
    if (count == 0) return out;
    for (std::size_t i = 0; i < count; ++i) {
        if (!(qs[i] >= 0.0 && qs[i] <= 100.0))
            throw std::domain_error("NumPy percentile q must be in [0,100]");
    }
    if (values.empty())
        throw std::domain_error("NumPy percentile on empty input");
    for (float v : values) {
        if (std::isnan(v)) {
            std::fill(out.begin(), out.end(), std::numeric_limits<double>::quiet_NaN());
            return out;
        }
    }
    struct Query { std::size_t lo; std::size_t hi; double f; };
    std::vector<Query> query(count);
    std::vector<std::size_t> ranks;
    ranks.reserve(count * 2);
    for (std::size_t i = 0; i < count; ++i) {
        const double pos = (qs[i] / 100.0) * static_cast<double>(values.size() - 1);
        const std::size_t lo = static_cast<std::size_t>(std::floor(pos));
        const std::size_t hi = static_cast<std::size_t>(std::ceil(pos));
        query[i] = Query{lo, hi, pos - static_cast<double>(lo)};
        ranks.push_back(lo);
        if (hi != lo) ranks.push_back(hi);
    }
    std::sort(ranks.begin(), ranks.end());
    ranks.erase(std::unique(ranks.begin(), ranks.end()), ranks.end());
    struct Work { std::size_t first; std::size_t last; std::size_t qfirst; std::size_t qlast; };
    std::vector<Work> work;
    work.reserve(ranks.size());
    work.push_back(Work{0, values.size(), 0, ranks.size()});
    while (!work.empty()) {
        const Work w = work.back();
        work.pop_back();
        if (w.qfirst >= w.qlast) continue;
        const std::size_t qm = w.qfirst + (w.qlast - w.qfirst) / 2;
        const std::size_t rank = ranks[qm];
        std::nth_element(values.begin() + static_cast<std::ptrdiff_t>(w.first),
                         values.begin() + static_cast<std::ptrdiff_t>(rank),
                         values.begin() + static_cast<std::ptrdiff_t>(w.last));
        if (w.qfirst < qm) work.push_back(Work{w.first, rank, w.qfirst, qm});
        if (qm + 1 < w.qlast) work.push_back(Work{rank + 1, w.last, qm + 1, w.qlast});
    }
    for (std::size_t i = 0; i < count; ++i) {
        const double vlo = static_cast<double>(values[query[i].lo]);
        if (query[i].hi == query[i].lo) { out[i] = vlo; continue; }
        const double vhi = static_cast<double>(values[query[i].hi]);
        out[i] = vlo + (vhi - vlo) * query[i].f;
    }
    return out;
}

float median(std::vector<float> values) {
    if (values.empty()) return std::numeric_limits<float>::quiet_NaN();
    for (float v : values)
        if (std::isnan(v)) return std::numeric_limits<float>::quiet_NaN();
    const std::size_t n = values.size();
    auto mid = values.begin() + static_cast<std::ptrdiff_t>(n / 2);
    std::nth_element(values.begin(), mid, values.end());
    const float hi = *mid;
    if ((n & 1U) != 0U) return hi;
    const float lo = *std::max_element(values.begin(), mid);
    return static_cast<float>((lo + hi) * 0.5f);
}

float sumFloat32(const float* values, std::size_t n) noexcept {
    if (values == nullptr && n != 0) return std::numeric_limits<float>::quiet_NaN();
    return pairwiseSumFloat32(values, n);
}

float rintEven(float x) noexcept {
    if (!std::isfinite(x)) return x;
    const float fl = std::floor(x);
    const float frac = x - fl;
    float out;
    if (frac < 0.5f) out = fl;
    else if (frac > 0.5f) out = fl + 1.0f;
    else {
        const auto base = static_cast<long long>(fl);
        out = (base & 1LL) ? (fl + 1.0f) : fl;
    }
    if (out == 0.0f) return std::copysign(0.0f, x);
    return out;
}

std::int64_t roundEven(double x) noexcept {
    if (!std::isfinite(x)) return 0;
    const double fl = std::floor(x);
    const double frac = x - fl;
    if (frac < 0.5) return static_cast<std::int64_t>(fl);
    if (frac > 0.5) return static_cast<std::int64_t>(fl + 1.0);
    const auto base = static_cast<std::int64_t>(fl);
    return (base & 1LL) ? base + 1 : base;
}

std::uint8_t uint8Cast(float x) noexcept {
    // np.asarray(x, float32).astype(uint8): truncate toward zero, then wrap
    // modulo 256. NumPy currently maps non-finite float32 casts to zero.
    if (!std::isfinite(x)) return 0;
    const double t = std::trunc(static_cast<double>(x));
    double m = std::fmod(t, 256.0);
    if (m < 0.0) m += 256.0;
    return static_cast<std::uint8_t>(m);
}

std::uint8_t rintUnitToU8(float x) noexcept {
    const float q = rintEven(clip(x, 0.0f, 1.0f) * 255.0f);
    return uint8Cast(q);
}

double interp(double x,
              const float* xp,
              const float* fp,
              std::size_t n,
              double left,
              double right) {
    if (n == 0 || xp == nullptr || fp == nullptr)
        throw std::domain_error("NumPy interp requires non-empty xp/fp");
    if (std::isnan(x)) return std::numeric_limits<double>::quiet_NaN();
    if (x < static_cast<double>(xp[0])) return left;
    if (x > static_cast<double>(xp[n - 1])) return right;
    if (x == static_cast<double>(xp[n - 1])) return static_cast<double>(fp[n - 1]);

    std::size_t lo = 0, hi = n - 1;
    while (hi - lo > 1) {
        const std::size_t mid = lo + (hi - lo) / 2;
        if (x < static_cast<double>(xp[mid])) hi = mid;
        else lo = mid;
    }
    const double x0 = static_cast<double>(xp[lo]);
    const double x1 = static_cast<double>(xp[hi]);
    const double y0 = static_cast<double>(fp[lo]);
    const double y1 = static_cast<double>(fp[hi]);
    if (x1 == x0) return y1;
    return y0 + (x - x0) * ((y1 - y0) / (x1 - x0));
}

} // namespace restore::npcompat
