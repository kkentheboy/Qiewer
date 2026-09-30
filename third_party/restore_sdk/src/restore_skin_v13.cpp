#include "restore_skin_v13.h"
#include "parity_checkpoint.h"
#include "numpy_compat.h"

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
    if (b <= a) return x >= b ? 1.0f : 0.0f;
    // V13 float32-array path: subtract -> multiply pre-rounded reciprocal -> clip -> y=t*t -> t*=2 -> (3-t) -> y*=t.
    float t = x - a;
    t *= static_cast<float>(1.0 / static_cast<double>(b - a));
    t = clampf(t, 0.0f, 1.0f);
    float y = t * t;
    t *= 2.0f;
    t = 3.0f - t;
    y *= t;
    return y;
}
inline float sqrtMagF32(float a, float b) {
    // np.sqrt(a*a+b*b) on float32 operands: both multiplies and the add round in float32, then sqrtf.
    const float aa = a * a;
    const float bb = b * b;
    return std::sqrt(aa + bb);
}
inline float hypotF32(float a, float b) {
    // np.hypot(float32,float32) returns float32 and is not bit-identical to sqrt(a*a+b*b).
    return std::hypot(a, b);
}
inline double smoothstepScalar(double a, double b, double x) {
    if (b <= a) return x >= b ? 1.0 : 0.0;
    const double t = std::max(0.0, std::min(1.0, (x-a)/(b-a)));
    return t*t*(3.0-2.0*t);
}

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
                const float L = s[x][0], a = s[x][1], b = s[x][2], C = sqrtMagF32(a, b);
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
    cv::resize(lab, q, cv::Size(std::max(1, static_cast<int>(npcompat::roundEven(lab.cols * sc))),
                               std::max(1, static_cast<int>(npcompat::roundEven(lab.rows * sc)))) ,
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

struct CoreStats { float a=0,b=0,L=0,C=0; double madA=2.0,madB=2.0; };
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
            const float ex = (xn - 0.50f) / 0.34f;
            const float ey = (yn - 0.57f) / 0.38f;
            const float ellipse = ex * ex + ey * ey;
            if (ellipse >= 1.0f) continue;
            const auto& p = row[box.x + xx]; const float C = sqrtMagF32(p[1], p[2]);
            if (p[0] <= 20.0f || p[0] >= 92.0f || C <= 1.5f || C >= 76.0f) continue;
            lv.push_back(p[0]); av.push_back(p[1]); bv.push_back(p[2]); cv.push_back(C);
        }
    }
    if (av.size() < static_cast<std::size_t>(std::max(48, static_cast<int>(0.035f * box.area())))) return std::nullopt;
    CoreStats s;
    s.a = npcompat::median(av); s.b = npcompat::median(bv); s.L = npcompat::median(lv); s.C = npcompat::median(cv);
    std::vector<float> da(av.size()), db(bv.size());
    for (std::size_t i = 0; i < av.size(); ++i) { da[i] = std::abs(av[i] - s.a); db[i] = std::abs(bv[i] - s.b); }
    s.madA = static_cast<double>(npcompat::median(da)) + 0.20; s.madB = static_cast<double>(npcompat::median(db)) + 0.20;
    return s;
}

ContextStats contextStats(const cv::Mat& lab, std::optional<cv::Rect> face) {
    cv::Rect roi(0, 0, lab.cols, lab.rows), exclusion;
    if (face) {
        const cv::Rect b = *face;
        const int x0 = std::max(0, b.x - static_cast<int>(npcompat::roundEven(0.62 * b.width)));
        const int x1 = std::min(lab.cols, b.x + static_cast<int>(npcompat::roundEven(1.62 * b.width)));
        const int y0 = std::max(0, b.y - static_cast<int>(npcompat::roundEven(0.48 * b.height)));
        const int y1 = std::min(lab.rows, b.y + static_cast<int>(npcompat::roundEven(1.55 * b.height)));
        if (x1 <= x0 || y1 <= y0) return {};
        roi = cv::Rect(x0,y0,x1-x0,y1-y0);
        exclusion = b & roi;
    }
    std::vector<float> chroma;
    chroma.reserve(static_cast<std::size_t>(roi.area()));
    for (int y = roi.y; y < roi.y + roi.height; ++y) {
        const auto* p = lab.ptr<cv::Vec3f>(y);
        for (int x = roi.x; x < roi.x + roi.width; ++x) {
            if (face && exclusion.contains(cv::Point(x,y))) continue;
            const float C = sqrtMagF32(p[x][1], p[x][2]);
            if (p[x][0] > 14.0f && p[x][0] < 93.0f && std::isfinite(C)) chroma.push_back(C);
        }
    }
    if (chroma.size() < 80) return {};
    const float threshold = npcompat::percentile(chroma, 35);
    std::vector<float> aa, bb, cc;
    for (int y = roi.y; y < roi.y + roi.height; ++y) {
        const auto* p = lab.ptr<cv::Vec3f>(y);
        for (int x = roi.x; x < roi.x + roi.width; ++x) {
            if (face && exclusion.contains(cv::Point(x,y))) continue;
            const float C = sqrtMagF32(p[x][1], p[x][2]);
            if (p[x][0] > 14.0f && p[x][0] < 93.0f && std::isfinite(C) && C <= threshold) {
                aa.push_back(p[x][1]); bb.push_back(p[x][2]); cc.push_back(C);
            }
        }
    }
    if (aa.size() < 64) return {};
    ContextStats s; s.a=npcompat::median(aa); s.b=npcompat::median(bb); s.C=npcompat::median(cc);
    s.quality = clampf(static_cast<float>(aa.size()) / std::max(220.0f, 0.08f * roi.area()), 0.0f, 1.0f);
    return s;
}

double iou(cv::Rect a, cv::Rect b) {
    const cv::Rect inter = a & b;
    const int u = a.area() + b.area() - inter.area();
    return u > 0 ? static_cast<double>(inter.area()) / static_cast<double>(u) : 0.0;
}

