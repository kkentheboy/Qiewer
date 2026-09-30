#include "v2/severe_math.h"

#include <xtensor/xadapt.hpp>
#include <xtensor/xarray.hpp>
#include <xtensor/xeval.hpp>
#include <xtensor/xmath.hpp>
#include <xtensor/xoperation.hpp>
#include <xtensor/xview.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>

namespace restore::v2 {
namespace {

template<class E>
xt::xarray<float> smoothstepArray(double a, double b, const E& x) {
    if (b <= a) return xt::eval(xt::where(x >= static_cast<float>(b), 1.0f, 0.0f));
    const float af = static_cast<float>(a);
    const float inv = static_cast<float>(1.0 / (b - a));
    const auto raw = (x - af) * inv;
    xt::xarray<float> t = xt::eval(xt::where(raw < 0.0f, 0.0f, xt::where(raw > 1.0f, 1.0f, raw)));
    xt::xarray<float> y = xt::eval(t * t);
    t = xt::eval(t * 2.0f);
    t = xt::eval(3.0f - t);
    y = xt::eval(y * t);
    return y;
}

} // namespace

cv::Mat severeBlendDarkGuard(const cv::Mat& lab,
                             const cv::Mat& base_dab,
                             const cv::Mat& channel_dab,
                             float score,
                             bool strong) {
    CV_Assert(lab.type() == CV_32FC3);
    CV_Assert(base_dab.type() == CV_32FC2 && channel_dab.type() == CV_32FC2);
    CV_Assert(lab.size() == base_dab.size() && lab.size() == channel_dab.size());

    cv::Mat lc = lab.isContinuous() ? lab : lab.clone();
    cv::Mat bc = base_dab.isContinuous() ? base_dab : base_dab.clone();
    cv::Mat cc = channel_dab.isContinuous() ? channel_dab : channel_dab.clone();
    cv::Mat out(lab.size(), CV_32FC2);

    const std::array<std::size_t,3> shape3{
        static_cast<std::size_t>(lab.rows), static_cast<std::size_t>(lab.cols), 3U};
    const std::array<std::size_t,3> shape2{
        static_cast<std::size_t>(lab.rows), static_cast<std::size_t>(lab.cols), 2U};
    auto lx = xt::adapt(lc.ptr<float>(), lc.total() * 3U, xt::no_ownership(), shape3);
    auto bx = xt::adapt(bc.ptr<float>(), bc.total() * 2U, xt::no_ownership(), shape2);
    auto cx = xt::adapt(cc.ptr<float>(), cc.total() * 2U, xt::no_ownership(), shape2);
    auto ox = xt::adapt(out.ptr<float>(), out.total() * 2U, xt::no_ownership(), shape2);

    const auto L = xt::eval(xt::view(lx, xt::all(), xt::all(), 0) * 0.01f);
    const auto dark = xt::eval(0.36f + 0.64f * smoothstepArray(0.07f, 0.25f, L));

    const float base_inside = strong ? 0.22f : 0.34f;
    const float channel_inside = strong ? 0.98f : 0.92f;
    for (std::size_t k = 0; k < 2U; ++k) {
        const auto b = xt::view(bx, xt::all(), xt::all(), k);
        const auto c = xt::view(cx, xt::all(), xt::all(), k);
        const auto blended = (1.0f - score) * b + score * (base_inside * b + channel_inside * c);
        xt::view(ox, xt::all(), xt::all(), k) = blended * dark;
    }
    return out;
}

SoftVectorLimitMeta softVectorLimitInPlace(cv::Mat& dab, float limit, float knee_ratio) {
    CV_Assert(dab.type() == CV_32FC2);
    cv::Mat storage = dab.isContinuous() ? dab : dab.clone();
    const std::array<std::size_t,3> shape{
        static_cast<std::size_t>(storage.rows), static_cast<std::size_t>(storage.cols), 2U};
    auto x = xt::adapt(storage.ptr<float>(), storage.total() * 2U, xt::no_ownership(), shape);
    auto da = xt::view(x, xt::all(), xt::all(), 0);
    auto db = xt::view(x, xt::all(), xt::all(), 1);

    const float lim = std::max(limit, 1.0e-3f);
    const float kr = std::clamp(knee_ratio, 0.45f, 0.92f);
    const float knee = kr * lim;
    const float span = std::max(lim - knee, 1.0e-4f);
    const auto mag = xt::eval(xt::sqrt(da * da + db * db) + 1.0e-8f);
    const auto excess = xt::eval(xt::where(mag > knee, mag - knee, 0.0f));
    const auto compressed = xt::eval(knee + span * (1.0f - xt::exp(-excess / span)));
    const auto target = xt::eval(xt::where(mag <= knee, mag, compressed));
    const auto scale = xt::eval(target / mag);
    da *= scale;
    db *= scale;

    std::size_t above = 0;
    double scale_sum = 0.0;
    auto mi = mag.begin();
    auto si = scale.begin();
    for (; mi != mag.end(); ++mi, ++si) {
        above += static_cast<float>(*mi) > knee;
        scale_sum += static_cast<double>(*si);
    }
    const double n = static_cast<double>(std::max<std::size_t>(1U, mag.size()));
    if (storage.data != dab.data) storage.copyTo(dab);
    return SoftVectorLimitMeta{lim, static_cast<float>(above / n), static_cast<float>(scale_sum / n)};
}

} // namespace restore::v2
