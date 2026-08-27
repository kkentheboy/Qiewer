#include "restore_engine.h"
#include "tone_model_data.h"
#include "restore_skin_v13.h"

#include <opencv2/core/ocl.hpp>
#include <opencv2/core/bufferpool.hpp>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/photo.hpp>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <limits>
#include <mutex>
#include <new>
#include <numeric>
#include <optional>
#include <set>
#include <sstream>
#include <stdexcept>
#include <unordered_map>
#include <utility>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace restore {
namespace {

constexpr float kPi = 3.14159265358979323846f;
constexpr int kProxyDim = 640;
constexpr int kAbLutBins = 96;
constexpr const char* kPortVersion = "0.1.14-v13-current-owners-opencv";

inline float clampf(float x, float a, float b) { return std::max(a, std::min(b, x)); }
inline float smoothstep(float a, float b, float x) {
    const float t = clampf((x - a) / (b - a + 1e-8f), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
inline float deg2rad(float x) { return x * kPi / 180.0f; }
inline float rad2deg(float x) { return x * 180.0f / kPi; }
inline float hueDiff(float a, float b) {
    float d = std::fmod(a - b + 540.0f, 360.0f) - 180.0f;
    return std::abs(d);
}

template <class T>
T medianInPlace(std::vector<T>& v) {
    if (v.empty()) return T{};
    const size_t n = v.size();
    auto mid = v.begin() + static_cast<std::ptrdiff_t>(n / 2);
    std::nth_element(v.begin(), mid, v.end());
    T hi = *mid;
    if (n & 1U) return hi;
    auto lo_it = std::max_element(v.begin(), mid);
    return static_cast<T>((*lo_it + hi) * T(0.5));
}

float percentileVector(std::vector<float> v, double p) {
    if (v.empty()) return 0.0f;
    p = std::max(0.0, std::min(100.0, p));
    const double pos = (p / 100.0) * static_cast<double>(v.size() - 1);
    const size_t lo = static_cast<size_t>(std::floor(pos));
    const size_t hi = static_cast<size_t>(std::ceil(pos));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(lo), v.end());
    const float vlo = v[lo];
    if (hi == lo) return vlo;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(hi), v.end());
    const float vhi = v[hi];
    const float f = static_cast<float>(pos - static_cast<double>(lo));
    return vlo + (vhi - vlo) * f;
}

struct HistogramL {
    static constexpr int kBins = 65536;
    std::vector<uint32_t> bins;
    uint64_t count = 0;
    HistogramL() : bins(kBins, 0) {}
};

HistogramL histogramL(const cv::Mat& L) {
    CV_Assert(L.type() == CV_32F);
    HistogramL h;
    for (int y = 0; y < L.rows; ++y) {
        const float* p = L.ptr<float>(y);
        for (int x = 0; x < L.cols; ++x) {
            const float v = p[x];
            if (!std::isfinite(v)) continue;
            const float q = clampf(v, 0.0f, 100.0f);
            const int idx = std::min(HistogramL::kBins - 1,
                                     std::max(0, static_cast<int>(q * ((HistogramL::kBins - 1) / 100.0f) + 0.5f)));
            ++h.bins[static_cast<size_t>(idx)];
            ++h.count;
        }
    }
    return h;
}

float percentileFromHistogram(const HistogramL& h, double p) {
    if (h.count == 0) return 0.0f;
    const double target = (p / 100.0) * static_cast<double>(h.count - 1);
    uint64_t cum = 0;
    for (int i = 0; i < HistogramL::kBins; ++i) {
        const uint64_t next = cum + h.bins[static_cast<size_t>(i)];
        if (target < static_cast<double>(next))
            return 100.0f * static_cast<float>(i) / static_cast<float>(HistogramL::kBins - 1);
        cum = next;
    }
    return 100.0f;
}

cv::Mat makeProxy(const cv::Mat& src, int max_dim = kProxyDim) {
    const int m = std::max(src.rows, src.cols);
    if (m <= max_dim) return src.clone();
    const double s = static_cast<double>(max_dim) / static_cast<double>(m);
    cv::Mat out;
    cv::resize(src, out, cv::Size(std::max(1, static_cast<int>(std::nearbyint(src.cols * s))),
                                 std::max(1, static_cast<int>(std::nearbyint(src.rows * s)))), 0, 0, cv::INTER_AREA);
    return out;
}

cv::Mat bgrToRgbFloat(const cv::Mat& bgr) {
    cv::Mat f;
    if (bgr.depth() == CV_8U) bgr.convertTo(f, CV_32F, 1.0 / 255.0);
    else if (bgr.depth() == CV_16U) bgr.convertTo(f, CV_32F, 1.0 / 65535.0);
    else bgr.convertTo(f, CV_32F);
    cv::Mat rgb;
    if (f.channels() == 4) cv::cvtColor(f, rgb, cv::COLOR_BGRA2RGB);
    else if (f.channels() == 1) cv::cvtColor(f, rgb, cv::COLOR_GRAY2RGB);
    else cv::cvtColor(f, rgb, cv::COLOR_BGR2RGB);
    cv::min(rgb, 1.0, rgb);
    cv::max(rgb, 0.0, rgb);
    return rgb;
}

cv::Mat rgbFloatToBgr8(const cv::Mat& rgb) {
    cv::Mat clipped;
    cv::min(rgb, 1.0, clipped);
    cv::max(clipped, 0.0, clipped);
    cv::Mat bgrf;
    cv::cvtColor(clipped, bgrf, cv::COLOR_RGB2BGR);
    cv::Mat bgr8;
    bgrf.convertTo(bgr8, CV_8U, 255.0, 0.0);
    return bgr8;
}

// Python Restore writes its float RGB result as JPEG Q95 4:4:4 before R10.8
// reads it again. Product parity requires that quantization/JPEG step; keep it
// fully in memory so no temporary file I/O is introduced.
cv::Mat rgbFloatToRgb8(const cv::Mat& rgb) {
    CV_Assert(rgb.type() == CV_32FC3);
    cv::Mat clipped;
    cv::min(rgb, 1.0, clipped);
    cv::max(clipped, 0.0, clipped);
    cv::Mat rgb8;
    clipped.convertTo(rgb8, CV_8U, 255.0, 0.0);
    return rgb8;
}

cv::Mat jpeg95BridgeRgb8ToBgr(const cv::Mat& rgb8) {
    CV_Assert(rgb8.type() == CV_8UC3);
    cv::Mat bgr8;
    cv::cvtColor(rgb8, bgr8, cv::COLOR_RGB2BGR);
    std::vector<unsigned char> encoded;
    const std::vector<int> params = {
        cv::IMWRITE_JPEG_QUALITY, 95,
        cv::IMWRITE_JPEG_SAMPLING_FACTOR, cv::IMWRITE_JPEG_SAMPLING_FACTOR_444
    };
    if (!cv::imencode(".jpg", bgr8, encoded, params))
        throw std::runtime_error("Restore Q95 bridge JPEG encode failed");
    cv::Mat packed(1, static_cast<int>(encoded.size()), CV_8U, encoded.data());
    cv::Mat decoded = cv::imdecode(packed, cv::IMREAD_COLOR);
    if (decoded.empty())
        throw std::runtime_error("Restore Q95 bridge JPEG decode failed");
    return decoded;
}

cv::Mat rgbToLab(const cv::Mat& rgb) {
    cv::Mat lab;
    cv::cvtColor(rgb, lab, cv::COLOR_RGB2Lab);
    return lab;
}

cv::Mat labToRgb(const cv::Mat& lab) {
    cv::Mat rgb;
    cv::cvtColor(lab, rgb, cv::COLOR_Lab2RGB);
    cv::min(rgb, 1.0, rgb);
    cv::max(rgb, 0.0, rgb);
    return rgb;
}

void splitLab(const cv::Mat& lab, cv::Mat& L, cv::Mat& a, cv::Mat& b) {
    std::vector<cv::Mat> ch;
    cv::split(lab, ch);
    L = ch[0]; a = ch[1]; b = ch[2];
}

// -----------------------------------------------------------------------------
// V54 colour evidence / restoration port.
// -----------------------------------------------------------------------------

struct FieldSample {
    float a = 0.0f;
    float b = 0.0f;
    float x = 0.0f;
    float y = 0.0f;
    float luma = 0.0f;
};

std::vector<FieldSample> fieldSamplesFromLab(const cv::Mat& lab) {
    CV_Assert(lab.type() == CV_32FC3);
    cv::Mat L, a, b; splitLab(lab, L, a, b);
    L *= (1.0f / 100.0f);
    cv::Mat C; cv::magnitude(a, b, C);
    std::vector<float> cvals; cvals.reserve(C.total());
    for (int y = 0; y < C.rows; ++y) {
        const float* cp = C.ptr<float>(y);
        cvals.insert(cvals.end(), cp, cp + C.cols);
    }
    const float cthr = percentileVector(std::move(cvals), 55.0);
    std::vector<FieldSample> rows;
    constexpr std::array<std::pair<float,float>,4> bands{{
        {0.18f,0.38f},{0.38f,0.58f},{0.58f,0.76f},{0.76f,0.92f}
    }};
    for (int gy = 0; gy < 4; ++gy) {
        const int y0 = gy * L.rows / 4, y1 = (gy + 1) * L.rows / 4;
        for (int gx = 0; gx < 4; ++gx) {
            const int x0 = gx * L.cols / 4, x1 = (gx + 1) * L.cols / 4;
            for (auto [lo, hi] : bands) {
                std::vector<float> av, bv;
                for (int y = y0; y < y1; ++y) {
                    const float* lp = L.ptr<float>(y); const float* ap = a.ptr<float>(y);
                    const float* bp = b.ptr<float>(y); const float* cp = C.ptr<float>(y);
                    for (int x = x0; x < x1; ++x) {
                        if (lp[x] > 0.18f && lp[x] < 0.92f && cp[x] < cthr && lp[x] >= lo && lp[x] < hi) {
                            av.push_back(ap[x]); bv.push_back(bp[x]);
                        }
                    }
                }
                if (av.size() < 180) continue;
                const float va = medianInPlace(av), vb = medianInPlace(bv);
                if (std::hypot(va, vb) < 1.0f) continue;
                rows.push_back({va, vb, (gx + 0.5f) / 4.0f, (gy + 0.5f) / 4.0f, (lo + hi) * 0.5f});
            }
        }
    }
    return rows;
}

float vividCounterPenaltyExact(const cv::Mat& rgb, float cast_angle, float raw_conf, float field_mag) {
    if (raw_conf < 0.48f) return 0.0f;
    const int H = rgb.rows, W = rgb.cols;
    const double scale = std::min(1.0, 320.0 / static_cast<double>(std::max(H, W)));
    cv::Mat work;
    if (scale < 0.999) {
        cv::resize(rgb, work,
                   cv::Size(std::max(1, static_cast<int>(std::nearbyint(W * scale))),
                            std::max(1, static_cast<int>(std::nearbyint(H * scale)))),
                   0, 0, cv::INTER_AREA);
    } else work = rgb;
    cv::Mat lab = rgbToLab(work), L, a, b; splitLab(lab, L, a, b);
    cv::Mat C; cv::magnitude(a, b, C);
    std::vector<float> bodyC; bodyC.reserve(C.total());
    int body_n = 0;
    for (int y = 0; y < C.rows; ++y) {
        const float* lp = L.ptr<float>(y); const float* cp = C.ptr<float>(y);
        for (int x = 0; x < C.cols; ++x) if (lp[x] > 8.0f && lp[x] < 96.5f) { bodyC.push_back(cp[x]); ++body_n; }
    }
    if (body_n < 256) return 0.0f;
    const float c72 = percentileVector(bodyC, 72.0);
    const float cthr = clampf(std::max(23.0f, c72 + 1.5f), 23.0f, 34.0f);
    cv::Mat hue(C.size(), CV_32F), diff(C.size(), CV_32F), opp(C.size(), CV_32F);
    cv::Mat vivid(C.size(), CV_8U, cv::Scalar(0)), cand(C.size(), CV_8U, cv::Scalar(0));
    int cand_n = 0;
    for (int y = 0; y < C.rows; ++y) {
        const float* lp = L.ptr<float>(y); const float* ap = a.ptr<float>(y); const float* bp = b.ptr<float>(y); const float* cp = C.ptr<float>(y);
        float* hp = hue.ptr<float>(y); float* dp = diff.ptr<float>(y); float* op = opp.ptr<float>(y);
        unsigned char* vp = vivid.ptr<unsigned char>(y); unsigned char* mp = cand.ptr<unsigned char>(y);
        for (int x = 0; x < C.cols; ++x) {
            const float h = std::fmod(rad2deg(std::atan2(bp[x], ap[x])) + 360.0f, 360.0f);
            const float d = hueDiff(h, cast_angle);
            const float ow = smoothstep(108.0f, 154.0f, d);
            hp[x] = h; dp[x] = d; op[x] = ow;
            const bool vv = (cp[x] > cthr && lp[x] > 8.0f && lp[x] < 96.5f);
            vp[x] = vv ? 1 : 0;
            if (vv && ow > 0.22f) { mp[x] = 1; ++cand_n; }
        }
    }
    if (cand_n < std::max(48, static_cast<int>(0.0020 * cand.total()))) return 0.0f;
    cv::Mat morph;
    cv::morphologyEx(cand, morph, cv::MORPH_CLOSE, cv::Mat::ones(5,5,CV_8U));
    cv::morphologyEx(morph, morph, cv::MORPH_OPEN, cv::Mat::ones(3,3,CV_8U));
    cv::Mat labels, stats, centroids;
    const int n = cv::connectedComponentsWithStats(morph, labels, stats, centroids, 8, CV_32S);
    const float image_area = static_cast<float>(morph.total());
    const int min_area = std::max(40, static_cast<int>(0.0025f * image_area));
    float best_score = 0.0f;
    for (int id = 1; id < n; ++id) {
        if (stats.at<int>(id, cv::CC_STAT_AREA) < min_area) continue;
        std::vector<float> valsC, valsD, valsH;
        int core_area = 0;
        for (int y = 0; y < labels.rows; ++y) {
            const int* ip = labels.ptr<int>(y); const unsigned char* cp0 = cand.ptr<unsigned char>(y);
            const float* cp = C.ptr<float>(y); const float* dp = diff.ptr<float>(y); const float* hp = hue.ptr<float>(y);
            for (int x = 0; x < labels.cols; ++x) if (ip[x] == id && cp0[x]) {
                ++core_area; valsC.push_back(cp[x]); valsD.push_back(dp[x]); valsH.push_back(hp[x]);
            }
        }
        if (core_area < min_area) continue;
        const float ar = core_area / image_area;
        const float medC = percentileVector(valsC, 50.0), medD = percentileVector(valsD, 50.0);
        double sx = 0.0, sy = 0.0;
        for (float h : valsH) { sx += std::cos(deg2rad(h)); sy += std::sin(deg2rad(h)); }
        const float coh = static_cast<float>(std::hypot(sx, sy) / std::max<size_t>(1, valsH.size()));
        if (coh < 0.58f) continue;
        const float mean_h = std::fmod(rad2deg(std::atan2(static_cast<float>(sy), static_cast<float>(sx))) + 360.0f, 360.0f);
        int family_n = 0;
        for (int y = 0; y < hue.rows; ++y) {
            const float* hp = hue.ptr<float>(y); const float* op = opp.ptr<float>(y); const unsigned char* vp = vivid.ptr<unsigned char>(y);
            for (int x = 0; x < hue.cols; ++x) if (vp[x] && hueDiff(hp[x], mean_h) < 26.0f && op[x] > 0.12f) ++family_n;
        }
        const float family_cov = family_n / image_area;
        const int bw = stats.at<int>(id, cv::CC_STAT_WIDTH), bh = stats.at<int>(id, cv::CC_STAT_HEIGHT);
        const float fill = static_cast<float>(core_area) / std::max(1, bw * bh);
        const float area_score = smoothstep(0.010f, 0.080f, ar);
        const float family_score = smoothstep(0.022f, 0.135f, family_cov);
        const float chroma_score = smoothstep(cthr + 1.5f, cthr + 17.0f, medC);
        const float opposition_score = smoothstep(102.0f, 145.0f, medD);
        const float coherence_score = smoothstep(0.60f, 0.90f, coh);
        const float continuity = 0.68f + 0.32f * smoothstep(0.24f, 0.62f, fill);
        const float spatial = area_score * (0.72f + 0.28f * family_score);
        best_score = std::max(best_score, clampf(spatial * chroma_score * opposition_score * coherence_score * continuity, 0.0f, 1.0f));
    }
    if (best_score <= 0.0f) return 0.0f;
    const float persistence = smoothstep(9.0f,16.0f,field_mag) * smoothstep(0.80f,0.94f,raw_conf);
    return clampf(best_score * (0.66f - 0.10f * persistence), 0.0f, 0.66f);
}

struct NeutralEvidence { float quality=0.0f, penalty=0.0f; };
NeutralEvidence neutralEvidenceExact(const cv::Mat& lab, const std::vector<FieldSample>& rows, float angle, float fieldR, float fieldMag) {
    cv::Mat L,a,b; splitLab(lab,L,a,b); cv::Mat C; cv::magnitude(a,b,C);
    std::vector<float> cb; cb.reserve(C.total());
    for(int y=0;y<C.rows;++y){const float*lp=L.ptr<float>(y);const float*cp=C.ptr<float>(y);for(int x=0;x<C.cols;++x)if(lp[x]>10.0f&&lp[x]<96.0f)cb.push_back(cp[x]);}
    if(cb.size()<256) return {};
    const float p20=percentileVector(cb,20.0);
    size_t n10=0,n16=0,n30=0; for(float v:cb){n10+=v<10.0f;n16+=v<16.0f;n30+=v>30.0f;}
    const float cov10=static_cast<float>(n10)/cb.size(), cov16=static_cast<float>(n16)/cb.size(), vivid=static_cast<float>(n30)/cb.size();
    const float absolute=clampf(0.40f*smoothstep(0.025f,0.14f,cov10)+0.34f*smoothstep(0.08f,0.28f,cov16)+0.26f*(1.0f-smoothstep(13.0f,25.0f,p20)),0.0f,1.0f);
    float recoverability=0.0f;
    if(rows.size()>=6){
        const float ux=std::cos(deg2rad(angle)), uy=std::sin(deg2rad(angle));
        std::vector<float> par; par.reserve(rows.size()); std::vector<float> mags; mags.reserve(rows.size()); std::vector<float> validPar;
        for(const auto&r:rows){const float m=std::hypot(r.a,r.b)+1e-6f;const float q=r.a*ux+r.b*uy;mags.push_back(m);par.push_back(q);if(q>1.0f)validPar.push_back(q);}
        if(validPar.size()>=4){
            float common=percentileVector(validPar,50.0); if(fieldMag>0.0f)common=clampf(common,1.0f,std::max(1.0f,1.20f*fieldMag));
            std::vector<float> after,gain; after.reserve(rows.size());gain.reserve(rows.size());
            std::array<bool,16> cells{}; std::array<bool,4> bands{}; int pos=0;
            for(size_t i=0;i<rows.size();++i){const float aa=rows[i].a-common*ux,bb=rows[i].b-common*uy;const float af=std::hypot(aa,bb);after.push_back(af);const float g=clampf((mags[i]-af)/mags[i],-1.0f,1.0f);gain.push_back(g);if(g>0.20f){++pos;int gx=std::min(3,std::max(0,static_cast<int>(rows[i].x*4.0f)));int gy=std::min(3,std::max(0,static_cast<int>(rows[i].y*4.0f)));cells[gy*4+gx]=true;int bi=rows[i].luma<0.38f?0:(rows[i].luma<0.58f?1:(rows[i].luma<0.76f?2:3));bands[bi]=true;}}
            const float recover_frac=static_cast<float>(pos)/rows.size(); const float recover_gain=std::max(0.0f,percentileVector(gain,50.0));
            const float residual=percentileVector(after,50.0)/(percentileVector(mags,50.0)+1e-6f);
            const float spatial=static_cast<float>(std::count(cells.begin(),cells.end(),true))/16.0f; const float lcov=static_cast<float>(std::count(bands.begin(),bands.end(),true))/4.0f;
            const float convergence=1.0f-smoothstep(0.72f,0.98f,residual);
            recoverability=clampf(0.34f*smoothstep(0.22f,0.58f,recover_gain)+0.30f*smoothstep(0.35f,0.78f,recover_frac)+0.18f*convergence+0.10f*smoothstep(0.25f,0.75f,spatial)+0.08f*smoothstep(0.25f,0.75f,lcov),0.0f,1.0f);
        }
    }
    const float persistence=clampf(smoothstep(0.76f,0.94f,fieldR)*smoothstep(7.0f,14.5f,fieldMag),0.0f,1.0f);
    NeutralEvidence out; out.quality=clampf(std::max({absolute,recoverability,0.42f*persistence}),0.0f,1.0f);
    out.penalty=clampf(0.24f*(1.0f-std::max(absolute,recoverability))*smoothstep(0.18f,0.52f,vivid)*(1.0f-0.55f*persistence),0.0f,0.24f); return out;
}

struct MaterialEvidence { float score=0.0f, penalty=0.0f; };
MaterialEvidence dominantVividMaterialExact(const cv::Mat& rgb,float castAngle,float neutralQuality,float fieldMag,float fieldR,float fieldAligned){
    const int H=rgb.rows,W=rgb.cols;const double sc=std::min(1.0,360.0/static_cast<double>(std::max(H,W)));cv::Mat arr;
    if(sc<0.999)cv::resize(rgb,arr,cv::Size(std::max(1,static_cast<int>(std::nearbyint(W*sc))),std::max(1,static_cast<int>(std::nearbyint(H*sc)))),0,0,cv::INTER_AREA);else arr=rgb;
    cv::Mat lab=rgbToLab(arr),hsv;cv::cvtColor(arr,hsv,cv::COLOR_RGB2HSV);cv::Mat L,a,b;splitLab(lab,L,a,b);cv::Mat C;cv::magnitude(a,b,C);
    std::vector<float> bodyC;for(int y=0;y<C.rows;++y){const float*lp=L.ptr<float>(y);const float*cp=C.ptr<float>(y);for(int x=0;x<C.cols;++x)if(lp[x]>8.0f&&lp[x]<97.0f)bodyC.push_back(cp[x]);}if(bodyC.size()<256)return{};
    const float cthr=clampf(std::max(24.0f,percentileVector(bodyC,68.0)+1.0f),24.0f,38.0f);std::array<double,36> hist{};cv::Mat vivid(C.size(),CV_8U,cv::Scalar(0));int vividN=0;
    for(int y=0;y<C.rows;++y){const float*lp=L.ptr<float>(y);const float*cp=C.ptr<float>(y);const cv::Vec3f*hp=hsv.ptr<cv::Vec3f>(y);unsigned char*vp=vivid.ptr<unsigned char>(y);for(int x=0;x<C.cols;++x)if(lp[x]>8.0f&&lp[x]<97.0f&&cp[x]>cthr&&hp[x][1]>0.32f){vp[x]=1;++vividN;int id=std::min(35,std::max(0,static_cast<int>(hp[x][0]/360.0f*36.0f)));hist[id]+=clampf(cp[x]/cthr,1.0f,2.5f);}}
    if(vividN<128)return{};int peak=static_cast<int>(std::max_element(hist.begin(),hist.end())-hist.begin());const float h0=(peak+0.5f)*10.0f;cv::Mat family(C.size(),CV_8U,cv::Scalar(0));int famN=0;
    for(int y=0;y<C.rows;++y){const cv::Vec3f*hp=hsv.ptr<cv::Vec3f>(y);const unsigned char*vp=vivid.ptr<unsigned char>(y);unsigned char*fp=family.ptr<unsigned char>(y);for(int x=0;x<C.cols;++x)if(vp[x]&&hueDiff(hp[x][0],h0)<24.0f){fp[x]=1;++famN;}}
    const float famCov=static_cast<float>(famN)/family.total();if(famN<96)return{};cv::Mat m;cv::morphologyEx(family,m,cv::MORPH_CLOSE,cv::Mat::ones(5,5,CV_8U));cv::morphologyEx(m,m,cv::MORPH_OPEN,cv::Mat::ones(3,3,CV_8U));cv::Mat labels,stats,cent;int n=cv::connectedComponentsWithStats(m,labels,stats,cent,8,CV_32S);float bestCov=0,coh=0,mh=0,medC=0;const float total=static_cast<float>(m.total());
    for(int id=1;id<n;++id){std::vector<float> hs,cs;int area=0;for(int y=0;y<labels.rows;++y){const int*ip=labels.ptr<int>(y);const unsigned char*fp=family.ptr<unsigned char>(y);const cv::Vec3f*hp=hsv.ptr<cv::Vec3f>(y);const float*cp=C.ptr<float>(y);for(int x=0;x<labels.cols;++x)if(ip[x]==id&&fp[x]){++area;hs.push_back(hp[x][0]);cs.push_back(cp[x]);}}if(area<std::max(48,static_cast<int>(0.0025f*total)))continue;float cov=area/total;if(cov>bestCov){double sx=0,sy=0;for(float h:hs){sx+=std::cos(deg2rad(h));sy+=std::sin(deg2rad(h));}coh=static_cast<float>(std::hypot(sx,sy)/std::max<size_t>(1,hs.size()));mh=std::fmod(rad2deg(std::atan2(static_cast<float>(sy),static_cast<float>(sx)))+360.0f,360.0f);medC=percentileVector(cs,50.0);bestCov=cov;}}
    if(bestCov<=0)return{};const float diff=hueDiff(mh,castAngle);const float aligned=1.0f-smoothstep(38.0f,82.0f,diff);const float score=clampf(smoothstep(0.010f,0.085f,bestCov)*smoothstep(0.025f,0.18f,famCov)*smoothstep(cthr+1.0f,cthr+15.0f,medC)*smoothstep(0.58f,0.90f,coh)*aligned,0.0f,1.0f);const float persistence=clampf(smoothstep(8.5f,16.0f,fieldMag)*smoothstep(0.78f,0.94f,fieldR)*smoothstep(0.65f,0.90f,fieldAligned),0.0f,1.0f);const float scale=0.04f+0.50f*(1.0f-clampf(neutralQuality,0.0f,1.0f));return{score,clampf(score*scale*(1.0f-0.72f*persistence),0.0f,0.42f)};
}

float splitStructureFactorExact(const std::vector<FieldSample>& rows,float materialScore){
    if(rows.size()<6)return 1.0f;cv::Mat data(static_cast<int>(rows.size()),2,CV_32F);for(int i=0;i<data.rows;++i){float m=std::hypot(rows[i].a,rows[i].b)+1e-8f;data.at<float>(i,0)=rows[i].a/m;data.at<float>(i,1)=rows[i].b/m;}cv::Mat labels,cent;cv::TermCriteria crit(cv::TermCriteria::EPS|cv::TermCriteria::MAX_ITER,100,1e-5);cv::kmeans(data,2,labels,crit,12,cv::KMEANS_PP_CENTERS,cent);int n0=cv::countNonZero(labels==0),n1=labels.rows-n0;if(std::min(n0,n1)<2)return 1.0f;double l0=0,l1=0,x0=0,y0=0,x1=0,y1=0;for(int i=0;i<labels.rows;++i){int id=labels.at<int>(i,0);const auto&r=rows[i];if(id==0){l0+=r.luma;x0+=r.x;y0+=r.y;}else{l1+=r.luma;x1+=r.x;y1+=r.y;}}l0/=n0;l1/=n1;x0/=n0;y0/=n0;x1/=n1;y1/=n1;const float lumGap=static_cast<float>(std::abs(l0-l1));const float spatialGap=static_cast<float>(std::hypot(x0-x1,y0-y1));const float lum=smoothstep(0.075f,0.22f,lumGap),sp=smoothstep(0.16f,0.48f,spatialGap);const float spe=sp*(1.0f-0.45f*materialScore*(1.0f-lum));const float structure=clampf(std::max(lum,0.82f*spe),0.0f,1.0f);return 0.56f+0.44f*structure;
}

void tonalGlobalProbeExact(const cv::Mat& lab,const std::vector<FieldSample>&rows,ColorAnalysis&out){
    cv::Mat L,a,b;splitLab(lab,L,a,b);L*=0.01f;cv::Mat C;cv::magnitude(a,b,C);std::vector<float>cvv;cvv.reserve(C.total());for(int y=0;y<C.rows;++y){const float*cp=C.ptr<float>(y);cvv.insert(cvv.end(),cp,cp+C.cols);}const float cthr=percentileVector(std::move(cvv),55.0);
    auto band=[&](float lo,float hi,float&oa,float&ob,float&om){std::vector<float>av,bv;for(int y=0;y<L.rows;++y){const float*lp=L.ptr<float>(y);const float*ap=a.ptr<float>(y);const float*bp=b.ptr<float>(y);const float*cp=C.ptr<float>(y);for(int x=0;x<L.cols;++x)if(lp[x]>.18f&&lp[x]<.92f&&cp[x]<cthr&&lp[x]>=lo&&lp[x]<hi){av.push_back(ap[x]);bv.push_back(bp[x]);}}if(av.size()<500){oa=ob=om=0;return;}oa=percentileVector(av,50.0);ob=percentileVector(bv,50.0);om=std::hypot(oa,ob);};
    float sa=0,sb=0,sm=0,ma=0,mb=0,mm=0;band(.18f,.38f,sa,sb,sm);band(.38f,.62f,ma,mb,mm);const float ratio=mm/std::max(sm,1e-4f);std::vector<const FieldSample*>mid;for(const auto&r:rows)if(r.luma>=.38f&&r.luma<.62f)mid.push_back(&r);float R=0,ang=0;if(mid.size()>=3){double zx=0,zy=0,ws=0;for(auto*r:mid){float mg=std::hypot(r->a,r->b)+1e-8f,w=clampf(mg,1.0f,20.0f),aa=std::fmod(rad2deg(std::atan2(r->b,r->a))+360.0f,360.0f);zx+=w*std::cos(deg2rad(aa));zy+=w*std::sin(deg2rad(aa));ws+=w;}R=static_cast<float>(std::hypot(zx/ws,zy/ws));ang=std::fmod(rad2deg(std::atan2(static_cast<float>(zy/ws),static_cast<float>(zx/ws)))+360.0f,360.0f);}out.tonal_global_shadow_mag=sm;out.tonal_global_mid_mag=mm;out.tonal_global_mid_to_shadow_ratio=ratio;out.tonal_global_mid_R=R;out.tonal_global_mid_angle=ang;out.tonal_global_mid_a=ma;out.tonal_global_mid_b=mb;out.tonal_global_candidate=(mm>=7.0f&&sm<=6.0f&&ratio>=1.8f&&mid.size()>=3&&R>=0.50f);
}

ColorAnalysis analyzeColorV54(const cv::Mat& rgb) {
    ColorAnalysis out; const cv::Mat lab=rgbToLab(rgb); const auto rows=fieldSamplesFromLab(lab); out.field_samples=static_cast<int>(rows.size()); if(rows.size()<6)return out;
    std::vector<float>mags,angs;mags.reserve(rows.size());angs.reserve(rows.size());double zx=0,zy=0,ws=0;for(const auto&r:rows){float m=std::hypot(r.a,r.b)+1e-8f,a=std::fmod(rad2deg(std::atan2(r.b,r.a))+360.0f,360.0f),w=clampf(m,1.0f,20.0f);mags.push_back(m);angs.push_back(a);zx+=w*std::cos(deg2rad(a));zy+=w*std::sin(deg2rad(a));ws+=w;}const float meanAngle=std::fmod(rad2deg(std::atan2(static_cast<float>(zy/ws),static_cast<float>(zx/ws)))+360.0f,360.0f);const float R=static_cast<float>(std::hypot(zx/ws,zy/ws));int alignedN=0,positiveN=0;const float ux=std::cos(deg2rad(meanAngle)),uy=std::sin(deg2rad(meanAngle));for(size_t i=0;i<rows.size();++i){alignedN+=hueDiff(angs[i],meanAngle)<25.0f;positiveN+=(rows[i].a*ux+rows[i].b*uy)>1.0f;}const float aligned=static_cast<float>(alignedN)/rows.size(),positive=static_cast<float>(positiveN)/rows.size(),med=percentileVector(mags,50.0),magScore=clampf((med-2.0f)/6.0f,0.0f,1.0f),raw=clampf((0.45f*R+0.35f*aligned+0.20f*positive)*magScore,0.0f,1.0f);const float counter=vividCounterPenaltyExact(rgb,meanAngle,raw,med);const float g0=clampf(raw*(1.0f-counter),0.0f,1.0f);
    cv::Mat data(static_cast<int>(rows.size()),2,CV_32F);for(int i=0;i<data.rows;++i){data.at<float>(i,0)=rows[i].a/mags[i];data.at<float>(i,1)=rows[i].b/mags[i];}cv::Mat labels,centers;cv::TermCriteria crit(cv::TermCriteria::EPS|cv::TermCriteria::MAX_ITER,100,1e-5);cv::kmeans(data,2,labels,crit,12,cv::KMEANS_PP_CENTERS,centers);cv::Vec2f c0(centers.at<float>(0,0),centers.at<float>(0,1)),c1(centers.at<float>(1,0),centers.at<float>(1,1));c0/=std::max(1e-8f,std::hypot(c0[0],c0[1]));c1/=std::max(1e-8f,std::hypot(c1[0],c1[1]));const float sep=rad2deg(std::acos(clampf(c0.dot(c1),-1.0f,1.0f)));int n0=cv::countNonZero(labels==0),n1=labels.rows-n0;const float balance=clampf((static_cast<float>(std::min(n0,n1))/labels.rows)/0.35f,0.0f,1.0f);const float s0=clampf(smoothstep(105.0f,160.0f,sep)*balance*magScore,0.0f,1.0f);
    const NeutralEvidence ne=neutralEvidenceExact(lab,rows,meanAngle,R,med);const MaterialEvidence me=dominantVividMaterialExact(rgb,meanAngle,ne.quality,med,R,aligned);const float sf=splitStructureFactorExact(rows,me.score);const float g=clampf(g0*(1.0f-ne.penalty)*(1.0f-me.penalty),0.0f,1.0f),s=clampf(s0*sf,0.0f,1.0f);out.global_cast_conf_raw=raw;out.global_cast_conf=g;out.split_tone_conf=s;out.global_angle=meanAngle;out.field_R=R;out.field_aligned=aligned;out.field_mag=med;out.split_sep=sep;out.split_balance=balance;out.neutral_evidence_quality=ne.quality;out.neutral_evidence_penalty=ne.penalty;out.global_material_score=me.score;out.global_material_penalty=me.penalty;out.split_structure_factor=sf;out.route_ambiguity=clampf(smoothstep(0.50f,0.68f,std::min(g,s))*(1.0f-smoothstep(0.10f,0.26f,std::abs(g-s))),0.0f,1.0f);tonalGlobalProbeExact(lab,rows,out);
    const bool tonalPromote=out.tonal_global_candidate&&g<0.65f&&s<0.55f&&out.tonal_global_mid_R>=0.50f;const bool both=(g>=0.65f&&s>=0.55f&&out.route_ambiguity>0.08f);if(tonalPromote){out.branch="global_cast";out.tonal_global_promoted=true;out.global_angle=out.tonal_global_mid_angle;}else if(both)out.branch="global_split_blend";else if(g>=0.65f&&(s<0.55f||g>=s+0.10f))out.branch="global_cast";else if(s>=0.55f)out.branch="split_tone";else out.branch="none";const float castScore=smoothstep(0.70f,0.90f,g)*smoothstep(6.0f,14.0f,med);out.severe_cast_score=std::sqrt(std::max(0.0f,castScore*smoothstep(0.12f,0.22f,med/64.0f)));return out;
}


std::pair<float,float> robustNeutralShift(const cv::Mat& L,const cv::Mat& a,const cv::Mat& b,const cv::Mat& C){
    std::vector<float> allC; allC.reserve(C.total()); for(int y=0;y<C.rows;++y){const float* p=C.ptr<float>(y);for(int x=0;x<C.cols;++x) allC.push_back(p[x]);}
    float cthr=percentileVector(allC,38.0); std::vector<float> av,bv;
    auto gather=[&](float lmin,float ct){av.clear();bv.clear();for(int y=0;y<L.rows;++y){const float* lp=L.ptr<float>(y);const float* ap=a.ptr<float>(y);const float* bp=b.ptr<float>(y);const float* cp=C.ptr<float>(y);for(int x=0;x<L.cols;++x)if(lp[x]>lmin&&cp[x]<ct){av.push_back(ap[x]);bv.push_back(bp[x]);}}};
    gather(0.42f,cthr); if(av.size()<1000){cthr=percentileVector(allC,52.0);gather(0.35f,cthr);} if(av.empty())return{0.0f,0.0f};
    float loa=percentileVector(av,10),hia=percentileVector(av,90),lob=percentileVector(bv,10),hib=percentileVector(bv,90); std::vector<float> ag,bg;
    for(size_t i=0;i<av.size();++i)if(av[i]>=loa&&av[i]<=hia&&bv[i]>=lob&&bv[i]<=hib){ag.push_back(av[i]);bg.push_back(bv[i]);}
    return {percentileVector(ag,50),percentileVector(bg,50)};
}

cv::Mat globalCastRestore(const cv::Mat& rgb,float conf){
    // Python _v52_global_cast_restore_safe: low-frequency common-field removal only.
    cv::Mat lab=rgbToLab(rgb),L,a,b;splitLab(lab,L,a,b);L*=0.01f;cv::Mat C;cv::magnitude(a,b,C);C+=1e-8f;
    auto [sa,sb]=robustNeutralShift(L,a,b,C);cv::Mat a0=a-1.02f*sa,b0=b-1.02f*sb;
    std::vector<float>allC;allC.reserve(C.total());for(int y=0;y<C.rows;++y){const float*p=C.ptr<float>(y);allC.insert(allC.end(),p,p+C.cols);}float cthr=percentileVector(allC,68.0);
    auto collect=[&](float ct,float lmin,std::vector<float>&va,std::vector<float>&vb){va.clear();vb.clear();for(int y=0;y<L.rows;++y){const float*lp=L.ptr<float>(y);const float*cp=C.ptr<float>(y);const float*ap=a0.ptr<float>(y);const float*bp=b0.ptr<float>(y);for(int x=0;x<L.cols;++x)if(cp[x]<ct&&lp[x]>lmin){va.push_back(ap[x]);vb.push_back(bp[x]);}}};
    std::vector<float>va,vb;collect(cthr,.16f,va,vb);if(va.size()<128){cthr=percentileVector(allC,78.0);collect(cthr,.12f,va,vb);}const float ga=va.empty()?0.0f:percentileVector(va,50.0),gb=vb.empty()?0.0f:percentileVector(vb,50.0);
    const float castx=sa+0.58f*ga,casty=sb+0.58f*gb;const float castmag=std::hypot(castx,casty)+1e-8f;if(castmag<1e-5f)return rgb.clone();const float ux=castx/castmag,uy=casty/castmag,vx=-uy,vy=ux;
    cv::Mat aa(lab.size(),CV_32F),bb(lab.size(),CV_32F),alpha(lab.size(),CV_32F);
    for(int y=0;y<lab.rows;++y){const float*lp=L.ptr<float>(y);const float*cp=C.ptr<float>(y);const float*a0p=a0.ptr<float>(y);const float*b0p=b0.ptr<float>(y);float*aap=aa.ptr<float>(y);float*bbp=bb.ptr<float>(y);float*wp=alpha.ptr<float>(y);for(int x=0;x<lab.cols;++x){const float par=a0p[x]*ux+b0p[x]*uy,perp=a0p[x]*vx+b0p[x]*vy;float w=.24f*std::exp(-(perp*perp)/std::pow(2.35f+.32f*cp[x],2.0f));w*=.56f+.44f*smoothstep(.10f,.78f,lp[x]);w*=1.0f-.22f*smoothstep(22.0f,52.0f,cp[x]);wp[x]=w;aap[x]=par;bbp[x]=perp;}}
    const double sigma=clampf(static_cast<float>(std::min(lab.rows,lab.cols))*0.0030f,1.6f,4.8f);cv::GaussianBlur(alpha,alpha,cv::Size(),sigma,sigma,cv::BORDER_REFLECT101);const float c0=clampf(.88f*castmag,0.0f,8.0f);const float strength=clampf((conf-.65f)/.30f,0.0f,1.0f),blend=.42f+.16f*strength;cv::Mat out=lab.clone();
    for(int y=0;y<lab.rows;++y){const float*ap=a.ptr<float>(y);const float*bp=b.ptr<float>(y);const float*cp=C.ptr<float>(y);const float*parp=aa.ptr<float>(y);const float*perpp=bb.ptr<float>(y);const float*wp=alpha.ptr<float>(y);cv::Vec3f*op=out.ptr<cv::Vec3f>(y);for(int x=0;x<lab.cols;++x){const float par2=parp[x]-wp[x]*c0;const float perp2=perpp[x]*(1.0f-.05f*wp[x]*smoothstep(0.0f,18.0f,cp[x]));const float oa=par2*ux+perp2*vx,ob=par2*uy+perp2*vy;op[x][1]=ap[x]*(1.0f-blend)+oa*blend;op[x][2]=bp[x]*(1.0f-blend)+ob*blend;}}
    return labToRgb(out);
}

cv::Mat conditionalMean(const cv::Mat& L,const cv::Mat& X,int bins=44){
    std::vector<float> vals(static_cast<size_t>(bins),std::numeric_limits<float>::quiet_NaN());
    for(int i=0;i<bins;++i){float lo=static_cast<float>(i)/bins,hi=static_cast<float>(i+1)/bins;std::vector<float> v;for(int y=0;y<L.rows;++y){const float* lp=L.ptr<float>(y);const float* xp=X.ptr<float>(y);for(int x=0;x<L.cols;++x)if(lp[x]>=lo&&(lp[x]<hi||(i==bins-1&&lp[x]<=hi+1e-6f)))v.push_back(xp[x]);}if(v.size()<96)continue;float p5=percentileVector(v,5),p95=percentileVector(v,95);float s=0.0f;size_t n=0;for(float q:v)if(q>=p5&&q<=p95){s+=q;++n;}if(n)vals[static_cast<size_t>(i)]=s/static_cast<float>(n);}
    std::vector<int> good;for(int i=0;i<bins;++i)if(std::isfinite(vals[static_cast<size_t>(i)]))good.push_back(i);cv::Mat out(L.size(),CV_32F,cv::Scalar(0));if(good.size()<3)return out;
    for(int i=0;i<bins;++i)if(!std::isfinite(vals[static_cast<size_t>(i)])){auto it=std::lower_bound(good.begin(),good.end(),i);if(it==good.begin())vals[i]=vals[*it];else if(it==good.end())vals[i]=vals[good.back()];else{int j1=*it,j0=*(it-1);float f=static_cast<float>(i-j0)/std::max(1,j1-j0);vals[i]=vals[j0]+f*(vals[j1]-vals[j0]);}}
    cv::Mat row(1,bins,CV_32F,vals.data());cv::Mat sm;cv::GaussianBlur(row,sm,cv::Size(),1.0);
    for(int y=0;y<L.rows;++y){const float* lp=L.ptr<float>(y);float* op=out.ptr<float>(y);for(int x=0;x<L.cols;++x){float z=clampf(lp[x]*bins-0.5f,0.0f,static_cast<float>(bins-1));int i=std::min(bins-2,std::max(0,static_cast<int>(std::floor(z))));float f=z-i;op[x]=sm.at<float>(0,i)+(sm.at<float>(0,i+1)-sm.at<float>(0,i))*f;}}
    return out;
}

cv::Mat splitToneRestore(const cv::Mat& rgb,float conf){
    cv::Mat lab=rgbToLab(rgb),L,a,b;splitLab(lab,L,a,b);L*=0.01f;cv::Mat an=a/128.0f,bn=b/128.0f,C;cv::magnitude(an,bn,C);C+=1e-8f;cv::Mat ma=conditionalMean(L,an),mb=conditionalMean(L,bn);float strength=clampf((conf-.55f)/.35f,0,1),blend=.55f+.37f*strength;cv::Mat out=lab.clone();
    for(int y=0;y<L.rows;++y){const float* lp=L.ptr<float>(y);const float* ap=an.ptr<float>(y);const float* bp=bn.ptr<float>(y);const float* cp=C.ptr<float>(y);const float* map=ma.ptr<float>(y);const float* mbp=mb.ptr<float>(y);cv::Vec3f* op=out.ptr<cv::Vec3f>(y);for(int x=0;x<L.cols;++x){float mag=std::hypot(map[x],mbp[x])+1e-8f,ux=map[x]/mag,uy=mbp[x]/mag,vx=-uy,vy=ux,par=ap[x]*ux+bp[x]*uy,perp=ap[x]*vx+bp[x]*vy;float alpha=.28f*std::exp(-(perp*perp)/std::pow(.018f+.55f*cp[x],2.0f));alpha*=.55f+.45f*smoothstep(.12f,.85f,lp[x]);float par2=(par-alpha*1.03f*mag)/clampf(1-alpha,.42f,1),perp2=perp/clampf(1-.76f*alpha,.42f,1),aa=par2*ux+perp2*vx,bb=par2*uy+perp2*vy;op[x][1]=128.0f*(ap[x]*(1-blend)+aa*blend);op[x][2]=128.0f*(bp[x]*(1-blend)+bb*blend);}}
    return labToRgb(out);
}

cv::Mat tonalGlobalRestoreExact(const cv::Mat& rgb,const ColorAnalysis& info){
    // Python _v6_tonal_global_restore in its accepted full-resolution revalidated mode.
    cv::Mat lab=rgbToLab(rgb),L,a,b;splitLab(lab,L,a,b);L*=0.01f;cv::Mat C;cv::magnitude(a,b,C);C+=1e-6f;
    const float ma=info.tonal_global_mid_a,mb=info.tonal_global_mid_b;const float mag=std::hypot(ma,mb);const float R=clampf(info.tonal_global_mid_R,0.0f,1.0f);const float ratio=std::max(0.0f,info.tonal_global_mid_to_shadow_ratio);if(mag<1e-5f)return rgb.clone();
    const float ux=ma/mag,uy=mb/mag;const float strongTier=smoothstep(.72f,.88f,R)*smoothstep(8.0f,12.0f,mag)*smoothstep(2.6f,4.8f,ratio)*(1.0f-smoothstep(3.0f,6.0f,std::max(0.0f,info.tonal_global_shadow_mag)));const float strength=clampf(.80f+.72f*strongTier,.55f,1.45f);
    cv::Mat w(lab.size(),CV_32F);for(int y=0;y<lab.rows;++y){const float*lp=L.ptr<float>(y);const float*ap=a.ptr<float>(y);const float*bp=b.ptr<float>(y);const float*cp=C.ptr<float>(y);float*wp=w.ptr<float>(y);for(int x=0;x<lab.cols;++x){const float tone=smoothstep(.19f,.38f,lp[x])*(1.0f-.10f*smoothstep(.92f,.995f,lp[x]));const float vivid=1.0f-.22f*smoothstep(24.0f,52.0f,cp[x]);const float par=ap[x]*ux+bp[x]*uy;const float axis=.28f+.72f*smoothstep(-.8f,std::max(2.0f,.30f*mag),par);wp[x]=clampf(tone*vivid*axis,0.0f,1.0f);}}cv::GaussianBlur(w,w,cv::Size(),1.15,1.15,cv::BORDER_REFLECT101);cv::Mat out=lab.clone();
    for(int y=0;y<lab.rows;++y){const float*ap=a.ptr<float>(y);const float*bp=b.ptr<float>(y);const float*wp=w.ptr<float>(y);cv::Vec3f*op=out.ptr<cv::Vec3f>(y);for(int x=0;x<lab.cols;++x){float da=-ux*strength*mag*wp[x],db=-uy*strength*mag*wp[x];float sa,sb;if(-ux>=0.0f)sa=.10f+.90f*(1.0f-smoothstep(1.0f,12.0f,ap[x]));else sa=.10f+.90f*smoothstep(-12.0f,-1.0f,ap[x]);if(-uy<=0.0f)sb=.35f+.65f*smoothstep(-2.0f,8.0f,bp[x]);else sb=.35f+.65f*(1.0f-smoothstep(-8.0f,2.0f,bp[x]));op[x][1]=ap[x]+da*sa;op[x][2]=bp[x]+db*sb;}}
    return labToRgb(out);
}

// -----------------------------------------------------------------------------
// Tone-trend v2 model copied from V13 embedded model data.
// -----------------------------------------------------------------------------

struct ToneSignature { std::array<float,256> hist{},cdf{}; std::array<float,100> qsoft{}; std::array<float,21> structure{}; };

float interpCdfQuantile(const std::array<float,256>& cdf,float p){
    int j=0;while(j<255&&cdf[static_cast<size_t>(j)]<p)++j; if(j==0)return (0.5f)*(100.0f/256.0f);float c0=cdf[static_cast<size_t>(j-1)],c1=cdf[static_cast<size_t>(j)],x0=(j-0.5f)*(100.0f/256.0f),x1=(j+0.5f)*(100.0f/256.0f);float f=(p-c0)/std::max(1e-12f,c1-c0);return x0+(x1-x0)*clampf(f,0,1);
}

ToneSignature toneSignature(const cv::Mat& L){
    ToneSignature s;uint64_t n=0;for(int y=0;y<L.rows;++y){const float* p=L.ptr<float>(y);for(int x=0;x<L.cols;++x){if(!std::isfinite(p[x]))continue;float v=clampf(p[x],0,100);int i=std::min(255,std::max(0,static_cast<int>(v*256.0f/100.0f)));s.hist[static_cast<size_t>(i)]+=1.0f;++n;}}
    if(!n)throw std::runtime_error("tone signature: no finite pixels");for(float&v:s.hist)v/=static_cast<float>(n);
    cv::Mat hr(1,256,CV_32F,s.hist.data()),hs;cv::GaussianBlur(hr,hs,cv::Size(),tone_model::kConfig[4]);double sum=cv::sum(hs)[0];float cum=0;for(int i=0;i<256;++i){s.hist[i]=std::max(0.0f,hs.at<float>(0,i)/static_cast<float>(std::max(sum,1e-12)));cum+=s.hist[i];s.cdf[i]=cum;}s.cdf[255]=1.0f;
    for(int i=0;i<100;++i){float p=.005f+(.995f-.005f)*i/99.0f;s.qsoft[i]=interpCdfQuantile(s.cdf,p);}std::array<float,7> q7{};const float pp[7]={.005f,.10f,.30f,.50f,.70f,.90f,.995f};for(int i=0;i<7;++i)q7[i]=interpCdfQuantile(s.cdf,pp[i]);const int sel[13]={0,4,9,19,29,39,49,59,69,79,89,94,99};for(int i=0;i<13;++i)s.structure[i]=s.qsoft[sel[i]]/100.0f;float span=std::max(q7[6]-q7[0],1e-4f);for(int i=0;i<6;++i)s.structure[13+i]=(q7[i+1]-q7[i])/span;double mean=0,var=0;for(int i=0;i<256;++i){float c=(i+.5f)*(100.0f/256.0f);mean+=s.hist[i]*c;}for(int i=0;i<256;++i){float c=(i+.5f)*(100.0f/256.0f);var+=s.hist[i]*(c-mean)*(c-mean);}s.structure[19]=static_cast<float>(mean/100.0);s.structure[20]=static_cast<float>(std::sqrt(var)/100.0);return s;
}

std::array<float,4> refDistanceComponents(int r,const ToneSignature& s){
    double q=0,c=0,h=0,st=0;for(int i=0;i<100;++i){double d=(tone_model::kRefQ[r*100+i]-s.qsoft[i])/100.0;q+=d*d;}q=std::sqrt(q/100.0);for(int i=0;i<256;++i){double d=tone_model::kRefCdf[r*256+i]-s.cdf[i];c+=d*d;double dh=std::sqrt(std::max(0.0f,tone_model::kRefHist[r*256+i]))-std::sqrt(std::max(0.0f,s.hist[i]));h+=dh*dh;}c=std::sqrt(c/256.0);h=std::sqrt(.5*h);for(int i=0;i<21;++i){double d=tone_model::kRefStruct[r*21+i]-s.structure[i];st+=d*d;}st=std::sqrt(st/21.0);return{static_cast<float>(q),static_cast<float>(c),static_cast<float>(h),static_cast<float>(st)};
}

float metricDistance(const std::array<float,4>& comp){double s=0;for(int i=0;i<4;++i){double d=comp[i]/tone_model::kComponentScales[i];s+=tone_model::kMetricWeights[i]*d*d;}return static_cast<float>(std::sqrt(s));}

float refPairDistance(int i,int j){
    double dq=0,dc=0,dh=0,ds=0;for(int k=0;k<100;++k){double d=(tone_model::kRefQ[j*100+k]-tone_model::kRefQ[i*100+k])/100.0;dq+=d*d;}dq=std::sqrt(dq/100.0);for(int k=0;k<256;++k){double d=tone_model::kRefCdf[j*256+k]-tone_model::kRefCdf[i*256+k];dc+=d*d;double h=std::sqrt(std::max(0.0f,tone_model::kRefHist[j*256+k]))-std::sqrt(std::max(0.0f,tone_model::kRefHist[i*256+k]));dh+=h*h;}dc=std::sqrt(dc/256.0);dh=std::sqrt(.5*dh);for(int k=0;k<21;++k){double d=tone_model::kRefStruct[j*21+k]-tone_model::kRefStruct[i*21+k];ds+=d*d;}ds=std::sqrt(ds/21.0);return metricDistance({static_cast<float>(dq),static_cast<float>(dc),static_cast<float>(dh),static_cast<float>(ds)});
}

struct AnchorCache { std::vector<int> exact; float radius=0,minSpacing=0; std::vector<std::array<double,7>> residuals; };

std::array<double,7> baseParamsFromDistances(const std::array<float,50>& dist,float* coverageOut=nullptr){
    std::array<int,50> order{};std::iota(order.begin(),order.end(),0);std::sort(order.begin(),order.end(),[&](int a,int b){return dist[a]<dist[b];});int k=static_cast<int>(tone_model::kConfig[0]);double beta=tone_model::kConfig[1],prior=tone_model::kConfig[2];float kth=dist[order[std::min(49,std::max(0,k-1))]];std::array<float,3> first{dist[order[0]],dist[order[1]],dist[order[2]]};std::sort(first.begin(),first.end());double bw=std::max({static_cast<double>(kth)*beta,static_cast<double>(first[1])*.75,1e-6});std::array<double,50> ker{};for(int i=0;i<50;++i)ker[i]=std::exp(-.5*std::pow(dist[i]/bw,2));std::array<double,7> p{};for(int c=0;c<7;++c){double num=0,den=prior*std::accumulate(ker.begin(),ker.end(),0.0);for(int i=0;i<50;++i){double w=ker[i]*tone_model::kTargetWeights[i*7+c];num+=w*tone_model::kTargetParams[i*7+c];den+=w;}p[c]=num/std::max(den,1e-12);}float cov=1.0f-smoothstep(tone_model::kCoverage[0],tone_model::kCoverage[1],dist[order[0]]);for(double&v:p)v*=cov;if(coverageOut)*coverageOut=cov;return p;
}

const AnchorCache& anchorCache(){
    static AnchorCache cache=[](){AnchorCache a;for(int i=0;i<50;++i)if(tone_model::kExact[i])a.exact.push_back(i);a.minSpacing=1e9f;for(size_t x=0;x<a.exact.size();++x)for(size_t y=x+1;y<a.exact.size();++y)a.minSpacing=std::min(a.minSpacing,refPairDistance(a.exact[x],a.exact[y]));a.radius=.45f*a.minSpacing;for(int id:a.exact){std::array<float,50>d{};for(int j=0;j<50;++j)d[j]=refPairDistance(id,j);auto base=baseParamsFromDistances(d);std::array<double,7>r{};for(int c=0;c<7;++c)r[c]=tone_model::kTargetParams[id*7+c]-base[c];a.residuals.push_back(r);}return a;}();return cache;
}

std::array<double,7> modelParams(const ToneSignature& sig){std::array<float,50>d{};for(int i=0;i<50;++i)d[i]=metricDistance(refDistanceComponents(i,sig));auto p=baseParamsFromDistances(d);const auto&A=anchorCache();for(size_t k=0;k<A.exact.size();++k){double r=d[A.exact[k]]/std::max(1e-12f,A.radius);double phi=r<1.0?std::pow(1-r,4)*(4*r+1):0;for(int c=0;c<7;++c)p[c]+=phi*A.residuals[k][c];}return p;}

std::vector<float> pchipSlopes(const std::vector<float>&x,const std::vector<float>&y){int n=static_cast<int>(x.size());std::vector<double>h(n-1),delta(n-1),d(n,0);for(int i=0;i<n-1;++i){h[i]=std::max(1e-12,static_cast<double>(x[i+1]-x[i]));delta[i]=(y[i+1]-y[i])/h[i];}if(n==2)return{static_cast<float>(delta[0]),static_cast<float>(delta[0])};for(int k=1;k<n-1;++k){if(delta[k-1]<=0||delta[k]<=0)d[k]=0;else{double w1=2*h[k]+h[k-1],w2=h[k]+2*h[k-1];d[k]=(w1+w2)/(w1/delta[k-1]+w2/delta[k]);}}double d0=((2*h[0]+h[1])*delta[0]-h[0]*delta[1])/(h[0]+h[1]);if(d0*delta[0]<=0)d0=0;else if(delta[0]*delta[1]<0&&std::abs(d0)>std::abs(3*delta[0]))d0=3*delta[0];d[0]=d0;double dn=((2*h[n-2]+h[n-3])*delta[n-2]-h[n-2]*delta[n-3])/(h[n-2]+h[n-3]);if(dn*delta[n-2]<=0)dn=0;else if(delta[n-2]*delta[n-3]<0&&std::abs(dn)>std::abs(3*delta[n-2]))dn=3*delta[n-2];d[n-1]=dn;std::vector<float>o(n);for(int i=0;i<n;++i)o[i]=static_cast<float>(d[i]);return o;}

float pchipEval(const std::vector<float>&x,const std::vector<float>&y,const std::vector<float>&m,float v){if(v<=x.front())return y.front();if(v>=x.back())return y.back();auto it=std::upper_bound(x.begin(),x.end(),v);int i=std::max(0,static_cast<int>(it-x.begin())-1);i=std::min(i,static_cast<int>(x.size())-2);float h=std::max(1e-6f,x[i+1]-x[i]),t=clampf((v-x[i])/h,0,1),t2=t*t,t3=t2*t;return clampf((2*t3-3*t2+1)*y[i]+(t3-2*t2+t)*h*m[i]+(-2*t3+3*t2)*y[i+1]+(t3-t2)*h*m[i+1],0,100);}

std::vector<float> buildToneLut(const cv::Mat& L){
    ToneSignature sig=toneSignature(L);auto params=modelParams(sig);HistogramL hh=histogramL(L);const double ps[10]={.5,10,25,30,50,70,75,90,95,99.5};float q[10];for(int i=0;i<10;++i)q[i]=percentileFromHistogram(hh,ps[i]);std::array<double,7> src{q[0],q[1],q[3],q[4],q[5],q[7],q[9]};std::array<double,6>w{};for(int i=0;i<6;++i)w[i]=src[i+1]-src[i];double floor=tone_model::kConfig[3];std::array<double,6>tw{};for(int i=0;i<6;++i)tw[i]=std::max((w[i]+floor)*std::exp(params[i+1])-floor,.02);std::array<double,7>target{};target[3]=src[3]+params[0];target[2]=target[3]-tw[2];target[1]=target[2]-tw[1];target[0]=target[1]-tw[0];target[4]=target[3]+tw[3];target[5]=target[4]+tw[4];target[6]=target[5]+tw[5];double effective=.72*q[8]+.28*q[9],wm=1.0-smoothstep(74.0f,91.0f,static_cast<float>(effective)),plate=q[8]-q[7],tail=q[9]-q[8];double wr=clampf(static_cast<float>(wm*(.40+.30*(1-smoothstep(2.2f,6.2f,static_cast<float>(plate)))+.30*(1-smoothstep(3.0f,8.5f,static_cast<float>(tail))))),0,1);if(wr>1e-6){double push=clampf(static_cast<float>(wr*(.95+.022*std::max<double>(q[7]-q[4],0))),0,3.8f);target[4]+=.10*push;target[5]+=.28*push+1.20*wr;target[6]+=.62*push+3.80*wr;target[5]=std::max(target[5],target[4]+1);target[6]=std::max(target[6],target[5]+1.4);}
    std::vector<float>x(9),y(9);x[0]=0;y[0]=0;for(int i=0;i<7;++i){x[i+1]=static_cast<float>(src[i]);y[i+1]=static_cast<float>(target[i]);}x[8]=100;y[8]=100;for(int i=1;i<9;++i)x[i]=std::max(x[i],x[i-1]+1e-3f);x[8]=100;for(int i=7;i>=0;--i)x[i]=std::min(x[i],x[i+1]-1e-3f);x[0]=0;const float lower[8]={.18f,.30f,.35f,.35f,.35f+.05f*static_cast<float>(wr),.38f+.10f*static_cast<float>(wr),.34f+.14f*static_cast<float>(wr),.18f};const float upper[8]={3,2.4f,2.2f,2.2f,2.2f,2.2f,2.4f,3};y[0]=0;y[8]=100;for(int iter=0;iter<16;++iter){auto prev=y;for(int i=1;i<8;++i){float h=std::max(1e-6f,x[i]-x[i-1]);y[i]=clampf(y[i],y[i-1]+lower[i-1]*h,y[i-1]+upper[i-1]*h);}for(int i=7;i>0;--i){float h=std::max(1e-6f,x[i+1]-x[i]);y[i]=clampf(y[i],y[i+1]-upper[i]*h,y[i+1]-lower[i]*h);}y[0]=0;y[8]=100;float md=0;for(int i=0;i<9;++i)md=std::max(md,std::abs(y[i]-prev[i]));if(md<1e-5f)break;}auto slopes=pchipSlopes(x,y);std::vector<float>lut(4096);for(size_t i=0;i<lut.size();++i)lut[i]=pchipEval(x,y,slopes,100.0f*static_cast<float>(i)/static_cast<float>(lut.size()-1));return lut;
}

float lutInterp(const std::vector<float>&lut,float x){float z=clampf(x,0,100)*(static_cast<float>(lut.size()-1)/100.0f);int i=std::min(static_cast<int>(lut.size())-2,std::max(0,static_cast<int>(std::floor(z))));float f=z-i;return lut[static_cast<size_t>(i)]+(lut[static_cast<size_t>(i+1)]-lut[static_cast<size_t>(i)])*f;}

cv::Mat applyTone(const cv::Mat& L,const std::vector<float>&lut,Backend backend,bool&openclUsed){
    const float sigma=clampf(.00135f*std::max(L.rows,L.cols),2.2f,5.8f), fineSigma=clampf(.00023f*std::max(L.rows,L.cols),.95f,1.25f);cv::Mat low,fine;
    // Python effective Quality10 CPU reference (V207/V11) explicitly uses BORDER_REFLECT
    // for both structural and fine Gaussian planes. BORDER_DEFAULT/REFLECT_101 is numerically different.
    if(backend==Backend::GPUOpenCL&&cv::ocl::useOpenCL()){
        cv::UMat u=L.getUMat(cv::ACCESS_READ),ul,uf;cv::GaussianBlur(u,ul,cv::Size(),sigma,sigma,cv::BORDER_REFLECT);cv::GaussianBlur(u,uf,cv::Size(),fineSigma,fineSigma,cv::BORDER_REFLECT);ul.copyTo(low);uf.copyTo(fine);openclUsed=true;
    }else{cv::GaussianBlur(L,low,cv::Size(),sigma,sigma,cv::BORDER_REFLECT);cv::GaussianBlur(L,fine,cv::Size(),fineSigma,fineSigma,cv::BORDER_REFLECT);}
    cv::Mat out(L.size(),CV_32F);const float step=100.0f/std::max(1,static_cast<int>(lut.size())-1);
    cv::parallel_for_(cv::Range(0,L.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){const float*sp=L.ptr<float>(y);const float*lp=low.ptr<float>(y);const float*fp=fine.ptr<float>(y);float*op=out.ptr<float>(y);for(int x=0;x<L.cols;++x){float z=clampf(lp[x],0,100)*(static_cast<float>(lut.size()-1)/100.0f);int i=std::min(static_cast<int>(lut.size())-2,std::max(0,static_cast<int>(std::floor(z))));float f=z-i,mapped=lut[i]+(lut[i+1]-lut[i])*f,gain=clampf((lut[i+1]-lut[i])/step,1.0f,1.28f);op[x]=clampf(mapped+(fp[x]-lp[x])*gain+(sp[x]-fp[x]),0,100);}}});
    return out;
}