struct Plausibility { cv::Vec2f v{0,0}; double mag=0.0; bool yellow=false, lowChroma=false; };
Plausibility plausibility(float aIn, float bIn, bool face, bool strongColoured) {
    // Python explicitly promotes a/b to Python float before the plausibility math.
    const double a = static_cast<double>(aIn);
    const double b = static_cast<double>(bIn);
    Plausibility p;
    double da = 0.0, db = 0.0;
    const double bcap = 1.75 * std::max(a, 0.0) + 7.5;
    if (b > bcap) { db -= std::min(6.0, b - bcap); p.yellow = true; }
    const double acap = 2.6 * std::max(b, 0.0) + 18.0;
    if (a > acap) da -= std::min(7.0, a - acap);
    const double C = std::hypot(a, b);
    if (face && !strongColoured && a > 3.0 && b > 2.0 && C < 22.0) {
        const double gate = smoothstepScalar(8.0,14.0,C) * (1.0-smoothstepScalar(19.5,22.0,C));
        const double need = std::min(3.8,0.25*C)*gate;
        if (C > 1e-5 && need > 1e-4) { da += need*a/C; db += need*b/C; p.lowChroma = true; }
    }
    p.v = cv::Vec2f(static_cast<float>(da), static_cast<float>(db));
    p.mag = std::hypot(da, db);
    return p;
}

struct Anchor {
    CoreStats src, fin;
    cv::Vec2f ctx{0,0}, vec{0,0}, deltaAnchor{0,0};
    float mag=0, score=1;
    bool face=false, yellow=false, lowChroma=false, coloured=false, damage=false;
};

std::vector<cv::Rect> detectFaces(const cv::Mat& labProxy, cv::CascadeClassifier& face) {
    cv::Mat gray(labProxy.rows, labProxy.cols, CV_8U);
    for (int y=0;y<labProxy.rows;++y){const auto*p=labProxy.ptr<cv::Vec3f>(y);auto*g=gray.ptr<std::uint8_t>(y);for(int x=0;x<labProxy.cols;++x)g[x]=npcompat::uint8Cast(clampf(p[x][0]*2.55f,0.0f,255.0f));}
    std::vector<cv::Rect> got;
    const int minsz=std::max(24,static_cast<int>(npcompat::roundEven(std::min(gray.rows,gray.cols)*0.052)));
    face.detectMultiScale(gray,got,1.10,4,0,cv::Size(minsz,minsz));
    std::sort(got.begin(),got.end(),[](const cv::Rect&a,const cv::Rect&b){return a.area()>b.area();});
    if(got.size()>6)got.resize(6); return got;
}

bool eyeEvidence(const cv::Mat& finalProxy, cv::Rect box, cv::CascadeClassifier& eye) {
    cv::Mat gray(finalProxy.rows,finalProxy.cols,CV_8U);
    for(int y=0;y<finalProxy.rows;++y){const auto*p=finalProxy.ptr<cv::Vec3f>(y);auto*g=gray.ptr<std::uint8_t>(y);for(int x=0;x<finalProxy.cols;++x)g[x]=npcompat::uint8Cast(clampf(p[x][0]*2.55f,0.0f,255.0f));}
    const int eh=std::max(1,static_cast<int>(npcompat::roundEven(.68*box.height)));
    cv::Rect r(box.x,box.y,box.width,eh); r &= cv::Rect(0,0,gray.cols,gray.rows); if(r.area()<=0)return false;
    std::vector<cv::Rect> got; eye.detectMultiScale(gray(r),got,1.08,3,0,cv::Size(std::max(6,static_cast<int>(.10*box.width)),std::max(5,static_cast<int>(.07*box.height))));
    return !got.empty();
}

