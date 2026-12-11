#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <vector>
#include <utility>

namespace fasticc::annotation_raster {

// Pixel coordinates are integer centres. All visitors emit inclusive spans
// and return true only when their consumer asks to stop.
struct Clip {
    int left, top, right, bottom;
    bool Empty() const noexcept { return left > right || top > bottom; }
};

inline Clip ImageClip(std::uint32_t width, std::uint32_t height) noexcept {
    if (!width || !height || width > static_cast<std::uint32_t>((std::numeric_limits<int>::max)()) ||
        height > static_cast<std::uint32_t>((std::numeric_limits<int>::max)())) return {0,0,-1,-1};
    return {0,0,static_cast<int>(width)-1,static_cast<int>(height)-1};
}
inline Clip Intersect(Clip a, Clip b) noexcept {
    return {(std::max)(a.left,b.left),(std::max)(a.top,b.top),
        (std::min)(a.right,b.right),(std::min)(a.bottom,b.bottom)};
}
struct XY { float x,y; };
template<class Point> XY ToPixel(Point p, std::uint32_t w, std::uint32_t h) noexcept {
    return {static_cast<float>(w-1u)*std::clamp(p.u,0.0f,1.0f),
            static_cast<float>(h-1u)*std::clamp(p.v,0.0f,1.0f)};
}
template<class Point> bool Finite(const std::vector<Point>& p) noexcept {
    return std::all_of(p.begin(),p.end(),[](const auto& q){return std::isfinite(q.u)&&std::isfinite(q.v);});
}
inline float BrushRadius(float normalized, std::uint32_t w, std::uint32_t h) noexcept {
    return (std::max)(0.5f,(std::isfinite(normalized)?std::clamp(normalized,0.0f,0.25f):0.025f) *
        static_cast<float>((std::min)(w,h)));
}

// Existing EditRecipe Redact operations use the original quantized stamp
// radius and sampling interval. Annotation objects intentionally support a
// fractional radius and a single-pixel dot; do not change either contract.
inline float LegacyBrushRadiusUnrounded(float normalized,std::uint32_t w,std::uint32_t h) noexcept {
    return (std::isfinite(normalized)?std::clamp(normalized,0.002f,0.25f):0.025f) *
        static_cast<float>((std::min)(w,h));
}
template<class Point,class Visit>
bool Rectangle(const std::vector<Point>& points,std::uint32_t w,std::uint32_t h,Clip clip,Visit&& visit) {
    clip=Intersect(clip,ImageClip(w,h));
    if (clip.Empty()||points.size()<2u||!Finite(points)) return false;
    const auto a=ToPixel(points[0],w,h),b=ToPixel(points[1],w,h);
    clip=Intersect(clip,{static_cast<int>(std::floor((std::min)(a.x,b.x))),
        static_cast<int>(std::floor((std::min)(a.y,b.y))),
        static_cast<int>(std::ceil((std::max)(a.x,b.x))),
        static_cast<int>(std::ceil((std::max)(a.y,b.y)))});
    if (clip.Empty()) return false;
    for (int y=clip.top;y<=clip.bottom;++y) if (visit(y,clip.left,clip.right)) return true;
    return false;
}

template<class Point,class Visit>
bool Lasso(const std::vector<Point>& points,std::uint32_t w,std::uint32_t h,Clip clip,Visit&& visit) {
    clip=Intersect(clip,ImageClip(w,h));
    if (clip.Empty()||points.size()<3u||!Finite(points)) return false;
    std::vector<XY> p; p.reserve(points.size());
    float minY=static_cast<float>(h),maxY=0;
    float minX=static_cast<float>(w),maxX=0;
    for (auto q:points) {
        const auto z=ToPixel(q,w,h); p.push_back(z);
        minY=(std::min)(minY,z.y);maxY=(std::max)(maxY,z.y);
        minX=(std::min)(minX,z.x);maxX=(std::max)(maxX,z.x);
    }
    clip=Intersect(clip,{static_cast<int>(std::floor(minX)),static_cast<int>(std::floor(minY)),
        static_cast<int>(std::ceil(maxX)),static_cast<int>(std::ceil(maxY))});
    if (clip.Empty()) return false;
    std::vector<float> intersections; intersections.reserve(p.size());
    for (int y=clip.top;y<=clip.bottom;++y) {
        intersections.clear();const float scan=static_cast<float>(y)+0.5f;
        for (std::size_t i=0;i<p.size();++i) {
            const auto a=p[i],b=p[(i+1u)%p.size()];
            if ((a.y<=scan&&b.y>scan)||(b.y<=scan&&a.y>scan)) {
                const float t=(scan-a.y)/(b.y-a.y);
                intersections.push_back(a.x+(b.x-a.x)*t);
            }
        }
        std::sort(intersections.begin(),intersections.end());
        for (std::size_t i=0;i+1u<intersections.size();i+=2u) {
            const int l=(std::max)(clip.left,static_cast<int>(std::ceil(intersections[i])));
            const int r=(std::min)(clip.right,static_cast<int>(std::floor(intersections[i+1u])));
            if (l<=r&&visit(y,l,r)) return true;
        }
    }
    return false;
}

template<class Point,class Visit>
bool Brush(const std::vector<Point>& points,std::uint32_t w,std::uint32_t h,
    float normalized,Clip clip,Visit&& visit,bool legacy=false) {
    const auto whole=ImageClip(w,h);
    clip=Intersect(clip,whole);
    if (clip.Empty()||points.empty()||!Finite(points)) return false;
    const float unrounded=legacy?LegacyBrushRadiusUnrounded(normalized,w,h):BrushRadius(normalized,w,h);
    const float rf=legacy?static_cast<float>((std::max)(2l,std::lround(unrounded))):unrounded;
    const int r=static_cast<int>(std::floor(rf));
    const double rr=static_cast<double>(rf)*rf;
    const bool full=clip.left==whole.left&&clip.top==whole.top&&clip.right==whole.right&&clip.bottom==whole.bottom;
    // Legacy recipes used sqrt(float(integer radius squared - dy squared)).
    // Its rounding at large integer radii is observable in historical pixels.
    // Keep the Annotation fractional-radius calculation in double precision.
    const auto halfWidth=[&](int dy) {
        const double remaining=(std::max)(0.0,rr-static_cast<double>(dy)*dy);
        return legacy ? static_cast<int>(std::floor(std::sqrt(static_cast<float>(remaining)))) :
            static_cast<int>(std::floor(std::sqrt(remaining)));
    };
    std::vector<int> half;
    if (full) {
        half.resize(static_cast<std::size_t>(r)+1u);
        for (int dy=0;dy<=r;++dy) half[static_cast<std::size_t>(dy)]=halfWidth(dy);
    }
    int lastX=-1,lastY=-1;
    const auto stamp=[&](float x,float y) {
        const int cx=static_cast<int>(std::lround(x)),cy=static_cast<int>(std::lround(y));
        if (cx==lastX&&cy==lastY) return false;
        lastX=cx;lastY=cy;
        if (static_cast<double>(cx)+r<clip.left||static_cast<double>(cx)-r>clip.right) return false;
        const int top=(std::max)(clip.top,cy-r),bottom=(std::min)(clip.bottom,cy+r);
        for (int yy=top;yy<=bottom;++yy) {
            const int dy=std::abs(yy-cy);
            const int dx=full?half[static_cast<std::size_t>(dy)]:halfWidth(dy);
            const int l=(std::max)(clip.left,cx-dx),right=(std::min)(clip.right,cx+dx);
            if (l<=right&&visit(yy,l,right)) return true;
        }
        return false;
    };
    auto prev=ToPixel(points.front(),w,h);
    if (stamp(prev.x,prev.y)) return true;
    for (std::size_t i=1;i<points.size();++i) {
        const auto q=ToPixel(points[i],w,h);
        const float dx=q.x-prev.x,dy=q.y-prev.y;
        const int steps=(std::max)(1,static_cast<int>(std::ceil(std::sqrt(dx*dx+dy*dy)/(std::max)(legacy?1.0f:0.5f,unrounded*0.45f))));
        int first=1,last=steps;
        if (!full) {
            // Restrict the original sampling indices (do not re-sample clipped
            // endpoints). The extra two pixels/indices bound rounding error.
            double lo=0,hi=1;
            const double pad=static_cast<double>(r)+2.0;
            const auto axis=[&](float a,float d,int low,int high) {
                if (d==0) return a>=low-pad&&a<=high+pad;
                double t0=(low-pad-a)/d,t1=(high+pad-a)/d;
                if (t0>t1) std::swap(t0,t1);
                lo=(std::max)(lo,t0);hi=(std::min)(hi,t1);
                return lo<=hi;
            };
            if (!axis(prev.x,dx,clip.left,clip.right)||!axis(prev.y,dy,clip.top,clip.bottom)) {
                prev=q;continue;
            }
            first=(std::max)(1,static_cast<int>(std::ceil(lo*steps))-2);
            last=(std::min)(steps,static_cast<int>(std::floor(hi*steps))+2);
        }
        for (int j=first;j<=last;++j) {
            const float t=static_cast<float>(j)/static_cast<float>(steps);
            if (stamp(prev.x+dx*t,prev.y+dy*t)) return true;
        }
        prev=q;
    }
    return false;
}

enum class Shape { Rectangle,Lasso,Brush };
template<class Point,class Visit>
bool VisitRows(Shape shape,const std::vector<Point>& points,std::uint32_t w,std::uint32_t h,
    float radius,Clip clip,Visit&& visit,bool legacyBrush=false) {
    if (shape==Shape::Rectangle&&points.size()>=2u) return Rectangle(points,w,h,clip,visit);
    if (shape==Shape::Lasso&&points.size()>=3u) return Lasso(points,w,h,clip,visit);
    return Brush(points,w,h,radius,clip,visit,legacyBrush);
}