struct AbLuts { std::vector<float> da, db; };

cv::Mat colorRestoreProxy(const cv::Mat& rgb,const ColorAnalysis& c){
    const float g=c.global_cast_conf,s=c.split_tone_conf;
    if(c.tonal_global_promoted)return tonalGlobalRestoreExact(rgb,c);
    if(c.branch=="global_split_blend"){
        cv::Mat rg=globalCastRestore(rgb,g),rs=splitToneRestore(rgb,s);cv::Mat l0=rgbToLab(rgb),lg=rgbToLab(rg),ls=rgbToLab(rs),o=l0.clone();const float wg=g/(g+s+1e-8f),ws=1.0f-wg;
        cv::parallel_for_(cv::Range(0,o.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){const cv::Vec3f*p0=l0.ptr<cv::Vec3f>(y),*pg=lg.ptr<cv::Vec3f>(y),*ps=ls.ptr<cv::Vec3f>(y);cv::Vec3f*po=o.ptr<cv::Vec3f>(y);for(int x=0;x<o.cols;++x){po[x][1]=p0[x][1]+wg*(pg[x][1]-p0[x][1])+ws*(ps[x][1]-p0[x][1]);po[x][2]=p0[x][2]+wg*(pg[x][2]-p0[x][2])+ws*(ps[x][2]-p0[x][2]);}}});return labToRgb(o);
    }
    if(c.branch=="global_cast")return globalCastRestore(rgb,g);
    if(c.branch=="split_tone")return splitToneRestore(rgb,s);
    return rgb.clone();
}

