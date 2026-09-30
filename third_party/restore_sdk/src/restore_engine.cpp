#include "source_proxy_v13.h"
#include "restore_engine.h"
#include "tone_model_data.h"
#include "restore_skin_v13.h"
#include "numpy_compat.h"
#include "parity_checkpoint.h"
#include "v2/array_ops.h"
#include "v2/analysis_math.h"
#include "v2/tone_math.h"
#include "v2/color_math.h"
#include "v2/severe_math.h"
#include "v2/normal_guard_math.h"
#include "hardware_policy.h"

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

#ifdef _WIN32
extern "C" __declspec(dllimport) void* __stdcall GetCurrentProcess(void);
extern "C" __declspec(dllimport) int __stdcall GetProcessAffinityMask(void*, std::uintptr_t*, std::uintptr_t*);
extern "C" __declspec(dllimport) int __stdcall SetProcessAffinityMask(void*, std::uintptr_t);
extern "C" __declspec(dllimport) int __stdcall GetSystemCpuSetInformation(void*, unsigned long, unsigned long*, void*, unsigned long);
#endif

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

template <class F>
inline void parallelRows(int rows, F&& fn) {
    cv::parallel_for_(cv::Range(0, rows), [&](const cv::Range& range) {
        for (int y = range.start; y < range.end; ++y) fn(y);
    });
}

namespace restore {
namespace {

#ifdef _WIN32
std::uint32_t readCpuSetU32(const unsigned char* p) {
    std::uint32_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}
std::uint16_t readCpuSetU16(const unsigned char* p) {
    std::uint16_t v = 0;
    std::memcpy(&v, p, sizeof(v));
    return v;
}
void configureHybridCpuPolicyOnce() {
    static std::once_flag once;
    std::call_once(once, [] {
        unsigned long need = 0;
        (void)GetSystemCpuSetInformation(nullptr, 0, &need, nullptr, 0);
        if (need < 8) return;

        std::vector<unsigned char> buffer(static_cast<std::size_t>(need));
        unsigned long got = 0;
        if (!GetSystemCpuSetInformation(buffer.data(), need, &got, nullptr, 0)) return;
        if (got == 0 || got > need) return;

        struct CpuSetEntry {
            std::uint16_t group = 0;
            unsigned char logical_processor = 0;
            unsigned char efficiency_class = 0;
        };
        std::vector<CpuSetEntry> entries;
        std::size_t offset = 0;
        while (offset < static_cast<std::size_t>(got)) {
            const std::size_t remain = static_cast<std::size_t>(got) - offset;
            if (remain < 8) return;
            const unsigned char* record = buffer.data() + offset;
            const std::uint32_t size = readCpuSetU32(record);
            const std::uint32_t type = readCpuSetU32(record + 4);
            if (size < 8 || size > remain) return;
            if (type == 0) {
                if (size < 19) return;
                entries.push_back(CpuSetEntry{
                    readCpuSetU16(record + 12), record[14], record[18]});
            }
            offset += size;
        }
        if (entries.size() < 2) return;

        unsigned char min_efficiency = entries.front().efficiency_class;
        unsigned char max_efficiency = entries.front().efficiency_class;
        for (const auto& entry : entries) {
            min_efficiency = std::min(min_efficiency, entry.efficiency_class);
            max_efficiency = std::max(max_efficiency, entry.efficiency_class);
        }
        if (max_efficiency == min_efficiency) return;

        constexpr std::size_t kAffinityBits = sizeof(std::uintptr_t) * 8;
        std::uintptr_t performance_mask = 0;
        for (const auto& entry : entries) {
            if (entry.group != 0 || entry.logical_processor >= kAffinityBits) return;
            if (entry.efficiency_class == max_efficiency) {
                performance_mask |= (static_cast<std::uintptr_t>(1) << entry.logical_processor);
            }
        }
        if (performance_mask == 0) return;

        std::uintptr_t current_process_mask = 0;
        std::uintptr_t system_mask = 0;
        void* process = GetCurrentProcess();
        if (!GetProcessAffinityMask(process, &current_process_mask, &system_mask)) return;
        const std::uintptr_t target_mask = performance_mask & current_process_mask;
        if (target_mask == 0) return;

        int target_threads = 0;
        for (std::uintptr_t bits = target_mask; bits != 0; bits >>= 1) {
            target_threads += static_cast<int>(bits & 1);
        }
        if (target_threads <= 0) return;
        if (!SetProcessAffinityMask(process, target_mask)) return;
        cv::setNumThreads(target_threads);
    });
}
#else
void configureHybridCpuPolicyOnce() {}
#endif

constexpr float kPi = 3.14159265358979323846f;
constexpr int kProxyDim = 640;
constexpr int kAbLutBins = 96;
constexpr const char* kPortVersion = "0.2.7-stage3-gate-candidate";

inline float clampf(float x, float a, float b) { return std::max(a, std::min(b, x)); }
inline float smoothstep(double a, double b, float x) {
    // Python V13 smoothstep float32-array branch: a is first cast to float32,
    // reciprocal is computed from the Python-float interval then cast to float32,
    // and the polynomial is evaluated in explicit float32 steps.
    if(b<=a) return x>=static_cast<float>(b)?1.0f:0.0f;
    const float af=static_cast<float>(a);
    const float inv=static_cast<float>(1.0/(b-a));
    float t=(x-af)*inv;
    t=clampf(t,0.0f,1.0f);
    float y=t*t;
    t*=2.0f;
    t=3.0f-t;
    y*=t;
    return y;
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
    return npcompat::percentile(std::move(v), p);
}

// Quantized histogram percentile helpers retired in 0.1.42; V65 Tone uses exact full-resolution percentiles.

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

// Historical JPEG/R10.8 bridge removed in 0.1.56: V13 product output goes directly
// from float Restore RGB into the exact chroma-only stage; no JPEG bridge is in the runtime chain.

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

cv::Mat labAbDelta(const cv::Mat& sourceLab,const cv::Mat& outLab){
    CV_Assert(sourceLab.type()==CV_32FC3&&outLab.type()==CV_32FC3&&sourceLab.size()==outLab.size());
    std::vector<cv::Mat> s,o,d(2);cv::split(sourceLab,s);cv::split(outLab,o);
    d[0]=o[1]-s[1];d[1]=o[2]-s[2];cv::Mat out;cv::merge(d,out);return out;
}

void emitRouteCheckpoint(const fs::path& dir,const ColorAnalysis& c,bool v65Baseline,bool exactSkin){
    if(dir.empty())return;
    std::ostringstream os;
    os << "port_version=" << kPortVersion << "\n"
       << "analysis_contract=v13_color_structure\n"
       << "v65_baseline=" << (v65Baseline?1:0) << "\n"
       << "exact_skin=" << (exactSkin?1:0) << "\n"
       << "branch=" << c.branch << "\n"
       << "branch_name=" << c.branch_name << "\n"
       << std::setprecision(9)
       << "global_cast_conf=" << c.global_cast_conf << "\n"
       << "global_cast_conf_raw=" << c.global_cast_conf_raw << "\n"
       << "split_tone_conf=" << c.split_tone_conf << "\n"
       << "global_angle=" << c.global_angle << "\n"
       << "field_R=" << c.field_R << "\n"
       << "field_aligned=" << c.field_aligned << "\n"
       << "field_mag=" << c.field_mag << "\n"
       << "field_samples=" << c.field_samples << "\n"
       << "split_sep=" << c.split_sep << "\n"
       << "split_balance=" << c.split_balance << "\n"
       << "global_cast_counter_score=" << c.global_cast_counter_score << "\n"
       << "global_cast_counter_penalty=" << c.global_cast_counter_penalty << "\n"
       << "neutral_evidence_quality=" << c.neutral_evidence_quality << "\n"
       << "neutral_evidence_penalty=" << c.neutral_evidence_penalty << "\n"
       << "global_material_score=" << c.global_material_score << "\n"
       << "global_material_penalty=" << c.global_material_penalty << "\n"
       << "split_structure_factor=" << c.split_structure_factor << "\n"
       << "route_ambiguity=" << c.route_ambiguity << "\n"
       << "tonal_global_candidate=" << (c.tonal_global_candidate?1:0) << "\n"
       << "tonal_global_promoted=" << (c.tonal_global_promoted?1:0) << "\n"
       << "tonal_global_mid_R=" << c.tonal_global_mid_R << "\n"
       << "tonal_global_mid_angle=" << c.tonal_global_mid_angle << "\n"
       << "tonal_global_mid_mag=" << c.tonal_global_mid_mag << "\n"
       << "tonal_global_shadow_mag=" << c.tonal_global_shadow_mag << "\n"
       << "tonal_global_mid_to_shadow_ratio=" << c.tonal_global_mid_to_shadow_ratio << "\n"
       << "tonal_global_mid_a=" << c.tonal_global_mid_a << "\n"
       << "tonal_global_mid_b=" << c.tonal_global_mid_b << "\n"
       << "severe_cast_score=" << c.severe_cast_score << "\n"
       << "wb_applied_mag_p80=" << c.wb_applied_mag_p80 << "\n"
       << "wb_applied_mag_p95=" << c.wb_applied_mag_p95 << "\n";
    (void)parity::writeText(dir/"01_route.txt",os.str(),nullptr);
}

// Forward declaration: used by the V65 normal-safety owners before its definition below.
// Declaration-order fix only; no runtime/pixel behavior changes.
cv::Mat adaptiveSkinSupport(const cv::Mat& originalLab, const cv::Mat& previewLab, bool broad);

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

struct VividCounterEvidence { float score=0.0f, penalty=0.0f; };
VividCounterEvidence vividCounterEvidenceExact(const cv::Mat& rgb, float cast_angle, float raw_conf, float field_mag) {
    if (raw_conf < 0.48f) return {};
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
    if (body_n < 256) return {};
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
    if (cand_n < std::max(48, static_cast<int>(0.0020 * cand.total()))) return {};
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
    if (best_score <= 0.0f) return {};
    const float persistence = smoothstep(9.0f,16.0f,field_mag) * smoothstep(0.80f,0.94f,raw_conf);
    return {best_score,clampf(best_score * (0.66f - 0.10f * persistence), 0.0f, 0.66f)};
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
    ColorAnalysis out; const cv::Mat lab=rgbToLab(rgb); const auto rows=fieldSamplesFromLab(lab); out.field_samples=static_cast<int>(rows.size());
    if(rows.size()<6){
        // Python V13 still runs the tonal-global probe when ordinary field evidence
        // is too sparse for the regular Global/Split route.
        tonalGlobalProbeExact(lab,rows,out);
        const bool tonalPromote=out.tonal_global_candidate&&out.tonal_global_mid_R>=0.50f;
        if(tonalPromote){
            out.branch="global_cast";
            out.tonal_global_promoted=true;
            out.global_angle=out.tonal_global_mid_angle;
        }else{
            out.branch="none";
        }
        out.severe_cast_score=v2::severeCastScore(rgb,out.global_cast_conf,out.field_mag,out.branch=="global_cast",out.tonal_global_promoted);
        out.branch_name=(out.severe_cast_score>=0.30f&&out.branch=="global_cast"&&!out.tonal_global_promoted)?"severe_cast_v8":"normal_v17";
        return out;
    }
    std::vector<float>mags,angs;mags.reserve(rows.size());angs.reserve(rows.size());double zx=0,zy=0,ws=0;for(const auto&r:rows){float m=std::hypot(r.a,r.b)+1e-8f,a=std::fmod(rad2deg(std::atan2(r.b,r.a))+360.0f,360.0f),w=clampf(m,1.0f,20.0f);mags.push_back(m);angs.push_back(a);zx+=w*std::cos(deg2rad(a));zy+=w*std::sin(deg2rad(a));ws+=w;}const float meanAngle=std::fmod(rad2deg(std::atan2(static_cast<float>(zy/ws),static_cast<float>(zx/ws)))+360.0f,360.0f);const float R=static_cast<float>(std::hypot(zx/ws,zy/ws));int alignedN=0,positiveN=0;const float ux=std::cos(deg2rad(meanAngle)),uy=std::sin(deg2rad(meanAngle));for(size_t i=0;i<rows.size();++i){alignedN+=hueDiff(angs[i],meanAngle)<25.0f;positiveN+=(rows[i].a*ux+rows[i].b*uy)>1.0f;}const float aligned=static_cast<float>(alignedN)/rows.size(),positive=static_cast<float>(positiveN)/rows.size(),med=percentileVector(mags,50.0),magScore=clampf((med-2.0f)/6.0f,0.0f,1.0f),raw=clampf((0.45f*R+0.35f*aligned+0.20f*positive)*magScore,0.0f,1.0f);const VividCounterEvidence counter=vividCounterEvidenceExact(rgb,meanAngle,raw,med);const float g0=clampf(raw*(1.0f-counter.penalty),0.0f,1.0f);
    cv::Mat data(static_cast<int>(rows.size()),2,CV_32F);for(int i=0;i<data.rows;++i){data.at<float>(i,0)=rows[i].a/mags[i];data.at<float>(i,1)=rows[i].b/mags[i];}cv::Mat labels,centers;cv::TermCriteria crit(cv::TermCriteria::EPS|cv::TermCriteria::MAX_ITER,100,1e-5);cv::kmeans(data,2,labels,crit,12,cv::KMEANS_PP_CENTERS,centers);cv::Vec2f c0(centers.at<float>(0,0),centers.at<float>(0,1)),c1(centers.at<float>(1,0),centers.at<float>(1,1));const float c0x2=c0[0]*c0[0],c0y2=c0[1]*c0[1],c1x2=c1[0]*c1[0],c1y2=c1[1]*c1[1];const float c0n=std::max(1e-8f,std::sqrt(c0x2+c0y2)),c1n=std::max(1e-8f,std::sqrt(c1x2+c1y2));c0[0]=c0[0]/c0n;c0[1]=c0[1]/c0n;c1[0]=c1[0]/c1n;c1[1]=c1[1]/c1n;const float sep=rad2deg(std::acos(clampf(c0.dot(c1),-1.0f,1.0f)));int n0=cv::countNonZero(labels==0),n1=labels.rows-n0;const float balance=clampf((static_cast<float>(std::min(n0,n1))/labels.rows)/0.35f,0.0f,1.0f);const float s0=clampf(smoothstep(105.0f,160.0f,sep)*balance*magScore,0.0f,1.0f);
    const NeutralEvidence ne=neutralEvidenceExact(lab,rows,meanAngle,R,med);const MaterialEvidence me=dominantVividMaterialExact(rgb,meanAngle,ne.quality,med,R,aligned);const float sf=splitStructureFactorExact(rows,me.score);const float g=clampf(g0*(1.0f-ne.penalty)*(1.0f-me.penalty),0.0f,1.0f),s=clampf(s0*sf,0.0f,1.0f);out.global_cast_conf_raw=raw;out.global_cast_conf=g;out.split_tone_conf=s;out.global_angle=meanAngle;out.field_R=R;out.field_aligned=aligned;out.field_mag=med;out.split_sep=sep;out.split_balance=balance;out.neutral_evidence_quality=ne.quality;out.neutral_evidence_penalty=ne.penalty;out.global_material_score=me.score;out.global_material_penalty=me.penalty;out.global_cast_counter_score=counter.score;out.global_cast_counter_penalty=counter.penalty;out.split_structure_factor=sf;out.route_ambiguity=clampf(smoothstep(0.50f,0.68f,std::min(g,s))*(1.0f-smoothstep(0.10f,0.26f,std::abs(g-s))),0.0f,1.0f);tonalGlobalProbeExact(lab,rows,out);
    const bool tonalPromote=out.tonal_global_candidate&&g<0.65f&&s<0.55f&&out.tonal_global_mid_R>=0.50f;const bool both=(g>=0.65f&&s>=0.55f&&out.route_ambiguity>0.08f);if(tonalPromote){out.branch="global_cast";out.tonal_global_promoted=true;out.global_angle=out.tonal_global_mid_angle;}else if(both)out.branch="global_split_blend";else if(g>=0.65f&&(s<0.55f||g>=s+0.10f))out.branch="global_cast";else if(s>=0.55f)out.branch="split_tone";else out.branch="none";out.severe_cast_score=v2::severeCastScore(rgb,out.global_cast_conf,out.field_mag,out.branch=="global_cast",out.tonal_global_promoted);out.branch_name=(out.severe_cast_score>=0.30f&&out.branch=="global_cast"&&!out.tonal_global_promoted)?"severe_cast_v8":"normal_v17";return out;
}


cv::Mat globalCastRestore(const cv::Mat& rgb,float conf,const cv::Mat* labHint=nullptr){
    // Golden-first V2: direct translation of Python V13 _v52_global_cast_restore_safe.
    // OpenCV owns color conversion/blur; xtensor owns NumPy-style pointwise math.
    return v2::globalCastRestoreSafe(rgb,conf,nullptr,labHint);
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
    std::array<float,256> centers{};for(int i=0;i<256;++i)centers[static_cast<size_t>(i)]=(static_cast<float>(i)+0.5f)*(100.0f/256.0f);
    return static_cast<float>(npcompat::interp(static_cast<double>(p),cdf.data(),centers.data(),centers.size(),static_cast<double>(centers.front()),static_cast<double>(centers.back())));
}

ToneSignature toneSignature(const cv::Mat& L){
    ToneSignature s;uint64_t n=0;for(int y=0;y<L.rows;++y){const float* p=L.ptr<float>(y);for(int x=0;x<L.cols;++x){if(!std::isfinite(p[x]))continue;float v=clampf(p[x],0,100);int i=std::min(255,std::max(0,static_cast<int>(v*256.0f/100.0f)));s.hist[static_cast<size_t>(i)]+=1.0f;++n;}}
    if(!n)throw std::runtime_error("tone signature: no finite pixels");for(float&v:s.hist)v/=static_cast<float>(n);
    cv::Mat hr(1,256,CV_32F,s.hist.data()),hs;cv::GaussianBlur(hr,hs,cv::Size(),tone_model::kConfig[4]);double sum=cv::sum(hs)[0];double cum=0.0;for(int i=0;i<256;++i){s.hist[i]=std::max(0.0f,hs.at<float>(0,i)/static_cast<float>(std::max(sum,1e-12)));cum+=static_cast<double>(s.hist[i]);s.cdf[i]=static_cast<float>(cum);}s.cdf[255]=1.0f;
    for(int i=0;i<100;++i){const float p=static_cast<float>(0.005+(0.995-0.005)*static_cast<double>(i)/99.0);s.qsoft[i]=interpCdfQuantile(s.cdf,p);}std::array<float,7> q7{};const float pp[7]={.005f,.10f,.30f,.50f,.70f,.90f,.995f};for(int i=0;i<7;++i)q7[i]=interpCdfQuantile(s.cdf,pp[i]);const int sel[13]={0,4,9,19,29,39,49,59,69,79,89,94,99};for(int i=0;i<13;++i)s.structure[i]=s.qsoft[sel[i]]/100.0f;float span=std::max(q7[6]-q7[0],1e-4f);for(int i=0;i<6;++i)s.structure[13+i]=(q7[i+1]-q7[i])/span;std::array<float,256> reduceTmp{};for(int i=0;i<256;++i){const float c=(static_cast<float>(i)+.5f)*(100.0f/256.0f);reduceTmp[static_cast<std::size_t>(i)]=s.hist[static_cast<std::size_t>(i)]*c;}const float mean=npcompat::sumFloat32(reduceTmp.data(),reduceTmp.size());for(int i=0;i<256;++i){const float c=(static_cast<float>(i)+.5f)*(100.0f/256.0f);const float d=c-mean;reduceTmp[static_cast<std::size_t>(i)]=s.hist[static_cast<std::size_t>(i)]*d*d;}const float var=npcompat::sumFloat32(reduceTmp.data(),reduceTmp.size());s.structure[19]=mean/100.0f;s.structure[20]=std::sqrt(var)/100.0f;return s;
}

std::array<float,4> refDistanceComponents(int r,const ToneSignature& s){
    std::array<float,256> tmp{};for(int i=0;i<100;++i){const float d=(tone_model::kRefQ[r*100+i]-s.qsoft[static_cast<std::size_t>(i)])/100.0f;tmp[static_cast<std::size_t>(i)]=d*d;}const float q=std::sqrt(npcompat::sumFloat32(tmp.data(),100)/100.0f);for(int i=0;i<256;++i){const float d=tone_model::kRefCdf[r*256+i]-s.cdf[static_cast<std::size_t>(i)];tmp[static_cast<std::size_t>(i)]=d*d;}const float c=std::sqrt(npcompat::sumFloat32(tmp.data(),256)/256.0f);for(int i=0;i<256;++i){const float rh=std::sqrt(std::max(0.0f,tone_model::kRefHist[r*256+i]));const float sh=std::sqrt(std::max(0.0f,s.hist[static_cast<std::size_t>(i)]));const float d=rh-sh;tmp[static_cast<std::size_t>(i)]=d*d;}const float h=std::sqrt(0.5f*npcompat::sumFloat32(tmp.data(),256));for(int i=0;i<21;++i){const float d=tone_model::kRefStruct[r*21+i]-s.structure[static_cast<std::size_t>(i)];tmp[static_cast<std::size_t>(i)]=d*d;}const float st=std::sqrt(npcompat::sumFloat32(tmp.data(),21)/21.0f);return{q,c,h,st};
}

float metricDistance(const std::array<float,4>& comp){double s=0;for(int i=0;i<4;++i){double d=comp[i]/tone_model::kComponentScales[i];s+=tone_model::kMetricWeights[i]*d*d;}return static_cast<float>(std::sqrt(s));}

double refPairDistance(int i,int j){
    std::array<float,256> tmp{};
    for(int k=0;k<100;++k){const float d=(tone_model::kRefQ[j*100+k]-tone_model::kRefQ[i*100+k])/100.0f;tmp[static_cast<std::size_t>(k)]=d*d;}
    const float dq=std::sqrt(npcompat::sumFloat32(tmp.data(),100)/100.0f);
    for(int k=0;k<256;++k){const float d=tone_model::kRefCdf[j*256+k]-tone_model::kRefCdf[i*256+k];tmp[static_cast<std::size_t>(k)]=d*d;}
    const float dc=std::sqrt(npcompat::sumFloat32(tmp.data(),256)/256.0f);
    for(int k=0;k<256;++k){const float sj=std::sqrt(std::max(0.0f,tone_model::kRefHist[j*256+k]));const float si=std::sqrt(std::max(0.0f,tone_model::kRefHist[i*256+k]));const float d=sj-si;tmp[static_cast<std::size_t>(k)]=d*d;}
    const float dh=std::sqrt(0.5f*npcompat::sumFloat32(tmp.data(),256));
    for(int k=0;k<21;++k){const float d=tone_model::kRefStruct[j*21+k]-tone_model::kRefStruct[i*21+k];tmp[static_cast<std::size_t>(k)]=d*d;}
    const float ds=std::sqrt(npcompat::sumFloat32(tmp.data(),21)/21.0f);
    const std::array<float,4> comp{dq,dc,dh,ds};
    double s=0.0;for(int k=0;k<4;++k){const double d=static_cast<double>(comp[static_cast<std::size_t>(k)])/static_cast<double>(tone_model::kComponentScales[static_cast<std::size_t>(k)]);s+=static_cast<double>(tone_model::kMetricWeights[static_cast<std::size_t>(k)])*d*d;}return std::sqrt(s);
}

struct AnchorCache { std::vector<int> exact; double radius=0,minSpacing=0; std::vector<std::array<double,7>> residuals; };

std::array<double,7> baseParamsFromDistances(const std::array<float,50>& dist,float* coverageOut=nullptr){
    std::array<int,50> order{};std::iota(order.begin(),order.end(),0);std::sort(order.begin(),order.end(),[&](int a,int b){return dist[static_cast<std::size_t>(a)]<dist[static_cast<std::size_t>(b)];});const int k=static_cast<int>(tone_model::kConfig[0]);const double beta=static_cast<double>(tone_model::kConfig[1]),prior=static_cast<double>(tone_model::kConfig[2]);const double kth=static_cast<double>(dist[static_cast<std::size_t>(order[std::min(49,std::max(0,k-1))])]);std::array<double,3> first{static_cast<double>(dist[static_cast<std::size_t>(order[0])]),static_cast<double>(dist[static_cast<std::size_t>(order[1])]),static_cast<double>(dist[static_cast<std::size_t>(order[2])])};std::sort(first.begin(),first.end());const double bw=std::max({kth*beta,first[1]*.75,1e-6});std::array<double,50> ker{};for(int n=0;n<50;++n){const double dv=static_cast<double>(dist[static_cast<std::size_t>(n)]);ker[static_cast<std::size_t>(n)]=std::exp(-.5*std::pow(dv/bw,2));}const double ksum=std::accumulate(ker.begin(),ker.end(),0.0);std::array<double,7> p{};for(int c=0;c<7;++c){double num=0.0,den=prior*ksum;for(int n=0;n<50;++n){const double w=ker[static_cast<std::size_t>(n)]*static_cast<double>(tone_model::kTargetWeights[static_cast<std::size_t>(n*7+c)]);num+=w*static_cast<double>(tone_model::kTargetParams[static_cast<std::size_t>(n*7+c)]);den+=w;}p[static_cast<std::size_t>(c)]=num/std::max(den,1e-12);}const double ca=static_cast<double>(tone_model::kCoverage[0]),cb=static_cast<double>(tone_model::kCoverage[1]),cx=static_cast<double>(dist[static_cast<std::size_t>(order[0])]);double ct=(cb<=ca)?(cx>=cb?1.0:0.0):std::clamp((cx-ca)/(cb-ca),0.0,1.0);const double cov=1.0-ct*ct*(3.0-2.0*ct);for(double&v:p)v*=cov;if(coverageOut)*coverageOut=static_cast<float>(cov);return p;
}

std::array<double,7> baseParamsFromDistances64(const std::array<double,50>& dist){
    std::array<int,50> order{};std::iota(order.begin(),order.end(),0);std::sort(order.begin(),order.end(),[&](int a,int b){return dist[static_cast<std::size_t>(a)]<dist[static_cast<std::size_t>(b)];});const int k=static_cast<int>(tone_model::kConfig[0]);const double beta=static_cast<double>(tone_model::kConfig[1]),prior=static_cast<double>(tone_model::kConfig[2]);const double kth=dist[static_cast<std::size_t>(order[std::min(49,std::max(0,k-1))])];std::array<double,3> first{dist[static_cast<std::size_t>(order[0])],dist[static_cast<std::size_t>(order[1])],dist[static_cast<std::size_t>(order[2])]};std::sort(first.begin(),first.end());const double bw=std::max({kth*beta,first[1]*.75,1e-6});std::array<double,50> ker{};for(int n=0;n<50;++n)ker[static_cast<std::size_t>(n)]=std::exp(-.5*std::pow(dist[static_cast<std::size_t>(n)]/bw,2));const double ksum=std::accumulate(ker.begin(),ker.end(),0.0);std::array<double,7> p{};for(int c=0;c<7;++c){double num=0.0,den=prior*ksum;for(int n=0;n<50;++n){const double w=ker[static_cast<std::size_t>(n)]*static_cast<double>(tone_model::kTargetWeights[static_cast<std::size_t>(n*7+c)]);num+=w*static_cast<double>(tone_model::kTargetParams[static_cast<std::size_t>(n*7+c)]);den+=w;}p[static_cast<std::size_t>(c)]=num/std::max(den,1e-12);}const double ca=static_cast<double>(tone_model::kCoverage[0]),cb=static_cast<double>(tone_model::kCoverage[1]),cx=dist[static_cast<std::size_t>(order[0])];double ct=(cb<=ca)?(cx>=cb?1.0:0.0):std::clamp((cx-ca)/(cb-ca),0.0,1.0);const double cov=1.0-ct*ct*(3.0-2.0*ct);for(double&v:p)v*=cov;return p;
}

const AnchorCache& anchorCache(){
    static AnchorCache cache=[](){AnchorCache a;for(int i=0;i<50;++i)if(tone_model::kExact[static_cast<std::size_t>(i)])a.exact.push_back(i);a.minSpacing=1e9;for(std::size_t x=0;x<a.exact.size();++x)for(std::size_t y=x+1;y<a.exact.size();++y)a.minSpacing=std::min(a.minSpacing,refPairDistance(a.exact[x],a.exact[y]));a.radius=.45*a.minSpacing;for(int id:a.exact){std::array<double,50>d{};for(int j=0;j<50;++j)d[static_cast<std::size_t>(j)]=refPairDistance(id,j);auto base=baseParamsFromDistances64(d);std::array<double,7>r{};for(int c=0;c<7;++c)r[static_cast<std::size_t>(c)]=static_cast<double>(tone_model::kTargetParams[static_cast<std::size_t>(id*7+c)])-base[static_cast<std::size_t>(c)];a.residuals.push_back(r);}return a;}();return cache;
}

std::array<double,7> modelParams(const ToneSignature& sig){std::array<float,50>d{};for(int i=0;i<50;++i)d[static_cast<std::size_t>(i)]=metricDistance(refDistanceComponents(i,sig));auto p=baseParamsFromDistances(d);const auto&A=anchorCache();for(std::size_t k=0;k<A.exact.size();++k){const double r=static_cast<double>(d[static_cast<std::size_t>(A.exact[k])])/std::max(1e-12,A.radius);const double phi=r<1.0?std::pow(1.0-r,4)*(4.0*r+1.0):0.0;for(int c=0;c<7;++c)p[static_cast<std::size_t>(c)]+=phi*A.residuals[k][static_cast<std::size_t>(c)];}return p;}

bool toneExactAnchorAuthoritative(const cv::Mat& L){
    const ToneSignature sig=toneSignature(L);
    const auto&A=anchorCache();
    if(A.radius<=1e-8f||A.exact.empty())return false;
    float nearest=std::numeric_limits<float>::infinity();
    for(int id:A.exact)nearest=std::min(nearest,metricDistance(refDistanceComponents(id,sig)));
    // Python _tone_quantization_banding_guard: exact training anchors remain authoritative.
    return nearest<=0.05f*A.radius;
}

float toneExactAnchorAuthority(const cv::Mat& L){
    const ToneSignature sig=toneSignature(L);
    const auto&A=anchorCache();
    if(A.radius<=1e-8f||A.exact.empty())return 0.0f;
    float nearest=std::numeric_limits<float>::infinity();
    for(int id:A.exact)nearest=std::min(nearest,metricDistance(refDistanceComponents(id,sig)));
    return 1.0f-smoothstep(0.03f*A.radius,0.58f*A.radius,nearest);
}

std::vector<float> pchipSlopes(const std::vector<float>&x,const std::vector<float>&y){int n=static_cast<int>(x.size());std::vector<double>h(n-1),delta(n-1),d(n,0);for(int i=0;i<n-1;++i){h[i]=std::max(1e-12,static_cast<double>(x[i+1])-static_cast<double>(x[i]));delta[i]=(static_cast<double>(y[i+1])-static_cast<double>(y[i]))/h[i];}if(n==2)return{static_cast<float>(delta[0]),static_cast<float>(delta[0])};for(int k=1;k<n-1;++k){if(delta[k-1]<=0||delta[k]<=0)d[k]=0;else{double w1=2*h[k]+h[k-1],w2=h[k]+2*h[k-1];d[k]=(w1+w2)/(w1/delta[k-1]+w2/delta[k]);}}double d0=((2*h[0]+h[1])*delta[0]-h[0]*delta[1])/(h[0]+h[1]);if(d0*delta[0]<=0)d0=0;else if(delta[0]*delta[1]<0&&std::abs(d0)>std::abs(3*delta[0]))d0=3*delta[0];d[0]=d0;double dn=((2*h[n-2]+h[n-3])*delta[n-2]-h[n-2]*delta[n-3])/(h[n-2]+h[n-3]);if(dn*delta[n-2]<=0)dn=0;else if(delta[n-2]*delta[n-3]<0&&std::abs(dn)>std::abs(3*delta[n-2]))dn=3*delta[n-2];d[n-1]=dn;std::vector<float>o(n);for(int i=0;i<n;++i)o[i]=static_cast<float>(d[i]);return o;}

float pchipEval(const std::vector<float>&x,const std::vector<float>&y,const std::vector<float>&m,float v){if(v<=x.front())return y.front();if(v>=x.back())return y.back();auto it=std::upper_bound(x.begin(),x.end(),v);int i=std::max(0,static_cast<int>(it-x.begin())-1);i=std::min(i,static_cast<int>(x.size())-2);float h=std::max(1e-6f,x[i+1]-x[i]),t=clampf((v-x[i])/h,0,1),t2=t*t,t3=t2*t;return clampf((2*t3-3*t2+1)*y[i]+(t3-2*t2+t)*h*m[i]+(-2*t3+3*t2)*y[i+1]+(t3-t2)*h*m[i+1],0,100);}

std::vector<float> buildToneLut(const cv::Mat& L){
    ToneSignature sig=toneSignature(L);auto params=modelParams(sig);const double ps[10]={.5,10,25,30,50,70,75,90,95,99.5};double q[10];std::vector<float> toneValues;toneValues.reserve(L.total());for(int yy=0;yy<L.rows;++yy){const float*pp=L.ptr<float>(yy);for(int xx=0;xx<L.cols;++xx)if(std::isfinite(pp[xx]))toneValues.push_back(clampf(pp[xx],0,100));}const std::vector<double> tonePercentiles=npcompat::percentilesVectorQ64(toneValues,ps,10);for(int i=0;i<10;++i)q[i]=tonePercentiles[static_cast<size_t>(i)];std::array<double,7> src{q[0],q[1],q[3],q[4],q[5],q[7],q[9]};std::array<double,6>w{};for(int i=0;i<6;++i)w[i]=src[i+1]-src[i];double floor=tone_model::kConfig[3];std::array<double,6>tw{};for(int i=0;i<6;++i)tw[i]=std::max((w[i]+floor)*std::exp(params[i+1])-floor,.02);std::array<double,7>target{};target[3]=src[3]+params[0];target[2]=target[3]-tw[2];target[1]=target[2]-tw[1];target[0]=target[1]-tw[0];target[4]=target[3]+tw[3];target[5]=target[4]+tw[4];target[6]=target[5]+tw[5];double effective=.72*q[8]+.28*q[9],wm=1.0-smoothstep(74.0f,91.0f,static_cast<float>(effective)),plate=q[8]-q[7],tail=q[9]-q[8];double wr=clampf(static_cast<float>(wm*(.40+.30*(1-smoothstep(2.2f,6.2f,static_cast<float>(plate)))+.30*(1-smoothstep(3.0f,8.5f,static_cast<float>(tail))))),0,1);if(wr>1e-6){double push=clampf(static_cast<float>(wr*(.95+.022*std::max<double>(q[7]-q[4],0))),0,3.8f);target[4]+=.10*push;target[5]+=.28*push+1.20*wr;target[6]+=.62*push+3.80*wr;target[5]=std::max(target[5],target[4]+1);target[6]=std::max(target[6],target[5]+1.4);}
    std::vector<float>x(9),y(9);x[0]=0;y[0]=0;for(int i=0;i<7;++i){x[i+1]=static_cast<float>(src[i]);y[i+1]=static_cast<float>(target[i]);}x[8]=100;y[8]=100;for(int i=1;i<9;++i)x[i]=std::max(x[i],x[i-1]+1e-3f);x[8]=100;for(int i=7;i>=0;--i)x[i]=std::min(x[i],x[i+1]-1e-3f);x[0]=0;const float lower[8]={.18f,.30f,.35f,.35f,.35f+.05f*static_cast<float>(wr),.38f+.10f*static_cast<float>(wr),.34f+.14f*static_cast<float>(wr),.18f};const float upper[8]={3,2.4f,2.2f,2.2f,2.2f,2.2f,2.4f,3};y[0]=0;y[8]=100;for(int iter=0;iter<16;++iter){auto prev=y;for(int i=1;i<8;++i){float h=std::max(1e-6f,x[i]-x[i-1]);y[i]=clampf(y[i],y[i-1]+lower[i-1]*h,y[i-1]+upper[i-1]*h);}for(int i=7;i>0;--i){float h=std::max(1e-6f,x[i+1]-x[i]);y[i]=clampf(y[i],y[i+1]-upper[i]*h,y[i+1]-lower[i]*h);}y[0]=0;y[8]=100;float md=0;for(int i=0;i<9;++i)md=std::max(md,std::abs(y[i]-prev[i]));if(md<1e-5f)break;}auto slopes=pchipSlopes(x,y);std::vector<float>lut(4096);for(size_t i=0;i<lut.size();++i){const float g=static_cast<float>(100.0*static_cast<double>(i)/static_cast<double>(lut.size()-1));lut[i]=pchipEval(x,y,slopes,g);}return lut;
}

float lutInterp(const std::vector<float>&lut,float x){float z=clampf(x,0,100)*(static_cast<float>(lut.size()-1)/100.0f);int i=std::min(static_cast<int>(lut.size())-2,std::max(0,static_cast<int>(std::floor(z))));float f=z-i;return lut[static_cast<size_t>(i)]+(lut[static_cast<size_t>(i+1)]-lut[static_cast<size_t>(i)])*f;}

cv::Mat applyTone(const cv::Mat& L,const std::vector<float>&lut,Backend /*backend*/,bool&openclUsed){
    // Python V13 _arch_apply_tone_target is a guided structural-L owner.
    // No Gaussian two-scale approximation is legal in the golden-first path.
    openclUsed=false;
    return v2::applyArchToneTarget(L,lut);
}



struct Pcg64Numpy240816 {
    std::uint64_t hi=0x1f3f5d7b0c44ac47ULL, lo=0xe68b3f24ca85c7b1ULL;
    static void mul64(std::uint64_t a,std::uint64_t b,std::uint64_t& high,std::uint64_t& low){
        const std::uint64_t a0=static_cast<std::uint32_t>(a), a1=a>>32, b0=static_cast<std::uint32_t>(b), b1=b>>32;
        const std::uint64_t p00=a0*b0,p01=a0*b1,p10=a1*b0,p11=a1*b1;
        const std::uint64_t mid=(p00>>32)+static_cast<std::uint32_t>(p01)+static_cast<std::uint32_t>(p10);
        low=(p00&0xffffffffULL)|(mid<<32); high=p11+(p01>>32)+(p10>>32)+(mid>>32);
    }
    std::uint64_t raw(){
        constexpr std::uint64_t ml=0x4385df649fccf645ULL,mh=0x2360ed051fc65da4ULL;
        constexpr std::uint64_t il=0xfeb94683c3053925ULL,ih=0x2023c89c6d761dc7ULL;
        std::uint64_t hll,ll;mul64(lo,ml,hll,ll);
        const std::uint64_t cross1=lo*mh,cross2=hi*ml;
        std::uint64_t nh=hll+cross1+cross2, nl=ll+il; if(nl<ll)++nh; nh+=ih; lo=nl;hi=nh;
        const std::uint64_t x=hi^lo; const unsigned rot=static_cast<unsigned>(hi>>58);
        return (x>>rot)|(x<<((-rot)&63));
    }
    std::uint32_t cache=0; bool have=false;
    std::uint32_t u32(){if(have){have=false;return cache;}const std::uint64_t r=raw();cache=static_cast<std::uint32_t>(r>>32);have=true;return static_cast<std::uint32_t>(r);}
    float f32(){return static_cast<float>(u32()>>8)*(1.0f/16777216.0f);}
};

struct ToneBandingMeta{float q70=70,q90=90,q995=99.5f,risk=0,amp=0;bool recommend=false;};
ToneBandingMeta toneBandingGuard(std::vector<float>&lut,const cv::Mat&L,bool is8bit){
    ToneBandingMeta m;if(!is8bit)return m;if(toneExactAnchorAuthoritative(L))return m;std::vector<float>v;v.reserve(L.total());for(int y=0;y<L.rows;++y){const float*p=L.ptr<float>(y);for(int x=0;x<L.cols;++x)if(std::isfinite(p[x]))v.push_back(clampf(p[x],0,100));}if(v.empty())return m;
    const float q70=percentileVector(v,70),q90=percentileVector(v,90),q95=percentileVector(v,95),q995=percentileVector(v,99.5);m.q70=q70;m.q90=q90;m.q995=q995;
    auto interp=[&](float x){float z=clampf(x,0,100)*(static_cast<float>(lut.size()-1)/100.0f);int i=std::min(static_cast<int>(lut.size())-2,std::max(0,static_cast<int>(std::floor(z))));float f=z-i;return lut[i]+(lut[i+1]-lut[i])*f;};
    const float upper=std::max(0.0f,q995-q90),srcSpan=std::max(q90-q70,1e-4f),y70=interp(q70),y90=interp(q90),slope=(y90-y70)/srcSpan;
    const float effective=.72f*q95+.28f*q995,whiteMissing=1.0f-smoothstep(74,91,effective),plate=q95-q90,tail=q995-q95;
    const float whiteRebuild=clampf(whiteMissing*(.40f+.30f*(1-smoothstep(2.2f,6.2f,plate))+.30f*(1-smoothstep(3.0f,8.5f,tail))),0,1);
    float risk=(1-smoothstep(.18f,1.20f,upper))*smoothstep(72,88,q90)*(.35f+.65f*smoothstep(1.04f,1.22f,slope));if(whiteRebuild>1e-6f)risk*=clampf(1-.82f*whiteRebuild,.18f,1);m.risk=clampf(risk,0,1);m.recommend=m.risk>.20f;m.amp=.10f+.16f*m.risk;if(m.risk<.10f)return m;
    const float cap=1.04f+.06f*(1-m.risk),y90cap=y70+cap*srcSpan,reduce=std::max(0.0f,y90-y90cap);if(reduce<.03f)return m;
    float prev=0;for(std::size_t i=0;i<lut.size();++i){const float g=100.0f*static_cast<float>(i)/static_cast<float>(lut.size()-1);const float t=smoothstep(q70,std::max(q90,q70+2.0f),g),hold=1-.22f*smoothstep(q90,std::min(100.0f,std::max(q995,q90+1.0f)+3.0f),g);float x=std::max(g,lut[i]-reduce*t*hold*m.risk);x=std::max(x,prev);lut[i]=x;prev=x;}return m;
}

void applyToneDither(const cv::Mat&sourceL,cv::Mat&mappedL,const ToneBandingMeta&m,bool is8bit){
    if(!is8bit||!m.recommend||m.risk<.10f||m.amp<=0)return;cv::Mat gx,gy,grad,low,hf,hf2,tex,w(mappedL.size(),CV_32F),noise(mappedL.size(),CV_32F);
    cv::Sobel(sourceL,gx,CV_32F,1,0,3,0.125,0,cv::BORDER_DEFAULT);cv::Sobel(sourceL,gy,CV_32F,0,1,3,0.125,0,cv::BORDER_DEFAULT);cv::magnitude(gx,gy,grad);cv::GaussianBlur(sourceL,low,cv::Size(),1.25);hf=sourceL-low;hf2=hf.mul(hf);cv::GaussianBlur(hf2,tex,cv::Size(),1.8);cv::sqrt(tex+1e-6f,tex);
    Pcg64Numpy240816 rng;for(int y=0;y<noise.rows;++y){float*n=noise.ptr<float>(y);for(int x=0;x<noise.cols;++x)n[x]=rng.f32()-.5f;}cv::Mat nlow;cv::GaussianBlur(noise,nlow,cv::Size(),.75);noise-=nlow;
    std::vector<float>av;av.reserve(noise.total());for(int y=0;y<noise.rows;++y){const float*n=noise.ptr<float>(y);for(int x=0;x<noise.cols;++x)av.push_back(std::abs(n[x]));}const float p995=std::max(percentileVector(av,99.5),1e-6f);
    cv::parallel_for_(cv::Range(0,mappedL.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){const float*s=sourceL.ptr<float>(y),*g=grad.ptr<float>(y),*t=tex.ptr<float>(y),*n=noise.ptr<float>(y);float*o=mappedL.ptr<float>(y);for(int x=0;x<mappedL.cols;++x){const float smooth=(1-smoothstep(.10f,.75f,g[x]))*(1-smoothstep(.10f,.65f,t[x]));const float tonal=smoothstep(std::max(45.0f,m.q70-6.0f),std::max(m.q70+1.0f,m.q90),s[x])*(1-smoothstep(98,100,o[x]));const float ww=clampf(smooth*tonal*m.risk,0,1),nn=clampf(n[x]/p995,-1,1);o[x]=clampf(o[x]+nn*m.amp*ww,0,100);}}});
}


struct AbLuts { std::vector<float> da, db; };

cv::Mat colorRestoreProxy(const cv::Mat& rgb,const ColorAnalysis& c,const cv::Mat* labHint=nullptr){
    const float g=c.global_cast_conf,s=c.split_tone_conf;
    if(c.tonal_global_promoted)return tonalGlobalRestoreExact(rgb,c);
    if(c.branch=="global_split_blend"){
        cv::Mat rg=globalCastRestore(rgb,g),rs=splitToneRestore(rgb,s);cv::Mat l0=rgbToLab(rgb),lg=rgbToLab(rg),ls=rgbToLab(rs),o=l0.clone();const float wg=g/(g+s+1e-8f),ws=1.0f-wg;
        cv::parallel_for_(cv::Range(0,o.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){const cv::Vec3f*p0=l0.ptr<cv::Vec3f>(y),*pg=lg.ptr<cv::Vec3f>(y),*ps=ls.ptr<cv::Vec3f>(y);cv::Vec3f*po=o.ptr<cv::Vec3f>(y);for(int x=0;x<o.cols;++x){po[x][1]=p0[x][1]+wg*(pg[x][1]-p0[x][1])+ws*(ps[x][1]-p0[x][1]);po[x][2]=p0[x][2]+wg*(pg[x][2]-p0[x][2])+ws*(ps[x][2]-p0[x][2]);}}});return labToRgb(o);
    }
    if(c.branch=="global_cast")return globalCastRestore(rgb,g,labHint);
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

struct DensityMeta {
    float boost=0.0f;
    float start=28.0f;
    float zero=58.0f;
    float ca=0.0f;
    float cb=0.0f;
    bool use_cast_ref=false;
};

cv::Mat skinProtectMask(const cv::Mat& lab) {
    CV_Assert(lab.type()==CV_32FC3);
    const cv::Mat rgb=labToRgb(lab);
    cv::Mat raw(lab.rows,lab.cols,CV_32F);
    cv::parallel_for_(cv::Range(0,lab.rows),[&](const cv::Range&r){
        for(int y=r.start;y<r.end;++y){
            const cv::Vec3f* lp=lab.ptr<cv::Vec3f>(y);
            const cv::Vec3f* rp=rgb.ptr<cv::Vec3f>(y);
            float* op=raw.ptr<float>(y);
            for(int x=0;x<lab.cols;++x){
                const float L=lp[x][0]*0.01f, a=lp[x][1], b=lp[x][2], C=std::hypot(a,b);
                const float R=rp[x][0]*255.0f, G=rp[x][1]*255.0f, B=rp[x][2]*255.0f;
                const float Cb=128.0f-0.168736f*R-0.331264f*G+0.5f*B;
                const float Cr=128.0f+0.5f*R-0.418688f*G-0.081312f*B;
                float ycc=smoothstep(147.0f,165.0f,Cr)*(1.0f-smoothstep(190.0f,210.0f,Cr));
                ycc*=smoothstep(72.0f,92.0f,Cb)*(1.0f-smoothstep(126.0f,142.0f,Cb));
                float labm=smoothstep(2.5f,13.0f,a)*smoothstep(4.0f,18.0f,b);
                labm*=1.0f-smoothstep(24.0f,40.0f,C);
                labm*=smoothstep(0.12f,0.32f,L)*(1.0f-smoothstep(0.86f,0.96f,L));
                op[x]=std::max(0.92f*ycc,0.72f*labm);
            }
        }
    });
    cv::Mat out;
    cv::GaussianBlur(raw,out,cv::Size(),1.6,1.6,cv::BORDER_DEFAULT);
    cv::min(out,1.0,out); cv::max(out,0.0,out);
    return out;
}


struct ArtifactRepairStats {
    bool run_color = false;
    bool suppressed_by_lowfreq_lock = false;
    float proxy_rgb_p95_delta = 0.0f;
    float smooth_mask_mean = 0.0f;
    float correction_field_residual_p95 = 0.0f;
    float repair_weight_mean = 0.0f;
    float repair_weight_p95 = 0.0f;
};

cv::Mat gradientMagnitude3x3(const cv::Mat& x) {
    cv::Mat gx, gy, mag;
    cv::Sobel(x, gx, CV_32F, 1, 0, 3, 0.125, 0.0, cv::BORDER_DEFAULT);
    cv::Sobel(x, gy, CV_32F, 0, 1, 3, 0.125, 0.0, cv::BORDER_DEFAULT);
    cv::magnitude(gx, gy, mag);
    return mag;
}

float percentileMatAbsDiff95(const cv::Mat& a, const cv::Mat& b) {
    CV_Assert(a.type()==CV_32FC3 && b.type()==CV_32FC3 && a.size()==b.size());
    std::vector<float> v; v.reserve(a.total()*3u);
    for(int y=0;y<a.rows;++y){
        const cv::Vec3f* pa=a.ptr<cv::Vec3f>(y); const cv::Vec3f* pb=b.ptr<cv::Vec3f>(y);
        for(int x=0;x<a.cols;++x) for(int c=0;c<3;++c) v.push_back(std::abs(pa[x][c]-pb[x][c]));
    }
    return percentileVector(std::move(v),95.0);
}

void correctionMagnitudePercentiles(const cv::Mat& dab, float& p80, float& p95) {
    std::vector<float> v; v.reserve(dab.total());
    if(dab.type()==CV_32FC2){
        for(int y=0;y<dab.rows;++y){const cv::Vec2f* p=dab.ptr<cv::Vec2f>(y);for(int x=0;x<dab.cols;++x)v.push_back(std::hypot(p[x][0],p[x][1]));}
    }else{
        CV_Assert(dab.type()==CV_32FC3);
        for(int y=0;y<dab.rows;++y){const cv::Vec3f* p=dab.ptr<cv::Vec3f>(y);for(int x=0;x<dab.cols;++x)v.push_back(std::hypot(p[x][1],p[x][2]));}
    }
    p80=percentileVector(v,80.0); p95=percentileVector(std::move(v),95.0);
}

void labAbDeltaMagnitudePercentiles(const cv::Mat& sourceLab,const cv::Mat& currentLab,float& p80,float& p95){
    CV_Assert(sourceLab.type()==CV_32FC3&&currentLab.type()==CV_32FC3&&sourceLab.size()==currentLab.size());
    std::vector<float> v;v.reserve(sourceLab.total());
    for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f*s=sourceLab.ptr<cv::Vec3f>(y),*c=currentLab.ptr<cv::Vec3f>(y);for(int x=0;x<sourceLab.cols;++x)v.push_back(std::hypot(c[x][1]-s[x][1],c[x][2]-s[x][2]));}
    p80=percentileVector(v,80.0);p95=percentileVector(std::move(v),95.0);
}


cv::Mat repairColorArtifactsCorrectionField(const cv::Mat& sourceRgb, const cv::Mat& processedRgb,
                                             ArtifactRepairStats* stats=nullptr) {
    CV_Assert(sourceRgb.type()==CV_32FC3 && processedRgb.type()==CV_32FC3 && sourceRgb.size()==processedRgb.size());
    cv::Mat src,proc; cv::min(sourceRgb,1.0,src);cv::max(src,0.0,src);cv::min(processedRgb,1.0,proc);cv::max(proc,0.0,proc);
    const cv::Mat sl=rgbToLab(src), pl=rgbToLab(proc);
    std::vector<cv::Mat> sc,pc; cv::split(sl,sc);cv::split(pl,pc);
    const cv::Mat& L0=sc[0]; const cv::Mat& a0=sc[1]; const cv::Mat& b0=sc[2];
    cv::Mat da=pc[1]-a0, db=pc[2]-b0, corrMag;cv::magnitude(da,db,corrMag);
    const float minSide=static_cast<float>(std::min(sl.rows,sl.cols));
    const cv::Mat gL=gradientMagnitude3x3(L0), ga=gradientMagnitude3x3(a0), gb=gradientMagnitude3x3(b0);
    cv::Mat gAB;cv::magnitude(ga,gb,gAB);
    cv::Mat lowL,hf,hf2,hfRms;cv::GaussianBlur(L0,lowL,cv::Size(),1.25);hf=L0-lowL;hf2=hf.mul(hf);cv::GaussianBlur(hf2,hf2,cv::Size(),1.8);hf2+=1e-6f;cv::sqrt(hf2,hfRms);
    cv::Mat smoothSurf(sl.size(),CV_32F), edgeSeed(sl.size(),CV_8U);
    cv::parallel_for_(cv::Range(0,sl.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){const float*gl=gL.ptr<float>(y),*gab=gAB.ptr<float>(y),*hr=hfRms.ptr<float>(y);float*ss=smoothSurf.ptr<float>(y);uchar*es=edgeSeed.ptr<uchar>(y);for(int x=0;x<sl.cols;++x){ss[x]=clampf((1-smoothstep(.85f,3.10f,gl[x]))*(1-smoothstep(.80f,2.80f,gab[x]))*(1-smoothstep(1.05f,3.10f,hr[x])),0,1);es[x]=(gl[x]>1.8f||gab[x]>1.6f)?255:0;}}});
    const int edgeRadius=std::clamp(static_cast<int>(npcompat::roundEven(static_cast<double>(minSide)*.0030)),4,9), k=2*edgeRadius+1;cv::Mat edgeDil,edgeKeep;cv::dilate(edgeSeed,edgeDil,cv::getStructuringElement(cv::MORPH_ELLIPSE,cv::Size(k,k)));edgeDil.convertTo(edgeKeep,CV_32F,-1.0/255.0,1.0);
    const float sigma1=clampf(minSide*.0046f,3.2f,8.0f), sigma2=clampf(minSide*.0105f,7.0f,18.0f);
    cv::Mat da1,db1,da2,db2;cv::GaussianBlur(da,da1,cv::Size(),sigma1);cv::GaussianBlur(db,db1,cv::Size(),sigma1);cv::GaussianBlur(da,da2,cv::Size(),sigma2);cv::GaussianBlur(db,db2,cv::Size(),sigma2);
    cv::Mat r1a=da-da1,r1b=db-db1,r2a=da-da2,r2b=db-db2,r1,r2;cv::magnitude(r1a,r1b,r1);cv::magnitude(r2a,r2b,r2);
    cv::Mat weight(sl.size(),CV_32F),daNew(sl.size(),CV_32F),dbNew(sl.size(),CV_32F);std::vector<float> residual;residual.reserve(sl.total());
    double smoothSum=0,weightSum=0;std::vector<float>wv;wv.reserve(sl.total());
    for(int y=0;y<sl.rows;++y){const float*ss=smoothSurf.ptr<float>(y),*ek=edgeKeep.ptr<float>(y),*cm=corrMag.ptr<float>(y),*pda=da.ptr<float>(y),*pdb=db.ptr<float>(y),*pda1=da1.ptr<float>(y),*pdb1=db1.ptr<float>(y),*pda2=da2.ptr<float>(y),*pdb2=db2.ptr<float>(y),*pr1=r1.ptr<float>(y),*pr2=r2.ptr<float>(y);float*ww=weight.ptr<float>(y),*ona=daNew.ptr<float>(y),*onb=dbNew.ptr<float>(y);for(int x=0;x<sl.cols;++x){const float defect=std::max(smoothstep(.16f,1.10f,pr1[x]),.72f*smoothstep(.30f,1.90f,pr2[x]));const float gate=.44f+.56f*smoothstep(1.2f,8.0f,cm[x]);const float w=clampf(.96f*ss[x]*ek[x]*defect*gate,0,.92f);const float bp=.52f*smoothstep(.60f,2.20f,pr2[x]);const float dra=pda1[x]*(1-bp)+pda2[x]*bp,drb=pdb1[x]*(1-bp)+pdb2[x]*bp;ww[x]=w;ona[x]=pda[x]+(dra-pda[x])*w;onb[x]=pdb[x]+(drb-pdb[x])*w;smoothSum+=ss[x];weightSum+=w;wv.push_back(w);residual.push_back(std::max(pr1[x],.72f*pr2[x]));}}
    cv::Mat out=pl.clone();std::vector<cv::Mat> oc;cv::split(out,oc);oc[1]=a0+daNew;oc[2]=b0+dbNew;cv::merge(oc,out);
    for(int y=0;y<out.rows;++y){const cv::Vec3f* before=pl.ptr<cv::Vec3f>(y);cv::Vec3f* q=out.ptr<cv::Vec3f>(y);for(int x=0;x<out.cols;++x){const float cb=std::hypot(before[x][1],before[x][2]),ca=std::hypot(q[x][1],q[x][2]);if(cb<14.0f){const float cap=cb+(.35f+.025f*cb);if(ca>cap&&ca>1e-6f){const float sca=cap/ca;q[x][1]*=sca;q[x][2]*=sca;}}}}
    cv::Mat rgb=labToRgb(out);
    if(stats){const float n=static_cast<float>(std::max<size_t>(1,sl.total()));stats->smooth_mask_mean=static_cast<float>(smoothSum/n);stats->repair_weight_mean=static_cast<float>(weightSum/n);stats->repair_weight_p95=percentileVector(std::move(wv),95.0);stats->correction_field_residual_p95=percentileVector(std::move(residual),95.0);}
    return rgb;
}

ArtifactRepairStats probeArtifactRepair(const cv::Mat& sourceRgb,const cv::Mat& baseRgb,const ColorAnalysis& c){
    ArtifactRepairStats m;const cv::Mat sp=makeProxy(sourceRgb,640),bp=makeProxy(baseRgb,640);ArtifactRepairStats ps;const cv::Mat fixed=repairColorArtifactsCorrectionField(sp,bp,&ps);m=ps;m.proxy_rgb_p95_delta=percentileMatAbsDiff95(fixed,bp);
    const bool wbStrong=c.wb_applied_mag_p80>=2.0f||c.wb_applied_mag_p95>=3.5f||c.field_mag>=10.0f||c.severe_cast_score>=.72f;
    const bool defect=m.correction_field_residual_p95>=.55f||m.proxy_rgb_p95_delta>=.0025f;
    m.run_color=(wbStrong&&defect&&m.smooth_mask_mean>=.08f)||m.proxy_rgb_p95_delta>=.0100f;
    if(c.global_cast_lowfreq_field_lock&&m.run_color){m.run_color=false;m.suppressed_by_lowfreq_lock=true;}
    return m;
}


struct DaySkyContext {
    bool active=false;
    float anchor_cov=0.0f;
    float top_blue_cov=0.0f;
    float anchor_span=0.0f;
    float sky_L=0.0f;
    float sky_S=0.0f;
    float sky_C=0.0f;
    float top_texture_std=1.0f;
};

cv::Mat sharedVividBlueWbMask(const cv::Mat& lab) {
    CV_Assert(lab.type()==CV_32FC3);
    const cv::Mat rgb=labToRgb(lab);
    cv::Mat hsv; cv::cvtColor(rgb,hsv,cv::COLOR_RGB2HSV);
    std::vector<cv::Mat> hc; cv::split(hsv,hc);
    cv::Mat c(hsv.rows,hsv.cols,CV_32F), ss(hsv.rows,hsv.cols,CV_32F);
    cv::parallel_for_(cv::Range(0,hsv.rows),[&](const cv::Range& r){
        for(int y=r.start;y<r.end;++y){
            const float* hp=hc[0].ptr<float>(y);float* cp=c.ptr<float>(y);float* sp=ss.ptr<float>(y);
            for(int x=0;x<hsv.cols;++x){const float rad=deg2rad(hp[x]);cp[x]=std::cos(rad);sp[x]=std::sin(rad);}
        }
    });
    cv::Mat cb,sb;cv::GaussianBlur(c,cb,cv::Size(),3.5,3.5,cv::BORDER_DEFAULT);cv::GaussianBlur(ss,sb,cv::Size(),3.5,3.5,cv::BORDER_DEFAULT);
    cv::Mat raw(hsv.rows,hsv.cols,CV_32F);
    cv::parallel_for_(cv::Range(0,hsv.rows),[&](const cv::Range& r){
        for(int y=r.start;y<r.end;++y){
            const float* hp=hc[0].ptr<float>(y);const float* satp=hc[1].ptr<float>(y);const float* vp=hc[2].ptr<float>(y);
            const float* cbp=cb.ptr<float>(y);const float* sbp=sb.ptr<float>(y);float* op=raw.ptr<float>(y);
            for(int x=0;x<hsv.cols;++x){
                const float coh=std::hypot(cbp[x],sbp[x]);
                const float blueDist=std::min(std::abs(hp[x]-220.0f),std::abs(hp[x]-240.0f));
                const float blue=1.0f-smoothstep(24.0f,62.0f,blueDist);
                const float sat=smoothstep(0.34f,0.62f,satp[x]);
                const float val=smoothstep(0.18f,0.38f,vp[x]);
                op[x]=clampf(blue*sat*val*smoothstep(0.80f,0.95f,coh),0.0f,1.0f);
            }
        }
    });
    cv::GaussianBlur(raw,raw,cv::Size(),2.0,2.0,cv::BORDER_DEFAULT);cv::min(raw,1.0,raw);cv::max(raw,0.0,raw);return raw;
}

DaySkyContext analyzeDaytimeBlueSky(const cv::Mat& lab) {
    DaySkyContext o; CV_Assert(lab.type()==CV_32FC3); const int H=lab.rows,W=lab.cols;if(H<=0||W<=0)return o;
    const cv::Mat rgb=labToRgb(lab);cv::Mat hsv;cv::cvtColor(rgb,hsv,cv::COLOR_RGB2HSV);std::vector<cv::Mat> hv;cv::split(hsv,hv);
    const cv::Mat blue=sharedVividBlueWbMask(lab);double maxBlue=0.0;cv::minMaxLoc(blue,nullptr,&maxBlue);if(maxBlue<0.08)return o;
    cv::Mat bw;cv::threshold(blue,bw,0.08,1.0,cv::THRESH_BINARY);bw.convertTo(bw,CV_8U);
    const int rr=std::max(1,static_cast<int>(npcompat::roundEven(.0015*std::min(H,W)))),ks=2*rr+1;
    cv::morphologyEx(bw,bw,cv::MORPH_CLOSE,cv::Mat::ones(ks,ks,CV_8U));
    cv::Mat labels,stats,centroids;const int n=cv::connectedComponentsWithStats(bw,labels,stats,centroids,8,CV_32S);
    cv::Mat keep=cv::Mat::zeros(H,W,CV_8U);std::vector<std::pair<float,float>> spans;const int topLimit=std::max(2,static_cast<int>(npcompat::roundEven(.035*H)));
    for(int ci=1;ci<n;++ci){const int y0=stats.at<int>(ci,cv::CC_STAT_TOP),x0=stats.at<int>(ci,cv::CC_STAT_LEFT),cw=stats.at<int>(ci,cv::CC_STAT_WIDTH),ch=stats.at<int>(ci,cv::CC_STAT_HEIGHT),areaN=stats.at<int>(ci,cv::CC_STAT_AREA);const float area=static_cast<float>(areaN)/std::max(1,H*W),width=static_cast<float>(cw)/std::max(1,W),height=static_cast<float>(ch)/std::max(1,H);if(y0<=topLimit&&area>=.012f&&width>=.18f&&height>=.08f){for(int y=0;y<H;++y){const int* lp=labels.ptr<int>(y);unsigned char* kp=keep.ptr<unsigned char>(y);for(int x=0;x<W;++x)if(lp[x]==ci)kp[x]=1;}spans.emplace_back(static_cast<float>(x0)/W,static_cast<float>(x0+cw)/W);}}
    if(spans.empty())return o;
    cv::Mat anchor;keep.convertTo(anchor,CV_32F);cv::GaussianBlur(anchor,anchor,cv::Size(),2.0,2.0,cv::BORDER_DEFAULT);
    std::vector<float> Ls,Ss,Cs,tex;uint64_t coreN=0,topBlueN=0;const int topH=std::max(1,static_cast<int>(npcompat::roundEven(.10*H)));
    cv::Mat gray,mu,mu2,var,stdm;cv::cvtColor(rgb,gray,cv::COLOR_RGB2GRAY);cv::GaussianBlur(gray,mu,cv::Size(),2.2,2.2,cv::BORDER_DEFAULT);cv::GaussianBlur(gray.mul(gray),mu2,cv::Size(),2.2,2.2,cv::BORDER_DEFAULT);cv::max(mu2-mu.mul(mu),0.0,var);cv::sqrt(var,stdm);
    const int texY=static_cast<int>(npcompat::roundEven(.28*H));
    for(int y=0;y<H;++y){const cv::Vec3f* lp=lab.ptr<cv::Vec3f>(y);const float* ap=anchor.ptr<float>(y);const float* bp=blue.ptr<float>(y);const float* sp=hv[1].ptr<float>(y);const float* tp=stdm.ptr<float>(y);for(int x=0;x<W;++x){if(y<topH&&bp[x]>.08f)++topBlueN;if(ap[x]>.20f){++coreN;Ls.push_back(lp[x][0]);Ss.push_back(sp[x]);Cs.push_back(std::hypot(lp[x][1],lp[x][2]));if(y<texY)tex.push_back(tp[x]);}}}
    if(coreN==0)return o;o.anchor_cov=static_cast<float>(coreN)/std::max(1,H*W);o.top_blue_cov=static_cast<float>(topBlueN)/std::max(1,topH*W);float xmin=1.0f,xmax=0.0f;for(auto q:spans){xmin=std::min(xmin,q.first);xmax=std::max(xmax,q.second);}o.anchor_span=clampf(xmax-xmin,0,1);o.sky_L=percentileVector(Ls,50);o.sky_S=percentileVector(Ss,50);o.sky_C=percentileVector(Cs,50);o.top_texture_std=tex.empty()?1.0f:percentileVector(tex,50);
    o.active=o.anchor_cov>=.055f&&o.top_blue_cov>=.30f&&o.anchor_span>=.48f&&o.sky_L>=50.0f&&o.sky_S>=.24f&&o.sky_C>=16.0f&&o.top_texture_std<=.024f;return o;
}

bool healthyLumaFieldForDaySky(const cv::Mat& lab) {
    std::vector<float> v;v.reserve(lab.total());uint64_t lo=0,hi=0;for(int y=0;y<lab.rows;++y){const cv::Vec3f* p=lab.ptr<cv::Vec3f>(y);for(int x=0;x<lab.cols;++x){const float L=p[x][0];v.push_back(L);lo+=(L<=1.0f);hi+=(L>=99.0f);}}
    if(v.empty())return false;const float q005=percentileVector(v,.5),q10=percentileVector(v,10),q50=percentileVector(v,50),q90=percentileVector(v,90),q995=percentileVector(v,99.5);const float dark=q10-q005,bright=q995-q90,span=q995-q005,den=static_cast<float>(v.size());return span>=66.0f&&dark>=8.0f&&bright>=6.0f&&(lo/den)<=.025f&&(hi/den)<=.025f&&q50>=20.0f&&q50<=82.0f;
}

float daySmoothCurveValue(float x,const float* ax,const float* ay,int n) {
    if(x<=ax[0])return ay[0];if(x>=ax[n-1])return ay[n-1];for(int i=0;i<n-1;++i)if(x>ax[i]&&x<ax[i+1]){float t=(x-ax[i])/std::max(ax[i+1]-ax[i],1e-6f);t=t*t*(3-2*t);return ay[i]+(ay[i+1]-ay[i])*t;}return ay[n-1];
}

bool applyDaySkyWbLumaEnvelope(const cv::Mat& sourceLab,cv::Mat& correctedLab,const ColorAnalysis& c,const DaySkyContext& daySky) {
    if(!daySky.active||!healthyLumaFieldForDaySky(sourceLab))return false;const float angle=std::fmod(c.global_angle+360.0f,360.0f),coolDist=hueDiff(angle,270.0f);if(c.branch!="global_cast"||coolDist>58.0f||c.global_cast_conf<.52f||c.global_cast_conf>.90f||c.field_mag<4.0f||c.field_mag>30.0f||c.severe_cast_score>.58f)return false;
    static constexpr float ax[10]={0,10,22,38,62,70,82,90,96,100};static constexpr float ay[10]={.16f,.30f,.66f,.96f,1.00f,.98f,.76f,.43f,.18f,.08f};CV_Assert(sourceLab.type()==CV_32FC3&&correctedLab.type()==CV_32FC3&&sourceLab.size()==correctedLab.size());
    cv::parallel_for_(cv::Range(0,correctedLab.rows),[&](const cv::Range& r){for(int y=r.start;y<r.end;++y){const cv::Vec3f* s=sourceLab.ptr<cv::Vec3f>(y);cv::Vec3f* d=correctedLab.ptr<cv::Vec3f>(y);for(int x=0;x<correctedLab.cols;++x){const float env=daySmoothCurveValue(s[x][0],ax,ay,10);d[x][1]=s[x][1]+(d[x][1]-s[x][1])*env;d[x][2]=s[x][2]+(d[x][2]-s[x][2])*env;}}});return true;
}

bool applyDayBlueHighlightChromaRolloff(const cv::Mat& sourceLab,cv::Mat& rgb,const DaySkyContext& daySky) {
    if(!daySky.active||!healthyLumaFieldForDaySky(sourceLab))return false;static constexpr float ax[10]={0,62,70,78,82,86,90,94,98,100};static constexpr float ay[10]={1.00f,1.00f,.995f,.92f,.72f,.48f,.28f,.16f,.09f,.07f};cv::Mat lab=rgbToLab(rgb);CV_Assert(sourceLab.size()==lab.size());
    cv::parallel_for_(cv::Range(0,lab.rows),[&](const cv::Range& r){for(int y=r.start;y<r.end;++y){const cv::Vec3f* s=sourceLab.ptr<cv::Vec3f>(y);cv::Vec3f* d=lab.ptr<cv::Vec3f>(y);for(int x=0;x<lab.cols;++x){const float sc=daySmoothCurveValue(s[x][0],ax,ay,10);d[x][1]*=sc;d[x][2]*=sc;}}});rgb=labToRgb(lab);return true;
}

struct SceneRenderProfile {
    float richness=0.0f;
    float low_color=1.0f;
    float white_missing=0.0f;
    float body_dark=0.0f;
    float muffled=0.0f;
    float chroma_recovery=0.0f;
};
SceneRenderProfile sceneRenderProfile(const cv::Mat& lab,const ColorAnalysis& c){
    SceneRenderProfile o;
    std::vector<float>L,C; L.reserve(lab.total()); C.reserve(lab.total());
    const bool useCast=(c.branch=="global_cast"&&c.global_cast_conf>0.52f&&c.field_mag>2.0f);
    const float ca=useCast?std::cos(deg2rad(c.global_angle))*c.field_mag:0.0f;
    const float cb=useCast?std::sin(deg2rad(c.global_angle))*c.field_mag:0.0f;
    for(int y=0;y<lab.rows;++y){const cv::Vec3f*p=lab.ptr<cv::Vec3f>(y);for(int x=0;x<lab.cols;++x){
        L.push_back(p[x][0]); C.push_back(std::hypot(p[x][1]-ca,p[x][2]-cb));
    }}
    if(L.empty())return o;
    const float q50=percentileVector(L,50),q75=percentileVector(L,75),q95=percentileVector(L,95),q995=percentileVector(L,99.5);
    const float rc50=percentileVector(C,50),rc75=percentileVector(C,75);
    o.richness=clampf(0.58f*smoothstep(5.0f,17.0f,rc50)+0.42f*smoothstep(8.0f,27.0f,rc75),0.0f,1.0f);
    o.low_color=1.0f-o.richness;
    const float effective=.72f*q95+.28f*q995;
    o.white_missing=1.0f-smoothstep(74.0f,91.0f,effective);
    o.body_dark=1.0f-smoothstep(34.0f,50.0f,q50);
    const float upperDark=1.0f-smoothstep(64.0f,86.0f,q75);
    o.muffled=clampf(o.white_missing*(.52f+.30f*o.body_dark+.18f*upperDark),0.0f,1.0f);
    o.chroma_recovery=clampf(o.muffled*o.low_color,0.0f,1.0f);
    return o;
}

bool applyV65NormalLowChromaVeilSpread(const cv::Mat& sourceLab,cv::Mat& dab,const ColorAnalysis& c,bool enabled){
    CV_Assert(sourceLab.type()==CV_32FC3&&dab.type()==CV_32FC2&&sourceLab.size()==dab.size());
    if(!enabled)return false;
    if(!(c.branch=="none"||c.branch.empty()))return false;
    if(c.global_cast_conf>=.50f||c.split_tone_conf>=.48f)return false;
    const SceneRenderProfile prof=sceneRenderProfile(sourceLab,c);
    const float rawNeed=clampf(prof.low_color*prof.muffled*(.60f+.40f*prof.white_missing),0.0f,1.0f);

    const cv::Mat rgb0=labToRgb(sourceLab);cv::Mat hsv0;cv::cvtColor(rgb0,hsv0,cv::COLOR_RGB2HSV);
    uint64_t vividN=0;double zvr=0.0,zvi=0.0;
    for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);const cv::Vec3f* hp=hsv0.ptr<cv::Vec3f>(y);for(int x=0;x<sourceLab.cols;++x){const float L=sp[x][0]*.01f,H=hp[x][0],S=hp[x][1],V=hp[x][2];if(S>.45f&&V>.08f&&V<.985f&&L>.08f&&L<.95f){++vividN;const float th=deg2rad(H);zvr+=std::cos(th);zvi+=std::sin(th);}}}
    const float total=static_cast<float>(std::max<size_t>(1,sourceLab.total()));
    const float vividCov=static_cast<float>(vividN)/total;float vividFamilyCov=0.0f;
    if(vividN>=128){const float zn=static_cast<float>(std::hypot(zvr,zvi)/std::max<uint64_t>(1,vividN));if(zn>.10f){float hv=rad2deg(std::atan2(static_cast<float>(zvi),static_cast<float>(zvr)));if(hv<0)hv+=360.0f;uint64_t fam=0;for(int y=0;y<hsv0.rows;++y){const cv::Vec3f* hp=hsv0.ptr<cv::Vec3f>(y);const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);for(int x=0;x<hsv0.cols;++x){const float L=sp[x][0]*.01f,H=hp[x][0],S=hp[x][1],V=hp[x][2];const bool vivid=S>.45f&&V>.08f&&V<.985f&&L>.08f&&L<.95f;fam+=vivid&&hueDiff(H,hv)<32.0f;}}vividFamilyCov=static_cast<float>(fam)/total;}}
    const float vividSuppress=clampf(std::max(smoothstep(.12f,.23f,vividCov),smoothstep(.10f,.20f,vividFamilyCov)),0.0f,1.0f);
    const float need=clampf(rawNeed*(1.0f-.98f*vividSuppress),0.0f,1.0f);if(need<.34f)return false;

    cv::Mat curA(sourceLab.size(),CV_32F),curB(sourceLab.size(),CV_32F),C(sourceLab.size(),CV_32F),H(sourceLab.size(),CV_32F);std::vector<float> axisH;axisH.reserve(sourceLab.total()/2);bool relaxedAxis=false;
    for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);const cv::Vec2f* dp=dab.ptr<cv::Vec2f>(y);float* ap=curA.ptr<float>(y),*bp=curB.ptr<float>(y),*cp=C.ptr<float>(y),*hh=H.ptr<float>(y);for(int x=0;x<sourceLab.cols;++x){const float a=sp[x][1]+dp[x][0],b=sp[x][2]+dp[x][1],cc=std::hypot(a,b)+1e-6f;float h=rad2deg(std::atan2(b,a));if(h<0)h+=360.0f;ap[x]=a;bp[x]=b;cp[x]=cc;hh[x]=h;const float L=sp[x][0]*.01f;if(L>.16f&&L<.86f&&cc>3.0f&&cc<30.0f)axisH.push_back(h);}}
    if(axisH.size()<512){relaxedAxis=true;axisH.clear();for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);const float* cp=C.ptr<float>(y),*hh=H.ptr<float>(y);for(int x=0;x<sourceLab.cols;++x){const float L=sp[x][0]*.01f;if(L>.16f&&L<.88f&&cp[x]>2.0f&&cp[x]<36.0f)axisH.push_back(hh[x]);}}}
    if(axisH.size()<128)return false;double zr=0.0,zi=0.0;for(float h:axisH){const float th=deg2rad(h);zr+=std::cos(th);zi+=std::sin(th);}const double zmag=std::hypot(zr,zi)/std::max<size_t>(1,axisH.size());if(zmag<.06)return false;float axis=rad2deg(std::atan2(static_cast<float>(zi),static_cast<float>(zr)));if(axis<0)axis+=360.0f;
    const float th=deg2rad(axis),vx=std::cos(th),vy=std::sin(th),px=-std::sin(th),py=std::cos(th);
    cv::Mat par(sourceLab.size(),CV_32F),perp(sourceLab.size(),CV_32F);std::vector<float> anchorVals;anchorVals.reserve(axisH.size());
    for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);const float* ap=curA.ptr<float>(y),*bp=curB.ptr<float>(y),*cp=C.ptr<float>(y);float* pp=par.ptr<float>(y),*qp=perp.ptr<float>(y);for(int x=0;x<sourceLab.cols;++x){pp[x]=ap[x]*vx+bp[x]*vy;qp[x]=ap[x]*px+bp[x]*py;const float L=sp[x][0]*.01f;if((!relaxedAxis&&L>.16f&&L<.86f&&cp[x]>3.0f&&cp[x]<30.0f)||(relaxedAxis&&L>.16f&&L<.88f&&cp[x]>2.0f&&cp[x]<36.0f))anchorVals.push_back(pp[x]);}}
    if(anchorVals.size()<128)return false;const float anchor=percentileVector(anchorVals,75.0);

    cv::Mat ux(sourceLab.size(),CV_32F),uy(sourceLab.size(),CV_32F);for(int y=0;y<C.rows;++y){const float* ap=curA.ptr<float>(y),*bp=curB.ptr<float>(y),*cp=C.ptr<float>(y);float*xp=ux.ptr<float>(y),*yp=uy.ptr<float>(y);for(int x=0;x<C.cols;++x){xp[x]=ap[x]/cp[x];yp[x]=bp[x]/cp[x];}}
    cv::Mat mux,muy;cv::GaussianBlur(ux,mux,cv::Size(),3.0,3.0,cv::BORDER_DEFAULT);cv::GaussianBlur(uy,muy,cv::Size(),3.0,3.0,cv::BORDER_DEFAULT);
    cv::Mat skin=skinProtectMask(sourceLab),skinHalo;cv::GaussianBlur(skin,skinHalo,cv::Size(),2.4,2.4,cv::BORDER_DEFAULT);cv::Mat w(sourceLab.size(),CV_32F);
    for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);const float* cp=C.ptr<float>(y),*xp=ux.ptr<float>(y),*yp=uy.ptr<float>(y),*mx=mux.ptr<float>(y),*my=muy.ptr<float>(y),*sk=skin.ptr<float>(y),*sh=skinHalo.ptr<float>(y);float*wp=w.ptr<float>(y);for(int x=0;x<sourceLab.cols;++x){const float mn=std::hypot(mx[x],my[x])+1e-6f,coh=(xp[x]*mx[x]+yp[x]*my[x])/mn,L=sp[x][0]*.01f,sg=clampf(std::max(sk[x],.90f*sh[x]),0.0f,1.0f);wp[x]=clampf(smoothstep(.18f,.34f,L)*(1.0f-smoothstep(.76f,.90f,L))*smoothstep(3.0f,7.0f,cp[x])*(1.0f-smoothstep(30.0f,45.0f,cp[x]))*smoothstep(.45f,.90f,coh)*(1.0f-.995f*sg),0.0f,1.0f);}}
    cv::GaussianBlur(w,w,cv::Size(),1.0,1.0,cv::BORDER_DEFAULT);
    const float perpGain=.44f*need,parallelGain=.22f*need;cv::Mat da(sourceLab.size(),CV_32F),db(sourceLab.size(),CV_32F);
    for(int y=0;y<sourceLab.rows;++y){const float* ap=curA.ptr<float>(y),*bp=curB.ptr<float>(y),*cp=C.ptr<float>(y),*hh=H.ptr<float>(y),*pp=par.ptr<float>(y),*qp=perp.ptr<float>(y),*wp=w.ptr<float>(y);float*oa=da.ptr<float>(y),*ob=db.ptr<float>(y);for(int x=0;x<sourceLab.cols;++x){const float perp2=qp[x]*(1.0f+perpGain*wp[x]);const float par2=pp[x]+(pp[x]-anchor)*(parallelGain*wp[x]);float a2=par2*vx+perp2*px,b2=par2*vy+perp2*py;const float C2=std::hypot(a2,b2)+1e-6f,lowc=1.0f-smoothstep(7.0f,18.0f,C2),dang=hueDiff(hh[x],axis),opp=smoothstep(135.0f,165.0f,dang)*(1.0f-smoothstep(14.0f,26.0f,C2)),rg=need*wp[x]*(.16f+.15f*lowc+.22f*opp),rs=(C2*(1.0f+rg))/C2;a2*=rs;b2*=rs;float xa=a2-ap[x],xb=b2-bp[x],dm=std::hypot(xa,xb)+1e-6f,sc=std::min(1.0f,7.0f/dm);oa[x]=xa*sc;ob[x]=xb*sc;}}
    cv::GaussianBlur(da,da,cv::Size(),.82,.82,cv::BORDER_DEFAULT);cv::GaussianBlur(db,db,cv::Size(),.82,.82,cv::BORDER_DEFAULT);
    for(int y=0;y<dab.rows;++y){cv::Vec2f* dp=dab.ptr<cv::Vec2f>(y);const float* ap=da.ptr<float>(y),*bp=db.ptr<float>(y);for(int x=0;x<dab.cols;++x){dp[x][0]+=ap[x];dp[x][1]+=bp[x];}}
    return true;
}

cv::Mat coolSkinColorRangeSoftmask(const cv::Mat& sourceLab,const cv::Mat& previewLab,const ColorAnalysis& c){
    CV_Assert(sourceLab.type()==CV_32FC3&&previewLab.type()==CV_32FC3&&sourceLab.size()==previewLab.size());
    cv::Mat zero=cv::Mat::zeros(sourceLab.size(),CV_32F);if(c.branch_name.rfind("normal_v17",0)!=0||c.branch!="global_cast")return zero;
    const float dist=hueDiff(std::fmod(c.global_angle+360.0f,360.0f),280.0f);const float cool=(1.0f-smoothstep(38.0f,78.0f,dist))*smoothstep(.48f,.84f,clampf(c.global_cast_conf,0.0f,1.0f));if(cool<.10f)return zero;
    std::vector<cv::Mat> ch;cv::split(previewLab,ch);const cv::Mat& L=ch[0];cv::Mat evidence=skinProtectMask(previewLab),C;cv::magnitude(ch[1],ch[2],C);cv::Mat lm,d,d2,tex;cv::GaussianBlur(L,lm,cv::Size(),1.6,1.6,cv::BORDER_DEFAULT);d=L-lm;d2=d.mul(d);cv::GaussianBlur(d2,d2,cv::Size(),1.35,1.35,cv::BORDER_DEFAULT);d2+=1e-6f;cv::sqrt(d2,tex);
    cv::Mat seed(sourceLab.size(),CV_32F),broad(sourceLab.size(),CV_32F);for(int y=0;y<L.rows;++y){const float* lp=L.ptr<float>(y),*ep=evidence.ptr<float>(y),*cp=C.ptr<float>(y),*tp=tex.ptr<float>(y);float*sp=seed.ptr<float>(y),*bp=broad.ptr<float>(y);for(int x=0;x<L.cols;++x){const float plane=1.0f-smoothstep(.9f,4.4f,tp[x]),lg=smoothstep(18.0f,34.0f,lp[x])*(1.0f-smoothstep(88.0f,97.0f,lp[x])),mod=1.0f-smoothstep(28.0f,42.0f,cp[x]);sp[x]=clampf(smoothstep(.48f,.82f,ep[x])*lg*mod*(.55f+.45f*plane),0,1);bp[x]=clampf(smoothstep(.055f,.34f,ep[x])*lg*mod*(.38f+.62f*plane),0,1);}}
    const int minSide=std::min(L.rows,L.cols),r=std::clamp(static_cast<int>(std::nearbyint(minSide*.012)),7,22);const cv::Mat kern=cv::getStructuringElement(cv::MORPH_ELLIPSE,cv::Size(2*r+1,2*r+1));cv::Mat bin,closed,dil;cv::threshold(seed,bin,.18,255,cv::THRESH_BINARY);bin.convertTo(bin,CV_8U);cv::morphologyEx(bin,closed,cv::MORPH_CLOSE,kern);cv::dilate(closed,dil,kern);dil.convertTo(dil,CV_32F,1.0/255.0);cv::Mat core(sourceLab.size(),CV_32F);for(int y=0;y<core.rows;++y){const float*sp=seed.ptr<float>(y),*bp=broad.ptr<float>(y),*dp=dil.ptr<float>(y);float*cp=core.ptr<float>(y);for(int x=0;x<core.cols;++x)cp[x]=std::max(sp[x],.86f*dp[x]*bp[x]);}
    const float sigma=clampf(minSide*.0045f,3.0f,8.0f);cv::GaussianBlur(core,core,cv::Size(),sigma,sigma,cv::BORDER_DEFAULT);uint64_t covN=0;double mean=0;for(int y=0;y<core.rows;++y){float*cp=core.ptr<float>(y);for(int x=0;x<core.cols;++x){cp[x]=clampf(cp[x]*cool,0,1);covN+=cp[x]>.10f;mean+=cp[x];}}float cov=static_cast<float>(covN)/std::max<size_t>(1,core.total());if(cov>.16f){const float sc=clampf(.16f/std::max(cov,1e-6f),.35f,1.0f);core*=sc;}return core;
}

void prelimitSharedColorField(const cv::Mat& sourceLab,cv::Mat& dab,const ColorAnalysis& c){
    CV_Assert(sourceLab.type()==CV_32FC3&&dab.type()==CV_32FC2&&sourceLab.size()==dab.size());
    const float ang=std::fmod(c.global_angle+360.0f,360.0f),coolDist=hueDiff(ang,260.0f),skinDist=hueDiff(ang,280.0f);const bool bluePossible=(c.branch_name.find("severe_cast")!=std::string::npos)||(c.branch=="global_cast"&&coolDist<82.0f);const float skinCool=(1.0f-smoothstep(38.0f,78.0f,skinDist))*smoothstep(.48f,.84f,clampf(c.global_cast_conf,0,1));const bool skinPossible=c.branch_name.rfind("normal_v17",0)==0&&c.branch=="global_cast"&&skinCool>=.10f;if(!bluePossible&&!skinPossible)return;
    cv::Mat preview=sourceLab.clone();for(int y=0;y<preview.rows;++y){cv::Vec3f* p=preview.ptr<cv::Vec3f>(y);const cv::Vec2f* d=dab.ptr<cv::Vec2f>(y);for(int x=0;x<preview.cols;++x){p[x][1]+=d[x][0];p[x][2]+=d[x][1];}}
    cv::Mat blue=sharedVividBlueWbMask(sourceLab),skin=coolSkinColorRangeSoftmask(sourceLab,preview,c);const bool coolGlobal=c.branch=="global_cast"&&coolDist<82.0f;const float blueGain=(c.branch_name.find("severe_cast")!=std::string::npos||coolGlobal)?.52f:0.0f;
    for(int y=0;y<dab.rows;++y){cv::Vec2f* d=dab.ptr<cv::Vec2f>(y);const float* b=blue.ptr<float>(y),*s=skin.ptr<float>(y);for(int x=0;x<dab.cols;++x){const float scale=clampf((1.0f-blueGain*b[x])*(1.0f-.48f*s[x]),.28f,1.0f);d[x][0]*=scale;d[x][1]*=scale;}}
}

DensityMeta analyzeDensity(const cv::Mat& origLab,const cv::Mat& currentLab,const ColorAnalysis& c){
    cv::Mat op=makeProxy(origLab,640),cp=makeProxy(currentLab,640);
    std::vector<float>C0,C0raw,C1,ratio;C0.reserve(op.total());C0raw.reserve(op.total());C1.reserve(op.total());
    const bool cast=(c.branch=="global_cast"&&c.global_cast_conf>.52f&&c.field_mag>2.0f);
    const float ca=cast?std::cos(deg2rad(c.global_angle))*c.field_mag:0.0f;
    const float cb=cast?std::sin(deg2rad(c.global_angle))*c.field_mag:0.0f;
    for(int y=0;y<op.rows;++y){const cv::Vec3f*a=op.ptr<cv::Vec3f>(y),*b=cp.ptr<cv::Vec3f>(y);for(int x=0;x<op.cols;++x){
        if(a[x][0]<=12||a[x][0]>=92||b[x][0]<=10||b[x][0]>=95)continue;
        const float raw=std::hypot(a[x][1],a[x][2]);
        const float co=std::hypot(a[x][1]-ca,a[x][2]-cb),cc=std::hypot(b[x][1],b[x][2]);
        C0.push_back(co);C0raw.push_back(raw);C1.push_back(cc);if(co>5)ratio.push_back(clampf((cc+2)/(co+2),.25f,2.0f));
    }}
    DensityMeta m;m.use_cast_ref=cast;m.ca=ca;m.cb=cb;
    if(C0.size()<std::max<std::size_t>(256,static_cast<std::size_t>(.02*op.total()))||ratio.size()<128)return m;
    const float c50=percentileVector(C0,50),c75=percentileVector(C0,75),c90=percentileVector(C0,90);
    const float cur50=percentileVector(C1,50),cur75=percentileVector(C1,75),cur97=percentileVector(C1,97);
    const float colored=static_cast<float>(std::count_if(C0.begin(),C0.end(),[](float v){return v>6;}))/std::max<std::size_t>(1,C0.size());
    const float weakAbs=clampf((.55f*(1-smoothstep(9,18,c50))+.45f*(1-smoothstep(17,32,c75)))*smoothstep(.12f,.42f,colored),0,1);
    const SceneRenderProfile prof=sceneRenderProfile(op,c);
    const float weak=std::max(weakAbs,prof.chroma_recovery);
    const float over=clampf(std::max({smoothstep(22,38,c50),.90f*smoothstep(42,66,c75),.75f*smoothstep(66,92,c90)}),0,1);
    const float point=percentileVector(ratio,50),q50=cur50/std::max(c50,1e-5f),q75=cur75/std::max(c75,1e-5f);
    const float current=clampf(.45f*point+.25f*q50+.30f*q75,.25f,2.0f),target=clampf(1+.08f*weak-.10f*over,.90f,1.08f);
    const float general=(target/std::max(current,1e-5f)-1.0f)*1.04f;
    const float raw50=percentileVector(C0raw,50),raw75=percentileVector(C0raw,75),raw90=percentileVector(C0raw,90);
    const float rawOver=clampf(std::max({smoothstep(22,38,raw50),.90f*smoothstep(42,66,raw75),.75f*smoothstep(66,92,raw90)}),0,1);
    std::vector<float>rawRatio; rawRatio.reserve(C0raw.size());
    for(std::size_t i=0;i<C0raw.size();++i)if(C0raw[i]>5)rawRatio.push_back(clampf((C1[i]+2)/(C0raw[i]+2),.25f,2.0f));
    float rawCurrent=1.0f;
    if(rawRatio.size()>=128){const float rawPoint=percentileVector(rawRatio,50);rawCurrent=clampf(.45f*rawPoint+.25f*(cur50/std::max(raw50,1e-5f))+.30f*(cur75/std::max(raw75,1e-5f)),.25f,2.0f);}
    const float richGate=smoothstep(.60f,.88f,prof.richness)*smoothstep(.45f,.80f,rawOver);
    const float richTarget=.94f-.04f*rawOver;
    const float richNeed=std::max(0.0f,richTarget/std::max(rawCurrent,1e-5f)-1.0f)*richGate;
    m.boost=clampf(std::max(general,richNeed),0,.14f);if(m.boost<.008f)m.boost=0;
    m.start=clampf(std::max(18.0f,cur75),18,62);m.zero=clampf(std::max(m.start+10.0f,cur97),30,96);return m;
}

void applyDensity(const cv::Mat& sourceLab,cv::Mat& lab,const DensityMeta&m){
    if(m.boost<.008f)return;
    const cv::Mat skin=skinProtectMask(sourceLab);
    cv::parallel_for_(cv::Range(0,lab.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){
        cv::Vec3f*p=lab.ptr<cv::Vec3f>(y);const cv::Vec3f*s=sourceLab.ptr<cv::Vec3f>(y);const float*sk=skin.ptr<float>(y);
        for(int x=0;x<lab.cols;++x){
            const float L=p[x][0]*.01f,a=p[x][1],b=p[x][2],Cf=std::hypot(a,b);
            const float sa=s[x][1]-m.ca,sb=s[x][2]-m.cb,Csrc=std::hypot(sa,sb);
            const float colour=smoothstep(3.0f,9.0f,std::max(Cf,.75f*Csrc));
            const float endpoint=smoothstep(.10f,.25f,L)*(1.0f-smoothstep(.80f,.95f,L));
            const float rel=1.0f-smoothstep(m.start,m.zero,Cf),abs=1.0f-smoothstep(52.0f,82.0f,Cf);
            const float skinKeep=1.0f-.78f*clampf(sk[x],0,1);
            const float w=clampf(colour*endpoint*rel*abs*skinKeep,0,1),sc=1.0f+m.boost*w;
            p[x][1]=a*sc;p[x][2]=b*sc;
        }
    }});
}


// Python V13 Quality10 density commit. The scalar boost/start/zero are still measured by
// analyzeDensity() on the proxy-equivalent state, but the render owner is the exact V207
// pointwise formula: current C only + endpoint + dense/extreme freeze + simple skin leash.
void applyQuality10Density(cv::Mat& lab,const DensityMeta& m){
    if(m.boost<.008f)return;
    cv::parallel_for_(cv::Range(0,lab.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){
        cv::Vec3f* p=lab.ptr<cv::Vec3f>(y);
        for(int x=0;x<lab.cols;++x){
            const float L=p[x][0]*.01f,a=p[x][1],b=p[x][2],C=std::hypot(a,b);
            float w=clampf((C-4.0f)*(1.0f/6.0f),0.0f,1.0f)*clampf((58.0f-C)*(1.0f/24.0f),0.0f,1.0f);
            w*=std::min(clampf((L-.12f)*(1.0f/.16f),0.0f,1.0f),clampf((.95f-L)*(1.0f/.13f),0.0f,1.0f));
            w*=1.0f-smoothstep(m.start,m.zero,C);
            w*=1.0f-smoothstep(52.0f,82.0f,C);
            float skin=clampf((a-2.0f)*.20f,0.0f,1.0f)*clampf((b-3.0f)*.125f,0.0f,1.0f)*clampf((48.0f-C)*(1.0f/18.0f),0.0f,1.0f);
            w*=1.0f-.78f*skin; w=clampf(w,0.0f,1.0f);
            const float sc=1.0f+m.boost*w;p[x][1]=a*sc;p[x][2]=b*sc;
        }
    }});
}

inline float softplusStable(float x){return std::max(x,0.0f)+std::log1p(std::exp(-std::abs(x)));}
inline float softLowerBound(float x,float floor,float softness){const float s=std::max(softness,1e-4f);return floor+s*softplusStable((x-floor)/s);}
inline float softUpperBound(float x,float ceil,float softness){const float s=std::max(softness,1e-4f);return ceil-s*softplusStable((ceil-x)/s);}

struct NormalSkinSafetyMeta{
    bool active=false;float cov=0,mean=0,green_cov=0,warm_cov=0,cap_cov=0,yellow_cov=0,support_cov=0,cool_neutral_cov=0,large_proxy_risk_cov=0;
};

NormalSkinSafetyMeta applyNormalSkinMaterialSafety(const cv::Mat& originalLab,cv::Mat& outLab,const ColorAnalysis& c,bool proxyInternal=false){
    NormalSkinSafetyMeta meta;
    if(c.branch_name.rfind("normal_v17",0)!=0)return meta;
    CV_Assert(originalLab.type()==CV_32FC3&&outLab.type()==CV_32FC3&&originalLab.size()==outLab.size());
    // Python >4MP path: proxy is route judgement only; if risk exists all fields are rebuilt full-res.
    if(!proxyInternal && originalLab.total()>4000000ULL){
        const double sc=std::min(1.0,640.0/static_cast<double>(std::max(originalLab.rows,originalLab.cols)));
        const int sw=std::max(1,static_cast<int>(std::nearbyint(originalLab.cols*sc))),sh=std::max(1,static_cast<int>(std::nearbyint(originalLab.rows*sc)));
        cv::Mat op,qp;cv::resize(originalLab,op,cv::Size(sw,sh),0,0,cv::INTER_AREA);cv::resize(outLab,qp,cv::Size(sw,sh),0,0,cv::INTER_AREA);
        NormalSkinSafetyMeta pm=applyNormalSkinMaterialSafety(op,qp,c,true);
        const float risk=std::max({pm.cov,pm.green_cov,pm.warm_cov,pm.cap_cov,pm.yellow_cov,pm.cool_neutral_cov});
        if(!pm.active||risk<.0015f){pm.active=false;pm.large_proxy_risk_cov=risk;return pm;}
    }
    std::vector<cv::Mat> o,q;cv::split(originalLab,o);cv::split(outLab,q);const cv::Mat& L=o[0];const cv::Mat&a0=o[1];const cv::Mat&b0=o[2];const cv::Mat&a1=q[1];const cv::Mat&b1=q[2];
    const float castStrength=(c.branch=="global_cast")?smoothstep(.55f,.90f,clampf(c.global_cast_conf,0,1))*smoothstep(2.0f,10.0f,std::max(0.0f,c.field_mag)):0.0f;
    const float coolDist=hueDiff(std::fmod(c.global_angle+360.0f,360.0f),280.0f),warmDist=hueDiff(std::fmod(c.global_angle+360.0f,360.0f),60.0f);
    const float coolCast=(1.0f-smoothstep(38,75,coolDist))*castStrength,warmCast=(1.0f-smoothstep(40,85,warmDist))*castStrength;
    if(std::max(coolCast,warmCast)<.05f){
        const double sc=std::min(1.0,640.0/static_cast<double>(std::max(originalLab.rows,originalLab.cols)));cv::Mat op=originalLab,qp=outLab;
        if(sc<.999){const int sw=std::max(1,static_cast<int>(std::nearbyint(originalLab.cols*sc))),sh=std::max(1,static_cast<int>(std::nearbyint(originalLab.rows*sc)));cv::resize(originalLab,op,cv::Size(sw,sh),0,0,cv::INTER_AREA);cv::resize(outLab,qp,cv::Size(sw,sh),0,0,cv::INTER_AREA);}
        const cv::Mat ps=adaptiveSkinSupport(op,qp,true);uint64_t n=0;for(int y=0;y<ps.rows;++y){const float*p=ps.ptr<float>(y);for(int x=0;x<ps.cols;++x)n+=p[x]>.12f;}if(static_cast<float>(n)/std::max<size_t>(1,ps.total())<.0015f)return meta;
    }
    const float refMix=clampf(.58f-.08f*std::max(coolCast,warmCast),.48f,.58f);
    cv::Mat preview=originalLab.clone();for(int y=0;y<preview.rows;++y){cv::Vec3f*p=preview.ptr<cv::Vec3f>(y);const cv::Vec3f*s=originalLab.ptr<cv::Vec3f>(y),*d=outLab.ptr<cv::Vec3f>(y);for(int x=0;x<preview.cols;++x){p[x][1]=s[x][1]+refMix*(d[x][1]-s[x][1]);p[x][2]=s[x][2]+refMix*(d[x][2]-s[x][2]);}}
    const cv::Mat skin=adaptiveSkinSupport(originalLab,preview,true);
    cv::Mat lm,hf,hf2,tex,plane(L.size(),CV_32F);cv::GaussianBlur(L,lm,cv::Size(),1.6,1.6,cv::BORDER_DEFAULT);hf=L-lm;cv::multiply(hf,hf,hf2);cv::GaussianBlur(hf2,hf2,cv::Size(),1.25,1.25,cv::BORDER_DEFAULT);hf2+=1e-6f;cv::sqrt(hf2,tex);
    for(int y=0;y<L.rows;++y){const float*t=tex.ptr<float>(y);float*p=plane.ptr<float>(y);for(int x=0;x<L.cols;++x)p[x]=1.0f-smoothstep(.8f,3.6f,t[x]);}
    cv::Mat greenW(L.size(),CV_32F),warmW(L.size(),CV_32F),capW(L.size(),CV_32F),yellowW(L.size(),CV_32F),latentSkinW(L.size(),CV_32F),latentRisk(L.size(),CV_32F);
    cv::Mat gaTarget(L.size(),CV_32F),gbTarget(L.size(),CV_32F),latATarget(L.size(),CV_32F),latBTarget(L.size(),CV_32F),refA(L.size(),CV_32F),refB(L.size(),CV_32F),skinLumaM(L.size(),CV_32F);
    // First build one-sided cool/warm risk fields and targets.
    for(int y=0;y<L.rows;++y){const float*lp=L.ptr<float>(y),*a0p=a0.ptr<float>(y),*b0p=b0.ptr<float>(y),*a1p=a1.ptr<float>(y),*b1p=b1.ptr<float>(y),*sk=skin.ptr<float>(y),*pl=plane.ptr<float>(y);float*gw=greenW.ptr<float>(y),*ww=warmW.ptr<float>(y),*lw=latentSkinW.ptr<float>(y),*lrp=latentRisk.ptr<float>(y),*gat=gaTarget.ptr<float>(y),*gbt=gbTarget.ptr<float>(y),*latA=latATarget.ptr<float>(y),*latB=latBTarget.ptr<float>(y),*ra=refA.ptr<float>(y),*rb=refB.ptr<float>(y),*sl=skinLumaM.ptr<float>(y);
        for(int x=0;x<L.cols;++x){const float aa0=a0p[x],bb0=b0p[x],aa1=a1p[x],bb1=b1p[x],da=aa1-aa0,db=bb1-bb0,C0=std::hypot(aa0,bb0)+1e-6f,C1=std::hypot(aa1,bb1)+1e-6f,dC=C1-C0;
            const float lowmid=smoothstep(1,5,C0)*(1-smoothstep(20,31,C0)),mid=smoothstep(18,34,lp[x])*(1-smoothstep(84,96,lp[x])),na=1-smoothstep(3,8,std::abs(aa0));const float latent=mid*lowmid*na*(.42f+.58f*pl[x])*coolCast;
            const float generic=-.10f+.24f*std::max(aa0,0.0f),sf=.40f*std::max(aa0,0.0f)-.08f,af=generic*(1-sk[x])+sf*sk[x];const float amount=std::max(af-aa1,0.0f);const float gdir=smoothstep(.15f,1.8f,-da)*smoothstep(.15f,1.8f,db),gr=smoothstep(.10f,1.75f,amount)*gdir;lrp[x]=latent*gr;gw[x]=clampf(clampf(1.10f*sk[x]+.96f*latent,0,1)*gr,0,.98f);
            const float floor=softLowerBound(aa1,af,.72f),skinRef=aa0+.10f*std::min(da,0.0f);gat[x]=floor*(1-sk[x])+std::max(floor,skinRef)*sk[x];gbt[x]=bb0+(.88f-.04f*sk[x])*db;
            const float redLoss=smoothstep(.35f,2.6f,std::max(aa0-aa1,0.0f));lw[x]=clampf(1.52f*latent*redLoss,0,.97f);latA[x]=aa0+.06f*da;latB[x]=bb0+.36f*db;
            sl[x]=smoothstep(22,43,lp[x])*(1-smoothstep(88,97,lp[x]));const float warmPush=smoothstep(.25f,2.4f,da)*smoothstep(.35f,3.0f,db),rel=dC/(C0+4),cg=smoothstep(.9f,4.8f,dC)*smoothstep(.07f,.30f,rel);const float h0=std::fmod(rad2deg(std::atan2(bb0,aa0+1e-8f))+360.0f,360.0f),h1=std::fmod(rad2deg(std::atan2(bb1,aa1+1e-8f))+360.0f,360.0f),dh=hueDiff(h1,h0),hr=smoothstep(8,24,dh)*smoothstep(2,8,std::hypot(da,db));const float extra=c.branch=="split_tone"?.10f:0.0f,str=clampf(.48f+.26f*warmCast+extra,.48f,.78f);ww[x]=clampf(sk[x]*sl[x]*std::max(warmPush*cg,.62f*hr)*str,0,.84f);ra[x]=aa0+refMix*da;rb[x]=bb0+refMix*db;
        }}
    cv::GaussianBlur(greenW,greenW,cv::Size(),1.85,1.85,cv::BORDER_DEFAULT);cv::GaussianBlur(latentSkinW,latentSkinW,cv::Size(),2.15,2.15,cv::BORDER_DEFAULT);cv::GaussianBlur(warmW,warmW,cv::Size(),1.65,1.65,cv::BORDER_DEFAULT);
    cv::Mat a2=a1.clone(),b2=b1.clone();
    for(int y=0;y<L.rows;++y){float*ap=a2.ptr<float>(y),*bp=b2.ptr<float>(y);const float*gw=greenW.ptr<float>(y),*ww=warmW.ptr<float>(y),*lw=latentSkinW.ptr<float>(y),*gat=gaTarget.ptr<float>(y),*gbt=gbTarget.ptr<float>(y),*la=latATarget.ptr<float>(y),*lb=latBTarget.ptr<float>(y),*ra=refA.ptr<float>(y),*rb=refB.ptr<float>(y);for(int x=0;x<L.cols;++x){ap[x]=ap[x]*(1-gw[x])+gat[x]*gw[x];bp[x]=bp[x]*(1-gw[x])+gbt[x]*gw[x];ap[x]=ap[x]*(1-lw[x])+std::max(ap[x],la[x])*lw[x];bp[x]=bp[x]*(1-.92f*lw[x])+lb[x]*(.92f*lw[x]);ap[x]=ap[x]*(1-ww[x])+ra[x]*ww[x];bp[x]=bp[x]*(1-ww[x])+rb[x]*ww[x];}}
    // Chroma ceiling.
    for(int y=0;y<L.rows;++y){float*cwp=capW.ptr<float>(y);const float*lp=L.ptr<float>(y),*a0p=a0.ptr<float>(y),*b0p=b0.ptr<float>(y),*sk=skin.ptr<float>(y),*sl=skinLumaM.ptr<float>(y);float*ap=a2.ptr<float>(y),*bp=b2.ptr<float>(y);for(int x=0;x<L.cols;++x){const float C0=std::hypot(a0p[x],b0p[x])+1e-6f,C2=std::hypot(ap[x],bp[x])+1e-6f,allow=1-smoothstep(10,25,C0),ratio=1.012f+.145f*allow+.018f*castStrength,cap=C0*ratio+.38f+.24f*castStrength;cwp[x]=clampf(sk[x]*sl[x]*smoothstep(.20f,2.8f,C2-cap),0,.90f);}}
    cv::GaussianBlur(capW,capW,cv::Size(),1.45,1.45,cv::BORDER_DEFAULT);
    for(int y=0;y<L.rows;++y){const float*a0p=a0.ptr<float>(y),*b0p=b0.ptr<float>(y),*cw=capW.ptr<float>(y);float*ap=a2.ptr<float>(y),*bp=b2.ptr<float>(y);for(int x=0;x<L.cols;++x){const float C0=std::hypot(a0p[x],b0p[x])+1e-6f,C2=std::hypot(ap[x],bp[x])+1e-6f,allow=1-smoothstep(10,25,C0),ratio=1.012f+.145f*allow+.018f*castStrength,cap=C0*ratio+.38f+.24f*castStrength,target=softUpperBound(C2,cap,1.05f),sc=C2>1e-6f?target/C2:1.0f;ap[x]=ap[x]*(1-cw[x])+(ap[x]*sc)*cw[x];bp[x]=bp[x]*(1-cw[x])+(bp[x]*sc)*cw[x];}}
    // Cool-cast yellow/olive rotation guard.
    for(int y=0;y<L.rows;++y){const float*a0p=a0.ptr<float>(y),*b0p=b0.ptr<float>(y),*sk=skin.ptr<float>(y),*sl=skinLumaM.ptr<float>(y);float*ap=a2.ptr<float>(y),*bp=b2.ptr<float>(y),*yw=yellowW.ptr<float>(y);for(int x=0;x<L.cols;++x){const float h0=std::fmod(rad2deg(std::atan2(b0p[x],a0p[x]+1e-8f))+360.0f,360.0f),h2=std::fmod(rad2deg(std::atan2(bp[x],ap[x]+1e-8f))+360.0f,360.0f),signedH=std::fmod(h2-h0+540.0f,360.0f)-180.0f,warmH=(h0<=108||h0>=338)?1.0f:0.0f;yw[x]=clampf(sk[x]*sl[x]*smoothstep(3.5f,13.0f,signedH)*warmH*coolCast,0,.84f);}}
    cv::GaussianBlur(yellowW,yellowW,cv::Size(),1.60,1.60,cv::BORDER_DEFAULT);
    for(int y=0;y<L.rows;++y){float*ap=a2.ptr<float>(y),*bp=b2.ptr<float>(y);const float*yw=yellowW.ptr<float>(y),*ra=refA.ptr<float>(y),*rb=refB.ptr<float>(y);for(int x=0;x<L.cols;++x){ap[x]=ap[x]*(1-yw[x])+ra[x]*yw[x];bp[x]=bp[x]*(1-yw[x])+rb[x]*yw[x];}}
    uint64_t activeN=0,gN=0,wN=0,cN=0,yN=0,sN=0,cnN=0;double sum=0;float mx=0;
    for(int y=0;y<L.rows;++y){const float*gw=greenW.ptr<float>(y),*ww=warmW.ptr<float>(y),*cw=capW.ptr<float>(y),*yw=yellowW.ptr<float>(y),*sk=skin.ptr<float>(y),*lr=latentRisk.ptr<float>(y);for(int x=0;x<L.cols;++x){const float t=std::max({gw[x],ww[x],cw[x],yw[x]});mx=std::max(mx,t);sum+=t;activeN+=t>.05f;gN+=gw[x]>.05f;wN+=ww[x]>.05f;cN+=cw[x]>.05f;yN+=yw[x]>.05f;sN+=sk[x]>.18f;cnN+=lr[x]>.05f;}}
    q[1]=a2;q[2]=b2;cv::merge(q,outLab);const float n=static_cast<float>(std::max<size_t>(1,outLab.total()));meta.active=mx>.02f;meta.cov=activeN/n;meta.mean=static_cast<float>(sum/n);meta.green_cov=gN/n;meta.warm_cov=wN/n;meta.cap_cov=cN/n;meta.yellow_cov=yN/n;meta.support_cov=sN/n;meta.cool_neutral_cov=cnN/n;return meta;
}

bool applyLiftedSkinDensityRestore(const cv::Mat& originalLab,cv::Mat& outLab,const ColorAnalysis& c){
    if(c.branch_name.rfind("severe_cast",0)==0 || (c.branch!="none"&&c.branch!="split_tone"))return false;
    cv::Mat op=makeProxy(originalLab,640),qp=makeProxy(outLab,640),ps=adaptiveSkinSupport(op,qp,true);uint64_t count=0;for(int y=0;y<ps.rows;++y){const float*p=ps.ptr<float>(y);for(int x=0;x<ps.cols;++x)count+=p[x]>.12f;}if(static_cast<float>(count)/std::max<size_t>(1,ps.total())<.0015f)return false;
    cv::Mat support=adaptiveSkinSupport(originalLab,outLab,true),w(originalLab.size(),CV_32F);for(int y=0;y<w.rows;++y){const cv::Vec3f*o=originalLab.ptr<cv::Vec3f>(y),*q=outLab.ptr<cv::Vec3f>(y);const float*s=support.ptr<float>(y);float*p=w.ptr<float>(y);for(int x=0;x<w.cols;++x)p[x]=clampf(s[x]*smoothstep(2.0f,13.0f,std::max(q[x][0]-o[x][0],0.0f)),0,1);}cv::GaussianBlur(w,w,cv::Size(),1.2,1.2,cv::BORDER_DEFAULT);
    for(int y=0;y<outLab.rows;++y){cv::Vec3f*p=outLab.ptr<cv::Vec3f>(y);const float*wp=w.ptr<float>(y);for(int x=0;x<outLab.cols;++x){const float sc=1.0f+.040f*wp[x];p[x][1]*=sc;p[x][2]*=sc;}}return true;
}

bool applyNormalGlobalMaterialDensityRestore(cv::Mat& outLab,const ColorAnalysis& c,bool sceneActive=false){
    if(sceneActive||c.branch_name!="normal_v17"||c.branch!="global_cast"||c.global_cast_counter_score<.06f)return false;const float signal=smoothstep(.06f,.24f,clampf(c.global_cast_counter_score,0,1));cv::Mat w(outLab.size(),CV_32F);
    for(int y=0;y<outLab.rows;++y){const cv::Vec3f*p=outLab.ptr<cv::Vec3f>(y);float*wp=w.ptr<float>(y);for(int x=0;x<outLab.cols;++x){const float L=p[x][0]*.01f,C=std::hypot(p[x][1],p[x][2]);wp[x]=clampf(smoothstep(.14f,.30f,L)*(1-smoothstep(.82f,.94f,L))*smoothstep(8,22,C)*(1-smoothstep(42,58,C))*signal,0,1);}}cv::GaussianBlur(w,w,cv::Size(),1.0,1.0,cv::BORDER_DEFAULT);for(int y=0;y<outLab.rows;++y){cv::Vec3f*p=outLab.ptr<cv::Vec3f>(y);const float*wp=w.ptr<float>(y);for(int x=0;x<outLab.cols;++x){const float sc=1.0f+.055f*wp[x];p[x][1]*=sc;p[x][2]*=sc;}}return true;
}

bool applyPostcomposeEndpointColor(const cv::Mat& originalLab,cv::Mat& outLab,const ColorAnalysis& c){
    const float severe=(c.branch_name.rfind("severe_cast",0)==0)?clampf(c.severe_cast_score,0,1):0.0f;if(severe<.03f)return false;std::vector<float> lv;lv.reserve(outLab.total());for(int y=0;y<outLab.rows;++y){const cv::Vec3f*p=outLab.ptr<cv::Vec3f>(y);for(int x=0;x<outLab.cols;++x)lv.push_back(p[x][0]);}
    // Python uses one vector-q percentile call here, then consumes Python floats.
    const float q10=static_cast<float>(npcompat::percentileVectorQ64(lv,10.0));
    const float q25=static_cast<float>(npcompat::percentileVectorQ64(lv,25.0));
    const float q75=static_cast<float>(npcompat::percentileVectorQ64(lv,75.0));
    const float q92=static_cast<float>(npcompat::percentileVectorQ64(lv,92.0));
    cv::Mat skin(outLab.size(),CV_32F);for(int y=0;y<outLab.rows;++y){const cv::Vec3f*o=originalLab.ptr<cv::Vec3f>(y);float*s=skin.ptr<float>(y);for(int x=0;x<outLab.cols;++x){const float C=std::hypot(o[x][1],o[x][2]),L=o[x][0]*.01f;s[x]=smoothstep(2.5f,13,o[x][1])*smoothstep(4,20,o[x][2])*(1-smoothstep(28,42,C))*smoothstep(.13f,.32f,L)*(1-smoothstep(.86f,.96f,L));}}cv::GaussianBlur(skin,skin,cv::Size(),1.0,1.0,cv::BORDER_DEFAULT);
    for(int y=0;y<outLab.rows;++y){cv::Vec3f*p=outLab.ptr<cv::Vec3f>(y);const float*s=skin.ptr<float>(y);for(int x=0;x<outLab.cols;++x){const float low=1-smoothstep(q10,std::max(q25,q10+2),p[x][0]),high=smoothstep(q75,std::max(q92,q75+3),p[x][0]);float sc=1-severe*(.035f*low+.075f*high);sc=1-(1-sc)*(1-.18f*s[x]);p[x][1]*=sc;p[x][2]*=sc;}}return true;
}

bool applyV192CachedOriginalSkin(const cv::Mat& sourceLab,cv::Mat& currentLab,const ColorAnalysis& c,const cv::Mat& originalSkin){
    if(c.branch!="global_cast"||c.severe_cast_score<.72f||c.global_cast_conf<.58f)return false;
    const float warmDist=std::abs(std::fmod(c.global_angle-55.0f+540.0f,360.0f)-180.0f);if(warmDist>48.0f)return false;
    const float scoreW=smoothstep(.72f,.94f,c.severe_cast_score),confW=smoothstep(.58f,.90f,c.global_cast_conf),warmW=1.0f-smoothstep(34.0f,48.0f,warmDist);
    const float strength=clampf(.78f*scoreW*confW*warmW,0,.78f);if(strength<.035f)return false;
    CV_Assert(sourceLab.size()==currentLab.size()&&originalSkin.size()==currentLab.size()&&originalSkin.type()==CV_32F);
    constexpr float BA[9]={-22.7841882f,5.08111099f,70.6548910f,7.82191546f,-39.3191891f,5.44844391f,-17.0264846f,-.55666713f,-7.16420741f};
    constexpr float BB[9]={-36.2819836f,2.78282552f,128.636160f,7.09937457f,-45.6067191f,14.8198952f,-65.1996502f,4.69576995f,-1.51800209f};
    std::atomic<std::uint64_t> active{0};
    cv::parallel_for_(cv::Range(0,currentLab.rows),[&](const cv::Range&r){std::uint64_t local=0;for(int y=r.start;y<r.end;++y){cv::Vec3f*q=currentLab.ptr<cv::Vec3f>(y);const float*sp=originalSkin.ptr<float>(y);for(int x=0;x<currentLab.cols;++x){const float L=q[x][0],a=q[x][1],b=q[x][2],C=std::hypot(a,b);float w=smoothstep(.05f,.27f,clampf(sp[x],0,1));w*=smoothstep(8,16,a);w*=smoothstep(4,12,b);w*=1-smoothstep(48,60,C);w*=smoothstep(20,32,L)*(1-smoothstep(88,96,L));const float ratio=b/std::max(a,1e-3f),yg=smoothstep(1.35f,1.75f,ratio)*smoothstep(28,42,C);w*=strength*(1-.92f*yg);if(w<=1e-7f)continue;const float xL=(L-50)*(1.0f/30.0f),xa=a*(1.0f/30.0f),xb=b*(1.0f/30.0f);const float fa=BA[0]+BA[1]*xL+BA[2]*xa+BA[3]*xb+BA[4]*xa*xa+BA[5]*xb*xb+BA[6]*xa*xb+BA[7]*xL*xa+BA[8]*xL*xb;const float fb=BB[0]+BB[1]*xL+BB[2]*xa+BB[3]*xb+BB[4]*xa*xa+BB[5]*xb*xb+BB[6]*xa*xb+BB[7]*xL*xa+BB[8]*xL*xb;const float da=clampf(w*fa,-6.5f,10.5f),db=clampf(w*fb,-14.5f,25.5f);q[x][1]=a+da;q[x][2]=b+db;if(std::hypot(da,db)>.10f)++local;}}active.fetch_add(local,std::memory_order_relaxed);});
    return active.load(std::memory_order_relaxed)>0;
}

struct SceneMeta{
    bool active=false;
    float coverage=0.0f;
    float strength=0.0f;
    float score=0.0f;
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
        const int sh=std::max(96,static_cast<int>(npcompat::roundEven(static_cast<double>(weight.rows)*sw/std::max(1,weight.cols))));
        cv::Mat small,bw,labels,stats,centroids;
        cv::resize(weight,small,cv::Size(sw,sh),0,0,cv::INTER_AREA);
        cv::threshold(small,bw,threshold,1.0,cv::THRESH_BINARY);
        bw.convertTo(bw,CV_8U);
        const int n=cv::connectedComponentsWithStats(bw,labels,stats,centroids,8,CV_32S);
        int best=0;for(int i=1;i<n;++i)best=std::max(best,stats.at<int>(i,cv::CC_STAT_AREA));
        return static_cast<float>(best)/std::max(1,sw*sh);
    }catch(const cv::Exception&){return 0.0f;}catch(const std::bad_alloc&){return 0.0f;}
}


SceneAnalysis analyzeSceneTopColourRange(const cv::Mat& sourceRgb){
    // Python V13 _scene_analyze_top_colour_range() consumes RGB directly.  Do the resize in RGB
    // space first and derive HSV/Lab from that exact proxy; resizing Lab and converting back to RGB
    // is observably different around saturated/JPEG edges.
    SceneAnalysis a;
    cv::Mat rgb=makeProxy(sourceRgb,640),p=rgbToLab(rgb),hsv;
    cv::cvtColor(rgb,hsv,cv::COLOR_RGB2HSV);
    const int H=p.rows,W=p.cols;if(H<=0||W<=0)return a;
    cv::Mat seed(H,W,CV_8U,cv::Scalar(0));
    int seedCount=0;
    auto fillSeed=[&](float top,float llo,float lhi,float slo,float shi){
        seed.setTo(0);int count=0;
        for(int y=0;y<H;++y){const float yy=static_cast<float>(y)/std::max(1,H-1);if(yy>=top)continue;const auto*lp=p.ptr<cv::Vec3f>(y);const auto*hp=hsv.ptr<cv::Vec3f>(y);unsigned char*sp=seed.ptr<unsigned char>(y);for(int x=0;x<W;++x){if(lp[x][0]>llo&&lp[x][0]<lhi&&hp[x][1]>slo&&hp[x][1]<shi){sp[x]=1;++count;}}}
        return count;
    };
    seedCount=fillSeed(.25f,10,62,.025f,.78f);
    if(seedCount<700)seedCount=fillSeed(.32f,8,68,.018f,.82f);
    if(seedCount<500)return a;
    std::array<double,36> hist{};
    for(int y=0;y<H;++y){const auto*hp=hsv.ptr<cv::Vec3f>(y);const unsigned char*sp=seed.ptr<unsigned char>(y);for(int x=0;x<W;++x)if(sp[x]){const int bi=std::clamp(static_cast<int>(hp[x][0]/360.0f*36.0f),0,35);hist[bi]+=.35+.65*clampf(hp[x][1]/.35f,0,1);}}
    int peak=0;for(int i=1;i<36;++i)if(hist[i]>hist[peak])peak=i;
    a.centerHue=(peak+.5f)*10.0f;a.cool=(a.centerHue>=175.0f&&a.centerHue<=300.0f);
    std::vector<float> Lv,av,bv;
    for(int y=0;y<H;++y){const auto*lp=p.ptr<cv::Vec3f>(y);const auto*hp=hsv.ptr<cv::Vec3f>(y);const unsigned char*sp=seed.ptr<unsigned char>(y);for(int x=0;x<W;++x)if(sp[x]){const float dh=std::abs(std::fmod(hp[x][0]-a.centerHue+540.0f,360.0f)-180.0f);if(dh<28.0f){Lv.push_back(lp[x][0]);av.push_back(lp[x][1]);bv.push_back(lp[x][2]);}}}
    if(Lv.size()<450){Lv.clear();av.clear();bv.clear();for(int y=0;y<H;++y){const auto*lp=p.ptr<cv::Vec3f>(y);const unsigned char*sp=seed.ptr<unsigned char>(y);for(int x=0;x<W;++x)if(sp[x]){Lv.push_back(lp[x][0]);av.push_back(lp[x][1]);bv.push_back(lp[x][2]);}}}
    if(Lv.empty())return a;
    a.L0=percentileVector(Lv,50);a.a0=percentileVector(av,50);a.b0=percentileVector(bv,50);
    const float routeOuter=a.cool?40.0f:48.0f,lw=a.cool?.30f:.25f,gamma=a.cool?.80f:1.55f;
    a.routeMask=cv::Mat(H,W,CV_32F);
    int topN=0,topStrongN=0,selectedN=0;std::vector<float> medL,medS,medC;int colouredN=0;
    for(int y=0;y<H;++y){const auto*lp=p.ptr<cv::Vec3f>(y);const auto*hp=hsv.ptr<cv::Vec3f>(y);float*mp=a.routeMask.ptr<float>(y);for(int x=0;x<W;++x){
        const float dl=lp[x][0]-a.L0,da=lp[x][1]-a.a0,db=lp[x][2]-a.b0;
        const float dist=std::sqrt(da*da+db*db+lw*dl*dl),t=clampf(dist/(routeOuter+1e-6f),0,1),r=1.0f-t*t*(3.0f-2.0f*t),m=std::pow(clampf(r,0,1),gamma);
        mp[x]=m;if(y<static_cast<int>(std::ceil(.32f*H))){++topN;if(m>.55f)++topStrongN;}
        if(m>.30f){++selectedN;medL.push_back(lp[x][0]);medS.push_back(hp[x][1]);const float C=std::sqrt(lp[x][1]*lp[x][1]+lp[x][2]*lp[x][2]);medC.push_back(C);if(C>3.0f||hp[x][1]>.055f)++colouredN;}
    }}
    a.areaRatio=sceneLargestSoftComponentRatio(a.routeMask,.45f);a.topStrong=static_cast<float>(topStrongN)/std::max(1,topN);
    if(selectedN<1200||a.topStrong<.08f||a.areaRatio<.03f)return a;
    a.medianL=percentileVector(medL,50);a.medianS=percentileVector(medS,50);a.medianC=percentileVector(medC,50);
    const float coloured=static_cast<float>(colouredN)/std::max(1,selectedN),over=smoothstep(18,36,a.medianL),areaScore=smoothstep(.04f,.20f,a.areaRatio);
    a.confidence=clampf(.44f*areaScore+.32f*over+.24f*smoothstep(.16f,.70f,coloured),0,1);
    a.active=a.confidence>.10f;return a;
}

SceneMeta routeScene(const cv::Mat& sourceRgb,const SceneAnalysis&a){
    SceneMeta m;
    // Python V13 route contract always reports inactive routes as stage=mainline and
    // still preserves the route score/coverage metadata when analysis was valid.
    m.stage="mainline";
    m.coverage=a.areaRatio;
    if(!a.active||a.routeMask.empty()){m.reason="analysis_inactive";return m;}
    cv::Mat rgb=makeProxy(sourceRgb,640),p=rgbToLab(rgb),gray,mu,mu2,stdm;
    cv::cvtColor(rgb,gray,cv::COLOR_RGB2GRAY);cv::GaussianBlur(gray,mu,cv::Size(),2.2);cv::GaussianBlur(gray.mul(gray),mu2,cv::Size(),2.2);cv::max(mu2-mu.mul(mu),0.0,stdm);cv::sqrt(stdm,stdm);
    std::vector<float>Lvals,tex;Lvals.reserve(p.total());int dark=0,bright=0,globalN=0,bodyN=0,bodyStrong=0;
    for(int y=0;y<p.rows;++y){const float yy=static_cast<float>(y)/std::max(1,p.rows-1);const auto*lp=p.ptr<cv::Vec3f>(y);const float*mp=a.routeMask.ptr<float>(y),*sp=stdm.ptr<float>(y);for(int x=0;x<p.cols;++x){const float L=lp[x][0],w=mp[x];Lvals.push_back(L);if(L<35)++dark;if(L>80)++bright;if(w>.30f)++globalN;if(yy<.32f&&w>.55f)tex.push_back(sp[x]);if(yy>=.40f){++bodyN;if(w>.55f)++bodyStrong;}}}
    // V13 obtains all L quantiles in one vector-q np.percentile call. NumPy computes
    // those interpolation values as float64 and only then casts the array to float32.
    const float q25=static_cast<float>(npcompat::percentileVectorQ64(Lvals,25.0));
    const float q95=static_cast<float>(npcompat::percentileVectorQ64(Lvals,95.0));
    const float darkRatio=static_cast<float>(dark)/std::max<std::size_t>(1,Lvals.size());
    const float brightRatio=static_cast<float>(bright)/std::max<std::size_t>(1,Lvals.size());
    const float span=q95-q25,globalCov=static_cast<float>(globalN)/std::max<std::size_t>(1,Lvals.size()),bodyStrongRatio=static_cast<float>(bodyStrong)/std::max(1,bodyN),texture=tex.empty()?1.0f:percentileVector(tex,50);
    const bool globalField=a.areaRatio>=.72f||globalCov>=.76f||bodyStrongRatio>=.72f,vegetation=a.centerHue>=145&&a.centerHue<195&&texture>.018f&&a.areaRatio>.35f;
    const float coolBlue=a.cool?smoothstep(190,208,a.centerHue)*(1-smoothstep(268,292,a.centerHue)):0.0f,skyDark=1-smoothstep(32,48,a.medianL),bodyDark=smoothstep(.30f,.55f,darkRatio),spanScore=smoothstep(36,58,span),hiScore=smoothstep(.004f,.040f,brightRatio),night=clampf(.42f*skyDark+.13f*bodyDark+.25f*spanScore+.20f*hiScore,0,1),smoothSky=1-smoothstep(.010f,.030f,texture),blueL=smoothstep(34,42,a.medianL)*(1-smoothstep(54,62,a.medianL)),blue=clampf(coolBlue*smoothSky*blueL*smoothstep(.08f,.42f,a.topStrong)*(.55f+.45f*bodyDark)*(1-smoothstep(.58f,.72f,a.areaRatio)),0,1);
    const float candidateScore=std::max(night,blue);
    if(globalField){m.score=candidateScore;m.reason="global_colour_family_mainline";return m;}
    if(vegetation){m.score=candidateScore;m.reason="textured_green_cyan_family";return m;}
    const bool nightSkyHueFamily=a.cool&&coolBlue>0.0f;
    if(nightSkyHueFamily&&night>=.72f&&a.medianL<=39&&darkRatio>=.42f&&(brightRatio>=.008f||span>=48)&&texture<=.024f&&a.areaRatio<=.66f&&a.topStrong>=.10f){m.active=true;m.stage="night";m.score=night;m.strength=clampf(.78f+.24f*smoothstep(.72f,.96f,night),.78f,1);m.reason="night_hdr_lifted_sky";}
    else if(blue>=.34f&&a.medianL>=36&&a.medianL<=58&&texture<=.018f&&a.areaRatio<=.58f&&a.topStrong>=.12f){m.active=true;m.stage="blue_hour";m.score=blue;m.strength=clampf(.22f+.24f*blue,.22f,.46f);m.reason="blue_hour_soft_sky";}
    else {m.score=candidateScore;m.reason="scene_state_not_supported";}
    return m;
}

void emitSceneRouteCheckpoint(const fs::path& dir,const SceneAnalysis& a,const SceneMeta& m){
    if(dir.empty())return;
    std::ostringstream os;
    os << "active=" << (m.active?1:0) << "\n"
       << "stage=" << m.stage << "\n"
       << "reason=" << m.reason << "\n"
       << std::setprecision(9)
       << "score=" << m.score << "\n"
       << "effect_strength=" << m.strength << "\n"
       << "area_ratio=" << a.areaRatio << "\n"
       << "center_hue=" << a.centerHue << "\n"
       << "median_L=" << a.medianL << "\n"
       << "top_strong_ratio=" << a.topStrong << "\n"
       << "mask_confidence=" << a.confidence << "\n";
    (void)parity::writeText(dir/"06_scene_route.txt",os.str(),nullptr);
}


float interpSceneCurve(float x,const std::vector<float>&xs,const std::vector<float>&ys){
    if(xs.empty()||ys.empty()||xs.size()!=ys.size())return x;
    // np.interp is a float64 interpolation even for float32 xp/fp; V13 casts the
    // result back to float32 after interpolation. Preserve that exact boundary.
    return static_cast<float>(npcompat::interp(static_cast<double>(x),xs.data(),ys.data(),xs.size(),
                                               static_cast<double>(ys.front()),static_cast<double>(ys.back())));
}

// Regular V65 no longer learns a proxy style LUT here; Python V13 applies its full-resolution
// Color Range scene style directly. Q10 keeps its separate recursive proxy teacher below.

int sceneRoiY1(const SceneAnalysis& a,const SceneMeta& m,int H){
    if(m.stage=="blue_hour"||a.routeMask.empty())return H;
    try{
        cv::Mat bw,labels,stats,centroids;cv::threshold(a.routeMask,bw,.18,1.0,cv::THRESH_BINARY);bw.convertTo(bw,CV_8U);const int n=cv::connectedComponentsWithStats(bw,labels,stats,centroids,8,CV_32S);if(n<=1)return H;const int topH=std::max(2,static_cast<int>(npcompat::roundEven(.06*a.routeMask.rows))),minArea=std::max(10,static_cast<int>(.0008*a.routeMask.total()));std::vector<unsigned char> keep(n,0);for(int y=0;y<topH;++y){const int*lp=labels.ptr<int>(y);for(int x=0;x<labels.cols;++x){const int id=lp[x];if(id>0&&stats.at<int>(id,cv::CC_STAT_AREA)>=minArea)keep[id]=1;}}int maxRow=-1;for(int y=0;y<labels.rows;++y){const int*lp=labels.ptr<int>(y);for(int x=0;x<labels.cols;++x)if(lp[x]>0&&keep[lp[x]]){maxRow=y;break;}}const float frac=maxRow>=0?static_cast<float>(maxRow+1)/labels.rows:0.0f;const float finalFrac=std::max(.48f,std::min(1.0f,frac+.12f));return std::clamp(static_cast<int>(std::ceil(H*finalFrac)),64,H);
    }catch(const cv::Exception&){return H;}catch(const std::bad_alloc&){return H;}
}


struct Quality10SceneTeacher {
    bool active=false;
    std::vector<float> lut_a;
    std::vector<float> lut_b;
    float l_shift=0.0f;
    std::string stage="none";
    std::string reason="inactive";
};

struct SceneGuidedMasks {
    cv::Mat colour;
    cv::Mat tone;
    int radius=0;
};

float interpLinearClamped(const std::vector<float>& xs,const std::vector<float>& ys,float x){
    if(xs.empty()||ys.empty())return 0.0f;
    if(x<=xs.front())return ys.front();
    if(x>=xs.back())return ys.back();
    auto it=std::upper_bound(xs.begin(),xs.end(),x);
    const int i=std::max(0,static_cast<int>(it-xs.begin())-1);
    const double d=std::max(static_cast<double>(xs[i+1])-static_cast<double>(xs[i]),1.0e-12);
    const double f=(static_cast<double>(x)-static_cast<double>(xs[i]))/d;
    return static_cast<float>(static_cast<double>(ys[i])+(static_cast<double>(ys[i+1])-static_cast<double>(ys[i]))*f);
}

std::vector<float> fitQuality10SceneLut101(const cv::Mat& L,const cv::Mat& delta,const cv::Mat& weight,
                                           float minWeight=.12f,int bins=20,float gain=.88f){
    CV_Assert(L.type()==CV_32F&&delta.type()==CV_32F&&weight.type()==CV_32F&&L.size()==delta.size()&&L.size()==weight.size());
    bins=std::max(2,bins);
    std::vector<float> centers(static_cast<size_t>(bins)),vals(static_cast<size_t>(bins),std::numeric_limits<float>::quiet_NaN());
    for(int i=0;i<bins;++i)centers[static_cast<size_t>(i)]=(static_cast<float>(i)+.5f)*(100.0f/static_cast<float>(bins));
    for(int i=0;i<bins;++i){
        const float lo=static_cast<float>(i)*(100.0f/static_cast<float>(bins));
        const float hi=static_cast<float>(i+1)*(100.0f/static_cast<float>(bins));
        std::vector<float> x,strongX; x.reserve(L.total()/static_cast<size_t>(bins)+32); strongX.reserve(x.capacity());
        for(int y=0;y<L.rows;++y){const float*lp=L.ptr<float>(y),*dp=delta.ptr<float>(y),*wp=weight.ptr<float>(y);for(int xx=0;xx<L.cols;++xx){
            const bool in=(lp[xx]>=lo)&&((i==bins-1)?(lp[xx]<100.001f):(lp[xx]<hi));
            if(!in||wp[xx]<=minWeight)continue;
            x.push_back(dp[xx]);
            if(wp[xx]>std::max(minWeight+.08f,.20f))strongX.push_back(dp[xx]);
        }}
        if(x.size()<18)continue;
        std::vector<float>& use=(strongX.size()>=18)?strongX:x;
        const float p8=percentileVector(use,8.0),p92=percentileVector(use,92.0);
        std::vector<float> trimmed;trimmed.reserve(use.size());for(float v:use)if(v>=p8&&v<=p92)trimmed.push_back(v);
        vals[static_cast<size_t>(i)]=trimmed.size()>=8?medianInPlace(trimmed):medianInPlace(use);
    }
    std::vector<int> good;for(int i=0;i<bins;++i)if(std::isfinite(vals[static_cast<size_t>(i)]))good.push_back(i);
    if(good.size()<2){
        std::vector<float> all;all.reserve(delta.total());for(int y=0;y<delta.rows;++y){const float*dp=delta.ptr<float>(y),*wp=weight.ptr<float>(y);for(int x=0;x<delta.cols;++x)if(wp[x]>minWeight)all.push_back(dp[x]);}
        const float med=all.empty()?0.0f:medianInPlace(all);return std::vector<float>(101,med*gain);
    }
    std::vector<float> interpVals(static_cast<size_t>(bins));
    std::vector<float> gx,gy;gx.reserve(good.size());gy.reserve(good.size());for(int i:good){gx.push_back(centers[static_cast<size_t>(i)]);gy.push_back(vals[static_cast<size_t>(i)]);}
    for(int i=0;i<bins;++i)interpVals[static_cast<size_t>(i)]=interpLinearClamped(gx,gy,centers[static_cast<size_t>(i)]);
    cv::Mat row(1,bins,CV_32F,interpVals.data()),smooth;cv::GaussianBlur(row,smooth,cv::Size(),1.0,1.0,cv::BORDER_DEFAULT);
    std::memcpy(interpVals.data(),smooth.ptr<float>(),static_cast<size_t>(bins)*sizeof(float));
    std::vector<float> out(101);for(int i=0;i<=100;++i)out[static_cast<size_t>(i)]=interpLinearClamped(centers,interpVals,static_cast<float>(i))*gain;
    return out;
}

SceneGuidedMasks buildSceneGuidedMasks(const cv::Mat& sourceLab,const SceneAnalysis& a,const SceneMeta& m,int fullH,int fullW){
    SceneGuidedMasks out;CV_Assert(sourceLab.type()==CV_32FC3);
    const int radius=std::clamp(static_cast<int>(npcompat::roundEven(.0075*std::max(fullH,fullW))),8,14),ks=2*radius+1;out.radius=radius;
    cv::Mat L;cv::extractChannel(sourceLab,L,0);cv::Mat guide=L*(1.0f/100.0f),mg,mgg;
    cv::boxFilter(guide,mg,-1,cv::Size(ks,ks),cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::boxFilter(guide.mul(guide),mgg,-1,cv::Size(ks,ks),cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::Mat var;cv::max(mgg-mg.mul(mg),0.0,var);
    std::vector<cv::Mat> reg(3);const int tileRows=96;
    for(int ci=0;ci<3;++ci){
        reg[ci].create(sourceLab.size(),CV_32F);
        for(int y0=0;y0<sourceLab.rows;y0+=tileRows){
            const int y1=std::min(sourceLab.rows,y0+tileRows);
            const int coefY0=std::max(0,y0-radius),coefY1=std::min(sourceLab.rows,y1+radius);
            const int srcY0=std::max(0,coefY0-radius),srcY1=std::min(sourceLab.rows,coefY1+radius);
            cv::Mat srcExt;if(ci<2)cv::extractChannel(sourceLab.rowRange(srcY0,srcY1),srcExt,ci+1);else srcExt=guide.rowRange(srcY0,srcY1);
            const cv::Mat guideExt=guide.rowRange(srcY0,srcY1);cv::Mat msExt,mgsExt;
            cv::boxFilter(srcExt,msExt,-1,cv::Size(ks,ks),cv::Point(-1,-1),true,cv::BORDER_REFLECT);
            cv::boxFilter(srcExt.mul(guideExt),mgsExt,-1,cv::Size(ks,ks),cv::Point(-1,-1),true,cv::BORDER_REFLECT);
            const int c0=coefY0-srcY0,c1=coefY1-srcY0;const cv::Mat ms=msExt.rowRange(c0,c1),mgs=mgsExt.rowRange(c0,c1);
            const cv::Mat mgc=mg.rowRange(coefY0,coefY1),varc=var.rowRange(coefY0,coefY1);cv::Mat acoef=(mgs-mgc.mul(ms))/(varc+.0012f),bcoef=ms-acoef.mul(mgc),ma,mb;
            cv::boxFilter(acoef,ma,-1,cv::Size(ks,ks),cv::Point(-1,-1),true,cv::BORDER_REFLECT);
            cv::boxFilter(bcoef,mb,-1,cv::Size(ks,ks),cv::Point(-1,-1),true,cv::BORDER_REFLECT);
            const int o0=y0-coefY0,o1=y1-coefY0;cv::Mat tile=ma.rowRange(o0,o1).mul(guide.rowRange(y0,y1))+mb.rowRange(o0,o1);tile.copyTo(reg[ci].rowRange(y0,y1));
        }
    }
    out.colour.create(sourceLab.size(),CV_32F);out.tone.create(sourceLab.size(),CV_32F);
    const float inner=a.cool?4.0f:5.0f,colOuter=a.cool?26.0f:30.0f,toneOuter=a.cool?28.0f:34.0f,colGamma=a.cool?.94f:1.0f,toneGamma=a.cool?.92f:.96f;
    cv::parallel_for_(cv::Range(0,sourceLab.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){const cv::Vec3f*s=sourceLab.ptr<cv::Vec3f>(y);const float*ra=reg[0].ptr<float>(y),*rb=reg[1].ptr<float>(y),*rl=reg[2].ptr<float>(y);float*cm=out.colour.ptr<float>(y),*tm=out.tone.ptr<float>(y);for(int x=0;x<sourceLab.cols;++x){const float dist=std::hypot(ra[x]-a.a0,rb[x]-a.b0),colour=sceneRangeFalloff(dist,inner,colOuter,colGamma),tone=sceneRangeFalloff(dist,inner,toneOuter,toneGamma),Lw=rl[x]*100.0f;float lumc,lumt;if(m.stage=="night"){lumc=1-smoothstep(34,72,Lw);lumt=1-smoothstep(30,70,Lw);}else if(m.stage=="blue_hour"){lumc=1-smoothstep(50,86,s[x][0]);lumt=1-smoothstep(46,84,s[x][0]);}else{lumc=1-smoothstep(38,78,s[x][0]);lumt=1-smoothstep(36,76,s[x][0]);}cm[x]=clampf(colour*lumc,0,1);tm[x]=clampf(tone*lumt,0,1);}}});
    return out;
}

Quality10SceneTeacher buildQuality10SceneTeacher(const cv::Mat& proxySourceLab,const cv::Mat& proxyCurrentLab,
                                                  const cv::Mat& teacherRgb,const SceneAnalysis& a,const SceneMeta& m){
    Quality10SceneTeacher t;t.stage=m.stage;if(!m.active||(m.stage!="night"&&m.stage!="blue_hour")){t.reason="scene_inactive";return t;}
    if(proxySourceLab.empty()||proxyCurrentLab.empty()||teacherRgb.empty()||proxySourceLab.size()!=proxyCurrentLab.size()||proxySourceLab.size()!=teacherRgb.size()){t.reason="teacher_size_mismatch";return t;}
    const SceneGuidedMasks masks=buildSceneGuidedMasks(proxySourceLab,a,m,proxySourceLab.rows,proxySourceLab.cols);
    const float coreThr=m.stage=="night"?.42f:.28f;uint64_t coreCount=0;for(int y=0;y<masks.colour.rows;++y){const float*p=masks.colour.ptr<float>(y);for(int x=0;x<masks.colour.cols;++x)coreCount+=p[x]>coreThr;}if(coreCount<96){t.reason="teacher_core_small";return t;}
    const cv::Mat teacherLab=rgbToLab(teacherRgb);std::vector<cv::Mat> cur,ref;cv::split(proxyCurrentLab,cur);cv::split(teacherLab,ref);cv::Mat da=ref[1]-cur[1],db=ref[2]-cur[2],dl=ref[0]-cur[0],wa(masks.colour.size(),CV_32F);
    for(int y=0;y<wa.rows;++y){const float*cm=masks.colour.ptr<float>(y);float*wp=wa.ptr<float>(y);for(int x=0;x<wa.cols;++x)wp[x]=clampf((cm[x]-.18f)/.62f,0,1);}
    t.lut_a=fitQuality10SceneLut101(cur[0],da,wa,.12f,20,.88f);t.lut_b=fitQuality10SceneLut101(cur[0],db,wa,.12f,20,.88f);
    std::vector<float> vals,fallback;vals.reserve(dl.total()/4);fallback.reserve(coreCount);for(int y=0;y<dl.rows;++y){const float*dp=dl.ptr<float>(y),*tm=masks.tone.ptr<float>(y),*cm=masks.colour.ptr<float>(y);for(int x=0;x<dl.cols;++x){if(cm[x]>coreThr)fallback.push_back(dp[x]);if(tm[x]>.34f)vals.push_back(dp[x]/std::max(tm[x],.22f));}}
    float shift=0.0f;if(vals.size()>=64){const float lo=percentileVector(vals,10.0),hi=percentileVector(vals,90.0);std::vector<float> vv;vv.reserve(vals.size());for(float v:vals)if(v>=lo&&v<=hi)vv.push_back(v);shift=(vv.size()>=32)?medianInPlace(vv):medianInPlace(vals);}else if(!fallback.empty())shift=medianInPlace(fallback);
    shift=clampf(shift,m.stage=="night"?-18.0f:-8.0f,m.stage=="night"?8.0f:5.0f)*.90f;t.l_shift=shift;t.active=true;t.reason="v65_recursive_proxy_teacher";return t;
}

SceneMeta applyQuality10SceneTeacher(cv::Mat& finalLab,const cv::Mat& sourceLab,const SceneAnalysis& a,SceneMeta m,const Quality10SceneTeacher& teacher){
    if(!m.active||!teacher.active){m.active=false;m.reason=teacher.reason;return m;}CV_Assert(finalLab.type()==CV_32FC3&&sourceLab.type()==CV_32FC3&&finalLab.size()==sourceLab.size());
    const int H=finalLab.rows,W=finalLab.cols,y1=sceneRoiY1(a,m,H);cv::Mat crop=finalLab.rowRange(0,y1),scrop=sourceLab.rowRange(0,y1);const SceneGuidedMasks masks=buildSceneGuidedMasks(scrop,a,m,H,W);const float sampleC=std::max(std::hypot(a.a0,a.b0),4.0f);
    cv::parallel_for_(cv::Range(0,y1),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){cv::Vec3f*f=crop.ptr<cv::Vec3f>(y);const cv::Vec3f*s=scrop.ptr<cv::Vec3f>(y);const float*cm=masks.colour.ptr<float>(y),*tm=masks.tone.ptr<float>(y);for(int x=0;x<W;++x){
        const float ga=std::max(f[x][1],.86f*s[x][1]),gb=std::max(f[x][2],.86f*s[x][2]),gL=(.60f*f[x][0]+.40f*s[x][0])*.01f,gC=std::hypot(ga,gb),warm=std::min(clampf((ga-1.5f)/6.5f,0,1),clampf((gb-2.0f)/8.0f,0,1)),chroma=std::min(clampf((gC-3)/5,0,1),clampf((54-gC)/20,0,1)),lum=std::min(clampf((gL-.14f)/.17f,0,1),clampf((.97f-gL)/.09f,0,1)),skin=clampf(warm*chroma*lum,0,1),skinKeep=clampf(1-.76f*skin,.24f,1),yy=static_cast<float>(y)/std::max(1,H-1),C=std::hypot(s[x][1],s[x][2]),ratio=clampf(C/sampleC,0,2),lower=smoothstep(.46f,.66f,yy),lowsat=1-smoothstep(.42f,.82f,ratio),bottomKeep=clampf(1-.58f*lower*lowsat,.38f,1),local=clampf(skinKeep*bottomKeep,.24f,1),ca=clampf(cm[x]*local,0,1),ta=clampf(tm[x]*(.88f+.12f*local),0,1),z=clampf(f[x][0],0,100);const int iz=std::min(99,std::max(0,static_cast<int>(std::floor(z))));const float frac=z-iz,da=teacher.lut_a[static_cast<size_t>(iz)]+(teacher.lut_a[static_cast<size_t>(iz+1)]-teacher.lut_a[static_cast<size_t>(iz)])*frac,db=teacher.lut_b[static_cast<size_t>(iz)]+(teacher.lut_b[static_cast<size_t>(iz+1)]-teacher.lut_b[static_cast<size_t>(iz)])*frac;f[x][1]+=da*ca;f[x][2]+=db*ca;float target=f[x][0]+teacher.l_shift*ta;if(teacher.l_shift<0)target=std::max(target,.8f+.12f*(f[x][0]-.8f));else if(teacher.l_shift>0)target=std::min(target,99.2f-.12f*(99.2f-f[x][0]));f[x][0]=clampf(target,0,100);
    }}});m.reason="quality10_v65_recursive_proxy_teacher";return m;
}

cv::Mat quantizeProxyRgbToBgr8Rint(const cv::Mat& rgb){
    CV_Assert(rgb.type()==CV_32FC3);
    cv::Mat bgr(rgb.size(),CV_8UC3);
    for(int y=0;y<rgb.rows;++y){
        const cv::Vec3f*s=rgb.ptr<cv::Vec3f>(y);cv::Vec3b*d=bgr.ptr<cv::Vec3b>(y);
        for(int x=0;x<rgb.cols;++x){
            d[x]=cv::Vec3b(npcompat::rintUnitToU8(s[x][2]),
                           npcompat::rintUnitToU8(s[x][1]),
                           npcompat::rintUnitToU8(s[x][0]));
        }
    }
    return bgr;
}


cv::Mat sceneGuidedOne(const cv::Mat& I,const cv::Mat& p,int radius,float eps){
    CV_Assert(I.type()==CV_32F&&p.type()==CV_32F&&I.size()==p.size());
    const cv::Size k(2*radius+1,2*radius+1);cv::Mat mi,mp,mii,mip,var,cov,a,b,ma,mb,tmp;
    cv::boxFilter(I,mi,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::boxFilter(p,mp,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::multiply(I,I,tmp);cv::boxFilter(tmp,mii,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::multiply(I,p,tmp);cv::boxFilter(tmp,mip,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    cv::multiply(mi,mi,tmp);cv::max(mii-tmp,0.0,var);cv::multiply(mi,mp,tmp);cov=mip-tmp;
    cv::divide(cov,var+eps,a);b=mp-a.mul(mi);
    cv::boxFilter(a,ma,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);cv::boxFilter(b,mb,-1,k,cv::Point(-1,-1),true,cv::BORDER_REFLECT);
    return ma.mul(I)+mb;
}

struct SceneFullresFields{
    bool active=false;cv::Mat mask,toneMask,routeMask;
    float areaRatio=0,medianL=0,medianS=0,medianC=0,topStrong=0;
};

SceneFullresFields buildSceneFullresFields(const cv::Mat& sourceRgb,const SceneAnalysis&a,const SceneMeta&m){
    SceneFullresFields out;if(!a.active||!m.active)return out;
    cv::Mat lab=rgbToLab(sourceRgb),hsv;cv::cvtColor(sourceRgb,hsv,cv::COLOR_RGB2HSV);
    std::vector<cv::Mat> lc,hc;cv::split(lab,lc);cv::split(hsv,hc);
    const cv::Mat& L=lc[0];const cv::Mat& aa=lc[1];const cv::Mat& bb=lc[2];const cv::Mat& S=hc[1];
    cv::Mat guide=L*(1.0f/100.0f);const int radius=std::clamp(static_cast<int>(npcompat::roundEven(.0075*std::max(L.rows,L.cols))),8,14);
    cv::Mat ar=sceneGuidedOne(guide,aa,radius,.0012f),br=sceneGuidedOne(guide,bb,radius,.0012f),Lweight;
    if(m.stage=="night")Lweight=100.0f*sceneGuidedOne(guide,guide,radius,.0012f);
    out.mask.create(L.size(),CV_32F);out.toneMask.create(L.size(),CV_32F);out.routeMask.create(L.size(),CV_32F);
    std::vector<float> selectedL,selectedS,selectedC;std::uint64_t topN=0,topStrongN=0;
    for(int y=0;y<L.rows;++y){const float*lp=L.ptr<float>(y),*ap=ar.ptr<float>(y),*bp=br.ptr<float>(y),*sp=S.ptr<float>(y),*lwp=m.stage=="night"?Lweight.ptr<float>(y):nullptr;float*cm=out.mask.ptr<float>(y),*tm=out.toneMask.ptr<float>(y),*rm=out.routeMask.ptr<float>(y);for(int x=0;x<L.cols;++x){
        const float _da=ap[x]-a.a0,_db=bp[x]-a.b0;const float dist=std::sqrt(_da*_da+_db*_db);
        float cc,ct,cr;if(a.cool){cc=sceneRangeFalloff(dist,4,26,.94f);ct=sceneRangeFalloff(dist,4,28,.92f);cr=sceneRangeFalloff(dist,4,22,1.0f);}else{cc=sceneRangeFalloff(dist,5,30,1.0f);ct=sceneRangeFalloff(dist,5,34,.96f);cr=sceneRangeFalloff(dist,5,26,1.04f);}
        float ltc,lcc,lrc;
        if(m.stage=="night"){const float q=lwp[x];ltc=1-smoothstep(30,70,q);lcc=1-smoothstep(34,72,q);lrc=1-smoothstep(32,66,q);}
        else if(m.stage=="blue_hour"){ltc=1-smoothstep(46,84,lp[x]);lcc=1-smoothstep(50,86,lp[x]);lrc=1-smoothstep(48,80,lp[x]);}
        else{const float inner=clampf(a.L0+4.0f,30,52),outer=std::min(86.0f,inner+40.0f);ltc=1-smoothstep(inner,outer,lp[x]);lcc=1-smoothstep(inner+2,outer+2,lp[x]);lrc=1-smoothstep(inner,outer-4,lp[x]);}
        rm[x]=clampf(cr*lrc,0,1);cm[x]=clampf(cc*lcc,0,1);tm[x]=clampf(ct*ltc,0,1);
        if(static_cast<float>(y)/std::max(1,L.rows-1)<.32f){++topN;if(rm[x]>.55f)++topStrongN;}
        if(rm[x]>.30f){selectedL.push_back(lp[x]);selectedS.push_back(sp[x]);selectedC.push_back(std::sqrt(lc[1].ptr<float>(y)[x]*lc[1].ptr<float>(y)[x]+lc[2].ptr<float>(y)[x]*lc[2].ptr<float>(y)[x]));}
    }}
    out.areaRatio=sceneLargestSoftComponentRatio(out.routeMask,.45f);out.topStrong=static_cast<float>(topStrongN)/std::max<std::uint64_t>(1,topN);
    if(!selectedL.empty()){out.medianL=percentileVector(selectedL,50);out.medianS=percentileVector(selectedS,50);out.medianC=percentileVector(selectedC,50);}
    else{out.medianL=a.medianL;out.medianS=a.medianS;out.medianC=a.medianC;}
    out.active=true;return out;
}

cv::Mat revealedCoolSkinCandidate(const cv::Mat& sourceLab,const cv::Mat& baseLab){
    std::vector<cv::Mat> o,c;cv::split(sourceLab,o);cv::split(baseLab,c);cv::Mat rgb=labToRgb(baseLab);
    cv::Mat lm,tex,tmp,raw(baseLab.size(),CV_32F),relaxed(baseLab.size(),CV_32F);
    cv::GaussianBlur(o[0],lm,cv::Size(),1.6,1.6,cv::BORDER_DEFAULT);tmp=o[0]-lm;cv::GaussianBlur(tmp.mul(tmp),tex,cv::Size(),1.25,1.25,cv::BORDER_DEFAULT);cv::sqrt(tex+1e-6f,tex);
    for(int y=0;y<baseLab.rows;++y){const cv::Vec3f*rp=rgb.ptr<cv::Vec3f>(y);const float*L=c[0].ptr<float>(y),*aa=c[1].ptr<float>(y),*bb=c[2].ptr<float>(y),*tp=tex.ptr<float>(y);float*rw=raw.ptr<float>(y),*rr=relaxed.ptr<float>(y);for(int x=0;x<baseLab.cols;++x){const float C=std::hypot(aa[x],bb[x])+1e-6f,R=rp[x][0]*255,G=rp[x][1]*255,B=rp[x][2]*255,plane=1-smoothstep(.65f,3.1f,tp[x]);
        const float ca=smoothstep(-1,2,aa[x])*(1-smoothstep(12,19,aa[x])),cb=smoothstep(-10,-3,bb[x])*(1-smoothstep(17,24,bb[x])),cc=1-smoothstep(18,27,C),cl=smoothstep(20,35,L[x])*(1-smoothstep(87,96,L[x])),rg=smoothstep(-.5f,4,R-G),rb=smoothstep(-5,5,R-B);
        rw[x]=clampf(ca*cb*cc*cl*(.30f+.70f*plane)*rg*rb,0,1);
        const float ra=smoothstep(-5,-1,aa[x])*(1-smoothstep(15,22,aa[x])),rbb=smoothstep(-16,-8,bb[x])*(1-smoothstep(22,30,bb[x])),rc=1-smoothstep(23,31,C),rl=smoothstep(14,27,L[x])*(1-smoothstep(92,98,L[x])),rrg=smoothstep(-3.5f,2,R-G),rrb=smoothstep(-9,2,R-B);
        rr[x]=clampf(ra*rbb*rc*rl*rrg*rrb,0,1)*smoothstep(.38f,.72f,plane);
    }}
    cv::GaussianBlur(raw,raw,cv::Size(),1.25,1.25,cv::BORDER_DEFAULT);cv::GaussianBlur(relaxed,relaxed,cv::Size(),.85,.85,cv::BORDER_DEFAULT);
    cv::Mat seed,allowed;cv::threshold(raw,seed,.17,1,cv::THRESH_BINARY);cv::threshold(relaxed,allowed,.055,1,cv::THRESH_BINARY);seed.convertTo(seed,CV_8U);allowed.convertTo(allowed,CV_8U);
    cv::Mat grow=seed.clone(),k3=cv::getStructuringElement(cv::MORPH_ELLIPSE,cv::Size(3,3));
    for(int i=0;i<24;++i){cv::Mat nxt;cv::dilate(grow,nxt,k3);cv::bitwise_and(nxt,allowed,nxt);cv::max(nxt,seed,nxt);cv::Mat diff;cv::compare(nxt,grow,diff,cv::CMP_NE);if(cv::countNonZero(diff)==0)break;grow=nxt;}
    cv::morphologyEx(grow,grow,cv::MORPH_CLOSE,cv::getStructuringElement(cv::MORPH_ELLIPSE,cv::Size(5,5)));
    cv::Mat labels,stats,centroids;const int n=cv::connectedComponentsWithStats(grow,labels,stats,centroids,8,CV_32S),area=baseLab.rows*baseLab.cols,minArea=std::max(70,static_cast<int>(area*.00020)),maxArea=static_cast<int>(area*.11);cv::Mat keep(baseLab.size(),CV_8U,cv::Scalar(0));
    for(int id=1;id<n;++id){const int ar=stats.at<int>(id,cv::CC_STAT_AREA);if(ar<minArea||ar>maxArea)continue;int strictN=0,regN=0;double planeSum=0;for(int y=0;y<labels.rows;++y){const int*lp=labels.ptr<int>(y);const unsigned char*sp=seed.ptr<unsigned char>(y);const float*tp=tex.ptr<float>(y);for(int x=0;x<labels.cols;++x)if(lp[x]==id){++regN;strictN+=sp[x]!=0;planeSum+=1-smoothstep(.65f,3.1f,tp[x]);}}if(strictN<std::max(20,static_cast<int>(.012*ar))||regN==0||planeSum/regN<.48)continue;for(int y=0;y<labels.rows;++y){const int*lp=labels.ptr<int>(y);unsigned char*kp=keep.ptr<unsigned char>(y);for(int x=0;x<labels.cols;++x)if(lp[x]==id)kp[x]=1;}}
    if(cv::countNonZero(keep)<64){cv::Mat out;cv::GaussianBlur(raw,out,cv::Size(),2.0,2.0,cv::BORDER_DEFAULT);return out;}
    cv::Mat kf;keep.convertTo(kf,CV_32F);cv::Mat interior=raw.clone();for(int y=0;y<interior.rows;++y){float*ip=interior.ptr<float>(y);const float*kp=kf.ptr<float>(y),*rp=relaxed.ptr<float>(y),*rawp=raw.ptr<float>(y);for(int x=0;x<interior.cols;++x)ip[x]=std::max(rawp[x],kp[x]*(.86f+.14f*rp[x]));}cv::GaussianBlur(interior,interior,cv::Size(),2.4,2.4,cv::BORDER_DEFAULT);cv::min(interior,1.0,interior);cv::max(interior,0.0,interior);return interior;
}

cv::Mat sceneRouteSkinProtect(const cv::Mat& sourceLab,const cv::Mat& baseLab){
    cv::Mat support=adaptiveSkinSupport(sourceLab,baseLab,true),revealed=revealedCoolSkinCandidate(sourceLab,baseLab),strict(sourceLab.size(),CV_32F);
    for(int y=0;y<strict.rows;++y){const float*s=support.ptr<float>(y),*r=revealed.ptr<float>(y);float*o=strict.ptr<float>(y);for(int x=0;x<strict.cols;++x)o[x]=clampf(std::max(smoothstep(.10f,.46f,s[x]),.94f*r[x]),0,1);}
    cv::GaussianBlur(strict,strict,cv::Size(),1.25,1.25,cv::BORDER_DEFAULT);cv::min(strict,1.0,strict);cv::max(strict,0.0,strict);return strict;
}

cv::Mat sceneBottomLowsatRelief(const cv::Mat& sourceRgb,const SceneFullresFields& f,const SceneAnalysis&a){
    cv::Mat zero(f.mask.size(),CV_32F,cv::Scalar(0));if(f.mask.empty()||f.medianS<.085f)return zero;
    cv::Mat hsv,lab;cv::cvtColor(sourceRgb,hsv,cv::COLOR_RGB2HSV);lab=rgbToLab(sourceRgb);std::vector<cv::Mat> hc,lc;cv::split(hsv,hc);cv::split(lab,lc);const cv::Mat&S=hc[1];const cv::Mat&L=lc[0];cv::Mat C;cv::magnitude(lc[1],lc[2],C);
    const float skyS=clampf(f.medianS,0,1),skyC=std::max(std::hypot(a.a0,a.b0),1e-4f),sigma=std::max(2.0,.0022*std::max(L.rows,L.cols));cv::Mat Sl,Cl;cv::GaussianBlur(S,Sl,cv::Size(),sigma,sigma,cv::BORDER_DEFAULT);cv::GaussianBlur(C,Cl,cv::Size(),sigma,sigma,cv::BORDER_DEFAULT);
    cv::Mat relief0(L.size(),CV_32F),candidate(L.size(),CV_8U,cv::Scalar(0));int cand=0;
    for(int y=0;y<L.rows;++y){const float yy=static_cast<float>(y)/std::max(1,L.rows-1),*sp=S.ptr<float>(y),*sl=Sl.ptr<float>(y),*cp=C.ptr<float>(y),*cl=Cl.ptr<float>(y),*lp=L.ptr<float>(y),*mp=f.mask.ptr<float>(y);float*rp=relief0.ptr<float>(y);unsigned char*qp=candidate.ptr<unsigned char>(y);for(int x=0;x<L.cols;++x){const float sr=clampf(sl[x]/std::max(skyS,1e-4f),0,1.25f),cr=clampf(cl[x]/skyC,0,1.25f),sg=std::max(skyS-sl[x],0.0f),cg=std::max(skyC-cl[x],0.0f),pr=clampf(.12f*sr+.88f*cr,0,1),keep=.10f+.55f*std::pow(pr,3.0f),sgate=smoothstep(std::max(.004f,.012f*skyS),std::max(.024f,.070f*skyS),sg),cgate=smoothstep(std::max(.45f,.018f*skyC),std::max(2.4f,.10f*skyC),cg),dg=std::max(.25f*sgate,cgate);rp[x]=(1-keep)*dg;const bool q=yy>=.48f&&mp[x]>.075f&&lp[x]>30&&lp[x]<93&&(sp[x]<skyS*.97f||cp[x]<skyC*.82f);qp[x]=q?1:0;cand+=q;}}
    if(cand<std::max(260,static_cast<int>(.0010*L.total())))return zero;
    const int crad=std::max(1,static_cast<int>(npcompat::roundEven(.0024*std::min(L.rows,L.cols)))),orad=std::max(1,static_cast<int>(npcompat::roundEven(.0012*std::min(L.rows,L.cols))));cv::morphologyEx(candidate,candidate,cv::MORPH_CLOSE,cv::Mat::ones(2*crad+1,2*crad+1,CV_8U));cv::morphologyEx(candidate,candidate,cv::MORPH_OPEN,cv::Mat::ones(2*orad+1,2*orad+1,CV_8U));
    cv::Mat labels,stats,centroids;const int n=cv::connectedComponentsWithStats(candidate,labels,stats,centroids,8,CV_32S),minArea=std::max(120,static_cast<int>(.0030*L.total()));cv::Mat keep(L.size(),CV_8U,cv::Scalar(0));
    for(int id=1;id<n;++id){const int ar=stats.at<int>(id,cv::CC_STAT_AREA);if(ar<minArea)continue;const int x0=stats.at<int>(id,cv::CC_STAT_LEFT),y0=stats.at<int>(id,cv::CC_STAT_TOP),w=stats.at<int>(id,cv::CC_STAT_WIDTH),h=stats.at<int>(id,cv::CC_STAT_HEIGHT);const float ymax=static_cast<float>(y0+h-1)/std::max(1,L.rows-1),hf=static_cast<float>(h)/std::max(1,L.rows),wf=static_cast<float>(w)/std::max(1,L.cols);if(ymax<.70f||(ymax<.86f&&hf<.085f&&wf<.16f))continue;for(int y=0;y<labels.rows;++y){const int*lp=labels.ptr<int>(y);unsigned char*kp=keep.ptr<unsigned char>(y);for(int x=0;x<labels.cols;++x)if(lp[x]==id)kp[x]=1;}}
    if(cv::countNonZero(keep)==0)return zero;cv::Mat component;keep.convertTo(component,CV_32F);cv::GaussianBlur(component,component,cv::Size(),std::max(2.0,.0028*std::max(L.rows,L.cols)),0,cv::BORDER_DEFAULT);
    cv::Mat out(L.size(),CV_32F);for(int y=0;y<L.rows;++y){const float yy=static_cast<float>(y)/std::max(1,L.rows-1),*co=component.ptr<float>(y),*mp=f.mask.ptr<float>(y),*r0=relief0.ptr<float>(y),*lp=L.ptr<float>(y);float*op=out.ptr<float>(y);for(int x=0;x<L.cols;++x){const float family=smoothstep(.055f,.32f,mp[x]),lower=smoothstep(.44f,.58f,yy),lum=smoothstep(28,43,lp[x])*(1-smoothstep(91,97,lp[x])),core=clampf(co[x]*(.82f+.18f*family),0,1);op[x]=core*lower*r0[x]*lum;}}
    cv::GaussianBlur(out,out,cv::Size(),std::max(1.4,.0016*std::max(L.rows,L.cols)),0,cv::BORDER_DEFAULT);cv::min(out,.88,out);cv::max(out,0.0,out);return out;
}

SceneMeta applySceneOwner(cv::Mat& finalLab,const cv::Mat& sourceLab,const cv::Mat& sourceRgb,cv::Mat* ownerAlpha,
                         const SceneAnalysis* preAnalysis,const SceneMeta* preRoute,const SceneFullresFields* preFields,
                         const cv::Mat* preSkinProtect){
    SceneAnalysis localA;SceneMeta localR;SceneFullresFields localF;
    const SceneAnalysis* ap=preAnalysis;if(!ap){localA=analyzeSceneTopColourRange(sourceRgb);ap=&localA;}
    const SceneMeta* rp=preRoute;if(!rp){localR=routeScene(sourceRgb,*ap);rp=&localR;}
    SceneMeta m=*rp;if(!m.active)return m;
    const SceneFullresFields* fp=preFields;if(!fp){localF=buildSceneFullresFields(sourceRgb,*ap,m);fp=&localF;}
    const SceneFullresFields& f=*fp;if(!f.active||f.mask.empty())return m;
    CV_Assert(finalLab.type()==CV_32FC3&&sourceLab.type()==CV_32FC3&&sourceRgb.type()==CV_32FC3&&finalLab.size()==sourceLab.size()&&finalLab.size()==f.mask.size());
    const float conf=ap->confidence,over=smoothstep(18,36,f.medianL),toneStrength=m.stage=="blue_hour"?.40f:.75f,sceneStrength=clampf(m.strength,0,1);
    cv::Mat skin=(preSkinProtect&&!preSkinProtect->empty())?*preSkinProtect:sceneRouteSkinProtect(sourceLab,finalLab),bottom=sceneBottomLowsatRelief(sourceRgb,f,*ap);
    std::vector<float> supportL;supportL.reserve(finalLab.total()/4);for(int y=0;y<finalLab.rows;++y){const cv::Vec3f*p=finalLab.ptr<cv::Vec3f>(y);const float*mp=f.mask.ptr<float>(y);for(int x=0;x<finalLab.cols;++x)if(mp[x]>.22f)supportL.push_back(p[x][0]);}
    bool second=supportL.size()>=1200;float q15=0,q30=0,q45=0,q60=0,q75=0,q88=0,q96=0,q99=0;if(second){
        // Python: np.percentile(vals,[15,30,45,60,75,88,96,99]).astype(float32).
        q15=static_cast<float>(npcompat::percentileVectorQ64(supportL,15.0));
        q30=static_cast<float>(npcompat::percentileVectorQ64(supportL,30.0));
        q45=static_cast<float>(npcompat::percentileVectorQ64(supportL,45.0));
        q60=static_cast<float>(npcompat::percentileVectorQ64(supportL,60.0));
        q75=static_cast<float>(npcompat::percentileVectorQ64(supportL,75.0));
        q88=static_cast<float>(npcompat::percentileVectorQ64(supportL,88.0));
        q96=static_cast<float>(npcompat::percentileVectorQ64(supportL,96.0));
        q99=static_cast<float>(npcompat::percentileVectorQ64(supportL,99.0));
    }
    std::vector<float> cx,cy;if(second){const float span=std::max(q96-q30,8.0f),d30=clampf(.045f*span,.8f,2.4f),d45=clampf(.080f*span,1.4f,4.2f),d60=clampf(.125f*span,2.2f,6.8f),d75=clampf(.165f*span,3,9),d88=clampf(.105f*span,1.8f,5.8f);cx={0,q15,q30,q45,q60,q75,q88,q96,q99,100};cy={0,std::max(0.0f,q15-.2f*d30),std::max(0.0f,q30-d30),std::max(0.0f,q45-d45),std::max(0.0f,q60-d60),std::max(0.0f,q75-d75),std::max(0.0f,q88-d88),q96,q99,100};for(size_t i=1;i<cx.size();++i){if(cx[i]<=cx[i-1])cx[i]=cx[i-1]+1e-3f;cy[i]=std::max(cy[i],cy[i-1]+1e-3f);}cy.back()=100;}
    cv::Mat rawDelta(finalLab.size(),CV_32FC2),toneAlpha(finalLab.size(),CV_32F),colourAlpha(finalLab.size(),CV_32F),styledL(finalLab.size(),CV_32F);
    const float satReduce=ap->cool?clampf(.15f+.04f*conf,.15f,.20f):clampf(.16f+.06f*conf,.16f,.25f),hueStrength=ap->cool?clampf(.10f+.06f*conf,.10f,.16f):0.0f,sampleC=std::max(std::hypot(ap->a0,ap->b0),1e-4f),tua=ap->a0/sampleC,tub=ap->b0/sampleC;
    const std::vector<float>x1={0,8,18,28,40,55,72,88,100},yc={0,2,4,6,10,18,38,72,100},yd={0,6,12,20,30,45,66,85,100};const float curveMix=ap->cool?clampf((.75f+.18f*over)*conf,0,.90f):clampf((.16f+.08f*over)*conf,0,.28f),densityDrop=ap->cool?(.86f+1.35f*over)*conf:0.0f;
    for(int y=0;y<finalLab.rows;++y){const cv::Vec3f*p=finalLab.ptr<cv::Vec3f>(y);const float*mp=f.mask.ptr<float>(y),*tp=f.toneMask.ptr<float>(y),*sp=skin.ptr<float>(y),*bp=bottom.ptr<float>(y);cv::Vec2f*dp=rawDelta.ptr<cv::Vec2f>(y);float*ta=toneAlpha.ptr<float>(y),*ca=colourAlpha.ptr<float>(y),*sl=styledL.ptr<float>(y);for(int x=0;x<finalLab.cols;++x){const float Lc=p[x][0],aa=p[x][1],bb=p[x][2],C=std::sqrt(aa*aa+bb*bb)+1e-6f,satWeight=clampf(1-.84f*smoothstep(34,58,Lc),.14f,1),Ct=C*(1-satReduce*satWeight);float na=aa/C,nb=bb/C;if(ap->cool){na=(1-hueStrength)*na+hueStrength*tua;nb=(1-hueStrength)*nb+hueStrength*tub;const float nm=std::hypot(na,nb)+1e-6f;na/=nm;nb/=nm;}dp[x][0]=na*Ct-aa;dp[x][1]=nb*Ct-bb;
        float st=clampf(Lc*(1-curveMix)+interpSceneCurve(Lc,x1,ap->cool?yc:yd)*curveMix,0,100);if(densityDrop>0)st=clampf(st-densityDrop*smoothstep(10,24,st)*(1-smoothstep(50,72,st)),0,100);
        if(second){const float lumw=.22f+.78f*smoothstep(q30,q88,Lc),core=1-.62f*smoothstep(q96,std::max(q99,q96+.8f),Lc),dynMask=clampf(mp[x]*lumw*core*(.68f+.32f*(1-mp[x])),0,1),mapped2=interpSceneCurve(st,cx,cy),secondStrength=clampf(.78f+.16f*over,.78f,.94f);st=clampf(st+(mapped2-st)*dynMask*secondStrength,0,100);}
        st=clampf(Lc+(st-Lc)*toneStrength,0,100);sl[x]=st;const float bottomKeep=clampf(1-.55f*bp[x],.35f,1),skinKeep=clampf(1-.72f*sp[x],.28f,1),local=clampf(bottomKeep*skinKeep,.24f,1);ca[x]=clampf(mp[x]*sceneStrength*local,0,1);const float toneKeep=ap->cool?clampf((.90f+.10f*bottomKeep)*(.86f+.14f*skinKeep),.42f,1):local;float av=clampf(tp[x]*sceneStrength*toneKeep,0,1);if(ap->cool){const float hk=toneStrength<=.50f?(1-.90f*smoothstep(second?q88:62.0f,second?q99:92.0f,Lc)):(1-.72f*smoothstep(second?q96:78.0f,second?q99:94.0f,Lc));av*=hk;}ta[x]=av;
    }}
    std::vector<cv::Mat> ch;cv::split(finalLab,ch);const int corrRadius=std::clamp(static_cast<int>(npcompat::roundEven(.0040*std::max(finalLab.rows,finalLab.cols))),5,9);cv::Mat guide=ch[0]*(1.0f/100.0f),da(finalLab.size(),CV_32F),db(finalLab.size(),CV_32F);for(int y=0;y<finalLab.rows;++y){const cv::Vec2f*d=rawDelta.ptr<cv::Vec2f>(y);float*a=da.ptr<float>(y),*b=db.ptr<float>(y);for(int x=0;x<finalLab.cols;++x){a[x]=d[x][0];b[x]=d[x][1];}}da=sceneGuidedOne(guide,da,corrRadius,.0010f);db=sceneGuidedOne(guide,db,corrRadius,.0010f);
    for(int y=0;y<finalLab.rows;++y){cv::Vec3f*p=finalLab.ptr<cv::Vec3f>(y);const float*ca=colourAlpha.ptr<float>(y),*ta=toneAlpha.ptr<float>(y),*sl=styledL.ptr<float>(y),*da0=da.ptr<float>(y),*db0=db.ptr<float>(y);for(int x=0;x<finalLab.cols;++x){p[x][0]=clampf(p[x][0]+(sl[x]-p[x][0])*ta[x],0,100);p[x][1]+=da0[x]*ca[x];p[x][2]+=db0[x]*ca[x];}}
    if(ownerAlpha)toneAlpha.copyTo(*ownerAlpha);m.coverage=f.areaRatio;return m;
}




bool applyFinalBlueMaterialProtect(const cv::Mat& sourceLab,cv::Mat& rgb,const ColorAnalysis& c){
    if(c.branch_name.find("severe_cast")==std::string::npos && c.branch!="global_cast")return false;
    const cv::Mat orig=labToRgb(sourceLab);cv::Mat hsv0,hsv1;cv::cvtColor(orig,hsv0,cv::COLOR_RGB2HSV);cv::cvtColor(rgb,hsv1,cv::COLOR_RGB2HSV);std::vector<cv::Mat> a,b;cv::split(hsv0,a);cv::split(hsv1,b);
    cv::Mat hcos(hsv0.size(),CV_32F),hsin(hsv0.size(),CV_32F);for(int y=0;y<hsv0.rows;++y){const float*h=a[0].ptr<float>(y);float*co=hcos.ptr<float>(y),*si=hsin.ptr<float>(y);for(int x=0;x<hsv0.cols;++x){const float r=deg2rad(h[x]);co[x]=std::cos(r);si[x]=std::sin(r);}}cv::GaussianBlur(hcos,hcos,cv::Size(),3.5);cv::GaussianBlur(hsin,hsin,cv::Size(),3.5);cv::Mat coh,protect(hsv0.size(),CV_32F);cv::magnitude(hcos,hsin,coh);
    uint64_t cov=0;for(int y=0;y<hsv0.rows;++y){const float*h0=a[0].ptr<float>(y),*s0=a[1].ptr<float>(y),*v0=a[2].ptr<float>(y),*cp=coh.ptr<float>(y);float*p=protect.ptr<float>(y);for(int x=0;x<hsv0.cols;++x){const float bd=std::min(std::abs(h0[x]-220.0f),std::abs(h0[x]-240.0f)),blue=1-smoothstep(24,62,bd),sat=smoothstep(.34f,.62f,s0[x]),val=smoothstep(.18f,.38f,v0[x]);p[x]=clampf(blue*sat*val*smoothstep(.80f,.95f,cp[x]),0,1);}}
    cv::GaussianBlur(protect,protect,cv::Size(),2.0,2.0,cv::BORDER_DEFAULT);for(int y=0;y<protect.rows;++y){const float*p=protect.ptr<float>(y);for(int x=0;x<protect.cols;++x)cov+=p[x]>.08f;}if(static_cast<float>(cov)/std::max<size_t>(1,protect.total())<.001f)return false;
    constexpr float gain=.55f;for(int y=0;y<hsv1.rows;++y){const float*h0=a[0].ptr<float>(y),*s0=a[1].ptr<float>(y),*p=protect.ptr<float>(y);float*h1=b[0].ptr<float>(y),*s1=b[1].ptr<float>(y);for(int x=0;x<hsv1.cols;++x){const float gp=gain*p[x];float h=h1[x]*(1-gp)+h0[x]*gp;h=std::fmod(h,360.0f);if(h<0)h+=360.0f;h1[x]=h;s1[x]=clampf(s1[x]*(1-gp)+std::max(s0[x],s1[x])*gp,0,1);}}
    cv::merge(b,hsv1);cv::cvtColor(hsv1,rgb,cv::COLOR_HSV2RGB);cv::min(rgb,1.0,rgb);cv::max(rgb,0.0,rgb);return true;
}

bool applyFinalPortraitContextBalance(const cv::Mat& sourceLab,cv::Mat& rgb,cv::Mat& ownedLumaDelta){
    cv::Mat outLab=rgbToLab(rgb),support=adaptiveSkinSupport(sourceLab,outLab,true);cv::GaussianBlur(support,support,cv::Size(),1.6,1.6,cv::BORDER_DEFAULT);uint64_t scov=0;double smax=0;for(int y=0;y<support.rows;++y){const float*p=support.ptr<float>(y);for(int x=0;x<support.cols;++x){scov+=p[x]>.10f;smax=std::max<double>(smax,p[x]);}}const float cov=static_cast<float>(scov)/std::max<size_t>(1,support.total());if(cov<.03f||cov>.28f)return false;
    cv::Mat subj(support.size(),CV_32F);for(int y=0;y<support.rows;++y){const float*sp=support.ptr<float>(y);float*op=subj.ptr<float>(y);const float yn=static_cast<float>(y)/std::max(1,support.rows-1)-.5f;for(int x=0;x<support.cols;++x){const float xn=static_cast<float>(x)/std::max(1,support.cols-1)-.5f,center=std::exp(-(xn*xn/.19f+yn*yn/.20f));op[x]=clampf(std::max(sp[x],static_cast<float>(.55*smax)*center),0,1);}}cv::GaussianBlur(subj,subj,cv::Size(),8.0,8.0,cv::BORDER_DEFAULT);cv::Mat ring;cv::max(subj-support,0.0,ring);cv::GaussianBlur(ring,ring,cv::Size(),4.0,4.0,cv::BORDER_DEFAULT);
    ownedLumaDelta.create(outLab.size(),CV_32F);for(int y=0;y<outLab.rows;++y){const cv::Vec3f*s=sourceLab.ptr<cv::Vec3f>(y);cv::Vec3f*o=outLab.ptr<cv::Vec3f>(y);const float*sp=support.ptr<float>(y),*rp=ring.ptr<float>(y);float*dp=ownedLumaDelta.ptr<float>(y);for(int x=0;x<outLab.cols;++x){const float lift=smoothstep(1.0f,8.0f,std::max(o[x][0]-s[x][0],0.0f)),dl=2.2f*rp[x]*(.45f+.55f*lift),redloss=smoothstep(0.0f,8.0f,std::max(s[x][1]-o[x][1],0.0f)),warm=sp[x]*(.45f+.55f*lift);dp[x]=dl;o[x][0]=clampf(o[x][0]+dl,0,100);o[x][1]+=.55f*redloss*warm;o[x][2]+=.15f*redloss*warm;}}
    rgb=labToRgb(outLab);return true;
}

bool applyFinalLowSatSceneDensityBoost(const cv::Mat& sourceLab,cv::Mat& rgb,const SceneMeta& scene){
    if(!scene.active || (scene.stage!="night"&&scene.stage!="blue_hour"))return false;
    cv::Mat hsv;cv::cvtColor(rgb,hsv,cv::COLOR_RGB2HSV);std::vector<cv::Mat> hc;cv::split(hsv,hc);
    std::vector<float> sv;sv.reserve(hc[1].total());double ssum=0.0;
    for(int y=0;y<hc[1].rows;++y){const float*p=hc[1].ptr<float>(y);for(int x=0;x<hc[1].cols;++x){sv.push_back(p[x]);ssum+=p[x];}}
    const float med=percentileVector(sv,50.0),mean=static_cast<float>(ssum/std::max<size_t>(1,hc[1].total()));
    if(med<.08f||med>.30f||mean>.34f)return false;
    const cv::Mat curLab=rgbToLab(rgb),skin=adaptiveSkinSupport(sourceLab,curLab,true);cv::Mat w(rgb.size(),CV_32F);
    for(int y=0;y<rgb.rows;++y){const float*S=hc[1].ptr<float>(y),*V=hc[2].ptr<float>(y),*sk=skin.ptr<float>(y);float*wp=w.ptr<float>(y);for(int x=0;x<rgb.cols;++x){const float cb=smoothstep(.06f,.20f,S[x])*(1-smoothstep(.55f,.78f,S[x]));const float md=(1-smoothstep(.78f,.96f,V[x]))*smoothstep(.08f,.28f,V[x]);wp[x]=clampf(cb*md*(1-.85f*sk[x]),0,1);}}
    cv::GaussianBlur(w,w,cv::Size(),1.4,1.4,cv::BORDER_DEFAULT);uint64_t active=0;for(int y=0;y<w.rows;++y){const float*p=w.ptr<float>(y);for(int x=0;x<w.cols;++x)active+=p[x]>.08f;}if(static_cast<float>(active)/std::max<size_t>(1,w.total())<.01f)return false;
    constexpr float density=.16f;
    for(int y=0;y<hsv.rows;++y){float*S=hc[1].ptr<float>(y),*V=hc[2].ptr<float>(y);const float*wp=w.ptr<float>(y);for(int x=0;x<hsv.cols;++x){V[x]=clampf(V[x]*(1-.12f*wp[x]),0,1);S[x]=clampf(S[x]*(1+density*wp[x]),0,1);}}
    cv::merge(hc,hsv);cv::cvtColor(hsv,rgb,cv::COLOR_HSV2RGB);cv::min(rgb,1.0,rgb);cv::max(rgb,0.0,rgb);return true;
}

cv::Mat sceneDarkChromaCheckpoint(const cv::Mat& sourceLab,const cv::Mat& rgb,const SceneMeta& m,const cv::Mat& skin){
    if(!m.active||m.stage!="night")return rgb;
    cv::Mat lab=rgbToLab(rgb);CV_Assert(lab.size()==sourceLab.size());
    cv::Mat w(lab.rows,lab.cols,CV_32F);
    cv::parallel_for_(cv::Range(0,lab.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){
        const cv::Vec3f*s=sourceLab.ptr<cv::Vec3f>(y);const cv::Vec3f*q=lab.ptr<cv::Vec3f>(y);const float*sp=skin.ptr<float>(y);float*wp=w.ptr<float>(y);
        for(int x=0;x<lab.cols;++x){const float C=std::hypot(q[x][1],q[x][2]),dL=std::max(q[x][0]-s[x][0],0.0f);
            float z=(1.0f-smoothstep(52.0f,68.0f,s[x][0]))*smoothstep(12.0f,26.0f,C)*(.45f+.55f*smoothstep(.5f,5.0f,dL));
            z*=clampf(1.0f-.995f*smoothstep(.03f,.45f,clampf(sp[x],0,1)),.005f,1.0f);wp[x]=clampf(z,0,1);}
    }});
    cv::GaussianBlur(w,w,cv::Size(),1.20,1.20,cv::BORDER_DEFAULT);
    cv::parallel_for_(cv::Range(0,lab.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){cv::Vec3f*q=lab.ptr<cv::Vec3f>(y);const float*wp=w.ptr<float>(y);for(int x=0;x<lab.cols;++x){const float sc=1.0f-.28f*wp[x];q[x][1]*=sc;q[x][2]*=sc;}}});
    return labToRgb(lab); // explicit Python RGB checkpoint after dark-chroma owner
}

cv::Mat sceneDarkEndpointCheckpoint(const cv::Mat& rgb,const SceneMeta& m,const cv::Mat& skin){
    if(!m.active||m.stage!="night")return rgb;
    cv::Mat lab=rgbToLab(rgb),endpoint(lab.rows,lab.cols,CV_32F);
    const float strength=.17f*(.62f+.38f*clampf(m.score,0,1));
    cv::parallel_for_(cv::Range(0,lab.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){const cv::Vec3f*q=lab.ptr<cv::Vec3f>(y);const float*sp=skin.ptr<float>(y);float*ep=endpoint.ptr<float>(y);for(int x=0;x<lab.cols;++x){float z=1.0f-smoothstep(0.0f,20.0f,q[x][0]);z*=clampf(1.0f-.92f*smoothstep(.03f,.40f,clampf(sp[x],0,1)),.08f,1.0f);ep[x]=clampf(z,0,1);}}});
    cv::GaussianBlur(endpoint,endpoint,cv::Size(),1.15,1.15,cv::BORDER_DEFAULT);
    cv::parallel_for_(cv::Range(0,lab.rows),[&](const cv::Range&r){for(int y=r.start;y<r.end;++y){cv::Vec3f*q=lab.ptr<cv::Vec3f>(y);const float*ep=endpoint.ptr<float>(y);for(int x=0;x<lab.cols;++x){const float sc=1.0f-strength*ep[x];q[x][1]*=sc;q[x][2]*=sc;}}});
    return labToRgb(lab); // explicit Python RGB checkpoint after endpoint taper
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
    return v2::guidedFilterExact(I,p,radius,eps);
}



cv::Mat applyLowkeyShadowBaseLift(const cv::Mat& sourceL,const cv::Mat& globalL,const std::vector<float>& toneLut,const SceneMeta& sceneRoute){
    // Python _arch_lowkey_shadow_base_lift: scene routes own luminance and suppress this owner.
    if(sceneRoute.active)return globalL;
    std::vector<float> v;v.reserve(sourceL.total());for(int y=0;y<sourceL.rows;++y){const float*p=sourceL.ptr<float>(y);v.insert(v.end(),p,p+sourceL.cols);}
    const float q10=percentileVector(v,10),q25=percentileVector(v,25),q50=percentileVector(v,50),q90=percentileVector(v,90);
    const float shadowSpan=std::max(q25-q10,1e-4f),compression=clampf((18-shadowSpan)/10,0,1),darkness=clampf((34-q50)/10,0,1),bodyShift=lutInterp(toneLut,q50)-q50,modelNotLifting=1-smoothstep(.25f,2.0f,bodyShift),upperDark=clampf((76-q90)/18,0,1),need=clampf(compression*darkness*modelNotLifting*(.80f+.20f*upperDark),0,1);
    if(need<.10f)return globalL;
    const int radius=std::max(12,static_cast<int>(npcompat::roundEven(std::min(sourceL.rows,sourceL.cols)*.025)));
    const cv::Mat base=guidedOneCpu(globalL,globalL,radius,16.0f),sourceBase=guidedOneCpu(sourceL,sourceL,radius,16.0f);
    cv::Mat lift(sourceL.size(),CV_32F);const float maxLift=5.2f*need;
    for(int y=0;y<lift.rows;++y){const float*b=base.ptr<float>(y),*sb=sourceBase.ptr<float>(y);float*o=lift.ptr<float>(y);for(int x=0;x<lift.cols;++x)o[x]=maxLift*smoothstep(3,12,b[x])*(1-smoothstep(36,58,b[x]))*smoothstep(1.8f,7.5f,sb[x]);}
    lift=guidedOneCpu(lift,lift,radius,1.0f);cv::Mat out=globalL+lift;cv::min(out,100.0,out);cv::max(out,0.0,out);return out;
}

void applySceneGlobalToneOwnership(const cv::Mat& sourceL,cv::Mat& mappedL,const SceneMeta& route,const SceneFullresFields& fields){
    if(!route.active||!fields.active||fields.mask.empty())return;
    const float reduction=route.stage=="blue_hour"?.45f:.30f;
    CV_Assert(sourceL.type()==CV_32F&&mappedL.type()==CV_32F&&fields.mask.type()==CV_32F&&sourceL.size()==fields.mask.size());
    for(int y=0;y<mappedL.rows;++y){const float*s=sourceL.ptr<float>(y),*m=fields.mask.ptr<float>(y);float*o=mappedL.ptr<float>(y);for(int x=0;x<mappedL.cols;++x)o[x]=s[x]+(o[x]-s[x])*(1-reduction*clampf(m[x],0,1));}
}

cv::Mat lockRgbToCachedL(const cv::Mat& rgb,const cv::Mat& referenceL){
    CV_Assert(rgb.type()==CV_32FC3 && referenceL.type()==CV_32F && rgb.size()==referenceL.size());
    cv::Mat lab=rgbToLab(rgb);
    // Use split/merge because an interleaved Lab Mat has no direct writable channel view.
    // the authoritative float32 L* field exact before the RGB round trip.
    std::vector<cv::Mat> ch;cv::split(lab,ch);referenceL.copyTo(ch[0]);cv::merge(ch,lab);
    cv::Mat out=labToRgb(lab);
    return out;
}

cv::Mat adoptSceneLcacheRgb(const cv::Mat& rgb,const cv::Mat& referenceL,const cv::Mat& ownerAlpha,const SceneMeta& scene,cv::Mat* adoptedLOut=nullptr){
    CV_Assert(rgb.type()==CV_32FC3 && referenceL.type()==CV_32F && ownerAlpha.type()==CV_32F);
    CV_Assert(rgb.size()==referenceL.size() && rgb.size()==ownerAlpha.size());
    if(!scene.active){if(adoptedLOut)*adoptedLOut=referenceL.clone();return lockRgbToCachedL(rgb,referenceL);}
    cv::Mat prop=rgbToLab(rgb);std::vector<cv::Mat> ch;cv::split(prop,ch);const cv::Mat& proposalL=ch[0];
    std::vector<float> validAlpha;validAlpha.reserve(ownerAlpha.total()/4+1);
    for(int y=0;y<ownerAlpha.rows;++y){const float*a=ownerAlpha.ptr<float>(y);for(int x=0;x<ownerAlpha.cols;++x)if(a[x]>.02f)validAlpha.push_back(clampf(a[x],0,1));}
    const float alphaPeak=validAlpha.empty()?0.0f:percentileVector(validAlpha,99.0);if(alphaPeak<=1e-6f){if(adoptedLOut)*adoptedLOut=referenceL.clone();return lockRgbToCachedL(rgb,referenceL);}
    const bool night=scene.stage=="night";const float refHi=night?92.0f:98.0f;
    std::vector<float> shifts;shifts.reserve(validAlpha.size());std::size_t coreCount=0;
    for(int y=0;y<referenceL.rows;++y){const float*r=referenceL.ptr<float>(y),*a=ownerAlpha.ptr<float>(y),*p=proposalL.ptr<float>(y);for(int x=0;x<referenceL.cols;++x){const float aa=clampf(a[x],0,1),an=clampf(aa/std::max(alphaPeak,1e-6f),0,1);if(an>.72f&&r[x]>2.0f&&r[x]<refHi){++coreCount;shifts.push_back((p[x]-r[x])/std::max(aa,.04f));}}}
    if(coreCount<512||shifts.empty()){if(adoptedLOut)*adoptedLOut=referenceL.clone();return lockRgbToCachedL(rgb,referenceL);}
    // Python trims with np.percentile(samples,[8,92]).astype(float32): vector-q is
    // interpolated in float64 before the explicit float32 cast.
    const float lo=static_cast<float>(npcompat::percentileVectorQ64(shifts,8.0));
    const float hi=static_cast<float>(npcompat::percentileVectorQ64(shifts,92.0));
    std::vector<float> trimmed;trimmed.reserve(shifts.size());for(float v:shifts)if(v>=lo&&v<=hi)trimmed.push_back(v);
    float fullShift=npcompat::median(trimmed.size()>=64?trimmed:shifts);fullShift=night?clampf(fullShift,-18.0f,10.0f):clampf(fullShift,-22.0f,18.0f);
    cv::Mat raw(referenceL.size(),CV_32F);for(int y=0;y<raw.rows;++y){float*o=raw.ptr<float>(y);const float*a=ownerAlpha.ptr<float>(y);for(int x=0;x<raw.cols;++x)o[x]=fullShift*clampf(a[x],0,1);}
    cv::Mat guide=referenceL*(1.0f/100.0f);const int radius=night?std::clamp(static_cast<int>(npcompat::roundEven(.0150*std::max(referenceL.rows,referenceL.cols))),16,28):std::clamp(static_cast<int>(npcompat::roundEven(.0120*std::max(referenceL.rows,referenceL.cols))),12,22);
    cv::Mat delta=guidedOneCpu(guide,raw,radius,.0012f),target(referenceL.size(),CV_32F);const float endpoint=night?.12f:.15f;
    for(int y=0;y<target.rows;++y){float*t=target.ptr<float>(y);const float*r=referenceL.ptr<float>(y),*d=delta.ptr<float>(y);for(int x=0;x<target.cols;++x){float v=r[x]+d[x];if(fullShift<0){const float floor=.8f;v=std::max(v,floor+endpoint*(r[x]-floor));}else if(fullShift>0){const float ceil=99.2f;v=std::min(v,ceil-endpoint*(ceil-r[x]));}t[x]=clampf(v,0,100);}}
    target.copyTo(ch[0]);cv::merge(ch,prop);if(adoptedLOut)*adoptedLOut=target.clone();return lockRgbToCachedL(labToRgb(prop),target);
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
    const bool gpu=((backend==Backend::GPUOpenCL)||(backend==Backend::Auto&&hardware::shouldUseOpenClForGuided(guide.total()))) && cv::ocl::useOpenCL() && guide.total()>=1000000;
    for(int c=0;c<2;++c)q[c]=gpu?guidedOneUmat(guide,d[c],radius,eps):guidedOneCpu(guide,d[c],radius,eps);
    cv::Mat out;cv::merge(q,out);return out;
}


float broadSkinSupportValue(const cv::Vec3f& v) {
    const float L=v[0], a=v[1], b=v[2], C=std::hypot(a,b);
    return clampf(smoothstep(0.8f,4.0f,a)*(1.0f-smoothstep(30.0f,42.0f,a))
                  *smoothstep(1.0f,4.0f,b)*(1.0f-smoothstep(35.0f,48.0f,b))
                  *smoothstep(3.0f,7.0f,C)*(1.0f-smoothstep(43.0f,56.0f,C))
                  *smoothstep(18.0f,30.0f,L)*(1.0f-smoothstep(90.0f,98.0f,L)),0.0f,1.0f);
}

cv::Mat adaptiveSkinSupport(const cv::Mat& originalLab,const cv::Mat& previewLab,bool broad) {
    CV_Assert(originalLab.type()==CV_32FC3 && previewLab.type()==CV_32FC3 && originalLab.size()==previewLab.size());
    const cv::Mat s0=skinProtectMask(originalLab), s1=skinProtectMask(previewLab);
    std::vector<cv::Mat> och; cv::split(originalLab,och);
    const cv::Mat& L=och[0];
    cv::Mat lm, d, d2, tex, plane(originalLab.size(),CV_32F), lgate(originalLab.size(),CV_32F), raw(originalLab.size(),CV_32F);
    cv::GaussianBlur(L,lm,cv::Size(),1.6,1.6,cv::BORDER_DEFAULT);
    d=L-lm; cv::multiply(d,d,d2); cv::GaussianBlur(d2,d2,cv::Size(),1.25,1.25,cv::BORDER_DEFAULT); d2 += 1e-6f; cv::sqrt(d2,tex);
    uint64_t rawCount=0;
    for(int y=0;y<L.rows;++y){
        const float* lp=L.ptr<float>(y); const float* tp=tex.ptr<float>(y); const float* p0=s0.ptr<float>(y); const float* p1=s1.ptr<float>(y);
        float* pp=plane.ptr<float>(y); float* gp=lgate.ptr<float>(y); float* rp=raw.ptr<float>(y);
        for(int x=0;x<L.cols;++x){
            pp[x]=1.0f-smoothstep(0.8f,3.6f,tp[x]);
            gp[x]=smoothstep(15.0f,32.0f,lp[x])*(1.0f-smoothstep(88.0f,98.0f,lp[x]));
            rp[x]=std::max(p0[x],0.88f*p1[x])*gp[x]*(0.50f+0.50f*pp[x]);
            rawCount += rp[x]>0.18f;
        }
    }
    const float rawCov=static_cast<float>(rawCount)/std::max<size_t>(1,raw.total());
    if(rawCov>0.16f){
        const float over=clampf((rawCov-0.16f)/0.24f,0.0f,1.0f);
        for(int y=0;y<raw.rows;++y){float* rp=raw.ptr<float>(y);const float* pp=plane.ptr<float>(y);for(int x=0;x<raw.cols;++x){
            rp[x]*=(1.0f-over)+over*(0.24f+0.76f*pp[x]);
            rp[x]=std::pow(clampf(rp[x],0.0f,1.0f),1.0f+0.95f*over);
        }}
    }
    cv::Mat core(raw.size(),CV_32F);
    for(int y=0;y<raw.rows;++y){const float* rp=raw.ptr<float>(y);float* cp=core.ptr<float>(y);for(int x=0;x<raw.cols;++x)cp[x]=smoothstep(0.07f,0.50f,rp[x]);}
    cv::GaussianBlur(core,core,cv::Size(),1.20,1.20,cv::BORDER_DEFAULT);
    cv::Mat halo; cv::GaussianBlur(core,halo,cv::Size(),broad?3.0:2.6,broad?3.0:2.6,cv::BORDER_DEFAULT);
    cv::Mat scaled=halo*(broad?0.62f:0.54f), support; cv::max(core,scaled,support); cv::min(support,1.0,support); cv::max(support,0.0,support);
    return support;
}


struct ToneSkinHighlightMeta {
    bool active=false;
    float risk=0.0f;
    float support=0.0f;
    float new_clip=0.0f;
    float white_pileup=0.0f;
    float slope_collapse=0.0f;
    float max_lut_delta=0.0f;
};

std::vector<float> weightedPercentiles(const cv::Mat& values,const cv::Mat& weights,const std::vector<float>& qs){
    CV_Assert(values.type()==CV_32F&&weights.type()==CV_32F&&values.size()==weights.size());
    struct VW{float v,w;size_t order;};std::vector<VW>a;a.reserve(values.total());size_t ord=0;
    for(int y=0;y<values.rows;++y){const float*v=values.ptr<float>(y),*w=weights.ptr<float>(y);for(int x=0;x<values.cols;++x,++ord)if(std::isfinite(v[x])&&std::isfinite(w[x])&&w[x]>1e-7f)a.push_back({v[x],w[x],ord});}
    if(a.size()<16)return std::vector<float>(qs.size(),std::numeric_limits<float>::quiet_NaN());
    std::stable_sort(a.begin(),a.end(),[](const VW&A,const VW&B){return A.v<B.v;});
    double total=0;for(const auto&e:a)total+=e.w;if(total<=1e-12)return std::vector<float>(qs.size(),std::numeric_limits<float>::quiet_NaN());
    std::vector<double>xp(a.size());double cw=0;for(size_t i=0;i<a.size();++i){cw+=a[i].w;xp[i]=clampf(static_cast<float>((cw-.5*a[i].w)/total),0.0f,1.0f);}
    std::vector<float>out;out.reserve(qs.size());
    for(float q:qs){double t=clampf(q*.01f,0.0f,1.0f);auto it=std::lower_bound(xp.begin(),xp.end(),t);if(it==xp.begin()){out.push_back(a.front().v);continue;}if(it==xp.end()){out.push_back(a.back().v);continue;}size_t j=static_cast<size_t>(it-xp.begin()),i=j-1;double d=xp[j]-xp[i],f=d>1e-15?(t-xp[i])/d:0;out.push_back(static_cast<float>(a[i].v+(a[j].v-a[i].v)*f));}
    return out;
}

float skinContiguousSupport(const cv::Mat& skin){
    CV_Assert(skin.type()==CV_32F);cv::Mat seed(skin.size(),CV_8U);uint64_t count=0;double sum=0;
    for(int y=0;y<skin.rows;++y){const float*s=skin.ptr<float>(y);uint8_t*d=seed.ptr<uint8_t>(y);for(int x=0;x<skin.cols;++x){sum+=s[x];d[x]=s[x]>.42f?1:0;count+=d[x]!=0;}}
    if(count<64||sum<96.0)return 0.0f;cv::Mat labels,stats,cent;int n=cv::connectedComponentsWithStats(seed,labels,stats,cent,8,CV_32S);int largest=0;for(int i=1;i<n;++i)largest=std::max(largest,stats.at<int>(i,cv::CC_STAT_AREA));
    float cov=static_cast<float>(count)/std::max<size_t>(1,seed.total()),lcov=static_cast<float>(largest)/std::max<size_t>(1,seed.total());return clampf(smoothstep(.008f,.040f,cov)*smoothstep(.0025f,.018f,lcov),0,1);
}

void projectToneAnchors(std::vector<float>&x,std::vector<float>&y,const std::vector<float>&lo,const std::vector<float>&hi,int iterations){
    if(x.size()<2||y.size()!=x.size()||lo.size()+1!=x.size()||hi.size()!=lo.size())return;y.front()=clampf(y.front(),0,100);y.back()=clampf(y.back(),0,100);
    for(int it=0;it<iterations;++it){auto prev=y;for(size_t i=1;i<y.size();++i){float h=std::max(1e-6f,x[i]-x[i-1]);y[i]=clampf(y[i],y[i-1]+lo[i-1]*h,y[i-1]+hi[i-1]*h);}for(int i=static_cast<int>(y.size())-2;i>0;--i){float h=std::max(1e-6f,x[i+1]-x[i]);y[i]=clampf(y[i],y[i+1]-hi[i]*h,y[i+1]-lo[i]*h);}y.front()=0.0f;y.back()=100.0f;float md=0;for(size_t i=0;i<y.size();++i)md=std::max(md,std::abs(y[i]-prev[i]));if(md<1e-5f)break;}
}

ToneSkinHighlightMeta toneSkinHighlightGuard(std::vector<float>&lut,const cv::Mat&sourceLab,const cv::Mat&sourceL){
    ToneSkinHighlightMeta m;const float authority=toneExactAnchorAuthority(sourceL);if(authority>=.995f)return m;
    cv::Mat lab=makeProxy(sourceLab,kProxyDim);std::vector<cv::Mat>ch;cv::split(lab,ch);cv::Mat L0=ch[0],skin=skinProtectMask(lab);m.support=skinContiguousSupport(skin);double skinSum=cv::sum(skin)[0];if(m.support<.18f||skinSum<96.0)return m;
    cv::Mat sw(skin.size(),CV_32F);for(int y=0;y<skin.rows;++y){const float*s=skin.ptr<float>(y);float*w=sw.ptr<float>(y);for(int x=0;x<skin.cols;++x)w[x]=std::pow(clampf(s[x],0,1),1.65f);}const std::vector<float>qs={50,70,85,92,97};auto qin=weightedPercentiles(L0,sw,qs);if(qin.size()!=5||!std::isfinite(qin[0])||qin[4]-qin[0]<2.0f)return m;
    cv::Mat L1(L0.size(),CV_32F);for(int y=0;y<L0.rows;++y){const float*p=L0.ptr<float>(y);float*q=L1.ptr<float>(y);for(int x=0;x<L0.cols;++x)q[x]=lutInterp(lut,p[x]);}auto qout=weightedPercentiles(L1,sw,qs);if(qout.size()!=5||!std::isfinite(qout[0]))return m;
    cv::Mat lab1=lab.clone();std::vector<cv::Mat>c1;cv::split(lab1,c1);L1.copyTo(c1[0]);cv::merge(c1,lab1);cv::Mat rgb0=labToRgb(lab),rgb1=labToRgb(lab1),clipNew(L0.size(),CV_32F);double swSum=std::max(cv::sum(sw)[0],1e-8),clipSum=0,pile0=0,pile1=0;
    for(int y=0;y<L0.rows;++y){const cv::Vec3f*r0=rgb0.ptr<cv::Vec3f>(y),*r1=rgb1.ptr<cv::Vec3f>(y);const float*w=sw.ptr<float>(y),*l0=L0.ptr<float>(y),*l1=L1.ptr<float>(y);float*cn=clipNew.ptr<float>(y);for(int x=0;x<L0.cols;++x){float mx0=std::max({r0[x][0],r0[x][1],r0[x][2]}),mx1=std::max({r1[x][0],r1[x][1],r1[x][2]});cn[x]=smoothstep(.988f,.9994f,mx1)*(1-smoothstep(.986f,.9980f,mx0));clipSum+=w[x]*cn[x];pile0+=w[x]*smoothstep(96,99.2f,l0[x]);pile1+=w[x]*smoothstep(96,99.2f,l1[x]);}}
    m.new_clip=static_cast<float>(clipSum/swSum);float minHi=1e9f;for(int i=2;i<4;++i)minHi=std::min(minHi,(qout[i+1]-qout[i])/std::max(qin[i+1]-qin[i],1e-4f));m.slope_collapse=(1-smoothstep(.34f,.68f,minHi))*smoothstep(.7f,3.0f,std::max(0.0f,qout[4]-qin[4]));float pileGain=std::max(0.0f,static_cast<float>((pile1-pile0)/swSum)),liftHi=std::max({0.0f,qout[2]-qin[2],qout[3]-qin[3],qout[4]-qin[4]});m.white_pileup=smoothstep(.015f,.12f,pileGain)*smoothstep(.8f,3.5f,liftHi);float clipRisk=smoothstep(.004f,.045f,m.new_clip),rawRisk=std::max({clipRisk,m.white_pileup,m.slope_collapse});m.risk=clampf(rawRisk*m.support*(1-authority),0,1);if(m.risk<.08f)return m;
    cv::Mat cw=sw.mul(clipNew);float clipOnset=qin[1];if(cv::sum(cw)[0]>1e-4){auto z=weightedPercentiles(L0,cw,{20});if(!z.empty()&&std::isfinite(z[0]))clipOnset=z[0];}float start=clampf(std::min(qin[1],clipOnset-3.0f),52,91),end=clampf(std::max(qin[4],start+9.0f),start+6.0f,99);
    std::vector<float>vals;vals.reserve(sourceL.total());for(int y=0;y<sourceL.rows;++y){const float*p=sourceL.ptr<float>(y);for(int x=0;x<sourceL.cols;++x)if(std::isfinite(p[x]))vals.push_back(clampf(p[x],0,100));}const double pcts[7]={.5,10,30,50,70,90,99.5};std::vector<float>gx={0};for(double q:pcts)gx.push_back(percentileVector(vals,q));gx.push_back(100);for(float v:{start,qin[2],qin[3],qin[4],end})gx.push_back(clampf(v,0,100));std::sort(gx.begin(),gx.end());gx.erase(std::unique(gx.begin(),gx.end(),[](float a,float b){return std::abs(a-b)<1e-5f;}),gx.end());for(size_t i=1;i<gx.size();++i)gx[i]=std::max(gx[i],gx[i-1]+1e-3f);gx.back()=100;for(int i=static_cast<int>(gx.size())-2;i>=0;--i)gx[i]=std::min(gx[i],gx[i+1]-1e-3f);gx.front()=0;
    std::vector<float>gy(gx.size());for(size_t i=0;i<gx.size();++i){float gy0=lutInterp(lut,gx[i]),delta=gy0-gx[i],t=smoothstep(start,end,gx[i]),depth=.68f*m.risk;gy[i]=gx[i]+(delta>0?delta*(1-depth*t):delta);float ht=smoothstep(qin[2],end,gx[i]),softCeil=100-.22f*(100-gx[i]),excess=std::max(gy[i]-softCeil,0.0f);gy[i]=std::max(gx[i],gy[i]-m.risk*ht*excess);}
    std::vector<float>lo(gx.size()-1,.18f),hi(gx.size()-1,3.0f);for(size_t i=0;i+1<gx.size();++i){float mid=.5f*(gx[i]+gx[i+1]);if(mid>=start&&mid<=end){lo[i]=.42f+.12f*m.risk;hi[i]=2.35f;}}projectToneAnchors(gx,gy,lo,hi,24);auto slopes=pchipSlopes(gx,gy);std::vector<float>lut2(lut.size());float md=0;for(size_t i=0;i<lut.size();++i){float g=100.0f*static_cast<float>(i)/static_cast<float>(lut.size()-1);lut2[i]=pchipEval(gx,gy,slopes,g);md=std::max(md,std::abs(lut2[i]-lut[i]));}m.max_lut_delta=md;m.active=md>.03f;if(m.active)lut.swap(lut2);return m;
}

bool applySkinHighlightGamutRolloff(const cv::Mat&originalLab,cv::Mat&outLab,const ToneSkinHighlightMeta&m){
    if(!m.active||m.risk<.08f)return false;CV_Assert(originalLab.type()==CV_32FC3&&outLab.type()==CV_32FC3&&originalLab.size()==outLab.size());
    bool anyLift=false;for(int y=0;y<outLab.rows&&!anyLift;++y){const cv::Vec3f*o=originalLab.ptr<cv::Vec3f>(y),*q=outLab.ptr<cv::Vec3f>(y);for(int x=0;x<outLab.cols;++x)if(q[x][0]-o[x][0]>.35f){anyLift=true;break;}}if(!anyLift)return false;
    cv::Mat rgb0=labToRgb(originalLab),rgb1=labToRgb(outLab);bool anyNcLift=false;for(int y=0;y<outLab.rows&&!anyNcLift;++y){const cv::Vec3f*o=originalLab.ptr<cv::Vec3f>(y),*q=outLab.ptr<cv::Vec3f>(y),*r0=rgb0.ptr<cv::Vec3f>(y),*r1=rgb1.ptr<cv::Vec3f>(y);for(int x=0;x<outLab.cols;++x){if(q[x][0]-o[x][0]<=.35f)continue;const float mx0=std::max({r0[x][0],r0[x][1],r0[x][2]}),mx1=std::max({r1[x][0],r1[x][1],r1[x][2]});if(mx1>.987f&&mx0<.9975f){anyNcLift=true;break;}}}if(!anyNcLift)return false;
    cv::Mat support=adaptiveSkinSupport(originalLab,outLab,true),w(outLab.size(),CV_32F);double mean=0;uint64_t cov=0;
    for(int y=0;y<outLab.rows;++y){const cv::Vec3f*o=originalLab.ptr<cv::Vec3f>(y),*q=outLab.ptr<cv::Vec3f>(y),*r0=rgb0.ptr<cv::Vec3f>(y),*r1=rgb1.ptr<cv::Vec3f>(y);const float*s=support.ptr<float>(y);float*p=w.ptr<float>(y);for(int x=0;x<outLab.cols;++x){float mx0=std::max({r0[x][0],r0[x][1],r0[x][2]}),mx1=std::max({r1[x][0],r1[x][1],r1[x][2]});float nc=smoothstep(.987f,.9995f,mx1)*(1-smoothstep(.985f,.9975f,mx0)),lift=smoothstep(.35f,3.2f,q[x][0]-o[x][0]),high=smoothstep(72,96.5f,q[x][0]);p[x]=clampf(s[x]*nc*lift*(.28f+.72f*high)*m.risk,0,1);}}
    cv::GaussianBlur(w,w,cv::Size(),1.25,1.25,cv::BORDER_DEFAULT);for(int y=0;y<w.rows;++y){const float*p=w.ptr<float>(y);for(int x=0;x<w.cols;++x){mean+=p[x];cov+=p[x]>.05f;}}float mf=static_cast<float>(mean/std::max<size_t>(1,w.total())),cf=static_cast<float>(cov)/std::max<size_t>(1,w.total());if(cf<.0005f||mf<1e-5f)return false;const float maxDrop=.10f+.10f*m.risk;for(int y=0;y<outLab.rows;++y){cv::Vec3f*q=outLab.ptr<cv::Vec3f>(y);const float*p=w.ptr<float>(y);for(int x=0;x<outLab.cols;++x){float sc=clampf(1-maxDrop*p[x],.80f,1.0f);q[x][1]*=sc;q[x][2]*=sc;}}return true;
}

cv::Mat makeRouteBilinearProxy(const cv::Mat& src,int maxDim){
    const int m=std::max(src.rows,src.cols);if(m<=maxDim)return src.clone();
    const double sc=static_cast<double>(maxDim)/static_cast<double>(m);cv::Mat out;
    cv::resize(src,out,cv::Size(std::max(1,static_cast<int>(std::nearbyint(src.cols*sc))),
                               std::max(1,static_cast<int>(std::nearbyint(src.rows*sc)))),0,0,cv::INTER_LINEAR);
    return out;
}

bool quality10HighQualityLargeBypass(const cv::Mat& sourceRgb,const cv::Mat& sourceProxyRgb){
    const double mp=static_cast<double>(sourceRgb.total())/1.0e6;if(mp<8.0)return false;
    const cv::Mat& p=sourceProxyRgb;cv::Mat gray;cv::cvtColor(p,gray,cv::COLOR_RGB2GRAY);
    cv::Mat lap;cv::Laplacian(gray,lap,CV_32F,3);cv::Scalar lm,ls;cv::meanStdDev(lap,lm,ls);const float sharp=static_cast<float>(ls[0]*ls[0]);
    cv::Mat low;cv::GaussianBlur(gray,low,cv::Size(),1.0,1.0,cv::BORDER_DEFAULT);cv::Mat hp=gray-low;
    cv::Mat gx,gy,grad;cv::Sobel(gray,gx,CV_32F,1,0,3,1.0/8.0);cv::Sobel(gray,gy,CV_32F,0,1,3,1.0/8.0);cv::magnitude(gx,gy,grad);
    std::vector<float> gv;gv.reserve(grad.total());for(int y=0;y<grad.rows;++y){const float*q=grad.ptr<float>(y);gv.insert(gv.end(),q,q+grad.cols);}const float gthr=percentileVector(gv,35.0);
    std::vector<float> flat;flat.reserve(hp.total()/2);for(int y=0;y<hp.rows;++y){const float*h=hp.ptr<float>(y),*g=grad.ptr<float>(y);for(int x=0;x<hp.cols;++x)if(g[x]<=gthr)flat.push_back(h[x]);}
    float noise=1.0f;if(!flat.empty()){const float med=percentileVector(flat,50.0);std::vector<float> dev;dev.reserve(flat.size());for(float v:flat)dev.push_back(std::abs(v-med));noise=1.4826f*percentileVector(dev,50.0);}
    uint64_t hi=0,lo=0;for(int y=0;y<gray.rows;++y){const float*g=gray.ptr<float>(y);for(int x=0;x<gray.cols;++x){hi+=g[x]>=.995f;lo+=g[x]<=.005f;}}
    const float clip=static_cast<float>(std::max(hi,lo))/std::max<size_t>(1,gray.total());
    return sharp>=.012f&&noise<=.014f&&clip<=.020f;
}

float quality10ProxyWbP80(const cv::Mat& proxyDab){
    std::vector<float> mag;mag.reserve(proxyDab.total());for(int y=0;y<proxyDab.rows;++y){const cv::Vec3f*p=proxyDab.ptr<cv::Vec3f>(y);for(int x=0;x<proxyDab.cols;++x)mag.push_back(std::hypot(p[x][1],p[x][2]));}
    return percentileVector(mag,80.0);
}

struct Quality10ExactSkinLateDecision{bool active=false;bool yellow=false;bool luma=false;bool quality_bypass=false;bool yellow_confirmed=true;float luma_strength=0.0f;float wb_weight=0.0f;float strength=0.0f;};

Quality10ExactSkinLateDecision quality10LateExactSkinPreflight(const cv::Mat& sourceRgb,const cv::Mat& proxySourceRgb,const cv::Mat& proxySourceLab,const cv::Mat& proxyCurrentLab,const ColorAnalysis& c,float wbP80){
    Quality10ExactSkinLateDecision d;const float angle=std::fmod(c.global_angle+360.0f,360.0f),warmDist=hueDiff(angle,55.0f);
    d.yellow=(c.branch_name.find("severe_cast")!=std::string::npos)&&c.branch=="global_cast"&&c.severe_cast_score>=.72f&&warmDist<=48.0f;
    const cv::Mat currentRound=rgbToLab(labToRgb(proxyCurrentLab));cv::Mat s0=skinProtectMask(proxySourceLab),s1=skinProtectMask(currentRound);
    std::vector<float> ld;ld.reserve(proxySourceLab.total()/8);uint64_t support=0;
    for(int y=0;y<proxySourceLab.rows;++y){const cv::Vec3f*a=proxySourceLab.ptr<cv::Vec3f>(y),*b=currentRound.ptr<cv::Vec3f>(y);const float*p0=s0.ptr<float>(y),*p1=s1.ptr<float>(y);for(int x=0;x<proxySourceLab.cols;++x){const float sw=std::max(p0[x],.92f*p1[x]);if(sw>.30f){++support;ld.push_back(std::abs(b[x][0]-a[x][0]));}}}
    if(support>=static_cast<uint64_t>(std::max(120,static_cast<int>(.0025*proxySourceLab.total())))&&!ld.empty())d.luma_strength=smoothstep(7.0f,20.0f,percentileVector(ld,80.0));
    d.luma=d.luma_strength>=.025f;d.wb_weight=smoothstep(1.5f,8.0f,std::max(0.0f,wbP80));d.strength=.78f*(d.yellow?1.0f:d.luma_strength)*d.wb_weight;
    if(!(d.yellow||d.luma)||d.strength<.018f)return d;
    if(quality10HighQualityLargeBypass(sourceRgb,proxySourceRgb)){d.quality_bypass=true;return d;}
    // V71: yellow-only late fallback on <=8MP must agree with the scalar route V65 itself uses.
    if(d.yellow&&!d.luma&&sourceRgb.total()<=8000000ULL){const ColorAnalysis full=analyzeColorV54(sourceRgb);const float fa=std::fmod(full.global_angle+360.0f,360.0f);d.yellow_confirmed=full.branch=="global_cast"&&!full.tonal_global_promoted&&full.severe_cast_score>=.72f&&hueDiff(fa,55.0f)<=48.0f;if(!d.yellow_confirmed)return d;}
    d.active=true;return d;
}

bool quality10ExactSkinGate(const cv::Mat& sourceRgb,bool sourceIsU8Grid) {
    // Python V199 coarse route uses a 256px BILINEAR route image, then scalar V54 corroboration only.
    const cv::Mat p=v13proxy::makeSourceProxyV13(sourceRgb,sourceIsU8Grid,256), lab=rgbToLab(p);
    std::vector<float> rr,gg,bb,aa,ab; rr.reserve(p.total());gg.reserve(p.total());bb.reserve(p.total());aa.reserve(p.total());ab.reserve(p.total());
    uint64_t warm=0;
    for(int y=0;y<p.rows;++y){const cv::Vec3f* r=p.ptr<cv::Vec3f>(y);const cv::Vec3f* l=lab.ptr<cv::Vec3f>(y);for(int x=0;x<p.cols;++x){
        rr.push_back(r[x][0]);gg.push_back(r[x][1]);bb.push_back(r[x][2]);aa.push_back(l[x][1]);ab.push_back(l[x][2]);warm += (l[x][1]>8.0f && l[x][2]>15.0f);
    }}
    const float rm=percentileVector(rr,50), gm=percentileVector(gg,50), bm=percentileVector(bb,50), am=percentileVector(aa,50), bmed=percentileVector(ab,50);
    const float wc=static_cast<float>(warm)/std::max<size_t>(1,p.total());
    const bool candidate=bmed>21.0f && am>9.0f && wc>0.46f && (rm-gm)>0.085f && (gm-bm)>0.040f;
    if(!candidate)return false;
    const ColorAnalysis c=analyzeColorV54(p);
    return c.branch=="global_cast" && !c.tonal_global_promoted && c.severe_cast_score>=0.72f && hueDiff(std::fmod(c.global_angle+360.0f,360.0f),55.0f)<=48.0f;
}

inline float v65AngleWeight(float hue,float center,float inner,float outer){
    return 1.0f-smoothstep(inner,outer,hueDiff(hue,center));
}

struct V65WarmFields{
    cv::Mat L01,C0,warmMask,corridor,aFloor,bFloor,redMag,yellowOrange;
};

V65WarmFields buildV65WarmFields(const cv::Mat& sourceLab){
    CV_Assert(sourceLab.type()==CV_32FC3);
    V65WarmFields f;
    f.L01=cv::Mat(sourceLab.size(),CV_32F);f.C0=cv::Mat(sourceLab.size(),CV_32F);
    f.warmMask=cv::Mat(sourceLab.size(),CV_32F);f.corridor=cv::Mat(sourceLab.size(),CV_32F);
    f.aFloor=cv::Mat(sourceLab.size(),CV_32F);f.bFloor=cv::Mat(sourceLab.size(),CV_32F);
    f.redMag=cv::Mat(sourceLab.size(),CV_32F);f.yellowOrange=cv::Mat(sourceLab.size(),CV_32F);
    for(int y=0;y<sourceLab.rows;++y){
        const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);
        float* lp=f.L01.ptr<float>(y);float* cp=f.C0.ptr<float>(y);float* wm=f.warmMask.ptr<float>(y);
        float* co=f.corridor.ptr<float>(y);float* af=f.aFloor.ptr<float>(y);float* bf=f.bFloor.ptr<float>(y);
        float* rm=f.redMag.ptr<float>(y);float* yo=f.yellowOrange.ptr<float>(y);
        for(int x=0;x<sourceLab.cols;++x){
            const float L=sp[x][0]*.01f,a=sp[x][1],b=sp[x][2],C=std::hypot(a,b);
            lp[x]=L;cp[x]=C;
            float h=rad2deg(std::atan2(b,a+1e-8f));if(h<0)h+=360.0f;
            const float yellow=v65AngleWeight(h,80.0f,12.0f,48.0f);
            const float yellowP=v65AngleWeight(h,80.0f,10.0f,48.0f);
            const float orange=v65AngleWeight(h,48.0f,10.0f,46.0f);
            const float red=v65AngleWeight(h,18.0f,8.0f,42.0f);
            const float magenta=v65AngleWeight(h,342.0f,8.0f,34.0f);
            const float warmH=std::max(std::max(yellow,orange),std::max(red,.90f*magenta));
            const float chroma=smoothstep(3.0f,14.0f,C)*(1.0f-.22f*smoothstep(48.0f,90.0f,C));
            const float lightLo=smoothstep(.06f,.16f,L),light=lightLo*(1.0f-smoothstep(.95f,.99f,L));
            float skin=smoothstep(3.0f,18.0f,a)*smoothstep(6.0f,26.0f,b);
            skin*=1.0f-smoothstep(18.0f,42.0f,C);skin*=smoothstep(.10f,.28f,L)*(1.0f-smoothstep(.88f,.97f,L));
            wm[x]=clampf(std::max(warmH*chroma*light,.86f*skin),0.0f,1.0f);

            const float hueWP=std::max(std::max(yellowP,orange),std::max(red,.92f*magenta));
            const float chromaP=smoothstep(4.0f,16.0f,C)*(1.0f-.28f*smoothstep(46.0f,82.0f,C));
            const float lightP=lightLo*(1.0f-smoothstep(.94f,.99f,L));
            float skinP=smoothstep(3.0f,18.0f,a)*smoothstep(6.0f,26.0f,b);
            skinP*=1.0f-smoothstep(18.0f,40.0f,C);skinP*=smoothstep(.10f,.28f,L)*(1.0f-smoothstep(.86f,.97f,L));
            co[x]=std::max(hueWP*chromaP*lightP,.78f*skinP);
            af[x]=std::max(0.0f,(.18f+.24f*orange+.36f*red+.44f*magenta)*std::max(a,0.0f)+.45f);
            bf[x]=std::max(0.0f,(.12f+.30f*yellowP+.16f*orange+.08f*red)*std::max(b,0.0f)+.70f);
            rm[x]=std::max(red,magenta);yo[x]=std::max(yellowP,orange);
        }
    }
    cv::GaussianBlur(f.warmMask,f.warmMask,cv::Size(),1.10,1.10,cv::BORDER_DEFAULT);
    cv::min(f.warmMask,1.0,f.warmMask);cv::max(f.warmMask,0.0,f.warmMask);
    return f;
}

void v65WarmMagentaRangeProtect(const cv::Mat& sourceLab,cv::Mat& dab,const V65WarmFields& f,float strength){
    const float s=clampf(strength,0.0f,1.5f);if(s<=1e-6f)return;
    uint64_t covN=0;for(int y=0;y<f.corridor.rows;++y){const float* p=f.corridor.ptr<float>(y);for(int x=0;x<f.corridor.cols;++x)covN+=p[x]>.12f;}
    if(static_cast<float>(covN)/std::max<size_t>(1,f.corridor.total())<.012f)return;
    cv::Mat wa(sourceLab.size(),CV_32F,cv::Scalar(0)),wb(sourceLab.size(),CV_32F,cv::Scalar(0));
    for(int y=0;y<sourceLab.rows;++y){
        const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);const cv::Vec2f* dp=dab.ptr<cv::Vec2f>(y);const float* co=f.corridor.ptr<float>(y),* rm=f.redMag.ptr<float>(y),* yo=f.yellowOrange.ptr<float>(y);
        float* ap=wa.ptr<float>(y),* bp=wb.ptr<float>(y);
        for(int x=0;x<sourceLab.cols;++x){if(co[x]==0.0f)continue;const float a1=sp[x][1]+dp[x][0],b1=sp[x][2]+dp[x][1];float h=rad2deg(std::atan2(b1,a1+1e-8f));if(h<0)h+=360.0f;const float leave=smoothstep(40.0f,85.0f,std::min(hueDiff(h,50.0f),hueDiff(h,350.0f)));const float na=smoothstep(.20f,2.20f,-dp[x][0]),nb=smoothstep(.20f,2.40f,-dp[x][1]);ap[x]=clampf(co[x]*(.35f+.65f*rm[x])*(.30f+.70f*na)*(.75f+.50f*leave)*s,0.0f,1.0f);bp[x]=clampf(co[x]*(.25f+.75f*yo[x])*(.30f+.70f*nb)*s,0.0f,1.0f);}
    }
    cv::GaussianBlur(wa,wa,cv::Size(),1.2,1.2,cv::BORDER_DEFAULT);cv::GaussianBlur(wb,wb,cv::Size(),1.2,1.2,cv::BORDER_DEFAULT);
    for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);cv::Vec2f* dp=dab.ptr<cv::Vec2f>(y);const float* ap=wa.ptr<float>(y),* bp=wb.ptr<float>(y),* af=f.aFloor.ptr<float>(y),* bf=f.bFloor.ptr<float>(y);for(int x=0;x<sourceLab.cols;++x){const float a1=sp[x][1]+dp[x][0],b1=sp[x][2]+dp[x][1];if(ap[x]!=0.0f)dp[x][0]+=(softLowerBound(a1,af[x],1.05f)-a1)*ap[x];if(bp[x]!=0.0f)dp[x][1]+=(softLowerBound(b1,bf[x],1.10f)-b1)*bp[x];}}
}

void v65CoolMagentaOvershoot(const cv::Mat& sourceLab,cv::Mat& dab,const V65WarmFields& f){
    cv::Mat w(sourceLab.size(),CV_32F),introduced(sourceLab.size(),CV_32F);
    for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);const cv::Vec2f* dp=dab.ptr<cv::Vec2f>(y);const float* lp=f.L01.ptr<float>(y),* cp=f.C0.ptr<float>(y);float* wp=w.ptr<float>(y),* ip=introduced.ptr<float>(y);for(int x=0;x<sourceLab.cols;++x){const float a1=sp[x][1]+dp[x][0],b1=sp[x][2]+dp[x][1],intro=std::max(a1-sp[x][1]-.55f,0.0f);ip[x]=intro;const float cool=smoothstep(3.0f,13.0f,-sp[x][2])*smoothstep(.12f,.32f,lp[x])*(1.0f-smoothstep(.88f,.97f,lp[x]))*smoothstep(5.0f,18.0f,cp[x]);wp[x]=clampf(cool*smoothstep(2.0f,8.0f,-b1)*smoothstep(.35f,2.4f,intro),0.0f,1.0f);}}
    cv::GaussianBlur(w,w,cv::Size(),1.35,1.35,cv::BORDER_DEFAULT);
    for(int y=0;y<dab.rows;++y){cv::Vec2f* dp=dab.ptr<cv::Vec2f>(y);const float* wp=w.ptr<float>(y),* ip=introduced.ptr<float>(y);for(int x=0;x<dab.cols;++x)dp[x][0]+=-std::min(ip[x],3.0f)*wp[x]*.72f;}
}

void v65NeutralHighlightDecast(const cv::Mat& sourceLab,cv::Mat& dab,const V65WarmFields& f){
    cv::Mat base(sourceLab.size(),CV_32F);uint64_t covN=0;
    for(int y=0;y<sourceLab.rows;++y){const float* lp=f.L01.ptr<float>(y),* cp=f.C0.ptr<float>(y);float* bp=base.ptr<float>(y);for(int x=0;x<sourceLab.cols;++x){bp[x]=smoothstep(.52f,.92f,lp[x])*(1.0f-smoothstep(10.0f,22.0f,cp[x]));covN+=bp[x]>.15f;}}
    if(static_cast<float>(covN)/std::max<size_t>(1,base.total())<.015f)return;
    cv::GaussianBlur(base,base,cv::Size(),2.0,2.0,cv::BORDER_DEFAULT);
    for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);cv::Vec2f* dp=dab.ptr<cv::Vec2f>(y);const float* bp=base.ptr<float>(y),* wm=f.warmMask.ptr<float>(y);for(int x=0;x<sourceLab.cols;++x){const float a1=sp[x][1]+dp[x][0],b1=sp[x][2]+dp[x][1],green=std::max((sp[x][1]-a1)-.35f,0.0f)*smoothstep(.5f,3.0f,-a1),yellow=std::max((b1-sp[x][2])-.45f,0.0f)*smoothstep(1.5f,5.0f,b1),keep=1.0f-.78f*wm[x];dp[x][0]+=green*bp[x]*.70f*keep;dp[x][1]+=-yellow*bp[x]*.70f*keep;}}
}

void v65ResidualNeutralCleanup(const cv::Mat& sourceLab,cv::Mat& dab,const V65WarmFields& f,float purpleGuard){
    cv::Mat w(sourceLab.size(),CV_32F);uint64_t covN=0;
    for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);const cv::Vec2f* dp=dab.ptr<cv::Vec2f>(y);const float* lp=f.L01.ptr<float>(y),* c0p=f.C0.ptr<float>(y);float* wp=w.ptr<float>(y);for(int x=0;x<sourceLab.cols;++x){const float C1=std::hypot(sp[x][1]+dp[x][0],sp[x][2]+dp[x][1])+1e-6f;float mask=smoothstep(.24f,.86f,lp[x])*(1.0f-smoothstep(12.0f,26.0f,c0p[x]));mask+=.45f*smoothstep(.48f,.94f,lp[x])*(1.0f-smoothstep(16.0f,30.0f,c0p[x]));mask=clampf(mask,0.0f,1.0f);covN+=mask>.14f;const float excess=std::max(C1-(c0p[x]+.85f),0.0f);wp[x]=mask*smoothstep(.30f,2.5f,excess);}}
    if(static_cast<float>(covN)/std::max<size_t>(1,w.total())<.02f)return;
    cv::GaussianBlur(w,w,cv::Size(),2.0,2.0,cv::BORDER_DEFAULT);
    for(int y=0;y<dab.rows;++y){cv::Vec2f* dp=dab.ptr<cv::Vec2f>(y);const float* wp=w.ptr<float>(y),* wm=f.warmMask.ptr<float>(y);for(int x=0;x<dab.cols;++x){float oa=-dp[x][0]*wp[x]*.42f,ob=-dp[x][1]*wp[x]*.42f;if(purpleGuard>0.0f)oa=std::max(oa,0.0f);const float keep=1.0f-.72f*wm[x];dp[x][0]+=oa*keep;dp[x][1]+=ob*keep;}}
}

void v65SceneAwareGlobalCastStop(const cv::Mat& sourceLab,cv::Mat& dab,const ColorAnalysis& c,const SceneMeta* route){
    if(c.branch!="global_cast"||c.tonal_global_promoted)return;
    const float ang=deg2rad(std::fmod(c.global_angle+360.0f,360.0f)),ux=std::cos(ang),uy=std::sin(ang);
    std::vector<float> bodyC;bodyC.reserve(sourceLab.total()/2);
    for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);for(int x=0;x<sourceLab.cols;++x)if(sp[x][0]>18.0f&&sp[x][0]<94.0f)bodyC.push_back(std::hypot(sp[x][1],sp[x][2]));}
    const float cthr=clampf(bodyC.empty()?16.0f:percentileVector(bodyC,38.0),8.0f,20.0f);
    struct S{float a,b,da,db;};std::vector<S> m;m.reserve(sourceLab.total()/8);
    for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);const cv::Vec2f* dp=dab.ptr<cv::Vec2f>(y);for(int x=0;x<sourceLab.cols;++x){const float C=std::hypot(sp[x][1],sp[x][2]),par=sp[x][1]*ux+sp[x][2]*uy;if(sp[x][0]>18.0f&&sp[x][0]<94.0f&&C<cthr&&par>.6f)m.push_back({sp[x][1],sp[x][2],dp[x][0],dp[x][1]});}}
    float neutralScale=1.0f;
    if(m.size()>=180){float bestT=1.0f,bestScore=std::numeric_limits<float>::infinity();for(float t:{.50f,.60f,.70f,.80f,.90f,1.00f}){std::vector<float> residual,chroma,crossMag;residual.reserve(m.size());chroma.reserve(m.size());crossMag.reserve(m.size());uint64_t cross=0;for(const auto& q:m){const float a=q.a+t*q.da,b=q.b+t*q.db,par=a*ux+b*uy;residual.push_back(std::abs(par));chroma.push_back(std::hypot(a,b));cross+=par<-.75f;crossMag.push_back(std::max(-par-.75f,0.0f));}const float score=.72f*percentileVector(residual,50)+.28f*percentileVector(chroma,50)+7.0f*(static_cast<float>(cross)/m.size())+1.8f*(std::accumulate(crossMag.begin(),crossMag.end(),0.0f)/m.size());if(score<bestScore-1e-6f){bestScore=score;bestT=t;}}neutralScale=bestT;}
    float sceneScale=1.0f;
    if(route&&route->active){const float coolMatch=1.0f-smoothstep(58.0f,105.0f,hueDiff(std::fmod(c.global_angle+360.0f,360.0f),270.0f));if(route->stage=="blue_hour"&&coolMatch>.05f){const float z=smoothstep(.52f,.90f,clampf(route->score,0,1))*coolMatch;sceneScale=1.0f-.66f*z;}else if(route->stage=="night"&&coolMatch>.05f){const float z=smoothstep(.60f,.95f,clampf(route->score,0,1))*coolMatch;sceneScale=1.0f-.22f*z;}}
    const float finalScale=clampf(std::min(neutralScale,sceneScale),.50f,1.0f);if(finalScale<.999999f)dab*=finalScale;
}

bool applyV65NormalGuardStack(const cv::Mat& sourceLab,cv::Mat& dab,const ColorAnalysis& c,const SceneMeta* sceneRoutePre,const fs::path* checkpointDir=nullptr){
    CV_Assert(sourceLab.type()==CV_32FC3&&dab.type()==CV_32FC2&&sourceLab.size()==dab.size());
    if(c.branch_name.rfind("severe_cast",0)==0)return false;
    // Python V65 exact-NONE fast path skips the one-sided guard stack, but the low-chroma veil
    // owner is the first stage allowed to create a non-zero field. Scene-active routes suppress it.
    if(c.branch=="none"||c.branch.empty()){bool any=false;for(int y=0;y<dab.rows&&!any;++y){const cv::Vec2f* d=dab.ptr<cv::Vec2f>(y);for(int x=0;x<dab.cols;++x)if(d[x][0]!=0.0f||d[x][1]!=0.0f){any=true;break;}}if(!any){(void)applyV65NormalLowChromaVeilSpread(sourceLab,dab,c,!(sceneRoutePre&&sceneRoutePre->active));return false;}}
    const V65WarmFields wf=buildV65WarmFields(sourceLab);
    const float castAngle=std::fmod(c.global_angle+360.0f,360.0f);
    const v2::PurpleGuardMeta purple=v2::normalPurpleGuardMeta(
        sourceLab,c.branch=="global_cast",castAngle,c.global_cast_conf,c.split_tone_conf,c.field_aligned,c.field_R);
    const float purpleGuard=purple.purple_guard;
    const float purpleStrong=purple.purple_strong;
    v2::applyPurpleGuardScaleInPlace(dab,purpleGuard);
    if(checkpointDir) parity::emit(*checkpointDir,"03n01_purple_guard_scale",dab);
    const bool purpleSafe=v2::applyPurpleSafeUniformInPlace(
        sourceLab,dab,c.field_mag,castAngle,c.global_cast_conf,purpleStrong);
    if(checkpointDir) parity::emit(*checkpointDir,"03n02_purple_safe_uniform",dab);
    v2::applyNormalDarkGuardInPlace(sourceLab,dab);
    if(checkpointDir) parity::emit(*checkpointDir,"03n03_dark_guard",dab);
    if(!purpleSafe){
        v65CoolMagentaOvershoot(sourceLab,dab,wf);
        if(checkpointDir) parity::emit(*checkpointDir,"03n04_cool_magenta_guard",dab);
        v65NeutralHighlightDecast(sourceLab,dab,wf);
        if(checkpointDir) parity::emit(*checkpointDir,"03n05_neutral_decast",dab);
        v65ResidualNeutralCleanup(sourceLab,dab,wf,purpleGuard);
        if(checkpointDir) parity::emit(*checkpointDir,"03n06_neutral_cleanup",dab);
    } else if(checkpointDir) {
        parity::emit(*checkpointDir,"03n04_cool_magenta_guard",dab);
        parity::emit(*checkpointDir,"03n05_neutral_decast",dab);
        parity::emit(*checkpointDir,"03n06_neutral_cleanup",dab);
    }
    const float warmStrength=1.0f+.22f*(purpleGuard>0.0f);v65WarmMagentaRangeProtect(sourceLab,dab,wf,warmStrength);
    if(checkpointDir) parity::emit(*checkpointDir,"03n07_warm_corridor_1",dab);
    if(purpleStrong>.08f){for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);cv::Vec2f* d=dab.ptr<cv::Vec2f>(y);for(int x=0;x<sourceLab.cols;++x){float aa=sp[x][1]+d[x][0],bb=sp[x][2]+d[x][1];const float protect=smoothstep(2.5f,11.0f,sp[x][1])*purpleStrong;aa+=protect*(softLowerBound(aa,.42f*std::max(sp[x][1],0.0f)+.65f,.95f)-aa);const float cool=smoothstep(3.0f,14.0f,-sp[x][2])*protect;bb+=cool*(softUpperBound(bb,1.5f,.95f)-bb);d[x][0]=aa-sp[x][1];d[x][1]=bb-sp[x][2];}}}
    if(checkpointDir) parity::emit(*checkpointDir,"03n08_nocross_pre",dab);
    std::vector<cv::Mat> dc;cv::split(dab,dc);cv::GaussianBlur(dc[0],dc[0],cv::Size(),.576,.576,cv::BORDER_DEFAULT);cv::GaussianBlur(dc[1],dc[1],cv::Size(),.576,.576,cv::BORDER_DEFAULT);cv::merge(dc,dab);
    if(checkpointDir) parity::emit(*checkpointDir,"03n09_guard_blur",dab);
    if(purpleStrong>.50f){for(int y=0;y<sourceLab.rows;++y){const cv::Vec3f* sp=sourceLab.ptr<cv::Vec3f>(y);cv::Vec2f* d=dab.ptr<cv::Vec2f>(y);for(int x=0;x<sourceLab.cols;++x)if(sp[x][1]>3.0f){float aa=softLowerBound(sp[x][1]+d[x][0],.40f*std::max(sp[x][1],0.0f)+.75f,.55f);d[x][0]=aa-sp[x][1];if(sp[x][2]<-4.0f){float bb=softUpperBound(sp[x][2]+d[x][1],1.5f,.55f);d[x][1]=bb-sp[x][2];}}}}
    if(checkpointDir) parity::emit(*checkpointDir,"03n10_nocross_post",dab);
    v65WarmMagentaRangeProtect(sourceLab,dab,wf,.85f*warmStrength);
    if(checkpointDir) parity::emit(*checkpointDir,"03n11_warm_corridor_2",dab);
    v65SceneAwareGlobalCastStop(sourceLab,dab,c,sceneRoutePre);
    if(checkpointDir) parity::emit(*checkpointDir,"03n12_scene_neutral_stop",dab);
    (void)applyV65NormalLowChromaVeilSpread(sourceLab,dab,c,!(sceneRoutePre&&sceneRoutePre->active));
    if(checkpointDir) parity::emit(*checkpointDir,"03n13_low_chroma_veil",dab);
    // Python V13 applies the V55 global-cast field lock BEFORE the final normal clip(-12,+12).
    // The caller owns both operations so their order cannot be accidentally inverted again.
    return purpleSafe;
}


struct V65SevereStats {
    std::array<float,3> q5{0,0,0}, q50{0,0,0}, q95{0,0,0};
    float medianSpread=0.0f;
    double score=0.0;
};

V65SevereStats v65SevereStats(const cv::Mat& rgb,const ColorAnalysis& c){
    V65SevereStats st;
    const v2::SevereCastStats exact=v2::severeCastStats(
        rgb,c.global_cast_conf,c.field_mag,c.branch=="global_cast",c.tonal_global_promoted);
    st.q5=exact.q5;st.q50=exact.q50;st.q95=exact.q95;
    st.medianSpread=exact.median_spread;st.score=exact.severe_score;
    return st;
}

struct V65Pchip5 {
    std::array<double,5> x{},y{},m{};
};

static std::array<double,5> v65PchipSlopes5(const std::array<double,5>&x,const std::array<double,5>&y){
    std::array<double,4> h{},delta{};std::array<double,5>d{};
    for(int i=0;i<4;++i){h[i]=std::max(1e-15,x[i+1]-x[i]);delta[i]=(y[i+1]-y[i])/h[i];}
    for(int k=1;k<4;++k){
        if(delta[k-1]==0.0||delta[k]==0.0||std::signbit(delta[k-1])!=std::signbit(delta[k]))d[k]=0.0;
        else{const double w1=2.0*h[k]+h[k-1],w2=h[k]+2.0*h[k-1];d[k]=(w1+w2)/(w1/delta[k-1]+w2/delta[k]);}
    }
    auto edge=[](double h0,double h1,double m0,double m1){
        double d=((2.0*h0+h1)*m0-h0*m1)/(h0+h1);
        if(d==0.0||m0==0.0||std::signbit(d)!=std::signbit(m0))return 0.0;
        if(std::signbit(m0)!=std::signbit(m1)&&std::abs(d)>3.0*std::abs(m0))return 3.0*m0;
        return d;
    };
    d[0]=edge(h[0],h[1],delta[0],delta[1]);
    d[4]=edge(h[3],h[2],delta[3],delta[2]);
    return d;
}

static double v65PchipEval5(const V65Pchip5&p,double v){
    if(v<=p.x.front())return p.y.front();if(v>=p.x.back())return p.y.back();
    int i=0;while(i<3&&v>p.x[i+1])++i;
    const double h=std::max(1e-15,p.x[i+1]-p.x[i]),t=(v-p.x[i])/h,t2=t*t,t3=t2*t;
    return (2*t3-3*t2+1)*p.y[i]+(t3-2*t2+t)*h*p.m[i]+(-2*t3+3*t2)*p.y[i+1]+(t3-t2)*h*p.m[i+1];
}

cv::Mat v65SevereChannelBalance(const cv::Mat& rgb,double score,const V65SevereStats&st,bool sourceIsU8Grid){
    std::array<double,3> q5{},q50{},q95{};for(int k=0;k<3;++k){q5[k]=st.q5[k];q50[k]=st.q50[k];q95[k]=st.q95[k];}
    auto median3=[](std::array<double,3> v){std::sort(v.begin(),v.end());return v[1];};
    const double med5=median3(q5),med50=median3(q50),med95=median3(q95);
    const double max50=*std::max_element(q50.begin(),q50.end()),max95=*std::max_element(q95.begin(),q95.end());
    const double midRef=.62*max50+.38*med50,hiRef=.72*max95+.28*med95;cv::Mat out(rgb.size(),CV_32FC3);
    std::array<V65Pchip5,3> curves{};std::array<std::array<float,256>,3> lut{};
    for(int c=0;c<3;++c){
        const double x5=q5[c],x50=q50[c],x95=q95[c],y5=x5+score*.28*(med5-x5);
        double y50=x50<midRef?x50+score*.80*(midRef-x50):x50-score*.14*(x50-midRef);
        const double y95=x95<hiRef?x95+score*.82*(hiRef-x95):x95-score*.12*(x95-hiRef);
        // np.clip scalar semantics are min(max(x,lo),hi); this matters if the interval is inverted.
        y50=std::min(std::max(y50,y5+1e-4),y95-1e-4);
        auto& q=curves[c];q.x={0.0,x5,x50,x95,1.0};q.y={0.0,y5,y50,y95,1.0};
        for(int i=1;i<5;++i)if(q.x[i]<=q.x[i-1])q.x[i]=q.x[i-1]+1e-4;
        for(int i=1;i<5;++i)q.y[i]=std::max(q.y[i],q.y[i-1]);q.y[4]=1.0;q.m=v65PchipSlopes5(q.x,q.y);
        if(sourceIsU8Grid){for(int i=0;i<256;++i){const float gf=static_cast<float>(i)/255.0f;lut[c][i]=static_cast<float>(std::min(1.0,std::max(0.0,v65PchipEval5(q,static_cast<double>(gf)))));}}
    }
    parallelRows(rgb.rows,[&](int y){const cv::Vec3f*s=rgb.ptr<cv::Vec3f>(y);cv::Vec3f*d=out.ptr<cv::Vec3f>(y);for(int x=0;x<rgb.cols;++x)for(int c=0;c<3;++c){
        if(sourceIsU8Grid){const int idx=std::clamp(static_cast<int>(std::nearbyint(clampf(s[x][c],0,1)*255.0f)),0,255);d[x][c]=lut[c][idx];}
        else d[x][c]=static_cast<float>(std::min(1.0,std::max(0.0,v65PchipEval5(curves[c],static_cast<double>(s[x][c])))));
    }});
    return out;
}

struct V65SevereEdges { cv::Mat continuity; cv::Mat opposite; };

cv::Mat v65SevereChannelBalanceTonal(const cv::Mat& rgb,const cv::Mat& lab,double score,const V65SevereStats&st,bool sourceIsU8Grid,V65SevereEdges& originalEdges){
    cv::Mat bal=v65SevereChannelBalance(rgb,std::min(1.0,std::max(0.0,score)),st,sourceIsU8Grid), bl=rgbToLab(bal),raw(lab.size(),CV_32FC2),C0(lab.size(),CV_32F),L(lab.size(),CV_32F);std::vector<float>cvv;cvv.reserve(lab.total());
    for(int y=0;y<lab.rows;++y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y),*b=bl.ptr<cv::Vec3f>(y);cv::Vec2f*r=raw.ptr<cv::Vec2f>(y);float*cp=C0.ptr<float>(y),*lp=L.ptr<float>(y);for(int x=0;x<lab.cols;++x){r[x]={b[x][1]-s[x][1],b[x][2]-s[x][2]};cp[x]=std::hypot(s[x][1],s[x][2]);lp[x]=s[x][0]*.01f;cvv.push_back(cp[x]);}}
    const float cthr=clampf(percentileVector(cvv,52),9,24);const float centers[7]={.10f,.24f,.38f,.52f,.66f,.80f,.93f};float ev[7]={};
    for(int i=0;i<7;++i){std::array<std::vector<float>,3> vals;const float half=centers[i]<.88f?.085f:.065f;for(int y=0;y<lab.rows;++y){const cv::Vec3f*rp=rgb.ptr<cv::Vec3f>(y);const float*lp=L.ptr<float>(y),*cp=C0.ptr<float>(y);for(int x=0;x<lab.cols;++x)if(lp[x]>=centers[i]-half&&lp[x]<centers[i]+half&&cp[x]<cthr)for(int k=0;k<3;++k)vals[k].push_back(rp[x][k]);}if(vals[0].size()>=120){float m0=percentileVector(vals[0],50),m1=percentileVector(vals[1],50),m2=percentileVector(vals[2],50);ev[i]=smoothstep(.035f,.165f,std::max({m0,m1,m2})-std::min({m0,m1,m2}));}}
    cv::Mat e1(1,7,CV_32F,ev),e2;cv::GaussianBlur(e1,e2,cv::Size(),.72,.72,cv::BORDER_DEFAULT);for(int i=0;i<7;++i)ev[i]=e2.at<float>(0,i);
    // V195 parity: compute the six original-Lab Sobels once and derive BOTH immutable edge fields.
    std::vector<cv::Mat> ch;cv::split(lab,ch);cv::Mat Lx,Ly,ax,ay,bx,by,Lmag,abmag,edge,ca,cb;
    cv::Sobel(ch[0],Lx,CV_32F,1,0,3);cv::Sobel(ch[0],Ly,CV_32F,0,1,3);cv::Sobel(ch[1],ax,CV_32F,1,0,3);cv::Sobel(ch[1],ay,CV_32F,0,1,3);cv::Sobel(ch[2],bx,CV_32F,1,0,3);cv::Sobel(ch[2],by,CV_32F,0,1,3);
    cv::magnitude(Lx,Ly,Lmag);cv::Mat t1=ax.mul(ax)+ay.mul(ay)+bx.mul(bx)+by.mul(by);cv::sqrt(t1,abmag);edge=Lmag+.30f*abmag;cv::magnitude(ax,ay,ca);cv::magnitude(bx,by,cb);
    originalEdges.continuity=Lmag+.34f*ca+.34f*cb;originalEdges.opposite=Lmag+.32f*abmag;
    cv::Mat env(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const float*lp=L.ptr<float>(y),*ep=edge.ptr<float>(y);float*op=env.ptr<float>(y);for(int x=0;x<lab.cols;++x){
        // np.interp computes in float64 even for float32 xp/fp, then V13 casts the map to float32.
        const float e=static_cast<float>(npcompat::interp(static_cast<double>(lp[x]),centers,ev,7,static_cast<double>(ev[0]),static_cast<double>(ev[6])));
        const float mid=smoothstep(.15f,.34f,lp[x])*(1-smoothstep(.70f,.90f,lp[x])),tone=.16f+.84f*mid,eenv=.46f+.54f*e,interior=1-.24f*smoothstep(4,17,ep[x]);op[x]=clampf(tone*eenv*interior,.10f,1.0f);}});cv::GaussianBlur(env,env,cv::Size(),.75,.75,cv::BORDER_DEFAULT);
    parallelRows(raw.rows,[&](int y){cv::Vec2f*p=raw.ptr<cv::Vec2f>(y);const float*e=env.ptr<float>(y);for(int x=0;x<raw.cols;++x)p[x]*=e[x];});return raw;
}

cv::Mat v65SevereSkinReference(const cv::Mat& lab,const cv::Mat& base,cv::Mat* originalSkinCacheOut=nullptr){
    cv::Mat safe=lab.clone();parallelRows(lab.rows,[&](int y){cv::Vec3f*p=safe.ptr<cv::Vec3f>(y);const cv::Vec2f*d=base.ptr<cv::Vec2f>(y);for(int x=0;x<lab.cols;++x){p[x][1]+=.55f*d[x][0];p[x][2]+=.55f*d[x][1];}});
    cv::Mat s0=skinProtectMask(lab);if(originalSkinCacheOut)*originalSkinCacheOut=s0;cv::Mat s1=skinProtectMask(safe),skin(lab.size(),CV_32F);uint64_t broad=0;
    for(int y=0;y<lab.rows;++y){const cv::Vec3f*p=safe.ptr<cv::Vec3f>(y);const float*a=s0.ptr<float>(y),*b=s1.ptr<float>(y);float*o=skin.ptr<float>(y);for(int x=0;x<lab.cols;++x){const float basew=std::max(a[x],.92f*b[x]);broad+=basew>.35f;const float C=std::hypot(p[x][1],p[x][2]),warm=smoothstep(2.5f,10,p[x][1])*smoothstep(3,13,p[x][2])*(1-smoothstep(30,45,C))*smoothstep(16,34,p[x][0])*(1-smoothstep(88,97,p[x][0]));o[x]=basew*(.34f+.66f*warm);}}
    const float cov=static_cast<float>(broad)/std::max<size_t>(1,lab.total());if(cov>.28f){std::vector<cv::Mat> ch;cv::split(safe,ch);cv::Mat lm,d,d2,tex;cv::GaussianBlur(ch[0],lm,cv::Size(),2.2,2.2,cv::BORDER_DEFAULT);d=ch[0]-lm;d2=d.mul(d);cv::GaussianBlur(d2,d2,cv::Size(),2.0,2.0,cv::BORDER_DEFAULT);cv::sqrt(d2,tex);const float over=clampf((cov-.28f)/.34f,0,1);parallelRows(skin.rows,[&](int y){float*s=skin.ptr<float>(y);const float*t=tex.ptr<float>(y);for(int x=0;x<skin.cols;++x){s[x]*=(1-over)+over*(.32f+.68f*smoothstep(.55f,2.7f,t[x]));s[x]=std::pow(clampf(s[x],0,1),1+.75f*over);}});}
    cv::GaussianBlur(skin,skin,cv::Size(),1.1,1.1,cv::BORDER_DEFAULT);cv::min(skin,1.0,skin);cv::max(skin,0.0,skin);return skin;
}

void v65SevereNeutralCleanup(const cv::Mat& lab,cv::Mat& full,const cv::Mat& skin,float score){
    cv::Mat lab1=lab.clone(),C(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){cv::Vec3f*p=lab1.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y);float*c=C.ptr<float>(y);for(int x=0;x<lab.cols;++x){p[x][1]+=d[x][0];p[x][2]+=d[x][1];c[x]=std::hypot(p[x][1],p[x][2]);}});
    cv::Mat rgb=labToRgb(lab1),spread(lab.size(),CV_32F);std::vector<float>cvv;cvv.reserve(C.total());for(int y=0;y<C.rows;++y){const float*c=C.ptr<float>(y);const cv::Vec3f*r=rgb.ptr<cv::Vec3f>(y);float*s=spread.ptr<float>(y);for(int x=0;x<C.cols;++x){cvv.push_back(c[x]);s[x]=std::max({r[x][0],r[x][1],r[x][2]})-std::min({r[x][0],r[x][1],r[x][2]});}}
    const float cthr=clampf(percentileVector(cvv,36),5,15);struct V{float a=0,b=0;int n=0;};V v[3];const float blo[3]={.06f,.28f,.68f},bhi[3]={.30f,.72f,.94f},ks[3]={.40f,.48f,.26f};
    for(int k=0;k<3;++k){std::vector<float>aa,bb;for(int y=0;y<lab.rows;++y){const cv::Vec3f*p=lab1.ptr<cv::Vec3f>(y),*r=rgb.ptr<cv::Vec3f>(y);const float*c=C.ptr<float>(y),*sp=spread.ptr<float>(y),*sk=skin.ptr<float>(y);for(int x=0;x<lab.cols;++x){float mx=std::max({r[x][0],r[x][1],r[x][2]});float L=p[x][0]*.01f;if(c[x]<cthr&&sp[x]<.095f&&sk[x]<.20f&&mx>.055f&&L>=blo[k]&&L<bhi[k]){aa.push_back(p[x][1]);bb.push_back(p[x][2]);}}}if(aa.size()>=180){float al=percentileVector(aa,15),ah=percentileVector(aa,85),bl=percentileVector(bb,15),bh=percentileVector(bb,85);std::vector<float>ag,bg;for(size_t i=0;i<aa.size();++i)if(aa[i]>=al&&aa[i]<=ah&&bb[i]>=bl&&bb[i]<=bh){ag.push_back(aa[i]);bg.push_back(bb[i]);}if(!ag.empty()){v[k]={percentileVector(ag,50),percentileVector(bg,50),static_cast<int>(ag.size())};}}}
    cv::Mat da(lab.size(),CV_32F,cv::Scalar(0)),db(lab.size(),CV_32F,cv::Scalar(0));parallelRows(lab.rows,[&](int y){const cv::Vec3f*p=lab1.ptr<cv::Vec3f>(y);const float*c=C.ptr<float>(y),*sp=spread.ptr<float>(y),*sk=skin.ptr<float>(y);float*ap=da.ptr<float>(y),*bp=db.ptr<float>(y);for(int x=0;x<lab.cols;++x){const float L=p[x][0]*.01f,ws=1-smoothstep(.22f,.42f,L),wh=smoothstep(.62f,.84f,L),wm=clampf(1-.70f*ws-.70f*wh,0,1),ln=(1-smoothstep(.055f,.135f,sp[x]))*(1-smoothstep(cthr*.85f,cthr*1.55f,c[x]));const float wv[3]={ws,wm,wh};for(int k=0;k<3;++k)if(v[k].n>0){const float amt=score*ks[k]*wv[k]*ln*(1-.82f*sk[x]);ap[x]-=v[k].a*amt;bp[x]-=v[k].b*amt;}}});cv::GaussianBlur(da,da,cv::Size(),1.25,1.25,cv::BORDER_DEFAULT);cv::GaussianBlur(db,db,cv::Size(),1.25,1.25,cv::BORDER_DEFAULT);parallelRows(full.rows,[&](int y){cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*a=da.ptr<float>(y),*b=db.ptr<float>(y);for(int x=0;x<full.cols;++x){d[x][0]+=a[x];d[x][1]+=b[x];}});
}

cv::Mat v65PostWbSkin(const cv::Mat& lab,const cv::Mat& full,const cv::Mat& previous){
    cv::Mat cand=lab.clone();parallelRows(lab.rows,[&](int y){cv::Vec3f*p=cand.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y);for(int x=0;x<lab.cols;++x){p[x][1]+=d[x][0];p[x][2]+=d[x][1];}});cv::Mat raw=skinProtectMask(cand),bin;cv::threshold(raw,bin,.20,255,cv::THRESH_BINARY);bin.convertTo(bin,CV_8U);cv::Mat labels,stats,cent;int n=cv::connectedComponentsWithStats(bin,labels,stats,cent,8);const int area=lab.rows*lab.cols,minArea=std::max(80,static_cast<int>(area*.00045)),maxArea=static_cast<int>(area*.12);cv::Mat keep=cv::Mat::zeros(bin.size(),CV_8U);int kept=0;for(int i=1;i<n;++i){int a=stats.at<int>(i,cv::CC_STAT_AREA);if(a>=minArea&&a<=maxArea){keep.setTo(255,labels==i);kept+=a;}}if(!kept)return previous.clone();cv::Mat support;keep.convertTo(support,CV_32F,1.0/255.0);cv::GaussianBlur(support,support,cv::Size(),2.2,2.2,cv::BORDER_DEFAULT);cv::Mat post(lab.size(),CV_32F);parallelRows(post.rows,[&](int y){const float*r=raw.ptr<float>(y),*s=support.ptr<float>(y);float*o=post.ptr<float>(y);for(int x=0;x<post.cols;++x)o[x]=clampf((r[x]/.46f)*s[x],0,1);});cv::GaussianBlur(post,post,cv::Size(),1.15,1.15,cv::BORDER_DEFAULT);parallelRows(post.rows,[&](int y){const float*p=previous.ptr<float>(y);float*o=post.ptr<float>(y);for(int x=0;x<post.cols;++x)o[x]=std::max(o[x],p[x]);});return post;
}

void v65SevereWarmShadow(const cv::Mat& lab,cv::Mat& full,const cv::Mat& skin,const ColorAnalysis&c,float score){
    const float gate=clampf(score*(1-smoothstep(48,95,hueDiff(c.global_angle,52))),0,1);if(gate<.18f)return;cv::Mat a(lab.size(),CV_32F),b(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y);float*ap=a.ptr<float>(y),*bp=b.ptr<float>(y);for(int x=0;x<lab.cols;++x){ap[x]=s[x][1]+d[x][0];bp[x]=s[x][2]+d[x][1];}});cv::Mat ma,mb;cv::GaussianBlur(a,ma,cv::Size(),2.4,2.4,cv::BORDER_DEFAULT);cv::GaussianBlur(b,mb,cv::Size(),2.4,2.4,cv::BORDER_DEFAULT);cv::Mat w(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const float*ap=a.ptr<float>(y),*bp=b.ptr<float>(y),*qa=ma.ptr<float>(y),*qb=mb.ptr<float>(y),*sk=skin.ptr<float>(y);float*wp=w.ptr<float>(y);for(int x=0;x<lab.cols;++x){const float C=std::hypot(ap[x],bp[x])+1e-6f,mC=std::hypot(qa[x],qb[x])+1e-6f,coh=(ap[x]*qa[x]+bp[x]*qb[x])/(C*mC),blue=smoothstep(1.5f,7,-qb[x])*smoothstep(3,10,mC)*smoothstep(.55f,.90f,coh),dev=std::hypot(ap[x]-qa[x],bp[x]-qb[x]),L=s[x][0]*.01f;wp[x]=(1-smoothstep(.18f,.38f,L))*(1-smoothstep(18,30,C))*smoothstep(.75f,2.8f,dev)*smoothstep(.35f,2.8f,ap[x]-qa[x])*(1-.92f*blue)*(1-.86f*sk[x])*gate;}});cv::GaussianBlur(w,w,cv::Size(),.95,.95,cv::BORDER_DEFAULT);parallelRows(full.rows,[&](int y){cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*ap=a.ptr<float>(y),*bp=b.ptr<float>(y),*qa=ma.ptr<float>(y),*qb=mb.ptr<float>(y),*wp=w.ptr<float>(y);for(int x=0;x<full.cols;++x){d[x][0]+=(qa[x]-ap[x])*wp[x]*.72f;d[x][1]+=(qb[x]-bp[x])*wp[x]*.46f;}});
}

void v65SevereMidYellow(const cv::Mat& lab,cv::Mat& full,const cv::Mat& base,const cv::Mat& skin,const ColorAnalysis&c,float score){
    const float warm=(1-smoothstep(40,88,hueDiff(c.global_angle,52)))*score;if(warm<.18f)return;cv::Mat w(lab.size(),CV_32F),added(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y),*r=base.ptr<cv::Vec2f>(y);const float*sk=skin.ptr<float>(y);float*wp=w.ptr<float>(y),*ad=added.ptr<float>(y);for(int x=0;x<lab.cols;++x){float a=s[x][1]+d[x][0],b=s[x][2]+d[x][1],bref=s[x][2]+r[x][1],C=std::hypot(a,b),L=s[x][0]*.01f,add=std::max(b-bref-.45f,0.0f);ad[x]=add;wp[x]=smoothstep(.24f,.42f,L)*(1-smoothstep(.74f,.90f,L))*(1-smoothstep(24,40,C))*smoothstep(.35f,2.6f,add)*smoothstep(1.5f,5.5f,b)*(1-.75f*sk[x])*warm;}});cv::GaussianBlur(w,w,cv::Size(),1.10,1.10,cv::BORDER_DEFAULT);parallelRows(full.rows,[&](int y){cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*wp=w.ptr<float>(y),*ad=added.ptr<float>(y);for(int x=0;x<full.cols;++x)d[x][1]+=-std::min(ad[x],3.5f)*wp[x]*.72f;});
}

void v65EdgePreserve(const cv::Mat& lab,cv::Mat& full,const cv::Mat& edge){
    std::vector<cv::Mat>d;cv::split(full,d);cv::Mat ba,bb,ga,gb;cv::bilateralFilter(d[0],ba,0,1.65,3.2);cv::bilateralFilter(d[1],bb,0,1.65,3.2);cv::GaussianBlur(d[0],ga,cv::Size(),2.2,2.2,cv::BORDER_DEFAULT);cv::GaussianBlur(d[1],gb,cv::Size(),2.2,2.2,cv::BORDER_DEFAULT);cv::Mat sa=.70f*ba+.30f*ga,sb=.70f*bb+.30f*gb,w(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const float*ea=edge.ptr<float>(y),*a=d[0].ptr<float>(y),*b=d[1].ptr<float>(y),*qa=sa.ptr<float>(y),*qb=sb.ptr<float>(y);float*wp=w.ptr<float>(y);for(int x=0;x<lab.cols;++x){const float diff=std::hypot(a[x]-qa[x],b[x]-qb[x]);wp[x]=clampf((1-smoothstep(3,15,ea[x]))*smoothstep(.24f,1.35f,diff)*.92f,0,1);}});cv::GaussianBlur(w,w,cv::Size(),.75,.75,cv::BORDER_DEFAULT);parallelRows(full.rows,[&](int y){cv::Vec2f*p=full.ptr<cv::Vec2f>(y);const float*a=sa.ptr<float>(y),*b=sb.ptr<float>(y),*wp=w.ptr<float>(y);for(int x=0;x<full.cols;++x){p[x][0]=p[x][0]*(1-wp[x])+a[x]*wp[x];p[x][1]=p[x][1]*(1-wp[x])+b[x]*wp[x];}});
}

void v65FinalChromaEnvelope(const cv::Mat& lab,cv::Mat& full,const cv::Mat& skin,float score,const SceneRenderProfile& prof){
    cv::Mat scale(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*sk=skin.ptr<float>(y);float*sp=scale.ptr<float>(y);for(int x=0;x<lab.cols;++x){const float L=s[x][0]*.01f,C=std::hypot(s[x][1]+d[x][0],s[x][2]+d[x][1]),shadow=1-smoothstep(.14f,.31f,L),high=smoothstep(.74f,.92f,L),mid=smoothstep(.24f,.42f,L)*(1-smoothstep(.68f,.84f,L)),muted=smoothstep(3,8,C)*(1-smoothstep(25,39,C)),dense=smoothstep(34,55,C),neutralHi=high*(1-smoothstep(16,28,C)),midBoost=(score*.045f+.105f*prof.chroma_recovery)*mid*muted*(1-.95f*sk[x]);sp[x]=clampf(1+midBoost-score*.045f*dense-score*(.055f*shadow+.105f*high+.025f*neutralHi),.72f,1.15f);}});cv::GaussianBlur(scale,scale,cv::Size(),.95,.95,cv::BORDER_DEFAULT);parallelRows(full.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*sc=scale.ptr<float>(y);for(int x=0;x<full.cols;++x){float a=(s[x][1]+d[x][0])*sc[x],b=(s[x][2]+d[x][1])*sc[x];d[x][0]=a-s[x][1];d[x][1]=b-s[x][2];}});
}


void v65HighlightNoCross(const cv::Mat& lab,cv::Mat& full,const cv::Mat& skin,const ColorAnalysis&c,float score){if(c.branch!="global_cast"||score<.30f)return;float a=deg2rad(c.global_angle),ux=std::cos(a),uy=std::sin(a);cv::Mat w(lab.size(),CV_32F),rollback(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*sk=skin.ptr<float>(y);float*wp=w.ptr<float>(y),*rp=rollback.ptr<float>(y);for(int x=0;x<lab.cols;++x){float L=s[x][0]*.01f,C=std::hypot(s[x][1],s[x][2]),p0=s[x][1]*ux+s[x][2]*uy,p1=(s[x][1]+d[x][0])*ux+(s[x][2]+d[x][1])*uy;wp[x]=smoothstep(.48f,.66f,L)*smoothstep(.8f,4.5f,p0)*(1-smoothstep(30,45,C))*smoothstep(.05f,1.0f,-p1)*(1-.94f*sk[x]);rp[x]=std::max(-(p1+.25f),0.0f);}});cv::GaussianBlur(w,w,cv::Size(),1.10,1.10,cv::BORDER_DEFAULT);parallelRows(full.rows,[&](int y){cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*wp=w.ptr<float>(y),*rp=rollback.ptr<float>(y);for(int x=0;x<full.cols;++x){float r=rp[x]*wp[x];d[x][0]+=ux*r;d[x][1]+=uy*r;}});
}

void v65ChromaHoleRepair(const cv::Mat& lab,cv::Mat& full,float score){if(score<.55f)return;cv::Mat dc(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y);float*p=dc.ptr<float>(y);for(int x=0;x<lab.cols;++x)p[x]=std::hypot(s[x][1]+d[x][0],s[x][2]+d[x][1])-std::hypot(s[x][1],s[x][2]);});cv::Mat ref;cv::GaussianBlur(dc,ref,cv::Size(),1.25,1.25,cv::BORDER_DEFAULT);cv::Mat w(lab.size(),CV_32F),hole(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*rr=ref.ptr<float>(y),*dd=dc.ptr<float>(y);float*wp=w.ptr<float>(y),*hp=hole.ptr<float>(y);for(int x=0;x<lab.cols;++x){float h=std::max(rr[x]-dd[x],0.0f),C1=std::hypot(s[x][1]+d[x][0],s[x][2]+d[x][1])+1e-6f;hp[x]=h;wp[x]=smoothstep(.45f,1.60f,h)*smoothstep(10,22,s[x][0])*(1-smoothstep(84,96,s[x][0]))*smoothstep(3,8,C1+h);}});cv::GaussianBlur(w,w,cv::Size(),.55,.55,cv::BORDER_DEFAULT);parallelRows(full.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*wp=w.ptr<float>(y),*hp=hole.ptr<float>(y);for(int x=0;x<full.cols;++x){float a=s[x][1]+d[x][0],b=s[x][2]+d[x][1],C=std::hypot(a,b)+1e-6f,target=C+hp[x]*wp[x],sc=clampf(target/C,1,1.35f);d[x][0]=a*sc-s[x][1];d[x][1]=b*sc-s[x][2];}});
}


struct V65SkinPresence { float support=0.0f; cv::Mat halo; };
V65SkinPresence v65SkinPresence(const cv::Mat& skin){
    V65SkinPresence o;cv::Mat bin;cv::threshold(skin,bin,.42,255,cv::THRESH_BINARY);bin.convertTo(bin,CV_8U);const float cov=static_cast<float>(cv::countNonZero(bin))/std::max<size_t>(1,skin.total());
    cv::GaussianBlur(skin,o.halo,cv::Size(),7.5,7.5,cv::BORDER_DEFAULT);double hm=0;cv::minMaxLoc(o.halo,nullptr,&hm);if(hm>1e-6)o.halo*=static_cast<float>(1.0/hm);
    if(cv::countNonZero(bin)<64)return o;cv::Mat labels,stats,cent;int n=cv::connectedComponentsWithStats(bin,labels,stats,cent,8);int largest=0;for(int i=1;i<n;++i)largest=std::max(largest,stats.at<int>(i,cv::CC_STAT_AREA));const float lc=static_cast<float>(largest)/std::max<size_t>(1,skin.total());o.support=clampf(smoothstep(.008f,.040f,cov)*smoothstep(.0025f,.018f,lc),0,1);return o;
}

void v65SkinReferenceLeash(const cv::Mat& lab,cv::Mat& full,const cv::Mat& base,const cv::Mat& skin,float score){
    V65SkinPresence state=v65SkinPresence(skin);const float extra=state.support,pullBase=score*(.34f+.16f*score);cv::Mat w(lab.size(),CV_32F),safeA(lab.size(),CV_32F),safeB(lab.size(),CV_32F),sho(lab.size(),CV_32F);
    parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y),*bd=base.ptr<cv::Vec2f>(y);const float*sk=skin.ptr<float>(y);float*wp=w.ptr<float>(y),*sa=safeA.ptr<float>(y),*sb=safeB.ptr<float>(y),*sh=sho.ptr<float>(y);for(int x=0;x<lab.cols;++x){float xa=s[x][1]+.55f*bd[x][0],xb=s[x][2]+.55f*bd[x][1],a=s[x][1]+d[x][0],b=s[x][2]+d[x][1],Cs=std::hypot(xa,xb)+1e-6f,C=std::hypot(a,b)+1e-6f,hs=rad2deg(std::atan2(xb,xa+1e-8f)),h=rad2deg(std::atan2(b,a+1e-8f));if(hs<0)hs+=360;if(h<0)h+=360;float hr=smoothstep(8,22,hueDiff(h,hs)),cr=smoothstep(1.06f,1.28f,C/(Cs+1.5f)),ov=1-smoothstep(14,48,hueDiff(h,43)),pull=clampf(pullBase+.18f*std::max(hr,cr)+.055f*extra*ov,0,.76f);sa[x]=xa;sb[x]=xb;sh[x]=ov;wp[x]=sk[x]*pull;}});
    cv::GaussianBlur(w,w,cv::Size(),1.0,1.0,cv::BORDER_DEFAULT);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const cv::Vec2f*bd=base.ptr<cv::Vec2f>(y);const float*sk=skin.ptr<float>(y),*wp=w.ptr<float>(y),*sa=safeA.ptr<float>(y),*sb=safeB.ptr<float>(y),*sh=sho.ptr<float>(y);for(int x=0;x<lab.cols;++x){float a=s[x][1]+d[x][0],b=s[x][2]+d[x][1];a=a*(1-wp[x])+sa[x]*wp[x];b=b*(1-wp[x])+sb[x]*wp[x];float C2=std::hypot(a,b)+1e-6f,Cs=std::hypot(sa[x],sb[x])+1e-6f,cap=Cs*(1.10f-.025f*extra*sh[x])+1.8f-.18f*extra*sh[x],over=smoothstep(0,3,C2-cap)*sk[x],k=std::min(C2,cap)/C2;a=a*(1-over)+a*k*over;b=b*(1-over)+b*k*over;d[x][0]=a-s[x][1];d[x][1]=b-s[x][2];}});
}

void v65OppositeFamilyEnrich(const cv::Mat& lab,cv::Mat& full,const cv::Mat& skin,const cv::Mat& skinDetect,const ColorAnalysis&c,float score,const cv::Mat& edge){
    const float ang=std::fmod(c.global_angle+180.0f,360.0f),ox=std::cos(deg2rad(ang)),oy=std::sin(deg2rad(ang));cv::Mat a(lab.size(),CV_32F),b(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y);float*ap=a.ptr<float>(y),*bp=b.ptr<float>(y);for(int x=0;x<lab.cols;++x){ap[x]=s[x][1]+d[x][0];bp[x]=s[x][2]+d[x][1];}});cv::Mat ma,mb;cv::GaussianBlur(a,ma,cv::Size(),3.8,3.8,cv::BORDER_DEFAULT);cv::GaussianBlur(b,mb,cv::Size(),3.8,3.8,cv::BORDER_DEFAULT);V65SkinPresence st=v65SkinPresence(skinDetect);const float overlap=1-smoothstep(16,52,hueDiff(ang,43)),driver=clampf(st.support*overlap,0,1);cv::Mat w(lab.size(),CV_32F),dc(lab.size(),CV_32F);
    parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const float*ap=a.ptr<float>(y),*bp=b.ptr<float>(y),*qa=ma.ptr<float>(y),*qb=mb.ptr<float>(y),*sk=skin.ptr<float>(y),*ha=st.halo.ptr<float>(y),*ep=edge.ptr<float>(y);float*wp=w.ptr<float>(y),*dp=dc.ptr<float>(y);for(int x=0;x<lab.cols;++x){float C=std::hypot(ap[x],bp[x])+1e-6f,mC=std::hypot(qa[x],qb[x])+1e-6f,ux=ap[x]/C,uy=bp[x]/C,align=ux*ox+uy*oy,coh=(ap[x]*qa[x]+bp[x]*qb[x])/(C*mC),la=(qa[x]*ox+qb[x]*oy)/mC,L=s[x][0]*.01f,fam=smoothstep(.34f,.78f,align)*smoothstep(.24f,.70f,la),co=smoothstep(.58f,.91f,coh),evi=smoothstep(3.2f,7.8f,C)*(1-smoothstep(27,42,C))*smoothstep(3.2f,8.5f,mC),body=smoothstep(.16f,.34f,L)*(1-smoothstep(.70f,.87f,L)),inter=.28f+.72f*(1-smoothstep(4.5f,16,ep[x])),local=clampf(1-driver*(.42f*ha[x]+.13f*sk[x]+.03f),.20f,1);wp[x]=fam*co*evi*body*inter*(1-.91f*sk[x])*local;dp[x]=(2.25f+1.65f*score)*(1-.23f*driver);}});cv::GaussianBlur(w,w,cv::Size(),1.30,1.30,cv::BORDER_DEFAULT);parallelRows(full.rows,[&](int y){cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*ap=a.ptr<float>(y),*bp=b.ptr<float>(y),*wp=w.ptr<float>(y),*amp=dc.ptr<float>(y);for(int x=0;x<full.cols;++x){float C=std::hypot(ap[x],bp[x])+1e-6f,z=wp[x]*amp[x];d[x][0]+=(ap[x]/C)*z;d[x][1]+=(bp[x]/C)*z;}});
}

void v65WhiteAndOppositeHighlightGuards(const cv::Mat& lab,cv::Mat& full,const cv::Mat& base,const cv::Mat& skin,const ColorAnalysis&c,float score){
    const float ang=std::fmod(c.global_angle+360.0f,360.0f),ux=std::cos(deg2rad(ang)),uy=std::sin(deg2rad(ang)),warm=(1-smoothstep(38,90,hueDiff(ang,52)))*score;
    cv::Mat wpj(lab.size(),CV_32F),opj(lab.size(),CV_32F);float maxOpp=0;
    for(int y=0;y<lab.rows;++y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y),*r=base.ptr<cv::Vec2f>(y);float*q=wpj.ptr<float>(y),*p=opj.ptr<float>(y);for(int x=0;x<lab.cols;++x){float A=s[x][1]+d[x][0],B=s[x][2]+d[x][1],ra=s[x][1]+r[x][0],rb=s[x][2]+r[x][1],extra=(A-ra)*ux+(B-rb)*uy,opp=-extra;q[x]=extra;p[x]=opp;maxOpp=std::max(maxOpp,opp);}}
    cv::Mat ww(lab.size(),CV_32F),ow(lab.size(),CV_32F);
    parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const float*sk=skin.ptr<float>(y),*q=wpj.ptr<float>(y),*p=opj.ptr<float>(y);float*a=ww.ptr<float>(y),*b=ow.ptr<float>(y);for(int x=0;x<lab.cols;++x){float C0=std::hypot(s[x][1],s[x][2]),L=s[x][0]*.01f;a[x]=(warm>=.18f)?smoothstep(.40f,.62f,L)*(1-smoothstep(.88f,.97f,L))*(1-smoothstep(18,30,C0))*smoothstep(.45f,3.0f,q[x])*(1-.95f*sk[x])*warm:0;b[x]=(maxOpp>.55f)?smoothstep(.54f,.73f,L)*(1-.18f*smoothstep(.92f,.985f,L))*(1-smoothstep(16,31,C0))*smoothstep(.55f,3.2f,p[x])*(1-.94f*sk[x])*score:0;}});
    cv::GaussianBlur(ww,ww,cv::Size(),1.20,1.20,cv::BORDER_DEFAULT);cv::GaussianBlur(ow,ow,cv::Size(),1.15,1.15,cv::BORDER_DEFAULT);
    parallelRows(full.rows,[&](int y){cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*a=ww.ptr<float>(y),*b=ow.ptr<float>(y),*q=wpj.ptr<float>(y),*p=opj.ptr<float>(y);for(int x=0;x<full.cols;++x){float rw=std::max(q[x],0.0f)*a[x]*.72f,ro=std::max(p[x],0.0f)*b[x]*.72f;d[x][0]+=(-ux*rw+ux*ro);d[x][1]+=(-uy*rw+uy*ro);}});
}

void v65DarkSpeckle(const cv::Mat& lab,cv::Mat& full,const cv::Mat& skin,float score){cv::Mat a(lab.size(),CV_32F),b(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y);float*ap=a.ptr<float>(y),*bp=b.ptr<float>(y);for(int x=0;x<lab.cols;++x){ap[x]=s[x][1]+d[x][0];bp[x]=s[x][2]+d[x][1];}});cv::Mat sa,sb;cv::bilateralFilter(a,sa,0,2.0,3.0);cv::bilateralFilter(b,sb,0,2.0,3.0);std::vector<cv::Mat>ch;cv::split(lab,ch);cv::Mat gx,gy,edge;cv::Sobel(ch[0],gx,CV_32F,1,0,3);cv::Sobel(ch[0],gy,CV_32F,0,1,3);cv::magnitude(gx,gy,edge);cv::Mat w(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const float*ap=a.ptr<float>(y),*bp=b.ptr<float>(y),*qa=sa.ptr<float>(y),*qb=sb.ptr<float>(y),*ep=edge.ptr<float>(y),*sk=skin.ptr<float>(y);float*wp=w.ptr<float>(y);for(int x=0;x<lab.cols;++x){float L=s[x][0]*.01f,C=std::hypot(ap[x],bp[x]),diff=std::hypot(ap[x]-qa[x],bp[x]-qb[x]);wp[x]=smoothstep(.07f,.15f,L)*(1-smoothstep(.30f,.42f,L))*(1-smoothstep(15,25,C))*(1-smoothstep(3,13,ep[x]))*smoothstep(.55f,2.4f,diff)*(1-.90f*sk[x])*(.55f+.45f*score);}});cv::GaussianBlur(w,w,cv::Size(),.85,.85,cv::BORDER_DEFAULT);parallelRows(full.rows,[&](int y){cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*ap=a.ptr<float>(y),*bp=b.ptr<float>(y),*qa=sa.ptr<float>(y),*qb=sb.ptr<float>(y),*wp=w.ptr<float>(y);for(int x=0;x<full.cols;++x){d[x][0]+=(qa[x]-ap[x])*wp[x];d[x][1]+=(qb[x]-bp[x])*wp[x];}});
}

void v65DarkSkinGuard(const cv::Mat& lab,cv::Mat& full,const cv::Mat& base,const cv::Mat& skin){double smx=0;cv::minMaxLoc(skin,nullptr,&smx);if(smx<.08)return;cv::Mat guard(lab.size(),CV_32F),scale(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y),*r=base.ptr<cv::Vec2f>(y);const float*sk=skin.ptr<float>(y);float*g=guard.ptr<float>(y),*sc=scale.ptr<float>(y);for(int x=0;x<lab.cols;++x){float L=s[x][0]*.01f,C=std::hypot(s[x][1]+d[x][0],s[x][2]+d[x][1])+1e-6f,Cr=std::hypot(s[x][1]+r[x][0],s[x][2]+r[x][1])+1e-6f,cap=Cr*(1+.08f*smoothstep(.34f,.58f,L))+.55f+1.15f*smoothstep(.36f,.60f,L),over=clampf((C-cap)/(3+.08f*Cr),0,1),w=clampf(sk[x]*(1-smoothstep(.38f,.62f,L))*smoothstep(.16f,.30f,L),0,1);g[x]=w*over;sc[x]=std::min(C,cap)/C;}});cv::GaussianBlur(guard,guard,cv::Size(),1.2,1.2,cv::BORDER_DEFAULT);parallelRows(full.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*g=guard.ptr<float>(y),*sc=scale.ptr<float>(y);for(int x=0;x<full.cols;++x){float a=s[x][1]+d[x][0],b=s[x][2]+d[x][1];a=a*(1-g[x])+a*sc[x]*g[x];b=b*(1-g[x])+b*sc[x]*g[x];d[x][0]=a-s[x][1];d[x][1]=b-s[x][2];}});
}

void v65ResidualCoolGuard(const cv::Mat& lab,cv::Mat& full,const cv::Mat& base,const cv::Mat& skin,float score){cv::Mat a(lab.size(),CV_32F),b(lab.size(),CV_32F),refa(lab.size(),CV_32F),refb(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y),*r=base.ptr<cv::Vec2f>(y);float*ap=a.ptr<float>(y),*bp=b.ptr<float>(y),*ra=refa.ptr<float>(y),*rb=refb.ptr<float>(y);for(int x=0;x<lab.cols;++x){ap[x]=s[x][1]+d[x][0];bp[x]=s[x][2]+d[x][1];ra[x]=s[x][1]+r[x][0];rb[x]=s[x][2]+r[x][1];}});cv::Mat ma,mb;cv::GaussianBlur(a,ma,cv::Size(),2.4,2.4,cv::BORDER_DEFAULT);cv::GaussianBlur(b,mb,cv::Size(),2.4,2.4,cv::BORDER_DEFAULT);cv::Mat w(lab.size(),CV_32F),intro(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const float*ap=a.ptr<float>(y),*bp=b.ptr<float>(y),*qa=ma.ptr<float>(y),*qb=mb.ptr<float>(y),*ra=refa.ptr<float>(y),*rb=refb.ptr<float>(y),*sk=skin.ptr<float>(y);float*wp=w.ptr<float>(y),*ip=intro.ptr<float>(y);for(int x=0;x<lab.cols;++x){float C=std::hypot(ap[x],bp[x])+1e-6f,mC=std::hypot(qa[x],qb[x])+1e-6f,coh=(ap[x]*qa[x]+bp[x]*qb[x])/(C*mC),I=std::max(ap[x]-ra[x]-.45f,0.0f),L=s[x][0]*.01f;ip[x]=I;wp[x]=smoothstep(3,11,-bp[x])*smoothstep(.55f,.90f,coh)*(1-smoothstep(34,48,C))*smoothstep(.08f,.18f,L)*(1-smoothstep(.94f,.985f,L))*smoothstep(.30f,2.6f,I)*smoothstep(2,8,-rb[x])*(1-.94f*sk[x])*score;}});cv::GaussianBlur(w,w,cv::Size(),1.10,1.10,cv::BORDER_DEFAULT);parallelRows(full.rows,[&](int y){cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*wp=w.ptr<float>(y),*ip=intro.ptr<float>(y);for(int x=0;x<full.cols;++x)d[x][0]+=-std::min(ip[x],3.5f)*wp[x]*.76f;});
}

void v65StrongShadowFloor(const cv::Mat& lab,cv::Mat& full,const cv::Mat& skin,const ColorAnalysis&c,float score){if(score<.90f||c.branch!="global_cast")return;std::vector<float>ret;for(int y=0;y<lab.rows;++y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*sk=skin.ptr<float>(y);for(int x=0;x<lab.cols;++x){float L=s[x][0]*.01f,C0=std::hypot(s[x][1],s[x][2])+1e-6f,C1=std::hypot(s[x][1]+d[x][0],s[x][2]+d[x][1])+1e-6f;if(L>.14f&&L<.48f&&C0>12&&C0<62&&C1>3&&sk[x]<.28f)ret.push_back(C1/(C0+1e-3f));}}if(ret.size()<1200)return;float floorRatio=clampf(.78f*percentileVector(ret,35),.20f,.36f);cv::Mat w(lab.size(),CV_32F),def(lab.size(),CV_32F);parallelRows(lab.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);const cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*sk=skin.ptr<float>(y);float*wp=w.ptr<float>(y),*df=def.ptr<float>(y);for(int x=0;x<lab.cols;++x){float L=s[x][0]*.01f,C0=std::hypot(s[x][1],s[x][2])+1e-6f,C1=std::hypot(s[x][1]+d[x][0],s[x][2]+d[x][1])+1e-6f,z=std::max(floorRatio*C0-C1,0.0f);df[x]=z;wp[x]=smoothstep(1,4,z)*smoothstep(.10f,.22f,L)*(1-smoothstep(.48f,.58f,L))*smoothstep(9,18,C0)*(1-smoothstep(15,24,C1))*clampf(1-.90f*sk[x],.10f,1);}});cv::GaussianBlur(w,w,cv::Size(),1.50,1.50,cv::BORDER_DEFAULT);parallelRows(full.rows,[&](int y){const cv::Vec3f*s=lab.ptr<cv::Vec3f>(y);cv::Vec2f*d=full.ptr<cv::Vec2f>(y);const float*wp=w.ptr<float>(y),*df=def.ptr<float>(y);for(int x=0;x<full.cols;++x){float a=s[x][1]+d[x][0],b=s[x][2]+d[x][1],C=std::hypot(a,b)+1e-6f,add=std::min(.78f*df[x]*wp[x],4.0f),sc=clampf((C+add)/C,1,1.35f);d[x][0]=a*sc-s[x][1];d[x][1]=b*sc-s[x][2];}});
}

cv::Mat v65SevereCastRebuild(const cv::Mat& rgb,const cv::Mat& lab,const cv::Mat& base,ColorAnalysis&c,bool sourceIsU8Grid,const fs::path* checkpointDir=nullptr,cv::Mat* originalSkinCacheOut=nullptr){
    V65SevereStats st=v65SevereStats(rgb,c);
    if(st.score<.30||c.branch!="global_cast"||c.tonal_global_promoted)return cv::Mat();
    const double scoreD=st.score;
    const float score=static_cast<float>(scoreD);
    c.severe_cast_score=score;
    c.branch_name="severe_cast_v8";
    const bool strong=score>=.75f;
    if(checkpointDir) parity::emit(*checkpointDir,"03s00_input_sigma085",base);

    const SceneRenderProfile prof=sceneRenderProfile(lab,c);
    cv::Mat skin=v65SevereSkinReference(lab,base,originalSkinCacheOut);
    V65SevereEdges edges;
    cv::Mat channel=v65SevereChannelBalanceTonal(
        rgb,lab,std::min(1.0,std::max(0.0,scoreD*(strong?1.02:1.0))),st,sourceIsU8Grid,edges);
    if(checkpointDir) parity::emit(*checkpointDir,"03s01_channel_balance",channel);

    // Python V13 array expression: severe blend + L-normalized dark guard.
    cv::Mat full=v2::severeBlendDarkGuard(lab,base,channel,score,strong);
    channel.release();
    if(checkpointDir) parity::emit(*checkpointDir,"03s02_blend_dark",full);

    v65SevereNeutralCleanup(lab,full,skin,clampf(score*(.62f+.38f*prof.muffled),0,1));
    if(checkpointDir) parity::emit(*checkpointDir,"03s03_neutral_cleanup",full);

    cv::Mat post=v65PostWbSkin(lab,full,skin);
    for(int y=0;y<skin.rows;++y){
        float*s=skin.ptr<float>(y);const float*p=post.ptr<float>(y);
        for(int x=0;x<skin.cols;++x)s[x]=std::max(s[x],.35f*p[x]);
    }
    if(strong){
        v65SevereWarmShadow(lab,full,skin,c,score);
        v65SevereMidYellow(lab,full,base,skin,c,score);
    }
    if(checkpointDir) parity::emit(*checkpointDir,"03s04_warm_shadow_midyellow",full);

    v65OppositeFamilyEnrich(lab,full,skin,post,c,score,edges.opposite);
    if(checkpointDir) parity::emit(*checkpointDir,"03s05_opposite_enrich",full);

    v65WhiteAndOppositeHighlightGuards(lab,full,base,skin,c,score);
    if(checkpointDir) parity::emit(*checkpointDir,"03s06_white_opposite_hi",full);

    v65SkinReferenceLeash(lab,full,base,skin,score);
    if(checkpointDir) parity::emit(*checkpointDir,"03s07_skin_leash",full);

    v65EdgePreserve(lab,full,edges.continuity);
    if(checkpointDir) parity::emit(*checkpointDir,"03s08_continuity_1",full);

    v65DarkSpeckle(lab,full,skin,score);
    if(checkpointDir) parity::emit(*checkpointDir,"03s09_dark_speckle",full);

    v65FinalChromaEnvelope(lab,full,skin,score,prof);
    if(checkpointDir) parity::emit(*checkpointDir,"03s10_final_chroma_envelope",full);

    v65DarkSkinGuard(lab,full,base,skin);
    if(checkpointDir) parity::emit(*checkpointDir,"03s11_dark_skin_guard",full);

    v65ResidualCoolGuard(lab,full,base,skin,score);
    if(checkpointDir) parity::emit(*checkpointDir,"03s12_residual_cool_guard",full);

    v65EdgePreserve(lab,full,edges.continuity);
    if(checkpointDir) parity::emit(*checkpointDir,"03s13_continuity_2",full);

    (void)v2::softVectorLimitInPlace(full,25.0f+13.0f*score,0.72f);
    if(checkpointDir) parity::emit(*checkpointDir,"03s14_soft_vector_limit",full);

    v65HighlightNoCross(lab,full,skin,c,score);
    if(checkpointDir) parity::emit(*checkpointDir,"03s15_highlight_nocross",full);

    v65ChromaHoleRepair(lab,full,score);
    if(checkpointDir) parity::emit(*checkpointDir,"03s16_chroma_hole",full);

    v65StrongShadowFloor(lab,full,skin,c,score);
    if(checkpointDir) parity::emit(*checkpointDir,"03s17_shadow_floor",full);
    return full;
}


cv::Mat v55LargeGlobalCastBaseDelta(const cv::Mat& lab,float conf,int tileSize=896){
    // Direct translation of Python V13 _v55_large_global_cast_base_delta.
    // Scalar-stat dtype is intentional: scalar-q percentile stays float32, while
    // np.percentile(aa,[10,90]) returns float64 thresholds.
    CV_Assert(lab.type()==CV_32FC3);
    const int H=lab.rows,W=lab.cols;
    cv::Mat C(H,W,CV_32F);
    std::vector<float> cvals;cvals.reserve(lab.total());
    for(int y=0;y<H;++y){
        const cv::Vec3f*sp=lab.ptr<cv::Vec3f>(y);float*cp=C.ptr<float>(y);
        for(int x=0;x<W;++x){
            const float aa=sp[x][1],bb=sp[x][2];
            const float aa2=aa*aa,bb2=bb*bb,sum=aa2+bb2;
            const float v=std::sqrt(sum);
            cp[x]=v;cvals.push_back(v);
        }
    }

    float p=percentileVector(cvals,38.0);
    std::vector<float> aa,bb;aa.reserve(lab.total()/3);bb.reserve(lab.total()/3);
    auto gatherNeutral=[&](float lmin,float cmax){
        aa.clear();bb.clear();
        for(int y=0;y<H;++y){
            const cv::Vec3f*sp=lab.ptr<cv::Vec3f>(y);const float*cp=C.ptr<float>(y);
            for(int x=0;x<W;++x)if(sp[x][0]>lmin&&cp[x]<cmax){aa.push_back(sp[x][1]);bb.push_back(sp[x][2]);}
        }
    };
    gatherNeutral(42.0f,p);
    if(aa.size()<1000){p=percentileVector(cvals,52.0);gatherNeutral(35.0f,p);}

    double sa=0.0,sb=0.0;
    if(!aa.empty()){
        const double loa=npcompat::percentileVectorQ64(aa,10.0);
        const double hia=npcompat::percentileVectorQ64(aa,90.0);
        const double lob=npcompat::percentileVectorQ64(bb,10.0);
        const double hib=npcompat::percentileVectorQ64(bb,90.0);
        std::vector<float> ag,bg;ag.reserve(aa.size());bg.reserve(bb.size());
        for(size_t i=0;i<aa.size();++i){
            const double av=static_cast<double>(aa[i]),bv=static_cast<double>(bb[i]);
            if(av>=loa&&av<=hia&&bv>=lob&&bv<=hib){ag.push_back(aa[i]);bg.push_back(bb[i]);}
        }
        if(!ag.empty()){
            sa=static_cast<double>(npcompat::median(std::move(ag)));
            sb=static_cast<double>(npcompat::median(std::move(bg)));
        }else{
            sa=static_cast<double>(npcompat::median(aa));
            sb=static_cast<double>(npcompat::median(bb));
        }
    }
    const float aShift=static_cast<float>(1.02*sa);
    const float bShift=static_cast<float>(1.02*sb);

    p=percentileVector(cvals,68.0);
    std::vector<float> gav,gbv;gav.reserve(lab.total()/2);gbv.reserve(lab.total()/2);
    auto gatherResidual=[&](float lmin,float cmax){
        gav.clear();gbv.clear();
        for(int y=0;y<H;++y){
            const cv::Vec3f*sp=lab.ptr<cv::Vec3f>(y);const float*cp=C.ptr<float>(y);
            for(int x=0;x<W;++x)if(cp[x]<cmax&&sp[x][0]>lmin){
                gav.push_back(sp[x][1]-aShift);gbv.push_back(sp[x][2]-bShift);
            }
        }
    };
    gatherResidual(16.0f,p);
    if(gav.size()<128){p=percentileVector(cvals,78.0);gatherResidual(12.0f,p);}
    const double ga=gav.empty()?0.0:static_cast<double>(npcompat::median(std::move(gav)));
    const double gb=gbv.empty()?0.0:static_cast<double>(npcompat::median(std::move(gbv)));
    const double castx=sa+0.58*ga;
    const double casty=sb+0.58*gb;
    const double castmag=std::hypot(castx,casty);
    cv::Mat out=cv::Mat::zeros(H,W,CV_32FC2);
    if(castmag<1e-5)return out;

    const float ux=static_cast<float>(castx/castmag);
    const float uy=static_cast<float>(casty/castmag);
    const float vx=-uy,vy=ux;
    const double strengthD=std::clamp((static_cast<double>(conf)-0.65)/0.30,0.0,1.0);
    const float blend=static_cast<float>(0.42+0.16*strengthD);
    const float c0=static_cast<float>(std::clamp(0.88*castmag,0.0,8.0));
    const double lfSigma=std::clamp(static_cast<double>(std::min(H,W))*0.0030,1.6,4.8);
    const int halo=std::max(12,static_cast<int>(std::ceil(4.0*lfSigma))+2),ts=std::max(256,tileSize);

    for(int y0=0;y0<H;y0+=ts){
        const int y1=std::min(H,y0+ts),ys=std::max(0,y0-halo),ye=std::min(H,y1+halo),iy0=y0-ys;
        for(int x0=0;x0<W;x0+=ts){
            const int x1=std::min(W,x0+ts),xs=std::max(0,x0-halo),xe=std::min(W,x1+halo),ix0=x0-xs,th=ye-ys,tw=xe-xs;
            cv::Mat at(th,tw,CV_32F),bt(th,tw,CV_32F),alpha(th,tw,CV_32F);
            for(int yy=0;yy<th;++yy){
                const cv::Vec3f*sp=lab.ptr<cv::Vec3f>(ys+yy);const float*cp=C.ptr<float>(ys+yy);
                float*ap=at.ptr<float>(yy),*bp=bt.ptr<float>(yy),*wp=alpha.ptr<float>(yy);
                for(int xx=0;xx<tw;++xx){
                    const int gx=xs+xx;const float Cv=cp[gx],Lv=sp[gx][0];
                    const float av=sp[gx][1]-aShift,bv=sp[gx][2]-bShift;ap[xx]=av;bp[xx]=bv;
                    float p0=av*ux;const float p1=bv*uy;p0+=p1;const float par=p0;
                    float q0=av*vx;const float q1=bv*vy;q0+=q1;const float perp=q0;
                    float den=0.32f*Cv;den+=2.35f;
                    const float den2=den*den,perp2=perp*perp;
                    float exponent=-perp2;exponent/=den2;
                    float w=std::exp(exponent);w*=0.24f;
                    float light=smoothstep(10.0,78.0,Lv);light*=0.44f;light+=0.56f;w*=light;
                    float chrom=smoothstep(22.0,52.0,Cv);chrom*=0.22f;chrom=1.0f-chrom;w*=chrom;
                    wp[xx]=w;
                }
            }
            cv::GaussianBlur(alpha,alpha,cv::Size(),lfSigma,lfSigma,cv::BORDER_DEFAULT);
            for(int yy=0;yy<y1-y0;++yy){
                const int ty=iy0+yy;const cv::Vec3f*sp=lab.ptr<cv::Vec3f>(y0+yy);const float*cp=C.ptr<float>(y0+yy);
                const float*ap=at.ptr<float>(ty),*bp=bt.ptr<float>(ty),*wp=alpha.ptr<float>(ty);cv::Vec2f*op=out.ptr<cv::Vec2f>(y0+yy);
                for(int xx=0;xx<x1-x0;++xx){
                    const int tx=ix0+xx,gx=x0+xx;const float av=ap[tx],bv=bp[tx],Cv=cp[gx],alphaV=wp[tx];
                    float p0=av*ux;const float p1=bv*uy;p0+=p1;const float par=p0;
                    float q0=av*vx;const float q1=bv*vy;q0+=q1;const float perp=q0;
                    float remove=alphaV*c0;const float par2=par-remove;
                    float hole=0.05f*alphaV;hole*=smoothstep(0.0,18.0,Cv);hole=1.0f-hole;
                    const float perpOut=perp*hole;
                    float aa2=par2*ux;aa2+=perpOut*vx;
                    float bb2=par2*uy;bb2+=perpOut*vy;
                    float da=aa2-sp[gx][1];da*=blend;
                    float db=bb2-sp[gx][2];db*=blend;
                    op[gx][0]=da;op[gx][1]=db;
                }
            }
        }
    }
    return out;
}

cv::Mat buildExactSkinColorLab(const cv::Mat& sourceRgb,const cv::Mat& sourceLab,const cv::Mat& sourceProxyRgb,Backend backend,bool& openclUsed,ColorAnalysis& exactColor,bool sourceIsU8Grid,const SceneMeta* sceneRoutePre=nullptr,const fs::path* checkpointDir=nullptr,cv::Mat* originalSkinCacheOut=nullptr) {
    // Retained V65-compatible full-resolution pre-skin colour field. Safe-V6/warm-blotch remain product-blocked.
    const uint64_t pixels=static_cast<uint64_t>(sourceRgb.total());
    // Python V13 uses full-resolution V54 judgement for ordinary images. For >8 MP the
    // proxy is only a scalar shortcut when it positively identifies the bounded-memory global route;
    // otherwise the route is revalidated on full resolution. The accepted large direct field is
    // rebuilt from original-resolution Lab by v55LargeGlobalCastBaseDelta.
    bool largeDirect=false;
    if(pixels<=8000000ULL){
        exactColor=analyzeColorV54(sourceRgb);
    }else{
        const ColorAnalysis proxyColor=analyzeColorV54(sourceProxyRgb);
        const bool proxyLargeGlobal=(proxyColor.branch=="global_cast") ||
            (proxyColor.global_cast_conf>=.64f && proxyColor.split_tone_conf<.55f &&
             proxyColor.field_mag>=4.0f && !proxyColor.tonal_global_candidate);
        largeDirect=proxyLargeGlobal && !proxyColor.tonal_global_promoted;
        exactColor=largeDirect ? proxyColor : analyzeColorV54(sourceRgb);
        if(largeDirect) exactColor.branch="global_cast";
    }
    cv::Mat dab;
    if(largeDirect){
        // Python V13 >8MP bounded-memory path: scalar route may come from the proxy, but
        // the actual dAB field is rebuilt directly from full-resolution Lab.
        dab=v55LargeGlobalCastBaseDelta(sourceLab,exactColor.global_cast_conf);
    }else{
        const cv::Mat baseLab=rgbToLab(colorRestoreProxy(sourceRgb,exactColor,&sourceLab));
        dab=v2::labAbDelta(baseLab,sourceLab);
    }
    if(checkpointDir) parity::emit(*checkpointDir,"03a_dab_base_raw",dab);
    v2::gaussianBlurAbInPlace(dab,0.85);
    if(checkpointDir) parity::emit(*checkpointDir,"03b_dab_sigma085",dab);
    std::vector<cv::Mat> dc;
    std::vector<cv::Mat> och;cv::split(sourceLab,och);const cv::Mat& L=och[0];
    if(originalSkinCacheOut)originalSkinCacheOut->release();
    cv::Mat severe=v65SevereCastRebuild(sourceRgb,sourceLab,dab,exactColor,sourceIsU8Grid,checkpointDir,originalSkinCacheOut);
    const bool severeEarly=!severe.empty();
    bool purpleSafe=false;
    if(severeEarly){
        // Python: severe rebuild starts immediately after the first sigma=0.85 base-field blur.
        // The normal sigma=0.72 pass is NOT part of the severe input. V55 lock is applied only after rebuild.
        dab=severe;
        const int radius=std::clamp(static_cast<int>(std::nearbyint(0.0045*std::max(sourceLab.rows,sourceLab.cols))),10,24);
        dab=guidedPair(L,dab,radius,18.0f,backend);
        if(((backend==Backend::GPUOpenCL)||(backend==Backend::Auto&&hardware::shouldUseOpenClForGuided(L.total()))) && cv::ocl::useOpenCL() && L.total()>=1000000)openclUsed=true;
        cv::split(dab,dc);cv::GaussianBlur(dc[0],dc[0],cv::Size(),1.10,1.10,cv::BORDER_DEFAULT);cv::GaussianBlur(dc[1],dc[1],cv::Size(),1.10,1.10,cv::BORDER_DEFAULT);cv::merge(dc,dab);
        if(checkpointDir) parity::emit(*checkpointDir,"03s18_v55_field_lock",dab);
    }else{
        // Python normal branch performs the second sigma=0.72 blur only after severe rebuild rejects.
        cv::split(dab,dc);cv::GaussianBlur(dc[0],dc[0],cv::Size(),0.72,0.72,cv::BORDER_DEFAULT);cv::GaussianBlur(dc[1],dc[1],cv::Size(),0.72,0.72,cv::BORDER_DEFAULT);cv::merge(dc,dab);
        // Python V13 normal branch: full=np.clip(full,-10,+10) immediately after sigma=0.72.
        v2::clipAbDeltaInPlace(dab,-10.0f,10.0f);
        if(checkpointDir) parity::emit(*checkpointDir,"03n00_sigma072_clip10",dab);
        purpleSafe=applyV65NormalGuardStack(sourceLab,dab,exactColor,sceneRoutePre,checkpointDir);
        if(!purpleSafe){
            // Python V13: V55 normal global-cast lock happens after every normal guard and BEFORE final clip12.
            if(exactColor.branch=="global_cast"){
                const int radius=std::clamp(static_cast<int>(std::nearbyint(0.0045*std::max(sourceLab.rows,sourceLab.cols))),10,24);
                dab=guidedPair(L,dab,radius,18.0f,backend);
                if(((backend==Backend::GPUOpenCL)||(backend==Backend::Auto&&hardware::shouldUseOpenClForGuided(L.total()))) && cv::ocl::useOpenCL() && L.total()>=1000000)openclUsed=true;
                cv::split(dab,dc);cv::GaussianBlur(dc[0],dc[0],cv::Size(),1.10,1.10,cv::BORDER_DEFAULT);cv::GaussianBlur(dc[1],dc[1],cv::Size(),1.10,1.10,cv::BORDER_DEFAULT);cv::merge(dc,dab);
            }
        }
        if(checkpointDir) parity::emit(*checkpointDir,"03n14_v55_field_lock",dab);
        v2::clipAbDeltaInPlace(dab,-12.0f,12.0f);
        if(checkpointDir) parity::emit(*checkpointDir,"03n15_final_clip12",dab);
    }
    if(checkpointDir) parity::emit(*checkpointDir,"03c_dab_v54_complete",dab);
    // Python mainline _prelimit_shared_color_field runs AFTER the complete V54 field (including
    // severe/normal guard ownership) and BEFORE day-sky envelope / composition. It only scales the
    // existing a/b vector magnitude, never rotates it; all masks are rebuilt at full resolution here.
    prelimitSharedColorField(sourceLab,dab,exactColor);
    if(checkpointDir) parity::emit(*checkpointDir,"03d_dab_prelimit",dab);
    correctionMagnitudePercentiles(dab,exactColor.wb_applied_mag_p80,exactColor.wb_applied_mag_p95);
    exactColor.global_cast_lowfreq_field_lock=severeEarly || (exactColor.branch=="global_cast" && !purpleSafe);
    cv::Mat out=sourceLab.clone();
    // Golden-first V2 array layer. Python severe-cast returns before the normal np.clip(full,-12,12),
    // so severe fields must compose UNCLAMPED. Normal paths retain the explicit V65 clip contract.
    v2::composeLabAbDelta(out,dab,!severeEarly,-12.0f,12.0f);
    return out;
}

bool applySkinContinuityRgb(const cv::Mat& originalLab,cv::Mat& rgb,bool sceneActive) {
    // Python V13 _final_skin_continuity_finish: current RGB -> INTER_AREA proxy -> Lab.
    const cv::Mat loP=makeProxy(originalLab,640), rgbP=makeProxy(rgb,640), outP=rgbToLab(rgbP);
    const cv::Mat supportP=adaptiveSkinSupport(loP,outP,true);
    double sw=0.0,lw=0.0;uint64_t pc=0;
    for(int y=0;y<supportP.rows;++y){const float* s=supportP.ptr<float>(y);const cv::Vec3f* l0=loP.ptr<cv::Vec3f>(y);const cv::Vec3f* l1=outP.ptr<cv::Vec3f>(y);for(int x=0;x<supportP.cols;++x){sw+=s[x];pc+=s[x]>0.10f;lw+=s[x]*smoothstep(0.8f,7.5f,std::max(l1[x][0]-l0[x][0],0.0f));}}
    const float proxyCov=static_cast<float>(pc)/std::max<size_t>(1,supportP.total());
    if(proxyCov<0.0015f || lw/std::max(1e-8,sw)<0.015)return false;
    cv::Mat outLab=rgbToLab(rgb), support=adaptiveSkinSupport(originalLab,outLab,true);cv::GaussianBlur(support,support,cv::Size(),1.7,1.7,cv::BORDER_DEFAULT);
    uint64_t fc=0;for(int y=0;y<support.rows;++y){const float* s=support.ptr<float>(y);for(int x=0;x<support.cols;++x)fc+=s[x]>0.10f;}if(static_cast<float>(fc)/std::max<size_t>(1,support.total())<0.002f)return false;
    std::vector<cv::Mat> o,f;cv::split(originalLab,o);cv::split(outLab,f);
    cv::Mat lm,d,d2,tex,plane(outLab.size(),CV_32F),lift(outLab.size(),CV_32F);cv::GaussianBlur(f[0],lm,cv::Size(),1.8,1.8,cv::BORDER_DEFAULT);d=f[0]-lm;cv::multiply(d,d,d2);cv::GaussianBlur(d2,d2,cv::Size(),1.3,1.3,cv::BORDER_DEFAULT);d2+=1e-6f;cv::sqrt(d2,tex);
    bool anyNeed=false;int minx=outLab.cols,miny=outLab.rows,maxx=-1,maxy=-1;
    for(int y=0;y<outLab.rows;++y){const float* t=tex.ptr<float>(y);const float* l0=o[0].ptr<float>(y);const float* l1=f[0].ptr<float>(y);const float* s=support.ptr<float>(y);float* p=plane.ptr<float>(y);float* l=lift.ptr<float>(y);for(int x=0;x<outLab.cols;++x){p[x]=1.0f-smoothstep(0.9f,4.6f,t[x]);l[x]=smoothstep(0.8f,7.5f,std::max(l1[x]-l0[x],0.0f));if(s[x]>1e-7f&&l[x]>0.0f){anyNeed=true;minx=std::min(minx,x);maxx=std::max(maxx,x);miny=std::min(miny,y);maxy=std::max(maxy,y);}}}
    cv::Mat da(outLab.size(),CV_32F,cv::Scalar(0)),db(outLab.size(),CV_32F,cv::Scalar(0)),diff(outLab.size(),CV_32F,cv::Scalar(0)),ablur,bblur;bool full=false;
    if(anyNeed){
        const int ty0=std::max(0,miny-6),ty1=std::min(outLab.rows,maxy+1+6),tx0=std::max(0,minx-6),tx1=std::min(outLab.cols,maxx+1+6);
        const int targetArea=(ty1-ty0)*(tx1-tx0);
        if(!sceneActive && targetArea<static_cast<int>(0.78*outLab.total())){
            const int sy0=std::max(0,ty0-12),sy1=std::min(outLab.rows,ty1+12),sx0=std::max(0,tx0-12),sx1=std::min(outLab.cols,tx1+12);
            const cv::Rect srcR(sx0,sy0,sx1-sx0,sy1-sy0), tgtR(tx0,ty0,tx1-tx0,ty1-ty0);
            cv::Mat aa,bb;cv::bilateralFilter(f[1](srcR),aa,0,3.2,7.0,cv::BORDER_DEFAULT);cv::bilateralFilter(f[2](srcR),bb,0,3.2,7.0,cv::BORDER_DEFAULT);
            const cv::Rect inner(tx0-sx0,ty0-sy0,tx1-tx0,ty1-ty0);cv::Mat dat=aa(inner)-f[1](tgtR),dbt=bb(inner)-f[2](tgtR);dat.copyTo(da(tgtR));dbt.copyTo(db(tgtR));cv::magnitude(dat,dbt,diff(tgtR));
        }else{
            cv::bilateralFilter(f[1],ablur,0,3.2,7.0,cv::BORDER_DEFAULT);cv::bilateralFilter(f[2],bblur,0,3.2,7.0,cv::BORDER_DEFAULT);da=ablur-f[1];db=bblur-f[2];cv::magnitude(da,db,diff);full=true;
        }
    }
    cv::Mat risk(outLab.size(),CV_32F);for(int y=0;y<risk.rows;++y){const float* s=support.ptr<float>(y);const float* p=plane.ptr<float>(y);const float* l=lift.ptr<float>(y);const float* di=diff.ptr<float>(y);float* r=risk.ptr<float>(y);for(int x=0;x<risk.cols;++x)r[x]=clampf(s[x]*p[x]*l[x]*smoothstep(0.45f,2.1f,di[x]),0.0f,1.0f);}cv::GaussianBlur(risk,risk,cv::Size(),1.35,1.35,cv::BORDER_DEFAULT);
    for(int y=0;y<outLab.rows;++y){const float* r=risk.ptr<float>(y);const float* s=support.ptr<float>(y);const float* l=lift.ptr<float>(y);const float* a0=o[1].ptr<float>(y);const float* b0=o[2].ptr<float>(y);const float* L=f[0].ptr<float>(y);const float* dpA=da.ptr<float>(y);const float* dpB=db.ptr<float>(y);const float* abp=full?ablur.ptr<float>(y):nullptr;const float* bbp=full?bblur.ptr<float>(y):nullptr;float* a=f[1].ptr<float>(y);float* b=f[2].ptr<float>(y);for(int x=0;x<outLab.cols;++x){
        float a2=full ? a[x]*(1.0f-0.74f*r[x])+abp[x]*(0.74f*r[x]) : a[x]+0.74f*r[x]*dpA[x];
        float b2=full ? b[x]*(1.0f-0.74f*r[x])+bbp[x]*(0.74f*r[x]) : b[x]+0.74f*r[x]*dpB[x];
        const float warm=s[x]*(0.35f+0.65f*l[x]);a2+=0.35f*warm*smoothstep(0.2f,5.5f,std::max(a0[x]-a2,0.0f));b2+=0.10f*warm*smoothstep(0.2f,4.0f,std::max(b0[x]-b2,0.0f));
        const float C=std::hypot(a2,b2)+1e-6f;const float Ccap=C*(1.0f-0.06f*s[x]*smoothstep(56.0f,80.0f,L[x]));const float sc=std::min(1.0f,Ccap/C);a[x]=a2*sc;b[x]=b2*sc;
    }}
    cv::merge(f,outLab);rgb=labToRgb(outLab);return true;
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


// Legacy pre-V13 monolithic skin owner removed in 0.1.42. Product skin ownership lives in restore_skin_v13.cpp.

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
    const bool use_gpu = ((backend == Backend::GPUOpenCL)||(backend==Backend::Auto&&hardware::shouldUseOpenClForChroma(y8.total()))) && cv::ocl::useOpenCL() && y8.total() >= 500000;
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

bool configureBackend(Backend requested,std::string&used,std::string&device,std::string&error){configureHybridCpuPolicyOnce();error.clear();bool have=cv::ocl::haveOpenCL();if(requested==Backend::CPU){cv::ocl::setUseOpenCL(false);used="cpu";device="CPU";return true;}if(requested==Backend::GPUOpenCL&&!have){error="GPU backend requested but OpenCL runtime was not found.";return false;}if(requested==Backend::Auto){const auto& profile=hardware::initializePerformancePolicy();have=profile.opencl_available;const bool anyOcl=profile.auto_guided_opencl||profile.auto_chroma_opencl;cv::ocl::setUseOpenCL(anyOcl&&have);if(cv::ocl::useOpenCL())configureOpenClBufferPool();used=hardware::adaptiveBackendLabel();device=hardware::adaptiveDeviceLabel();return true;}if(have){cv::ocl::setUseOpenCL(true);if(cv::ocl::useOpenCL()){configureOpenClBufferPool();used="gpu-opencl";try{device=cv::ocl::Device::getDefault().name();}catch(...){device="OpenCL Device";}return true;}}cv::ocl::setUseOpenCL(false);used="cpu";device="CPU";return requested!=Backend::GPUOpenCL;}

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

void updateWorkloadShadow(const Options& options, ProcessStats& stats) {
    if (!options.enable_workload_shadow) return;
    const auto& c = stats.color;
    const bool severe = c.severe_cast_score >= 0.50f ||
                        c.route_ambiguity >= 0.48f ||
                        c.split_structure_factor >= 1.35f;
    const bool coherentGlobal = c.branch == "global_cast" &&
                                c.global_cast_conf >= 0.64f &&
                                c.field_R >= 0.65f &&
                                c.route_ambiguity <= 0.34f &&
                                c.split_structure_factor <= 1.20f &&
                                c.severe_cast_score < 0.50f;
    const bool nearClean = c.global_cast_conf <= 0.35f &&
                           c.field_mag <= 1.8f &&
                           c.wb_applied_mag_p95 <= 1.5f &&
                           c.severe_cast_score <= 0.25f &&
                           c.route_ambiguity <= 0.30f;

    stats.workload_shadow_ran = true;
    stats.workload_shadow_predicted_skips = "none";
    if (options.workload_local_risk || severe) {
        stats.workload_shadow_plan = "LOCAL_SEVERE";
        stats.workload_shadow_confidence = options.workload_local_risk && severe ? 0.95f : 0.88f;
    } else if (stats.exact_skin_active) {
        if (coherentGlobal) {
            stats.workload_shadow_plan = "GLOBAL_SKIN";
            stats.workload_shadow_confidence = 0.82f;
            stats.workload_shadow_predicted_skips = "scene|chroma";
        } else {
            stats.workload_shadow_plan = "UNCERTAIN";
            stats.workload_shadow_confidence = 0.40f;
        }
    } else if (nearClean) {
        stats.workload_shadow_plan = "PASSTHROUGH";
        stats.workload_shadow_confidence = 0.76f;
        stats.workload_shadow_predicted_skips = "compose|wb|scene|skin|chroma";
    } else if (coherentGlobal) {
        stats.workload_shadow_plan = "GLOBAL_ONLY";
        stats.workload_shadow_confidence = 0.80f;
        stats.workload_shadow_predicted_skips = "scene|skin|chroma";
    } else {
        stats.workload_shadow_plan = "UNCERTAIN";
        stats.workload_shadow_confidence = 0.38f;
    }
    stats.workload_scheduler_applied = options.enable_large_mp_scheduler &&
                                       stats.megapixels > 8.0 &&
                                       stats.workload_shadow_plan == "GLOBAL_ONLY" &&
                                       stats.workload_shadow_confidence >= 0.80f;
    stats.workload_scheduler_skips = stats.workload_scheduler_applied ? "scene|skin" : "none";
}

static cv::Mat processImageImpl(const cv::Mat& bgr, const Options& options, ProcessStats& stats, std::string& error, bool forceV65Baseline, cv::Mat* baselineRgbOut) {
    error.clear();
    const auto t0 = Clock::now();
    try {
        stats.megapixels = static_cast<double>(bgr.rows) * bgr.cols / 1e6;
        stats.workload_device_class = options.workload_device_class;
        stats.workload_effective_detail_score = options.workload_effective_detail_score;
        stats.workload_halfscale_loss_peak = options.workload_halfscale_loss_peak;
        stats.workload_detail_density_peak = options.workload_detail_density_peak;
        stats.workload_low_effective_detail = options.workload_low_effective_detail;
        std::string backend_used, device_name, backend_error;
        if (!configureBackend(options.backend, backend_used, device_name, backend_error))
            throw std::runtime_error(backend_error);
        stats.backend_used = backend_used;
        stats.device_name = device_name;
        const Backend actual = options.backend == Backend::Auto ? Backend::Auto : (backend_used == "gpu-opencl" ? Backend::GPUOpenCL : Backend::CPU);
    const bool repairPlanControlAllowed = options.enable_repair_plan_control &&
                                          !forceV65Baseline && !options.stop_after_tone && !options.stop_after_dab &&
                                          options.checkpoint_dir.empty();
    if (repairPlanControlAllowed && options.repair_plan_control_route == "NO_OP") {
        if (options.stage_callback) options.stage_callback("repair_plan_no_op");
        stats.mode = "repair_plan_no_op";
        stats.color_branch = "repair_plan_no_op";
        stats.skin_active = false;
        stats.skin_mode = "repair_plan_no_op_skip";
        stats.chroma_nr_active = false;
        stats.chroma_nr_strength = 0.0f;
        stats.chroma_y_plane_preserved = true;
        if (options.stage_callback) options.stage_callback("done");
        stats.total_ms = std::chrono::duration<double,std::milli>(Clock::now()-t0).count();
        return bgr.clone();
    }

        if (options.stage_callback) options.stage_callback("source_convert");
        const cv::Mat sourceRgb = bgrToRgbFloat(bgr);
        const cv::Mat sourceLab = rgbToLab(sourceRgb);
        const bool input8bit = bgr.depth()==CV_8U;
        parity::emit(options.checkpoint_dir,"00_source_rgb",sourceRgb);
        parity::emit(options.checkpoint_dir,"00_source_lab",sourceLab);

        if (options.stage_callback) options.stage_callback("analysis");
        auto ta = Clock::now();
        // Python effective Quality10 path:
        //   source_ctx.proxy_rgb(640) -> _v54_color_ab_delta(proxy_ctx)
        //   -> _budget5_proxy_ab_lut(96 bins) -> apply those scalar L*-conditioned curves
        //      to ORIGINAL-resolution Lab using each original pixel's own ORIGINAL L*.
        // This is intentionally NOT a resized spatial proxy field.
        const cv::Mat proxyRgb = v13proxy::makeSourceProxyV13(sourceRgb,input8bit,kProxyDim);
        const cv::Mat proxyLab = rgbToLab(proxyRgb);
        const DaySkyContext daySky = analyzeDaytimeBlueSky(proxyLab);
        stats.color = analyzeColorV54(proxyRgb);
        stats.color_branch = stats.color.branch;
        bool exactSkin = (!forceV65Baseline) && quality10ExactSkinGate(sourceRgb,input8bit);
        bool v65Baseline = forceV65Baseline || exactSkin;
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
        correctionMagnitudePercentiles(proxyDab,stats.color.wb_applied_mag_p80,stats.color.wb_applied_mag_p95);
        const AbLuts abLuts = buildAbLuts(proxyLab, proxyDab);
        // Python V69/V71 late ExactSkin preflight happens on the completed <=640 Q10 proxy state,
        // before the full-resolution Q10 tone decision.  It is a scalar route only: no proxy field
        // is ever resized into render space. V154 high-quality large inputs bypass the recursive V65
        // fallback; yellow-only <=8MP candidates are re-confirmed with full-resolution scalar V54.
        if(!forceV65Baseline&&!exactSkin){
            cv::Mat proxyAfter=proxyLab.clone();applyAbLuts(proxyAfter,abLuts);
            std::vector<cv::Mat> psrc,pcur;cv::split(proxyLab,psrc);cv::split(proxyAfter,pcur);
            std::vector<float> proxyToneLut=buildToneLut(psrc[0]);
            for(int y=0;y<pcur[0].rows;++y){const float*sp=psrc[0].ptr<float>(y);float*dp=pcur[0].ptr<float>(y);for(int x=0;x<pcur[0].cols;++x)dp[x]=lutInterp(proxyToneLut,sp[x]);}
            cv::merge(pcur,proxyAfter);const DensityMeta pd=analyzeDensity(proxyLab,proxyAfter,stats.color);applyQuality10Density(proxyAfter,pd);
            const Quality10ExactSkinLateDecision late=quality10LateExactSkinPreflight(sourceRgb,proxyRgb,proxyLab,proxyAfter,stats.color,quality10ProxyWbP80(proxyDab));
            const bool repairPlanWbOnlyRejectsLateLumaExactSkin =
                repairPlanControlAllowed &&
                options.repair_plan_control_route == "WB_ONLY" &&
                late.luma && !late.yellow;
            if(late.active && !repairPlanWbOnlyRejectsLateLumaExactSkin){exactSkin=true;v65Baseline=true;}
        }

        // High nominal MP is not equivalent to high information density. Only a KNOWN phone with
        // strong full-resolution evidence of already-binned/upsampled/denoised detail may take this
        // route. Known cameras are categorically excluded; unknown metadata remains report-only.
        const bool workloadSevere = stats.color.severe_cast_score >= 0.50f ||
                                    stats.color.route_ambiguity >= 0.48f ||
                                    stats.color.split_structure_factor >= 1.35f;
        const bool workloadRouteSafe = stats.color.route_ambiguity <= 0.34f &&
                                       stats.color.split_structure_factor <= 1.20f &&
                                       stats.color.severe_cast_score < 0.50f;
        const bool repairPlanInternalWbSafe = !exactSkin &&
                                        stats.color.route_ambiguity <= 0.34f &&
                                        stats.color.split_structure_factor <= 1.20f;
    const bool repairPlanWbOnly = repairPlanControlAllowed &&
                                options.repair_plan_control_route == "WB_ONLY" &&
                                repairPlanInternalWbSafe;
    const bool repairPlanWbTone = repairPlanControlAllowed &&
                          options.repair_plan_control_route == "WB_TONE" &&
                          repairPlanInternalWbSafe;
    const bool repairPlanWbSkin = repairPlanControlAllowed &&
                          options.repair_plan_control_route == "WB_SKIN" &&
                          repairPlanInternalWbSafe && options.enable_skin_v5;
    const bool repairPlanWbToneSkin = repairPlanControlAllowed &&
                          options.repair_plan_control_route == "WB_TONE_SKIN" &&
                          repairPlanInternalWbSafe && options.enable_skin_v5;
    const bool repairPlanMixedLight = repairPlanControlAllowed &&
                          options.repair_plan_control_route == "MIXED_LIGHT";
    const bool lowDetailPhoneWbOnly = !repairPlanWbOnly && !repairPlanWbTone && !repairPlanWbSkin && !repairPlanWbToneSkin && !repairPlanMixedLight && options.enable_large_mp_scheduler &&
                                          stats.megapixels > 16.0 &&
                                          options.workload_device_class == "phone" &&
                                          options.workload_low_effective_detail &&
                                          !options.workload_scheduler_local_risk && !exactSkin &&
                                          !workloadSevere && workloadRouteSafe;
        if (repairPlanWbOnly || repairPlanWbSkin || lowDetailPhoneWbOnly) {
            stats.analysis_ms = std::chrono::duration<double, std::milli>(Clock::now() - ta).count();
            if (lowDetailPhoneWbOnly) {
                stats.workload_shadow_ran = options.enable_workload_shadow;
                stats.workload_shadow_plan = "LOW_DETAIL_WB";
                stats.workload_shadow_confidence = std::clamp(0.94f - 0.25f * options.workload_effective_detail_score, 0.82f, 0.94f);
                stats.workload_shadow_predicted_skips = "tone|density|scene|skin|gamut|chroma";
                stats.workload_scheduler_applied = true;
                stats.workload_scheduler_skips = "tone|density|scene|skin|gamut|chroma";
            }

            if (options.stage_callback) options.stage_callback("low_detail_wb_compose");
            const auto tcLow = Clock::now();
            cv::Mat wbBaseLab = sourceLab.clone();
            applyAbLuts(wbBaseLab, abLuts);
            parity::emit(options.checkpoint_dir,"03_dab",labAbDelta(sourceLab,wbBaseLab));
            emitRouteCheckpoint(options.checkpoint_dir,stats.color,false,false);
            stats.compose_ms = std::chrono::duration<double, std::milli>(Clock::now() - tcLow).count();

            if (options.stage_callback) options.stage_callback("wb");
            const auto twLow = Clock::now();
            const cv::Mat wbBaseRgb = labToRgb(wbBaseLab);
            const cv::Mat wbBaseReentryLab = rgbToLab(wbBaseRgb);
            std::string wbMode;
            cv::Mat resultRgb = applyExternalWb(sourceRgb, sourceLab, wbBaseRgb, wbBaseReentryLab,
                                                proxyRgb, stats.color, actual, wbMode, options.stage_callback);
            stats.wb_ms = std::chrono::duration<double, std::milli>(Clock::now() - twLow).count();
            if (repairPlanWbSkin) {
                if (options.stage_callback) options.stage_callback("skin_v13");
                const auto tskin = Clock::now();
                const SkinV13Meta sm = applySkinV13Rgb(sourceLab, wbBaseReentryLab, resultRgb, stats.color,
                                                       options.cascade_root, options.checkpoint_dir, true);
                stats.skin_ms = std::chrono::duration<double, std::milli>(Clock::now() - tskin).count();
                stats.skin_active = sm.active || sm.residual_active;
                stats.skin_residual_active = sm.residual_active;
                stats.skin_mode = sm.mode;
                stats.skin_coverage = sm.coverage;
                stats.skin_max_dab = sm.max_dab;
                stats.skin_anchors = sm.anchors;
                stats.mode = wbMode.empty() ? "repair_plan_wb_skin" : wbMode + "+skin_v13+repair_plan_wb_skin";
                stats.chroma_nr_active = false;
                stats.chroma_nr_strength = 0.0f;
                stats.chroma_y_plane_preserved = true;
                if (options.stage_callback) options.stage_callback("done");
                stats.total_ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
                return rgbFloatToBgr8(resultRgb);
            }
            const char* wbOnlyTag = repairPlanWbOnly ? "repair_plan_wb_only" : "low_detail_wb_only";
            stats.mode = wbMode.empty() ? wbOnlyTag : wbMode + "+" + wbOnlyTag;
            stats.skin_active = false;
            stats.skin_mode = repairPlanWbOnly ? "repair_plan_wb_only_skip" : "scheduler_low_detail_skip";
            stats.chroma_nr_active = false;
            stats.chroma_nr_strength = 0.0f;
            stats.chroma_y_plane_preserved = true;
            parity::emit(options.checkpoint_dir,"10_post_wb_rgb",resultRgb);
            if (options.stage_callback) options.stage_callback("done");
            stats.total_ms = std::chrono::duration<double,std::milli>(Clock::now()-t0).count();
            return rgbFloatToBgr8(resultRgb);
        }
        // Python regular V65 decides Scene from the already-shared RGB proxy before V54/Tone.
        // Proxy is judgment only; every spatial output field below is rebuilt at full resolution.
        SceneAnalysis v65SceneProbePre;
        SceneMeta v65SceneRoutePre;
        SceneFullresFields v65SceneFields;
        if(v65Baseline && options.enable_scene){
            v65SceneProbePre=analyzeSceneTopColourRange(proxyRgb);
            v65SceneRoutePre=routeScene(proxyRgb,v65SceneProbePre);
            if(v65SceneRoutePre.active)v65SceneFields=buildSceneFullresFields(sourceRgb,v65SceneProbePre,v65SceneRoutePre);
        }
        std::vector<cv::Mat> baseCh;
        cv::split(sourceLab, baseCh);
        cv::Mat sourceL = baseCh[0];
        std::vector<float> toneLut = buildToneLut(sourceL);
        // Python V13 curve-level Skin Highlight Continuity Guard reshapes the SAME global tone LUT.
        // It is diagnostic/proxy-driven only; no spatial skin mask is applied to output pixels here.
        const ToneSkinHighlightMeta skinHighlightTone = toneSkinHighlightGuard(toneLut,sourceLab,sourceL);
        const ToneBandingMeta toneBanding = toneBandingGuard(toneLut,sourceL,input8bit);
        stats.analysis_ms = std::chrono::duration<double, std::milli>(Clock::now() - ta).count();
        if (options.stage_callback) options.stage_callback("tone");
        auto tt = Clock::now();
        bool ocl = false;
        cv::Mat mappedL = applyTone(sourceL, toneLut, actual, ocl);
        parity::emit(options.checkpoint_dir,"02_tone_L_raw",mappedL);
        if(v65Baseline){
            mappedL=applyLowkeyShadowBaseLift(sourceL,mappedL,toneLut,v65SceneRoutePre);
            applySceneGlobalToneOwnership(sourceL,mappedL,v65SceneRoutePre,v65SceneFields);
        }
        // Python V13 regular V65 injects 8-bit tone dither only at the FINAL Lab checkpoint,
        // after Scene/continuity/final a-b field lock. Ordinary Quality10 does not bake it.
        stats.opencl_used = ocl;
        stats.tone_ms = std::chrono::duration<double, std::milli>(Clock::now() - tt).count();
        parity::emit(options.checkpoint_dir,"02_tone_L_owned",mappedL);
        if(!options.checkpoint_dir.empty()){
            cv::Mat toneLutMat(1,static_cast<int>(toneLut.size()),CV_32F,toneLut.data());
            parity::emit(options.checkpoint_dir,"02_tone_lut",toneLutMat);
        }
        if(options.stop_after_tone){
            cv::Mat toneLab=sourceLab.clone();
            std::vector<cv::Mat> tch;cv::split(toneLab,tch);mappedL.copyTo(tch[0]);cv::merge(tch,toneLab);
            stats.mode="parity_stop_after_tone";
            stats.total_ms=std::chrono::duration<double,std::milli>(Clock::now()-t0).count();
            return rgbFloatToBgr8(labToRgb(toneLab));
        }
        if (repairPlanWbTone || repairPlanWbToneSkin) {
            if (options.stage_callback) options.stage_callback("repair_plan_wb_tone_compose");
            const auto tcTone = Clock::now();
            cv::Mat wbToneBaseLab(sourceLab.size(), CV_32FC3);
            parallelRows(sourceLab.rows,[&](int y){
                const cv::Vec3f* src = sourceLab.ptr<cv::Vec3f>(y);
                const float* toneL = mappedL.ptr<float>(y);
                cv::Vec3f* dst = wbToneBaseLab.ptr<cv::Vec3f>(y);
                for(int x=0;x<sourceLab.cols;++x){
                    const float originalL = src[x][0];
                    dst[x][0] = toneL[x];
                    dst[x][1] = src[x][1] + lut96(abLuts.da, originalL);
                    dst[x][2] = src[x][2] + lut96(abLuts.db, originalL);
                }
            });
            stats.compose_ms = std::chrono::duration<double,std::milli>(Clock::now()-tcTone).count();

            if (options.stage_callback) options.stage_callback("wb");
            const auto twTone = Clock::now();
            const cv::Mat wbToneBaseRgb = labToRgb(wbToneBaseLab);
            const cv::Mat wbToneBaseReentryLab = rgbToLab(wbToneBaseRgb);
            std::string wbMode;
            cv::Mat resultRgb = applyExternalWb(sourceRgb,sourceLab,wbToneBaseRgb,wbToneBaseReentryLab,
                                                proxyRgb,stats.color,actual,wbMode,options.stage_callback);
            stats.wb_ms = std::chrono::duration<double,std::milli>(Clock::now()-twTone).count();
            if (repairPlanWbToneSkin) {
                if (options.stage_callback) options.stage_callback("skin_v13");
                const auto tskin = Clock::now();
                const SkinV13Meta sm = applySkinV13Rgb(sourceLab, wbToneBaseReentryLab, resultRgb, stats.color,
                                                       options.cascade_root, options.checkpoint_dir, true);
                stats.skin_ms = std::chrono::duration<double, std::milli>(Clock::now() - tskin).count();
                stats.skin_active = sm.active || sm.residual_active;
                stats.skin_residual_active = sm.residual_active;
                stats.skin_mode = sm.mode;
                stats.skin_coverage = sm.coverage;
                stats.skin_max_dab = sm.max_dab;
                stats.skin_anchors = sm.anchors;
                stats.mode = wbMode.empty() ? "repair_plan_wb_tone_skin" : wbMode + "+skin_v13+repair_plan_wb_tone_skin";
                stats.chroma_nr_active = false;
                stats.chroma_nr_strength = 0.0f;
                stats.chroma_y_plane_preserved = true;
                if (options.stage_callback) options.stage_callback("done");
                stats.total_ms = std::chrono::duration<double,std::milli>(Clock::now()-t0).count();
                return rgbFloatToBgr8(resultRgb);
            }
            stats.mode = wbMode.empty() ? "repair_plan_wb_tone" : wbMode + "+repair_plan_wb_tone";
            stats.skin_active = false;
            stats.skin_mode = "repair_plan_wb_tone_skip";
            stats.chroma_nr_active = false;
            stats.chroma_nr_strength = 0.0f;
            stats.chroma_y_plane_preserved = true;
            if (options.stage_callback) options.stage_callback("done");
            stats.total_ms = std::chrono::duration<double,std::milli>(Clock::now()-t0).count();
            return rgbFloatToBgr8(resultRgb);
        }


        if (options.stage_callback) options.stage_callback("compose");
        auto tc = Clock::now();
        cv::Mat baselineLab;
        cv::Mat originalSkinCacheV65;
        if(v65Baseline){
            ColorAnalysis exactColor;
            baselineLab=buildExactSkinColorLab(sourceRgb,sourceLab,proxyRgb,actual,stats.opencl_used,exactColor,input8bit,&v65SceneRoutePre,options.checkpoint_dir.empty()?nullptr:&options.checkpoint_dir,&originalSkinCacheV65);
            exactColor.quality10_exact_skin_fallback=exactSkin;
            stats.exact_skin_active=exactSkin;
            stats.color=exactColor;stats.color_branch=exactColor.branch;
        }else{
            baselineLab=sourceLab.clone();
            // Python _v197_quality10_ab_luts uses ORIGINAL L* to evaluate the 96-bin curves.
            applyAbLuts(baselineLab,abLuts);
        }
        std::vector<cv::Mat> channels;cv::split(baselineLab,channels);mappedL.copyTo(channels[0]);cv::merge(channels,baselineLab);
        // Python V65 day-blue owner is part of the retained V65 baseline only. It scales the
        // already-computed full-resolution WB a/b delta as a function of ORIGINAL L*, never L*.
        if(v65Baseline){
            if(options.stage_callback) options.stage_callback("day_blue_wb_envelope_v65");
            (void)applyDaySkyWbLumaEnvelope(sourceLab,baselineLab,stats.color,daySky);
            // Python publishes wb_applied_mag P80/P95 from the completed V65 colour correction
            // after the day-sky envelope and before later safety/local owners; artifact routing uses it.
            labAbDeltaMagnitudePercentiles(sourceLab,baselineLab,stats.color.wb_applied_mag_p80,stats.color.wb_applied_mag_p95);
        }
        parity::emit(options.checkpoint_dir,"03_dab",labAbDelta(sourceLab,baselineLab));
        emitRouteCheckpoint(options.checkpoint_dir,stats.color,v65Baseline,exactSkin);
        stats.compose_ms = std::chrono::duration<double, std::milli>(Clock::now() - tc).count();
        // Same semantic point as the legacy external preflight: late ExactSkin is final and the
        // completed colour analysis is authoritative, but no post-dAB owner has run yet.
        updateWorkloadShadow(options, stats);
        if(options.stop_after_dab){
            stats.mode="parity_stop_after_dab";
            stats.total_ms=std::chrono::duration<double,std::milli>(Clock::now()-t0).count();
            return rgbFloatToBgr8(labToRgb(baselineLab));
        }

        if (options.stage_callback) options.stage_callback(v65Baseline?"v65_pre_scene_owners":"quality10_density");
        auto td = Clock::now();
        // Python has two different pipelines here. Ordinary Quality10 uses only its V207 density
        // commit and does NOT run regular V65 V192/safety owners. ExactSkin re-enters regular V65:
        // endpoint density -> normal skin safety -> lifted/material density -> cached-original V192.
        if(v65Baseline){
            (void)applyPostcomposeEndpointColor(sourceLab,baselineLab,stats.color);
            (void)applyNormalSkinMaterialSafety(sourceLab,baselineLab,stats.color);
            (void)applyLiftedSkinDensityRestore(sourceLab,baselineLab,stats.color);
            (void)applyNormalGlobalMaterialDensityRestore(baselineLab,stats.color,v65SceneRoutePre.active);
            // Python V13 _arch_lcache_lock_lab(..., stage_name='global_color_compose') is a
            // hard ownership boundary immediately before V192. Reassert the exact cached float32 L*.
            { std::vector<cv::Mat> compCh;cv::split(baselineLab,compCh);mappedL.copyTo(compCh[0]);cv::merge(compCh,baselineLab); }
            parity::emit(options.checkpoint_dir,"04_compose_lab",baselineLab);
        }else{
            const DensityMeta q10Density=analyzeDensity(sourceLab,baselineLab,stats.color);
            applyQuality10Density(baselineLab,q10Density);
        }
        // V192 and the RGB-authoritative checkpoint chain belong to retained V65 only.
        cv::Mat routeSkinProtectV65;
        if(v65Baseline){
            // Python V13 V192 may ONLY reuse _RESTORE_TLS.original_skin_mask populated by
            // severe _skin_reference_mask_and_lab. buildExactSkinColorLab carries that exact
            // cached matrix forward; normal_v17 has no cache and V192 remains a strict no-op.
            if(!originalSkinCacheV65.empty())
                (void)applyV192CachedOriginalSkin(sourceLab,baselineLab,stats.color,originalSkinCacheV65);
            parity::emit(options.checkpoint_dir,"05_v192_lab",baselineLab);
            // Scene owns a separate protection field (_scene_route_skin_protect). Never reuse the
            // V192 original-skin cache for Scene dark-chroma / endpoint finishers.
            if(v65SceneRoutePre.active)routeSkinProtectV65=sceneRouteSkinProtect(sourceLab,baselineLab);
        }
        if(v65Baseline) parity::emit(options.checkpoint_dir,"04_global_lab_checkpoint",baselineLab);
        stats.density_ms = std::chrono::duration<double, std::milli>(Clock::now() - td).count();

        SceneMeta sceneState=v65SceneRoutePre;
        if(v65Baseline){
            // Python V188/V189 product path blocks Safe-V6 and warm-blotch, but the original-guided
            // correction-field defect owner remains active. It runs after the complete V65 colour
            // compose/V192 checkpoint and before Scene, then cached L* is restored exactly.
            if (options.stage_callback) options.stage_callback("post_defect_artifact_probe_v65");
            cv::Mat mainRgb=labToRgb(baselineLab);
            const ArtifactRepairStats artifactProbe=probeArtifactRepair(sourceRgb,mainRgb,stats.color);
            if(artifactProbe.run_color){
                if(options.stage_callback) options.stage_callback("post_defect_artifact_repair_v65");
                mainRgb=repairColorArtifactsCorrectionField(sourceRgb,mainRgb,nullptr);
            }
            cv::Mat currentLcache=mappedL.clone();
            mainRgb=lockRgbToCachedL(mainRgb,currentLcache);
            if (options.stage_callback) options.stage_callback("post_defect_lcache_lock_v65");
            parity::emit(options.checkpoint_dir,"05_canonical_rgb",mainRgb);
            parity::emit(options.checkpoint_dir,"05_canonical_L",currentLcache);
            { cv::Mat canonicalLab=rgbToLab(mainRgb);std::vector<cv::Mat> cc;cv::split(canonicalLab,cc);currentLcache.copyTo(cc[0]);cv::merge(cc,canonicalLab);parity::emit(options.checkpoint_dir,"05_canonical_lab",canonicalLab); }
            cv::Mat nightSkyLockedRgb,nightSkyLockAlpha;
            emitSceneRouteCheckpoint(options.checkpoint_dir,v65SceneProbePre,v65SceneRoutePre);
            // Python enters the Scene RGB chain only when the proxy route is active. Inactive
            // mainline is a strict no-op; even one RGB->Lab->RGB round-trip changes pixels.
            if (options.enable_scene && v65SceneRoutePre.active && v65SceneFields.active) {
                if (options.stage_callback) options.stage_callback("scene_rgb_chain");
                auto ts=Clock::now();
                try {
                    cv::Mat sceneLab=rgbToLab(mainRgb),sceneOwnerAlpha;
                    sceneState=applySceneOwner(sceneLab,sourceLab,sourceRgb,&sceneOwnerAlpha,&v65SceneProbePre,&v65SceneRoutePre,&v65SceneFields,&routeSkinProtectV65);
                    mainRgb=labToRgb(sceneLab);
                    parity::emit(options.checkpoint_dir,"06a_scene_applied_rgb",mainRgb);
                    if(sceneState.active){
                        parity::emit(options.checkpoint_dir,"06_scene_owner_alpha",sceneOwnerAlpha);
                        cv::Mat adoptedSceneL;
                        mainRgb=adoptSceneLcacheRgb(mainRgb,currentLcache,sceneOwnerAlpha,sceneState,&adoptedSceneL);
                        // Python V13 returns the authoritative target_L directly. Never rebuild the
                        // cache from the RGB round-trip; that would accumulate Lab conversion error.
                        currentLcache=adoptedSceneL.empty()?currentLcache:adoptedSceneL;
                        parity::emit(options.checkpoint_dir,"06b_scene_lcache_rgb",mainRgb);
                        parity::emit(options.checkpoint_dir,"06b_scene_target_L",currentLcache);
                        mainRgb=sceneDarkChromaCheckpoint(sourceLab,mainRgb,sceneState,routeSkinProtectV65);
                        parity::emit(options.checkpoint_dir,"06c_scene_dark_chroma_rgb",mainRgb);
                        mainRgb=sceneDarkEndpointCheckpoint(mainRgb,sceneState,routeSkinProtectV65);
                        parity::emit(options.checkpoint_dir,"06d_scene_dark_endpoint_rgb",mainRgb);
                        // V13 REDUCE_INTERMEDIATE_RGB_ROUNDTRIPS=True: defer the next strict L-cache
                        // RGB commit until all generic local colour finishers are complete.
                        parity::emit(options.checkpoint_dir,"06_scene_rgb",mainRgb);
                        // Python still crosses the _final_scene_sky_skin_tune function boundary here;
                        // Blue-Hour/Night deliberately return no-op from inside that owner. Preserve the
                        // boundary without inventing a colour operation.
                        if(options.stage_callback) options.stage_callback("final_scene_sky_skin_tune_v65_noop");
                        // Freeze the accepted Night look here and restore it after generic finishers.
                        if(sceneState.stage=="night"){nightSkyLockedRgb=mainRgb.clone();nightSkyLockAlpha=sceneOwnerAlpha.clone();}
                        stats.mode="scene_restore";stats.scene_mode=sceneState.stage;stats.scene_coverage=sceneState.coverage;stats.scene_strength=sceneState.strength;
                    }
                } catch(const cv::Exception&){} catch(const std::bad_alloc&){}
                stats.scene_ms=std::chrono::duration<double,std::milli>(Clock::now()-ts).count();
            }
            if(sceneState.active==false) parity::emit(options.checkpoint_dir,"06_scene_rgb",mainRgb);

            const float ga=std::fmod(stats.color.global_angle+360.0f,360.0f);
            const bool legacyWarmNormal=stats.color.branch_name.rfind("normal_v17",0)==0 && stats.color.branch=="global_cast" && ga>=20.0f && ga<=105.0f && stats.color.global_cast_conf>=.85f;
            if(legacyWarmNormal){
                if(options.stage_callback) options.stage_callback("legacy_warm_normal_finish_v65");
                (void)applyFinalBlueMaterialProtect(sourceLab,mainRgb,stats.color);
                cv::Mat portraitDL;if(applyFinalPortraitContextBalance(sourceLab,mainRgb,portraitDL)){
                    CV_Assert(portraitDL.type()==CV_32F&&portraitDL.size()==currentLcache.size());
                    currentLcache+=portraitDL;cv::min(currentLcache,100.0,currentLcache);cv::max(currentLcache,0.0,currentLcache);
                }
            }
            if(options.stage_callback) options.stage_callback("low_sat_scene_density_v65");
            (void)applyFinalLowSatSceneDensityBoost(sourceLab,mainRgb,sceneState);
            if(options.stage_callback) options.stage_callback("skin_continuity_v65");
            (void)applySkinContinuityRgb(sourceLab,mainRgb,sceneState.active);
            if(options.stage_callback) options.stage_callback("day_blue_highlight_v65");
            (void)applyDayBlueHighlightChromaRolloff(sourceLab,mainRgb,daySky);
            if(!nightSkyLockedRgb.empty()&&!nightSkyLockAlpha.empty()){
                if(options.stage_callback) options.stage_callback("night_scene_downstream_relock_v65");
                CV_Assert(nightSkyLockAlpha.type()==CV_32F&&nightSkyLockAlpha.size()==mainRgb.size());
                for(int y=0;y<mainRgb.rows;++y){cv::Vec3f*o=mainRgb.ptr<cv::Vec3f>(y);const cv::Vec3f*n=nightSkyLockedRgb.ptr<cv::Vec3f>(y);const float*a=nightSkyLockAlpha.ptr<float>(y);for(int x=0;x<mainRgb.cols;++x){const float w=clampf(a[x],0,1);o[x]=o[x]*(1-w)+n[x]*w;}}
            }
            mainRgb=lockRgbToCachedL(mainRgb,currentLcache);
            parity::emit(options.checkpoint_dir,"07_local_finish_rgb",mainRgb);

            // Python master_lab_pre_export is captured immediately after final_output_luma
            // and BEFORE skin-highlight gamut, adaptive density, final A/B guided and dither.
            baselineLab=rgbToLab(mainRgb);
            { std::vector<cv::Mat> lc;cv::split(baselineLab,lc);currentLcache.copyTo(lc[0]);cv::merge(lc,baselineLab); }
            parity::emit(options.checkpoint_dir,"08_master_lab_pre_export",baselineLab);
            parity::emit(options.checkpoint_dir,"08a_final_lcache_lab",baselineLab);
            if(options.stage_callback) options.stage_callback("skin_highlight_gamut_v65");
            (void)applySkinHighlightGamutRolloff(sourceLab,baselineLab,skinHighlightTone);
            parity::emit(options.checkpoint_dir,"08b_skin_highlight_lab",baselineLab);
            if(options.stage_callback) options.stage_callback("adaptive_density_v65_final");
            const DensityMeta finalDensity=analyzeDensity(sourceLab,baselineLab,stats.color);
            applyDensity(sourceLab,baselineLab,finalDensity);
            parity::emit(options.checkpoint_dir,"08c_adaptive_density_lab",baselineLab);
            if(options.stage_callback) options.stage_callback("final_ab_guided_v65");
            std::vector<cv::Mat> srcCh,curCh;cv::split(sourceLab,srcCh);cv::split(baselineLab,curCh);
            cv::Mat delta2(sourceLab.size(),CV_32FC2);
            { std::vector<cv::Mat> dc(2);dc[0]=curCh[1]-srcCh[1];dc[1]=curCh[2]-srcCh[2];cv::merge(dc,delta2); }
            const int finalAbRadius=std::clamp(static_cast<int>(npcompat::roundEven(.0040*std::max(sourceLab.rows,sourceLab.cols))),6,14);
            const cv::Mat filtered=guidedPair(srcCh[0],delta2,finalAbRadius,12.0f,actual);
            std::vector<cv::Mat> fc;cv::split(filtered,fc);curCh[1]=srcCh[1]+fc[0];curCh[2]=srcCh[2]+fc[1];cv::merge(curCh,baselineLab);
            parity::emit(options.checkpoint_dir,"08d_final_ab_guided_lab",baselineLab);
            if(input8bit){
                std::vector<cv::Mat> dc;cv::split(baselineLab,dc);
                applyToneDither(sourceL,dc[0],toneBanding,true);
                cv::merge(dc,baselineLab);
                // Python _apply_night_sky_quantization_dither() is an explicit no-op in V13
                // ("never add synthetic sky noise"), so there is intentionally no second dither pass.
            }
            parity::emit(options.checkpoint_dir,"08e_dither_lab",baselineLab);
        }else if(options.enable_scene && !stats.workload_scheduler_applied){
            // Python Quality10 does NOT enter the RGB V65 scene chain. It recursively renders the
            // <=640 source through regular V65, learns only scalar L-conditioned scene deltas from
            // that teacher, then applies them once to the full-resolution Lab owner fields.
            if(options.stage_callback) options.stage_callback("quality10_recursive_v65_scene_teacher");
            auto ts=Clock::now();
            const SceneAnalysis q10Analysis=analyzeSceneTopColourRange(proxyRgb);
            SceneMeta q10Route=routeScene(proxyRgb,q10Analysis);
            if(q10Route.active){
                const cv::Mat teacherInputBgr=quantizeProxyRgbToBgr8Rint(proxyRgb);
                Options teacherOptions=options;teacherOptions.stage_callback={};teacherOptions.enable_scene=true;teacherOptions.enable_gamut_guard=true;teacherOptions.enable_chroma_only=false;teacherOptions.enable_skin_v5=false;
                ProcessStats teacherStats;std::string teacherError;cv::Mat teacherBaselineRgb;
                (void)processImageImpl(teacherInputBgr,teacherOptions,teacherStats,teacherError,true,&teacherBaselineRgb);
                if(teacherBaselineRgb.empty())throw std::runtime_error(std::string("V65 proxy scene teacher failed: ")+teacherError);
                const cv::Mat proxyCurrentLab=makeProxy(baselineLab,kProxyDim);
                const Quality10SceneTeacher teacher=buildQuality10SceneTeacher(proxyLab,proxyCurrentLab,teacherBaselineRgb,q10Analysis,q10Route);
                sceneState=applyQuality10SceneTeacher(baselineLab,sourceLab,q10Analysis,q10Route,teacher);
                if(sceneState.active){stats.mode="scene_restore_q10_teacher";stats.scene_mode=sceneState.stage;stats.scene_coverage=sceneState.coverage;stats.scene_strength=sceneState.strength;}
            }else sceneState=q10Route;
            stats.scene_ms=std::chrono::duration<double,std::milli>(Clock::now()-ts).count();
        }

        // Python split contract: ordinary Quality10 uses conditional V197; retained V65 ExactSkin
        // uses the regular full V194 fixed-L/fixed-hue export gamut owner.
        if (options.enable_gamut_guard) {
            auto tg=Clock::now();
            if(v65Baseline){
                if(options.stage_callback) options.stage_callback("baseline_gamut_v194_exactskin");
                gamutGuard(baselineLab);
            }else{
                if(options.stage_callback) options.stage_callback("baseline_gamut_v197");
                (void)quality10ConditionalGamut(baselineLab);
            }
            stats.gamut_ms += std::chrono::duration<double,std::milli>(Clock::now()-tg).count();
        }
        parity::emit(options.checkpoint_dir,"09_export_lab",baselineLab);
        if (options.stage_callback) options.stage_callback("baseline_lab_to_rgb");
        const cv::Mat baselineRgb=labToRgb(baselineLab);
        parity::emit(options.checkpoint_dir,"09_export_rgb",baselineRgb);
        parity::emit(options.checkpoint_dir,"09_core_rgb",baselineRgb);
        if (repairPlanMixedLight && sceneState.active) {
            stats.mode = stats.mode.empty() ? "repair_plan_mixed_light" : stats.mode + "+repair_plan_mixed_light";
            stats.skin_active = false;
            stats.skin_residual_active = false;
            stats.skin_mode = "repair_plan_mixed_light_skip";
            stats.skin_coverage = 0.0f;
            stats.skin_max_dab = 0.0f;
            stats.skin_anchors = 0;
            stats.chroma_nr_active = false;
            stats.chroma_nr_strength = 0.0f;
            stats.chroma_y_plane_preserved = true;
            if (options.stage_callback) options.stage_callback("done");
            stats.total_ms = std::chrono::duration<double,std::milli>(Clock::now()-t0).count();
            return rgbFloatToBgr8(baselineRgb);
        }
        // Python production runner materializes the exported float RGB baseline, then re-enters
        // Lab from that exact RGB before external WB and both post-WB skin owners. The pre-export
        // Lab master is NOT interchangeable because the Lab->RGB round-trip is observable.
        const cv::Mat baselineReentryLab=rgbToLab(baselineRgb);
        parity::emit(options.checkpoint_dir,"09r_baseline_reentry_lab",baselineReentryLab);
        if(baselineRgbOut){*baselineRgbOut=baselineRgb.clone();stats.total_ms=std::chrono::duration<double,std::milli>(Clock::now()-t0).count();return rgbFloatToBgr8(baselineRgb);}

        if (options.stage_callback) options.stage_callback("wb");
        auto tw = Clock::now();
        std::string wbMode;
        cv::Mat resultRgb = applyExternalWb(sourceRgb, sourceLab, baselineRgb, baselineReentryLab,
                                            proxyRgb, stats.color, actual, wbMode, options.stage_callback);
        parity::emit(options.checkpoint_dir,"10_post_wb_rgb",resultRgb);
        stats.wb_ms = std::chrono::duration<double, std::milli>(Clock::now() - tw).count();
        stats.mode = wbMode;

        // Python V13 current product path: WB -> bounded V93 relative residual -> Skin v4/v5
        // full-resolution tile owner. Old Safe-V6/warm-blotch runtime call sites remain retired.
        if (options.enable_skin_v5 && !stats.workload_scheduler_applied) {
            if (options.stage_callback) options.stage_callback("skin_v13");
            const auto tskin = Clock::now();
            const SkinV13Meta sm = applySkinV13Rgb(sourceLab, baselineReentryLab, resultRgb, stats.color, options.cascade_root, options.checkpoint_dir);
            stats.skin_active = sm.active || sm.residual_active;
            stats.skin_residual_active = sm.residual_active;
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

        parity::emit(options.checkpoint_dir,"11_post_skin_rgb",resultRgb);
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

cv::Mat processImage(const cv::Mat& bgr, const Options& options, ProcessStats& stats, std::string& error) {
    return processImageImpl(bgr,options,stats,error,options.force_v65_baseline,nullptr);
}

bool saveImagePreservingMetadata([[maybe_unused]] const fs::path& source, const fs::path& outPath, const cv::Mat& bgr, const SourceMetadata& meta, const Options& opt, std::string& error) {error.clear();std::string ext=outPath.extension().string();std::transform(ext.begin(),ext.end(),ext.begin(),[](unsigned char c){return static_cast<char>(std::tolower(c));});std::vector<int>params;if(ext==".jpg"||ext==".jpeg"){const int q=std::max(80,std::min(100,opt.jpeg_quality));params={cv::IMWRITE_JPEG_QUALITY,q,cv::IMWRITE_JPEG_SAMPLING_FACTOR,cv::IMWRITE_JPEG_SAMPLING_FACTOR_444};}else if(ext==".png")params={cv::IMWRITE_PNG_COMPRESSION,1};std::vector<unsigned char>enc;if(!cv::imencode(ext,bgr,enc,params)){error="cv::imencode failed";return false;}if(opt.preserve_metadata){if((ext==".jpg"||ext==".jpeg")&&!meta.jpeg_app_segments.empty()&&enc.size()>=2&&enc[0]==0xFF&&enc[1]==0xD8){std::vector<unsigned char>m;m.reserve(enc.size()+meta.jpeg_app_segments.size());m.push_back(0xFF);m.push_back(0xD8);m.insert(m.end(),meta.jpeg_app_segments.begin(),meta.jpeg_app_segments.end());m.insert(m.end(),enc.begin()+2,enc.end());enc=std::move(m);}else if(ext==".png"&&!meta.png_color_chunks.empty()&&enc.size()>=33){std::vector<unsigned char>m;m.reserve(enc.size()+meta.png_color_chunks.size());m.insert(m.end(),enc.begin(),enc.begin()+33);m.insert(m.end(),meta.png_color_chunks.begin(),meta.png_color_chunks.end());m.insert(m.end(),enc.begin()+33,enc.end());enc=std::move(m);}}
    std::ofstream f(outPath,std::ios::binary);if(!f){error="failed to create output file";return false;}f.write(reinterpret_cast<const char*>(enc.data()),static_cast<std::streamsize>(enc.size()));if(!f){error="failed to write output file";return false;}return true;}

} // namespace restore