 // Erasures are stored in the annotation's own bounding frame, so moving or
 // resizing the object also moves/resizes its cutouts. The two radii preserve
 // the shape of a cutout across a non-uniform resize.
template<class Point> struct EraseStroke {
    float radiusU = 0.0f, radiusV = 0.0f;
    std::vector<Point> points;
};
struct EraseFrame { float left, top, width, height; };
template<class Point>
EraseFrame ErasureFrame(Shape shape,const std::vector<Point>& points,
    std::uint32_t w,std::uint32_t h,float brushRadius) {
    const float wx=static_cast<float>((std::max)(2u,w)-1u);
    const float hy=static_cast<float>((std::max)(2u,h)-1u);
    if (points.empty()) return {0,0,1,1};
    float l=points.front().u,r=l,t=points.front().v,b=t;
    for (auto p:points) {
        l=(std::min)(l,p.u);r=(std::max)(r,p.u);
        t=(std::min)(t,p.v);b=(std::max)(b,p.v);
    }
    if (shape==Shape::Brush) {
        const float radius=BrushRadius(brushRadius,w,h);
        l-=radius/wx;r+=radius/wx;t-=radius/hy;b+=radius/hy;
    }
    return {l,t,(std::max)(1.0f/wx,r-l),(std::max)(1.0f/hy,b-t)};
}
template<class Point>
EraseStroke<Point> LocalEraseStroke(const EraseFrame& frame,const std::vector<Point>& path,
    float radius,std::uint32_t w,std::uint32_t h) {
    EraseStroke<Point> stroke;
    stroke.radiusU=radius/(static_cast<float>((std::max)(2u,w)-1u)*frame.width);
    stroke.radiusV=radius/(static_cast<float>((std::max)(2u,h)-1u)*frame.height);
    stroke.points.reserve(path.size());
    for (auto p:path) stroke.points.push_back({(p.u-frame.left)/frame.width,(p.v-frame.top)/frame.height});
    return stroke;
}
using EraseIntervals=std::vector<std::vector<std::pair<int,int>>>;
template<class Point>
EraseIntervals ErasedRows(const EraseFrame& frame,const std::vector<EraseStroke<Point>>& holes,
    std::uint32_t w,std::uint32_t h,Clip clip) {
    if (clip.Empty()) return {};
    EraseIntervals rows(static_cast<std::size_t>(clip.bottom-clip.top)+1u);
    const double wx=(std::max)(2u,w)-1u,hy=(std::max)(2u,h)-1u;
    for (const auto& hole:holes) {
        if (hole.points.empty()||!Finite(hole.points)||!std::isfinite(hole.radiusU)||
            !std::isfinite(hole.radiusV)||hole.radiusU<=0||hole.radiusV<=0) continue;
        const double rx=(std::max)(0.5,static_cast<double>(hole.radiusU)*frame.width*wx);
        const double ry=(std::max)(0.5,static_cast<double>(hole.radiusV)*frame.height*hy);
        if (!std::isfinite(rx)||!std::isfinite(ry)) continue;
        const auto pixel=[&](Point p) {
            return XY{static_cast<float>((frame.left+p.u*frame.width)*wx),
                static_cast<float>((frame.top+p.v*frame.height)*hy)};
        };
        int lastX=(std::numeric_limits<int>::min)(),lastY=lastX;
        const auto stamp=[&](double x,double y) {
            if (x+rx+1<clip.left||x-rx-1>clip.right||
                y+ry+1<clip.top||y-ry-1>clip.bottom) return;
            const int cx=static_cast<int>(std::lround(x)),cy=static_cast<int>(std::lround(y));
            if (cx==lastX&&cy==lastY) return;
            lastX=cx;lastY=cy;
            const int top=static_cast<int>(std::ceil((std::max)(static_cast<double>(clip.top),cy-ry)));
            const int bottom=static_cast<int>(std::floor((std::min)(static_cast<double>(clip.bottom),cy+ry)));
            for (int yy=top;yy<=bottom;++yy) {
                const double dy=(yy-static_cast<double>(cy))/ry;
                const double dx=rx*std::sqrt((std::max)(0.0,1.0-dy*dy));
                const int l=static_cast<int>(std::ceil((std::max)(static_cast<double>(clip.left),cx-dx)));
                const int r=static_cast<int>(std::floor((std::min)(static_cast<double>(clip.right),cx+dx)));
                if (l<=r) rows[static_cast<std::size_t>(yy-clip.top)].emplace_back(l,r);
            }
        };
        auto prev=pixel(hole.points.front());stamp(prev.x,prev.y);
        for (std::size_t i=1;i<hole.points.size();++i) {
            const auto p=pixel(hole.points[i]);
            const double dx=p.x-prev.x,dy=p.y-prev.y;
            // ImageClip accepts dimensions up to INT_MAX, so a valid diagonal
            // segment can require more than INT_MAX half-pixel samples. Keep
            // the original count and clipped indices wide enough for that
            // range; ordinary-size paths retain the same sampling indices.
            const std::int64_t n=(std::max)(std::int64_t{1},
                static_cast<std::int64_t>(std::ceil(std::hypot(dx,dy)*2.0)));
            // Skip stamps outside this query's clipped rectangle. Repeated
            // small cursor hits must not replay every pixel of a long cutout.
            double lo=0.0,hi=1.0;
            const auto axis=[&](double a,double d,double low,double high,double pad) {
                if (d==0) return a>=low-pad&&a<=high+pad;
                double t0=(low-pad-a)/d,t1=(high+pad-a)/d;
                if (t0>t1) std::swap(t0,t1);
                lo=(std::max)(lo,t0);hi=(std::min)(hi,t1);
                return lo<=hi;
            };
            if (!axis(prev.x,dx,clip.left,clip.right,rx+2.0)||
                !axis(prev.y,dy,clip.top,clip.bottom,ry+2.0)) {
                prev=p;continue;
            }
            const std::int64_t first=(std::max)(std::int64_t{1},
                static_cast<std::int64_t>(std::ceil(lo*static_cast<double>(n)))-2);
            const std::int64_t last=(std::min)(n,
                static_cast<std::int64_t>(std::floor(hi*static_cast<double>(n)))+2);
            for (std::int64_t j=first;j<=last;++j) {
                const double a=static_cast<double>(j)/static_cast<double>(n);
                stamp(prev.x+dx*a,prev.y+dy*a);
            }
            prev=p;
        }
    }
    for (auto& row:rows) {
        if (row.empty()) continue;
        std::sort(row.begin(),row.end());
        std::size_t count=1;
        for (std::size_t i=1;i<row.size();++i) {
            if (row[i].first<=row[count-1].second+1)
                row[count-1].second=(std::max)(row[count-1].second,row[i].second);
            else row[count++]=row[i];
        }
        row.resize(count);
    }
    return rows;
}
template<class Point,class Visit>
bool VisitVisibleRows(Shape shape,const std::vector<Point>& points,std::uint32_t w,std::uint32_t h,
    float radius,const std::vector<EraseStroke<Point>>& holes,Clip clip,Visit&& visit,bool legacy=false) {
    clip=Intersect(clip,ImageClip(w,h));
    if (clip.Empty()) return false;
    if (holes.empty()) return VisitRows(shape,points,w,h,radius,clip,visit,legacy);
    const auto frame=ErasureFrame(shape,points,w,h,radius);
    const auto rows=ErasedRows(frame,holes,w,h,clip);
    return VisitRows(shape,points,w,h,radius,clip,[&](int y,int l,int r) {
        int start=l;
        for (const auto& span:rows[static_cast<std::size_t>(y-clip.top)]) {
            if (span.second<start) continue;
            if (span.first>r) break;
            if (start<span.first && visit(y,start,(std::min)(r,span.first-1))) return true;
            start=(std::max)(start,span.second+1);
            if (start>r) return false;
        }
        return start<=r&&visit(y,start,r);
    },legacy);
}
template<class Point>
bool EraseStrokeHits(Shape shape,const std::vector<Point>& points,
    std::uint32_t w,std::uint32_t h,float brushRadius,
    const std::vector<EraseStroke<Point>>& holes,const std::vector<Point>& path,float radius) {
    if (points.empty()||path.empty()||!Finite(path)||!std::isfinite(radius)||radius<=0) return false;
    const auto whole=ImageClip(w,h);
    if (whole.Empty()) return false;
    const auto frame=ErasureFrame(shape,points,w,h,brushRadius);
    const auto candidate=LocalEraseStroke(frame,path,radius,w,h);
    double l=w,t=h,r=0,b=0;
    for (auto p:path) {
        const auto q=ToPixel(p,w,h);
        l=(std::min)(l,static_cast<double>(q.x));r=(std::max)(r,static_cast<double>(q.x));
        t=(std::min)(t,static_cast<double>(q.y));b=(std::max)(b,static_cast<double>(q.y));
    }
    const double pad=radius+1.0;
    const Clip clip{static_cast<int>(std::floor((std::max)(0.0,l-pad))),
        static_cast<int>(std::floor((std::max)(0.0,t-pad))),
        static_cast<int>(std::ceil((std::min)(static_cast<double>(whole.right),r+pad))),
        static_cast<int>(std::ceil((std::min)(static_cast<double>(whole.bottom),b+pad)))};
    if (clip.Empty()) return false;
    const auto erased=ErasedRows(frame,std::vector<EraseStroke<Point>>{candidate},w,h,clip);
    return VisitVisibleRows(shape,points,w,h,brushRadius,holes,clip,[&](int y,int left,int right) {
        for (const auto& span:erased[static_cast<std::size_t>(y-clip.top)]) {
            if (span.second<left) continue;
            if (span.first>right) break;
            return true;
        }
        return false;
    });
}

inline double DistanceSquared(double x,double y,XY a,XY b) noexcept {
    const double dx=static_cast<double>(b.x)-a.x,dy=static_cast<double>(b.y)-a.y;
    const double len=dx*dx+dy*dy;
    const double t=len>0?std::clamp(((x-a.x)*dx+(y-a.y)*dy)/len,0.0,1.0):0;
    const double ex=x-(a.x+dx*t),ey=y-(a.y+dy*t);
    return ex*ex+ey*ey;
}
template<class Point>
bool SweepHit(Shape shape,const std::vector<Point>& object,const std::vector<Point>& path,
    std::uint32_t w,std::uint32_t h,float brushRadius,float eraserRadius) {
    const auto whole=ImageClip(w,h);
    if (whole.Empty()||path.empty()||object.empty()||!Finite(path)||
        !std::isfinite(eraserRadius)||eraserRadius<0) return false;
    std::vector<XY> sweep;sweep.reserve(path.size());
    double l=w,t=h,r=0,b=0;
    for (const auto p:path) {
        const auto q=ToPixel(p,w,h);sweep.push_back(q);
        l=(std::min)(l,static_cast<double>(q.x));r=(std::max)(r,static_cast<double>(q.x));
        t=(std::min)(t,static_cast<double>(q.y));b=(std::max)(b,static_cast<double>(q.y));
    }
    const Clip clip{static_cast<int>(std::ceil((std::max)(0.0,l-eraserRadius))),
        static_cast<int>(std::ceil((std::max)(0.0,t-eraserRadius))),
        static_cast<int>(std::floor((std::min)(static_cast<double>(whole.right),r+eraserRadius))),
        static_cast<int>(std::floor((std::min)(static_cast<double>(whole.bottom),b+eraserRadius)))};
    if (clip.Empty()) return false;
    const double r2=static_cast<double>(eraserRadius)*eraserRadius;
    return VisitRows(shape,object,w,h,brushRadius,clip,[&](int y,int left,int right) {
        for (std::size_t i=0;i<sweep.size();++i) {
            const auto a=sweep[i?i-1:0],q=sweep[i];
            // The squared distance to a segment is convex along a row. The
            // closest integer is one of the two neighbours of its minimum.
            double x=a.x;
            const double dy=static_cast<double>(q.y)-a.y;
            if (dy!=0) x=a.x+(static_cast<double>(q.x)-a.x)*std::clamp((y-a.y)/dy,0.0,1.0);
            else x=std::clamp(static_cast<double>(left),static_cast<double>((std::min)(a.x,q.x)),
                static_cast<double>((std::max)(a.x,q.x)));
            x=std::clamp(x,static_cast<double>(left),static_cast<double>(right));
            if (DistanceSquared(std::floor(x),y,a,q)<=r2||DistanceSquared(std::ceil(x),y,a,q)<=r2) return true;
        }
        return false;
    });
}
} // namespace fasticc::annotation_raster
