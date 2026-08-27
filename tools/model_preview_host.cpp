#include <qiewer_preview/asset_loaders.h>
#include <qiewer_preview/preview_asset.h>

#include <windows.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string>
#include <vector>

namespace {

struct Vec2 { float x = 0.0f; float y = 0.0f; };
struct Vec3 { float x = 0.0f; float y = 0.0f; float z = 0.0f; };

Vec3 operator+(Vec3 a, Vec3 b) { return {a.x+b.x,a.y+b.y,a.z+b.z}; }
Vec3 operator-(Vec3 a, Vec3 b) { return {a.x-b.x,a.y-b.y,a.z-b.z}; }
Vec3 operator*(Vec3 a, float s) { return {a.x*s,a.y*s,a.z*s}; }
float Dot(Vec3 a, Vec3 b) { return a.x*b.x+a.y*b.y+a.z*b.z; }
Vec3 Cross(Vec3 a, Vec3 b) { return {a.y*b.z-a.z*b.y,a.z*b.x-a.x*b.z,a.x*b.y-a.y*b.x}; }
float Length(Vec3 a) { return std::sqrt(std::max(0.0f, Dot(a,a))); }
Vec3 Normalize(Vec3 a) { const float l=Length(a); return l>1e-8f ? a*(1.0f/l) : Vec3{0,0,1}; }
float Clamp01(float x) { return std::clamp(x, 0.0f, 1.0f); }

struct ScreenVertex {
    float x = 0, y = 0, z = 0;
    Vec2 uv{};
};

struct Pixel { std::uint8_t b=0,g=0,r=0,a=255; };

Vec3 RotateModel(Vec3 p) {
    // Stable product-style three-quarter camera. The view is deliberately fixed so
    // Explorer/Qiewer thumbnails don't jump between requests.
    constexpr float yaw = 0.62f;
    constexpr float pitch = -0.34f;
    const float cy=std::cos(yaw), sy=std::sin(yaw);
    Vec3 y{cy*p.x + sy*p.z, p.y, -sy*p.x + cy*p.z};
    const float cp=std::cos(pitch), sp=std::sin(pitch);
    return {y.x, cp*y.y-sp*y.z, sp*y.y+cp*y.z};
}

bool WriteBmp32(const std::wstring& path, int width, int height, const std::vector<Pixel>& pixels) {
    if (width <= 0 || height <= 0 || pixels.size() != static_cast<std::size_t>(width)*height) return false;
    BITMAPFILEHEADER file{};
    BITMAPV5HEADER info{};
    info.bV5Size = sizeof(info);
    info.bV5Width = width;
    info.bV5Height = -height; // top-down
    info.bV5Planes = 1;
    info.bV5BitCount = 32;
    info.bV5Compression = BI_BITFIELDS;
    info.bV5SizeImage = static_cast<DWORD>(pixels.size()*sizeof(Pixel));
    info.bV5RedMask = 0x00FF0000u;
    info.bV5GreenMask = 0x0000FF00u;
    info.bV5BlueMask = 0x000000FFu;
    info.bV5AlphaMask = 0xFF000000u;
    info.bV5CSType = LCS_sRGB;
    info.bV5Intent = LCS_GM_IMAGES;
    file.bfType = 0x4D42;
    file.bfOffBits = sizeof(file)+sizeof(info);
    file.bfSize = file.bfOffBits+info.bV5SizeImage;
    std::ofstream out(std::filesystem::path(path), std::ios::binary|std::ios::trunc);
    if (!out) return false;
    out.write(reinterpret_cast<const char*>(&file), sizeof(file));
    out.write(reinterpret_cast<const char*>(&info), sizeof(info));
    out.write(reinterpret_cast<const char*>(pixels.data()), static_cast<std::streamsize>(pixels.size()*sizeof(Pixel)));
    return out.good();
}

float WrapCoordinate(float value, qiewer::preview::TextureWrap wrap) {
    using qiewer::preview::TextureWrap;
    if (wrap == TextureWrap::Clamp) return std::clamp(value, 0.0f, 1.0f);
    if (wrap == TextureWrap::Mirror) {
        float period = std::fmod(value, 2.0f);
        if (period < 0.0f) period += 2.0f;
        return period <= 1.0f ? period : 2.0f - period;
    }
    value -= std::floor(value);
    return value;
}

Vec2 ApplySampling(Vec2 uv, const qiewer::preview::TextureSamplingData& sampling) {
    const float c = std::cos(sampling.rotation), sn = std::sin(sampling.rotation);
    const float x = uv.x * sampling.scale.x, y = uv.y * sampling.scale.y;
    Vec2 out{c*x-sn*y+sampling.offset.x, sn*x+c*y+sampling.offset.y};
    out.x = WrapCoordinate(out.x, sampling.wrapU);
    out.y = WrapCoordinate(out.y, sampling.wrapV);
    return out;
}

std::array<float,4> SampleTexture(const qiewer::preview::TextureImagePtr& tex,
                                  const qiewer::preview::TextureSamplingData& sampling, Vec2 uv) {
    if (!tex || tex->storage != qiewer::preview::TextureStorage::Rgba8 || tex->rgba8.empty() ||
        tex->width <= 0 || tex->height <= 0) return {1,1,1,1};
    uv = ApplySampling(uv, sampling);
    const int tx=std::clamp(static_cast<int>(std::lround(uv.x*(tex->width-1))),0,tex->width-1);
    const int ty=std::clamp(static_cast<int>(std::lround((1.0f-uv.y)*(tex->height-1))),0,tex->height-1);
    const std::size_t o=(static_cast<std::size_t>(ty)*tex->width+tx)*4u;
    if (o+3u>=tex->rgba8.size()) return {1,1,1,1};
    return {tex->rgba8[o]/255.0f,tex->rgba8[o+1]/255.0f,tex->rgba8[o+2]/255.0f,tex->rgba8[o+3]/255.0f};
}

float SampleScalarTexture(const qiewer::preview::TextureImagePtr& tex,
                          const qiewer::preview::TextureSamplingData& sampling, Vec2 uv) {
    if (!tex || tex->storage != qiewer::preview::TextureStorage::Rgba8 || tex->rgba8.empty()) return 1.0f;
    const auto value=SampleTexture(tex,sampling,uv);
    return value[std::min<std::size_t>(3u,sampling.channel)];
}

struct MaterialSample {
    std::array<float,3> rgb{0.72f,0.74f,0.78f};
    float alpha=1.0f;
    qiewer::preview::AlphaMode alphaMode=qiewer::preview::AlphaMode::Opaque;
    float alphaCutoff=0.5f;
};

MaterialSample SampleMaterial(const qiewer::preview::ModelData& model, std::uint32_t materialIndex,
                              float u, float v) {
    MaterialSample sample{};
    if (materialIndex>=model.materials.size()) return sample;
    const auto& m=model.materials[materialIndex];
    sample.rgb={m.baseColor.x,m.baseColor.y,m.baseColor.z};
    sample.alpha=Clamp01(m.baseColor.w*m.opacity);
    sample.alphaMode=m.alphaMode;
    sample.alphaCutoff=Clamp01(m.alphaCutoff);
    const Vec2 uv{u,v};
    const auto base=SampleTexture(m.baseColorTexture,m.baseColorSampling,uv);
    sample.rgb[0]*=base[0]; sample.rgb[1]*=base[1]; sample.rgb[2]*=base[2];
    sample.alpha*=base[3];
    sample.alpha*=SampleScalarTexture(m.opacityTexture,m.opacitySampling,uv);
    if (sample.alphaMode==qiewer::preview::AlphaMode::Opaque) sample.alpha=1.0f;
    else if (sample.alphaMode==qiewer::preview::AlphaMode::Mask)
        sample.alpha=sample.alpha>=sample.alphaCutoff ? 1.0f : 0.0f;
    sample.alpha=Clamp01(sample.alpha);
    return sample;
}

std::vector<std::uint32_t> BuildTriangleMaterials(const qiewer::preview::ModelData& model) {
    const std::size_t triangleCount=model.indices.size()/3u;
    std::vector<std::uint32_t> materials(triangleCount,0u);
    for (const auto& sm:model.submeshes) {
        const std::uint64_t begin=sm.indexStart;
        const std::uint64_t end=std::min<std::uint64_t>(model.indices.size(),begin+static_cast<std::uint64_t>(sm.indexCount));
        if (end<=begin) continue;
        const std::size_t first=static_cast<std::size_t>(begin/3u);
        const std::size_t last=static_cast<std::size_t>((end+2u)/3u);
        for (std::size_t ti=first;ti<std::min(last,triangleCount);++ti) materials[ti]=sm.materialIndex;
    }
    return materials;
}

struct TriangleWork { std::uint32_t first=0u, material=0u; float depth=0.0f; };

bool RenderModel(const qiewer::preview::ModelData& model, int requestedEdge, std::vector<Pixel>& out, int& width, int& height) {
    if (model.empty() || requestedEdge<32) return false;
    const int edge=std::clamp(requestedEdge,32,1600);
    const int ss=edge<=384 ? 2 : 1;
    width=edge*ss; height=edge*ss;
    const std::size_t count=static_cast<std::size_t>(width)*height;
    // Explorer composites WTSAT_ARGB thumbnails over its current background.
    // Keep empty pixels transparent so the model is not trapped in a white card.
    out.assign(count,Pixel{0,0,0,0});
    std::vector<float> depth(count,std::numeric_limits<float>::infinity());

    Vec3 minp{model.boundsMin.x,model.boundsMin.y,model.boundsMin.z};
    Vec3 maxp{model.boundsMax.x,model.boundsMax.y,model.boundsMax.z};
    Vec3 center=(minp+maxp)*0.5f, extent=maxp-minp;
    float maxExtent=std::max({std::abs(extent.x),std::abs(extent.y),std::abs(extent.z)});
    if (!(maxExtent>1e-7f) || !std::isfinite(maxExtent)) return false;
    const float inv=1.0f/maxExtent;

    std::vector<ScreenVertex> sv(model.vertices.size());
    std::vector<Vec3> rotated(model.vertices.size());
    float minx=1e9f,maxx=-1e9f,miny=1e9f,maxy=-1e9f;
    for (std::size_t i=0;i<model.vertices.size();++i) {
        const auto& src=model.vertices[i];
        Vec3 p=RotateModel((Vec3{src.position.x,src.position.y,src.position.z}-center)*inv);
        rotated[i]=p;
        const float perspective=1.0f/std::max(0.65f,1.7f+p.z*0.35f);
        const float px=p.x*perspective,py=p.y*perspective;
        sv[i]={px,py,p.z,{src.uv0.x,src.uv0.y}};
        minx=std::min(minx,px);maxx=std::max(maxx,px);miny=std::min(miny,py);maxy=std::max(maxy,py);
    }
    const float spanX=std::max(1e-6f,maxx-minx),spanY=std::max(1e-6f,maxy-miny);
    const float pad=0.10f*static_cast<float>(std::min(width,height));
    const float fit=std::min((width-2*pad)/spanX,(height-2*pad)/spanY);
    const float cx=(minx+maxx)*0.5f,cy=(miny+maxy)*0.5f;
    for(auto& p:sv){p.x=(p.x-cx)*fit+width*0.5f;p.y=height*0.5f-(p.y-cy)*fit;}

    const Vec3 light=Normalize(Vec3{-0.45f,0.75f,-0.9f});
    const std::size_t triangleCount=model.indices.size()/3u;
    const auto triangleMaterials=BuildTriangleMaterials(model);
    std::vector<TriangleWork> opaque,blended;
    opaque.reserve(triangleCount);blended.reserve(triangleCount/8u+8u);
    for(std::size_t ti=0;ti<triangleCount;++ti){
        const std::uint32_t first=static_cast<std::uint32_t>(ti*3u);
        const auto ia=model.indices[first],ib=model.indices[first+1],ic=model.indices[first+2];
        if(ia>=sv.size()||ib>=sv.size()||ic>=sv.size())continue;
        const std::uint32_t mat=ti<triangleMaterials.size()?triangleMaterials[ti]:0u;
        const bool isBlend=mat<model.materials.size()&&model.materials[mat].alphaMode==qiewer::preview::AlphaMode::Blend;
        TriangleWork work{first,mat,(sv[ia].z+sv[ib].z+sv[ic].z)/3.0f};
        (isBlend?blended:opaque).push_back(work);
    }
    // Smaller z is closer in this renderer. Blend far-to-near and never write
    // transparent depth, otherwise glass/leaf/hair cards erase geometry behind them.
    std::sort(blended.begin(),blended.end(),[](const TriangleWork&a,const TriangleWork&b){return a.depth>b.depth;});

    auto rasterize=[&](const TriangleWork&work,bool writeDepth){
        const std::uint32_t first=work.first;
        const auto ia=model.indices[first],ib=model.indices[first+1],ic=model.indices[first+2];
        const auto a=sv[ia],b=sv[ib],c=sv[ic];
        const float area=(b.x-a.x)*(c.y-a.y)-(b.y-a.y)*(c.x-a.x);
        if(std::abs(area)<1e-5f)return;
        const int x0=std::clamp(static_cast<int>(std::floor(std::min({a.x,b.x,c.x}))),0,width-1);
        const int x1=std::clamp(static_cast<int>(std::ceil(std::max({a.x,b.x,c.x}))),0,width-1);
        const int y0=std::clamp(static_cast<int>(std::floor(std::min({a.y,b.y,c.y}))),0,height-1);
        const int y1=std::clamp(static_cast<int>(std::ceil(std::max({a.y,b.y,c.y}))),0,height-1);
        const Vec3 n=Normalize(Cross(rotated[ib]-rotated[ia],rotated[ic]-rotated[ia]));
        const float shade=0.38f+0.62f*std::abs(Dot(n,light));
        for(int y=y0;y<=y1;++y)for(int x=x0;x<=x1;++x){
            const float px=x+0.5f,py=y+0.5f;
            const float w0=((b.x-px)*(c.y-py)-(b.y-py)*(c.x-px))/area;
            const float w1=((c.x-px)*(a.y-py)-(c.y-py)*(a.x-px))/area;
            const float w2=1.0f-w0-w1;
            if(w0<-1e-4f||w1<-1e-4f||w2<-1e-4f)continue;
            const float z=w0*a.z+w1*b.z+w2*c.z;
            const std::size_t idx=static_cast<std::size_t>(y)*width+x;
            if(z>=depth[idx])continue;
            const auto sample=SampleMaterial(model,work.material,w0*a.uv.x+w1*b.uv.x+w2*c.uv.x,w0*a.uv.y+w1*b.uv.y+w2*c.uv.y);
            if(sample.alpha<=0.001f)continue;
            if(writeDepth)depth[idx]=z;
            const float alpha=sample.alpha,r=Clamp01(sample.rgb[0]*shade),g=Clamp01(sample.rgb[1]*shade),bl=Clamp01(sample.rgb[2]*shade);
            const Pixel dst=out[idx];
            const float dstAlpha=dst.a/255.0f;
            const float outAlpha=alpha+dstAlpha*(1.0f-alpha);
            const float invOutAlpha=outAlpha>1e-6f ? 1.0f/outAlpha : 0.0f;
            out[idx].r=static_cast<std::uint8_t>(std::lround(
                (r*alpha+(dst.r/255.0f)*dstAlpha*(1.0f-alpha))*invOutAlpha*255.0f));
            out[idx].g=static_cast<std::uint8_t>(std::lround(
                (g*alpha+(dst.g/255.0f)*dstAlpha*(1.0f-alpha))*invOutAlpha*255.0f));
            out[idx].b=static_cast<std::uint8_t>(std::lround(
                (bl*alpha+(dst.b/255.0f)*dstAlpha*(1.0f-alpha))*invOutAlpha*255.0f));
            out[idx].a=static_cast<std::uint8_t>(std::lround(outAlpha*255.0f));
        }
    };
    for(const auto&work:opaque)rasterize(work,true);
    for(const auto&work:blended)rasterize(work,false);

    if(ss==2){
        std::vector<Pixel>down(static_cast<std::size_t>(edge)*edge);
        for(int y=0;y<edge;++y)for(int x=0;x<edge;++x){
            unsigned premulR=0,premulG=0,premulB=0,alphaSum=0;
            for(int oy=0;oy<2;++oy)for(int ox=0;ox<2;++ox){
                const auto&p=out[static_cast<std::size_t>(y*2+oy)*width+(x*2+ox)];
                premulR+=static_cast<unsigned>(p.r)*p.a;
                premulG+=static_cast<unsigned>(p.g)*p.a;
                premulB+=static_cast<unsigned>(p.b)*p.a;
                alphaSum+=p.a;
            }
            const std::uint8_t alpha=static_cast<std::uint8_t>(alphaSum/4u);
            const std::uint8_t red=alphaSum ? static_cast<std::uint8_t>(premulR/alphaSum) : 0u;
            const std::uint8_t green=alphaSum ? static_cast<std::uint8_t>(premulG/alphaSum) : 0u;
            const std::uint8_t blue=alphaSum ? static_cast<std::uint8_t>(premulB/alphaSum) : 0u;
            down[static_cast<std::size_t>(y)*edge+x]=Pixel{blue,green,red,alpha};
        }
        out.swap(down);width=edge;height=edge;
    }
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 4 || !argv[1] || !argv[2] || !argv[3]) return 2;
    int edge=0;
    try { edge=std::stoi(argv[3]); } catch (...) { return 2; }
    qiewer::preview::ModelData model;
    std::wstring error;
    if (!qiewer::preview::LoadModelAsset(argv[1],model,error) || model.empty()) return 3;
    std::vector<Pixel> pixels; int width=0,height=0;
    if (!RenderModel(model,edge,pixels,width,height)) return 4;
    return WriteBmp32(argv[2],width,height,pixels) ? 0 : 5;
}