std::vector<Anchor> buildAnchors(const cv::Mat& sourceLab,const cv::Mat& baselineLab,const cv::Mat& finalLab,
                                 const std::filesystem::path& cascadeRoot,std::string& mode,
                                 bool allowRepairPlanLowChroma=false) {
    cv::Mat src=resizeProxy(sourceLab,360),base=resizeProxy(baselineLab,360),fin=resizeProxy(finalLab,360);
    cv::CascadeClassifier face,eye;
    const bool faceOk=face.load((cascadeRoot/"haarcascade_frontalface_alt2.xml").string());
    const bool eyeOk=eye.load((cascadeRoot/"haarcascade_eye.xml").string());
    std::vector<cv::Rect> boxes;
    if(faceOk){
        for(const cv::Mat* probePtr : {&fin, &src}){
            const cv::Mat& probe=*probePtr;
            for(const auto&q:detectFaces(probe,face)){
                bool dup=false;
                for(const auto&p:boxes) if(iou(q,p)>0.42){dup=true;break;}
                if(!dup) boxes.push_back(q);
            }
        }
    }
    std::sort(boxes.begin(),boxes.end(),[](const auto&a,const auto&b){return a.area()>b.area();});
    if(boxes.size()>6)boxes.resize(6);

    std::vector<Anchor> anchors;
    for(const cv::Rect&box:boxes){
        if(!eyeOk || !eyeEvidence(fin,box,eye))continue;
        auto sf=coreStats(src,box),bf=coreStats(base,box),ff=coreStats(fin,box);
        if(!ff)continue;
        if(!sf)sf=ff;
        if(!bf)bf=ff;
        const auto cs=contextStats(src,box),cb=contextStats(base,box),cf=contextStats(fin,box);
        const cv::Vec2f rs(sf->a-cs.a,sf->b-cs.b), rb(bf->a-cb.a,bf->b-cb.b),
                        rf(ff->a-cf.a,ff->b-cf.b), ctx(cf.a,cf.b);

        // Python np.hypot on float32 inputs returns float32; the scalar route then promotes that exact value.
        const float ctxMagF=hypotF32(ctx[0],ctx[1]);
        const bool strong=static_cast<double>(ctxMagF)>=10.0;
        const auto ps=plausibility(rs[0],rs[1],false,strong), pb=plausibility(rb[0],rb[1],false,strong);

        cv::Vec2f ref;
        if(pb.mag+0.25<ps.mag) ref=rb;
        else if(ps.mag+0.25<pb.mag) ref=rs;
        else ref=static_cast<float>(0.70)*rb + static_cast<float>(0.30)*rs;

        const cv::Vec2f damage=ref-rf;
        const float dmF=hypotF32(damage[0],damage[1]);
        const double dm=static_cast<double>(dmF);
        double dg=smoothstepScalar(0.6,2.5,dm)*0.90;
        const auto pv=plausibility(rf[0],rf[1],true,strong);
        if(pv.mag>0.35 && dm>0.35){
            // np.dot(float32,float32) is float32, and division by the Python scalar denominator
            // is weak-promoted back to float32 in NumPy 2.x.
            const float dot=damage.dot(pv.v);
            const float den=static_cast<float>(std::max(dm*pv.mag,1e-6));
            const float co=dot/den;
            if(co<0.0f) dg*=0.12;
        }

        const float damageScale=static_cast<float>(0.82*dg);
        const cv::Vec2f dv=damage*damageScale;
        const float pg=static_cast<float>(strong?0.36:1.02);
        cv::Vec2f vec=dv + pv.v*pg;
        cv::Vec2f relief(0,0);
        if(strong){
            const double rg=smoothstepScalar(10.0,20.0,static_cast<double>(ctxMagF))
                           * smoothstepScalar(28.0,44.0,static_cast<double>(ff->C));
            const float reliefScale=static_cast<float>(-0.27*rg);
            relief=reliefScale*ctx;
            const float rm=hypotF32(relief[0],relief[1]);
            if(static_cast<double>(rm)>4.8) relief*=static_cast<float>(4.8/static_cast<double>(rm));
            vec+=relief;
        }
        const float reliefMag=hypotF32(relief[0],relief[1]);
        if(reliefMag>=0.35f) vec*=1.00f;
        else if(pv.yellow) vec*=1.65f;
        else if(pv.lowChroma) vec*=1.35f;

        float vmF=hypotF32(vec[0],vec[1]);
        double vm=static_cast<double>(vmF);
        if(vm>8.0){ vec*=static_cast<float>(8.0/vm); vm=8.0; vmF=8.0f; }
        if(vm<1.20)continue;

        Anchor z;
        z.src=*sf; z.fin=*ff; z.ctx=ctx; z.vec=vec; z.mag=vmF; z.face=true;
        z.yellow=pv.yellow; z.lowChroma=pv.lowChroma; z.coloured=reliefMag>=0.35f;
        z.damage=hypotF32(dv[0],dv[1])>=0.45f;
        z.deltaAnchor=cv::Vec2f(ff->a-sf->a,ff->b-sf->b);
        anchors.push_back(z);
    }

    if(anchors.empty() && allowRepairPlanLowChroma && boxes.empty()){
        // RepairPlan has already made the semantic skin decision. If Haar supplies no
        // geometry, recover one coherent skin-like component and measure that component
        // directly instead of treating its bounding rectangle as a face ellipse.
        cv::Mat srcBgrF, srcBgr8, ycc;
        cv::cvtColor(src, srcBgrF, cv::COLOR_Lab2BGR);
        srcBgrF.convertTo(srcBgr8, CV_8UC3, 255.0);
        cv::cvtColor(srcBgr8, ycc, cv::COLOR_BGR2YCrCb);
        cv::Mat mask(src.size(), CV_8U, cv::Scalar(0));
        int skinCount=0;
        for(int y=0;y<src.rows;++y){
            const auto* lp=src.ptr<cv::Vec3f>(y);
            const auto* yp=ycc.ptr<cv::Vec3b>(y);
            auto* mp=mask.ptr<unsigned char>(y);
            for(int x=0;x<src.cols;++x){
                const float L=lp[x][0], a=lp[x][1], b=lp[x][2];
                const int Y=yp[x][0], Cr=yp[x][1], Cb=yp[x][2];
                const bool skin=Cr>=133 && Cr<=180 && Cb>=77 && Cb<=135 && Y>=35 &&
                                a>4.0f && a<28.0f && b>2.0f && b<32.0f && L>20.0f && L<92.0f;
                if(skin){mp[x]=255;++skinCount;}
            }
        }
        cv::Mat labels, stats, centroids;
        const int components=cv::connectedComponentsWithStats(mask,labels,stats,centroids,8,CV_32S);
        int best=-1,bestArea=0;
        for(int i=1;i<components;++i){
            const int area=stats.at<int>(i,cv::CC_STAT_AREA);
            if(area>bestArea){best=i;bestArea=area;}
        }
        const double total=static_cast<double>(std::max<std::size_t>(1,mask.total()));
        const double skinCoverage=static_cast<double>(skinCount)/total;
        const double componentCoverage=static_cast<double>(bestArea)/total;
        const double coherence=static_cast<double>(bestArea)/std::max(1,skinCount);
        if(best>0 && skinCoverage>=0.04 && componentCoverage>=0.02 && coherence>=0.40){
            const int x0=stats.at<int>(best,cv::CC_STAT_LEFT), y0=stats.at<int>(best,cv::CC_STAT_TOP);
            const int bw=stats.at<int>(best,cv::CC_STAT_WIDTH), bh=stats.at<int>(best,cv::CC_STAT_HEIGHT);
            const double bboxRatio=static_cast<double>(bw)*bh/total;
            const double cx=centroids.at<double>(best,0)/std::max(1,src.cols);
            const double cy=centroids.at<double>(best,1)/std::max(1,src.rows);
            if(bboxRatio<=0.35 && cx>=0.10 && cx<=0.90 && cy>=0.08 && cy<=0.95){
                std::vector<float> sL,sA,sB,fL,fA,fB;
                sL.reserve(bestArea);sA.reserve(bestArea);sB.reserve(bestArea);
                fL.reserve(bestArea);fA.reserve(bestArea);fB.reserve(bestArea);
                for(int y=0;y<labels.rows;++y){
                    const int* lr=labels.ptr<int>(y);
                    const auto* sr=src.ptr<cv::Vec3f>(y);
                    const auto* fr=fin.ptr<cv::Vec3f>(y);
                    for(int x=0;x<labels.cols;++x) if(lr[x]==best){
                        sL.push_back(sr[x][0]);sA.push_back(sr[x][1]);sB.push_back(sr[x][2]);
                        fL.push_back(fr[x][0]);fA.push_back(fr[x][1]);fB.push_back(fr[x][2]);
                    }
                }
                if(sA.size()>=80){
                    CoreStats ss,ff;
                    ss.L=npcompat::median(sL);ss.a=npcompat::median(sA);ss.b=npcompat::median(sB);ss.C=hypotF32(ss.a,ss.b);
                    ff.L=npcompat::median(fL);ff.a=npcompat::median(fA);ff.b=npcompat::median(fB);ff.C=hypotF32(ff.a,ff.b);
                    std::vector<float> sda(sA.size()),sdb(sB.size()),fda(fA.size()),fdb(fB.size());
                    for(std::size_t i=0;i<sA.size();++i){
                        sda[i]=std::abs(sA[i]-ss.a);sdb[i]=std::abs(sB[i]-ss.b);
                        fda[i]=std::abs(fA[i]-ff.a);fdb[i]=std::abs(fB[i]-ff.b);
                    }
                    ss.madA=static_cast<double>(npcompat::median(sda))+0.20;ss.madB=static_cast<double>(npcompat::median(sdb))+0.20;
                    ff.madA=static_cast<double>(npcompat::median(fda))+0.20;ff.madB=static_cast<double>(npcompat::median(fdb))+0.20;

                    const int pad=std::max(4,static_cast<int>(npcompat::roundEven(0.25*std::max(bw,bh))));
                    const int rx0=std::max(0,x0-pad), ry0=std::max(0,y0-pad);
                    const int rx1=std::min(fin.cols,x0+bw+pad), ry1=std::min(fin.rows,y0+bh+pad);
                    std::vector<float> ca,cb;
                    ca.reserve(static_cast<std::size_t>((rx1-rx0)*(ry1-ry0)));
                    cb.reserve(ca.capacity());
                    for(int y=ry0;y<ry1;++y){
                        const auto* fr=fin.ptr<cv::Vec3f>(y);
                        for(int x=rx0;x<rx1;++x){
                            if(x>=x0 && x<x0+bw && y>=y0 && y<y0+bh)continue;
                            ca.push_back(fr[x][1]);cb.push_back(fr[x][2]);
                        }
                    }
                    if(!ca.empty()){
                        const cv::Vec2f ctx(npcompat::median(ca),npcompat::median(cb));
                        const float ctxMag=hypotF32(ctx[0],ctx[1]);
                        const double a=static_cast<double>(ff.a-ctx[0]), b=static_cast<double>(ff.b-ctx[1]);
                        const double C=std::hypot(a,b);
                        if(static_cast<double>(ctxMag)<10.0 && a>3.0 && b>2.0 && C>=3.5 && C<8.0){
                            const double gate=smoothstepScalar(3.5,5.5,C)*(1.0-smoothstepScalar(8.0,10.0,C));
                            const double need=std::min(3.0,0.25*C)*gate;
                            if(need>1e-4){
                                cv::Vec2f vec(static_cast<float>(need*a/C),static_cast<float>(need*b/C));
                                vec*=1.35f;
                                float vmF=hypotF32(vec[0],vec[1]);
                                if(vmF>3.0f){vec*=3.0f/vmF;vmF=3.0f;}
                                if(vmF>=1.20f){
                                    Anchor z;
                                    z.src=ss;z.fin=ff;z.ctx=ctx;z.vec=vec;z.mag=vmF;z.face=true;
                                    z.lowChroma=true;z.score=static_cast<float>(gate);
                                    z.deltaAnchor=cv::Vec2f(ff.a-ss.a,ff.b-ss.b);
                                    anchors.push_back(z);
                                }
                            }
                        }
                    }
                }
            }
        }
    }

    if(anchors.empty() && allowRepairPlanLowChroma){
        // RepairPlan-authorized fallback only. Legacy Skin V13 remains unchanged unless
        // the single RepairPlan authority admits a validated skin route and standard anchors found nothing.
        for(const cv::Rect& box:boxes){
            auto sf=coreStats(src,box), bf=coreStats(base,box), ff=coreStats(fin,box);
            if(!ff)continue;
            if(!sf)sf=ff;
            if(!bf)bf=ff;
            const auto cs=contextStats(src,box), cb=contextStats(base,box), cf=contextStats(fin,box);
            const cv::Vec2f rf(ff->a-cf.a,ff->b-cf.b), ctx(cf.a,cf.b);
            const float ctxMagF=hypotF32(ctx[0],ctx[1]);
            if(static_cast<double>(ctxMagF)>=10.0)continue;
            const double a=static_cast<double>(rf[0]), b=static_cast<double>(rf[1]);
            const double C=std::hypot(a,b);
            if(a<=3.0 || b<=2.0 || C<3.5 || C>=8.0)continue;
            const double gate=smoothstepScalar(3.5,5.5,C)*(1.0-smoothstepScalar(8.0,10.0,C));
            const double need=std::min(3.0,0.25*C)*gate;
            if(need<=1e-4 || C<=1e-5)continue;
            cv::Vec2f vec(static_cast<float>(need*a/C),static_cast<float>(need*b/C));
            vec*=1.35f;
            float vmF=hypotF32(vec[0],vec[1]);
            if(vmF<1.20f)continue;
            if(vmF>3.0f){vec*=3.0f/vmF;vmF=3.0f;}
            Anchor z;
            z.src=*sf; z.fin=*ff; z.ctx=ctx; z.vec=vec; z.mag=vmF; z.face=true;
            z.lowChroma=true; z.score=static_cast<float>(gate);
            z.deltaAnchor=cv::Vec2f(ff->a-sf->a,ff->b-sf->b);
            anchors.push_back(z);
            break;
        }
    }

    if(anchors.empty()){
        const cv::Mat ss=broadSupport(src),sb=broadSupport(base),sfm=broadSupport(fin);
        cv::Mat sb92=sb*.92f, sf92=sfm*.92f, cand;
        cv::max(ss,sb92,cand); cv::max(cand,sf92,cand);
        double sw=0.0; cv::Vec3d gs(0,0,0),gb(0,0,0),gf(0,0,0); int n=0;
        for(int y=0;y<cand.rows;++y){
            const float*w=cand.ptr<float>(y); const auto*a=src.ptr<cv::Vec3f>(y),*b=base.ptr<cv::Vec3f>(y),*f=fin.ptr<cv::Vec3f>(y);
            for(int x=0;x<cand.cols;++x) if(w[x]>.16f){
                const double ww=static_cast<double>(w[x]); sw+=ww;
                gs+=cv::Vec3d(a[x][0],a[x][1],a[x][2])*ww;
                gb+=cv::Vec3d(b[x][0],b[x][1],b[x][2])*ww;
                gf+=cv::Vec3d(f[x][0],f[x][1],f[x][2])*ww; ++n;
            }
        }
        if(n>=std::max(80,static_cast<int>(0.001*static_cast<double>(cand.total()))) && sw>0.0){
            const double denom=sw+1e-12; // Python _ws adds 1e-12 before dividing.
            gs/=denom; gb/=denom; gf/=denom;
            const auto cs=contextStats(src,std::nullopt), cb=contextStats(base,std::nullopt), cf=contextStats(fin,std::nullopt);
            const cv::Vec2f rs(static_cast<float>(gs[1])-cs.a,static_cast<float>(gs[2])-cs.b),
                            rb(static_cast<float>(gb[1])-cb.a,static_cast<float>(gb[2])-cb.b),
                            rf(static_cast<float>(gf[1])-cf.a,static_cast<float>(gf[2])-cf.b);
            const cv::Vec2f ref=0.55f*rb+0.45f*rs;
            const cv::Vec2f dv=ref-rf;
            const float dmF=hypotF32(dv[0],dv[1]);
            const double dm=static_cast<double>(dmF);
            const double dg=smoothstepScalar(1.15,3.4,dm)*0.46;
            const cv::Vec2f vec=dv*static_cast<float>(dg);
            const float vmF=hypotF32(vec[0],vec[1]);
            const double vm=static_cast<double>(vmF);
            if(vm>=1.65 && dm>=2.4 && dg>=0.16){
                Anchor z;
                z.src.a=static_cast<float>(gs[1]); z.src.b=static_cast<float>(gs[2]); z.src.L=static_cast<float>(gs[0]);
                z.fin.a=static_cast<float>(gf[1]); z.fin.b=static_cast<float>(gf[2]); z.fin.L=static_cast<float>(gf[0]);
                z.ctx=cv::Vec2f(cf.a,cf.b); z.vec=vec; z.mag=vmF; z.score=static_cast<float>(dg); z.face=false;
                z.deltaAnchor=cv::Vec2f(z.fin.a-z.src.a,z.fin.b-z.src.b);
                anchors.push_back(z);
            }
        }
    }

    mode="none";
    for(const auto&z:anchors){
        if(z.coloured){mode="colored_light_relief";break;}
        if(z.yellow)mode="yellow_plausibility";
        else if(z.lowChroma&&mode=="none")mode="low_chroma_plausibility";
        else if(z.face&&z.damage&&mode=="none")mode="process_damage";
        else if(!z.face&&mode=="none")mode="process_damage_generic";
    }
    return anchors;
}