AbLuts buildAbLuts(const cv::Mat& proxyLab,const cv::Mat& proxyDab){
    AbLuts o;o.da.assign(kAbLutBins,std::numeric_limits<float>::quiet_NaN());o.db=o.da;std::array<float,kAbLutBins>centers{};for(int k=0;k<kAbLutBins;++k)centers[k]=(k+.5f)*100.0f/kAbLutBins;
    for(int k=0;k<kAbLutBins;++k){float lo=100.0f*k/kAbLutBins,hi=100.0f*(k+1)/kAbLutBins;std::vector<float>va,vb;for(int y=0;y<proxyLab.rows;++y){const cv::Vec3f*lp=proxyLab.ptr<cv::Vec3f>(y),*dp=proxyDab.ptr<cv::Vec3f>(y);for(int x=0;x<proxyLab.cols;++x)if(lp[x][0]>=lo&&(lp[x][0]<hi||(k==kAbLutBins-1&&lp[x][0]<=100.0001f))){va.push_back(dp[x][1]);vb.push_back(dp[x][2]);}}if(va.size()>=24){o.da[k]=percentileVector(va,50);o.db[k]=percentileVector(vb,50);}}
    std::vector<int>good;for(int k=0;k<kAbLutBins;++k)if(std::isfinite(o.da[k])&&std::isfinite(o.db[k]))good.push_back(k);
    if(good.size()<3){std::vector<float>va,vb;va.reserve(proxyDab.total());vb.reserve(proxyDab.total());for(int y=0;y<proxyDab.rows;++y){const cv::Vec3f*p=proxyDab.ptr<cv::Vec3f>(y);for(int x=0;x<proxyDab.cols;++x){va.push_back(p[x][1]);vb.push_back(p[x][2]);}}float ma=percentileVector(va,50),mb=percentileVector(vb,50);std::fill(o.da.begin(),o.da.end(),ma);std::fill(o.db.begin(),o.db.end(),mb);
    }else{for(int k=0;k<kAbLutBins;++k)if(!std::isfinite(o.da[k])){auto it=std::lower_bound(good.begin(),good.end(),k);if(it==good.begin()){o.da[k]=o.da[*it];o.db[k]=o.db[*it];}else if(it==good.end()){o.da[k]=o.da[good.back()];o.db[k]=o.db[good.back()];}else{int k1=*it,k0=*(it-1);float f=static_cast<float>(k-k0)/(k1-k0);o.da[k]=o.da[k0]+f*(o.da[k1]-o.da[k0]);o.db[k]=o.db[k0]+f*(o.db[k1]-o.db[k0]);}}}
    cv::Mat ar(1,kAbLutBins,CV_32F,o.da.data()),br(1,kAbLutBins,CV_32F,o.db.data()),as,bs;cv::GaussianBlur(ar,as,cv::Size(),1.15);cv::GaussianBlur(br,bs,cv::Size(),1.15);std::memcpy(o.da.data(),as.ptr<float>(),kAbLutBins*sizeof(float));std::memcpy(o.db.data(),bs.ptr<float>(),kAbLutBins*sizeof(float));return o;
}

inline float lut96(const std::vector<float>&t,float L){float z=clampf(L,0,100)*((kAbLutBins-1)/100.0f);int i=std::min(kAbLutBins-2,std::max(0,static_cast<int>(std::floor(z))));float f=z-i;return t[i]+(t[i+1]-t[i])*f;}

void applyAbLuts(cv::Mat& lab,const AbLuts& luts){cv::parallel_for_(cv::Range(0,lab.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){cv::Vec3f*p=lab.ptr<cv::Vec3f>(y);for(int x=0;x<lab.cols;++x){float L=p[x][0];p[x][1]+=lut96(luts.da,L);p[x][2]+=lut96(luts.db,L);}}});}

struct DensityMeta{float boost=0,start=28,zero=58;};
DensityMeta analyzeDensity(const cv::Mat& origLab,const cv::Mat& currentLab,const ColorAnalysis& c){
    cv::Mat op=makeProxy(origLab,640),cp=makeProxy(currentLab,640);std::vector<float>C0,C1,ratio;C0.reserve(op.total());C1.reserve(op.total());
    const bool cast=(c.branch=="global_cast"&&c.global_cast_conf>.52f&&c.field_mag>2.0f);float ca=std::cos(deg2rad(c.global_angle))*c.field_mag,cb=std::sin(deg2rad(c.global_angle))*c.field_mag;
    for(int y=0;y<op.rows;++y){const cv::Vec3f*a=op.ptr<cv::Vec3f>(y),*b=cp.ptr<cv::Vec3f>(y);for(int x=0;x<op.cols;++x){if(a[x][0]<=12||a[x][0]>=92||b[x][0]<=10||b[x][0]>=95)continue;float aa=a[x][1]-(cast?ca:0),bb=a[x][2]-(cast?cb:0),co=std::hypot(aa,bb),cc=std::hypot(b[x][1],b[x][2]);C0.push_back(co);C1.push_back(cc);if(co>5)ratio.push_back(clampf((cc+2)/(co+2),.25f,2.0f));}}
    DensityMeta m;if(C0.size()<256||ratio.size()<128)return m;float c50=percentileVector(C0,50),c75=percentileVector(C0,75),c90=percentileVector(C0,90),cur50=percentileVector(C1,50),cur75=percentileVector(C1,75),cur97=percentileVector(C1,97);float colored=static_cast<float>(std::count_if(C0.begin(),C0.end(),[](float v){return v>6;}))/std::max<size_t>(1,C0.size());float weak=clampf((.55f*(1-smoothstep(9,18,c50))+.45f*(1-smoothstep(17,32,c75)))*smoothstep(.12f,.42f,colored),0,1);float over=clampf(std::max({smoothstep(22,38,c50),.90f*smoothstep(42,66,c75),.75f*smoothstep(66,92,c90)}),0,1);float point=percentileVector(ratio,50),q50=cur50/std::max(c50,1e-5f),q75=cur75/std::max(c75,1e-5f),current=clampf(.45f*point+.25f*q50+.30f*q75,.25f,2.0f),target=clampf(1+.08f*weak-.10f*over,.90f,1.08f);m.boost=clampf((target/std::max(current,1e-5f)-1)*1.04f,0,.14f);if(m.boost<.008f)m.boost=0;m.start=clampf(std::max(18.0f,cur75),18,62);m.zero=clampf(std::max(m.start+10.0f,cur97),30,96);return m;
}

void applyDensity(cv::Mat& lab,const DensityMeta&m){if(m.boost<.008f)return;cv::parallel_for_(cv::Range(0,lab.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){cv::Vec3f*p=lab.ptr<cv::Vec3f>(y);for(int x=0;x<lab.cols;++x){float L=p[x][0]*.01f,a=p[x][1],b=p[x][2],C=std::hypot(a,b);float w=clampf((C-4)/6,0,1)*clampf((58-C)/24,0,1);w*=std::min(clampf((L-.12f)/.16f,0,1),clampf((.95f-L)/.13f,0,1));w*=1-smoothstep(m.start,m.zero,C);w*=1-smoothstep(52,82,C);float skin=clampf((a-2)*.20f,0,1)*clampf((b-3)*.125f,0,1)*clampf((48-C)/18,0,1);w*=1-.78f*skin;float sc=1+m.boost*clampf(w,0,1);p[x][1]*=sc;p[x][2]*=sc;}}});}

struct SceneMeta{
    bool active=false;
    float coverage=0.0f;
    float strength=0.0f;
    std::string stage="none";
    std::string reason="inactive";
};

struct SceneAnalysis {
    bool active=false;
    bool cool=false;
    float centerHue=0.0f;
    float L0=0.0f,a0=0.0f,b0=0.0f;
    float medianL=0.0f,medianS=0.0f,medianC=0.0f;
    float areaRatio=0.0f,topStrong=0.0f,confidence=0.0f;
    cv::Mat routeMask; // proxy-only scalar route evidence; never resized to become output alpha.
};

float sceneRangeFalloff(float dist,float inner,float outer,float gamma=1.0f){
    if(outer<=inner)return dist<=inner?1.0f:0.0f;
    const float t=clampf((dist-inner)/(outer-inner),0,1);
    const float y=1.0f-t*t*(3.0f-2.0f*t);
    return gamma==1.0f?y:std::pow(clampf(y,0,1),gamma);
}

float sceneLargestSoftComponentRatio(const cv::Mat& weight,float threshold){
    if(weight.empty())return 0.0f;
    try{
        const int sw=std::max(96,std::min(300,std::max(1,weight.cols/5)));
        const int sh=std::max(96,static_cast<int>(std::lround(static_cast<double>(weight.rows)*sw/std::max(1,weight.cols))));
        cv::Mat small,bw,labels,stats,centroids;
        cv::resize(weight,small,cv::Size(sw,sh),0,0,cv::INTER_AREA);
        cv::threshold(small,bw,threshold,1.0,cv::THRESH_BINARY);
        bw.convertTo(bw,CV_8U);
        const int n=cv::connectedComponentsWithStats(bw,labels,stats,centroids,8,CV_32S);
        int best=0;for(int i=1;i<n;++i)best=std::max(best,stats.at<int>(i,cv::CC_STAT_AREA));
        return static_cast<float>(best)/std::max(1,sw*sh);
    }catch(const cv::Exception&){return 0.0f;}catch(const std::bad_alloc&){return 0.0f;}
}

SceneAnalysis analyzeSceneTopColourRange(const cv::Mat& sourceLab){
    SceneAnalysis a;cv::Mat p=makeProxy(sourceLab,640),rgb=labToRgb(p),hsv;cv::cvtColor(rgb,hsv,cv::COLOR_RGB2HSV);
    const int H=p.rows,W=p.cols;if(H<=0||W<=0)return a;
    std::array<double,36> hist{};int seedCount=0;
    auto scanSeed=[&](float top,float llo,float lhi,float slo,float shi,bool fillHist){
        int count=0;if(fillHist)hist.fill(0.0);
        for(int y=0;y<H;++y){const float yy=static_cast<float>(y)/std::max(1,H-1);if(yy>=top)continue;const auto*lp=p.ptr<cv::Vec3f>(y);const auto*hp=hsv.ptr<cv::Vec3f>(y);for(int x=0;x<W;++x){const float L=lp[x][0],h=hp[x][0],sat=hp[x][1];if(L>llo&&L<lhi&&sat>slo&&sat<shi){++count;if(fillHist){const int bi=std::clamp(static_cast<int>(h/360.0f*36.0f),0,35);hist[bi]+=.35+.65*clampf(sat/.35f,0,1);}}}}
        return count;};
    bool fallbackSeed=false;seedCount=scanSeed(.25f,10,62,.025f,.78f,true);if(seedCount<700){fallbackSeed=true;seedCount=scanSeed(.32f,8,68,.018f,.82f,true);}if(seedCount<500)return a;
    int peak=0;for(int i=1;i<36;++i)if(hist[i]>hist[peak])peak=i;a.centerHue=(peak+.5f)*10.0f;a.cool=(a.centerHue>=175.0f&&a.centerHue<=300.0f);
    std::vector<float> Lv,av,bv;Lv.reserve(seedCount);av.reserve(seedCount);bv.reserve(seedCount);
    for(int y=0;y<H;++y){const float yy=static_cast<float>(y)/std::max(1,H-1);if(yy>=.32f)continue;const auto*lp=p.ptr<cv::Vec3f>(y);const auto*hp=hsv.ptr<cv::Vec3f>(y);for(int x=0;x<W;++x){const float L=lp[x][0],sat=hp[x][1],h=hp[x][0];const bool primary=(yy<.25f&&L>10&&L<62&&sat>.025f&&sat<.78f);const bool fallback=(yy<.32f&&L>8&&L<68&&sat>.018f&&sat<.82f);if(!(fallbackSeed?fallback:primary))continue;const float dh=std::abs(std::fmod(h-a.centerHue+540.0f,360.0f)-180.0f);if(dh<28.0f){Lv.push_back(L);av.push_back(lp[x][1]);bv.push_back(lp[x][2]);}}}
    if(Lv.size()<450){Lv.clear();av.clear();bv.clear();for(int y=0;y<H;++y){const float yy=static_cast<float>(y)/std::max(1,H-1);if(yy>=.32f)continue;const auto*lp=p.ptr<cv::Vec3f>(y);const auto*hp=hsv.ptr<cv::Vec3f>(y);for(int x=0;x<W;++x){const float L=lp[x][0],sat=hp[x][1];if(L>8&&L<68&&sat>.018f&&sat<.82f){Lv.push_back(L);av.push_back(lp[x][1]);bv.push_back(lp[x][2]);}}}}
    if(Lv.empty())return a;a.L0=percentileVector(Lv,50);a.a0=percentileVector(av,50);a.b0=percentileVector(bv,50);
    const float routeOuter=a.cool?40.0f:48.0f,lw=a.cool?.30f:.25f,gamma=a.cool?.80f:1.55f;
    a.routeMask=cv::Mat(H,W,CV_32F);int topN=0,topStrongN=0,selectedN=0;std::vector<float> medL,medS,medC;
    for(int y=0;y<H;++y){const auto*lp=p.ptr<cv::Vec3f>(y);const auto*hp=hsv.ptr<cv::Vec3f>(y);float*mp=a.routeMask.ptr<float>(y);for(int x=0;x<W;++x){const float dl=lp[x][0]-a.L0,da=lp[x][1]-a.a0,db=lp[x][2]-a.b0;const float dist=std::sqrt(da*da+db*db+lw*dl*dl);const float t=clampf(dist/(routeOuter+1e-6f),0,1),r=1.0f-t*t*(3.0f-2.0f*t);const float m=std::pow(clampf(r,0,1),gamma);mp[x]=m;if(y<static_cast<int>(std::ceil(.32f*H))){++topN;if(m>.55f)++topStrongN;}if(m>.30f){++selectedN;medL.push_back(lp[x][0]);medS.push_back(hp[x][1]);medC.push_back(std::hypot(lp[x][1],lp[x][2]));}}}
    if(selectedN<1200)return a;a.areaRatio=sceneLargestSoftComponentRatio(a.routeMask,.45f);a.topStrong=static_cast<float>(topStrongN)/std::max(1,topN);if(a.topStrong<.08f||a.areaRatio<.03f)return a;
    a.medianL=percentileVector(medL,50);a.medianS=percentileVector(medS,50);a.medianC=percentileVector(medC,50);const float coloured=static_cast<float>(std::count_if(medC.begin(),medC.end(),[](float v){return v>3;}))/std::max<std::size_t>(1,medC.size());const float over=smoothstep(18,36,a.medianL),areaScore=smoothstep(.04f,.20f,a.areaRatio);a.confidence=clampf(.44f*areaScore+.32f*over+.24f*smoothstep(.16f,.70f,coloured),0,1);a.active=a.confidence>.10f;return a;
}

