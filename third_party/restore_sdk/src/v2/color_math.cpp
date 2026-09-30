#include "v2/color_math.h"
#include "numpy_compat.h"

#include <opencv2/imgproc.hpp>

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
#include <utility>
#include <vector>

namespace restore::v2 {
namespace {

template<class E>
std::vector<float> flatValues(const E& e) {
    std::vector<float> out;
    out.reserve(e.size());
    for (auto it = e.begin(); it != e.end(); ++it) out.push_back(static_cast<float>(*it));
    return out;
}

template<class E, class M>
std::vector<float> maskedValues(const E& e, const M& mask) {
    std::vector<float> out;
    out.reserve(e.size() / 2U + 1U);
    auto ei = e.begin();
    auto mi = mask.begin();
    for (; ei != e.end(); ++ei, ++mi) if (static_cast<bool>(*mi)) out.push_back(static_cast<float>(*ei));
    return out;
}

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

void clipRgb01InPlace(cv::Mat& rgb) {
    CV_Assert(rgb.type() == CV_32FC3);
    cv::Mat storage = rgb.isContinuous() ? rgb : rgb.clone();
    const std::array<std::size_t,3> shape{
        static_cast<std::size_t>(storage.rows), static_cast<std::size_t>(storage.cols), 3U};
    auto x = xt::adapt(storage.ptr<float>(), storage.total() * 3U, xt::no_ownership(), shape);
    x = xt::where(x < 0.0f, 0.0f, xt::where(x > 1.0f, 1.0f, x));
    if (storage.data != rgb.data) storage.copyTo(rgb);
}

} // namespace

cv::Mat labAbDelta(const cv::Mat& lab1, const cv::Mat& lab0) {
    CV_Assert(lab1.type() == CV_32FC3 && lab0.type() == CV_32FC3 && lab1.size() == lab0.size());
    cv::Mat a = lab1.isContinuous() ? lab1 : lab1.clone();
    cv::Mat b = lab0.isContinuous() ? lab0 : lab0.clone();
    cv::Mat out(lab1.size(), CV_32FC2);
    const std::array<std::size_t,3> lshape{
        static_cast<std::size_t>(lab1.rows), static_cast<std::size_t>(lab1.cols), 3U};
    const std::array<std::size_t,3> dshape{
        static_cast<std::size_t>(lab1.rows), static_cast<std::size_t>(lab1.cols), 2U};
    auto ax = xt::adapt(a.ptr<float>(), a.total() * 3U, xt::no_ownership(), lshape);
    auto bx = xt::adapt(b.ptr<float>(), b.total() * 3U, xt::no_ownership(), lshape);
    auto dx = xt::adapt(out.ptr<float>(), out.total() * 2U, xt::no_ownership(), dshape);
    xt::view(dx, xt::all(), xt::all(), 0) =
        xt::view(ax, xt::all(), xt::all(), 1) - xt::view(bx, xt::all(), xt::all(), 1);
    xt::view(dx, xt::all(), xt::all(), 1) =
        xt::view(ax, xt::all(), xt::all(), 2) - xt::view(bx, xt::all(), xt::all(), 2);
    return out;
}

void gaussianBlurAbInPlace(cv::Mat& dab, double sigma) {
    CV_Assert(dab.type() == CV_32FC2);
    std::vector<cv::Mat> ch;
    cv::split(dab, ch);
    cv::GaussianBlur(ch[0], ch[0], cv::Size(), sigma, sigma, cv::BORDER_DEFAULT);
    cv::GaussianBlur(ch[1], ch[1], cv::Size(), sigma, sigma, cv::BORDER_DEFAULT);
    cv::merge(ch, dab);
}

cv::Mat globalCastRestoreSafe(const cv::Mat& rgb,
                              float conf,
                              GlobalCastBaseMeta* meta,
                              const cv::Mat* lab_hint) {
    CV_Assert(rgb.type() == CV_32FC3);
    if (lab_hint) CV_Assert(lab_hint->type() == CV_32FC3 && lab_hint->size() == rgb.size());

    cv::Mat lab;
    if (lab_hint) lab = lab_hint->clone();
    else cv::cvtColor(rgb, lab, cv::COLOR_RGB2LAB);
    if (!lab.isContinuous()) lab = lab.clone();

    const std::array<std::size_t,3> shape3{
        static_cast<std::size_t>(lab.rows), static_cast<std::size_t>(lab.cols), 3U};
    const std::array<std::size_t,2> shape2{
        static_cast<std::size_t>(lab.rows), static_cast<std::size_t>(lab.cols)};
    auto lx3 = xt::adapt(lab.ptr<float>(), lab.total() * 3U, xt::no_ownership(), shape3);
    auto Lraw = xt::view(lx3, xt::all(), xt::all(), 0);
    auto av = xt::view(lx3, xt::all(), xt::all(), 1);
    auto bv = xt::view(lx3, xt::all(), xt::all(), 2);

    // Python V13 _v52_global_cast_restore_safe has two intentionally distinct
    // chroma arrays: outer C has +1e-8, while v54.robust_neutral_shift recomputes
    // sqrt(a*a+b*b) without that epsilon.
    cv::Mat Lm(lab.size(), CV_32F), CneutralM(lab.size(), CV_32F), Cm(lab.size(), CV_32F);
    auto L = xt::adapt(Lm.ptr<float>(), Lm.total(), xt::no_ownership(), shape2);
    auto Cneutral = xt::adapt(CneutralM.ptr<float>(), CneutralM.total(), xt::no_ownership(), shape2);
    auto C = xt::adapt(Cm.ptr<float>(), Cm.total(), xt::no_ownership(), shape2);
    L = Lraw * 0.01f;
    Cneutral = xt::sqrt(av * av + bv * bv);
    C = Cneutral + 1.0e-8f;

    // Exact v54.robust_neutral_shift scalar/dtype contract.
    float cthrNeutral = npcompat::percentile(flatValues(Cneutral), 38.0);
    xt::xarray<bool> mask = xt::eval((L > 0.42f) && (Cneutral < cthrNeutral));
    std::vector<float> aa = maskedValues(av, mask);
    std::vector<float> bb = maskedValues(bv, mask);
    if (aa.size() < 1000U) {
        cthrNeutral = npcompat::percentile(flatValues(Cneutral), 52.0);
        mask = xt::eval((L > 0.35f) && (Cneutral < cthrNeutral));
        aa = maskedValues(av, mask);
        bb = maskedValues(bv, mask);
    }

    double sa = 0.0, sb = 0.0;
    if (!aa.empty()) {
        // np.percentile(aa,[10,90]) returns float64 boundaries even for float32 aa.
        const double loa = npcompat::percentileVectorQ64(aa, 10.0);
        const double hia = npcompat::percentileVectorQ64(aa, 90.0);
        const double lob = npcompat::percentileVectorQ64(bb, 10.0);
        const double hib = npcompat::percentileVectorQ64(bb, 90.0);
        std::vector<float> ag, bg;
        ag.reserve(aa.size()); bg.reserve(bb.size());
        for (std::size_t i = 0; i < aa.size(); ++i) {
            const double ai = static_cast<double>(aa[i]), bi = static_cast<double>(bb[i]);
            if (ai >= loa && ai <= hia && bi >= lob && bi <= hib) {
                ag.push_back(aa[i]); bg.push_back(bb[i]);
            }
        }
        // Python does not fall back if the 10..90 joint gate is empty; median(empty)
        // becomes NaN and is allowed to propagate. npcompat::median preserves that.
        sa = static_cast<double>(npcompat::median(std::move(ag)));
        sb = static_cast<double>(npcompat::median(std::move(bg)));
    }

    const float aShift = static_cast<float>(1.02 * sa);
    const float bShift = static_cast<float>(1.02 * sb);
    cv::Mat a0m(lab.size(), CV_32F), b0m(lab.size(), CV_32F);
    auto a0 = xt::adapt(a0m.ptr<float>(), a0m.total(), xt::no_ownership(), shape2);
    auto b0 = xt::adapt(b0m.ptr<float>(), b0m.total(), xt::no_ownership(), shape2);
    a0 = av - aShift;
    b0 = bv - bShift;

    float cthr = npcompat::percentile(flatValues(C), 68.0);
    xt::xarray<bool> support = xt::eval((C < cthr) && (L > 0.16f));
    std::vector<float> gaVals = maskedValues(a0, support);
    std::vector<float> gbVals = maskedValues(b0, support);
    if (gaVals.size() < 128U) {
        cthr = npcompat::percentile(flatValues(C), 78.0);
        support = xt::eval((C < cthr) && (L > 0.12f));
        gaVals = maskedValues(a0, support);
        gbVals = maskedValues(b0, support);
    }
    const int supportCount = static_cast<int>(gaVals.size());
    const double ga = gaVals.empty() ? 0.0 : static_cast<double>(npcompat::median(std::move(gaVals)));
    const double gb = gbVals.empty() ? 0.0 : static_cast<double>(npcompat::median(std::move(gbVals)));
    const double castx = sa + 0.58 * ga;
    const double casty = sb + 0.58 * gb;
    // v54.normalize2 executes on scalar float64 and adds 1e-8 after sqrt.
    const double castmag = std::sqrt(castx * castx + casty * casty) + 1.0e-8;

    GlobalCastBaseMeta local;
    local.neutral_a = static_cast<float>(sa); local.neutral_b = static_cast<float>(sb);
    local.residual_a = static_cast<float>(ga); local.residual_b = static_cast<float>(gb);
    local.cast_x = static_cast<float>(castx); local.cast_y = static_cast<float>(casty);
    local.cast_mag = static_cast<float>(castmag); local.chroma_threshold = cthr;
    local.support_count = supportCount;

    if (castmag < 1.0e-5) {
        cv::Mat out = rgb.clone();
        clipRgb01InPlace(out);
        if (meta) *meta = local;
        return out;
    }

    // ux/uy are numpy.float64 in Python because normalize2 receives Python floats.
    const double ux = castx / castmag, uy = casty / castmag;
    const double vx = -uy, vy = ux;
    cv::Mat parM(lab.size(), CV_64F), perpM(lab.size(), CV_64F);
    auto par = xt::adapt(parM.ptr<double>(), parM.total(), xt::no_ownership(), shape2);
    auto perp = xt::adapt(perpM.ptr<double>(), perpM.total(), xt::no_ownership(), shape2);
    par = xt::cast<double>(a0) * ux + xt::cast<double>(b0) * uy;
    perp = xt::cast<double>(a0) * vx + xt::cast<double>(b0) * vy;

    // Denominator remains float32; numerator/perp promotes the exponential path to float64.
    cv::Mat denomM(lab.size(), CV_32F), denom2M(lab.size(), CV_32F), alpha64M(lab.size(), CV_64F);
    auto denom = xt::adapt(denomM.ptr<float>(), denomM.total(), xt::no_ownership(), shape2);
    auto denom2 = xt::adapt(denom2M.ptr<float>(), denom2M.total(), xt::no_ownership(), shape2);
    auto alpha64 = xt::adapt(alpha64M.ptr<double>(), alpha64M.total(), xt::no_ownership(), shape2);
    denom = C * 0.32f;
    denom += 2.35f;
    denom2 = denom * denom;
    alpha64 = 0.24 * xt::exp(-(perp * perp) / xt::cast<double>(denom2));
    const xt::xarray<float> light = xt::eval(0.56f + 0.44f * smoothstepArray(0.10, 0.78, L));
    const xt::xarray<float> chroma = xt::eval(1.0f - 0.22f * smoothstepArray(22.0, 52.0, C));
    alpha64 *= xt::cast<double>(light);
    alpha64 *= xt::cast<double>(chroma);

    // Python explicitly casts alpha to float32 immediately before GaussianBlur.
    cv::Mat alphaM;
    alpha64M.convertTo(alphaM, CV_32F);
    const double sigma = std::clamp(static_cast<double>(std::min(lab.rows, lab.cols)) * 0.0030, 1.6, 4.8);
    cv::GaussianBlur(alphaM, alphaM, cv::Size(), sigma, sigma, cv::BORDER_DEFAULT);
    auto alpha = xt::adapt(alphaM.ptr<float>(), alphaM.total(), xt::no_ownership(), shape2);

    const double c0 = std::clamp(0.88 * castmag, 0.0, 8.0);
    const float c0Weak = static_cast<float>(c0); // float32 array * Python-float weak scalar
    const double strength = std::clamp((static_cast<double>(conf) - 0.65) / 0.30, 0.0, 1.0);
    const double blend = 0.42 + 0.16 * strength;
    local.blend = static_cast<float>(blend);

    cv::Mat alphaC0M(lab.size(), CV_32F), factorM(lab.size(), CV_32F);
    auto alphaC0 = xt::adapt(alphaC0M.ptr<float>(), alphaC0M.total(), xt::no_ownership(), shape2);
    auto factor = xt::adapt(factorM.ptr<float>(), factorM.total(), xt::no_ownership(), shape2);
    alphaC0 = alpha * c0Weak;
    factor = 0.05f * alpha;
    factor *= smoothstepArray(0.0, 18.0, C);
    factor = 1.0f - factor;

    cv::Mat par2M(lab.size(), CV_64F), perp2M(lab.size(), CV_64F), aa2M(lab.size(), CV_64F), bb2M(lab.size(), CV_64F);
    auto par2 = xt::adapt(par2M.ptr<double>(), par2M.total(), xt::no_ownership(), shape2);
    auto perp2 = xt::adapt(perp2M.ptr<double>(), perp2M.total(), xt::no_ownership(), shape2);
    auto aa2 = xt::adapt(aa2M.ptr<double>(), aa2M.total(), xt::no_ownership(), shape2);
    auto bb2 = xt::adapt(bb2M.ptr<double>(), bb2M.total(), xt::no_ownership(), shape2);
    par2 = par - xt::cast<double>(alphaC0);
    perp2 = perp * xt::cast<double>(factor);
    aa2 = par2 * ux + perp2 * vx;
    bb2 = par2 * uy + perp2 * vy;

    cv::Mat outLab = lab.clone();
    auto ox = xt::adapt(outLab.ptr<float>(), outLab.total() * 3U, xt::no_ownership(), shape3);
    auto oa = xt::view(ox, xt::all(), xt::all(), 1);
    auto ob = xt::view(ox, xt::all(), xt::all(), 2);
    // a*(1-blend) is float32 (Python-float weak scalar); aa*blend is float64.
    const float invBlendWeak = static_cast<float>(1.0 - blend);
    const xt::xarray<float> aKeep = xt::eval(av * invBlendWeak);
    const xt::xarray<float> bKeep = xt::eval(bv * invBlendWeak);
    // aa2/bb2 are float64; blend stays double on that side of each expression.
    oa = xt::cast<float>(xt::cast<double>(aKeep) + aa2 * blend);
    ob = xt::cast<float>(xt::cast<double>(bKeep) + bb2 * blend);

    cv::Mat outRgb;
    cv::cvtColor(outLab, outRgb, cv::COLOR_LAB2RGB);
    clipRgb01InPlace(outRgb);
    if (meta) *meta = local;
    return outRgb;
}

} // namespace restore::v2