float familySimilarity(const cv::Vec3f& s,const cv::Vec3f& f,const Anchor& z) {
    const double swd = std::max(7.0, std::min(13.5, 5.8 + 1.3 * std::max(z.src.madA, z.src.madB)));
    const double fwd = std::max(7.0, std::min(13.5, 5.8 + 1.3 * std::max(z.fin.madA, z.fin.madB)));
    const float sw0 = static_cast<float>(0.50 * swd), sw1 = static_cast<float>(1.05 * swd);
    const float fw0 = static_cast<float>(0.50 * fwd), fw1 = static_cast<float>(1.05 * fwd);
    const float ds=sqrtMagF32(s[1]-z.src.a,s[2]-z.src.b), df=sqrtMagF32(f[1]-z.fin.a,f[2]-z.fin.b);
    const float ss=1.0f-smoothstep(sw0,sw1,ds), fs=1.0f-smoothstep(fw0,fw1,df);
    return std::max(0.72f*ss,fs);
}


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
                const float C = sqrtMagF32(a, b);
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
                const double sw = std::max(7.0, std::min(13.5, 5.8 + 1.3 * std::max(z.src.madA, z.src.madB)));
                const double fw = std::max(7.0, std::min(13.5, 5.8 + 1.3 * std::max(z.fin.madA, z.fin.madB)));
                const float ds2 = (sa-z.src.a)*(sa-z.src.a) + (sb-z.src.b)*(sb-z.src.b);
                const float df2 = (fa-z.fin.a)*(fa-z.fin.a) + (fb-z.fin.b)*(fb-z.fin.b);
                const float sw2 = static_cast<float>((1.18*sw)*(1.18*sw));
                const float fw2 = static_cast<float>((1.18*fw)*(1.18*fw));
                bool fam = ds2 < sw2 || df2 < fw2;
                if (hypotF32(z.ctx[0], z.ctx[1]) >= 10.0f) {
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
    return total > 0 && static_cast<double>(good) / static_cast<double>(total) >= 0.18;
}