SceneMeta routeScene(const cv::Mat& sourceLab,const SceneAnalysis&a){
    SceneMeta m;if(!a.active||a.routeMask.empty()){m.reason="analysis_inactive";return m;}cv::Mat p=makeProxy(sourceLab,640),rgb=labToRgb(p),gray,mu,mu2,stdm;cv::cvtColor(rgb,gray,cv::COLOR_RGB2GRAY);cv::GaussianBlur(gray,mu,cv::Size(),2.2);cv::GaussianBlur(gray.mul(gray),mu2,cv::Size(),2.2);cv::max(mu2-mu.mul(mu),0.0,stdm);cv::sqrt(stdm,stdm);
    std::vector<float>Lvals,tex;Lvals.reserve(p.total());int dark=0,bright=0,globalN=0,bodyN=0,bodyStrong=0;
    for(int y=0;y<p.rows;++y){const float yy=static_cast<float>(y)/std::max(1,p.rows-1);const auto*lp=p.ptr<cv::Vec3f>(y);const float*mp=a.routeMask.ptr<float>(y),*sp=stdm.ptr<float>(y);for(int x=0;x<p.cols;++x){const float L=lp[x][0],w=mp[x];Lvals.push_back(L);if(L<35)++dark;if(L>80)++bright;if(w>.30f)++globalN;if(yy<.32f&&w>.55f)tex.push_back(sp[x]);if(yy>=.40f){++bodyN;if(w>.55f)++bodyStrong;}}}
    const float q25=percentileVector(Lvals,25),q95=percentileVector(Lvals,95),darkRatio=static_cast<float>(dark)/std::max<std::size_t>(1,Lvals.size()),brightRatio=static_cast<float>(bright)/std::max<std::size_t>(1,Lvals.size()),span=q95-q25,globalCov=static_cast<float>(globalN)/std::max<std::size_t>(1,Lvals.size()),bodyStrongRatio=static_cast<float>(bodyStrong)/std::max(1,bodyN),texture=tex.empty()?1.0f:percentileVector(tex,50);
    const bool globalField=a.areaRatio>=.72f||globalCov>=.76f||bodyStrongRatio>=.72f;const bool vegetation=a.centerHue>=145&&a.centerHue<195&&texture>.018f&&a.areaRatio>.35f;
    const float coolBlue=a.cool?smoothstep(190,208,a.centerHue)*(1-smoothstep(268,292,a.centerHue)):0.0f,skyDark=1-smoothstep(32,48,a.medianL),bodyDark=smoothstep(.30f,.55f,darkRatio),spanScore=smoothstep(36,58,span),hiScore=smoothstep(.004f,.040f,brightRatio),night=clampf(.42f*skyDark+.13f*bodyDark+.25f*spanScore+.20f*hiScore,0,1),smoothSky=1-smoothstep(.010f,.030f,texture),blueL=smoothstep(34,42,a.medianL)*(1-smoothstep(54,62,a.medianL)),blue=clampf(coolBlue*smoothSky*blueL*smoothstep(.08f,.42f,a.topStrong)*(.55f+.45f*bodyDark)*(1-smoothstep(.58f,.72f,a.areaRatio)),0,1);
    if(globalField){m.reason="global_colour_family_mainline";return m;}if(vegetation){m.reason="textured_green_cyan_family";return m;}if(night>=.72f&&a.medianL<=39&&darkRatio>=.42f&&(brightRatio>=.008f||span>=48)&&texture<=.024f&&a.areaRatio<=.66f&&a.topStrong>=.10f){m.active=true;m.stage="night";m.strength=clampf(.78f+.24f*smoothstep(.72f,.96f,night),.78f,1);m.reason="night_hdr_lifted_sky";}else if(blue>=.34f&&a.medianL>=36&&a.medianL<=58&&texture<=.018f&&a.areaRatio<=.58f&&a.topStrong>=.12f){m.active=true;m.stage="blue_hour";m.strength=clampf(.22f+.24f*blue,.22f,.46f);m.reason="blue_hour_soft_sky";}else{m.reason="scene_state_not_supported";}m.coverage=a.areaRatio;return m;
}

float interpSceneCurve(float x,const std::vector<float>&xs,const std::vector<float>&ys){
    if(xs.empty()||ys.empty())return x;if(x<=xs.front())return ys.front();if(x>=xs.back())return ys.back();auto it=std::upper_bound(xs.begin(),xs.end(),x);const int i=std::max(0,static_cast<int>(it-xs.begin())-1);const float d=std::max(xs[i+1]-xs[i],1e-6f),f=(x-xs[i])/d;return ys[i]+(ys[i+1]-ys[i])*f;
}

cv::Mat buildSceneStyleTeacher(const cv::Mat& current,const SceneAnalysis&a,const SceneMeta&m){
    cv::Mat t=current.clone();const float conf=a.confidence,over=smoothstep(18,36,a.medianL),toneStrength=m.stage=="blue_hour"?.40f:.75f,hueStrength=a.cool?clampf(.10f+.06f*conf,.10f,.16f):0.0f,satReduce=a.cool?clampf(.15f+.04f*conf,.15f,.20f):clampf(.16f+.06f*conf,.16f,.25f),sampleC=std::max(std::hypot(a.a0,a.b0),1e-4f),tua=a.a0/sampleC,tub=a.b0/sampleC;
    std::vector<float> supportL;for(int y=0;y<current.rows;++y){const auto*p=current.ptr<cv::Vec3f>(y);const float*mw=a.routeMask.ptr<float>(y);for(int x=0;x<current.cols;++x)if(mw[x]>.22f)supportL.push_back(p[x][0]);}
    std::array<float,8> q{};bool second=supportL.size()>=1200;if(second){const int ps[8]={15,30,45,60,75,88,96,99};for(int i=0;i<8;++i)q[i]=percentileVector(supportL,ps[i]);}
    std::vector<float> cx,cy;if(second){const float span=std::max(q[6]-q[1],8.0f),d30=clampf(.045f*span,.8f,2.4f),d45=clampf(.080f*span,1.4f,4.2f),d60=clampf(.125f*span,2.2f,6.8f),d75=clampf(.165f*span,3.0f,9.0f),d88=clampf(.105f*span,1.8f,5.8f);cx={0,q[0],q[1],q[2],q[3],q[4],q[5],q[6],q[7],100};cy={0,std::max(0.0f,q[0]-.2f*d30),std::max(0.0f,q[1]-d30),std::max(0.0f,q[2]-d45),std::max(0.0f,q[3]-d60),std::max(0.0f,q[4]-d75),std::max(0.0f,q[5]-d88),q[6],q[7],100};for(size_t i=1;i<cx.size();++i){if(cx[i]<=cx[i-1])cx[i]=cx[i-1]+1e-3f;cy[i]=std::max(cy[i],cy[i-1]+1e-3f);}cy.back()=100;}
    const std::vector<float>x1={0,8,18,28,40,55,72,88,100},yCool={0,2,4,6,10,18,38,72,100},yDom={0,6,12,20,30,45,66,85,100};const float curveMix=a.cool?clampf((.75f+.18f*over)*conf,0,.90f):clampf((.16f+.08f*over)*conf,0,.28f),densityDrop=a.cool?( .86f+1.35f*over)*conf:0.0f,secondStrength=clampf(.78f+.16f*over,.78f,.94f);
    for(int y=0;y<t.rows;++y){const auto*c=current.ptr<cv::Vec3f>(y);auto*o=t.ptr<cv::Vec3f>(y);const float*mw=a.routeMask.ptr<float>(y);for(int x=0;x<t.cols;++x){const float L=c[x][0],aa=c[x][1],bb=c[x][2],C=std::max(std::hypot(aa,bb),1e-6f);float ua=aa/C,ub=bb/C;if(a.cool){float na=(1-hueStrength)*ua+hueStrength*tua,nb=(1-hueStrength)*ub+hueStrength*tub,n=std::max(std::hypot(na,nb),1e-6f);ua=na/n;ub=nb/n;}const float satW=clampf(1-.84f*smoothstep(34,58,L),.14f,1),Ct=C*(1-satReduce*satW);o[x][1]=ua*Ct;o[x][2]=ub*Ct;float styled=L*(1-curveMix)+interpSceneCurve(L,x1,a.cool?yCool:yDom)*curveMix;if(densityDrop>0){const float dw=smoothstep(10,24,styled)*(1-smoothstep(50,72,styled));styled=clampf(styled-densityDrop*dw,0,100);}if(second){const float lumW=.22f+.78f*smoothstep(q[1],q[5],L),core=1-.62f*smoothstep(q[6],std::max(q[7],q[6]+.8f),L),toneMask=clampf(mw[x]*lumW*core*(.68f+.32f*(1-mw[x])),0,1),mapped=interpSceneCurve(styled,cx,cy);styled=clampf(styled+(mapped-styled)*toneMask*secondStrength,0,100);}o[x][0]=clampf(L+(styled-L)*toneStrength,0,100);}}
    return t;
}

std::array<std::vector<float>,2> buildScenePairLut(const cv::Mat& current,const cv::Mat& teacher,
                                                    float sampleA,float sampleB,const std::string& stage,bool cool){
    constexpr int N=101;std::array<std::vector<float>,2> out{std::vector<float>(N,0),std::vector<float>(N,0)};std::array<std::vector<float>,N> va,vb;
    const float inner=cool?4.0f:5.0f,outer=cool?(stage=="night"?26.0f:28.0f):30.0f,gamma=cool?(stage=="night"?.94f:.92f):1.0f;
    for(int y=0;y<current.rows;++y){const auto*c=current.ptr<cv::Vec3f>(y),*r=teacher.ptr<cv::Vec3f>(y);for(int x=0;x<current.cols;++x){const float dist=std::hypot(c[x][1]-sampleA,c[x][2]-sampleB),core=sceneRangeFalloff(dist,inner,outer,gamma);if(core<.42f)continue;const int i=std::clamp(static_cast<int>(std::lround(c[x][0])),0,100);va[i].push_back(r[x][1]-c[x][1]);vb[i].push_back(r[x][2]-c[x][2]);}}
    std::vector<int> good;for(int i=0;i<N;++i)if(va[i].size()>=8){out[0][i]=percentileVector(va[i],50);out[1][i]=percentileVector(vb[i],50);good.push_back(i);}if(good.empty())return out;for(int i=0;i<N;++i)if(va[i].size()<8){auto it=std::lower_bound(good.begin(),good.end(),i);int j;if(it==good.begin())j=*it;else if(it==good.end())j=good.back();else{const int x0=*(it-1),x1=*it;j=(i-x0<=x1-i)?x0:x1;}out[0][i]=out[0][j];out[1][i]=out[1][j];}cv::Mat ma(1,N,CV_32F,out[0].data()),mb(1,N,CV_32F,out[1].data()),sa,sb;cv::GaussianBlur(ma,sa,cv::Size(),1.15);cv::GaussianBlur(mb,sb,cv::Size(),1.15);std::memcpy(out[0].data(),sa.ptr<float>(),N*sizeof(float));std::memcpy(out[1].data(),sb.ptr<float>(),N*sizeof(float));return out;
}

int sceneRoiY1(const SceneAnalysis& a,const SceneMeta& m,int H){
    if(m.stage=="blue_hour"||a.routeMask.empty())return H;
    try{
        cv::Mat bw,labels,stats,centroids;cv::threshold(a.routeMask,bw,.18,1.0,cv::THRESH_BINARY);bw.convertTo(bw,CV_8U);const int n=cv::connectedComponentsWithStats(bw,labels,stats,centroids,8,CV_32S);if(n<=1)return H;const int topH=std::max(2,static_cast<int>(std::lround(.06*a.routeMask.rows))),minArea=std::max(10,static_cast<int>(.0008*a.routeMask.total()));std::vector<unsigned char> keep(n,0);for(int y=0;y<topH;++y){const int*lp=labels.ptr<int>(y);for(int x=0;x<labels.cols;++x){const int id=lp[x];if(id>0&&stats.at<int>(id,cv::CC_STAT_AREA)>=minArea)keep[id]=1;}}int maxRow=-1;for(int y=0;y<labels.rows;++y){const int*lp=labels.ptr<int>(y);for(int x=0;x<labels.cols;++x)if(lp[x]>0&&keep[lp[x]]){maxRow=y;break;}}const float frac=maxRow>=0?static_cast<float>(maxRow+1)/labels.rows:0.0f;const float finalFrac=std::max(.48f,std::min(1.0f,frac+.12f));return std::clamp(static_cast<int>(std::ceil(H*finalFrac)),64,H);
    }catch(const cv::Exception&){return H;}catch(const std::bad_alloc&){return H;}
}

SceneMeta applySceneOwner(cv::Mat& finalLab,const cv::Mat& sourceLab){
    // Python V13 contract: proxy decides route/sample only. Output ownership is rebuilt from
    // full-resolution guided source Lab; no resized proxy mask is used as a render selection.
    const SceneAnalysis a=analyzeSceneTopColourRange(sourceLab);SceneMeta m=routeScene(sourceLab,a);if(!m.active)return m;cv::Mat proxy=makeProxy(finalLab,640),teacher=buildSceneStyleTeacher(proxy,a,m);const auto luts=buildScenePairLut(proxy,teacher,a.a0,a.b0,m.stage,a.cool);
    std::vector<float> ldelta;for(int y=0;y<proxy.rows;++y){const auto*c=proxy.ptr<cv::Vec3f>(y),*r=teacher.ptr<cv::Vec3f>(y);const float*mw=a.routeMask.ptr<float>(y);for(int x=0;x<proxy.cols;++x)if(mw[x]>(m.stage=="night"?.34f:.28f))ldelta.push_back((r[x][0]-c[x][0])/std::max(mw[x],.22f));}float lshift=ldelta.empty()?0.0f:percentileVector(ldelta,50);lshift=clampf(lshift,m.stage=="night"?-18.0f:-8.0f,m.stage=="night"?8.0f:5.0f)*.90f;
    const int H=finalLab.rows,W=finalLab.cols,y1=sceneRoiY1(a,m,H),radius=std::clamp(static_cast<int>(std::lround(.0075*std::max(H,W))),8,14),ks=2*radius+1;cv::Mat scrop=sourceLab.rowRange(0,y1);std::vector<cv::Mat>ch;cv::split(scrop,ch);cv::Mat guide=ch[0]*(1.0f/100.0f),mg,mgg;cv::boxFilter(guide,mg,-1,cv::Size(ks,ks),cv::Point(-1,-1),true,cv::BORDER_REFLECT);cv::boxFilter(guide.mul(guide),mgg,-1,cv::Size(ks,ks),cv::Point(-1,-1),true,cv::BORDER_REFLECT);cv::Mat var;cv::max(mgg-mg.mul(mg),0.0,var);std::vector<cv::Mat>reg(3);for(int ci=0;ci<3;++ci){cv::Mat src=ci<2?ch[ci+1]:guide,ms,mgs,acoef,bcoef,ma,mb;cv::boxFilter(src,ms,-1,cv::Size(ks,ks),cv::Point(-1,-1),true,cv::BORDER_REFLECT);cv::boxFilter(src.mul(guide),mgs,-1,cv::Size(ks,ks),cv::Point(-1,-1),true,cv::BORDER_REFLECT);acoef=(mgs-mg.mul(ms))/(var+.0012f);bcoef=ms-acoef.mul(mg);cv::boxFilter(acoef,ma,-1,cv::Size(ks,ks),cv::Point(-1,-1),true,cv::BORDER_REFLECT);cv::boxFilter(bcoef,mb,-1,cv::Size(ks,ks),cv::Point(-1,-1),true,cv::BORDER_REFLECT);reg[ci]=ma.mul(guide)+mb;}
    const float inner=a.cool?4.0f:5.0f,colOuter=a.cool?26.0f:30.0f,toneOuter=a.cool?28.0f:34.0f,colGamma=a.cool?.94f:1.0f,toneGamma=a.cool?.92f:.96f,sampleC=std::max(std::hypot(a.a0,a.b0),4.0f);
    cv::parallel_for_(cv::Range(0,y1),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){auto*f=finalLab.ptr<cv::Vec3f>(y);const auto*s=sourceLab.ptr<cv::Vec3f>(y);const float*ra=reg[0].ptr<float>(y),*rb=reg[1].ptr<float>(y),*rl=reg[2].ptr<float>(y);for(int x=0;x<W;++x){const float dist=std::hypot(ra[x]-a.a0,rb[x]-a.b0),colour=sceneRangeFalloff(dist,inner,colOuter,colGamma),tone=sceneRangeFalloff(dist,inner,toneOuter,toneGamma),Lw=rl[x]*100.0f,lumc=m.stage=="night"?(1-smoothstep(34,72,Lw)):(1-smoothstep(50,86,s[x][0])),lumt=m.stage=="night"?(1-smoothstep(30,70,Lw)):(1-smoothstep(46,84,s[x][0]));float cm=colour*lumc,tm=tone*lumt;
        const float ga=std::max(f[x][1],.86f*s[x][1]),gb=std::max(f[x][2],.86f*s[x][2]),gL=(.60f*f[x][0]+.40f*s[x][0])*.01f,gC=std::hypot(ga,gb),warm=std::min(clampf((ga-1.5f)/6.5f,0,1),clampf((gb-2.0f)/8.0f,0,1)),chroma=std::min(clampf((gC-3)/5,0,1),clampf((54-gC)/20,0,1)),lum=std::min(clampf((gL-.14f)/.17f,0,1),clampf((.97f-gL)/.09f,0,1)),skin=clampf(warm*chroma*lum,0,1),skinKeep=clampf(1-.76f*skin,.24f,1),yy=static_cast<float>(y)/std::max(1,H-1),C=std::hypot(s[x][1],s[x][2]),ratio=clampf(C/sampleC,0,2),lower=smoothstep(.46f,.66f,yy),lowsat=1-smoothstep(.42f,.82f,ratio),bottomKeep=clampf(1-.58f*lower*lowsat,.38f,1),local=clampf(skinKeep*bottomKeep,.24f,1),ca=clampf(cm*local,0,1)*m.strength,ta=clampf(tm*(.88f+.12f*local),0,1)*m.strength,z=clampf(f[x][0],0,100);const int iz=std::min(99,std::max(0,static_cast<int>(std::floor(z))));const float frac=z-iz,da=luts[0][iz]+(luts[0][iz+1]-luts[0][iz])*frac,db=luts[1][iz]+(luts[1][iz+1]-luts[1][iz])*frac;f[x][1]+=da*ca;f[x][2]+=db*ca;float target=f[x][0]+lshift*ta;if(lshift<0)target=std::max(target,.8f+.12f*(f[x][0]-.8f));else if(lshift>0)target=std::min(target,99.2f-.12f*(99.2f-f[x][0]));f[x][0]=clampf(target,0,100);}}});return m;
}

void gamutGuard(cv::Mat& lab);

// -----------------------------------------------------------------------------
// V76 / V78 / V210 external WB rectifier port.
// This runs after the baseline renderer, matching the V13 runner architecture.
// -----------------------------------------------------------------------------

cv::Mat resizeLike(const cv::Mat& src, const cv::Size& size) {
    if (src.size() == size) return src.clone();
    cv::Mat out;
    cv::resize(src, out, size, 0.0, 0.0, cv::INTER_AREA);
    return out;
}

inline bool finiteRgb(const cv::Vec3f& p) {
    return std::isfinite(p[0]) && std::isfinite(p[1]) && std::isfinite(p[2]);
}

inline void polyFeatures(const cv::Vec3f& p, double* f) {
    // Python _v76_poly_features() performs the feature arithmetic in float32 and only
    // _v76_fit_poly() casts Xaug to float64 for lstsq. Preserve that order here.
    const float R=p[0], G=p[1], B=p[2];
    const float ff[11]={R,G,B,R*G,R*B,G*B,R*R,G*G,B*B,R*G*B,1.0f};
    for(int k=0;k<11;++k) f[k]=static_cast<double>(ff[k]);
}

cv::Mat fitPoly11x3(const cv::Mat& sourceProxy, const cv::Mat& baselineProxy, int maxSamples,
                     const std::function<void(const char*)>& stage) {
    CV_Assert(sourceProxy.type()==CV_32FC3 && baselineProxy.type()==CV_32FC3 && sourceProxy.size()==baselineProxy.size());

    // Exact Python ordering: build X/Y -> finite-row gate -> linspace sample over VALID rows.
    // v0.1.8 sampled raw rows and never removed NaN/Inf, which can feed non-finite values into
    // OpenCV's tall SVD and produce a data-dependent WB stall.
    if(stage) stage("wb_poly_collect");
    const int total=static_cast<int>(sourceProxy.total());
    std::vector<int> valid;
    valid.reserve(total);
    for(int idx=0;idx<total;++idx){
        const int y=idx/sourceProxy.cols, x=idx%sourceProxy.cols;
        const cv::Vec3f s=sourceProxy.at<cv::Vec3f>(y,x);
        const cv::Vec3f b=baselineProxy.at<cv::Vec3f>(y,x);
        if(finiteRgb(s) && finiteRgb(b)) valid.push_back(idx);
    }

    const int validCount=static_cast<int>(valid.size());
    const int take=std::min(maxSamples,validCount);
    cv::Mat X(take+11,11,CV_64F,cv::Scalar(0)), Y(take+11,3,CV_64F,cv::Scalar(0));
    for(int j=0;j<take;++j){
        int vp=0;
        if(take>1 && validCount>take){
            // NumPy linspace(..., dtype=int64) on a non-negative range truncates toward zero.
            vp=static_cast<int>((static_cast<long double>(j)*static_cast<long double>(validCount-1)) /
                                static_cast<long double>(take-1));
        }else if(take>1){
            vp=j;
        }
        const int idx=valid[vp];
        const int y=idx/sourceProxy.cols, x=idx%sourceProxy.cols;
        const cv::Vec3f s=sourceProxy.at<cv::Vec3f>(y,x), b=baselineProxy.at<cv::Vec3f>(y,x);
        double ff[11]; polyFeatures(s,ff);
        for(int k=0;k<11;++k) X.at<double>(j,k)=ff[k];
        for(int c=0;c<3;++c) Y.at<double>(j,c)=static_cast<double>(b[c]);
    }

    // Python: ridge=np.sqrt(2e-3)*eye(float32) => float64 result because sqrt scalar is float64.
    const double ridge=std::sqrt(2e-3);
    for(int k=0;k<11;++k) X.at<double>(take+k,k)=ridge;

    if(stage) stage("wb_poly_solve_qr");
    cv::Mat coef;
    // Python uses np.linalg.lstsq(..., rcond=None), i.e. a least-squares solve.  The
    // appended sqrt(lambda)*I rows guarantee full column rank, so QR and SVD solve the
    // same regularized least-squares objective.  OpenCV DECOMP_SVD on some Windows
    // builds can enter a pathological >100 s path for particular WB data; DECOMP_QR
    // avoids that data-dependent stall without changing the fitted objective.  Numeric
    // parity tests against NumPy lstsq are performed after the Python float32 feature
    // construction and final coefficient cast.
    if(!cv::solve(X,Y,coef,cv::DECOMP_QR)) throw std::runtime_error("poly WB least-squares failed");
    if(!cv::checkRange(coef,true,nullptr,-std::numeric_limits<double>::max(),std::numeric_limits<double>::max())) throw std::runtime_error("poly WB least-squares non-finite");
    cv::Mat f32; coef.convertTo(f32,CV_32F); return f32;
}

cv::Mat applyPoly11x3(const cv::Mat& rgb,const cv::Mat& coef){
    CV_Assert(rgb.type()==CV_32FC3 && coef.rows==11 && coef.cols==3);
    cv::Mat out(rgb.size(),CV_32FC3);
    cv::parallel_for_(cv::Range(0,rgb.rows),[&](const cv::Range&r){
        for(int y=r.start;y<r.end;++y){const cv::Vec3f*sp=rgb.ptr<cv::Vec3f>(y);cv::Vec3f*op=out.ptr<cv::Vec3f>(y);
            for(int x=0;x<rgb.cols;++x){const float R=sp[x][0],G=sp[x][1],B=sp[x][2];const float f[11]={R,G,B,R*G,R*B,G*B,R*R,G*G,B*B,R*G*B,1.0f};cv::Vec3f q(0,0,0);for(int k=0;k<11;++k){const float*cp=coef.ptr<float>(k);q[0]+=f[k]*cp[0];q[1]+=f[k]*cp[1];q[2]+=f[k]*cp[2];}op[x][0]=clampf(q[0],0,1);op[x][1]=clampf(q[1],0,1);op[x][2]=clampf(q[2],0,1);}
        }
    });
    return out;
}

