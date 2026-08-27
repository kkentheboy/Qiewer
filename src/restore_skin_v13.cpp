#include "restore_skin_v13.h"

#include <opencv2/imgproc.hpp>
#include <opencv2/objdetect.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <numeric>
#include <optional>
#include <set>
#include <utility>
#include <vector>

namespace restore {
namespace {

inline float clampf(float x, float a, float b) { return std::max(a, std::min(b, x)); }
inline float smoothstep(float a, float b, float x) {
    const float t = clampf((x - a) / std::max(1.0e-8f, b - a), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}
inline float vecmag(float a, float b) { return std::hypot(a, b); }

template <class T>
float percentile(std::vector<T> v, double p) {
    if (v.empty()) return 0.0f;
    const double pos = clampf(static_cast<float>(p), 0.0f, 100.0f) * 0.01 * static_cast<double>(v.size() - 1);
    const std::size_t lo = static_cast<std::size_t>(std::floor(pos));
    const std::size_t hi = static_cast<std::size_t>(std::ceil(pos));
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(lo), v.end());
    const float a = static_cast<float>(v[lo]);
    if (lo == hi) return a;
    std::nth_element(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(hi), v.end());
    const float b = static_cast<float>(v[hi]);
    return a + (b - a) * static_cast<float>(pos - lo);
}

cv::Mat broadSupport(const cv::Mat& lab) {
    CV_Assert(lab.type() == CV_32FC3);
    cv::Mat out(lab.rows, lab.cols, CV_32F);
    cv::parallel_for_(cv::Range(0, lab.rows), [&](const cv::Range& r) {
        for (int y = r.start; y < r.end; ++y) {
            const cv::Vec3f* s = lab.ptr<cv::Vec3f>(y);
            float* d = out.ptr<float>(y);
            for (int x = 0; x < lab.cols; ++x) {
                const float L = s[x][0], a = s[x][1], b = s[x][2], C = vecmag(a, b);
                const float aa = smoothstep(0.8f, 4.0f, a) * (1.0f - smoothstep(30.0f, 42.0f, a));
                const float bb = smoothstep(1.0f, 4.0f, b) * (1.0f - smoothstep(35.0f, 48.0f, b));
                const float cc = smoothstep(3.0f, 7.0f, C) * (1.0f - smoothstep(43.0f, 56.0f, C));
                const float ll = smoothstep(18.0f, 30.0f, L) * (1.0f - smoothstep(90.0f, 98.0f, L));
                d[x] = clampf(aa * bb * cc * ll, 0.0f, 1.0f);
            }
        }
    });
    return out;
}

cv::Mat resizeProxy(const cv::Mat& lab, int edge) {
    const int m = std::max(lab.rows, lab.cols);
    if (m <= edge) return lab;
    const double sc = static_cast<double>(edge) / m;
    cv::Mat q;
    cv::resize(lab, q, cv::Size(std::max(1, static_cast<int>(std::lround(lab.cols * sc))),
                               std::max(1, static_cast<int>(std::lround(lab.rows * sc)))),
               0.0, 0.0, cv::INTER_AREA);
    return q;
}

bool stage0(const cv::Mat& finalLab, const ColorAnalysis& c, float& covOut) {
    const cv::Mat q = resizeProxy(finalLab, 256);
    const cv::Mat s = broadSupport(q);
    int core = 0;
    double sum = 0.0;
    for (int y = 0; y < s.rows; ++y) {
        const float* p = s.ptr<float>(y);
        for (int x = 0; x < s.cols; ++x) { sum += p[x]; core += p[x] > 0.10f ? 1 : 0; }
    }
    const float n = static_cast<float>(std::max<std::size_t>(1, s.total()));
    const float cov = core / n;
    const float mean = static_cast<float>(sum / n);
    covOut = cov;
    const bool strongCast = (c.branch == "global_cast" && c.global_cast_conf >= 0.38f) || c.severe_cast_score >= 0.25f;
    return cov >= 0.0010f || mean >= 0.00030f || strongCast;
}

struct CoreStats { float a=0,b=0,L=0,C=0,madA=2,madB=2; };
struct ContextStats { float a=0,b=0,C=0,quality=0; };

std::optional<CoreStats> coreStats(const cv::Mat& lab, cv::Rect box) {
    box &= cv::Rect(0, 0, lab.cols, lab.rows);
    if (box.width <= 0 || box.height <= 0) return std::nullopt;
    std::vector<float> av, bv, lv, cv;
    av.reserve(static_cast<std::size_t>(box.area()) / 2u);
    bv.reserve(av.capacity()); lv.reserve(av.capacity()); cv.reserve(av.capacity());
    for (int yy = 0; yy < box.height; ++yy) {
        const cv::Vec3f* row = lab.ptr<cv::Vec3f>(box.y + yy);
        const float yn = (yy + 0.5f) / std::max(1, box.height);
        if (yn <= 0.25f || yn >= 0.90f) continue;
        for (int xx = 0; xx < box.width; ++xx) {
            const float xn = (xx + 0.5f) / std::max(1, box.width);
            const float ellipse = std::pow((xn - 0.50f) / 0.34f, 2.0f) + std::pow((yn - 0.57f) / 0.38f, 2.0f);
            if (ellipse >= 1.0f) continue;
            const auto& p = row[box.x + xx]; const float C = vecmag(p[1], p[2]);
            if (p[0] <= 20.0f || p[0] >= 92.0f || C <= 1.5f || C >= 76.0f) continue;
            lv.push_back(p[0]); av.push_back(p[1]); bv.push_back(p[2]); cv.push_back(C);
        }
    }
    if (av.size() < static_cast<std::size_t>(std::max(48, static_cast<int>(0.035f * box.area())))) return std::nullopt;
    CoreStats s;
    s.a = percentile(av, 50); s.b = percentile(bv, 50); s.L = percentile(lv, 50); s.C = percentile(cv, 50);
    std::vector<float> da(av.size()), db(bv.size());
    for (std::size_t i = 0; i < av.size(); ++i) { da[i] = std::abs(av[i] - s.a); db[i] = std::abs(bv[i] - s.b); }
    s.madA = percentile(da, 50) + 0.20f; s.madB = percentile(db, 50) + 0.20f;
    return s;
}

ContextStats contextStats(const cv::Mat& lab, std::optional<cv::Rect> face) {
    cv::Rect roi(0, 0, lab.cols, lab.rows), exclusion;
    if (face) {
        const cv::Rect b = *face;
        roi = cv::Rect(b.x - static_cast<int>(std::lround(0.62 * b.width)),
                       b.y - static_cast<int>(std::lround(0.48 * b.height)),
                       static_cast<int>(std::lround(2.24 * b.width)),
                       static_cast<int>(std::lround(2.03 * b.height))) & cv::Rect(0,0,lab.cols,lab.rows);
        exclusion = b & roi;
    }
    std::vector<float> chroma;
    chroma.reserve(static_cast<std::size_t>(roi.area()));
    for (int y = roi.y; y < roi.y + roi.height; ++y) {
        const auto* p = lab.ptr<cv::Vec3f>(y);
        for (int x = roi.x; x < roi.x + roi.width; ++x) {
            if (face && exclusion.contains(cv::Point(x,y))) continue;
            const float C = vecmag(p[x][1], p[x][2]);
            if (p[x][0] > 14.0f && p[x][0] < 93.0f && std::isfinite(C)) chroma.push_back(C);
        }
    }
    if (chroma.size() < 80) return {};
    const float threshold = percentile(chroma, 35);
    std::vector<float> aa, bb, cc;
    for (int y = roi.y; y < roi.y + roi.height; ++y) {
        const auto* p = lab.ptr<cv::Vec3f>(y);
        for (int x = roi.x; x < roi.x + roi.width; ++x) {
            if (face && exclusion.contains(cv::Point(x,y))) continue;
            const float C = vecmag(p[x][1], p[x][2]);
            if (p[x][0] > 14.0f && p[x][0] < 93.0f && std::isfinite(C) && C <= threshold) {
                aa.push_back(p[x][1]); bb.push_back(p[x][2]); cc.push_back(C);
            }
        }
    }
    if (aa.size() < 64) return {};
    ContextStats s; s.a=percentile(aa,50); s.b=percentile(bb,50); s.C=percentile(cc,50);
    s.quality = clampf(static_cast<float>(aa.size()) / std::max(220.0f, 0.08f * roi.area()), 0.0f, 1.0f);
    return s;
}

float iou(cv::Rect a, cv::Rect b) {
    const cv::Rect inter = a & b;
    const int u = a.area() + b.area() - inter.area();
    return u > 0 ? static_cast<float>(inter.area()) / u : 0.0f;
}

struct Plausibility { cv::Vec2f v{0,0}; float mag=0; bool yellow=false, lowChroma=false; };
Plausibility plausibility(float a, float b, bool face, bool strongColoured) {
    Plausibility p;
    const float bcap = 1.75f * std::max(a, 0.0f) + 7.5f;
    if (b > bcap) { p.v[1] -= std::min(6.0f, b - bcap); p.yellow = true; }
    const float acap = 2.6f * std::max(b, 0.0f) + 18.0f;
    if (a > acap) p.v[0] -= std::min(7.0f, a - acap);
    const float C = vecmag(a,b);
    if (face && !strongColoured && a > 3.0f && b > 2.0f && C < 22.0f) {
        const float gate = smoothstep(8.0f,14.0f,C) * (1.0f-smoothstep(19.5f,22.0f,C));
        const float need = std::min(3.8f,0.25f*C)*gate;
        if (C > 1e-5f && need > 1e-4f) { p.v += cv::Vec2f(need*a/C, need*b/C); p.lowChroma = true; }
    }
    p.mag = vecmag(p.v[0], p.v[1]); return p;
}

struct Anchor {
    CoreStats src, fin;
    cv::Vec2f ctx{0,0}, vec{0,0}, deltaAnchor{0,0};
    float mag=0, score=1;
    bool face=false, yellow=false, lowChroma=false, coloured=false;
};

std::vector<cv::Rect> detectFaces(const cv::Mat& labProxy, cv::CascadeClassifier& face) {
    cv::Mat gray(labProxy.rows, labProxy.cols, CV_8U);
    for (int y=0;y<labProxy.rows;++y){const auto*p=labProxy.ptr<cv::Vec3f>(y);auto*g=gray.ptr<std::uint8_t>(y);for(int x=0;x<labProxy.cols;++x)g[x]=cv::saturate_cast<std::uint8_t>(p[x][0]*2.55f);}
    std::vector<cv::Rect> got;
    const int minsz=std::max(24,static_cast<int>(std::lround(std::min(gray.rows,gray.cols)*0.052)));
    face.detectMultiScale(gray,got,1.10,4,0,cv::Size(minsz,minsz));
    std::sort(got.begin(),got.end(),[](const cv::Rect&a,const cv::Rect&b){return a.area()>b.area();});
    if(got.size()>6)got.resize(6); return got;
}

bool eyeEvidence(const cv::Mat& finalProxy, cv::Rect box, cv::CascadeClassifier& eye) {
    cv::Mat gray(finalProxy.rows,finalProxy.cols,CV_8U);
    for(int y=0;y<finalProxy.rows;++y){const auto*p=finalProxy.ptr<cv::Vec3f>(y);auto*g=gray.ptr<std::uint8_t>(y);for(int x=0;x<finalProxy.cols;++x)g[x]=cv::saturate_cast<std::uint8_t>(p[x][0]*2.55f);}
    const int eh=std::max(1,static_cast<int>(std::lround(.68*box.height)));
    cv::Rect r(box.x,box.y,box.width,eh); r &= cv::Rect(0,0,gray.cols,gray.rows); if(r.area()<=0)return false;
    std::vector<cv::Rect> got; eye.detectMultiScale(gray(r),got,1.08,3,0,cv::Size(std::max(6,static_cast<int>(.10*box.width)),std::max(5,static_cast<int>(.07*box.height))));
    return !got.empty();
}

std::vector<Anchor> buildAnchors(const cv::Mat& sourceLab,const cv::Mat& baselineLab,const cv::Mat& finalLab,
                                 const std::filesystem::path& cascadeRoot,std::string& mode) {
    cv::Mat src=resizeProxy(sourceLab,360),base=resizeProxy(baselineLab,360),fin=resizeProxy(finalLab,360);
    cv::CascadeClassifier face,eye;
    const bool faceOk=face.load((cascadeRoot/"haarcascade_frontalface_alt2.xml").string());
    const bool eyeOk=eye.load((cascadeRoot/"haarcascade_eye.xml").string());
    std::vector<cv::Rect> boxes;
    if(faceOk){
        for(const cv::Mat* probePtr : {&fin, &src}){ const cv::Mat& probe=*probePtr;
            for(const auto&q:detectFaces(probe,face)){
                bool dup=false;for(const auto&p:boxes)if(iou(q,p)>0.42f){dup=true;break;} if(!dup)boxes.push_back(q);
            }
        }
    }
    std::sort(boxes.begin(),boxes.end(),[](const auto&a,const auto&b){return a.area()>b.area();}); if(boxes.size()>6)boxes.resize(6);
    std::vector<Anchor> anchors;
    for(const cv::Rect&box:boxes){
        if(!eyeOk || !eyeEvidence(fin,box,eye))continue;
        auto sf=coreStats(src,box),bf=coreStats(base,box),ff=coreStats(fin,box); if(!ff)continue; if(!sf)sf=ff;if(!bf)bf=ff;
        const auto cs=contextStats(src,box),cb=contextStats(base,box),cf=contextStats(fin,box);
        const cv::Vec2f rs(sf->a-cs.a,sf->b-cs.b),rb(bf->a-cb.a,bf->b-cb.b),rf(ff->a-cf.a,ff->b-cf.b),ctx(cf.a,cf.b);
        const bool strong=vecmag(ctx[0],ctx[1])>=10.0f;
        const auto ps=plausibility(rs[0],rs[1],false,strong),pb=plausibility(rb[0],rb[1],false,strong);
        cv::Vec2f ref = pb.mag+0.25f<ps.mag?rb:(ps.mag+0.25f<pb.mag?rs:0.70f*rb+0.30f*rs);
        cv::Vec2f damage=ref-rf; const float dm=vecmag(damage[0],damage[1]); float dg=smoothstep(.6f,2.5f,dm)*.90f;
        const auto pv=plausibility(rf[0],rf[1],true,strong); if(pv.mag>.35f&&dm>.35f){const float co=damage.dot(pv.v)/std::max(dm*pv.mag,1e-6f);if(co<0)dg*=.12f;}
        cv::Vec2f vec=damage*(.82f*dg)+pv.v*(strong?.36f:1.02f); cv::Vec2f relief(0,0);
        if(strong){const float rg=smoothstep(10,20,vecmag(ctx[0],ctx[1]))*smoothstep(28,44,ff->C);relief=-.27f*rg*ctx;const float rm=vecmag(relief[0],relief[1]);if(rm>4.8f)relief*=4.8f/rm;vec+=relief;}
        if(vecmag(relief[0],relief[1])>=.35f)vec*=1.0f; else if(pv.yellow)vec*=1.65f; else if(pv.lowChroma)vec*=1.35f;
        float vm=vecmag(vec[0],vec[1]);if(vm>8.0f){vec*=8.0f/vm;vm=8.0f;} if(vm<1.20f)continue;
        Anchor z;z.src=*sf;z.fin=*ff;z.ctx=ctx;z.vec=vec;z.mag=vm;z.face=true;z.yellow=pv.yellow;z.lowChroma=pv.lowChroma;z.coloured=vecmag(relief[0],relief[1])>=.35f;z.deltaAnchor=cv::Vec2f(ff->a-sf->a,ff->b-sf->b);anchors.push_back(z);
    }
    if(anchors.empty()){
        const cv::Mat ss=broadSupport(src),sb=broadSupport(base),sfm=broadSupport(fin); cv::Mat sb92=sb*.92f, sf92=sfm*.92f, cand; cv::max(ss,sb92,cand); cv::max(cand,sf92,cand);
        double sw=0;cv::Vec3d gs(0,0,0),gb(0,0,0),gf(0,0,0);int n=0;
        for(int y=0;y<cand.rows;++y){const float*w=cand.ptr<float>(y);const auto*a=src.ptr<cv::Vec3f>(y),*b=base.ptr<cv::Vec3f>(y),*f=fin.ptr<cv::Vec3f>(y);for(int x=0;x<cand.cols;++x)if(w[x]>.16f){const double ww=w[x];sw+=ww;gs+=cv::Vec3d(a[x][0],a[x][1],a[x][2])*ww;gb+=cv::Vec3d(b[x][0],b[x][1],b[x][2])*ww;gf+=cv::Vec3d(f[x][0],f[x][1],f[x][2])*ww;++n;}}
        if(n>=std::max(80,static_cast<int>(.001*cand.total()))&&sw>1e-9){gs/=sw;gb/=sw;gf/=sw;const auto cs=contextStats(src,std::nullopt),cb=contextStats(base,std::nullopt),cf=contextStats(fin,std::nullopt);cv::Vec2f rs(static_cast<float>(gs[1])-cs.a,static_cast<float>(gs[2])-cs.b),rb(static_cast<float>(gb[1])-cb.a,static_cast<float>(gb[2])-cb.b),rf(static_cast<float>(gf[1])-cf.a,static_cast<float>(gf[2])-cf.b);cv::Vec2f dv=.55f*rb+.45f*rs-rf;const float dm=vecmag(dv[0],dv[1]),dg=smoothstep(1.15f,3.4f,dm)*.46f;cv::Vec2f vec=dv*dg;const float vm=vecmag(vec[0],vec[1]);if(vm>=1.65f&&dm>=2.4f&&dg>=.16f){Anchor z;z.src.a=static_cast<float>(gs[1]);z.src.b=static_cast<float>(gs[2]);z.src.L=static_cast<float>(gs[0]);z.fin.a=static_cast<float>(gf[1]);z.fin.b=static_cast<float>(gf[2]);z.fin.L=static_cast<float>(gf[0]);z.ctx=cv::Vec2f(cf.a,cf.b);z.vec=vec;z.mag=vm;z.score=dg;z.face=false;z.deltaAnchor=cv::Vec2f(z.fin.a-z.src.a,z.fin.b-z.src.b);anchors.push_back(z);}}
    }
    mode="none";for(const auto&z:anchors){if(z.coloured){mode="colored_light_relief";break;}if(z.yellow)mode="yellow_plausibility";else if(z.lowChroma&&mode=="none")mode="low_chroma_plausibility";else if(mode=="none")mode=z.face?"process_damage":"process_damage_generic";}
    return anchors;
}

float familySimilarity(const cv::Vec3f&s,const cv::Vec3f&f,const Anchor&z){const float sw=clampf(5.8f+1.3f*std::max(z.src.madA,z.src.madB),7,13.5f),fw=clampf(5.8f+1.3f*std::max(z.fin.madA,z.fin.madB),7,13.5f);const float ds=vecmag(s[1]-z.src.a,s[2]-z.src.b),df=vecmag(f[1]-z.fin.a,f[2]-z.fin.b);const float ss=1-smoothstep(.5f*sw,1.05f*sw,ds),fs=1-smoothstep(.5f*fw,1.05f*fw,df);return std::max(.72f*ss,fs);}

cv::Mat broadSupportFromAb(const cv::Mat& fin, float ctxA, float ctxB) {
    CV_Assert(fin.type() == CV_32FC3);
    cv::Mat out(fin.rows, fin.cols, CV_32F);
    cv::parallel_for_(cv::Range(0, fin.rows), [&](const cv::Range& rr) {
        for (int y = rr.start; y < rr.end; ++y) {
            const auto* f = fin.ptr<cv::Vec3f>(y);
            float* d = out.ptr<float>(y);
            for (int x = 0; x < fin.cols; ++x) {
                const float L = f[x][0];
                const float a = f[x][1] - 0.72f * ctxA;
                const float b = f[x][2] - 0.72f * ctxB;
                const float C = vecmag(a, b);
                const float aa = smoothstep(0.8f, 4.0f, a) * (1.0f - smoothstep(30.0f, 42.0f, a));
                const float bb = smoothstep(1.0f, 4.0f, b) * (1.0f - smoothstep(35.0f, 48.0f, b));
                const float cc = smoothstep(3.0f, 7.0f, C) * (1.0f - smoothstep(43.0f, 56.0f, C));
                const float lum = smoothstep(18.0f, 30.0f, L) * (1.0f - smoothstep(90.0f, 98.0f, L));
                d[x] = clampf(aa * bb * cc * lum, 0.0f, 1.0f);
            }
        }
    });
    return out;
}

bool candidateTile(const cv::Mat& src, const cv::Mat& fin, const std::vector<Anchor>& anchors, cv::Rect r) {
    int good = 0;
    const int total = r.area();
    for (int y = r.y; y < r.y + r.height; ++y) {
        const auto* s = src.ptr<cv::Vec3f>(y);
        const auto* f = fin.ptr<cv::Vec3f>(y);
        for (int x = r.x; x < r.x + r.width; ++x) {
            const float L = f[x][0], sa = s[x][1], sb = s[x][2], fa = f[x][1], fb = f[x][2];
            bool legal = L > 17.0f && L < 98.0f &&
                ((sa > 0.0f && sb > 0.0f && sa * sa + sb * sb < 58.0f * 58.0f) ||
                 (fa > 0.0f && fb > 0.0f && fa * fa + fb * fb < 58.0f * 58.0f));
            bool famAny = false;
            for (const auto& z : anchors) {
                const float sw = clampf(5.8f + 1.3f * std::max(z.src.madA, z.src.madB), 7.0f, 13.5f);
                const float fw = clampf(5.8f + 1.3f * std::max(z.fin.madA, z.fin.madB), 7.0f, 13.5f);
                const float ds2 = (sa-z.src.a)*(sa-z.src.a) + (sb-z.src.b)*(sb-z.src.b);
                const float df2 = (fa-z.fin.a)*(fa-z.fin.a) + (fb-z.fin.b)*(fb-z.fin.b);
                bool fam = ds2 < (1.18f*sw)*(1.18f*sw) || df2 < (1.18f*fw)*(1.18f*fw);
                if (vecmag(z.ctx[0], z.ctx[1]) >= 10.0f) {
                    const float ar = fa - 0.72f * z.ctx[0];
                    const float br = fb - 0.72f * z.ctx[1];
                    const bool compensated = ar > 0.0f && br > 0.0f && ar*ar + br*br < 58.0f*58.0f;
                    fam = fam && ((sa > 0.0f && sb > 0.0f) || (fa > 0.0f && fb > 0.0f) || compensated);
                }
                famAny = famAny || fam;
            }
            if (legal && famAny) ++good;
        }
    }
    return total > 0 && static_cast<float>(good) / static_cast<float>(total) >= 0.18f;
}

struct Fields { cv::Mat sup, va, vb, material; };
Fields rawFields(const cv::Mat& src, const cv::Mat& fin, const std::vector<Anchor>& anchors) {
    Fields o;
    o.sup = cv::Mat::zeros(fin.size(), CV_32F);
    o.va = cv::Mat::zeros(fin.size(), CV_32F);
    o.vb = cv::Mat::zeros(fin.size(), CV_32F);
    cv::Mat ss = broadSupport(src), sf = broadSupport(fin), ss90 = ss * 0.90f, sf90 = sf * 0.90f;
    cv::max(ss90, sf90, o.material);
    cv::Mat sumw = cv::Mat::zeros(fin.size(), CV_32F), suma = sumw.clone(), sumb = sumw.clone();

    for (const auto& z : anchors) {
        cv::Mat evidence = o.material;
        if (vecmag(z.ctx[0], z.ctx[1]) >= 10.0f) {
            cv::Mat comp = broadSupportFromAb(fin, z.ctx[0], z.ctx[1]);
            cv::Mat comp86 = comp * 0.86f;
            cv::max(o.material, comp86, o.material);
            evidence = comp86;
            cv::max(evidence, ss90, evidence);
            cv::max(evidence, sf90, evidence);
        }
        for (int y = 0; y < fin.rows; ++y) {
            const auto* s = src.ptr<cv::Vec3f>(y);
            const auto* f = fin.ptr<cv::Vec3f>(y);
            const float* ev = evidence.ptr<float>(y);
            float* sw = sumw.ptr<float>(y), *sa = suma.ptr<float>(y), *sb = sumb.ptr<float>(y), *best = o.sup.ptr<float>(y);
            for (int x = 0; x < fin.cols; ++x) {
                const float lum = smoothstep(18.0f, 30.0f, f[x][0]) * (1.0f - smoothstep(90.0f, 98.0f, f[x][0]));
                const float fam = familySimilarity(s[x], f[x], z);
                const float gate = smoothstep(0.13f, 0.48f, fam);
                float wi = clampf(ev[x] * (0.16f + 0.84f * fam) * gate * lum * z.score, 0.0f, 1.0f);
                if (z.face) {
                    const float td = vecmag((f[x][1]-s[x][1])-z.deltaAnchor[0], (f[x][2]-s[x][2])-z.deltaAnchor[1]);
                    wi *= 0.70f + 0.30f * (1.0f - smoothstep(5.0f, 14.0f, td));
                }
                wi = wi * wi * (3.0f - 2.0f * wi);
                best[x] = std::max(best[x], wi);
                sw[x] += wi; sa[x] += wi * z.vec[0]; sb[x] += wi * z.vec[1];
            }
        }
    }
    for (int y = 0; y < fin.rows; ++y) {
        const float* w = sumw.ptr<float>(y), *a = suma.ptr<float>(y), *b = sumb.ptr<float>(y);
        float* va = o.va.ptr<float>(y), *vb = o.vb.ptr<float>(y);
        for (int x = 0; x < fin.cols; ++x) {
            const float den = std::max(w[x], 1.0e-6f);
            va[x] = a[x] / den; vb[x] = b[x] / den;
        }
    }
    return o;
}

cv::Mat edgeFade(cv::Size sz,bool top,bool bottom,bool left,bool right){cv::Mat f(sz,CV_32F,cv::Scalar(1));const int n=std::min(18,sz.height),m=std::min(18,sz.width);for(int y=0;y<sz.height;++y){float*row=f.ptr<float>(y);float vy=1;if(top&&y<n)vy*=n<=1?0:static_cast<float>(y)/(n-1);if(bottom&&y>=sz.height-n)vy*=n<=1?0:static_cast<float>(sz.height-1-y)/(n-1);for(int x=0;x<sz.width;++x){float vx=1;if(left&&x<m)vx*=m<=1?0:static_cast<float>(x)/(m-1);if(right&&x>=sz.width-m)vx*=m<=1?0:static_cast<float>(sz.width-1-x)/(m-1);row[x]=clampf(vy*vx,0,1);}}return f;}

cv::Vec3f labToLinearSrgb(const cv::Vec3f& p) {
    const float fy = (p[0] + 16.0f) / 116.0f;
    const float fx = fy + p[1] / 500.0f;
    const float fz = fy - p[2] / 200.0f;
    const auto inv = [](float t) {
        constexpr float delta = 6.0f / 29.0f;
        const float cube = t * t * t;
        return t > delta ? cube : 3.0f * delta * delta * (t - 4.0f / 29.0f);
    };
    const float X = 0.95047f * inv(fx), Y = inv(fy), Z = 1.08883f * inv(fz);
    return cv::Vec3f(
        3.2404542f * X - 1.5371385f * Y - 0.4985314f * Z,
       -0.9692660f * X + 1.8760108f * Y + 0.0415560f * Z,
        0.0556434f * X - 0.2040259f * Y + 1.0572252f * Z);
}

struct SkinApplyStats {
    float cov = 0.0f;
    float max = 0.0f;
    float p90 = 0.0f;
    int anchors = 0;
    std::string mode = "none";
};

struct SkinEdit {
    int gy = 0, gx = 0;
    cv::Rect rect;
    cv::Mat da, db, support, mask;
};

bool validateEditGamut(const cv::Mat& finalLab, const SkinEdit& edit) {
    const cv::Mat base = finalLab(edit.rect);
    std::vector<cv::Point> points;
    cv::findNonZero(edit.mask, points);
    if (points.empty()) return true;
    const std::size_t step = std::max<std::size_t>(1u,
        static_cast<std::size_t>(std::ceil(points.size() / 50000.0)));
    std::size_t beforeOog = 0, afterOog = 0, sampled = 0;
    const auto outside = [](const cv::Vec3f& rgb) {
        return rgb[0] < -0.018f || rgb[0] > 1.018f ||
               rgb[1] < -0.018f || rgb[1] > 1.018f ||
               rgb[2] < -0.018f || rgb[2] > 1.018f;
    };
    for (std::size_t i = 0; i < points.size(); i += step) {
        const cv::Point pt = points[i];
        const cv::Vec3f before = base.at<cv::Vec3f>(pt.y, pt.x);
        cv::Vec3f after = before;
        after[1] += edit.da.at<float>(pt.y, pt.x);
        after[2] += edit.db.at<float>(pt.y, pt.x);
        if (!std::isfinite(after[0]) || !std::isfinite(after[1]) || !std::isfinite(after[2])) return false;
        beforeOog += outside(labToLinearSrgb(before)) ? 1u : 0u;
        afterOog += outside(labToLinearSrgb(after)) ? 1u : 0u;
        ++sampled;
    }
    if (sampled == 0) return true;
    const float ob = static_cast<float>(beforeOog) / static_cast<float>(sampled);
    const float oa = static_cast<float>(afterOog) / static_cast<float>(sampled);
    return oa <= std::max(0.16f, ob + 0.045f);
}

SkinApplyStats applySkinV4(const cv::Mat& source, const cv::Mat& baseline, cv::Mat& final,
                           const std::vector<Anchor>& anchors, const std::string& mode) {
    (void)baseline;
    SkinApplyStats st;
    st.anchors = static_cast<int>(anchors.size());
    st.mode = mode;
    if (anchors.empty()) return st;

    const int H = final.rows, W = final.cols;
    const int tile = std::max(H, W) < 3000 ? 320 : 384;
    const int gh = (H + tile - 1) / tile, gw = (W + tile - 1) / tile;
    constexpr int halo = 18;
    std::vector<std::vector<bool>> seed(gh, std::vector<bool>(gw, false));
    std::vector<std::vector<bool>> accepted(gh, std::vector<bool>(gw, false));
    for (int gy = 0; gy < gh; ++gy) {
        for (int gx = 0; gx < gw; ++gx) {
            const cv::Rect r(gx * tile, gy * tile, std::min(tile, W - gx * tile),
                             std::min(tile, H - gy * tile));
            seed[gy][gx] = candidateTile(source, final, anchors, r);
        }
    }

    struct Provisional { int gy, gx; cv::Rect rect; cv::Mat da, db, support; };
    std::vector<Provisional> provisional;
    for (int gy = 0; gy < gh; ++gy) {
        for (int gx = 0; gx < gw; ++gx) {
            if (!seed[gy][gx]) continue;
            const cv::Rect core(gx * tile, gy * tile, std::min(tile, W - gx * tile),
                                std::min(tile, H - gy * tile));
            cv::Rect ext(core.x - halo, core.y - halo, core.width + 2 * halo, core.height + 2 * halo);
            ext &= cv::Rect(0, 0, W, H);
            Fields q = rawFields(source(ext), final(ext), anchors);

            cv::Mat fill;
            cv::GaussianBlur(q.sup, fill, cv::Size(), 1.8);
            cv::max(q.sup, 0.68f * fill, q.sup);
            for (int y = 0; y < q.sup.rows; ++y) {
                float* srow = q.sup.ptr<float>(y);
                const float* mrow = q.material.ptr<float>(y);
                for (int x = 0; x < q.sup.cols; ++x)
                    srow[x] *= smoothstep(0.035f, 0.20f, mrow[x]);
            }
            cv::Mat dense;
            cv::Mat supportBinary;
            cv::compare(q.sup, 0.045f, supportBinary, cv::CMP_GT);
            supportBinary.convertTo(supportBinary, CV_32F, 1.0 / 255.0);
            cv::GaussianBlur(supportBinary, dense, cv::Size(), 1.8);
            for (int y = 0; y < q.sup.rows; ++y) {
                float* srow = q.sup.ptr<float>(y);
                const float* drow = dense.ptr<float>(y);
                for (int x = 0; x < q.sup.cols; ++x)
                    srow[x] *= smoothstep(0.08f, 0.38f, drow[x]);
            }

            // Python V4 normalized convolution: Gaussian numerator / denominator, then
            // re-own by the exact full-resolution support. No proxy mask escapes this tile.
            cv::Mat numa, numb, den;
            cv::GaussianBlur(q.va.mul(q.sup), numa, cv::Size(), 1.35);
            cv::GaussianBlur(q.vb.mul(q.sup), numb, cv::Size(), 1.35);
            cv::GaussianBlur(q.sup, den, cv::Size(), 1.35);
            den += 1.0e-6f;
            cv::Mat da = (numa / den).mul(q.sup), db = (numb / den).mul(q.sup);
            cv::Mat mag;
            cv::magnitude(da, db, mag);
            for (int y = 0; y < da.rows; ++y) {
                float* ar = da.ptr<float>(y), *br = db.ptr<float>(y);
                const float* mr = mag.ptr<float>(y);
                for (int x = 0; x < da.cols; ++x) {
                    if (mr[x] > 8.0f) { const float sc = 8.0f / mr[x]; ar[x] *= sc; br[x] *= sc; }
                }
            }

            const cv::Rect inner(core.x - ext.x, core.y - ext.y, core.width, core.height);
            da = da(inner).clone(); db = db(inner).clone();
            cv::Mat sup = q.sup(inner).clone();
            std::vector<float> vals;
            for (int y = 0; y < da.rows; ++y) {
                const float* ar = da.ptr<float>(y), *br = db.ptr<float>(y), *sr = sup.ptr<float>(y);
                for (int x = 0; x < da.cols; ++x) if (sr[x] > 0.42f) vals.push_back(vecmag(ar[x], br[x]));
            }
            if (percentile(vals, 90) < 0.70f) continue;
            accepted[gy][gx] = true;
            provisional.push_back({gy, gx, core, da, db, sup});
        }
    }

    std::vector<SkinEdit> edits;
    std::vector<float> coreVals;
    int activePixels = 0;
    for (auto& e : provisional) {
        const cv::Mat fade = edgeFade(e.rect.size(),
            e.gy > 0 && !accepted[e.gy - 1][e.gx],
            e.gy < gh - 1 && !accepted[e.gy + 1][e.gx],
            e.gx > 0 && !accepted[e.gy][e.gx - 1],
            e.gx < gw - 1 && !accepted[e.gy][e.gx + 1]);
        e.da = e.da.mul(fade); e.db = e.db.mul(fade);
        cv::Mat mag, mask;
        cv::magnitude(e.da, e.db, mag);
        cv::compare(mag, 0.28f, mask, cv::CMP_GT);
        const int n = cv::countNonZero(mask);
        if (n <= 0) continue;
        for (int y = 0; y < mag.rows; ++y) {
            const float* mr = mag.ptr<float>(y), *sr = e.support.ptr<float>(y);
            for (int x = 0; x < mag.cols; ++x) {
                if (sr[x] > 0.42f) coreVals.push_back(mr[x]);
                st.max = std::max(st.max, mr[x]);
            }
        }
        activePixels += n;
        edits.push_back({e.gy, e.gx, e.rect, e.da, e.db, e.support, mask});
    }

    st.p90 = percentile(coreVals, 90);
    if (edits.empty() || st.p90 < 0.70f || st.max > 8.02f) {
        st.cov = 0.0f;
        return st;
    }
    // Python V4 validates every accepted edit before committing any edit. If one edit
    // raises gamut risk, the whole final owner falls back atomically.
    for (const auto& e : edits) {
        if (!validateEditGamut(final, e)) {
            st.cov = 0.0f;
            st.max = 0.0f;
            st.p90 = 0.0f;
            return st;
        }
    }

    for (const auto& e : edits) {
        cv::Mat roi = final(e.rect);
        for (int y = 0; y < roi.rows; ++y) {
            auto* p = roi.ptr<cv::Vec3f>(y);
            const float* ar = e.da.ptr<float>(y), *br = e.db.ptr<float>(y);
            const unsigned char* mr = e.mask.ptr<unsigned char>(y);
            for (int x = 0; x < roi.cols; ++x) {
                if (!mr[x]) continue;
                p[x][1] += ar[x];
                p[x][2] += br[x];
            }
        }
    }
    st.cov = static_cast<float>(activePixels) / static_cast<float>(std::max(1, H * W));
    return st;
}

bool applyV93Residual(const cv::Mat&baseline,cv::Mat&cur,const ColorAnalysis&c){if(!c.quality10_exact_skin_fallback)return false;if(c.branch!="global_cast")return false;const float warmDist=std::abs(std::fmod(c.global_angle-55.0f+540.0f,360.0f)-180.0f);const float route=(1-smoothstep(48,68,warmDist))*smoothstep(.68f,.92f,c.severe_cast_score)*smoothstep(.72f,.90f,c.global_cast_conf);if(route<=1e-5f)return false;double sm=0,nm=0,skinBaseA=0,skinCurA=0,neuBaseA=0,neuCurA=0;std::vector<float>removed;cv::Mat support(baseline.size(),CV_32F);for(int y=0;y<baseline.rows;++y){const auto*b=baseline.ptr<cv::Vec3f>(y),*q=cur.ptr<cv::Vec3f>(y);float*s=support.ptr<float>(y);for(int x=0;x<baseline.cols;++x){const float C=vecmag(b[x][1],b[x][2]),H=std::fmod(std::atan2(b[x][2],b[x][1])*180.0f/3.14159265358979323846f+360.0f,360.0f);const float w=clampf(smoothstep(4,16,H)*(1-smoothstep(76,98,H))*smoothstep(1.2f,4.8f,b[x][1])*(1-smoothstep(19,29,b[x][1]))*smoothstep(2.5f,7.5f,b[x][2])*(1-smoothstep(28,42,b[x][2]))*smoothstep(6,12,C)*(1-smoothstep(30,44,C))*smoothstep(24,38,b[x][0])*(1-smoothstep(89,97,b[x][0])),0,1);s[x]=w;if(w>.12f)removed.push_back(vecmag(b[x][1]-q[x][1],b[x][2]-q[x][2]));sm+=w;skinBaseA+=b[x][1]*w;skinCurA+=q[x][1]*w;const float neutral=smoothstep(20,35,b[x][0])*(1-smoothstep(85,95,b[x][0]))*(1-smoothstep(4,12,C));nm+=neutral;neuBaseA+=b[x][1]*neutral;neuCurA+=q[x][1]*neutral;}}
    if(sm<=1e-6||removed.size()<std::max<std::size_t>(8,baseline.total()/1000))return false;const float p80=percentile(removed,80),neutralMean=static_cast<float>(nm/std::max<std::size_t>(1,baseline.total()));const float rel=nm>1e-6?static_cast<float>((skinBaseA/sm-neuBaseA/nm)-(skinCurA/sm-neuCurA/nm)):0;const float evidence=smoothstep(.025f,.080f,neutralMean)*smoothstep(.65f,1.35f,rel);const float strength=clampf(.72f*route*smoothstep(.65f,2.2f,p80)*evidence,0,.72f);if(strength<.03f)return false;for(int y=0;y<cur.rows;++y){auto*q=cur.ptr<cv::Vec3f>(y);const auto*b=baseline.ptr<cv::Vec3f>(y);const float*s=support.ptr<float>(y);for(int x=0;x<cur.cols;++x){float da=(b[x][1]-q[x][1])*s[x]*strength,db=(b[x][2]-q[x][2])*s[x]*strength,m=vecmag(da,db);if(m>3.2f){da*=3.2f/m;db*=3.2f/m;}q[x][1]+=da;q[x][2]+=db;}}return true;}

} // namespace

SkinV13Meta applySkinV13(const cv::Mat& source_lab,const cv::Mat& baseline_lab,cv::Mat& result_lab,
                         const ColorAnalysis& color,const std::filesystem::path& cascade_root){SkinV13Meta meta;if(source_lab.empty()||baseline_lab.empty()||result_lab.empty()||source_lab.type()!=CV_32FC3||baseline_lab.type()!=CV_32FC3||result_lab.type()!=CV_32FC3)return meta;float s0=0;if(!stage0(result_lab,color,s0))return meta;meta.residual_active=applyV93Residual(baseline_lab,result_lab,color);std::string mode;const auto anchors=buildAnchors(source_lab,baseline_lab,result_lab,cascade_root,mode);const auto st=applySkinV4(source_lab,baseline_lab,result_lab,anchors,mode);meta.active=st.cov>0;meta.mode=meta.active?st.mode:(meta.residual_active?"v93_residual":"none");meta.coverage=st.cov;meta.max_dab=st.max;meta.anchors=st.anchors;return meta;}

} // namespace restore