struct Fields { cv::Mat sup, va, vb, material; };
Fields rawFields(const cv::Mat& src, const cv::Mat& fin, const std::vector<Anchor>& anchors) {
    Fields o;
    o.sup = cv::Mat::zeros(fin.size(), CV_32F);
    o.va = cv::Mat::zeros(fin.size(), CV_32F);
    o.vb = cv::Mat::zeros(fin.size(), CV_32F);
    cv::Mat ss = broadSupport(src), sf = broadSupport(fin), ss90 = ss * 0.90f, sf90 = sf * 0.90f;
    cv::Mat material;
    cv::max(ss90, sf90, material);
    o.material = material.clone(); // Python matall starts as a copy; per-anchor ev always starts from immutable material.
    cv::Mat sumw = cv::Mat::zeros(fin.size(), CV_32F), suma = sumw.clone(), sumb = sumw.clone();

    for (const auto& z : anchors) {
        cv::Mat evidence;
        if (hypotF32(z.ctx[0], z.ctx[1]) >= 10.0f) {
            cv::Mat comp = broadSupportFromAb(fin, z.ctx[0], z.ctx[1]);
            cv::Mat comp86 = comp * 0.86f;
            // Python `ev=np.maximum(material, ...)` creates a new array. A shallow cv::Mat
            // alias here would mutate immutable `material` and leak one anchor into the next.
            cv::max(material, comp86, evidence);
            cv::max(o.material, comp86, o.material);
        } else {
            evidence = material;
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
                    const float td = sqrtMagF32((f[x][1]-s[x][1])-z.deltaAnchor[0], (f[x][2]-s[x][2])-z.deltaAnchor[1]);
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

cv::Mat edgeFade(cv::Size sz,bool top,bool bottom,bool left,bool right){
    cv::Mat f(sz,CV_32F,cv::Scalar(1));
    const int n=std::min(18,sz.height),m=std::min(18,sz.width);
    for(int y=0;y<sz.height;++y){
        float*row=f.ptr<float>(y);float vy=1.0f;
        if(top&&y<n)vy*=n<=1?0.0f:static_cast<float>(static_cast<double>(y)/static_cast<double>(n-1));
        if(bottom&&y>=sz.height-n)vy*=n<=1?0.0f:static_cast<float>(static_cast<double>(sz.height-1-y)/static_cast<double>(n-1));
        for(int x=0;x<sz.width;++x){
            float vx=1.0f;
            if(left&&x<m)vx*=m<=1?0.0f:static_cast<float>(static_cast<double>(x)/static_cast<double>(m-1));
            if(right&&x>=sz.width-m)vx*=m<=1?0.0f:static_cast<float>(static_cast<double>(sz.width-1-x)/static_cast<double>(m-1));
            row[x]=vy*vx;
        }
    }
    return f;
}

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
                           const std::vector<Anchor>& anchors, const std::string& mode,
                           std::vector<SkinEdit>* editsOut=nullptr) {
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
            cv::Mat weightedA(q.va.size(), CV_32F), weightedB(q.vb.size(), CV_32F);
            for (int y = 0; y < q.sup.rows; ++y) {
                const float* va = q.va.ptr<float>(y);
                const float* vb = q.vb.ptr<float>(y);
                const float* sup = q.sup.ptr<float>(y);
                float* wa = weightedA.ptr<float>(y);
                float* wb = weightedB.ptr<float>(y);
                for (int x = 0; x < q.sup.cols; ++x) {
                    // Match NumPy float32 pointwise multiply before OpenCV GaussianBlur.
                    wa[x] = va[x] * sup[x];
                    wb[x] = vb[x] * sup[x];
                }
            }
            cv::Mat numa, numb, den;
            cv::GaussianBlur(weightedA, numa, cv::Size(), 1.35);
            cv::GaussianBlur(weightedB, numb, cv::Size(), 1.35);
            cv::GaussianBlur(q.sup, den, cv::Size(), 1.35);
            cv::Mat da(q.sup.size(), CV_32F), db(q.sup.size(), CV_32F);
            for (int y = 0; y < q.sup.rows; ++y) {
                const float* na = numa.ptr<float>(y);
                const float* nb = numb.ptr<float>(y);
                const float* dd = den.ptr<float>(y);
                const float* sup = q.sup.ptr<float>(y);
                float* ar = da.ptr<float>(y);
                float* br = db.ptr<float>(y);
                for (int x = 0; x < q.sup.cols; ++x) {
                    // Python: den = blur(sup) + np.float32(1e-6); (num/den) * sup.
                    const float denom = dd[x] + 1.0e-6f;
                    ar[x] = (na[x] / denom) * sup[x];
                    br[x] = (nb[x] / denom) * sup[x];
                }
            }
            cv::Mat mag(da.size(), CV_32F);
            for (int y = 0; y < da.rows; ++y) {
                const float* ar = da.ptr<float>(y);
                const float* br = db.ptr<float>(y);
                float* mr = mag.ptr<float>(y);
                for (int x = 0; x < da.cols; ++x) mr[x] = sqrtMagF32(ar[x], br[x]);
            }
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
                for (int x = 0; x < da.cols; ++x) if (sr[x] > 0.42f) vals.push_back(sqrtMagF32(ar[x], br[x]));
            }
            const float p90 = vals.empty() ? 0.0f : npcompat::percentile(vals, 90);
            if (p90 < 0.70f) continue;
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
        cv::Mat mag(e.da.size(), CV_32F), mask;
        for (int y = 0; y < e.da.rows; ++y) {
            const float* ar = e.da.ptr<float>(y);
            const float* br = e.db.ptr<float>(y);
            float* mr = mag.ptr<float>(y);
            for (int x = 0; x < e.da.cols; ++x) mr[x] = sqrtMagF32(ar[x], br[x]);
        }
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

    st.p90 = coreVals.empty()?0.0f:npcompat::percentile(coreVals, 90);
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

    if(editsOut){
        *editsOut=edits;
    }else{
        for (const auto& e : edits) {
            cv::Mat roi = final(e.rect);
            for (int y = 0; y < roi.rows; ++y) {
                auto* p = roi.ptr<cv::Vec3f>(y);
                const float* ar = e.da.ptr<float>(y), *br = e.db.ptr<float>(y);
                const unsigned char* mr = e.mask.ptr<unsigned char>(y);
                for (int x = 0; x < roi.cols; ++x) {
                    if (!mr[x]) continue;
                    p[x][1] += ar[x]; p[x][2] += br[x];
                }
            }
        }
    }
    st.cov = static_cast<float>(activePixels) / static_cast<float>(std::max(1, H * W));
    return st;
}


void commitSkinUnionBbox(cv::Mat& resultRgb,cv::Mat& resultLab,const std::vector<SkinEdit>& edits){
    if(edits.empty())return;cv::Rect bbox;
    for(const auto&e:edits){if(cv::countNonZero(e.mask)<=0)continue;bbox=bbox.area()>0?(bbox|e.rect):e.rect;}
    bbox &= cv::Rect(0,0,resultLab.cols,resultLab.rows);if(bbox.area()<=0)return;
    cv::Mat work=resultLab(bbox).clone();cv::Mat unionMask(bbox.size(),CV_8U,cv::Scalar(0));
    for(const auto&e:edits){cv::Rect r=e.rect & bbox;if(r.area()<=0)continue;const cv::Rect srcR(r.x-e.rect.x,r.y-e.rect.y,r.width,r.height),dstR(r.x-bbox.x,r.y-bbox.y,r.width,r.height);cv::Mat wr=work(dstR),ur=unionMask(dstR);const cv::Mat da=e.da(srcR),db=e.db(srcR),mask=e.mask(srcR);for(int y=0;y<r.height;++y){cv::Vec3f*wp=wr.ptr<cv::Vec3f>(y);unsigned char*up=ur.ptr<unsigned char>(y);const float*ap=da.ptr<float>(y),*bp=db.ptr<float>(y);const unsigned char*mp=mask.ptr<unsigned char>(y);for(int x=0;x<r.width;++x)if(mp[x]){wp[x][1]+=ap[x];wp[x][2]+=bp[x];up[x]=255;}}}
    cv::Mat rr;cv::cvtColor(work,rr,cv::COLOR_Lab2RGB);cv::min(rr,1.0,rr);cv::max(rr,0.0,rr);
    cv::Mat rgbR=resultRgb(bbox),labR=resultLab(bbox);for(int y=0;y<bbox.height;++y){cv::Vec3f*rp=rgbR.ptr<cv::Vec3f>(y),*lp=labR.ptr<cv::Vec3f>(y);const cv::Vec3f*np=rr.ptr<cv::Vec3f>(y),*wp=work.ptr<cv::Vec3f>(y);const unsigned char*mp=unionMask.ptr<unsigned char>(y);for(int x=0;x<bbox.width;++x)if(mp[x]){rp[x]=np[x];lp[x][1]=wp[x][1];lp[x][2]=wp[x][2];}}
}

bool applyV93Residual(const cv::Mat& baseline, cv::Mat& cur, const ColorAnalysis& c) {
    if (!c.quality10_exact_skin_fallback || c.branch != "global_cast") return false;
    const double angle = std::fmod(static_cast<double>(c.global_angle) + 360.0, 360.0);
    const double warmDist = std::abs(std::fmod(angle - 55.0 + 540.0, 360.0) - 180.0);
    const double route = (1.0-smoothstepScalar(48.0,68.0,warmDist))
                       * smoothstepScalar(0.68,0.92,static_cast<double>(c.severe_cast_score))
                       * smoothstepScalar(0.72,0.90,static_cast<double>(c.global_cast_conf));
    if (route <= 1e-5) return false;

    double sm=0.0,nm=0.0,skinBaseA=0.0,skinCurA=0.0,neuBaseA=0.0,neuCurA=0.0;
    std::vector<float> removed;
    removed.reserve(baseline.total()/8 + 8);
    cv::Mat support(baseline.size(),CV_32F);
    for(int y=0;y<baseline.rows;++y){
        const auto* b=baseline.ptr<cv::Vec3f>(y); const auto* q=cur.ptr<cv::Vec3f>(y); float* s=support.ptr<float>(y);
        for(int x=0;x<baseline.cols;++x){
            const float C=std::sqrt(b[x][1]*b[x][1]+b[x][2]*b[x][2]);
            float H=std::atan2(b[x][2],b[x][1]) * 57.29577951308232f;
            H=std::fmod(H,360.0f); if(H<0.0f)H+=360.0f;
            const float w=clampf(smoothstep(4,16,H)*(1-smoothstep(76,98,H))
                *smoothstep(1.2f,4.8f,b[x][1])*(1-smoothstep(19,29,b[x][1]))
                *smoothstep(2.5f,7.5f,b[x][2])*(1-smoothstep(28,42,b[x][2]))
                *smoothstep(6,12,C)*(1-smoothstep(30,44,C))
                *smoothstep(24,38,b[x][0])*(1-smoothstep(89,97,b[x][0])),0,1);
            s[x]=w;
            if(w>.12f){const float da=b[x][1]-q[x][1],db=b[x][2]-q[x][2];removed.push_back(std::sqrt(da*da+db*db));}
            sm+=static_cast<double>(w); skinBaseA+=static_cast<double>(b[x][1]*w); skinCurA+=static_cast<double>(q[x][1]*w);
            const float neutral=smoothstep(20,35,b[x][0])*(1-smoothstep(85,95,b[x][0]))*(1-smoothstep(4,12,C));
            nm+=static_cast<double>(neutral); neuBaseA+=static_cast<double>(b[x][1]*neutral); neuCurA+=static_cast<double>(q[x][1]*neutral);
        }
    }
    const float cov=static_cast<float>(removed.size())/static_cast<float>(std::max<std::size_t>(1,baseline.total()));
    float supportMax=0.0f; double supportSum=0.0; for(int y=0;y<support.rows;++y){const float*p=support.ptr<float>(y);for(int x=0;x<support.cols;++x){supportMax=std::max(supportMax,p[x]);supportSum+=p[x];}}
    if(cov<0.0010f || supportMax<0.05f || sm<=1e-6 || removed.empty()) return false;
    const float p80=npcompat::percentile(removed,80.0);
    const double neutralMean=nm/static_cast<double>(std::max<std::size_t>(1,baseline.total()));
    const double rel=nm>1e-6?((skinBaseA/sm-neuBaseA/nm)-(skinCurA/sm-neuCurA/nm)):0.0;
    const double evidence=smoothstepScalar(.025,.080,neutralMean)*smoothstepScalar(.65,1.35,rel);
    const double strengthD=std::max(0.0,std::min(.72,.72*route*smoothstepScalar(.65,2.2,static_cast<double>(p80))*evidence));
    if(strengthD<.03)return false;
    const float strength=static_cast<float>(strengthD);
    for(int y=0;y<cur.rows;++y){
        auto*q=cur.ptr<cv::Vec3f>(y); const auto*b=baseline.ptr<cv::Vec3f>(y); const float*s=support.ptr<float>(y);
        for(int x=0;x<cur.cols;++x){
            float da=(b[x][1]-q[x][1])*s[x]*strength, db=(b[x][2]-q[x][2])*s[x]*strength;
            const float m=std::sqrt(da*da+db*db); const float sc=std::min(1.0f,3.2f/std::max(m,1e-6f)); da*=sc;db*=sc;
            q[x][1]+=da;q[x][2]+=db;
        }
    }
    return true;
}


} // namespace