cv::Mat guidedOneCpu(const cv::Mat& I,const cv::Mat& p,int radius,float eps){
    const cv::Size k(2*radius+1,2*radius+1);cv::Mat meanI,meanP,corrI,corrIp,varI,covIp,a,b,meanA,meanB,q,tmp;
    cv::boxFilter(I,meanI,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::boxFilter(p,meanP,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::multiply(I,I,tmp);cv::boxFilter(tmp,corrI,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::multiply(I,p,tmp);cv::boxFilter(tmp,corrIp,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::multiply(meanI,meanI,tmp);varI=corrI-tmp;cv::multiply(meanI,meanP,tmp);covIp=corrIp-tmp;
    cv::divide(covIp,varI+eps,a);b=meanP-a.mul(meanI);
    cv::boxFilter(a,meanA,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::boxFilter(b,meanB,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    q=meanA.mul(I)+meanB;return q;
}

cv::Mat guidedOneUmat(const cv::Mat& I,const cv::Mat& p,int radius,float eps){
    const cv::Size k(2*radius+1,2*radius+1);cv::UMat uI=I.getUMat(cv::ACCESS_READ),up=p.getUMat(cv::ACCESS_READ),meanI,meanP,corrI,corrIp,varI,covIp,a,b,meanA,meanB,q,tmp;
    cv::boxFilter(uI,meanI,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::boxFilter(up,meanP,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::multiply(uI,uI,tmp);cv::boxFilter(tmp,corrI,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::multiply(uI,up,tmp);cv::boxFilter(tmp,corrIp,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::multiply(meanI,meanI,tmp);cv::subtract(corrI,tmp,varI);cv::multiply(meanI,meanP,tmp);cv::subtract(corrIp,tmp,covIp);
    cv::add(varI,cv::Scalar(eps),tmp);cv::divide(covIp,tmp,a);cv::multiply(a,meanI,tmp);cv::subtract(meanP,tmp,b);
    cv::boxFilter(a,meanA,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);cv::boxFilter(b,meanB,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::multiply(meanA,uI,tmp);cv::add(tmp,meanB,q);cv::Mat out;q.copyTo(out);return out;
}

cv::Mat guidedPair(const cv::Mat& guide,const cv::Mat& delta,int radius,float eps,Backend backend){
    CV_Assert(guide.type()==CV_32F && delta.type()==CV_32FC2 && guide.size()==delta.size());std::vector<cv::Mat>d;cv::split(delta,d);std::vector<cv::Mat>q(2);
    const bool gpu=(backend==Backend::GPUOpenCL && cv::ocl::useOpenCL() && guide.total()>=1000000);
    for(int c=0;c<2;++c)q[c]=gpu?guidedOneUmat(guide,d[c],radius,eps):guidedOneCpu(guide,d[c],radius,eps);
    cv::Mat out;cv::merge(q,out);return out;
}

cv::Mat wbContract(const cv::Mat& sourceLab,const cv::Mat& baselineLab,const cv::Mat& targetRgb,float mix,Backend backend,const std::function<void(const char*)>& stage){
    if(stage) stage("wb_target_lab");
    cv::Mat targetLab=rgbToLab(targetRgb),delta(sourceLab.size(),CV_32FC2);cv::parallel_for_(cv::Range(0,sourceLab.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){const cv::Vec3f*s=sourceLab.ptr<cv::Vec3f>(y),*b=baselineLab.ptr<cv::Vec3f>(y),*t=targetLab.ptr<cv::Vec3f>(y);cv::Vec2f*d=delta.ptr<cv::Vec2f>(y);for(int x=0;x<sourceLab.cols;++x){float da=t[x][1]-b[x][1];da*=mix;da+=b[x][1];da-=s[x][1];float db=t[x][2]-b[x][2];db*=mix;db+=b[x][2];db-=s[x][2];d[x][0]=da;d[x][1]=db;}}});
    const int radius=std::clamp(static_cast<int>(std::nearbyint(.0040*std::max(sourceLab.rows,sourceLab.cols))),6,14);cv::Mat L,sa,sb;splitLab(sourceLab,L,sa,sb);
    if(stage) stage("wb_guided");
    cv::Mat filt=guidedPair(L,delta,radius,12.0f,backend);
    if(stage) stage("wb_compose");
    cv::Mat out=baselineLab.clone();cv::parallel_for_(cv::Range(0,out.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){cv::Vec3f*o=out.ptr<cv::Vec3f>(y);const cv::Vec3f*s=sourceLab.ptr<cv::Vec3f>(y);const cv::Vec2f*f=filt.ptr<cv::Vec2f>(y);for(int x=0;x<out.cols;++x){o[x][1]=s[x][1]+f[x][0];o[x][2]=s[x][2]+f[x][1];}}});
    // Python V210/V194 WB export contract: full exact fixed-L/hue gamut compression.
    if(stage) stage("wb_gamut_v194");
    gamutGuard(out);
    if(stage) stage("wb_lab_to_rgb");
    return labToRgb(out);
}

cv::Vec3f srgbToLinear(const cv::Vec3f&x){cv::Vec3f o;for(int c=0;c<3;++c)o[c]=x[c]<=.04045f?x[c]/12.92f:std::pow((x[c]+.055f)/1.055f,2.4f);return o;}
cv::Vec3f linearToSrgb(const cv::Vec3f&x){cv::Vec3f o;for(int c=0;c<3;++c){float v=std::max(0.0f,x[c]);o[c]=clampf(v<=.0031308f?12.92f*v:1.055f*std::pow(v,1.0f/2.4f)-.055f,0,1);}return o;}
float angleError(float a,float b){return std::abs(std::fmod(a-b+540.0f,360.0f)-180.0f);}

struct RgbUvMeta{cv::Vec3f gains{1,1,1};float confidence=0,gainAngle=0,gainMag=0;};
RgbUvMeta rgbuvEstimate(const cv::Mat& proxy){
    constexpr int bins=72;constexpr float lo=-1.25f,hi=1.25f;const float step=(hi-lo)/bins;cv::Mat H(bins,bins,CV_32F,cv::Scalar(0));int valid=0;
    for(int y=0;y<proxy.rows;++y){const cv::Vec3f*p=proxy.ptr<cv::Vec3f>(y);for(int x=0;x<proxy.cols;++x){const float R=clampf(p[x][0],1e-4f,1),G=clampf(p[x][1],1e-4f,1),B=clampf(p[x][2],1e-4f,1);const float lum=.2126f*R+.7152f*G+.0722f*B,mx=std::max({R,G,B}),mn=std::min({R,G,B}),sat=(mx-mn)/std::max(mx,1e-4f);if(!(lum>.035f&&lum<.965f&&mx<.995f&&mn>.003f))continue;float u=std::log(R/G),v=std::log(B/G);int iu=static_cast<int>((u-lo)/step),iv=static_cast<int>((v-lo)/step);if(iu<0||iu>=bins||iv<0||iv>=bins)continue;float w=(.30f+.70f*(1-clampf(sat,0,1)))*(.35f+.65f*(1-std::abs(lum-.5f)/.5f));H.at<float>(iu,iv)+=w;++valid;}}
    RgbUvMeta m;if(valid<128)return m;cv::GaussianBlur(H,H,cv::Size(),1.0);double total=cv::sum(H)[0]+1e-8;int bi=0,bj=0;float best=-1;for(int i=0;i<bins;++i)for(int j=0;j<bins;++j){float u=lo+(i+.5f)*step,v=lo+(j+.5f)*step,score=H.at<float>(i,j)*std::exp(-.18f*(u*u+v*v));if(score>best){best=score;bi=i;bj=j;}}double local=0;for(int i=std::max(0,bi-2);i<std::min(bins,bi+3);++i)for(int j=std::max(0,bj-2);j<std::min(bins,bj+3);++j)local+=H.at<float>(i,j);float mass=static_cast<float>(local/total),cov=static_cast<float>(valid)/proxy.total(),massConf=clampf((mass-.010f)/.100f,0,1);m.confidence=clampf(.75f*massConf+.25f*clampf(cov/.55f,0,1),0,1);float u=lo+(bi+.5f)*step,v=lo+(bj+.5f)*step;cv::Vec3f illum(std::exp(u),1,std::exp(v));float geom=std::exp((std::log(illum[0])+std::log(illum[1])+std::log(illum[2]))/3.0f),strength=.10f+.78f*m.confidence;for(int c=0;c<3;++c)m.gains[c]=std::pow(clampf(geom/illum[c],.62f,1.62f),strength);
    cv::Mat patch(1,1,CV_32FC3,cv::Scalar(.5f,.5f,.5f));cv::Vec3f q=linearToSrgb(srgbToLinear(patch.at<cv::Vec3f>(0,0)).mul(m.gains));patch.at<cv::Vec3f>(0,0)=q;cv::Mat lab=rgbToLab(patch);cv::Vec3f lv=lab.at<cv::Vec3f>(0,0);m.gainAngle=std::fmod(rad2deg(std::atan2(lv[2],lv[1]))+360.0f,360.0f);m.gainMag=std::hypot(lv[1],lv[2]);return m;
}

cv::Mat applyLinearGains(const cv::Mat& rgb,const cv::Vec3f& gains){cv::Mat out(rgb.size(),CV_32FC3);cv::parallel_for_(cv::Range(0,rgb.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){const cv::Vec3f*s=rgb.ptr<cv::Vec3f>(y);cv::Vec3f*o=out.ptr<cv::Vec3f>(y);for(int x=0;x<rgb.cols;++x){cv::Vec3f l=srgbToLinear(s[x]);l[0]*=gains[0];l[1]*=gains[1];l[2]*=gains[2];o[x]=linearToSrgb(l);}}});return out;}

bool rgbuvRescueActive(const ColorAnalysis&c,const RgbUvMeta&m){const float angle=std::fmod(c.global_angle+360.0f,360.0f),expected=std::fmod(angle+180.0f,360.0f);return c.branch=="none"&&angle>=105.0f&&angle<=285.0f&&c.global_cast_conf>=.28f&&c.field_mag>=4.5f&&m.confidence>=.40f&&angleError(m.gainAngle,expected)<=60.0f;}

cv::Mat applyExternalWb(const cv::Mat& sourceRgb,const cv::Mat& sourceLab,const cv::Mat& baselineRgb,const cv::Mat& baselineLab,const cv::Mat& proxyRgb,const ColorAnalysis&c,Backend backend,std::string&mode,const std::function<void(const char*)>& stage){
    if(c.branch=="global_cast"){
        if(stage) stage("wb_poly_base_proxy");
        cv::Mat baseProxy=resizeLike(baselineRgb,proxyRgb.size());
        if(stage) stage("wb_poly_fit");
        cv::Mat coef=fitPoly11x3(proxyRgb,baseProxy,65000,stage);
        if(stage) stage("wb_poly_target");
        cv::Mat target=applyPoly11x3(sourceRgb,coef);
        mode="poly_globalcast";
        return wbContract(sourceLab,baselineLab,target,.90f,backend,stage);
    }
    if(c.branch=="none"){
        if(stage) stage("wb_rgbuv_estimate");
        RgbUvMeta uv=rgbuvEstimate(proxyRgb);
        if(rgbuvRescueActive(c,uv)){
            if(stage) stage("wb_rgbuv_target");
            cv::Mat target=applyLinearGains(sourceRgb,uv.gains);
            float mix=.70f*uv.confidence;mode="rgbuv_detection_rescue";
            return wbContract(sourceLab,baselineLab,target,mix,backend,stage);
        }
    }
    if(stage) stage("wb_passthrough");
    mode=(c.branch=="split_tone"?"split_tone":"v72_passthrough");return baselineRgb.clone();
}


struct SkinMeta{bool active=false;std::string mode="none";float coverage=0,maxdab=0;int anchors=0;};

float broadSkinSupport(const cv::Vec3f&v){float L=v[0],a=v[1],b=v[2],C=std::hypot(a,b);return clampf(smoothstep(.8f,4,a)*(1-smoothstep(30,42,a))*smoothstep(1,4,b)*(1-smoothstep(35,48,b))*smoothstep(3,7,C)*(1-smoothstep(43,56,C))*smoothstep(18,30,L)*(1-smoothstep(90,98,L)),0,1);}

cv::Vec2f plausibilityDelta(float a,float b,bool strong){float da=0,db=0,bcap=2.05f*std::max(a,0.0f)+8;if(b>bcap)db-=std::min(6.0f,b-bcap);float acap=2.60f*std::max(b,0.0f)+18;if(a>acap)da-=std::min(7.0f,a-acap);float C=std::hypot(a,b);if(strong&&a>3&&b>2&&C<16.8f&&C>1e-5f){float need=std::min(3.2f,16.8f-C);da+=need*a/C;db+=need*b/C;}float m=std::hypot(da,db);if(m>7){da*=7/m;db*=7/m;}return{da,db};}

SkinMeta applySkinOwner(const cv::Mat& sourceLab,const cv::Mat& baselineLab,cv::Mat& finalLab){
    SkinMeta meta;cv::Mat fp=makeProxy(finalLab,420),sp=makeProxy(sourceLab,420),bp=makeProxy(baselineLab,420);cv::Mat mask(fp.rows,fp.cols,CV_8U,cv::Scalar(0));int cnt=0;for(int y=0;y<fp.rows;++y){const cv::Vec3f*f=fp.ptr<cv::Vec3f>(y);unsigned char*m=mask.ptr<unsigned char>(y);for(int x=0;x<fp.cols;++x){float s=broadSkinSupport(f[x]);if(s>.10f){m[x]=255;++cnt;}}}float cov=static_cast<float>(cnt)/std::max<size_t>(1,mask.total());if(cov<.001f)return meta;cv::morphologyEx(mask,mask,cv::MORPH_CLOSE,cv::Mat::ones(5,5,CV_8U));cv::Mat labels,stats,cents;int n=cv::connectedComponentsWithStats(mask,labels,stats,cents,8,CV_32S);struct A{cv::Vec2f vec;cv::Vec2f center;float score;};std::vector<A>anchors;
    for(int id=1;id<n;++id){int area=stats.at<int>(id,cv::CC_STAT_AREA);if(area<std::max(60,static_cast<int>(.002*mask.total())))continue;std::vector<float>sa,sb,ba,bb,fa,fb;for(int y=0;y<labels.rows;++y){const int*lp=labels.ptr<int>(y);const cv::Vec3f*sv=sp.ptr<cv::Vec3f>(y),*bv=bp.ptr<cv::Vec3f>(y),*fv=fp.ptr<cv::Vec3f>(y);for(int x=0;x<labels.cols;++x)if(lp[x]==id&&broadSkinSupport(fv[x])>.10f){sa.push_back(sv[x][1]);sb.push_back(sv[x][2]);ba.push_back(bv[x][1]);bb.push_back(bv[x][2]);fa.push_back(fv[x][1]);fb.push_back(fv[x][2]);}}if(fa.size()<48)continue;cv::Vec2f sr(percentileVector(sa,50),percentileVector(sb,50)),br(percentileVector(ba,50),percentileVector(bb,50)),fr(percentileVector(fa,50),percentileVector(fb,50));auto ps=plausibilityDelta(sr[0],sr[1],false),pbv=plausibilityDelta(br[0],br[1],false),pf=plausibilityDelta(fr[0],fr[1],true);float pens=std::hypot(ps[0],ps[1]),penb=std::hypot(pbv[0],pbv[1]);cv::Vec2f ref=penb+.35f<pens?br:(pens+.35f<penb?sr:.55f*br+.45f*sr);cv::Vec2f dmg=ref-fr;float dm=std::hypot(dmg[0],dmg[1]),dg=smoothstep(.55f,2.4f,dm);cv::Vec2f vec=.78f*dg*dmg+.72f*pf;float vm=std::hypot(vec[0],vec[1]);if(vm>6.6f)vec*=6.6f/vm;float sc=clampf(std::max(dg,.72f*smoothstep(.35f,2.5f,std::hypot(pf[0],pf[1]))),0,1);if(std::hypot(vec[0],vec[1])>.18f&&sc>.08f){float cx=static_cast<float>(cents.at<double>(id,0))/fp.cols,cy=static_cast<float>(cents.at<double>(id,1))/fp.rows;anchors.push_back({vec,{cx,cy},sc});}}
    if(anchors.empty())return meta;meta.anchors=static_cast<int>(anchors.size());meta.mode="residual";uint64_t active=0;float maxd=0;cv::Mat original=finalLab.clone();cv::parallel_for_(cv::Range(0,finalLab.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){cv::Vec3f*p=finalLab.ptr<cv::Vec3f>(y);const cv::Vec3f*s=sourceLab.ptr<cv::Vec3f>(y);for(int x=0;x<finalLab.cols;++x){float mat=std::max(broadSkinSupport(p[x]),broadSkinSupport(s[x]));if(mat<.035f)continue;float xn=(x+.5f)/finalLab.cols,yn=(y+.5f)/finalLab.rows;cv::Vec2f sum(0,0);float sw=0;for(const auto&a:anchors){float dx=xn-a.center[0],dy=yn-a.center[1],d=std::sqrt(dx*dx+dy*dy);float w=std::exp(-d*d/(2*.18f*.18f))*a.score*mat;sum+=w*a.vec;sw+=w;}if(sw>1e-5f){cv::Vec2f d=sum/sw;float gate=smoothstep(.035f,.20f,mat),da=d[0]*gate,db=d[1]*gate,mag=std::hypot(da,db);if(mag>8){da*=8/mag;db*=8/mag;mag=8;}if(mag>.055f){p[x][1]+=da;p[x][2]+=db;}}}}});
    // Diagnostics in a cheap second sampled pass.
    int stride=std::max(1,static_cast<int>(std::sqrt(finalLab.total()/1000000.0)));for(int y=0;y<finalLab.rows;y+=stride){const cv::Vec3f*a=original.ptr<cv::Vec3f>(y),*b=finalLab.ptr<cv::Vec3f>(y);for(int x=0;x<finalLab.cols;x+=stride){float d=std::hypot(b[x][1]-a[x][1],b[x][2]-a[x][2]);if(d>.055f){++active;maxd=std::max(maxd,d);}}}meta.coverage=static_cast<float>(active*stride*stride)/std::max<size_t>(1,finalLab.total());meta.maxdab=maxd;meta.active=active>0;return meta;
}

inline cv::Vec3f labToLinearRgb(const cv::Vec3f&v){float fy=(v[0]+16)/116,fx=fy+v[1]/500,fz=fy-v[2]/200,d=6.0f/29.0f;auto fi=[&](float t){return t>d?t*t*t:3*d*d*(t-4.0f/29.0f);};float X=fi(fx)*.95047f,Y=fi(fy),Z=fi(fz)*1.08883f;return{3.2404542f*X-1.5371385f*Y-.4985314f*Z,-.9692660f*X+1.8760108f*Y+.0415560f*Z,.0556434f*X-.2040259f*Y+1.0572252f*Z};}
inline bool inGamut(const cv::Vec3f&r,float e=1e-6f){return r[0]>=-e&&r[0]<=1+e&&r[1]>=-e&&r[1]<=1+e&&r[2]>=-e&&r[2]<=1+e;}
struct Quality10GamutMeta { uint64_t candidates=0, oog=0; };

Quality10GamutMeta quality10ConditionalGamut(cv::Mat& lab) {
    // Exact CPU mathematics of Python _quality10_conditional_gamut_compress():
    // full-resolution per-pixel candidate gate, strict linear-sRGB test, 7 dyadic bisections,
    // then the same tiny inward bias. No proxy spatial mask/field is introduced.
    Quality10GamutMeta meta;
    std::atomic<uint64_t> cand_count{0}, oog_count{0};
    cv::parallel_for_(cv::Range(0, lab.rows), [&](const cv::Range& r) {
        uint64_t local_cand=0, local_oog=0;
        for (int y=r.start; y<r.end; ++y) {
            cv::Vec3f* p=lab.ptr<cv::Vec3f>(y);
            for (int x=0; x<lab.cols; ++x) {
                const float L=p[x][0], a=p[x][1], b=p[x][2];
                const float C=std::sqrt(a*a+b*b);
                const bool cand=(C>38.0f) || ((L>68.0f)&&(C>0.35f)) || ((L<8.0f)&&(C>16.0f));
                if(!cand) continue;
                ++local_cand;
                const cv::Vec3f lin0=labToLinearRgb(p[x]);
                const bool oog=(lin0[0] < -2e-5f || lin0[0] > 1.00002f ||
                                lin0[1] < -2e-5f || lin0[1] > 1.00002f ||
                                lin0[2] < -2e-5f || lin0[2] > 1.00002f);
                if(!oog) continue;
                ++local_oog;
                float lo=0.0f, hi=1.0f;
                for(int i=0;i<7;++i){
                    const float mid=(lo+hi)*0.5f;
                    const cv::Vec3f q(L,a*mid,b*mid);
                    const cv::Vec3f lin=labToLinearRgb(q);
                    const bool inside=(lin[0]>=-1e-6f&&lin[0]<=1.000001f&&
                                       lin[1]>=-1e-6f&&lin[1]<=1.000001f&&
                                       lin[2]>=-1e-6f&&lin[2]<=1.000001f);
                    if(inside) lo=mid; else hi=mid;
                }
                const float sc=std::max(0.0f,lo-(1.0f/256.0f));
                p[x][1]=a*sc; p[x][2]=b*sc;
            }
        }
        cand_count.fetch_add(local_cand,std::memory_order_relaxed);
        oog_count.fetch_add(local_oog,std::memory_order_relaxed);
    });
    meta.candidates=cand_count.load(std::memory_order_relaxed);
    meta.oog=oog_count.load(std::memory_order_relaxed);
    return meta;
}

void gamutGuard(cv::Mat& lab){
    // Python _export_gamut_compress_lab contract.
    cv::parallel_for_(cv::Range(0,lab.rows),[&](const cv::Range&r){
        for(int y=r.start;y<r.end;++y){
            cv::Vec3f* p=lab.ptr<cv::Vec3f>(y);
            for(int x=0;x<lab.cols;++x){
                if(inGamut(labToLinearRgb(p[x]),0.0f)) continue;
                float lo=0.0f,hi=1.0f;
                for(int i=0;i<10;++i){
                    const float mid=(lo+hi)*0.5f;
                    const cv::Vec3f q(p[x][0],p[x][1]*mid,p[x][2]*mid);
                    if(inGamut(labToLinearRgb(q),0.0f)) lo=mid; else hi=mid;
                }
                const float sc=clampf(lo*0.9995f,0.0f,1.0f);
                p[x][1]*=sc; p[x][2]*=sc;
            }
        }
    });
}

// -----------------------------------------------------------------------------
// Metadata preservation lifted from the supplied DenoiseCpp project.
// -----------------------------------------------------------------------------

std::vector<unsigned char> readAll(const fs::path&p){std::ifstream f(p,std::ios::binary);if(!f)return{};f.seekg(0,std::ios::end);const auto end=f.tellg();if(end<=std::streampos(0))return{};const auto n=static_cast<std::streamsize>(end);f.seekg(0,std::ios::beg);std::vector<unsigned char>b(static_cast<size_t>(n));f.read(reinterpret_cast<char*>(b.data()),n);if(!f)return{};return b;}
struct ExifOrientationRef { int value=1; size_t value_offset=0; bool little=false; bool valid=false; };

ExifOrientationRef findExifOrientationInApp1(const unsigned char* seg,size_t n){
    ExifOrientationRef r;
    // seg includes FF E1 + two-byte JPEG segment length. Payload must start with Exif\0\0.
    if(n<18||seg[0]!=0xFF||seg[1]!=0xE1||std::memcmp(seg+4,"Exif\0\0",6)!=0)return r;
    const size_t tiff=10;
    if(tiff+8>n)return r;
    const bool le=seg[tiff]=='I'&&seg[tiff+1]=='I';
    const bool be=seg[tiff]=='M'&&seg[tiff+1]=='M';
    if(!le&&!be)return r;
    auto u16=[&](size_t p)->uint16_t{if(p+2>n)return 0;return le?static_cast<uint16_t>(seg[p]|(seg[p+1]<<8)):static_cast<uint16_t>((seg[p]<<8)|seg[p+1]);};
    auto u32=[&](size_t p)->uint32_t{if(p+4>n)return 0;return le?(uint32_t(seg[p])|(uint32_t(seg[p+1])<<8)|(uint32_t(seg[p+2])<<16)|(uint32_t(seg[p+3])<<24)):((uint32_t(seg[p])<<24)|(uint32_t(seg[p+1])<<16)|(uint32_t(seg[p+2])<<8)|uint32_t(seg[p+3]));};
    if(u16(tiff+2)!=42)return r;
    const uint32_t ifd0off=u32(tiff+4); const size_t ifd=tiff+static_cast<size_t>(ifd0off);
    if(ifd+2>n)return r; const uint16_t count=u16(ifd);
    for(uint16_t i=0;i<count;++i){const size_t e=ifd+2+size_t(i)*12;if(e+12>n)break;const uint16_t tag=u16(e),type=u16(e+2);const uint32_t cnt=u32(e+4);if(tag!=0x0112||type!=3||cnt<1)continue;const uint16_t v=u16(e+8);if(v>=1&&v<=8){r.value=static_cast<int>(v);r.value_offset=e+8;r.little=le;r.valid=true;}return r;}
    return r;
}

int extractJpegExifOrientation(const std::vector<unsigned char>&buf){
    if(buf.size()<4||buf[0]!=0xFF||buf[1]!=0xD8)return 1;size_t pos=2;
    while(pos+4<=buf.size()){if(buf[pos]!=0xFF)break;size_t st=pos;while(pos<buf.size()&&buf[pos]==0xFF)++pos;if(pos>=buf.size())break;unsigned char marker=buf[pos++];if(marker==0xD9||marker==0xDA)break;if(marker==0x01||(marker>=0xD0&&marker<=0xD7))continue;if(pos+2>buf.size())break;uint16_t len=static_cast<uint16_t>((buf[pos]<<8)|buf[pos+1]);if(len<2||pos+len>buf.size())break;if(marker==0xE1){const size_t end=pos+len;auto r=findExifOrientationInApp1(buf.data()+st,end-st);if(r.valid)return r.value;}pos+=len;}return 1;
}

void patchApp1OrientationToOne(std::vector<unsigned char>&seg){
    auto r=findExifOrientationInApp1(seg.data(),seg.size());if(!r.valid)return;
    if(r.little){seg[r.value_offset]=1;seg[r.value_offset+1]=0;}else{seg[r.value_offset]=0;seg[r.value_offset+1]=1;}
}

void applyExifOrientation(cv::Mat&img,int o){
    cv::Mat t;
    switch(o){
        case 2: cv::flip(img,t,1); break;
        case 3: cv::rotate(img,t,cv::ROTATE_180); break;
        case 4: cv::flip(img,t,0); break;
        case 5: cv::transpose(img,t); break;
        case 6: cv::rotate(img,t,cv::ROTATE_90_CLOCKWISE); break;
        case 7: cv::transpose(img,t); cv::flip(t,t,-1); break;
        case 8: cv::rotate(img,t,cv::ROTATE_90_COUNTERCLOCKWISE); break;
        default: return;
    }
    img=t;
}

std::vector<unsigned char> extractJpegAppSegments(const fs::path&src){auto buf=readAll(src);if(buf.size()<4||buf[0]!=0xFF||buf[1]!=0xD8)return{};std::vector<unsigned char>s;size_t pos=2;while(pos+4<=buf.size()){if(buf[pos]!=0xFF)break;size_t st=pos;while(pos<buf.size()&&buf[pos]==0xFF)++pos;if(pos>=buf.size())break;unsigned char marker=buf[pos++];if(marker==0xD9||marker==0xDA)break;if(marker==0x01||(marker>=0xD0&&marker<=0xD7))continue;if(pos+2>buf.size())break;uint16_t len=static_cast<uint16_t>((buf[pos]<<8)|buf[pos+1]);if(len<2||pos+len>buf.size())break;if(marker==0xE1||marker==0xE2||marker==0xED||marker==0xEE){std::vector<unsigned char>seg(buf.begin()+static_cast<std::ptrdiff_t>(st),buf.begin()+static_cast<std::ptrdiff_t>(pos+len));if(marker==0xE1)patchApp1OrientationToOne(seg);s.insert(s.end(),seg.begin(),seg.end());}pos+=len;}return s;}
std::vector<unsigned char> extractPngColorChunks(const fs::path&src){auto b=readAll(src);static const unsigned char sig[8]={0x89,0x50,0x4E,0x47,0x0D,0x0A,0x1A,0x0A};if(b.size()<8||std::memcmp(b.data(),sig,8)!=0)return{};std::vector<unsigned char>o;size_t pos=8;while(pos+12<=b.size()){uint32_t n=(uint32_t(b[pos])<<24)|(uint32_t(b[pos+1])<<16)|(uint32_t(b[pos+2])<<8)|b[pos+3];if(pos+12+n>b.size())break;const char*t=reinterpret_cast<const char*>(&b[pos+4]);if(!std::memcmp(t,"iCCP",4)||!std::memcmp(t,"sRGB",4)||!std::memcmp(t,"gAMA",4)||!std::memcmp(t,"cHRM",4)||!std::memcmp(t,"eXIf",4))o.insert(o.end(),b.begin()+static_cast<std::ptrdiff_t>(pos),b.begin()+static_cast<std::ptrdiff_t>(pos+12+n));if(!std::memcmp(t,"IEND",4))break;pos+=12+n;}return o;}

// -----------------------------------------------------------------------------
// R10.8-PERF-FINAL2 Denoise & Detail Recovery Engine (Native C++ Implementation)
// -----------------------------------------------------------------------------

constexpr float kNlmHMin = 7.0f;
constexpr float kNlmHMax = 17.0f;
constexpr int kShockIters = 2;
constexpr float kShockDt = 0.16f;
constexpr float kShockMaxStep = 1.50f;
constexpr int kLineFineLength = 5;
constexpr int kLineBroadLength = 9;
constexpr float kLineFineStrength = 0.95f;
constexpr float kLineBroadStrength = 1.00f;
constexpr float kLineSharpAmount = 0.20f;
constexpr float kCoarseShapeSigma = 2.0f;
constexpr int kGuidedChromaRadius = 12;
constexpr float kGuidedChromaEps = 0.002f;
constexpr float kChromaGateP90Lo = 3.2f;
constexpr float kChromaGateP90Hi = 5.5f;
constexpr int kLineOpenTile = 512;

inline float linearSmoothstep(float x, float lo, float hi) {
    return clampf((x - lo) / (hi - lo + 1e-6f), 0.0f, 1.0f);
}

inline cv::Mat gaussDenoise(const cv::Mat& src, double sigma) {
    cv::Mat dst;
    cv::GaussianBlur(src, dst, cv::Size(0, 0), sigma, sigma, cv::BORDER_REFLECT101);
    return dst;
}

inline int reflect101Denoise(int p, int len) {
    if (len <= 1) return 0;
    while (p < 0 || p >= len) {
        if (p < 0) p = -p;
        else if (p >= len) p = 2 * len - 2 - p;
    }
    return p;
}

inline float sampleBilinearReflectPtr(const float* data, int cols, int rows, size_t step, float x, float y) {
    // Match cv::remap(..., INTER_LINEAR, BORDER_REFLECT101) without allocating map matrices.
    // OpenCV quantizes the interpolation fractions to INTER_TAB_SIZE (=32) before blending.
    // Keeping this fused sampler preserves the C++ performance optimization while restoring
    // the exact R10.8 sampling behavior.
    constexpr int kInterBits = 5;
    constexpr int kInterTabSize = 1 << kInterBits;

    int x0 = static_cast<int>(std::floor(x));
    int y0 = static_cast<int>(std::floor(y));
    int ifx = cvRound((x - static_cast<float>(x0)) * static_cast<float>(kInterTabSize));
    int ify = cvRound((y - static_cast<float>(y0)) * static_cast<float>(kInterTabSize));
    if (ifx >= kInterTabSize) { ++x0; ifx = 0; }
    if (ify >= kInterTabSize) { ++y0; ify = 0; }
    ifx = std::max(0, std::min(kInterTabSize - 1, ifx));
    ify = std::max(0, std::min(kInterTabSize - 1, ify));

    const float fx = static_cast<float>(ifx) * (1.0f / static_cast<float>(kInterTabSize));
    const float fy = static_cast<float>(ify) * (1.0f / static_cast<float>(kInterTabSize));

    const int rx0 = reflect101Denoise(x0, cols);
    const int rx1 = reflect101Denoise(x0 + 1, cols);
    const int ry0 = reflect101Denoise(y0, rows);
    const int ry1 = reflect101Denoise(y0 + 1, rows);

    const float* row0 = data + ry0 * step;
    const float* row1 = data + ry1 * step;

    const float p00 = row0[rx0];
    const float p01 = row0[rx1];
    const float p10 = row1[rx0];
    const float p11 = row1[rx1];

    // OpenCV INTER_LINEAR table uses four float32 bilinear weights. Keep the
    // same accumulation shape so this fused sampler is bit-equivalent to cv::remap.
    const float one_minus_fx = 1.0f - fx;
    const float one_minus_fy = 1.0f - fy;
    const float w00 = one_minus_fx * one_minus_fy;
    const float w01 = fx * one_minus_fy;
    const float w10 = one_minus_fx * fy;
    const float w11 = fx * fy;
    return ((p00 * w00 + p01 * w01) + p10 * w10) + p11 * w11;
}

float fastPercentileMat(const cv::Mat& src, float q, int max_samples = 262144) {
    CV_Assert(src.type() == CV_32F);
    const int total = static_cast<int>(src.total());
    if (total == 0) return 0.0f;
    std::vector<float> samples;
    if (total <= max_samples) {
        samples.resize(total);
        if (src.isContinuous()) {
            std::memcpy(samples.data(), src.ptr<float>(0), total * sizeof(float));
        } else {
            int idx = 0;
            for (int r = 0; r < src.rows; ++r) {
                const float* p = src.ptr<float>(r);
                for (int c = 0; c < src.cols; ++c) samples[idx++] = p[c];
            }
        }
    } else {
        const int step = std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<double>(total) / static_cast<double>(max_samples)))));
        samples.reserve((src.rows / step + 1) * (src.cols / step + 1));
        for (int r = 0; r < src.rows; r += step) {
            const float* p = src.ptr<float>(r);
            for (int c = 0; c < src.cols; c += step) {
                samples.push_back(p[c]);
            }
        }
    }
    if (samples.empty()) return 0.0f;
    // NumPy np.percentile default is linear interpolation between the two surrounding ranks.
    return percentileVector(std::move(samples), static_cast<double>(q));
}


inline uint32_t positiveFloatBits(float v) {
    uint32_t bits = 0;
    std::memcpy(&bits, &v, sizeof(bits));
    return bits;
}

inline float floatFromBits(uint32_t bits) {
    float v = 0.0f;
    std::memcpy(&v, &bits, sizeof(v));
    return v;
}

// Exact Python R10.8 sigma median without materializing millions of residuals.
// Positive IEEE-754 float bit patterns sort in numeric order, so two 16-bit radix
// passes recover the middle order statistics exactly with fixed memory.
float exactMedianAbsPythonWeak(const cv::Mat& hp, const cv::Mat& mag, float threshold) {
    // Keep the 256 KiB histogram off the Windows default 1 MiB thread stack.
    std::vector<uint32_t> high_hist(65536, 0u);
    size_t count = 0;
    for (int r = 0; r < hp.rows; ++r) {
        const float* ph = hp.ptr<float>(r);
        const float* pm = mag.ptr<float>(r);
        for (int c = 0; c < hp.cols; ++c) {
            if (pm[c] > threshold) continue;
            const uint32_t bits = positiveFloatBits(std::abs(ph[c]));
            ++high_hist[bits >> 16];
            ++count;
        }
    }

    bool use_mask = true;
    if (count < 2000) {
        // Python fallback: vals = abs(hp).ravel().
        use_mask = false;
        std::fill(high_hist.begin(), high_hist.end(), 0u);
        count = hp.total();
        for (int r = 0; r < hp.rows; ++r) {
            const float* ph = hp.ptr<float>(r);
            for (int c = 0; c < hp.cols; ++c) {
                const uint32_t bits = positiveFloatBits(std::abs(ph[c]));
                ++high_hist[bits >> 16];
            }
        }
    }
    if (count == 0) return 0.0f;

    const size_t k0 = (count - 1) / 2;
    const size_t k1 = count / 2;
    uint32_t hi0 = 0, hi1 = 0;
    size_t base0 = 0, base1 = 0;
    size_t acc = 0;
    bool got0 = false, got1 = false;
    for (uint32_t h = 0; h < 65536; ++h) {
        const size_t next = acc + high_hist[h];
        if (!got0 && k0 < next) { hi0 = h; base0 = acc; got0 = true; }
        if (!got1 && k1 < next) { hi1 = h; base1 = acc; got1 = true; break; }
        acc = next;
    }

    // Reuse heap storage for the low-word histograms; at most 512 KiB total.
    std::vector<uint32_t> low0(65536, 0u);
    std::vector<uint32_t> low1;
    const bool same_hi = (hi0 == hi1);
    if (!same_hi) low1.assign(65536, 0u);
    for (int r = 0; r < hp.rows; ++r) {
        const float* ph = hp.ptr<float>(r);
        const float* pm = mag.ptr<float>(r);
        for (int c = 0; c < hp.cols; ++c) {
            if (use_mask && pm[c] > threshold) continue;
            const uint32_t bits = positiveFloatBits(std::abs(ph[c]));
            const uint32_t hi = bits >> 16;
            if (hi == hi0) ++low0[bits & 0xFFFFu];
            if (!same_hi && hi == hi1) ++low1[bits & 0xFFFFu];
        }
    }

    auto find_low = [](const std::vector<uint32_t>& hist, size_t rank_in_bucket) -> uint32_t {
        size_t a = 0;
        for (uint32_t lo = 0; lo < 65536; ++lo) {
            a += hist[lo];
            if (rank_in_bucket < a) return lo;
        }
        return 0;
    };
    const uint32_t lo0 = find_low(low0, k0 - base0);
    const uint32_t lo1 = same_hi ? find_low(low0, k1 - base1) : find_low(low1, k1 - base1);
    const float v0 = floatFromBits((hi0 << 16) | lo0);
    const float v1 = floatFromBits((hi1 << 16) | lo1);
    return (v0 + v1) * 0.5f;
}

float estimateNoiseSigma(const cv::Mat& y, cv::Mat& gx, cv::Mat& gy, cv::Mat& mag) {
    cv::Mat g = gaussDenoise(y, 1.0);
    cv::Sobel(g, gx, CV_32F, 1, 0, 3, 1.0, 0.0, cv::BORDER_REFLECT101);
    cv::Sobel(g, gy, CV_32F, 0, 1, 3, 1.0, 0.0, cv::BORDER_REFLECT101);
    cv::magnitude(gx, gy, mag);

    cv::Mat hp = y - gaussDenoise(y, 0.8);
    const float p35 = fastPercentileMat(mag, 35.0f);

    const float med = exactMedianAbsPythonWeak(hp, mag, p35);
    return clampf(med * 1.4826f, 0.5f, 6.0f);
}

void directionalLineScoreAndTangent(
    const cv::Mat& y,
    const cv::Mat& gx,
    const cv::Mat& gy,
    const cv::Mat& mag,
    float sigma_range,
    cv::Mat& line_out,
    cv::Mat& oriented_out
) {
    cv::Mat gx2, gy2, gxy;
    cv::multiply(gx, gx, gx2);
    cv::multiply(gy, gy, gy2);
    cv::multiply(gx, gy, gxy);

    cv::Mat jxx = gaussDenoise(gx2, 1.8);
    cv::Mat jyy = gaussDenoise(gy2, 1.8);
    cv::Mat jxy = gaussDenoise(gxy, 1.8);

    float p45 = fastPercentileMat(mag, 45.0f);
    float p92 = fastPercentileMat(mag, 92.0f);
    float grad_lo = std::max(1.0f, p45);
    float grad_hi = std::max(p45 + 0.8f, p92);

    const float inv_2sig2 = 1.0f / (2.0f * sigma_range * sigma_range + 1e-6f);

    struct StepConfig {
        float axis_wt;
        float spatial;
        float step;
    };
    const std::array<StepConfig, 4> steps = {{
        { std::exp(-1.0f * 1.0f / 8.0f), std::exp(-1.0f * 1.0f / 6.5f), 1.0f },
        { std::exp(-2.0f * 2.0f / 8.0f), std::exp(-2.0f * 2.0f / 6.5f), 2.0f },
        { std::exp(-3.0f * 3.0f / 8.0f), std::exp(-3.0f * 3.0f / 6.5f), 3.0f },
        { std::exp(-4.0f * 4.0f / 8.0f), std::exp(-4.0f * 4.0f / 6.5f), 4.0f }
    }};
    const float axis_wsum = 2.0f * (steps[0].axis_wt + steps[1].axis_wt + steps[2].axis_wt + steps[3].axis_wt);
    const float inv_axis_wsum = 1.0f / std::max(axis_wsum, 1e-6f);

    cv::Mat raw_line(y.size(), CV_32F);
    oriented_out.create(y.size(), CV_32F);

    const float* y_data = y.ptr<float>(0);
    const size_t y_step = y.step1();
    const int cols = y.cols;
    const int rows = y.rows;

    cv::parallel_for_(cv::Range(0, rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_y = y.ptr<float>(row);
            const float* p_gx = gx.ptr<float>(row);
            const float* p_gy = gy.ptr<float>(row);
            const float* p_mag = mag.ptr<float>(row);
            const float* p_jxx = jxx.ptr<float>(row);
            const float* p_jyy = jyy.ptr<float>(row);
            const float* p_jxy = jxy.ptr<float>(row);

            float* p_line = raw_line.ptr<float>(row);
            float* p_orient = oriented_out.ptr<float>(row);

            for (int col = 0; col < cols; ++col) {
                float cur_y = p_y[col];
                float xx = p_jxx[col];
                float yy_val = p_jyy[col];
                float xy = p_jxy[col];

                float tr = xx + yy_val;
                float diff = xx - yy_val;
                float disc = std::sqrt(std::max(diff * diff + 4.0f * xy * xy, 0.0f));
                float coherence = clampf(disc / (tr + 1e-4f), 0.0f, 1.0f);

                // Caller passes structure_tensor-equivalent mag = mag0 + 1e-6.
                float m = p_mag[col];
                float tx = -p_gy[col] / m;
                float ty = p_gx[col] / m;
                float nx = -ty;
                float ny = tx;

                float tangent_diff_acc = 0.0f;
                float normal_diff_acc = 0.0f;
                float oriented_acc = 0.65f * cur_y;
                float oriented_wsum = 0.65f;

                float px = static_cast<float>(col);
                float py = static_cast<float>(row);

                for (int s = 0; s < 4; ++s) {
                    float st = steps[s].step;
                    float awt = steps[s].axis_wt;
                    float spat = steps[s].spatial;

                    float smp_tp = sampleBilinearReflectPtr(y_data, cols, rows, y_step, px + st * tx, py + st * ty);
                    tangent_diff_acc += awt * std::abs(cur_y - smp_tp);
                    float diff_tp = smp_tp - cur_y;
                    float rw_tp = std::exp(-diff_tp * diff_tp * inv_2sig2);
                    float wt_tp = spat * rw_tp;
                    oriented_acc += wt_tp * smp_tp;
                    oriented_wsum += wt_tp;

                    float smp_tn = sampleBilinearReflectPtr(y_data, cols, rows, y_step, px - st * tx, py - st * ty);
                    tangent_diff_acc += awt * std::abs(cur_y - smp_tn);
                    float diff_tn = smp_tn - cur_y;
                    float rw_tn = std::exp(-diff_tn * diff_tn * inv_2sig2);
                    float wt_tn = spat * rw_tn;
                    oriented_acc += wt_tn * smp_tn;
                    oriented_wsum += wt_tn;

                    float smp_np = sampleBilinearReflectPtr(y_data, cols, rows, y_step, px + st * nx, py + st * ny);
                    normal_diff_acc += awt * std::abs(cur_y - smp_np);

                    float smp_nn = sampleBilinearReflectPtr(y_data, cols, rows, y_step, px - st * nx, py - st * ny);
                    normal_diff_acc += awt * std::abs(cur_y - smp_nn);
                }

                float tangent_diff = tangent_diff_acc * inv_axis_wsum;
                float normal_diff = normal_diff_acc * inv_axis_wsum;
                float ratio = normal_diff / (tangent_diff + 0.8f);
                float linearity = linearSmoothstep(ratio, 1.12f, 2.20f);

                float grad_gate = linearSmoothstep(p_mag[col], grad_lo, grad_hi);
                p_line[col] = clampf(coherence * linearity * (0.20f + 0.80f * grad_gate), 0.0f, 1.0f);
                p_orient[col] = oriented_acc / std::max(oriented_wsum, 1e-6f);
            }
        }
    });

    line_out = gaussDenoise(raw_line, 0.55);
    cv::min(line_out, 1.0, line_out);
    cv::max(line_out, 0.0, line_out);
}

cv::Mat textureGate(const cv::Mat& y, const cv::Mat& g07) {
    cv::Mat g15 = gaussDenoise(y, 1.5);
    cv::Mat g30 = gaussDenoise(y, 3.0);

    cv::Mat fine2, mid2, parent2;
    cv::Mat fine = cv::abs(y - g07);
    cv::Mat mid = cv::abs(g07 - g15);
    cv::Mat parent = cv::abs(g15 - g30);

    cv::multiply(fine, fine, fine2);
    cv::multiply(mid, mid, mid2);
    cv::multiply(parent, parent, parent2);

    cv::Mat fine_e, mid_e, par_e;
    cv::sqrt(gaussDenoise(fine2, 1.2) + 1e-4f, fine_e);
    cv::sqrt(gaussDenoise(mid2, 1.5) + 1e-4f, mid_e);
    cv::sqrt(gaussDenoise(parent2, 2.0) + 1e-4f, par_e);

    float act_lo = fastPercentileMat(mid_e, 45.0f);
    float act_hi = fastPercentileMat(mid_e, 90.0f);
    float act_hi_safe = std::max(act_lo + 0.2f, act_hi);

    cv::Mat tex(y.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, y.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_fine = fine_e.ptr<float>(row);
            const float* p_mid = mid_e.ptr<float>(row);
            const float* p_par = par_e.ptr<float>(row);
            float* p_tex = tex.ptr<float>(row);
            for (int col = 0; col < y.cols; ++col) {
                float fe = p_fine[col];
                float me = p_mid[col];
                float pe = p_par[col];
                float ratio = (0.7f * me + 0.3f * pe) / (fe + 0.7f);
                float act = linearSmoothstep(me, act_lo, act_hi_safe);
                p_tex[col] = clampf(linearSmoothstep(ratio, 0.22f, 0.78f) * act, 0.0f, 1.0f);
            }
        }
    });
    return tex;
}

