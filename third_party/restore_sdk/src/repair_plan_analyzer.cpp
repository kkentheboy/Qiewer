#include "repair_plan_analyzer.h"
#include "numpy_compat.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <limits>
#include <vector>

namespace restore {
namespace {
using Clock = std::chrono::steady_clock;

float quantile(std::vector<float> values, double q) {
    if (values.empty()) return std::numeric_limits<float>::quiet_NaN();
    q = std::clamp(q, 0.0, 1.0);
    const double pos = static_cast<double>(values.size() - 1) * q;
    const std::size_t lo = static_cast<std::size_t>(std::floor(pos));
    const std::size_t hi = static_cast<std::size_t>(std::ceil(pos));
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(lo), values.end());
    const float lv = values[lo];
    if (hi == lo) return lv;
    std::nth_element(values.begin(), values.begin() + static_cast<std::ptrdiff_t>(hi), values.end());
    const float hv = values[hi];
    return lv + static_cast<float>(pos - static_cast<double>(lo)) * (hv - lv);
}

cv::Mat toBgr8(const cv::Mat& input) {
    cv::Mat bgr;
    if (input.channels() == 4) cv::cvtColor(input, bgr, cv::COLOR_BGRA2BGR);
    else if (input.channels() == 1) cv::cvtColor(input, bgr, cv::COLOR_GRAY2BGR);
    else bgr = input;
    if (bgr.depth() == CV_8U) return bgr.clone();
    cv::Mat out;
    double scale = 1.0;
    if (bgr.depth() == CV_16U) scale = 255.0 / 65535.0;
    else if (bgr.depth() == CV_32F || bgr.depth() == CV_64F) {
        double maxv = 0.0;
        cv::minMaxLoc(bgr.reshape(1), nullptr, &maxv);
        scale = maxv <= 1.5 ? 255.0 : 1.0;
    }
    bgr.convertTo(out, CV_8U, scale);
    return out;
}

cv::Mat makeProxy8(const cv::Mat& input, int max_dim) {
    cv::Mat bgr8 = toBgr8(input);
    const int m = std::max(bgr8.rows, bgr8.cols);
    if (m <= max_dim) return bgr8;
    const double scale = static_cast<double>(max_dim) / static_cast<double>(m);
    cv::Mat out;
    cv::resize(bgr8, out,
               cv::Size(std::max(1, static_cast<int>(std::nearbyint(bgr8.cols * scale))),
                        std::max(1, static_cast<int>(std::nearbyint(bgr8.rows * scale)))),
               0.0, 0.0, cv::INTER_AREA);
    return out;
}

cv::Mat toRgbFloat(const cv::Mat& input) {
    cv::Mat f;
    double scale = 1.0;
    if (input.depth() == CV_8U) scale = 1.0 / 255.0;
    else if (input.depth() == CV_16U) scale = 1.0 / 65535.0;
    input.convertTo(f, CV_32F, scale);
    cv::Mat rgb;
    if (f.channels() == 4) cv::cvtColor(f, rgb, cv::COLOR_BGRA2RGB);
    else if (f.channels() == 1) cv::cvtColor(f, rgb, cv::COLOR_GRAY2RGB);
    else cv::cvtColor(f, rgb, cv::COLOR_BGR2RGB);
    cv::min(rgb, 1.0, rgb);
    cv::max(rgb, 0.0, rgb);
    return rgb;
}

cv::Mat makeProxyRgb(const cv::Mat& rgb, int max_dim = 640) {
    const int m = std::max(rgb.rows, rgb.cols);
    if (m <= max_dim) return rgb.clone();
    const double s = static_cast<double>(max_dim) / static_cast<double>(m);
    cv::Mat out;
    cv::resize(rgb, out,
               cv::Size(std::max(1, static_cast<int>(std::nearbyint(rgb.cols * s))),
                        std::max(1, static_cast<int>(std::nearbyint(rgb.rows * s)))),
               0.0, 0.0, cv::INTER_AREA);
    return out;
}

float clamp01(float v) { return std::clamp(v, 0.0f, 1.0f); }
float sceneSmoothstep(double a, double b, float x) {
    if (b <= a) return x >= static_cast<float>(b) ? 1.0f : 0.0f;
    const float af = static_cast<float>(a);
    const float inv = static_cast<float>(1.0 / (b - a));
    float t = std::clamp((x - af) * inv, 0.0f, 1.0f);
    float y = t * t;
    t *= 2.0f;
    t = 3.0f - t;
    return y * t;
}

float sceneLargestSoftComponentRatio(const cv::Mat& weight, float threshold) {
    if (weight.empty()) return 0.0f;
    try {
        const int sw = std::max(96, std::min(300, std::max(1, weight.cols / 5)));
        const int sh = std::max(96, static_cast<int>(npcompat::roundEven(
            static_cast<double>(weight.rows) * sw / std::max(1, weight.cols))));
        cv::Mat small, bw, labels, stats, centroids;
        cv::resize(weight, small, cv::Size(sw, sh), 0, 0, cv::INTER_AREA);
        cv::threshold(small, bw, threshold, 1.0, cv::THRESH_BINARY);
        bw.convertTo(bw, CV_8U);
        const int n = cv::connectedComponentsWithStats(bw, labels, stats, centroids, 8, CV_32S);
        int best = 0;
        for (int i = 1; i < n; ++i) best = std::max(best, stats.at<int>(i, cv::CC_STAT_AREA));
        return static_cast<float>(best) / std::max(1, sw * sh);
    } catch (const cv::Exception&) {
        return 0.0f;
    } catch (const std::bad_alloc&) {
        return 0.0f;
    }
}

struct SceneAdmissionAnalysis {
    bool active = false;
    bool cool = false;
    float centerHue = 0.0f;
    float L0 = 0.0f, a0 = 0.0f, b0 = 0.0f;
    float medianL = 0.0f;
    float areaRatio = 0.0f, topStrong = 0.0f, confidence = 0.0f;
    cv::Mat routeMask;
};

SceneAdmissionAnalysis analyzeSceneAdmission(const cv::Mat& sourceRgb) {
    SceneAdmissionAnalysis a;
    cv::Mat rgb = makeProxyRgb(sourceRgb, 640), lab, hsv;
    cv::cvtColor(rgb, lab, cv::COLOR_RGB2Lab);
    cv::cvtColor(rgb, hsv, cv::COLOR_RGB2HSV);
    const int H = lab.rows, W = lab.cols;
    if (H <= 0 || W <= 0) return a;
    cv::Mat seed(H, W, CV_8U, cv::Scalar(0));
    auto fillSeed = [&](float top, float llo, float lhi, float slo, float shi) {
        seed.setTo(0);
        int count = 0;
        for (int y = 0; y < H; ++y) {
            const float yy = static_cast<float>(y) / std::max(1, H - 1);
            if (yy >= top) continue;
            const auto* lp = lab.ptr<cv::Vec3f>(y);
            const auto* hp = hsv.ptr<cv::Vec3f>(y);
            unsigned char* sp = seed.ptr<unsigned char>(y);
            for (int x = 0; x < W; ++x) {
                if (lp[x][0] > llo && lp[x][0] < lhi && hp[x][1] > slo && hp[x][1] < shi) {
                    sp[x] = 1;
                    ++count;
                }
            }
        }
        return count;
    };
    int seedCount = fillSeed(.25f, 10, 62, .025f, .78f);
    if (seedCount < 700) seedCount = fillSeed(.32f, 8, 68, .018f, .82f);
    if (seedCount < 500) return a;
    std::array<double, 36> hist{};
    for (int y = 0; y < H; ++y) {
        const auto* hp = hsv.ptr<cv::Vec3f>(y);
        const unsigned char* sp = seed.ptr<unsigned char>(y);
        for (int x = 0; x < W; ++x) if (sp[x]) {
            const int bi = std::clamp(static_cast<int>(hp[x][0] / 360.0f * 36.0f), 0, 35);
            hist[bi] += .35 + .65 * clamp01(hp[x][1] / .35f);
        }
    }
    int peak = 0;
    for (int i = 1; i < 36; ++i) if (hist[i] > hist[peak]) peak = i;
    a.centerHue = (peak + .5f) * 10.0f;
    a.cool = a.centerHue >= 175.0f && a.centerHue <= 300.0f;
    std::vector<float> Lv, av, bv;
    for (int y = 0; y < H; ++y) {
        const auto* lp = lab.ptr<cv::Vec3f>(y);
        const auto* hp = hsv.ptr<cv::Vec3f>(y);
        const unsigned char* sp = seed.ptr<unsigned char>(y);
        for (int x = 0; x < W; ++x) if (sp[x]) {
            const float dh = std::abs(std::fmod(hp[x][0] - a.centerHue + 540.0f, 360.0f) - 180.0f);
            if (dh < 28.0f) {
                Lv.push_back(lp[x][0]);
                av.push_back(lp[x][1]);
                bv.push_back(lp[x][2]);
            }
        }
    }
    if (Lv.size() < 450) {
        Lv.clear(); av.clear(); bv.clear();
        for (int y = 0; y < H; ++y) {
            const auto* lp = lab.ptr<cv::Vec3f>(y);
            const unsigned char* sp = seed.ptr<unsigned char>(y);
            for (int x = 0; x < W; ++x) if (sp[x]) {
                Lv.push_back(lp[x][0]); av.push_back(lp[x][1]); bv.push_back(lp[x][2]);
            }
        }
    }
    if (Lv.empty()) return a;
    a.L0 = npcompat::percentile(Lv, 50);
    a.a0 = npcompat::percentile(av, 50);
    a.b0 = npcompat::percentile(bv, 50);
    const float routeOuter = a.cool ? 40.0f : 48.0f;
    const float lw = a.cool ? .30f : .25f;
    const float gamma = a.cool ? .80f : 1.55f;
    a.routeMask = cv::Mat(H, W, CV_32F);
    int topN = 0, topStrongN = 0, selectedN = 0, colouredN = 0;
    std::vector<float> medL;
    for (int y = 0; y < H; ++y) {
        const auto* lp = lab.ptr<cv::Vec3f>(y);
        const auto* hp = hsv.ptr<cv::Vec3f>(y);
        float* mp = a.routeMask.ptr<float>(y);
        for (int x = 0; x < W; ++x) {
            const float dl = lp[x][0] - a.L0, da = lp[x][1] - a.a0, db = lp[x][2] - a.b0;
            const float dist = std::sqrt(da * da + db * db + lw * dl * dl);
            const float t = clamp01(dist / (routeOuter + 1e-6f));
            const float r = 1.0f - t * t * (3.0f - 2.0f * t);
            const float m = std::pow(clamp01(r), gamma);
            mp[x] = m;
            if (y < static_cast<int>(std::ceil(.32f * H))) { ++topN; if (m > .55f) ++topStrongN; }
            if (m > .30f) {
                ++selectedN;
                medL.push_back(lp[x][0]);
                const float C = std::hypot(lp[x][1], lp[x][2]);
                if (C > 3.0f || hp[x][1] > .055f) ++colouredN;
            }
        }
    }
    a.areaRatio = sceneLargestSoftComponentRatio(a.routeMask, .45f);
    a.topStrong = static_cast<float>(topStrongN) / std::max(1, topN);
    if (selectedN < 1200 || a.topStrong < .08f || a.areaRatio < .03f) return a;
    a.medianL = npcompat::percentile(medL, 50);
    const float coloured = static_cast<float>(colouredN) / std::max(1, selectedN);
    const float over = sceneSmoothstep(18, 36, a.medianL);
    const float areaScore = sceneSmoothstep(.04f, .20f, a.areaRatio);
    a.confidence = clamp01(.44f * areaScore + .32f * over + .24f * sceneSmoothstep(.16f, .70f, coloured));
    a.active = a.confidence > .10f;
    return a;
}

struct SceneAdmissionResult {
    bool active = false;
    std::string stage = "mainline";
    std::string reason = "analysis_inactive";
};

SceneAdmissionResult probeSceneAdmission(const cv::Mat& bgr) {
    SceneAdmissionResult out;
    const cv::Mat sourceRgb = toRgbFloat(bgr);
    const SceneAdmissionAnalysis a = analyzeSceneAdmission(sourceRgb);
    if (!a.active || a.routeMask.empty()) return out;
    cv::Mat rgb = makeProxyRgb(sourceRgb, 640), lab, gray, mu, mu2, stdm;
    cv::cvtColor(rgb, lab, cv::COLOR_RGB2Lab);
    cv::cvtColor(rgb, gray, cv::COLOR_RGB2GRAY);
    cv::GaussianBlur(gray, mu, cv::Size(), 2.2);
    cv::GaussianBlur(gray.mul(gray), mu2, cv::Size(), 2.2);
    cv::max(mu2 - mu.mul(mu), 0.0, stdm);
    cv::sqrt(stdm, stdm);
    std::vector<float> Lvals, tex;
    Lvals.reserve(lab.total());
    int dark = 0, bright = 0, globalN = 0, bodyN = 0, bodyStrong = 0;
    for (int y = 0; y < lab.rows; ++y) {
        const float yy = static_cast<float>(y) / std::max(1, lab.rows - 1);
        const auto* lp = lab.ptr<cv::Vec3f>(y);
        const float* mp = a.routeMask.ptr<float>(y);
        const float* sp = stdm.ptr<float>(y);
        for (int x = 0; x < lab.cols; ++x) {
            const float L = lp[x][0], w = mp[x];
            Lvals.push_back(L);
            if (L < 35) ++dark;
            if (L > 80) ++bright;
            if (w > .30f) ++globalN;
            if (yy < .32f && w > .55f) tex.push_back(sp[x]);
            if (yy >= .40f) { ++bodyN; if (w > .55f) ++bodyStrong; }
        }
    }
    const float q25 = static_cast<float>(npcompat::percentileVectorQ64(Lvals, 25.0));
    const float q95 = static_cast<float>(npcompat::percentileVectorQ64(Lvals, 95.0));
    const float darkRatio = static_cast<float>(dark) / std::max<std::size_t>(1, Lvals.size());
    const float brightRatio = static_cast<float>(bright) / std::max<std::size_t>(1, Lvals.size());
    const float span = q95 - q25;
    const float globalCov = static_cast<float>(globalN) / std::max<std::size_t>(1, Lvals.size());
    const float bodyStrongRatio = static_cast<float>(bodyStrong) / std::max(1, bodyN);
    const float texture = tex.empty() ? 1.0f : npcompat::percentile(tex, 50);
    const bool globalField = a.areaRatio >= .72f || globalCov >= .76f || bodyStrongRatio >= .72f;
    const bool vegetation = a.centerHue >= 145 && a.centerHue < 195 && texture > .018f && a.areaRatio > .35f;
    const float coolBlue = a.cool ? sceneSmoothstep(190, 208, a.centerHue) *
                                    (1 - sceneSmoothstep(268, 292, a.centerHue)) : 0.0f;
    const float skyDark = 1 - sceneSmoothstep(32, 48, a.medianL);
    const float bodyDark = sceneSmoothstep(.30f, .55f, darkRatio);
    const float spanScore = sceneSmoothstep(36, 58, span);
    const float hiScore = sceneSmoothstep(.004f, .040f, brightRatio);
    const float night = clamp01(.42f * skyDark + .13f * bodyDark + .25f * spanScore + .20f * hiScore);
    const float smoothSky = 1 - sceneSmoothstep(.010f, .030f, texture);
    const float blueL = sceneSmoothstep(34, 42, a.medianL) * (1 - sceneSmoothstep(54, 62, a.medianL));
    const float blue = clamp01(coolBlue * smoothSky * blueL * sceneSmoothstep(.08f, .42f, a.topStrong) *
                               (.55f + .45f * bodyDark) * (1 - sceneSmoothstep(.58f, .72f, a.areaRatio)));
    if (globalField) { out.reason = "global_colour_family_mainline"; return out; }
    if (vegetation) { out.reason = "textured_green_cyan_family"; return out; }
    if (night >= .72f && a.medianL <= 39 && darkRatio >= .42f &&
        (brightRatio >= .008f || span >= 48) && texture <= .024f &&
        a.areaRatio <= .66f && a.topStrong >= .10f) {
        out.active = true;
        out.stage = "night";
        out.reason = "night_hdr_lifted_sky";
    } else if (blue >= .34f && a.medianL >= 36 && a.medianL <= 58 &&
               texture <= .018f && a.areaRatio <= .58f && a.topStrong >= .12f) {
        out.active = true;
        out.stage = "blue_hour";
        out.reason = "blue_hour_soft_sky";
    } else {
        out.reason = "scene_state_not_supported";
    }
    return out;
}
} // namespace

