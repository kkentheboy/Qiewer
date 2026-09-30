#include "v2/normal_guard_math.h"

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
constexpr float kPi = 3.14159265358979323846f;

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

float hueDiff(float a, float b) {
    float d = std::fmod(a - b + 540.0f, 360.0f) - 180.0f;
    return std::abs(d);
}

} // namespace

PurpleGuardMeta normalPurpleGuardMeta(const cv::Mat& source_lab,
                                      bool global_cast,
                                      float cast_angle_deg,
                                      float cast_conf,
                                      float split_conf,
                                      float field_aligned,
                                      float field_R) {
    CV_Assert(source_lab.type() == CV_32FC3);
    cv::Mat lab = source_lab.isContinuous() ? source_lab : source_lab.clone();
    const std::array<std::size_t,3> shape{
        static_cast<std::size_t>(lab.rows), static_cast<std::size_t>(lab.cols), 3U};
    auto x = xt::adapt(lab.ptr<float>(), lab.total() * 3U, xt::no_ownership(), shape);
    const auto L = xt::view(x, xt::all(), xt::all(), 0);
    const auto a = xt::view(x, xt::all(), xt::all(), 1);
    const auto b = xt::view(x, xt::all(), xt::all(), 2);
    const auto C = xt::eval(xt::sqrt(a * a + b * b));

    std::size_t neutral = 0, vivid = 0;
    auto li = L.begin(); auto ci = C.begin();
    for (; li != L.end(); ++li, ++ci) {
        const float lv = static_cast<float>(*li), cv = static_cast<float>(*ci);
        neutral += (cv < 18.0f && lv > 12.0f && lv < 96.0f);
        vivid += cv > 26.0f;
    }
    const float n = static_cast<float>(std::max<std::size_t>(1U, C.size()));
    PurpleGuardMeta m;
    m.neutral_support = static_cast<float>(neutral) / n;
    m.vivid_ratio = static_cast<float>(vivid) / n;
    const float neutral_large = std::clamp((m.neutral_support - 0.16f) / 0.28f, 0.0f, 1.0f);
    m.stylized = std::clamp(0.65f * split_conf + 0.55f * std::max(0.0f, m.vivid_ratio - 0.30f) / 0.35f, 0.0f, 1.0f);
    m.cast_evidence = std::clamp(0.42f * neutral_large + 0.30f * field_aligned + 0.28f * field_R, 0.0f, 1.0f);
    m.purple_dir = std::clamp(1.0f - hueDiff(cast_angle_deg, 330.0f) / 42.0f, 0.0f, 1.0f);
    if (global_cast) {
        const float base = m.purple_dir * std::clamp((cast_conf - 0.60f) / 0.30f, 0.0f, 1.0f);
        const float preserve = std::clamp(0.35f + 0.65f * (1.0f - m.cast_evidence) + 0.55f * m.stylized, 0.35f, 1.0f);
        m.purple_guard = std::clamp(base * preserve, 0.0f, 1.0f);
        const float s = std::clamp((cast_conf - 0.66f) / (0.86f - 0.66f), 0.0f, 1.0f);
        const float ss = s * s * (3.0f - 2.0f * s);
        m.purple_strong = m.purple_dir * ss;
    }
    return m;
}

void applyPurpleGuardScaleInPlace(cv::Mat& dab, float purple_guard) {
    CV_Assert(dab.type() == CV_32FC2);
    if (purple_guard <= 0.0f) return;
    cv::Mat storage = dab.isContinuous() ? dab : dab.clone();
    const std::array<std::size_t,3> shape{
        static_cast<std::size_t>(storage.rows), static_cast<std::size_t>(storage.cols), 2U};
    auto x = xt::adapt(storage.ptr<float>(), storage.total() * 2U, xt::no_ownership(), shape);
    const float keep_a = std::clamp(1.0f - 0.42f * purple_guard, 0.55f, 1.0f);
    const float keep_b = std::clamp(1.0f - 0.16f * purple_guard, 0.78f, 1.0f);
    xt::view(x, xt::all(), xt::all(), 0) *= keep_a;
    xt::view(x, xt::all(), xt::all(), 1) *= keep_b;
    if (storage.data != dab.data) storage.copyTo(dab);
}