cv::Mat hessianLineResponse(const cv::Mat& y, float sigma) {
    cv::Mat g = gaussDenoise(y, sigma);
    cv::Mat dxx, dyy, dxy;
    cv::Sobel(g, dxx, CV_32F, 2, 0, 3, sigma * sigma, 0.0, cv::BORDER_REFLECT101);
    cv::Sobel(g, dyy, CV_32F, 0, 2, 3, sigma * sigma, 0.0, cv::BORDER_REFLECT101);
    cv::Sobel(g, dxy, CV_32F, 1, 1, 3, sigma * sigma, 0.0, cv::BORDER_REFLECT101);

    cv::Mat raw(y.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, y.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_dxx = dxx.ptr<float>(row);
            const float* p_dyy = dyy.ptr<float>(row);
            const float* p_dxy = dxy.ptr<float>(row);
            float* p_raw = raw.ptr<float>(row);
            for (int col = 0; col < y.cols; ++col) {
                float xx = p_dxx[col];
                float yy = p_dyy[col];
                float xy = p_dxy[col];
                float tr = xx + yy;
                float diff = xx - yy;
                float disc = std::sqrt(std::max(diff * diff + 4.0f * xy * xy, 0.0f));
                float l1 = 0.5f * (tr - disc);
                float l2 = 0.5f * (tr + disc);
                float a1 = std::abs(l1);
                float a2 = std::abs(l2);
                float small = std::min(a1, a2);
                float large = std::max(a1, a2);
                float anis = (large - small) / (large + small + 1e-4f);
                p_raw[col] = large * anis;
            }
        }
    });
    float lo = fastPercentileMat(raw, 48.0f);
    float hi = fastPercentileMat(raw, 96.0f);
    float denom = std::max(lo + 1e-4f, hi) - lo + 1e-6f;

    cv::Mat out(y.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, y.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_raw = raw.ptr<float>(row);
            float* p_out = out.ptr<float>(row);
            for (int col = 0; col < y.cols; ++col) {
                p_out[col] = clampf((p_raw[col] - lo) / denom, 0.0f, 1.0f);
            }
        }
    });
    return out;
}

cv::Mat microstructureScore(const cv::Mat& y, const cv::Mat& g07, cv::Mat& mid_out) {
    cv::Mat r1 = hessianLineResponse(y, 0.85f);
    cv::Mat r2 = hessianLineResponse(y, 1.45f);
    cv::Mat r3 = hessianLineResponse(y, 2.35f);

    cv::Mat g22 = gaussDenoise(y, 2.20);
    mid_out = g07 - g22;
    cv::Mat mid_abs = cv::abs(mid_out);

    float mlo = fastPercentileMat(mid_abs, 38.0f);
    float mhi = fastPercentileMat(mid_abs, 91.0f);
    float act_hi_safe = std::max(mlo + 0.15f, mhi);

    cv::Mat raw_micro(y.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, y.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_r1 = r1.ptr<float>(row);
            const float* p_r2 = r2.ptr<float>(row);
            const float* p_r3 = r3.ptr<float>(row);
            const float* p_mabs = mid_abs.ptr<float>(row);
            float* p_micro = raw_micro.ptr<float>(row);
            for (int col = 0; col < y.cols; ++col) {
                float p12 = std::sqrt(clampf(p_r1[col] * p_r2[col], 0.0f, 1.0f));
                float p23 = std::sqrt(clampf(p_r2[col] * p_r3[col], 0.0f, 1.0f));
                float m = std::max(p12, p23);
                float activity = linearSmoothstep(p_mabs[col], mlo, act_hi_safe);
                p_micro[col] = m * (0.28f + 0.72f * activity);
            }
        }
    });
    cv::Mat micro = gaussDenoise(raw_micro, 0.65);
    cv::min(micro, 1.0, micro);
    cv::max(micro, 0.0, micro);
    return micro;
}

cv::Mat strongBaseDenoise(const cv::Mat& y8, float sigma, Backend backend) {
    float h_nlm = clampf(5.8f + 2.0f * sigma, kNlmHMin, kNlmHMax);
    cv::Mat nlm8;
    const bool use_gpu = (backend == Backend::GPUOpenCL && cv::ocl::useOpenCL() && y8.total() >= 500000);
    if (use_gpu) {
        cv::UMat u_y = y8.getUMat(cv::ACCESS_READ);
        cv::UMat u_nlm;
        cv::fastNlMeansDenoising(u_y, u_nlm, h_nlm, 7, 17);
        u_nlm.copyTo(nlm8);
    } else {
        cv::fastNlMeansDenoising(y8, nlm8, h_nlm, 7, 17);
    }
    cv::Mat med8;
    cv::medianBlur(y8, med8, 3);

    cv::Mat base(y8.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, y8.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const uint8_t* p_nlm = nlm8.ptr<uint8_t>(row);
            const uint8_t* p_med = med8.ptr<uint8_t>(row);
            float* p_base = base.ptr<float>(row);
            for (int col = 0; col < y8.cols; ++col) {
                p_base[col] = 0.72f * static_cast<float>(p_nlm[col]) + 0.28f * static_cast<float>(p_med[col]);
            }
        }
    });
    return base;
}

cv::Mat flatToneCleanup(const cv::Mat& y, const cv::Mat& protect, const cv::Mat& mag_ref) {
    float lo = fastPercentileMat(mag_ref, 32.0f);
    float hi = fastPercentileMat(mag_ref, 73.0f);
    float lo_safe = std::max(0.5f, lo);
    float hi_safe = std::max(lo + 0.5f, hi);

    cv::Mat smooth = gaussDenoise(y, 1.65);
    cv::Mat out(y.size(), CV_32F);

    cv::parallel_for_(cv::Range(0, y.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_y = y.ptr<float>(row);
            const float* p_sm = smooth.ptr<float>(row);
            const float* p_mag = mag_ref.ptr<float>(row);
            const float* p_prot = protect.ptr<float>(row);
            float* p_out = out.ptr<float>(row);
            for (int col = 0; col < y.cols; ++col) {
                float flat_grad = 1.0f - linearSmoothstep(p_mag[col], lo_safe, hi_safe);
                float unprot = 1.0f - p_prot[col];
                float flat = clampf(std::pow(std::max(0.0f, unprot), 1.70f) * flat_grad, 0.0f, 1.0f);
                float residual = std::abs(p_y[col] - p_sm[col]);
                float residual_gate = 1.0f - linearSmoothstep(residual, 2.2f, 5.5f);
                float w = 0.34f * flat * residual_gate;
                p_out[col] = p_y[col] * (1.0f - w) + p_sm[col] * w;
            }
        }
    });
    return out;
}

cv::Mat shockSharpen(const cv::Mat& y, const cv::Mat& gate, const cv::Mat& mag_ref, const cv::Mat& micro_gate) {
    float lo = fastPercentileMat(mag_ref, 58.0f);
    float hi = fastPercentileMat(mag_ref, 94.0f);
    float lo_safe = std::max(1.0f, lo);
    float hi_safe = std::max(lo + 1.0f, hi);

    cv::Mat g_map(y.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, y.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_gate = gate.ptr<float>(row);
            const float* p_mag = mag_ref.ptr<float>(row);
            const float* p_micro = micro_gate.ptr<float>(row);
            float* p_g = g_map.ptr<float>(row);
            for (int col = 0; col < y.cols; ++col) {
                float edge_gate = linearSmoothstep(p_mag[col], lo_safe, hi_safe);
                float g = clampf(p_gate[col] * edge_gate, 0.0f, 1.0f);
                g = std::max(g, clampf(0.48f * p_micro[col], 0.0f, 0.48f));
                p_g[col] = g;
            }
        }
    });

    cv::Mat out = y.clone();
    for (int iter = 0; iter < kShockIters; ++iter) {
        cv::Mat sm = gaussDenoise(out, 0.65);
        cv::Mat gx, gy, grad, lap;
        cv::Sobel(sm, gx, CV_32F, 1, 0, 3, 1.0, 0.0, cv::BORDER_REFLECT101);
        cv::Sobel(sm, gy, CV_32F, 0, 1, 3, 1.0, 0.0, cv::BORDER_REFLECT101);
        cv::magnitude(gx, gy, grad);
        cv::Laplacian(sm, lap, CV_32F, 3, 1.0, 0.0, cv::BORDER_REFLECT101);

        cv::parallel_for_(cv::Range(0, out.rows), [&](const cv::Range& r) {
            for (int row = r.start; row < r.end; ++row) {
                float* p_out = out.ptr<float>(row);
                const float* p_g = g_map.ptr<float>(row);
                const float* p_grad = grad.ptr<float>(row);
                const float* p_lap = lap.ptr<float>(row);
                for (int col = 0; col < out.cols; ++col) {
                    float l = p_lap[col];
                    float sgn = (l > 0.0f) ? 1.0f : ((l < 0.0f) ? -1.0f : 0.0f);
                    float step = -kShockDt * sgn * p_grad[col];
                    step = clampf(step, -kShockMaxStep, kShockMaxStep);
                    const float updated = p_out[col] + p_g[col] * step;
                    // Python clips only after all shock iterations. Clipping only on the
                    // final iteration is equivalent and avoids an extra full-image pass.
                    p_out[col] = (iter + 1 == kShockIters)
                        ? clampf(updated, 0.0f, 255.0f)
                        : updated;
                }
            }
        });
    }
    return out;
}

std::vector<cv::Mat> createLineKernels(int length) {
    // Python LINE_ANGLES = tuple(range(0, 180, 22)) -> includes 176 degrees.
    static const std::array<int, 9> angles = {0, 22, 44, 66, 88, 110, 132, 154, 176};
    std::vector<cv::Mat> kernels;
    kernels.reserve(angles.size());
    for (int deg : angles) {
        int size = (length % 2 == 1) ? length : length + 1;
        cv::Mat k = cv::Mat::zeros(size, size, CV_8U);
        int c = size / 2;
        float th = static_cast<float>(deg) * kPi / 180.0f;
        float dx = std::cos(th) * (length - 1) * 0.5f;
        float dy = std::sin(th) * (length - 1) * 0.5f;
        cv::Point p1(static_cast<int>(std::lround(c - dx)), static_cast<int>(std::lround(c - dy)));
        cv::Point p2(static_cast<int>(std::lround(c + dx)), static_cast<int>(std::lround(c + dy)));
        cv::line(k, p1, p2, cv::Scalar(1), 1);
        kernels.push_back(k);
    }
    return kernels;
}

cv::Mat signedLineOpenStrengthFull(const cv::Mat& band, const std::vector<cv::Mat>& kernels) {
    // Positive and negative polarity are independent.  Reuse the same working
    // planes instead of keeping both polarities resident at once; this preserves
    // the exact max-over-kernels result and halves the tile working set again.
    cv::Mat work(band.size(), CV_32F);
    cv::Mat best = cv::Mat::zeros(band.size(), CV_32F);
    cv::Mat tmp;

    auto fillPolarity = [&](bool negative) {
        for (int y = 0; y < band.rows; ++y) {
            const float* bp = band.ptr<float>(y);
            float* wp = work.ptr<float>(y);
            if (!negative) {
                for (int x = 0; x < band.cols; ++x) wp[x] = std::max(bp[x], 0.0f);
            } else {
                for (int x = 0; x < band.cols; ++x) wp[x] = std::max(-bp[x], 0.0f);
            }
        }
    };

    fillPolarity(false);
    for (const cv::Mat& kernel : kernels) {
        cv::morphologyEx(work, tmp, cv::MORPH_OPEN, kernel, cv::Point(-1, -1), 1, cv::BORDER_REFLECT101);
        cv::max(best, tmp, best);
    }
    cv::Mat out = best.clone();

    fillPolarity(true);
    best.setTo(0.0f);
    for (const cv::Mat& kernel : kernels) {
        cv::morphologyEx(work, tmp, cv::MORPH_OPEN, kernel, cv::Point(-1, -1), 1, cv::BORDER_REFLECT101);
        cv::max(best, tmp, best);
    }
    cv::add(out, best, out);
    return out;
}

