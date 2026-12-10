#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <optional>
#include <utility>

namespace fasticc::annotation_projection {

// Edge-coordinate affine transforms: pixel centres are at x+0.5, y+0.5.
// Keep all intermediate visibility constraints; contain/expand background,
// cover-cropped pixels and rotated out-of-source corners are not hittable.
struct Point { double x=0,y=0; };
struct Affine {
    double a=1,b=0,c=0,d=1,tx=0,ty=0;
    Point Apply(Point p) const noexcept { return {a*p.x+b*p.y+tx,c*p.x+d*p.y+ty}; }
    Affine Then(Affine q) const noexcept {
        return {q.a*a+q.b*c,q.a*b+q.b*d,q.c*a+q.d*c,q.c*b+q.d*d,
            q.a*tx+q.b*ty+q.tx,q.c*tx+q.d*ty+q.ty};
    }
    Point Inverse(Point p) const noexcept {
        const double det=a*d-b*c, x=p.x-tx,y=p.y-ty;
        return {(d*x-b*y)/det,(-c*x+a*y)/det};
    }
};
struct Extent { std::uint32_t w=0,h=0; };
struct Constraint { Affine map; double w,h; };

class Mapping {
public:
    Extent input{},output{},logical{};
    Affine map{};
    std::array<Constraint,8> constraints{};
    std::size_t count=0;
    bool valid=false;