bool applyPurpleSafeUniformInPlace(const cv::Mat& source_lab,
                                   cv::Mat& dab,
                                   float field_mag,
                                   float cast_angle_deg,
                                   float cast_conf,
                                   float purple_strong) {
    CV_Assert(source_lab.type() == CV_32FC3 && dab.type() == CV_32FC2 && source_lab.size() == dab.size());
    if (purple_strong <= 0.50f) return false;
    cv::Mat lab = source_lab.isContinuous() ? source_lab : source_lab.clone();
    cv::Mat out = dab.isContinuous() ? dab : dab.clone();
    const std::array<std::size_t,3> lshape{
        static_cast<std::size_t>(lab.rows), static_cast<std::size_t>(lab.cols), 3U};
    const std::array<std::size_t,3> dshape{
        static_cast<std::size_t>(lab.rows), static_cast<std::size_t>(lab.cols), 2U};
    auto lx = xt::adapt(lab.ptr<float>(), lab.total() * 3U, xt::no_ownership(), lshape);
    auto dx = xt::adapt(out.ptr<float>(), out.total() * 2U, xt::no_ownership(), dshape);
    const auto a0 = xt::view(lx, xt::all(), xt::all(), 1);
    const auto b0 = xt::view(lx, xt::all(), xt::all(), 2);
    const auto C0 = xt::eval(xt::sqrt(a0 * a0 + b0 * b0));

    const float angle = cast_angle_deg * kPi / 180.0f;
    const float ux = std::cos(angle), uy = std::sin(angle);
    const float mag = std::clamp(field_mag, 0.0f, 24.0f);
    const float ct = std::clamp((cast_conf - 0.68f) / (0.90f - 0.68f), 0.0f, 1.0f);
    const float conf01 = ct * ct * (3.0f - 2.0f * ct);
    const float da = -ux * mag * (0.42f + 0.05f * conf01);
    const float db = -uy * mag * (0.56f + 0.08f * conf01);
    const auto par = xt::eval(a0 * ux + b0 * uy);
    auto gate = xt::eval(smoothstepArray(1.8f, 10.5f, par) *
                         (0.20f + 0.80f * smoothstepArray(1.5f, 8.0f, C0)));
    xt::view(dx, xt::all(), xt::all(), 0) = da * gate;
    xt::view(dx, xt::all(), xt::all(), 1) = db * gate;
    if (out.data != dab.data) out.copyTo(dab);
    return true;
}

void applyNormalDarkGuardInPlace(const cv::Mat& source_lab, cv::Mat& dab) {
    CV_Assert(source_lab.type() == CV_32FC3 && dab.type() == CV_32FC2 && source_lab.size() == dab.size());
    cv::Mat lab = source_lab.isContinuous() ? source_lab : source_lab.clone();
    cv::Mat out = dab.isContinuous() ? dab : dab.clone();
    const std::array<std::size_t,3> lshape{
        static_cast<std::size_t>(lab.rows), static_cast<std::size_t>(lab.cols), 3U};
    const std::array<std::size_t,3> dshape{
        static_cast<std::size_t>(lab.rows), static_cast<std::size_t>(lab.cols), 2U};
    auto lx = xt::adapt(lab.ptr<float>(), lab.total() * 3U, xt::no_ownership(), lshape);
    auto dx = xt::adapt(out.ptr<float>(), out.total() * 2U, xt::no_ownership(), dshape);
    const auto Ln = xt::eval(xt::view(lx, xt::all(), xt::all(), 0) * 0.01f);
    const auto guard = xt::eval(0.25f + 0.75f * smoothstepArray(0.08f, 0.30f, Ln));
    xt::view(dx, xt::all(), xt::all(), 0) *= guard;
    xt::view(dx, xt::all(), xt::all(), 1) *= guard;
    if (out.data != dab.data) out.copyTo(dab);
}

} // namespace restore::v2