SkinV13Meta applySkinV13(const cv::Mat& source_lab,
                         const cv::Mat& baseline_lab,
                         cv::Mat& result_lab,
                         const ColorAnalysis& color,
                         const std::filesystem::path& cascade_root) {
    SkinV13Meta meta;
    if (source_lab.empty() || baseline_lab.empty() || result_lab.empty()
        || source_lab.type() != CV_32FC3 || baseline_lab.type() != CV_32FC3 || result_lab.type() != CV_32FC3) {
        return meta;
    }
    // Python formal runner owns V93 before Skin V4's stage-0 probe.
    meta.residual_active = applyV93Residual(baseline_lab, result_lab, color);
    float s0 = 0.0f;
    if (!stage0(result_lab, color, s0)) {
        meta.mode = meta.residual_active ? "v93_residual" : "none";
        return meta;
    }

    std::string mode;
    const auto anchors = buildAnchors(source_lab, baseline_lab, result_lab, cascade_root, mode, false);
    const auto st = applySkinV4(source_lab, baseline_lab, result_lab, anchors, mode);
    meta.active = st.cov > 0.0f;
    meta.mode = meta.active ? st.mode : (meta.residual_active ? "v93_residual" : "none");
    meta.coverage = st.cov;
    meta.max_dab = st.max;
    meta.anchors = st.anchors;
    return meta;
}