    void Stage(Affine next, Extent size) noexcept {
        map=map.Then(next); output=size;
        if (count<constraints.size()) constraints[count++]={map,static_cast<double>(size.w),static_cast<double>(size.h)};
        else valid=false;
    }
    bool Visible(Point sourcePixel) const noexcept {
        if (!valid||!std::isfinite(sourcePixel.x)||!std::isfinite(sourcePixel.y)) return false;
        constexpr double eps=1e-6;
        for (std::size_t i=0;i<count;++i) {
            const auto p=constraints[i].map.Apply(sourcePixel);
            if (p.x < -eps||p.y < -eps||p.x > constraints[i].w+eps||p.y > constraints[i].h+eps) return false;
        }
        return true;
    }
    Point Project(double u,double v) const noexcept {
        const auto p=map.Apply({.5+u*(input.w-1u),.5+v*(input.h-1u)});
        return {p.x/output.w,p.y/output.h};
    }
    std::optional<Point> Unproject(double u,double v) const noexcept {
        if (!valid||!std::isfinite(u)||!std::isfinite(v)||u<0||u>1||v<0||v>1) return {};
        const auto p=map.Inverse({u*output.w,v*output.h});
        if (!Visible(p)) return {};
        return Point{input.w>1u?std::clamp((p.x-.5)/(input.w-1u),0.0,1.0):0,
            input.h>1u?std::clamp((p.y-.5)/(input.h-1u),0.0,1.0):0};
    }
    // Pointer deltas for a hit/captured resize handle, not image hit testing.
    // A separated handle can be over padding; retain the true affine delta.
    std::optional<Point> UnprojectResizePointer(double u,double v) const noexcept {
        if (!valid||!input.w||!input.h||!output.w||!output.h||!std::isfinite(u)||!std::isfinite(v)) return {};
        const double det=map.a*map.d-map.b*map.c;
        if (!std::isfinite(det)||det==0.0) return {};
        const auto p=map.Inverse({u*output.w,v*output.h});
        if (!std::isfinite(p.x)||!std::isfinite(p.y)) return {};
        const Point result{input.w>1u?(p.x-.5)/(input.w-1u):0,
            input.h>1u?(p.y-.5)/(input.h-1u):0};
        if (!std::isfinite(result.x)||!std::isfinite(result.y)) return {};
        return result;
    }
    bool IsVisibleSource(double u,double v) const noexcept {
        return valid&&Visible({.5+u*(input.w-1u),.5+v*(input.h-1u)});
    }
    // The two vectors are the projected source-pixel axes of a circle;
    // draw the resulting rotated/anisotropic ellipse, never a clamped box.
    std::pair<Point,Point> CircleAxes(double radius,Extent sourcePixels) const noexcept {
        if (!valid||!sourcePixels.w||!sourcePixels.h) return {};
        const double sx=radius*input.w/sourcePixels.w,sy=radius*input.h/sourcePixels.h;
        return {{map.a*sx/output.w,map.c*sx/output.h},{map.b*sy/output.w,map.d*sy/output.h}};
    }
};

inline std::uint32_t RoundSize(double value) noexcept {
    if (!std::isfinite(value)||value<0||value>static_cast<double>((std::numeric_limits<std::uint32_t>::max)())) return 0;
    return static_cast<std::uint32_t>(std::llround(value));
}
inline Extent ScaleSize(Extent e,double factor) noexcept {
    return {(std::max)(1u,RoundSize(e.w*factor)),(std::max)(1u,RoundSize(e.h*factor))};
}
struct CropBox { std::uint32_t l,t,r,b; };
template<class Crop> CropBox Box(Extent e,const Crop& crop) noexcept {
    const float l=std::clamp((std::min)(crop.left,crop.right),0.0f,1.0f),
        r=std::clamp((std::max)(crop.left,crop.right),0.0f,1.0f),
        t=std::clamp((std::min)(crop.top,crop.bottom),0.0f,1.0f),
        b=std::clamp((std::max)(crop.top,crop.bottom),0.0f,1.0f);
    return {(std::min)(e.w,static_cast<std::uint32_t>(std::floor(l*e.w))),
        (std::min)(e.h,static_cast<std::uint32_t>(std::floor(t*e.h))),
        (std::min)(e.w,static_cast<std::uint32_t>(std::ceil(r*e.w))),
        (std::min)(e.h,static_cast<std::uint32_t>(std::ceil(b*e.h)))};
}
inline Extent Fit(Extent input,Extent target) noexcept {
    const double s=(std::min)(static_cast<double>(target.w)/input.w,static_cast<double>(target.h)/input.h);
    return {std::clamp(RoundSize(input.w*s),1u,target.w),std::clamp(RoundSize(input.h*s),1u,target.h)};
}
inline bool NeedsFit(Extent input,Extent target) noexcept {
    if (!input.w||!input.h||!target.w||!target.h) return false;
    const double a=static_cast<double>(input.w)/input.h,b=static_cast<double>(target.w)/target.h;
    if (std::fabs(a-b)/(std::max)(a,b)<=1e-4) return false;
    const auto e=Fit(input,target);return e.w<target.w||e.h<target.h;
}

// Shared by the renderer and the source-coordinate projection. Decide in
// logical pixels, then round the actual frame geometry exactly once per axis.
inline Extent ContainSize(Extent logical,Extent requested,Extent target) noexcept {
    const auto fitted=Fit(logical,requested);
    return {std::clamp(RoundSize(static_cast<double>(fitted.w)*target.w/requested.w),1u,target.w),
        std::clamp(RoundSize(static_cast<double>(fitted.h)*target.h/requested.h),1u,target.h)};
}
inline CropBox CoverBox(Extent logical,Extent requested,Extent frame) noexcept {
    Extent covered=frame;
    const double ratio=static_cast<double>(requested.w)/requested.h;
    if (static_cast<double>(logical.w)/logical.h>ratio) {
        const auto w=std::clamp(RoundSize(logical.h*ratio),1u,logical.w);
        covered.w=std::clamp(RoundSize(static_cast<double>(w)*frame.w/logical.w),1u,frame.w);
    } else {
        const auto h=std::clamp(RoundSize(logical.w/ratio),1u,logical.h);
        covered.h=std::clamp(RoundSize(static_cast<double>(h)*frame.h/logical.h),1u,frame.h);
    }
    const auto x=(frame.w-covered.w)/2u,y=(frame.h-covered.h)/2u;
    return {x,y,x+covered.w,y+covered.h};
}
inline bool IsFullResolution(Extent frame,Extent logical,bool proxy) noexcept {
    return !proxy&&frame.w==logical.w&&frame.h==logical.h;
}

template<class Crop>
Mapping Build(Extent input,Extent logical,bool full,const Crop& crop) noexcept {
    Mapping m; m.input=m.output=input;m.logical=logical;
    if (!input.w||!input.h||!logical.w||!logical.h) return m;
    m.valid=true;m.Stage({},input);
    const int turns=(crop.quarterTurns%4+4)%4;
    if (turns==1) m.Stage({0,-1,1,0,static_cast<double>(input.h),0},{input.h,input.w});
    else if (turns==2) m.Stage({-1,0,0,-1,static_cast<double>(input.w),static_cast<double>(input.h)},input);
    else if (turns==3) m.Stage({0,1,-1,0,0,static_cast<double>(input.w)},{input.h,input.w});
    if (turns&1) std::swap(m.logical.w,m.logical.h);
    if (crop.enabled) {
        if (!std::isfinite(crop.left)||!std::isfinite(crop.right)||!std::isfinite(crop.top)||
            !std::isfinite(crop.bottom)||!std::isfinite(crop.rotationDegrees)) {m.valid=false;return m;}
        const auto box=Box(m.output,crop),lb=Box(m.logical,crop);
        if (box.r-box.l<2u||box.b-box.t<2u||lb.r-lb.l<2u||lb.b-lb.t<2u) {m.valid=false;return m;}
        const Extent e{box.r-box.l,box.b-box.t};
        const float angle=std::remainder(crop.rotationDegrees,360.0f);
        const float rad=std::fabs(angle)<=.001f?0:angle*3.14159265358979323846f/180.0f;
        const double c=std::cos(rad),s=std::sin(rad);
        const double x=(static_cast<double>(box.l)+box.r)/2,y=(static_cast<double>(box.t)+box.b)/2;
        m.Stage({c,s,-s,c,e.w/2.0-c*x-s*y,e.h/2.0+s*x-c*y},e);
        m.logical={lb.r-lb.l,lb.b-lb.t};
    }
    if (crop.flipHorizontal||crop.flipVertical)
        m.Stage({crop.flipHorizontal?-1.0:1.0,0,0,crop.flipVertical?-1.0:1.0,
            crop.flipHorizontal?static_cast<double>(m.output.w):0,
            crop.flipVertical?static_cast<double>(m.output.h):0},m.output);
    const auto scaleTo=[&](Extent e) {
        m.Stage({static_cast<double>(e.w)/m.output.w,0,0,static_cast<double>(e.h)/m.output.h,0,0},e);
    };
    if (crop.scale>1.000001) {
        if (!std::isfinite(crop.scale)||m.output.w*crop.scale>(std::numeric_limits<std::uint32_t>::max)()||
            m.output.h*crop.scale>(std::numeric_limits<std::uint32_t>::max)()) {m.valid=false;return m;}
        scaleTo(ScaleSize(m.output,crop.scale));m.logical=ScaleSize(m.logical,crop.scale);
    }
    if (crop.HasResize()) {
        const Extent requested{crop.resizeWidthPx,crop.resizeHeightPx};auto target=requested;
        if (!full) {
            const auto maxEdge=(std::max)(2560u,(std::max)(m.output.w,m.output.h));
            const auto edge=(std::max)(target.w,target.h);
            if (edge>maxEdge) target=ScaleSize(target,static_cast<double>(maxEdge)/edge);
        }
        const auto cur=m.output;
        const bool needsFit=NeedsFit(m.logical,requested);
        if (needsFit&&crop.resizeFitMode==decltype(crop.resizeFitMode)::Contain) {
            const auto fitted=ContainSize(m.logical,requested,target);
            const double x=(target.w-fitted.w)/2u,y=(target.h-fitted.h)/2u;
            m.Stage({static_cast<double>(fitted.w)/cur.w,0,0,static_cast<double>(fitted.h)/cur.h,x,y},target);
            // Previous constraint excludes the letterbox, independent of the colour.
        } else {
            Extent covered=cur;std::uint32_t x=0,y=0;
            if (needsFit) {
                const auto box=CoverBox(m.logical,requested,cur);
                x=box.l;y=box.t;covered={box.r-box.l,box.b-box.t};
            }
            const double sx=static_cast<double>(target.w)/covered.w,sy=static_cast<double>(target.h)/covered.h;
            m.Stage({sx,0,0,sy,-sx*x,-sy*y},target);
        }
        m.logical=requested;
    }
    if (crop.HasExpand()) {
        std::uint32_t l=crop.expandLeftPx,t=crop.expandTopPx,r=crop.expandRightPx,b=crop.expandBottomPx;
        const auto inner=m.output;
        auto scaled=inner;
        if (!full||inner.w!=m.logical.w||inner.h!=m.logical.h) {
            const double sx=static_cast<double>(inner.w)/m.logical.w,sy=static_cast<double>(inner.h)/m.logical.h;
            l=RoundSize(l*sx);r=RoundSize(r*sx);t=RoundSize(t*sy);b=RoundSize(b*sy);
            const auto maxEdge=(std::max)(static_cast<std::uint64_t>(inner.w)+l+r,static_cast<std::uint64_t>(inner.h)+t+b);
            if (maxEdge>4096u) {
                const double k=4096.0/static_cast<double>(maxEdge);
                scaled=ScaleSize(inner,k);l=RoundSize(l*k);t=RoundSize(t*k);r=RoundSize(r*k);b=RoundSize(b*k);
            }
        }
        const auto add=[](std::uint32_t x,std::uint32_t a,std::uint32_t b) {
            const auto v=static_cast<std::uint64_t>(x)+a+b;
            return v>(std::numeric_limits<std::uint32_t>::max)()?0u:static_cast<std::uint32_t>(v);
        };
        const Extent out{add(scaled.w,l,r),add(scaled.h,t,b)};
        m.logical={add(m.logical.w,crop.expandLeftPx,crop.expandRightPx),
            add(m.logical.h,crop.expandTopPx,crop.expandBottomPx)};
        if (!out.w||!out.h||!m.logical.w||!m.logical.h) {m.valid=false;return m;}
        m.Stage({static_cast<double>(scaled.w)/inner.w,0,0,static_cast<double>(scaled.h)/inner.h,
            static_cast<double>(l),static_cast<double>(t)},out);
    }
    return m;
}
// Replay only preceding render groups; their output becomes the current
// annotation coordinate origin. Original disk provenance is not a size test.
template<class State>
bool ReplayGroupInput(const State& base,Extent& input,Extent& logical,bool& proxy,unsigned depth=0) noexcept {
    if (depth>64u) return false;
    if (base.renderBaseState && !ReplayGroupInput(*base.renderBaseState,input,logical,proxy,depth+1u)) return false;
    const auto mapped=Build(input,logical,IsFullResolution(input,logical,proxy),base.crop);
    if (!mapped.valid) return false;
    input=mapped.output;logical=mapped.logical;
    if (!base.crop.IsIdentity()) proxy=input.w<logical.w||input.h<logical.h;
    return true;
}
} // namespace fasticc::annotation_projection