cv::Mat signedLineOpenStrength(const cv::Mat& band, const std::vector<cv::Mat>& kernels) {
    // Exact R10.8 PERF-FINAL2 memory-bounded contract.  Opening is erosion +
    // dilation, so a halo of (kernel_size - 1) fully covers every dependency of
    // an interior output pixel.  Each tile therefore matches whole-frame
    // morphology while avoiding 18 simultaneous full-resolution result planes.
    if (band.rows <= kLineOpenTile && band.cols <= kLineOpenTile)
        return signedLineOpenStrengthFull(band, kernels);

    int halo = 0;
    for (const cv::Mat& k : kernels)
        halo = std::max(halo, std::max(k.rows, k.cols) - 1);

    const int tiles_y = (band.rows + kLineOpenTile - 1) / kLineOpenTile;
    const int tiles_x = (band.cols + kLineOpenTile - 1) / kLineOpenTile;
    const int tile_count = tiles_y * tiles_x;
    cv::Mat out(band.size(), CV_32F);

    // Tiles write disjoint output ROIs.  Parallelizing across tiles gives much
    // better cache locality than retaining one full-size result per direction;
    // temporary memory is bounded by O(active_threads * tile_area), not O(18*N).
    cv::parallel_for_(cv::Range(0, tile_count), [&](const cv::Range& tr) {
        for (int ti = tr.start; ti < tr.end; ++ti) {
            const int ty = ti / tiles_x;
            const int tx = ti - ty * tiles_x;
            const int y0 = ty * kLineOpenTile;
            const int x0 = tx * kLineOpenTile;
            const int y1 = std::min(y0 + kLineOpenTile, band.rows);
            const int x1 = std::min(x0 + kLineOpenTile, band.cols);
            const int ey0 = std::max(0, y0 - halo);
            const int ex0 = std::max(0, x0 - halo);
            const int ey1 = std::min(band.rows, y1 + halo);
            const int ex1 = std::min(band.cols, x1 + halo);

            const cv::Rect expanded_roi(ex0, ey0, ex1 - ex0, ey1 - ey0);
            // signedLineOpenStrengthFull copies the selected polarity into its
            // own contiguous work plane before morphology, so this ROI itself
            // does not need to be cloned.
            const cv::Mat sub = band(expanded_roi);
            cv::Mat sub_out = signedLineOpenStrengthFull(sub, kernels);

            const cv::Rect inner_roi(x0 - ex0, y0 - ey0, x1 - x0, y1 - y0);
            sub_out(inner_roi).copyTo(out(cv::Rect(x0, y0, x1 - x0, y1 - y0)));
        }
    });
    return out;
}

cv::Mat lineRestoreConfidence(const cv::Mat& band, const cv::Mat& line_strength, float q_lo, float q_hi) {
    float lo = fastPercentileMat(line_strength, q_lo);
    float hi = fastPercentileMat(line_strength, q_hi);
    float act_lo = std::max(0.12f, lo);
    float act_hi = std::max(lo + 0.45f, hi);

    cv::Mat conf(band.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, band.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_band = band.ptr<float>(row);
            const float* p_ls = line_strength.ptr<float>(row);
            float* p_conf = conf.ptr<float>(row);
            for (int col = 0; col < band.cols; ++col) {
                float ls = p_ls[col];
                float amp = std::abs(p_band[col]);
                float ratio = ls / (amp + 0.50f);
                float act = linearSmoothstep(ls, act_lo, act_hi);
                float c = std::pow(clampf(ratio, 0.0f, 1.0f), 0.70f) * (0.25f + 0.75f * act);
                p_conf[col] = clampf(c, 0.0f, 1.0f);
            }
        }
    });
    cv::Mat smoothed = gaussDenoise(conf, 0.60);
    cv::min(smoothed, 1.0, smoothed);
    cv::max(smoothed, 0.0, smoothed);
    return smoothed;
}

cv::Mat restoreContinuousMissingStructure(
    const cv::Mat& original_y,
    const cv::Mat& denoised_y,
    const cv::Mat& original_g2,
    float& fine_conf_mean,
    float& broad_conf_mean,
    float& line_restore_mae
) {
    static const std::vector<cv::Mat> s_fine_kernels = createLineKernels(kLineFineLength);
    static const std::vector<cv::Mat> s_broad_kernels = createLineKernels(kLineBroadLength);

    cv::Mat of = gaussDenoise(original_y, 0.75) - original_g2;
    cv::Mat df = gaussDenoise(denoised_y, 0.75) - gaussDenoise(denoised_y, 2.00);

    cv::Mat ob = gaussDenoise(original_y, 1.80) - gaussDenoise(original_y, 5.00);
    cv::Mat db = gaussDenoise(denoised_y, 1.80) - gaussDenoise(denoised_y, 5.00);

    cv::Mat fine_line = signedLineOpenStrength(of, s_fine_kernels);
    cv::Mat broad_line = signedLineOpenStrength(ob, s_broad_kernels);

    cv::Mat fine_conf = lineRestoreConfidence(of, fine_line, 20.0f, 85.0f);
    cv::Mat broad_conf = lineRestoreConfidence(ob, broad_line, 15.0f, 80.0f);

    fine_conf_mean = static_cast<float>(cv::mean(fine_conf)[0]);
    broad_conf_mean = static_cast<float>(cv::mean(broad_conf)[0]);

    cv::Mat restored(denoised_y.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, original_y.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_dy = denoised_y.ptr<float>(row);
            const float* p_fc = fine_conf.ptr<float>(row);
            const float* p_bc = broad_conf.ptr<float>(row);
            const float* p_of = of.ptr<float>(row);
            const float* p_df = df.ptr<float>(row);
            const float* p_ob = ob.ptr<float>(row);
            const float* p_db = db.ptr<float>(row);
            float* p_rest = restored.ptr<float>(row);
            for (int col = 0; col < original_y.cols; ++col) {
                float missing_fine = clampf(p_of[col] - p_df[col], -4.0f, 4.0f);
                float missing_broad = clampf(p_ob[col] - p_db[col], -6.0f, 6.0f);
                p_rest[col] = p_dy[col] + kLineFineStrength * p_fc[col] * missing_fine + kLineBroadStrength * p_bc[col] * missing_broad;
            }
        }
    });

    cv::Mat dog = gaussDenoise(restored, 0.70) - gaussDenoise(restored, 1.60);
    double mae_acc = 0.0;
    for (int row = 0; row < original_y.rows; ++row) {
        const float* p_dy = denoised_y.ptr<float>(row);
        const float* p_fc = fine_conf.ptr<float>(row);
        const float* p_bc = broad_conf.ptr<float>(row);
        const float* p_dog = dog.ptr<float>(row);
        float* p_rest = restored.ptr<float>(row);
        for (int col = 0; col < original_y.cols; ++col) {
            float sharp_gate = std::max(p_fc[col], p_bc[col]);
            float val = p_rest[col] + kLineSharpAmount * sharp_gate * clampf(p_dog[col], -2.0f, 2.0f);
            val = clampf(val, 0.0f, 255.0f);
            p_rest[col] = val;
            mae_acc += std::abs(val - p_dy[col]);
        }
    }
    line_restore_mae = static_cast<float>(mae_acc / std::max<size_t>(1, original_y.total()));
    return restored;
}

cv::Mat coarseShapeLock(const cv::Mat& original_y, const cv::Mat& processed_y, const cv::Mat& original_blur, float sigma = kCoarseShapeSigma) {
    cv::Mat proc_blur = gaussDenoise(processed_y, sigma);
    cv::Mat out(original_y.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, original_y.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_ob = original_blur.ptr<float>(row);
            const float* p_py = processed_y.ptr<float>(row);
            const float* p_pb = proc_blur.ptr<float>(row);
            float* p_out = out.ptr<float>(row);
            for (int col = 0; col < original_y.cols; ++col) {
                p_out[col] = clampf(p_ob[col] + (p_py[col] - p_pb[col]), 0.0f, 255.0f);
            }
        }
    });
    return out;
}

float estimateChromaNoiseP90(const cv::Mat& cr8, const cv::Mat& cb8, const cv::Mat& y_g2) {
    cv::Mat gx, gy, mag;
    cv::Sobel(y_g2, gx, CV_32F, 1, 0, 3, 1.0, 0.0, cv::BORDER_REFLECT101);
    cv::Sobel(y_g2, gy, CV_32F, 0, 1, 3, 1.0, 0.0, cv::BORDER_REFLECT101);
    cv::magnitude(gx, gy, mag);

    const float p35 = fastPercentileMat(mag, 35.0f);

    cv::Mat cr, cb;
    cr8.convertTo(cr, CV_32F);
    cb8.convertTo(cb, CV_32F);
    cv::Mat rcr = cr - gaussDenoise(cr, 2.0);
    cv::Mat rcb = cb - gaussDenoise(cb, 2.0);

    size_t flat_count = 0;
    for (int r = 0; r < mag.rows; ++r) {
        const float* pm = mag.ptr<float>(r);
        for (int c = 0; c < mag.cols; ++c) flat_count += (pm[c] <= p35);
    }
    const bool use_flat = flat_count >= 2000;
    const size_t selected_count = use_flat ? flat_count : cr8.total();
    if (selected_count == 0) return 0.0f;

    // Python first forms rad[flat], then fast_percentile treats that result as 1-D.
    // Count first so we can take exactly vals[::step] directly during the second scan,
    // never allocating the full selected vector on large images.
    constexpr size_t kMaxSamples = 262144;
    const size_t step = std::max<size_t>(1, static_cast<size_t>(std::ceil(static_cast<double>(selected_count) / static_cast<double>(kMaxSamples))));
    std::vector<float> sample;
    sample.reserve((selected_count + step - 1) / step);
    size_t ordinal = 0;
    for (int r = 0; r < cr8.rows; ++r) {
        const float* pm = mag.ptr<float>(r);
        const float* prcr = rcr.ptr<float>(r);
        const float* prcb = rcb.ptr<float>(r);
        for (int c = 0; c < cr8.cols; ++c) {
            if (use_flat && pm[c] > p35) continue;
            if ((ordinal % step) == 0) sample.push_back(std::sqrt(prcr[c] * prcr[c] + prcb[c] * prcb[c]));
            ++ordinal;
        }
    }
    return sample.empty() ? 0.0f : percentileVector(std::move(sample), 90.0);
}

void safeChromaDeblock(
    const cv::Mat& cr8,
    const cv::Mat& cb8,
    const cv::Mat& protect,
    const cv::Mat& mag_ref,
    cv::Mat& cr_out8,
    cv::Mat& cb_out8,
    float& cr_change,
    float& cb_change
) {
    cv::Mat cr, cb;
    cr8.convertTo(cr, CV_32F);
    cb8.convertTo(cb, CV_32F);

    float glo = fastPercentileMat(mag_ref, 38.0f);
    float ghi = fastPercentileMat(mag_ref, 82.0f);
    float luma_lo = std::max(0.6f, glo);
    float luma_hi = std::max(glo + 0.6f, ghi);

    cv::Mat crx, cry, cbx, cby;
    cv::Sobel(cr, crx, CV_32F, 1, 0, 3, 1.0, 0.0, cv::BORDER_REFLECT101);
    cv::Sobel(cr, cry, CV_32F, 0, 1, 3, 1.0, 0.0, cv::BORDER_REFLECT101);
    cv::Sobel(cb, cbx, CV_32F, 1, 0, 3, 1.0, 0.0, cv::BORDER_REFLECT101);
    cv::Sobel(cb, cby, CV_32F, 0, 1, 3, 1.0, 0.0, cv::BORDER_REFLECT101);

    cv::Mat cmag(cr.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, cr.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* px_cr = crx.ptr<float>(row);
            const float* py_cr = cry.ptr<float>(row);
            const float* px_cb = cbx.ptr<float>(row);
            const float* py_cb = cby.ptr<float>(row);
            float* p_cmag = cmag.ptr<float>(row);
            for (int col = 0; col < cr.cols; ++col) {
                float rx = px_cr[col], ry = py_cr[col];
                float bx = px_cb[col], by = py_cb[col];
                p_cmag[col] = std::sqrt(rx * rx + ry * ry + bx * bx + by * by);
            }
        }
    });

    float clo = fastPercentileMat(cmag, 52.0f);
    float chi = fastPercentileMat(cmag, 91.0f);
    float chroma_hi = std::max(clo + 0.2f, chi);

    cv::Mat mask(cr.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, cr.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_mag = mag_ref.ptr<float>(row);
            const float* p_cmag = cmag.ptr<float>(row);
            const float* p_prot = protect.ptr<float>(row);
            float* p_mask = mask.ptr<float>(row);
            for (int col = 0; col < cr.cols; ++col) {
                float flat_luma = 1.0f - linearSmoothstep(p_mag[col], luma_lo, luma_hi);
                float flat_chroma = 1.0f - 0.85f * linearSmoothstep(p_cmag[col], clo, chroma_hi);
                float unprot = 1.0f - p_prot[col];
                p_mask[col] = clampf(std::pow(std::max(0.0f, unprot), 1.35f) * flat_luma * flat_chroma, 0.0f, 1.0f);
            }
        }
    });

    cv::Mat cr_cand8, cb_cand8;
    cv::bilateralFilter(cr8, cr_cand8, 0, 5.5, 6.5, cv::BORDER_REFLECT101);
    cv::bilateralFilter(cb8, cb_cand8, 0, 5.5, 6.5, cv::BORDER_REFLECT101);

    cv::Mat cr_cand, cb_cand;
    cr_cand8.convertTo(cr_cand, CV_32F);
    cb_cand8.convertTo(cb_cand, CV_32F);

    cv::Mat dcr = cr_cand - cr;
    cv::Mat dcb = cb_cand - cb;
    cv::Mat dcr_safe = dcr - gaussDenoise(dcr, 18.0);
    cv::Mat dcb_safe = dcb - gaussDenoise(dcb, 18.0);

    double cr_change_sum = 0.0, cb_change_sum = 0.0;
    cv::Mat cr_out(cr.size(), CV_32F);
    cv::Mat cb_out(cb.size(), CV_32F);

    for (int row = 0; row < cr.rows; ++row) {
        const float* p_cr = cr.ptr<float>(row);
        const float* p_cb = cb.ptr<float>(row);
        const float* p_mask = mask.ptr<float>(row);
        const float* p_dcr = dcr_safe.ptr<float>(row);
        const float* p_dcb = dcb_safe.ptr<float>(row);
        float* p_cro = cr_out.ptr<float>(row);
        float* p_cbo = cb_out.ptr<float>(row);
        for (int col = 0; col < cr.cols; ++col) {
            float str = 0.78f * p_mask[col];
            float eff_dcr = str * p_dcr[col];
            float eff_dcb = str * p_dcb[col];
            p_cro[col] = p_cr[col] + eff_dcr;
            p_cbo[col] = p_cb[col] + eff_dcb;
            cr_change_sum += std::abs(eff_dcr);
            cb_change_sum += std::abs(eff_dcb);
        }
    }
    const double total_pixels = static_cast<double>(cr.total());
    cr_change = static_cast<float>(cr_change_sum / std::max(1.0, total_pixels));
    cb_change = static_cast<float>(cb_change_sum / std::max(1.0, total_pixels));

    float cr_mean_orig = static_cast<float>(cv::mean(cr)[0]);
    float cr_mean_out = static_cast<float>(cv::mean(cr_out)[0]);
    float cb_mean_orig = static_cast<float>(cv::mean(cb)[0]);
    float cb_mean_out = static_cast<float>(cv::mean(cb_out)[0]);
    cv::add(cr_out, cv::Scalar(cr_mean_orig - cr_mean_out), cr_out);
    cv::add(cb_out, cv::Scalar(cb_mean_orig - cb_mean_out), cb_out);

    cr_out8.create(cr.size(), CV_8U);
    cb_out8.create(cb.size(), CV_8U);
    cv::parallel_for_(cv::Range(0, cr.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_cro = cr_out.ptr<float>(row);
            const float* p_cbo = cb_out.ptr<float>(row);
            uint8_t* p_cro8 = cr_out8.ptr<uint8_t>(row);
            uint8_t* p_cbo8 = cb_out8.ptr<uint8_t>(row);
            for (int col = 0; col < cr.cols; ++col) {
                // np.clip(...).astype(np.uint8): truncation toward zero after clipping.
                p_cro8[col] = static_cast<uint8_t>(clampf(p_cro[col], 0.0f, 255.0f));
                p_cbo8[col] = static_cast<uint8_t>(clampf(p_cbo[col], 0.0f, 255.0f));
            }
        }
    });
}

void guidedChromaHeavy(
    const cv::Mat& cr8,
    const cv::Mat& cb8,
    const cv::Mat& final_y,
    cv::Mat& cr_out8,
    cv::Mat& cb_out8
) {
    cv::Mat guide01;
    final_y.convertTo(guide01, CV_32F, 1.0 / 255.0);
    guide01 = gaussDenoise(guide01, 0.60);

    const int radius = kGuidedChromaRadius;
    const float eps = kGuidedChromaEps;
    const cv::Size k(2 * radius + 1, 2 * radius + 1);

    cv::Mat mean_I, corr_I, var_I;
    cv::boxFilter(guide01, mean_I, CV_32F, k, cv::Point(-1, -1), true, cv::BORDER_REFLECT101);
    cv::Mat guide_sq;
    cv::multiply(guide01, guide01, guide_sq);
    cv::boxFilter(guide_sq, corr_I, CV_32F, k, cv::Point(-1, -1), true, cv::BORDER_REFLECT101);
    cv::subtract(corr_I, mean_I.mul(mean_I), var_I);

    auto filterChannel = [&](const cv::Mat& src8) -> cv::Mat {
        cv::Mat p;
        src8.convertTo(p, CV_32F);
        cv::Mat mean_p, corr_Ip, cov_Ip;
        cv::boxFilter(p, mean_p, CV_32F, k, cv::Point(-1, -1), true, cv::BORDER_REFLECT101);
        cv::Mat ip;
        cv::multiply(guide01, p, ip);
        cv::boxFilter(ip, corr_Ip, CV_32F, k, cv::Point(-1, -1), true, cv::BORDER_REFLECT101);
        cv::subtract(corr_Ip, mean_I.mul(mean_p), cov_Ip);

        cv::Mat a, b, mean_a, mean_b;
        cv::divide(cov_Ip, var_I + eps, a);
        cv::subtract(mean_p, a.mul(mean_I), b);
        cv::boxFilter(a, mean_a, CV_32F, k, cv::Point(-1, -1), true, cv::BORDER_REFLECT101);
        cv::boxFilter(b, mean_b, CV_32F, k, cv::Point(-1, -1), true, cv::BORDER_REFLECT101);

        cv::Mat q;
        cv::add(mean_a.mul(guide01), mean_b, q);

        float orig_mean = static_cast<float>(cv::mean(p)[0]);
        float q_mean = static_cast<float>(cv::mean(q)[0]);
        cv::add(q, cv::Scalar(orig_mean - q_mean), q);
        return q;
    };

    cv::Mat cr_filt = filterChannel(cr8);
    cv::Mat cb_filt = filterChannel(cb8);

    cr_out8.create(cr8.size(), CV_8U);
    cb_out8.create(cb8.size(), CV_8U);
    cv::parallel_for_(cv::Range(0, cr8.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_cr = cr_filt.ptr<float>(row);
            const float* p_cb = cb_filt.ptr<float>(row);
            uint8_t* p_cro = cr_out8.ptr<uint8_t>(row);
            uint8_t* p_cbo = cb_out8.ptr<uint8_t>(row);
            for (int col = 0; col < cr8.cols; ++col) {
                // np.rint uses round-to-nearest-even.
                p_cro[col] = static_cast<uint8_t>(clampf(static_cast<float>(std::nearbyint(p_cr[col])), 0.0f, 255.0f));
                p_cbo[col] = static_cast<uint8_t>(clampf(static_cast<float>(std::nearbyint(p_cb[col])), 0.0f, 255.0f));
            }
        }
    });
}


// -----------------------------------------------------------------------------
// Python V13 final chroma-only post stage.
// Exact product contract:
//   float RGB [0,1] -> rint uint8 RGB -> RGB2YCrCb -> diagnose -> Cr/Cb only
//   -> merge ORIGINAL Y unchanged -> YCrCb2RGB uint8.
// No luma denoise, texture, sharpen, clarity, dehaze, or local contrast.
// -----------------------------------------------------------------------------
struct ChromaOnlyMeta {
    bool active = false;
    float strength = 0.0f;
    float chroma_noise_p90 = 0.0f;
    float guide_luma_noise_p90 = 0.0f;
    float guide_dark_fraction = 0.0f;
    bool y_plane_preserved = true;
};

