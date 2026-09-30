#include "v2/analysis_math.h"
#include "numpy_compat.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <limits>
#include <stdexcept>
#include <utility>
#include <vector>

namespace restore::v2 {
namespace {
float smoothstep(float a,float b,float x){
    if(b<=a)return x>=b?1.0f:0.0f;
    const float t=std::clamp((x-a)/(b-a),0.0f,1.0f);
    return t*t*(3.0f-2.0f*t);
}
float ptp(const std::array<float,3>& v){
    const auto mm=std::minmax_element(v.begin(),v.end());
    return *mm.second-*mm.first;
}
}

SevereCastStats severeCastStats(const cv::Mat& rgb,
                                float global_cast_conf,
                                float field_mag,
                                bool color_branch_global_cast,
                                bool tonal_global_promoted){
    CV_Assert(rgb.type()==CV_32FC3);
    SevereCastStats out;
    if(!color_branch_global_cast||tonal_global_promoted){
        out.skipped_exact_zero_route=true;
        return out;
    }
    out.cast_score=smoothstep(0.70f,0.90f,global_cast_conf)*smoothstep(6.0f,14.0f,field_mag);
    if(out.cast_score<=0.0f){
        out.skipped_exact_zero_route=true;
        return out;
    }

    std::array<std::vector<float>,3> channels;
    for(auto& v:channels)v.reserve(rgb.total());
    for(int y=0;y<rgb.rows;++y){
        const cv::Vec3f* p=rgb.ptr<cv::Vec3f>(y);
        for(int x=0;x<rgb.cols;++x){
            channels[0].push_back(p[x][0]);
            channels[1].push_back(p[x][1]);
            channels[2].push_back(p[x][2]);
        }
    }
    for(int k=0;k<3;++k){
        auto& src=channels[k];
        if(src.empty()) throw std::domain_error("NumPy percentile on empty input");
        bool any_nan=false;for(float v:src)if(std::isnan(v)){any_nan=true;break;}
        if(any_nan){const float n=std::numeric_limits<float>::quiet_NaN();out.q1[k]=out.q5[k]=out.q50[k]=out.q95[k]=out.q99[k]=n;continue;}
        constexpr std::array<double,5> qs={1.0,5.0,50.0,95.0,99.0};
        std::array<std::size_t,5> los{},his{};std::array<float,5> fs{};std::vector<std::size_t> ranks;ranks.reserve(10);
        for(std::size_t i=0;i<qs.size();++i){const double pos=(qs[i]/100.0)*static_cast<double>(src.size()-1);los[i]=static_cast<std::size_t>(std::floor(pos));his[i]=static_cast<std::size_t>(std::ceil(pos));fs[i]=static_cast<float>(pos-static_cast<double>(los[i]));ranks.push_back(los[i]);ranks.push_back(his[i]);}
        std::sort(ranks.begin(),ranks.end());ranks.erase(std::unique(ranks.begin(),ranks.end()),ranks.end());
        auto selectRanks=[&](auto&& self,std::size_t begin,std::size_t end,std::size_t rb,std::size_t re)->void{
            if(rb>=re||begin>=end)return;const std::size_t rm=rb+(re-rb)/2,rank=ranks[rm];
            std::nth_element(src.begin()+static_cast<std::ptrdiff_t>(begin),src.begin()+static_cast<std::ptrdiff_t>(rank),src.begin()+static_cast<std::ptrdiff_t>(end));
            self(self,begin,rank,rb,rm);self(self,rank+1,end,rm+1,re);
        };
        selectRanks(selectRanks,0,src.size(),0,ranks.size());
        std::array<float,5> qv{};for(std::size_t i=0;i<qs.size();++i){const float vlo=src[los[i]];qv[i]=(his[i]==los[i])?vlo:static_cast<float>(vlo+(src[his[i]]-vlo)*fs[i]);}
        out.q1[k]=qv[0];out.q5[k]=qv[1];out.q50[k]=qv[2];out.q95[k]=qv[3];out.q99[k]=qv[4];
    }
    out.median_spread=ptp(out.q50);
    out.high_spread=ptp(out.q95);
    std::array<float,3> spans{};
    for(int k=0;k<3;++k)spans[k]=out.q95[k]-out.q5[k];
    out.span_spread=ptp(spans);
    out.median_score=smoothstep(0.12f,0.22f,out.median_spread);
    out.severe_score=std::sqrt(std::max(0.0f,out.median_score*out.cast_score));
    return out;
}

} // namespace restore::v2