RepairPlanEvidence analyzeRepairPlan(const cv::Mat& bgr, int max_dim) {
    RepairPlanEvidence out;
    const auto t0 = Clock::now();
    if (bgr.empty()) return out;
    max_dim = std::max(64, max_dim);
    const cv::Mat proxy = makeProxy8(bgr, max_dim);
    const auto tProxy = Clock::now();

    cv::Mat f;
    proxy.convertTo(f, CV_32F, 1.0 / 255.0);
    cv::Mat lab, hsv, ycc;
    cv::cvtColor(f, lab, cv::COLOR_BGR2Lab);
    cv::cvtColor(proxy, hsv, cv::COLOR_BGR2HSV);
    cv::cvtColor(proxy, ycc, cv::COLOR_BGR2YCrCb);
    std::vector<cv::Mat> lc, hc, yc;
    cv::split(lab, lc);
    cv::split(hsv, hc);
    cv::split(ycc, yc);
    cv::Mat C;
    cv::magnitude(lc[1], lc[2], C);
    cv::Mat cmean, c2, c2mean, cvar, cstd;
    cv::blur(C, cmean, cv::Size(9, 9));
    cv::multiply(C, C, c2);
    cv::blur(c2, c2mean, cv::Size(9, 9));
    cvar = c2mean - cmean.mul(cmean);
    cv::max(cvar, 0.0, cvar);
    cv::sqrt(cvar, cstd);

    cv::Mat lmean, l2, l2mean, lvar, lstd;
    cv::blur(lc[0], lmean, cv::Size(9, 9));
    cv::multiply(lc[0], lc[0], l2);
    cv::blur(l2, l2mean, cv::Size(9, 9));
    lvar = l2mean - lmean.mul(lmean);
    cv::max(lvar, 0.0, lvar);
    cv::sqrt(lvar, lstd);

    cv::Mat reliable(proxy.size(), CV_8U, cv::Scalar(0));
    cv::Mat skinMask(proxy.size(), CV_8U, cv::Scalar(0));
    std::vector<float> neutralA, neutralB, lValues, localLStdValues, satValues, skinC, skinA, skinB;
    neutralA.reserve(proxy.total() / 4);
    neutralB.reserve(proxy.total() / 4);
    lValues.reserve(proxy.total());
    localLStdValues.reserve(proxy.total());
    satValues.reserve(proxy.total());
    skinC.reserve(proxy.total() / 10);
    skinA.reserve(proxy.total() / 10);
    skinB.reserve(proxy.total() / 10);
    std::size_t reliableCount = 0, skinCount = 0, brightCount = 0, whiteCount = 0, darkCount = 0, midCount = 0;
    std::size_t sceneDarkCount = 0, sceneBrightCount = 0, sceneTopCount = 0, sceneTopCoolCount = 0;
    const int sceneTopRows = std::max(1, static_cast<int>(std::ceil(0.32 * static_cast<double>(proxy.rows))));

    for (int y = 0; y < proxy.rows; ++y) {
        const float* lp = lc[0].ptr<float>(y);
        const float* ap = lc[1].ptr<float>(y);
        const float* bp = lc[2].ptr<float>(y);
        const float* cp = C.ptr<float>(y);
        const float* sp = cstd.ptr<float>(y);
        const float* lsp = lstd.ptr<float>(y);
        const unsigned char* hp = hc[1].ptr<unsigned char>(y);
        const unsigned char* yp = yc[0].ptr<unsigned char>(y);
        const unsigned char* crp = yc[1].ptr<unsigned char>(y);
        const unsigned char* cbp = yc[2].ptr<unsigned char>(y);
        unsigned char* rp = reliable.ptr<unsigned char>(y);
        unsigned char* smp = skinMask.ptr<unsigned char>(y);
        for (int x = 0; x < proxy.cols; ++x) {
            const float L = lp[x], a = ap[x], bb = bp[x];
            lValues.push_back(L);
            localLStdValues.push_back(lsp[x]);
            satValues.push_back(static_cast<float>(hp[x]) / 255.0f);
            const bool rel = cp[x] < 12.0f && L > 18.0f && L < 96.0f && sp[x] < 6.0f;
            if (rel) {
                rp[x] = 255;
                ++reliableCount;
                neutralA.push_back(a);
                neutralB.push_back(bb);
            }
            if (L > 90.0f) ++brightCount;
            if (L > 98.5f) ++whiteCount;
            if (L < 10.0f) ++darkCount;
            if (L >= 25.0f && L <= 75.0f) ++midCount;

            if (L < 35.0f) ++sceneDarkCount;
            if (L > 80.0f) ++sceneBrightCount;
            if (y < sceneTopRows) {
                ++sceneTopCount;
                if (L > 8.0f && L < 68.0f && bb < -4.0f) ++sceneTopCoolCount;
            }

            const bool skin = crp[x] >= 133 && crp[x] <= 180 && cbp[x] >= 77 && cbp[x] <= 135 &&
                              yp[x] >= 35 && a > 4.0f && a < 28.0f && bb > 2.0f && bb < 32.0f && L > 20.0f && L < 92.0f;
            if (skin) {
                smp[x] = 255;
                ++skinCount;
                skinC.push_back(cp[x]);
                skinA.push_back(a);
                skinB.push_back(bb);
            }
        }
    }

    const float invTotal = 1.0f / static_cast<float>(std::max<std::size_t>(1, proxy.total()));
    out.neutral_coverage = static_cast<float>(reliableCount) * invTotal;
    out.skin_coverage = static_cast<float>(skinCount) * invTotal;
    out.skin_bias = std::isfinite(quantile(skinC, 0.5)) ? quantile(skinC, 0.5) : 0.0f;
    out.tone_dark_ratio = static_cast<float>(darkCount) * invTotal;
    out.tone_highlight_ratio = static_cast<float>(brightCount) * invTotal;
    out.tone_mid_balance = static_cast<float>(midCount) * invTotal;

    float skinComponentCoverage = 0.0f;
    float skinCoherence = 0.0f;
    float skinHueDegrees = 0.0f;
    if (skinCount > 0) {
        cv::Mat labels, stats, centroids;
        const int components = cv::connectedComponentsWithStats(skinMask, labels, stats, centroids, 8, CV_32S);
        int largest = 0;
        for (int i = 1; i < components; ++i) largest = std::max(largest, stats.at<int>(i, cv::CC_STAT_AREA));
        skinComponentCoverage = static_cast<float>(largest) * invTotal;
        skinCoherence = static_cast<float>(largest) / static_cast<float>(skinCount);
        const float sa = quantile(skinA, 0.5);
        const float sb = quantile(skinB, 0.5);
        skinHueDegrees = static_cast<float>(std::atan2(sb, sa) * 180.0 / CV_PI);
        if (skinHueDegrees < 0.0f) skinHueDegrees += 360.0f;
    }
    out.skin_confidence = clamp01(0.5f * clamp01(skinComponentCoverage / 0.02f) +
                                  0.5f * clamp01(skinCoherence / 0.40f));
    const bool coherentSkin = out.skin_coverage >= 0.04f && skinComponentCoverage >= 0.02f && skinCoherence >= 0.40f;
    const bool abnormalSkin = out.skin_bias < 11.0f || out.skin_bias > 24.0f ||
                              skinHueDegrees > 62.0f || skinHueDegrees < 25.0f;
    const bool skinEvidence = coherentSkin && abnormalSkin;

    float bias = std::numeric_limits<float>::quiet_NaN();
    if (reliableCount > 100) {
        const float na = quantile(neutralA, 0.5);
        const float nb = quantile(neutralB, 0.5);
        bias = std::hypot(na, nb);
        out.neutral_bias_strength = bias;
    }

    struct RegionVector { float a = 0.0f; float b = 0.0f; int count = 0; };
    std::vector<RegionVector> regions;
    for (int gy = 0; gy < 3; ++gy) {
        for (int gx = 0; gx < 3; ++gx) {
            const int y0 = gy * proxy.rows / 3, y1 = (gy + 1) * proxy.rows / 3;
            const int x0 = gx * proxy.cols / 3, x1 = (gx + 1) * proxy.cols / 3;
            std::vector<float> ra, rb;
            int count = 0;
            for (int y = y0; y < y1; ++y) {
                const unsigned char* rp = reliable.ptr<unsigned char>(y);
                const float* ap = lc[1].ptr<float>(y);
                const float* bp = lc[2].ptr<float>(y);
                for (int x = x0; x < x1; ++x) if (rp[x]) { ++count; ra.push_back(ap[x]); rb.push_back(bp[x]); }
            }
            const double area = static_cast<double>(std::max(1, (y1 - y0) * (x1 - x0)));
            if (static_cast<double>(count) >= std::max(50.0, 0.002 * area)) {
                const float av = quantile(std::move(ra), 0.5), bv = quantile(std::move(rb), 0.5);
                if (std::hypot(av, bv) > 0.5f) regions.push_back({av, bv, count});
            }
        }
    }
    out.neutral_anchor_count = static_cast<int>(regions.size());

    float agreement = std::numeric_limits<float>::quiet_NaN();
    if (!regions.empty()) {
        double sumw = 0.0, dx = 0.0, dy = 0.0, ma = 0.0, mb = 0.0;
        for (const auto& r : regions) {
            const double mag = std::hypot(r.a, r.b), w = static_cast<double>(r.count);
            dx += w * r.a / std::max(1.0e-6, mag);
            dy += w * r.b / std::max(1.0e-6, mag);
            ma += w * r.a; mb += w * r.b; sumw += w;
        }
        agreement = static_cast<float>(std::hypot(dx / sumw, dy / sumw));
        out.neutral_direction_agreement = agreement;
        ma /= sumw; mb /= sumw;
        double variance = 0.0;
        for (const auto& r : regions) {
            const double da = r.a - ma, db = r.b - mb;
            variance += static_cast<double>(r.count) * (da * da + db * db);
        }
        out.regional_cast_variance = static_cast<float>(std::sqrt(variance / sumw));
    }

    const float sat = quantile(satValues, 0.5);
    const float p10 = quantile(lValues, 0.1);
    const float p50 = quantile(lValues, 0.5);
    const float p90 = quantile(lValues, 0.9);
    const float localLContrast = quantile(localLStdValues, 0.5);
    const float white = static_cast<float>(whiteCount) * invTotal;
    const bool highlightCompression = out.tone_highlight_ratio > 0.14f && white < 0.012f && (p90 - p50) > 35.0f;
    const bool smoothGrayField = localLContrast < 3.5f && out.neutral_coverage > 0.33f;
    const bool darkMidCompression = out.tone_dark_ratio > 0.10f && out.tone_dark_ratio < 0.65f &&
                                    p50 < 45.0f && localLContrast < 6.0f;
    const bool brightMidCompression = p50 > 75.0f && out.tone_highlight_ratio > 0.10f;
    const bool narrowGrayRange = (p90 - p10) < 25.0f && localLContrast < 4.0f;
    const bool toneEvidence = highlightCompression || smoothGrayField || darkMidCompression ||
                              brightMidCompression || narrowGrayRange;

    const float sceneDarkRatio = static_cast<float>(sceneDarkCount) * invTotal;
    const float sceneBrightRatio = static_cast<float>(sceneBrightCount) * invTotal;
    const float sceneTopCoolRatio = static_cast<float>(sceneTopCoolCount) /
                                    static_cast<float>(std::max<std::size_t>(1, sceneTopCount));
    const bool sceneGuardCandidate = sceneTopCoolRatio >= 0.30f &&
                                     sceneDarkRatio >= 0.40f &&
                                     sceneBrightRatio >= 0.006f &&
                                     p50 <= 45.0f;
    if (sceneGuardCandidate) {
        const SceneAdmissionResult sceneProbe = probeSceneAdmission(bgr);
        out.scene_guard_required = sceneProbe.active;
        if (sceneProbe.active) {
            out.positive_evidence = sceneProbe.stage == "blue_hour"
                ? "scene_guard_blue_hour_confirmed"
                : "scene_guard_night_confirmed";
        }
    }

    const bool mixedEvidence = std::isfinite(bias) && bias < 4.2f && out.neutral_coverage < 0.14f &&
                               std::isfinite(agreement) && agreement < 0.72f && sat > 0.50f && !skinEvidence;
    bool colorEvidence = std::isfinite(bias) && bias >= 3.5f;
    if (!colorEvidence && std::isfinite(bias) && bias >= 2.7f && skinEvidence && toneEvidence) colorEvidence = true;

    out.color_need = colorEvidence;
    out.skin_need = skinEvidence;
    out.tone_need = toneEvidence;
    out.local_need = mixedEvidence;

    if (!colorEvidence && !mixedEvidence) {
        if (std::isfinite(bias) && bias < 3.5f) {
            out.route = "NO_OP";
            out.lighting_class = "normal_or_scene";
            out.negative_evidence = bias < 2.7f ? "low_global_bias" : "global_bias_below_wb_gate";
            out.decision_reason = bias < 2.7f ? "neutral_bias_low" : "neutral_bias_below_wb_gate";
            const float margin = (3.5f - bias) / 3.5f;
            out.confidence = clamp01(0.78f + 0.18f * clamp01(margin));
        } else {
            out.route = "HEAVY_FALLBACK";
            out.lighting_class = "uncertain";
            out.confidence = 0.30f;
        }
    } else if (mixedEvidence) {
        out.route = "MIXED_LIGHT";
        out.lighting_class = "mixed_light";
        out.positive_evidence = "localized_saturated_light|regional_direction_conflict";
        out.negative_evidence = "global_wb_blocked_by_spatial_conflict";
        out.decision_reason = "low_neutral_coverage+regional_direction_conflict+saturated_scene";
        const float margin = std::min({(4.2f - bias) / 4.2f, (0.14f - out.neutral_coverage) / 0.14f,
                                       (0.72f - agreement) / 0.72f, (sat - 0.50f) / 0.50f});
        out.confidence = clamp01(0.75f + 0.20f * clamp01(margin));
    } else if (colorEvidence) {
        out.lighting_class = "global_cast";
        if (toneEvidence && skinEvidence) {
            out.route = "WB_TONE_SKIN";
            out.positive_evidence = "global_cast|tone_evidence|coherent_skin_anomaly";
            out.decision_reason = "global_cast+tone_evidence+coherent_skin_anomaly";
        } else if (toneEvidence) {
            out.route = "WB_TONE";
            out.positive_evidence = "global_cast|tone_evidence";
            out.decision_reason = "global_cast+tone_evidence";
        } else if (skinEvidence) {
            out.route = "WB_SKIN";
            out.positive_evidence = "global_cast|coherent_skin_anomaly";
            out.decision_reason = "global_cast+coherent_skin_anomaly";
        } else {
            out.route = "WB_ONLY";
            out.positive_evidence = "global_cast";
            out.decision_reason = "global_cast_without_tone_or_skin_evidence";
        }
        const float biasMargin = std::isfinite(bias) ? clamp01((bias - 2.7f) / 6.0f) : 0.0f;
        out.confidence = clamp01(0.80f + 0.16f * biasMargin);
    } else {
        out.route = "HEAVY_FALLBACK";
        out.lighting_class = "uncertain";
        out.confidence = 0.30f;
    }

    if (out.scene_guard_required) {
        const std::string confirmed = out.positive_evidence;
        if (confirmed == "none") out.positive_evidence = "scene_guard_confirmed";
        else if (confirmed.find("scene_guard_") == std::string::npos) out.positive_evidence += "|scene_guard_confirmed";
    }

    out.proxy_ms = std::chrono::duration<double, std::milli>(tProxy - t0).count();
    out.analysis_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    return out;
}