inline float chromaSmooth01(float x, float a, float b) {
    const float t = clampf((x - a) / (b - a + 1e-9f), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

inline float chromaSmoothArrayValue(float x, float a, float b) {
    const float t = clampf((x - a) / (b - a + 1e-6f), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

float percentileMatExact(const cv::Mat& src, double p) {
    CV_Assert(src.type() == CV_32F && src.channels() == 1);
    std::vector<float> vals;
    vals.reserve(src.total());
    for (int y = 0; y < src.rows; ++y) {
        const float* row = src.ptr<float>(y);
        vals.insert(vals.end(), row, row + src.cols);
    }
    return percentileVector(std::move(vals), p);
}

cv::Mat rgbFloatToRgb8Rint(const cv::Mat& rgb) {
    CV_Assert(rgb.type() == CV_32FC3);
    cv::Mat out(rgb.size(), CV_8UC3);
    cv::parallel_for_(cv::Range(0, rgb.rows), [&](const cv::Range& r) {
        for (int y = r.start; y < r.end; ++y) {
            const cv::Vec3f* srow = rgb.ptr<cv::Vec3f>(y);
            cv::Vec3b* drow = out.ptr<cv::Vec3b>(y);
            for (int x = 0; x < rgb.cols; ++x) {
                for (int c = 0; c < 3; ++c) {
                    const float q = clampf(srow[x][c], 0.0f, 1.0f) * 255.0f;
                    drow[x][c] = static_cast<unsigned char>(clampf(static_cast<float>(std::nearbyint(q)), 0.0f, 255.0f));
                }
            }
        }
    });
    return out;
}

ChromaOnlyMeta diagnoseChromaOnly(const cv::Mat& y8, const cv::Mat& cr8, const cv::Mat& cb8) {
    CV_Assert(y8.type() == CV_8U && cr8.type() == CV_8U && cb8.type() == CV_8U);
    const float mp = static_cast<float>(y8.total()) / 1.0e6f;
    const double scale = mp <= 5.0f ? 0.5 : (mp <= 12.0f ? (1.0 / 3.0) : 0.25);

    cv::Mat yr, crr, cbr;
    cv::resize(y8, yr, cv::Size(), scale, scale, cv::INTER_AREA);
    cv::resize(cr8, crr, cv::Size(), scale, scale, cv::INTER_AREA);
    cv::resize(cb8, cbr, cv::Size(), scale, scale, cv::INTER_AREA);
    cv::Mat y, cr, cb;
    yr.convertTo(y, CV_32F); crr.convertTo(cr, CV_32F); cbr.convertTo(cb, CV_32F);

    cv::Mat g1, gx, gy, mag;
    cv::GaussianBlur(y, g1, cv::Size(), 1.0, 1.0, cv::BORDER_REFLECT101);
    cv::Sobel(g1, gx, CV_32F, 1, 0, 3, 1.0, 0.0, cv::BORDER_REFLECT101);
    cv::Sobel(g1, gy, CV_32F, 0, 1, 3, 1.0, 0.0, cv::BORDER_REFLECT101);
    cv::magnitude(gx, gy, mag);
    const float flat_thr = percentileMatExact(mag, 42.0);

    cv::Mat y08, hp;
    cv::GaussianBlur(y, y08, cv::Size(), 0.8, 0.8, cv::BORDER_REFLECT101);
    cv::absdiff(y, y08, hp);
    std::vector<float> hvals;
    hvals.reserve(hp.total());
    for (int yy = 0; yy < hp.rows; ++yy) {
        const float* mrow = mag.ptr<float>(yy);
        const float* hrow = hp.ptr<float>(yy);
        for (int x = 0; x < hp.cols; ++x) if (mrow[x] <= flat_thr) hvals.push_back(hrow[x]);
    }
    if (hvals.size() < 1000) {
        hvals.clear(); hvals.reserve(hp.total());
        for (int yy = 0; yy < hp.rows; ++yy) {
            const float* hrow = hp.ptr<float>(yy);
            hvals.insert(hvals.end(), hrow, hrow + hp.cols);
        }
    }
    const float luma_mad = 1.4826f * percentileVector(hvals, 50.0) / static_cast<float>(scale);
    const float luma_p90 = percentileVector(std::move(hvals), 90.0) / static_cast<float>(scale);

    cv::Mat cr12, cb12;
    cv::GaussianBlur(cr, cr12, cv::Size(), 1.2, 1.2, cv::BORDER_REFLECT101);
    cv::GaussianBlur(cb, cb12, cv::Size(), 1.2, 1.2, cv::BORDER_REFLECT101);
    cv::Mat rcr = cr - cr12, rcb = cb - cb12, rad;
    cv::magnitude(rcr, rcb, rad);
    std::vector<float> cvals;
    cvals.reserve(rad.total());
    for (int yy = 0; yy < rad.rows; ++yy) {
        const float* mrow = mag.ptr<float>(yy);
        const float* crow = rad.ptr<float>(yy);
        for (int x = 0; x < rad.cols; ++x) if (mrow[x] <= flat_thr) cvals.push_back(crow[x]);
    }
    if (cvals.size() < 1000) {
        cvals.clear(); cvals.reserve(rad.total());
        for (int yy = 0; yy < rad.rows; ++yy) {
            const float* crow = rad.ptr<float>(yy);
            cvals.insert(cvals.end(), crow, crow + rad.cols);
        }
    }
    const float chroma_p90 = percentileVector(std::move(cvals), 90.0) / static_cast<float>(scale);

    cv::Mat lap;
    cv::Laplacian(g1, lap, CV_32F, 3, 1.0, 0.0, cv::BORDER_DEFAULT);
    cv::Mat abs_lap = cv::abs(lap);
    const float sharpness = percentileMatExact(abs_lap, 85.0) / static_cast<float>(scale);
    uint64_t dark = 0;
    for (int yy = 0; yy < y.rows; ++yy) {
        const float* row = y.ptr<float>(yy);
        for (int x = 0; x < y.cols; ++x) dark += (row[x] < 96.0f);
    }
    const float dark_fraction = static_cast<float>(dark) / static_cast<float>(std::max<size_t>(1, y.total()));

    const float luma_score = 0.65f * luma_mad + 0.35f * (luma_p90 / 1.8f);
    float luma_strength = 0.92f * chromaSmooth01(luma_score, 0.75f, 2.70f);
    const float softness = chromaSmooth01(14.0f - sharpness, 0.0f, 10.0f);
    luma_strength *= 1.0f - 0.22f * softness;

    float chroma_strength = chromaSmooth01(chroma_p90, 3.0f, 8.5f);
    chroma_strength = std::max(chroma_strength,
        0.30f * luma_strength * chromaSmooth01(dark_fraction, 0.20f, 0.75f));

    ChromaOnlyMeta meta;
    meta.strength = clampf(chroma_strength, 0.0f, 1.0f);
    meta.chroma_noise_p90 = chroma_p90;
    meta.guide_luma_noise_p90 = luma_p90;
    meta.guide_dark_fraction = dark_fraction;
    meta.active = meta.strength >= 0.03f;
    return meta;
}

cv::Mat chromaOnlyStrongEdge(const cv::Mat& y8, [[maybe_unused]] float luma_noise_p90) {
    CV_Assert(y8.type() == CV_8U);
    const int h = y8.rows, w = y8.cols;
    const float mp = static_cast<float>(y8.total()) / 1.0e6f;
    const double scale = mp <= 2.8f ? 1.0 : (mp <= 6.0f ? 0.80 : (mp <= 14.0f ? 0.55 : 0.34));
    cv::Mat ys;
    if (scale < 1.0) cv::resize(y8, ys, cv::Size(), scale, scale, cv::INTER_AREA); else ys = y8;

    cv::Mat yf; ys.convertTo(yf, CV_32F);
    cv::Mat g11, gx, gy;
    cv::GaussianBlur(yf, g11, cv::Size(), 1.10, 1.10, cv::BORDER_REFLECT101);
    cv::Sobel(g11, gx, CV_32F, 1, 0, 3, 1.0, 0.0, cv::BORDER_REFLECT101);
    cv::Sobel(g11, gy, CV_32F, 0, 1, 3, 1.0, 0.0, cv::BORDER_REFLECT101);

    cv::Mat gx2, gy2, gxgy;
    cv::multiply(gx, gx, gx2); cv::multiply(gy, gy, gy2); cv::multiply(gx, gy, gxgy);
    cv::Mat jxx, jyy, jxy;
    cv::GaussianBlur(gx2, jxx, cv::Size(), 1.50, 1.50, cv::BORDER_REFLECT101);
    cv::GaussianBlur(gy2, jyy, cv::Size(), 1.50, 1.50, cv::BORDER_REFLECT101);
    cv::GaussianBlur(gxgy, jxy, cv::Size(), 1.50, 1.50, cv::BORDER_REFLECT101);
    cv::Mat mag; cv::magnitude(gx, gy, mag);
    const float elo = std::max(12.0f, percentileMatExact(mag, 70.0));
    const float ehi = std::max(35.0f, percentileMatExact(mag, 92.0));

    cv::Mat strong(yf.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, yf.rows), [&](const cv::Range& rr) {
        for (int y = rr.start; y < rr.end; ++y) {
            const float* xx = jxx.ptr<float>(y); const float* yy = jyy.ptr<float>(y); const float* xy = jxy.ptr<float>(y);
            const float* mm = mag.ptr<float>(y); float* oo = strong.ptr<float>(y);
            for (int x = 0; x < yf.cols; ++x) {
                const float dx = xx[x] - yy[x];
                const float coherence = std::sqrt(dx * dx + 4.0f * xy[x] * xy[x]) / (xx[x] + yy[x] + 1e-6f);
                const float cg = chromaSmoothArrayValue(coherence, 0.42f, 0.88f);
                const float eg = chromaSmoothArrayValue(mm[x], elo, ehi);
                oo[x] = clampf(eg * (0.35f + 0.65f * cg), 0.0f, 1.0f);
            }
        }
    });
    if (scale < 1.0) {
        cv::Mat full; cv::resize(strong, full, cv::Size(w, h), 0.0, 0.0, cv::INTER_LINEAR); return full;
    }
    return strong;
}

cv::Mat cleanChromaOnlyChannel(const cv::Mat& ch8, const cv::Mat& strong_edge, float strength) {
    CV_Assert(ch8.type() == CV_8U && strong_edge.type() == CV_32F && ch8.size() == strong_edge.size());
    const double sigma = 1.25 + 2.50 * static_cast<double>(strength);
    cv::Mat blur8;
    cv::GaussianBlur(ch8, blur8, cv::Size(), sigma, sigma, cv::BORDER_REFLECT101);
    const double amount = static_cast<double>(clampf(0.92f * strength, 0.0f, 0.96f));
    // Python cv2.addWeighted(uint8, ...) returns uint8 before .astype(float32).
    cv::Mat mixed8;
    cv::addWeighted(ch8, 1.0 - amount, blur8, amount, 0.0, mixed8);
    cv::Mat mixed, orig;
    mixed8.convertTo(mixed, CV_32F); ch8.convertTo(orig, CV_32F);
    cv::Mat out(ch8.size(), CV_8U);
    cv::parallel_for_(cv::Range(0, ch8.rows), [&](const cv::Range& rr) {
        for (int y = rr.start; y < rr.end; ++y) {
            const float* m = mixed.ptr<float>(y); const float* o = orig.ptr<float>(y); const float* e = strong_edge.ptr<float>(y);
            unsigned char* d = out.ptr<unsigned char>(y);
            for (int x = 0; x < ch8.cols; ++x) {
                const float preserve = 0.42f * e[x];
                const float v = m[x] * (1.0f - preserve) + o[x] * preserve;
                d[x] = static_cast<unsigned char>(clampf(static_cast<float>(std::nearbyint(v)), 0.0f, 255.0f));
            }
        }
    });
    return out;
}

cv::Mat applyChromaOnlyExact(const cv::Mat& rgb_float, ChromaOnlyMeta& meta) {
    cv::Mat rgb8 = rgbFloatToRgb8Rint(rgb_float);
    cv::Mat ycc;
    cv::cvtColor(rgb8, ycc, cv::COLOR_RGB2YCrCb);
    std::vector<cv::Mat> ch; cv::split(ycc, ch);
    cv::Mat y8 = ch[0], cr8 = ch[1], cb8 = ch[2];
    const cv::Mat y_original = y8.clone();
    meta = diagnoseChromaOnly(y8, cr8, cb8);
    if (meta.active) {
        const cv::Mat strong_edge = chromaOnlyStrongEdge(y8, meta.guide_luma_noise_p90);
        cr8 = cleanChromaOnlyChannel(cr8, strong_edge, meta.strength);
        cb8 = cleanChromaOnlyChannel(cb8, strong_edge, meta.strength);
    }
    cv::Mat merged, out_rgb8;
    meta.y_plane_preserved = (cv::countNonZero(y8 != y_original) == 0);
    if (!meta.y_plane_preserved) throw std::runtime_error("chroma-only contract violated: Y plane changed");
    cv::merge(std::vector<cv::Mat>{y8, cr8, cb8}, merged);
    cv::cvtColor(merged, out_rgb8, cv::COLOR_YCrCb2RGB);
    return out_rgb8;
}

} // namespace

static cv::Mat denoiseR10_8YCrCb(const cv::Mat& ycc, ProcessStats& stats, Backend backend) {
    if (ycc.empty()) return {};

    std::vector<cv::Mat> ch8;
    cv::split(ycc, ch8);
    cv::Mat y8 = ch8[0], cr8 = ch8[1], cb8 = ch8[2];

    cv::Mat y;
    y8.convertTo(y, CV_32F);

    cv::Mat gx, gy, mag;
    float sigma = estimateNoiseSigma(y, gx, gy, mag);
    stats.denoise_sigma = sigma;

    // Python structure_tensor() turns grad1.mag into mag0 + 1e-6 and returns that
    // same matrix to all downstream gates. Sigma estimation above still used mag0.
    cv::add(mag, cv::Scalar(1e-6f), mag);

    cv::Mat line, tangent;
    directionalLineScoreAndTangent(y, gx, gy, mag, std::max(3.0f, 2.2f * sigma), line, tangent);
    gx.release(); gy.release();

    cv::Mat y_g07 = gaussDenoise(y, 0.70);
    cv::Mat tex = textureGate(y, y_g07);

    cv::Mat micro_mid;
    cv::Mat micro = microstructureScore(y, y_g07, micro_mid);
    y_g07.release();

    cv::Mat base = strongBaseDenoise(y8, sigma, backend);

    cv::Mat out(y.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, y.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_base = base.ptr<float>(row);
            const float* p_tan = tangent.ptr<float>(row);
            const float* p_line = line.ptr<float>(row);
            const float* p_micro = micro.ptr<float>(row);
            const float* p_tex = tex.ptr<float>(row);
            const float* p_mid = micro_mid.ptr<float>(row);
            const float* p_y = y.ptr<float>(row);
            float* p_out = out.ptr<float>(row);
            for (int col = 0; col < y.cols; ++col) {
                float l = p_line[col];
                float m = p_micro[col];
                float t = p_tex[col];
                float dir_w = clampf(std::max(std::pow(l, 0.72f), 0.68f * std::pow(m, 0.82f)), 0.0f, 0.90f);
                float val = p_base[col] * (1.0f - dir_w) + p_tan[col] * dir_w;
                float tex_w = clampf(t * (1.0f - 0.58f * std::max(l, m)), 0.0f, 0.30f);
                val = val * (1.0f - tex_w) + p_y[col] * tex_w;
                float micro_restore = clampf(p_mid[col], -3.2f, 3.2f);
                val += 0.58f * m * micro_restore;
                p_out[col] = val;
            }
        }
    });
    base.release(); tangent.release(); micro_mid.release();

    cv::Mat protect(y.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, y.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_line = line.ptr<float>(row);
            const float* p_micro = micro.ptr<float>(row);
            const float* p_tex = tex.ptr<float>(row);
            float* p_prot = protect.ptr<float>(row);
            for (int col = 0; col < y.cols; ++col) {
                p_prot[col] = clampf(std::max({p_line[col], 0.92f * p_micro[col], 0.68f * p_tex[col]}), 0.0f, 1.0f);
            }
        }
    });
    out = flatToneCleanup(out, protect, mag);

    cv::Mat shock_gate(y.size(), CV_32F);
    cv::parallel_for_(cv::Range(0, y.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_line = line.ptr<float>(row);
            const float* p_tex = tex.ptr<float>(row);
            const float* p_micro = micro.ptr<float>(row);
            float* p_gate = shock_gate.ptr<float>(row);
            for (int col = 0; col < y.cols; ++col) {
                p_gate[col] = clampf(p_line[col] + 0.32f * p_tex[col] + 0.40f * p_micro[col], 0.0f, 1.0f);
            }
        }
    });
    out = shockSharpen(out, shock_gate, mag, micro);
    shock_gate.release();

    cv::Mat y_g2 = gaussDenoise(y, kCoarseShapeSigma);
    float fine_conf_mean = 0.0f, broad_conf_mean = 0.0f, line_restore_mae = 0.0f;
    out = restoreContinuousMissingStructure(y, out, y_g2, fine_conf_mean, broad_conf_mean, line_restore_mae);
    stats.fine_restore_conf_mean = fine_conf_mean;
    stats.broad_restore_conf_mean = broad_conf_mean;
    stats.line_restore_mae = line_restore_mae;

    out = coarseShapeLock(y, out, y_g2, kCoarseShapeSigma);

    float chroma_p90 = estimateChromaNoiseP90(cr8, cb8, y_g2);
    stats.chroma_noise_p90 = chroma_p90;
    y_g2.release();

    cv::Mat cr_base, cb_base;
    float cr_change = 0.0f, cb_change = 0.0f;
    safeChromaDeblock(cr8, cb8, protect, mag, cr_base, cb_base, cr_change, cb_change);
    protect.release(); mag.release();

    float chroma_gate = clampf((chroma_p90 - kChromaGateP90Lo) / (kChromaGateP90Hi - kChromaGateP90Lo + 1e-6f), 0.0f, 1.0f);
    stats.chroma_gate = chroma_gate;

    cv::Mat cr_final, cb_final;
    if (chroma_gate > 1e-4f) {
        cv::Mat cr_guided, cb_guided;
        guidedChromaHeavy(cr8, cb8, out, cr_guided, cb_guided);
        cr_final.create(cr8.size(), CV_8U);
        cb_final.create(cb8.size(), CV_8U);
        cv::parallel_for_(cv::Range(0, cr8.rows), [&](const cv::Range& r) {
            for (int row = r.start; row < r.end; ++row) {
                const uint8_t* p_crb = cr_base.ptr<uint8_t>(row);
                const uint8_t* p_crg = cr_guided.ptr<uint8_t>(row);
                const uint8_t* p_cbb = cb_base.ptr<uint8_t>(row);
                const uint8_t* p_cbg = cb_guided.ptr<uint8_t>(row);
                uint8_t* p_cro = cr_final.ptr<uint8_t>(row);
                uint8_t* p_cbo = cb_final.ptr<uint8_t>(row);
                for (int col = 0; col < cr8.cols; ++col) {
                    float cr_v = (1.0f - chroma_gate) * p_crb[col] + chroma_gate * p_crg[col];
                    float cb_v = (1.0f - chroma_gate) * p_cbb[col] + chroma_gate * p_cbg[col];
                    p_cro[col] = static_cast<uint8_t>(clampf(static_cast<float>(std::nearbyint(cr_v)), 0.0f, 255.0f));
                    p_cbo[col] = static_cast<uint8_t>(clampf(static_cast<float>(std::nearbyint(cb_v)), 0.0f, 255.0f));
                }
            }
        });
    } else {
        cr_final = cr_base;
        cb_final = cb_base;
    }

    cv::Mat yy(out.size(), CV_8U);
    cv::parallel_for_(cv::Range(0, out.rows), [&](const cv::Range& r) {
        for (int row = r.start; row < r.end; ++row) {
            const float* p_in = out.ptr<float>(row);
            uint8_t* p_y8 = yy.ptr<uint8_t>(row);
            for (int col = 0; col < out.cols; ++col) {
                // Python: np.clip(out, 0, 255).astype(np.uint8), no rounding.
                p_y8[col] = static_cast<uint8_t>(clampf(p_in[col], 0.0f, 255.0f));
            }
        }
    });

    cv::Mat merged;
    std::vector<cv::Mat> final_channels = {yy, cr_final, cb_final};
    cv::merge(final_channels, merged);
    cv::Mat result;
    cv::cvtColor(merged, result, cv::COLOR_YCrCb2BGR);
    return result;
}

cv::Mat denoiseR10_8(const cv::Mat& bgr, ProcessStats& stats, Backend backend) {
    if (bgr.empty()) return {};
    cv::Mat ycc;
    cv::cvtColor(bgr, ycc, cv::COLOR_BGR2YCrCb);
    return denoiseR10_8YCrCb(ycc, stats, backend);
}

namespace {
constexpr size_t kOpenClReservedPoolLimit = size_t(256) * 1024u * 1024u;

void configureOpenClBufferPool() noexcept {
    try {
        cv::MatAllocator* allocator = cv::ocl::getOpenCLAllocator();
        if (!allocator) return;
        cv::BufferPoolController* pool = allocator->getBufferPoolController();
        if (!pool) return;
        // The live working set may exceed this while an operation is running; this only caps
        // memory retained for reuse after UMat temporaries are destroyed.
        pool->setMaxReservedSize(kOpenClReservedPoolLimit);
    } catch (...) {
        // Cache policy must never change image processing success/failure.
    }
}
} // namespace

bool configureBackend(Backend requested,std::string&used,std::string&device,std::string&error){error.clear();bool have=cv::ocl::haveOpenCL();if(requested==Backend::CPU){cv::ocl::setUseOpenCL(false);used="cpu";device="CPU";return true;}if(requested==Backend::GPUOpenCL&&!have){error="GPU backend requested but OpenCL runtime was not found.";return false;}if(have){cv::ocl::setUseOpenCL(true);if(cv::ocl::useOpenCL()){configureOpenClBufferPool();used="gpu-opencl";try{device=cv::ocl::Device::getDefault().name();}catch(...){device="OpenCL Device";}return true;}}cv::ocl::setUseOpenCL(false);used="cpu";device="CPU";return requested!=Backend::GPUOpenCL;}

void releaseBackendCaches() noexcept {
    try {
        if (!cv::ocl::useOpenCL()) return;
        // Make sure all UMat kernels/copies are complete before releasing pool-owned buffers.
        cv::ocl::finish();
        cv::MatAllocator* allocator = cv::ocl::getOpenCLAllocator();
        if (!allocator) return;
        cv::BufferPoolController* pool = allocator->getBufferPoolController();
        if (!pool) return;
        pool->freeAllReservedBuffers();
    } catch (...) {
        // Resource cleanup must not alter Restore results or terminate a batch.
    }
}

bool loadImage(const fs::path&path,cv::Mat&bgr,SourceMetadata&meta,std::string&error){error.clear();auto bytes=readAll(path);if(bytes.empty()){error="failed to read image bytes";return false;}if(bytes.size()>static_cast<size_t>(std::numeric_limits<int>::max())){error="image file is too large for OpenCV imdecode";return false;}std::string ext=path.extension().string();std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});if(ext==".jpg"||ext==".jpeg")meta.orientation=extractJpegExifOrientation(bytes);cv::Mat raw(1,static_cast<int>(bytes.size()),CV_8U,bytes.data());bgr=cv::imdecode(raw,cv::IMREAD_UNCHANGED);if(bgr.empty()){error="cv::imdecode failed";return false;}if(meta.orientation!=1)applyExifOrientation(bgr,meta.orientation);meta.original_depth=bgr.depth()==CV_16U?16:8;meta.channels=bgr.channels();if(ext==".jpg"||ext==".jpeg")meta.jpeg_app_segments=extractJpegAppSegments(path);else if(ext==".png")meta.png_color_chunks=extractPngColorChunks(path);return true;}

cv::Mat processImage(const cv::Mat& bgr, const Options& options, ProcessStats& stats, std::string& error) {
    error.clear();
    const auto t0 = Clock::now();
    try {
        stats.megapixels = static_cast<double>(bgr.rows) * bgr.cols / 1e6;
        std::string backend_used, device_name, backend_error;
        if (!configureBackend(options.backend, backend_used, device_name, backend_error))
            throw std::runtime_error(backend_error);
        stats.backend_used = backend_used;
        stats.device_name = device_name;
        const Backend actual = backend_used == "gpu-opencl" ? Backend::GPUOpenCL : Backend::CPU;

        if (options.stage_callback) options.stage_callback("source_convert");
        const cv::Mat sourceRgb = bgrToRgbFloat(bgr);
        const cv::Mat sourceLab = rgbToLab(sourceRgb);

        if (options.stage_callback) options.stage_callback("analysis");
        auto ta = Clock::now();
        // Python effective Quality10 path:
        //   source_ctx.proxy_rgb(640) -> _v54_color_ab_delta(proxy_ctx)
        //   -> _budget5_proxy_ab_lut(96 bins) -> apply those scalar L*-conditioned curves
        //      to ORIGINAL-resolution Lab using each original pixel's own ORIGINAL L*.
        // This is intentionally NOT a resized spatial proxy field.
        const cv::Mat proxyRgb = makeProxy(sourceRgb, kProxyDim);
        const cv::Mat proxyLab = rgbToLab(proxyRgb);
        stats.color = analyzeColorV54(proxyRgb);
        stats.color_branch = stats.color.branch;
        const cv::Mat proxyCorrectedRgb = colorRestoreProxy(proxyRgb, stats.color);
        const cv::Mat proxyCorrectedLab = rgbToLab(proxyCorrectedRgb);
        cv::Mat proxyDab = proxyCorrectedLab - proxyLab;
        {
            std::vector<cv::Mat> dch;
            cv::split(proxyDab, dch);
            // _v54_color_ab_delta base field smoothing before its guard stack.
            cv::GaussianBlur(dch[1], dch[1], cv::Size(), 0.85, 0.85, cv::BORDER_DEFAULT);
            cv::GaussianBlur(dch[2], dch[2], cv::Size(), 0.85, 0.85, cv::BORDER_DEFAULT);
            cv::merge(dch, proxyDab);
        }
        const AbLuts abLuts = buildAbLuts(proxyLab, proxyDab);
        std::vector<cv::Mat> baseCh;
        cv::split(sourceLab, baseCh);
        cv::Mat sourceL = baseCh[0];
        const std::vector<float> toneLut = buildToneLut(sourceL);
        stats.analysis_ms = std::chrono::duration<double, std::milli>(Clock::now() - ta).count();

        if (options.stage_callback) options.stage_callback("tone");
        auto tt = Clock::now();
        bool ocl = false;
        const cv::Mat mappedL = applyTone(sourceL, toneLut, actual, ocl);
        stats.opencl_used = ocl;
        stats.tone_ms = std::chrono::duration<double, std::milli>(Clock::now() - tt).count();

        if (options.stage_callback) options.stage_callback("compose");
        auto tc = Clock::now();
        cv::Mat baselineLab = sourceLab.clone();
        // Python _v197_quality10_ab_luts uses ORIGINAL L* to evaluate the 96-bin curves,
        // then the mapped Tone L replaces only channel 0.
        applyAbLuts(baselineLab, abLuts);
        std::vector<cv::Mat> channels; cv::split(baselineLab, channels);
        mappedL.copyTo(channels[0]);
        cv::merge(channels, baselineLab);
        stats.compose_ms = std::chrono::duration<double, std::milli>(Clock::now() - tc).count();

        if (options.stage_callback) options.stage_callback("density");
        auto td = Clock::now();
        const DensityMeta density = analyzeDensity(sourceLab, baselineLab, stats.color);
        applyDensity(baselineLab, density);
        stats.density_ms = std::chrono::duration<double, std::milli>(Clock::now() - td).count();

        if (options.enable_scene) {
            if (options.stage_callback) options.stage_callback("scene");
            auto ts = Clock::now();
            try {
                const SceneMeta scene = applySceneOwner(baselineLab, sourceLab);
                if (scene.active) stats.mode = "scene_restore";
            } catch (const cv::Exception&) {
                // Scene is a conditional owner. OpenCV allocation/kernel failures must preserve
                // the already-valid mainline Restore result rather than fail Auto Optimize.
            } catch (const std::bad_alloc&) {
                // Same contract for extreme-resolution memory pressure.
            }
            stats.scene_ms = std::chrono::duration<double, std::milli>(Clock::now() - ts).count();
        }

        // Python Quality10 V197 contract: before baseline Lab->RGB, only conservative
        // full-resolution candidates pay the exact 7-step gamut search. The old C++ v0.1.6
        // unconditional V194-style pass here was both a parity bug and a data-dependent CPU tail.
        if (options.enable_gamut_guard) {
            if (options.stage_callback) options.stage_callback("baseline_gamut_v197");
            auto tg = Clock::now();
            (void)quality10ConditionalGamut(baselineLab);
            stats.gamut_ms += std::chrono::duration<double, std::milli>(Clock::now() - tg).count();
        }
        if (options.stage_callback) options.stage_callback("baseline_lab_to_rgb");
        const cv::Mat baselineRgb = labToRgb(baselineLab);

        if (options.stage_callback) options.stage_callback("wb");
        auto tw = Clock::now();
        std::string wbMode;
        cv::Mat resultRgb = applyExternalWb(sourceRgb, sourceLab, baselineRgb, baselineLab,
                                            proxyRgb, stats.color, actual, wbMode, options.stage_callback);
        stats.wb_ms = std::chrono::duration<double, std::milli>(Clock::now() - tw).count();
        stats.mode = wbMode;

        // Python V13 current product path: WB -> bounded V93 relative residual -> Skin v4/v5
        // full-resolution tile owner. Old Safe-V6/warm-blotch runtime call sites remain retired.
        if (options.enable_skin_v5) {
            if (options.stage_callback) options.stage_callback("skin_v13");
            const auto tskin = Clock::now();
            cv::Mat resultLab = rgbToLab(resultRgb);
            const SkinV13Meta sm = applySkinV13(sourceLab, baselineLab, resultLab, stats.color, options.cascade_root);
            if (sm.active || sm.residual_active) resultRgb = labToRgb(resultLab);
            stats.skin_active = sm.active || sm.residual_active;
            stats.skin_mode = sm.mode;
            stats.skin_coverage = sm.coverage;
            stats.skin_max_dab = sm.max_dab;
            stats.skin_anchors = sm.anchors;
            stats.skin_ms = std::chrono::duration<double, std::milli>(Clock::now() - tskin).count();
            if (stats.skin_active) stats.mode += "+skin_v13";
        } else {
            stats.skin_active = false;
            stats.skin_mode = "debug_skin_disabled";
            stats.skin_coverage = 0.0f;
            stats.skin_max_dab = 0.0f;
            stats.skin_anchors = 0;
            stats.skin_ms = 0.0;
        }

        cv::Mat out;
        if (options.enable_chroma_only) {
            if (options.stage_callback) options.stage_callback("chroma_only");
            // Python final contract: Restore float RGB -> exact chroma-only stage.
            // There is NO JPEG bridge and NO luma/texture/sharpen processing here.
            const auto t_chroma = Clock::now();
            ChromaOnlyMeta cm;
            const cv::Mat outRgb8 = applyChromaOnlyExact(resultRgb, cm);
            stats.chroma_nr_ms = std::chrono::duration<double, std::milli>(Clock::now() - t_chroma).count();
            stats.chroma_nr_active = cm.active;
            stats.chroma_nr_strength = cm.strength;
            stats.chroma_noise_p90 = cm.chroma_noise_p90;
            stats.chroma_guide_luma_noise_p90 = cm.guide_luma_noise_p90;
            stats.chroma_guide_dark_fraction = cm.guide_dark_fraction;
            stats.chroma_y_plane_preserved = cm.y_plane_preserved;
            cv::cvtColor(outRgb8, out, cv::COLOR_RGB2BGR);
            stats.mode += "+chroma_only_v13";
        } else {
            // Debug/parity bypass: export Restore result directly.
            out = rgbFloatToBgr8(resultRgb);
        }

        if (options.stage_callback) options.stage_callback("done");
        stats.total_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        return out;
    } catch (const std::exception& e) {
        error = e.what();
        stats.total_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
        return {};
    }
}

bool saveImagePreservingMetadata([[maybe_unused]] const fs::path& source, const fs::path& outPath, const cv::Mat& bgr, const SourceMetadata& meta, const Options& opt, std::string& error) {error.clear();std::string ext=outPath.extension().string();std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});std::vector<int>params;if(ext==".jpg"||ext==".jpeg"){const int q=std::max(80,std::min(100,opt.jpeg_quality));params={cv::IMWRITE_JPEG_QUALITY,q,cv::IMWRITE_JPEG_SAMPLING_FACTOR,cv::IMWRITE_JPEG_SAMPLING_FACTOR_444};}else if(ext==".png")params={cv::IMWRITE_PNG_COMPRESSION,1};std::vector<unsigned char>enc;if(!cv::imencode(ext,bgr,enc,params)){error="cv::imencode failed";return false;}if(opt.preserve_metadata){if((ext==".jpg"||ext==".jpeg")&&!meta.jpeg_app_segments.empty()&&enc.size()>=2&&enc[0]==0xFF&&enc[1]==0xD8){std::vector<unsigned char>m;m.reserve(enc.size()+meta.jpeg_app_segments.size());m.push_back(0xFF);m.push_back(0xD8);m.insert(m.end(),meta.jpeg_app_segments.begin(),meta.jpeg_app_segments.end());m.insert(m.end(),enc.begin()+2,enc.end());enc=std::move(m);}else if(ext==".png"&&!meta.png_color_chunks.empty()&&enc.size()>=33){std::vector<unsigned char>m;m.reserve(enc.size()+meta.png_color_chunks.size());m.insert(m.end(),enc.begin(),enc.begin()+33);m.insert(m.end(),meta.png_color_chunks.begin(),meta.png_color_chunks.end());m.insert(m.end(),enc.begin()+33,enc.end());enc=std::move(m);}}
    std::ofstream f(outPath,std::ios::binary);if(!f){error="failed to create output file";return false;}f.write(reinterpret_cast<const char*>(enc.data()),static_cast<std::streamsize>(enc.size()));if(!f){error="failed to write output file";return false;}return true;}

} // namespace restore