SkinV13Meta applySkinV13Rgb(const cv::Mat& source_lab,
                            const cv::Mat& baseline_lab,
                            cv::Mat& result_rgb,
                            const ColorAnalysis& color,
                            const std::filesystem::path& cascade_root,
                            const std::filesystem::path& checkpoint_dir,
                            bool allow_repair_plan_low_chroma) {
    SkinV13Meta meta;
    if (source_lab.empty() || baseline_lab.empty() || result_rgb.empty() || result_rgb.type() != CV_32FC3) {
        return meta;
    }

    cv::Mat result_lab;
    cv::cvtColor(result_rgb, result_lab, cv::COLOR_RGB2Lab);

    // Frozen V13 applies the post-ExactSkin V93 owner before Skin V4 performs
    // its own stage-0 likely-skin/cast probe. Do not let the Skin probe gate V93.
    meta.residual_active = applyV93Residual(baseline_lab, result_lab, color);
    if (meta.residual_active) {
        // V13 materializes an RGB checkpoint after V93 and re-enters Lab before Skin V4.
        cv::cvtColor(result_lab, result_rgb, cv::COLOR_Lab2RGB);
        cv::min(result_rgb, 1.0, result_rgb);
        cv::max(result_rgb, 0.0, result_rgb);
        cv::cvtColor(result_rgb, result_lab, cv::COLOR_RGB2Lab);
    }
    parity::emit(checkpoint_dir, "10_v93_rgb", result_rgb);

    float s0 = 0.0f;
    if (!stage0(result_lab, color, s0)) {
        meta.mode = meta.residual_active ? "v93_residual" : "none";
        parity::emit(checkpoint_dir, "11_skin_v4_rgb", result_rgb);
        return meta;
    }

    std::string mode;
    const auto anchors = buildAnchors(source_lab, baseline_lab, result_lab, cascade_root, mode, allow_repair_plan_low_chroma);
    std::vector<SkinEdit> edits;
    const auto st = applySkinV4(source_lab, baseline_lab, result_lab, anchors, mode, &edits);
    if (st.cov > 0.0f && !edits.empty()) {
        commitSkinUnionBbox(result_rgb, result_lab, edits);
    }
    parity::emit(checkpoint_dir, "11_skin_v4_rgb", result_rgb);

    meta.active = st.cov > 0.0f;
    meta.mode = meta.active ? st.mode : (meta.residual_active ? "v93_residual" : "none");
    meta.coverage = st.cov;
    meta.max_dab = st.max;
    meta.anchors = st.anchors;
    return meta;
}

} // namespace restore