RepairPlanControlDecision selectRepairPlanControl(const RepairPlanEvidence& evidence) {
    RepairPlanControlDecision out;
    const bool sceneSkippingRoute = evidence.route == "NO_OP" || evidence.route == "WB_ONLY" ||
                                    evidence.route == "WB_TONE" || evidence.route == "WB_SKIN" ||
                                    evidence.route == "WB_TONE_SKIN";
    if (evidence.scene_guard_required && sceneSkippingRoute) {
        out.reason = "scene_guard_requires_full_chain";
        return out;
    }

    const bool noOtherNeed = !evidence.color_need && !evidence.skin_need &&
                             !evidence.tone_need && !evidence.local_need;
    if (evidence.route == "NO_OP" && evidence.confidence >= 0.80f && noOtherNeed) {
        out.eligible = true;
        out.route = "NO_OP";
        out.reason = "validated_no_effect_needed";
        return out;
    }
    const bool wbOnlyNeed = evidence.color_need && !evidence.skin_need &&
                            !evidence.tone_need && !evidence.local_need;
    if (evidence.route == "WB_ONLY" && evidence.confidence >= 0.84f && wbOnlyNeed) {
        out.eligible = true;
        out.route = "WB_ONLY";
        out.reason = "validated_global_wb_only";
    }
    const bool wbToneNeed = evidence.color_need && evidence.tone_need &&
                            !evidence.skin_need && !evidence.local_need;
    if (evidence.route == "WB_TONE" && evidence.confidence >= 0.82f && wbToneNeed) {
        out.eligible = true;
        out.route = "WB_TONE";
        out.reason = "validated_global_wb_tone";
    }
    const bool wbSkinNeed = evidence.color_need && evidence.skin_need &&
                            !evidence.tone_need && !evidence.local_need;
    if (evidence.route == "WB_SKIN" && evidence.confidence >= 0.91f && wbSkinNeed &&
        evidence.skin_confidence >= 0.90f && evidence.skin_coverage >= 0.04f) {
        out.eligible = true;
        out.route = "WB_SKIN";
        out.reason = "validated_global_wb_skin";
    }
    const bool wbToneSkinNeed = evidence.color_need && evidence.tone_need &&
                                evidence.skin_need && !evidence.local_need;
    if (evidence.route == "WB_TONE_SKIN" && evidence.confidence >= 0.80f && wbToneSkinNeed) {
        out.eligible = true;
        out.route = "WB_TONE_SKIN";
        out.reason = "validated_global_wb_tone_skin";
    }
    const bool mixedLightNeed = !evidence.color_need && !evidence.skin_need &&
                                evidence.tone_need && evidence.local_need;
    if (evidence.route == "MIXED_LIGHT" && evidence.confidence >= 0.79f && mixedLightNeed) {
        out.eligible = true;
        out.route = "MIXED_LIGHT";
        out.reason = "validated_mixed_light_scene_without_global_wb";
    }

    return out;
}

} // namespace restore