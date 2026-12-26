#include <qiewer_preview/asset_loaders.h>
#include <qiewer_preview/format_catalogue.h>
#include <qiewer_preview/pbr/pbr_generator.h>
#include <windows.h>
#include <wincodec.h>
#include <DirectXPackedVector.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <limits>
#include <memory>
#include <mutex>
#include <new>
#include <sstream>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>

#include "ufbx.h"
#include "cgltf.h"
#include <ImfInputFile.h>
#include <ImfFrameBuffer.h>
#include <ImfChannelList.h>
#include <ImfNamespace.h>
#include <ImfThreading.h>
#include <ImfEnvmapAttribute.h>

namespace qiewer::preview {

using namespace DirectX;
using namespace DirectX::PackedVector;
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

static std::string WideToUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

static std::wstring Utf8ToWide(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

static std::wstring UfbxStringToWide(ufbx_string s) {
    return (s.data && s.length) ? Utf8ToWide(std::string(s.data, s.length)) : std::wstring();
}

static std::wstring Lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), ::towlower);
    return s;
}

static std::wstring LowerExt(const std::wstring& path) {
    return Lower(fs::path(path).extension().wstring());
}

constexpr std::uint64_t kMaxWholeFileReadBytes = 512ull * 1024ull * 1024ull;
constexpr std::uint32_t kMaxPreviewTextureEdge = 4096u;
constexpr std::uint32_t kMaxHdrPreviewEdge = 8192u;
constexpr std::uint64_t kMaxHdrPreviewPixels = 32ull * 1024ull * 1024ull;
constexpr std::uint64_t kMaxPreviewVertices = 12'000'000ull; // Matches kMaxPreviewIndices for unshared flat triangles (e.g., STL / un-normal'd glTF)
constexpr std::uint64_t kMaxPreviewIndices = 12'000'000ull;
constexpr std::uint64_t kMaxPreviewMaterials = 512ull;
constexpr std::uint64_t kMaxDecodedTextureBytes = 512ull * 1024ull * 1024ull;
constexpr std::uint32_t kMaxStlPreviewTriangles = 4'000'000u;
static_assert(static_cast<std::uint64_t>(kMaxStlPreviewTriangles) * 3ull <= kMaxPreviewVertices,
              "STL triangle cap must fit within preview vertex budget");
static_assert(static_cast<std::uint64_t>(kMaxStlPreviewTriangles) * 3ull <= kMaxPreviewIndices,
              "STL triangle cap must fit within preview index budget");

// Optional collection only: the old load path neither allocates topology nor
// builds adjacency. Allocation failure disables the optional payload, never
// changes the original rendering geometry or makes a valid model fail to open.
class ShadingTopologyCollector {
public:
    ShadingTopologyCollector(bool enabled, shading::Identity identity) {
        if (!enabled) return;
        try {
            data_ = std::make_shared<shading::SourceTopology>();
            data_->identity = identity;
        } catch (const std::bad_alloc&) {}
    }
    bool BeginFace(size_t count, size_t triangleCorners, size_t instance) {
        if (!data_) return false;
        if (count < 3 || count > kMaxPreviewIndices || triangleCorners > kMaxPreviewIndices ||
            instance > UINT32_MAX || data_->corners.size() + count > kMaxPreviewIndices ||
            data_->triangleCorners.size() + triangleCorners > kMaxPreviewIndices) {
            data_.reset(); return false;
        }
        try {
            if (!Reserve(data_->faces,data_->faces.size()+1u) ||
                !Reserve(data_->corners,data_->corners.size()+count) ||
                !Reserve(data_->triangleCorners,data_->triangleCorners.size()+triangleCorners)) {
                data_.reset(); return false;
            }
            firstCorner_ = static_cast<uint32_t>(data_->corners.size());
            firstTriangle_ = data_->triangleCorners.size();
            data_->faces.push_back({firstCorner_, static_cast<uint32_t>(count), static_cast<uint32_t>(instance)});
            data_->corners.resize(data_->corners.size()+count,shading::SourceCorner{0,UINT32_MAX});
            data_->triangleCorners.resize(firstTriangle_+triangleCorners,UINT32_MAX);
            return true;
        } catch (const std::bad_alloc&) { data_.reset(); return false; }
    }
    void Disable() noexcept { data_.reset(); }
    void ReserveTriangles(uint32_t count) {
        if (!data_) return;
        try {
            // Binary STL gives the exact face count before parsing. One
            // allocation per array, without growth or unnecessary headroom.
            if (!Reserve(data_->faces,count,true) || !Reserve(data_->corners,size_t{count}*3u,true) ||
                !Reserve(data_->triangleCorners,size_t{count}*3u,true)) data_.reset();
        } catch (const std::bad_alloc&) { data_.reset(); }
    }
    void Corner(uint32_t local, uint64_t geometricId, uint32_t renderIndex) {
        if (!data_) return;
        if (local>=data_->faces.back().count) { data_.reset(); return; }
        data_->corners[firstCorner_+local] = {geometricId, renderIndex};
    }
    void TriangleCorner(uint32_t localTriangleCorner, uint32_t localSourceCorner) {
        if (!data_) return;
        if (localSourceCorner >= data_->faces.back().count ||
            localTriangleCorner>=data_->triangleCorners.size()-firstTriangle_) { data_.reset(); return; }
        data_->triangleCorners[firstTriangle_+localTriangleCorner] = firstCorner_+localSourceCorner;
    }
    void Triangle(size_t instance, uint64_t a, uint64_t b, uint64_t c, const ModelData& model) {
        if (!BeginFace(3u,3u,instance)) return;
        const uint64_t ids[] = {a,b,c};
        for (uint32_t i=0;i<3u;++i) {
            Corner(i,ids[i],model.indices[model.indices.size()-3u+i]);
            TriangleCorner(i,i);
        }
    }
    void Finish(ModelData& model) {
        if (!data_ || data_->triangleCorners.size()!=model.indices.size()) return;
        for (const auto& corner:data_->corners) if (corner.renderIndex>=model.vertices.size()) return;
        for (size_t i=0;i<model.indices.size();++i) {
            const auto corner=data_->triangleCorners[i];
            if (corner>=data_->corners.size() || data_->corners[corner].renderIndex!=model.indices[i]) return;
        }
        model.shadingTopology=std::move(data_);
    }
private:
    // Same 64 MiB optional cap as before, but account for actual capacities
    // and the old+new storage during one vector growth, not an unconditional
    // 2x multiplier on all arrays. The production owner must still charge
    // this resident payload against its combined CPU/GPU admission budget.
    static constexpr uint64_t cap_=64ull*1024ull*1024ull;
    uint64_t CapacityBytes() const noexcept {
        return uint64_t{data_->faces.capacity()}*sizeof(shading::SourceFace)+
            uint64_t{data_->corners.capacity()}*sizeof(shading::SourceCorner)+
            uint64_t{data_->triangleCorners.capacity()}*sizeof(uint32_t);
    }
    template<class T> bool Reserve(std::vector<T>& v,size_t required,bool exact=false) {
        if (required<=v.capacity()) return true;
        const size_t next=exact ? required : std::max(required,v.capacity()+std::max(size_t{1},v.capacity()/2u));
        const uint64_t live=CapacityBytes();
        if (live>cap_ || next>(cap_-live)/sizeof(T)) return false;
        v.reserve(next);
        return CapacityBytes()<=cap_;
    }
    std::shared_ptr<shading::SourceTopology> data_;
    uint32_t firstCorner_=0;
    size_t firstTriangle_=0;
};

static std::uint64_t TextureBudgetBytes(const TextureImagePtr& image) noexcept {
    if (!image) return 0u;
    if (!image->rgba8.empty()) return static_cast<std::uint64_t>(image->rgba8.size());
    const auto w = static_cast<std::uint64_t>(std::max(0, image->width));
    const auto h = static_cast<std::uint64_t>(std::max(0, image->height));
    if (w && h && w <= std::numeric_limits<std::uint64_t>::max() / h / 4u) return w * h * 4u;
    return static_cast<std::uint64_t>(image->encoded.size());
}

static bool ReadAll(const std::wstring& path, std::vector<uint8_t>& bytes) {
    std::ifstream f(fs::path(path), std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    const std::streamoff sz = f.tellg();
    if (sz < 0 || static_cast<std::uint64_t>(sz) > kMaxWholeFileReadBytes) return false;
    f.seekg(0, std::ios::beg);
    try {
        bytes.resize(static_cast<std::size_t>(sz));
    } catch (const std::bad_alloc&) {
        bytes.clear();
        return false;
    }
    if (sz > 0) f.read(reinterpret_cast<char*>(bytes.data()), sz);
    return !!f || sz == 0;
}

static XMFLOAT3 Normalize3(const XMFLOAT3& v) {
    XMVECTOR x = XMLoadFloat3(&v);
    if (XMVectorGetX(XMVector3LengthSq(x)) < 1.0e-20f) return {0, 1, 0};
    x = XMVector3Normalize(x);
    XMFLOAT3 r{}; XMStoreFloat3(&r, x); return r;
}

static void ComputeTangents(ModelData& m) {
    if (m.vertices.empty() || m.indices.size() < 3) return;
    std::vector<XMFLOAT3> tan1(m.vertices.size(), {}), tan2(m.vertices.size(), {});

    auto accumulateRange = [&](uint32_t first, uint32_t count, bool useUv1) {
        const uint64_t end = std::min<uint64_t>((uint64_t)m.indices.size(), (uint64_t)first + count);
        for (uint64_t ii = first; ii + 2 < end; ii += 3) {
            uint32_t i0=m.indices[(size_t)ii], i1=m.indices[(size_t)ii+1], i2=m.indices[(size_t)ii+2];
            if (i0>=m.vertices.size() || i1>=m.vertices.size() || i2>=m.vertices.size()) continue;
            const Vertex& a=m.vertices[i0]; const Vertex& b=m.vertices[i1]; const Vertex& c=m.vertices[i2];
            const XMFLOAT2& ua=useUv1?a.uv1:a.uv0; const XMFLOAT2& ub=useUv1?b.uv1:b.uv0; const XMFLOAT2& uc=useUv1?c.uv1:c.uv0;
            const float x1=b.position.x-a.position.x,x2=c.position.x-a.position.x;
            const float y1=b.position.y-a.position.y,y2=c.position.y-a.position.y;
            const float z1=b.position.z-a.position.z,z2=c.position.z-a.position.z;
            const float s1=ub.x-ua.x,s2=uc.x-ua.x,t1=ub.y-ua.y,t2=uc.y-ua.y;
            const float det=s1*t2-s2*t1;if(std::abs(det)<1.0e-12f)continue;const float r=1.0f/det;
            XMFLOAT3 sdir{(t2*x1-t1*x2)*r,(t2*y1-t1*y2)*r,(t2*z1-t1*z2)*r};
            XMFLOAT3 tdir{(s1*x2-s2*x1)*r,(s1*y2-s2*y1)*r,(s1*z2-s2*z1)*r};
            for(uint32_t ix:{i0,i1,i2}){tan1[ix].x+=sdir.x;tan1[ix].y+=sdir.y;tan1[ix].z+=sdir.z;tan2[ix].x+=tdir.x;tan2[ix].y+=tdir.y;tan2[ix].z+=tdir.z;}
        }
    };

    if (!m.submeshes.empty()) {
        for (const auto& sm : m.submeshes) {
            bool useUv1=false;
            if (sm.materialIndex < m.materials.size()) useUv1 = m.materials[sm.materialIndex].normalSampling.texCoord == 1;
            accumulateRange(sm.indexStart,sm.indexCount,useUv1);
        }
    } else {
        accumulateRange(0,(uint32_t)m.indices.size(),false);
    }

    for(size_t i=0;i<m.vertices.size();++i){
        XMVECTOR n=XMLoadFloat3(&m.vertices[i].normal),t=XMLoadFloat3(&tan1[i]);
        if(XMVectorGetX(XMVector3LengthSq(t))<1.0e-16f){XMVECTOR axis=std::abs(m.vertices[i].normal.y)<0.95f?XMVectorSet(0,1,0,0):XMVectorSet(1,0,0,0);t=XMVector3Normalize(XMVector3Cross(axis,n));}
        else t=XMVector3Normalize(t-n*XMVectorGetX(XMVector3Dot(n,t)));
        XMVECTOR b=XMVector3Cross(n,t);float hand=XMVectorGetX(XMVector3Dot(b,XMLoadFloat3(&tan2[i])))<0.0f?-1.0f:1.0f;XMFLOAT3 tf{};XMStoreFloat3(&tf,t);m.vertices[i].tangent={tf.x,tf.y,tf.z,hand};
    }
}

static void FinalizeBounds(ModelData& m) {
    if (m.vertices.empty()) { m.boundsMin = {}; m.boundsMax = {}; return; }
    XMFLOAT3 mn{ FLT_MAX, FLT_MAX, FLT_MAX };
    XMFLOAT3 mx{ -FLT_MAX, -FLT_MAX, -FLT_MAX };
    for (const auto& v : m.vertices) {
        mn.x = std::min(mn.x, v.position.x); mn.y = std::min(mn.y, v.position.y); mn.z = std::min(mn.z, v.position.z);
        mx.x = std::max(mx.x, v.position.x); mx.y = std::max(mx.y, v.position.y); mx.z = std::max(mx.z, v.position.z);
    }
    m.boundsMin = mn; m.boundsMax = mx;
    if (m.materials.empty()) m.materials.push_back({});
    if (m.submeshes.empty() && !m.indices.empty()) m.submeshes.push_back({0, (uint32_t)m.indices.size(), 0, {}});
    for (auto& sm : m.submeshes) {
        XMVECTOR sum = XMVectorZero(); uint64_t count = 0;
        const uint64_t endIx = std::min<uint64_t>((uint64_t)m.indices.size(), (uint64_t)sm.indexStart + sm.indexCount);
        for (uint64_t ii = sm.indexStart; ii < endIx; ++ii) {
            const uint32_t vi = m.indices[(size_t)ii];
            if (vi >= m.vertices.size()) continue;
            sum += XMLoadFloat3(&m.vertices[vi].position); ++count;
        }
        if (count) XMStoreFloat3(&sm.center, sum / (float)count);
    }
    ComputeTangents(m);
}

// ---- WIC texture decoding ---------------------------------------------------

static bool DecodeWicSource(IWICBitmapSource* source, TextureImageData& out,
                            IWICImagingFactory* sharedFactory = nullptr,
                            unsigned maxEdgeOverride = 0u,
                            bool* outDownscaled = nullptr) {
    if (!source) return false;
    UINT w = 0, h = 0;
    if (FAILED(source->GetSize(&w, &h)) || w == 0 || h == 0) return false;
    ComPtr<IWICImagingFactory> ownedFactory;
    IWICImagingFactory* factory = sharedFactory;
    if (!factory) {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&ownedFactory)))) return false;
        factory = ownedFactory.Get();
    }

    const UINT limitEdge = maxEdgeOverride > 0u
        ? std::min<UINT>(maxEdgeOverride, kMaxPreviewTextureEdge)
        : kMaxPreviewTextureEdge;
    IWICBitmapSource* decodeSource = source;
    ComPtr<IWICBitmapScaler> scaler;
    if (w > limitEdge || h > limitEdge) {
        const double scale = std::min(static_cast<double>(limitEdge) / w,
                                      static_cast<double>(limitEdge) / h);
        const UINT scaledW = std::max<UINT>(1u, static_cast<UINT>(std::floor(w * scale + 0.5)));
        const UINT scaledH = std::max<UINT>(1u, static_cast<UINT>(std::floor(h * scale + 0.5)));
        const WICBitmapInterpolationMode mode = (maxEdgeOverride > 0u && maxEdgeOverride < kMaxPreviewTextureEdge)
            ? WICBitmapInterpolationModeLinear
            : WICBitmapInterpolationModeFant;
        if (FAILED(factory->CreateBitmapScaler(&scaler)) ||
            FAILED(scaler->Initialize(source, scaledW, scaledH, mode))) return false;
        decodeSource = scaler.Get();
        w = scaledW; h = scaledH;
        if (outDownscaled) *outDownscaled = true;
    }
    const std::uint64_t bytes = static_cast<std::uint64_t>(w) * h * 4u;
    if (bytes == 0u || bytes > kMaxDecodedTextureBytes || bytes > UINT_MAX) return false;
    ComPtr<IWICFormatConverter> conv;
    if (FAILED(factory->CreateFormatConverter(&conv))) return false;
    if (FAILED(conv->Initialize(decodeSource, GUID_WICPixelFormat32bppRGBA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom))) return false;
    out.width = static_cast<int>(w); out.height = static_cast<int>(h);
    out.rgba8.resize(static_cast<size_t>(bytes));
    const UINT stride = w * 4u;
    return SUCCEEDED(conv->CopyPixels(nullptr, stride, static_cast<UINT>(bytes), out.rgba8.data()));
}

static TextureImagePtr LoadWicFile(const std::wstring& path, IWICImagingFactory* sharedFactory = nullptr,
                                   unsigned maxEdgeOverride = 0u, bool* outDownscaled = nullptr) {
    ComPtr<IWICImagingFactory> ownedFactory;
    IWICImagingFactory* factory = sharedFactory;
    if (!factory) {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&ownedFactory)))) return {};
        factory = ownedFactory.Get();
    }
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnLoad, &decoder))) return {};
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return {};
    auto img = std::make_shared<TextureImageData>();
    if (!DecodeWicSource(frame.Get(), *img, factory, maxEdgeOverride, outDownscaled)) return {};
    img->sourceLabel = path;
    return img;
}

static TextureImagePtr LoadWicMemory(const void* data, size_t size, const std::wstring& label,
                                     IWICImagingFactory* sharedFactory = nullptr,
                                     unsigned maxEdgeOverride = 0u, bool* outDownscaled = nullptr) {
    if (!data || size == 0 || size > 0xffffffffu) return {};
    ComPtr<IWICImagingFactory> ownedFactory;
    IWICImagingFactory* factory = sharedFactory;
    if (!factory) {
        if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&ownedFactory)))) return {};
        factory = ownedFactory.Get();
    }
    ComPtr<IWICStream> stream;
    if (FAILED(factory->CreateStream(&stream))) return {};
    if (FAILED(stream->InitializeFromMemory((BYTE*)data, (DWORD)size))) return {};
    ComPtr<IWICBitmapDecoder> decoder;
    if (FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnLoad, &decoder))) return {};
    ComPtr<IWICBitmapFrameDecode> frame;
    if (FAILED(decoder->GetFrame(0, &frame))) return {};
    auto img = std::make_shared<TextureImageData>();
    if (!DecodeWicSource(frame.Get(), *img, factory, maxEdgeOverride, outDownscaled)) return {};
    img->sourceLabel = label;
    return img;
}


static std::vector<uint8_t> DecodeBase64(const char* s, size_t n) {
    static int8_t table[256]; static bool init = false;
    if (!init) {
        std::fill(std::begin(table), std::end(table), (int8_t)-1);
        const char* chars = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        for (int i=0;i<64;++i) table[(unsigned char)chars[i]]=(int8_t)i;
        init = true;
    }
    std::vector<uint8_t> out; out.reserve(n * 3 / 4 + 3);
    uint32_t acc = 0; int bits = 0;
    for (size_t i=0;i<n;++i) {
        unsigned char c=(unsigned char)s[i]; if (c=='=') break;
        int v=table[c]; if (v<0) continue;
        acc=(acc<<6)|(uint32_t)v; bits+=6;
        if(bits>=8){bits-=8;out.push_back((uint8_t)((acc>>bits)&0xff));}
    }
    return out;
}

static uint16_t ReadLe16(const uint8_t* p) { return (uint16_t)p[0] | ((uint16_t)p[1] << 8); }
static uint32_t ReadLe32(const uint8_t* p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }

static TextureImagePtr DecodeTgaMemory(const void* dataPtr, size_t size, const std::wstring& label) {
    const uint8_t* data = static_cast<const uint8_t*>(dataPtr);
    if (!data || size < 18) return {};
    const uint8_t idLength=data[0], colorMapType=data[1], imageType=data[2], bpp=data[16], desc=data[17];
    const uint16_t w=ReadLe16(data+12), h=ReadLe16(data+14);
    if(colorMapType!=0 || w==0 || h==0 || w>kMaxPreviewTextureEdge || h>kMaxPreviewTextureEdge) return {};
    const bool trueColor=imageType==2||imageType==10, gray=imageType==3||imageType==11, rle=imageType==10||imageType==11;
    if(!trueColor&&!gray) return {};
    if(trueColor && bpp!=16 && bpp!=24 && bpp!=32) return {};
    if(gray && bpp!=8 && bpp!=16) return {};
    const size_t pixelBytes=(size_t)bpp/8u, pixelCount=(size_t)w*(size_t)h;
    size_t pos=18u+(size_t)idLength; if(pos>size) return {};
    auto img=std::make_shared<TextureImageData>(); img->width=w; img->height=h; img->sourceLabel=label;
    img->rgba8.resize(pixelCount*4u);
    const bool topOrigin=(desc&0x20u)!=0, rightOrigin=(desc&0x10u)!=0;
    auto writePixel=[&](size_t seq,const uint8_t* px){
        size_t sx=seq%(size_t)w, sy=seq/(size_t)w; size_t x=rightOrigin?((size_t)w-1u-sx):sx; size_t y=topOrigin?sy:((size_t)h-1u-sy);
        uint8_t r=0,g=0,b=0,a=255;
        if(trueColor){
            if(bpp==16){uint16_t v=ReadLe16(px);b=(uint8_t)(((v>>0)&31u)*255u/31u);g=(uint8_t)(((v>>5)&31u)*255u/31u);r=(uint8_t)(((v>>10)&31u)*255u/31u);a=(v&0x8000u)?255:((desc&0x0fu)?0:255);}
            else {b=px[0];g=px[1];r=px[2];if(bpp==32)a=px[3];}
        } else {r=g=b=px[0]; if(bpp==16)a=px[1];}
        size_t di=(y*(size_t)w+x)*4u;img->rgba8[di]=r;img->rgba8[di+1]=g;img->rgba8[di+2]=b;img->rgba8[di+3]=a;
    };
    size_t outPixel=0;
    if(!rle){
        if(pixelCount> (size-pos)/pixelBytes) return {};
        for(;outPixel<pixelCount;++outPixel){writePixel(outPixel,data+pos);pos+=pixelBytes;}
    }else{
        std::array<uint8_t,4> px{};
        while(outPixel<pixelCount){
            if(pos>=size)return{};uint8_t ph=data[pos++];size_t count=(size_t)(ph&0x7fu)+1u;if(count>pixelCount-outPixel)return{};
            if(ph&0x80u){if(pos+pixelBytes>size)return{};std::memcpy(px.data(),data+pos,pixelBytes);pos+=pixelBytes;for(size_t i=0;i<count;++i)writePixel(outPixel++,px.data());}
            else {if(count>(size-pos)/pixelBytes)return{};for(size_t i=0;i<count;++i){writePixel(outPixel++,data+pos);pos+=pixelBytes;}}
        }
    }
    return img;
}

static TextureImagePtr LoadTgaFile(const std::wstring& path) {
    std::vector<uint8_t> bytes;if(!ReadAll(path,bytes))return{};return DecodeTgaMemory(bytes.data(),bytes.size(),path);
}

static TextureImagePtr DecodeDdsMemory(const void* dataPtr,size_t size,const std::wstring& label){
    const uint8_t* data=static_cast<const uint8_t*>(dataPtr);if(!data||size<128||std::memcmp(data,"DDS ",4)!=0||ReadLe32(data+4)!=124)return{};
    const uint32_t h=ReadLe32(data+12),w=ReadLe32(data+16);if(!w||!h||w>kMaxPreviewTextureEdge||h>kMaxPreviewTextureEdge)return{};
    auto img=std::make_shared<TextureImageData>();img->width=(int)w;img->height=(int)h;img->storage=TextureStorage::Dds;img->encoded.assign(data,data+size);img->sourceLabel=label;return img;
}

static TextureImagePtr LoadDdsFile(const std::wstring& path){std::vector<uint8_t>bytes;if(!ReadAll(path,bytes))return{};return DecodeDdsMemory(bytes.data(),bytes.size(),path);}

static TextureImagePtr LoadTextureFile(const std::wstring& path){
    const std::wstring ext=LowerExt(path);if(ext==L".tga")return LoadTgaFile(path);if(ext==L".dds")return LoadDdsFile(path);return LoadWicFile(path);
}
static TextureImagePtr LoadTextureMemory(const void* data,size_t size,const std::wstring& label){
    if(data&&size>=4&&std::memcmp(data,"DDS ",4)==0)return DecodeDdsMemory(data,size,label);
    if(LowerExt(label)==L".tga")return DecodeTgaMemory(data,size,label);
    return LoadWicMemory(data,size,label);
}

static std::atomic<std::uint64_t> gHdrDecodeCount{0};
static std::atomic<std::uint64_t> gTextureDecodeCount{0};

LoaderMetrics GetLoaderMetrics() {
    LoaderMetrics m;
    m.hdrDecodeCount = gHdrDecodeCount.load(std::memory_order_relaxed);
    m.textureDecodeCount = gTextureDecodeCount.load(std::memory_order_relaxed);
    m.totalBrowse2DDecodeCount = m.hdrDecodeCount + m.textureDecodeCount;
    return m;
}

void ResetLoaderMetrics() {
    gHdrDecodeCount.store(0, std::memory_order_relaxed);
    gTextureDecodeCount.store(0, std::memory_order_relaxed);
}

static bool IsImageExt(const std::wstring& ext) {
    return HasFormatFeature(DescribeFormat(ext).features, FormatFeature::PbrCandidate);
}

bool LoadTexturePreview(const std::wstring& path,TextureImagePtr& out,std::wstring& error){
    gTextureDecodeCount.fetch_add(1, std::memory_order_relaxed);
    out=LoadTextureFile(path);
    if(!out||out->empty()){error=L"无法解码这张 TGA/DDS 图片。";return false;}
    return true;
}

// ---- ufbx ------------------------------------------------------------------

static TextureImagePtr LoadUfbxTexture(const ufbx_material_map& map, const std::wstring& modelPath,
                                       std::unordered_map<std::wstring, TextureImagePtr>& cache) {
    const ufbx_texture* tex = map.texture;
    if (!tex) return {};
    if (tex->content.data && tex->content.size) {
        auto embedded=LoadTextureMemory(tex->content.data,tex->content.size,UfbxStringToWide(tex->relative_filename));
        if(embedded)return embedded;
    }
    std::array<ufbx_string,3> names{tex->filename, tex->relative_filename, tex->absolute_filename};
    for (ufbx_string us : names) {
        std::wstring p = UfbxStringToWide(us); if (p.empty()) continue;
        fs::path candidate(p);
        if (!candidate.is_absolute()) candidate = fs::path(modelPath).parent_path() / candidate;
        std::error_code ec; candidate = fs::weakly_canonical(candidate, ec); if (ec) candidate = candidate.lexically_normal();
        const std::wstring key = Lower(candidate.wstring());
        auto it = cache.find(key); if (it != cache.end()) return it->second;
        if (fs::exists(candidate, ec)) {
            auto img=LoadTextureFile(candidate.wstring()); cache[key]=img; if(img) return img;
        }
    }
    return {};
}

static uint32_t FloatBits(float v) { uint32_t u = 0; std::memcpy(&u, &v, sizeof(u)); return u; }
struct VertexKey {
    uint32_t v[8]{};
    bool operator==(const VertexKey& o) const { return std::memcmp(v, o.v, sizeof(v)) == 0; }
};
struct VertexKeyHash {
    size_t operator()(const VertexKey& k) const noexcept {
        size_t h = 1469598103934665603ull;
        for (uint32_t x : k.v) { h ^= x; h *= 1099511628211ull; }
        return h;
    }
};
static VertexKey MakeVertexKey(const Vertex& x) {
    return {{FloatBits(x.position.x),FloatBits(x.position.y),FloatBits(x.position.z),
             FloatBits(x.normal.x),FloatBits(x.normal.y),FloatBits(x.normal.z),
             FloatBits(x.uv0.x),FloatBits(x.uv0.y)}};
}

static bool LoadUfbxModel(const std::wstring& path, ModelData& out, std::wstring& error, bool collectTopology) {
    ShadingTopologyCollector topology(collectTopology, shading::Identity::IndexedWithSeams);
    const std::string utf8 = WideToUtf8(path);
    ufbx_load_opts opts{};
    opts.generate_missing_normals = true;
    opts.ignore_missing_external_files = true;
    opts.load_external_files = true;
    opts.use_blender_pbr_material = true;
    opts.target_axes = ufbx_axes_left_handed_y_up;
    opts.target_unit_meters = 1.0;
    opts.space_conversion = UFBX_SPACE_CONVERSION_ADJUST_TRANSFORMS;
    ufbx_error uerr{};
    ufbx_scene* scene = ufbx_load_file(utf8.c_str(), &opts, &uerr);
    if (!scene) {
        error = L"ufbx: " + Utf8ToWide(std::string(uerr.description.data ? uerr.description.data : "load failed"));
        return false;
    }

    out = {};
    out.sourcePath = path;
    out.formatLabel = LowerExt(path) == L".obj" ? L"OBJ" : L"FBX";

    std::unordered_map<const ufbx_material*, uint32_t> matMap;
    std::unordered_map<std::wstring, TextureImagePtr> texCache;
    std::unordered_set<const TextureImageData*> budgetTextures;
    std::uint64_t decodedTextureBytes = 0u;
    bool budgetExceeded = false;
    auto accountTexture = [&](const TextureImagePtr& image) {
        if (!image || !budgetTextures.insert(image.get()).second) return true;
        const std::uint64_t bytes = TextureBudgetBytes(image);
        if (bytes > kMaxDecodedTextureBytes - std::min(kMaxDecodedTextureBytes, decodedTextureBytes)) {
            budgetExceeded = true; return false;
        }
        decodedTextureBytes += bytes; return true;
    };
    out.materials.push_back({});
    auto getMaterial = [&](const ufbx_material* mat) -> uint32_t {
        if (!mat) return 0;
        auto it = matMap.find(mat); if (it != matMap.end()) return it->second;
        MaterialData md{};
        md.sourceAuthored = true;
        const auto& pbr = mat->pbr;
        const auto& fbx = mat->fbx;
        if (pbr.base_color.has_value) {
            md.baseColor = {(float)pbr.base_color.value_vec4.x, (float)pbr.base_color.value_vec4.y,
                            (float)pbr.base_color.value_vec4.z,
                            pbr.base_color.value_components >= 4 ? (float)pbr.base_color.value_vec4.w : 1.0f};
        } else if (fbx.diffuse_color.has_value) {
            md.baseColor = {(float)fbx.diffuse_color.value_vec3.x, (float)fbx.diffuse_color.value_vec3.y,
                            (float)fbx.diffuse_color.value_vec3.z, 1.0f};
        }
        if (pbr.roughness.has_value) md.roughness = std::clamp((float)pbr.roughness.value_real, 0.02f, 1.0f);
        if (pbr.metalness.has_value) md.metallic = std::clamp((float)pbr.metalness.value_real, 0.0f, 1.0f);
        if (pbr.ambient_occlusion.has_value) md.ao = std::clamp((float)pbr.ambient_occlusion.value_real, 0.0f, 1.0f);
        if (pbr.opacity.has_value) md.opacity = std::clamp((float)pbr.opacity.value_real, 0.0f, 1.0f);

        md.baseColorTexture = LoadUfbxTexture(pbr.base_color.texture ? pbr.base_color : fbx.diffuse_color, path, texCache);
        md.normalTexture = LoadUfbxTexture(pbr.normal_map.texture ? pbr.normal_map : fbx.normal_map, path, texCache);
        md.roughnessTexture = LoadUfbxTexture(pbr.roughness, path, texCache);
        md.metallicTexture = LoadUfbxTexture(pbr.metalness, path, texCache);
        md.aoTexture = LoadUfbxTexture(pbr.ambient_occlusion, path, texCache);
        md.heightTexture = LoadUfbxTexture(pbr.displacement_map.texture ? pbr.displacement_map : fbx.displacement, path, texCache);
        md.opacityTexture = LoadUfbxTexture(pbr.opacity, path, texCache);
        if (md.opacityTexture || md.opacity < 0.999f || md.baseColor.w < 0.999f) md.alphaMode = AlphaMode::Blend;
        if (out.materials.size() >= kMaxPreviewMaterials ||
            !accountTexture(md.baseColorTexture) || !accountTexture(md.normalTexture) ||
            !accountTexture(md.roughnessTexture) || !accountTexture(md.metallicTexture) ||
            !accountTexture(md.aoTexture) || !accountTexture(md.heightTexture) ||
            !accountTexture(md.opacityTexture)) {
            budgetExceeded = true; return 0;
        }

        uint32_t ix = (uint32_t)out.materials.size();
        out.materials.push_back(std::move(md)); matMap[mat] = ix; return ix;
    };

    std::unordered_set<uint64_t> seenPolyEdges;
    auto recordPolyEdge = [&](uint32_t a, uint32_t b) {
        if (a == b || out.wireframeEdgeIndices.size() + 2u > kMaxPreviewIndices * 2u) return;
        const uint32_t lo = a < b ? a : b;
        const uint32_t hi = a < b ? b : a;
        const uint64_t key = (static_cast<uint64_t>(lo) << 32u) | static_cast<uint64_t>(hi);
        if (seenPolyEdges.insert(key).second) {
            out.wireframeEdgeIndices.push_back(a);
            out.wireframeEdgeIndices.push_back(b);
        }
    };

    for (size_t ni = 0; ni < scene->nodes.count; ++ni) {
        ufbx_node* node = scene->nodes[ni];
        if (!node || !node->mesh) continue;
        ufbx_mesh* mesh = node->mesh;
        if (!mesh->vertex_position.exists) continue;
        if (mesh->max_face_triangles > kMaxPreviewIndices / 3u) { budgetExceeded = true; break; }
        ufbx_matrix normalMatrix = ufbx_matrix_for_normals(&node->geometry_to_world);
        const bool reverseWinding = ufbx_matrix_determinant(&node->geometry_to_world) < 0.0;
        std::vector<uint32_t> tri(std::max<size_t>(3, mesh->max_face_triangles * 3));
        std::unordered_map<VertexKey,uint32_t,VertexKeyHash> vertexMap;
        vertexMap.reserve(256);

        auto getVertex = [&](uint32_t corner) -> uint32_t {
            ufbx_vec3 p = ufbx_transform_position(&node->geometry_to_world, mesh->vertex_position[corner]);
            ufbx_vec3 n{0.0, 1.0, 0.0};
            if (mesh->vertex_normal.exists) {
                n = ufbx_transform_direction(&normalMatrix, mesh->vertex_normal[corner]);
                double len = std::sqrt(n.x*n.x + n.y*n.y + n.z*n.z);
                if (len > 1e-20) { n.x/=len; n.y/=len; n.z/=len; }
            }
            ufbx_vec2 uv{0.0, 0.0}; if (mesh->vertex_uv.exists) uv = mesh->vertex_uv[corner];
            Vertex v{};
            v.position = {(float)p.x,(float)p.y,(float)p.z};
            v.normal = {(float)n.x,(float)n.y,(float)n.z};
            v.uv0 = {(float)uv.x, 1.0f-(float)uv.y};
            v.uv1 = v.uv0;
            VertexKey key = MakeVertexKey(v);
            auto found = vertexMap.find(key); if (found != vertexMap.end()) return found->second;
            if (out.vertices.size() >= kMaxPreviewVertices) { budgetExceeded = true; return 0u; }
            uint32_t vi = (uint32_t)out.vertices.size(); out.vertices.push_back(v); vertexMap.emplace(key, vi); return vi;
        };
        auto emitFace = [&](ufbx_face face) {
            if (face.num_indices < 3 || budgetExceeded) return;
            uint32_t numTris = ufbx_triangulate_face(tri.data(), tri.size(), mesh, face);
            if (numTris == 0u) return;
            if (reverseWinding) {
                for (uint32_t t = 0u; t < numTris; ++t) {
                    std::swap(tri[t * 3u + 1u], tri[t * 3u + 2u]);
                }
            }
            const std::uint64_t add = static_cast<std::uint64_t>(numTris) * 3u;
            if (add > kMaxPreviewIndices - std::min<std::uint64_t>(kMaxPreviewIndices, out.indices.size())) { budgetExceeded = true; return; }
            const bool validBoundary = face.index_begin <= mesh->num_indices &&
                face.num_indices <= mesh->num_indices-face.index_begin;
            if (!validBoundary) topology.Disable();
            const bool capture = topology.BeginFace(face.num_indices, static_cast<size_t>(add), ni);
            for (uint32_t ti = 0; ti < numTris * 3; ++ti) {
                const uint32_t vi = getVertex(tri[ti]);
                if (budgetExceeded) return;
                out.indices.push_back(vi);
                if (capture) {
                    const uint32_t origLocal = tri[ti] - face.index_begin;
                    const uint32_t mappedLocal = (reverseWinding && origLocal < face.num_indices)
                        ? (face.num_indices - 1u - origLocal)
                        : origLocal;
                    topology.TriangleCorner(ti, mappedLocal);
                }
            }
            if (face.num_indices >= 3 && face.index_begin + face.num_indices <= mesh->num_indices) {
                uint32_t firstV = 0u;
                uint32_t prevV = 0u;
                for (uint32_t fi = 0; fi < face.num_indices; ++fi) {
                    const uint32_t origFi = reverseWinding ? (face.num_indices - 1u - fi) : fi;
                    const uint32_t cornerIndex = face.index_begin + origFi;
                    const uint32_t vi = getVertex(cornerIndex);
                    if (budgetExceeded) return;
                    if (capture) topology.Corner(fi, mesh->vertex_indices[cornerIndex], vi);
                    if (fi == 0u) {
                        firstV = vi;
                    } else {
                        recordPolyEdge(prevV, vi);
                    }
                    prevV = vi;
                }
                if (face.num_indices >= 3u) recordPolyEdge(prevV, firstV);
            }
            if (face.num_indices == 3) ++out.sourceFaces.triangles;
            else if (face.num_indices == 4) ++out.sourceFaces.quads;
            else ++out.sourceFaces.ngons;
        };

        if (mesh->material_parts.count > 0) {
            for (size_t pi = 0; pi < mesh->material_parts.count; ++pi) {
                const ufbx_mesh_part& part = mesh->material_parts[pi];
                const ufbx_material* mat = pi < node->materials.count ? node->materials[pi] :
                                           (pi < mesh->materials.count ? mesh->materials[pi] : nullptr);
                const uint32_t start = (uint32_t)out.indices.size();
                for (size_t fi = 0; fi < part.face_indices.count; ++fi) {
                    uint32_t faceIx = part.face_indices[fi];
                    if (faceIx < mesh->faces.count) emitFace(mesh->faces[faceIx]);
                }
                const uint32_t count = (uint32_t)out.indices.size() - start;
                if (count) out.submeshes.push_back({start, count, getMaterial(mat), {}});
            }
        } else {
            const uint32_t start = (uint32_t)out.indices.size();
            for (size_t fi = 0; fi < mesh->faces.count; ++fi) emitFace(mesh->faces[fi]);
            const uint32_t count = (uint32_t)out.indices.size() - start;
            if (count) out.submeshes.push_back({start, count, 0, {}});
        }
    }

    ufbx_free_scene(scene);
    if (budgetExceeded) { out = {}; error = L"模型几何/材质/纹理超过预览安全预算。"; return false; }
    if (out.empty()) { error = L"文件里没有可显示的三角网格。"; return false; }
    if (out.sourceFaces.quads == 0u && out.sourceFaces.ngons == 0u) {
        out.wireframeEdgeIndices.clear();
        out.wireframeEdgeIndices.shrink_to_fit();
    }
    FinalizeBounds(out); topology.Finish(out); return true;
}

// ---- cgltf -----------------------------------------------------------------

static cgltf_result CgltfRead(const cgltf_memory_options* mo, const cgltf_file_options*, const char* path, cgltf_size* size, void** data) {
    std::wstring w = Utf8ToWide(path ? std::string(path) : std::string());
    std::vector<uint8_t> bytes;
    if (!ReadAll(w, bytes)) return cgltf_result_file_not_found;
    void* p = mo->alloc_func ? mo->alloc_func(mo->user_data, bytes.size()) : std::malloc(bytes.size());
    if (!p && !bytes.empty()) return cgltf_result_out_of_memory;
    if (!bytes.empty()) std::memcpy(p, bytes.data(), bytes.size());
    *size = bytes.size(); *data = p; return cgltf_result_success;
}
static void CgltfRelease(const cgltf_memory_options* mo, const cgltf_file_options*, void* data, cgltf_size) {
    if (mo->free_func) mo->free_func(mo->user_data, data); else std::free(data);
}

static float Determinant3(const float m[16]) {
    const float a00=m[0],a01=m[4],a02=m[8],a10=m[1],a11=m[5],a12=m[9],a20=m[2],a21=m[6],a22=m[10];
    return a00*(a11*a22-a12*a21)-a01*(a10*a22-a12*a20)+a02*(a10*a21-a11*a20);
}
static XMFLOAT3 TransformPoint(const float m[16], const XMFLOAT3& p) {
    return { m[0]*p.x + m[4]*p.y + m[8]*p.z + m[12],
             m[1]*p.x + m[5]*p.y + m[9]*p.z + m[13],
            -(m[2]*p.x + m[6]*p.y + m[10]*p.z + m[14]) };
}
static XMFLOAT3 TransformDirection(const float m[16], const XMFLOAT3& n) {
    XMFLOAT3 v{ m[0]*n.x + m[4]*n.y + m[8]*n.z,
                m[1]*n.x + m[5]*n.y + m[9]*n.z,
               -(m[2]*n.x + m[6]*n.y + m[10]*n.z) };
    return Normalize3(v);
}
static XMFLOAT3 TransformNormal(const float m[16], const XMFLOAT3& n) {
    // inverse-transpose of the node's 3x3 linear transform, then RH->LH Z flip.
    const float a00=m[0],a01=m[4],a02=m[8],a10=m[1],a11=m[5],a12=m[9],a20=m[2],a21=m[6],a22=m[10];
    const float c00=a11*a22-a12*a21, c01=a12*a20-a10*a22, c02=a10*a21-a11*a20;
    const float c10=a02*a21-a01*a22, c11=a00*a22-a02*a20, c12=a01*a20-a00*a21;
    const float c20=a01*a12-a02*a11, c21=a02*a10-a00*a12, c22=a00*a11-a01*a10;
    XMFLOAT3 v{ c00*n.x+c01*n.y+c02*n.z,
                c10*n.x+c11*n.y+c12*n.z,
               -(c20*n.x+c21*n.y+c22*n.z) };
    return Normalize3(v);
}

static TextureImagePtr LoadCgltfImage(const cgltf_texture_view& tv, const std::wstring& modelPath,
                                      std::unordered_map<const cgltf_image*, TextureImagePtr>& cache,
                                      IWICImagingFactory* sharedFactory = nullptr,
                                      unsigned maxEdgeOverride = 0u,
                                      bool* outDownscaled = nullptr) {
    if (!tv.texture) return {};
    const cgltf_image* image = tv.texture->image;
    if (!image && tv.texture->has_webp) image = tv.texture->webp_image;
    if (!image) return {};
    auto ci = cache.find(image); if (ci != cache.end()) return ci->second;
    TextureImagePtr result;
    if (image->buffer_view) {
        const uint8_t* ptr = cgltf_buffer_view_data(image->buffer_view);
        if (ptr && image->buffer_view->size) {
            result = LoadWicMemory(ptr, image->buffer_view->size, L"GLB embedded image",
                                   sharedFactory, maxEdgeOverride, outDownscaled);
        }
    } else if (image->uri) {
        std::string uri=image->uri;
        if (uri.rfind("data:",0)==0) {
            size_t comma=uri.find(',');
            if(comma!=std::string::npos && uri.substr(0,comma).find(";base64")!=std::string::npos) {
                auto bytes=DecodeBase64(uri.data()+comma+1,uri.size()-comma-1);
                result=LoadWicMemory(bytes.data(),bytes.size(),L"glTF data URI",
                                     sharedFactory, maxEdgeOverride, outDownscaled);
            }
        } else {
            std::vector<char> decoded(uri.begin(), uri.end()); decoded.push_back('\0');
            cgltf_size len=cgltf_decode_uri(decoded.data());
            std::string dec(decoded.data(), (size_t)len);
            fs::path p=fs::path(modelPath).parent_path()/Utf8ToWide(dec);
            result=LoadWicFile(p.lexically_normal().wstring(), sharedFactory, maxEdgeOverride, outDownscaled);
        }
    }
    cache[image]=result; return result;
}

static void PredecodeCgltfImagesParallel(
    const cgltf_data* data,
    std::unordered_map<const cgltf_image*, TextureImagePtr>& imgCache,
    unsigned maxEdgeOverride,
    bool* outAnyDownscaled) {
    if (!data) return;
    std::vector<const cgltf_image*> uniqueImages;
    std::unordered_set<const cgltf_image*> seen;
    auto collect = [&](const cgltf_texture_view& tv) {
        if (!tv.texture) return;
        const cgltf_image* image = tv.texture->image;
        if (!image && tv.texture->has_webp) image = tv.texture->webp_image;
        if (!image || !image->buffer_view) return;
        const uint8_t* ptr = cgltf_buffer_view_data(image->buffer_view);
        if (!ptr || image->buffer_view->size == 0u) return;
        if (seen.insert(image).second) uniqueImages.push_back(image);
    };
    for (cgltf_size mi = 0; mi < data->materials_count; ++mi) {
        const auto& mat = data->materials[mi];
        if (mat.has_pbr_metallic_roughness) {
            collect(mat.pbr_metallic_roughness.base_color_texture);
            collect(mat.pbr_metallic_roughness.metallic_roughness_texture);
        }
        if (mat.normal_texture.texture) collect(mat.normal_texture);
        if (mat.occlusion_texture.texture) collect(mat.occlusion_texture);
    }
    if (uniqueImages.empty()) return;

    const size_t count = uniqueImages.size();
    std::vector<TextureImagePtr> decoded(count);
    std::atomic<bool> anyDownscaled{false};
    std::atomic<size_t> nextIndex{0u};
    const unsigned workerCount = (count >= 2u)
        ? std::min<unsigned>(4u, static_cast<unsigned>(count))
        : 1u;
    struct PoolContext {
        const std::vector<const cgltf_image*>* images;
        std::vector<TextureImagePtr>* decoded;
        std::atomic<bool>* anyDownscaled;
        std::atomic<size_t>* nextIndex;
        unsigned maxEdgeOverride;
    } ctx{&uniqueImages, &decoded, &anyDownscaled, &nextIndex, maxEdgeOverride};
    auto runWorker = [](PoolContext* c) {
        const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        ComPtr<IWICImagingFactory> factory;
        (void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
        const size_t total = c->images->size();
        for (;;) {
            const size_t idx = c->nextIndex->fetch_add(1u, std::memory_order_relaxed);
            if (idx >= total) break;
            const cgltf_image* image = (*c->images)[idx];
            const uint8_t* ptr = cgltf_buffer_view_data(image->buffer_view);
            bool downscaled = false;
            (*c->decoded)[idx] = LoadWicMemory(ptr, image->buffer_view->size, L"GLB embedded image",
                                               factory.Get(), c->maxEdgeOverride, &downscaled);
            if (downscaled) c->anyDownscaled->store(true, std::memory_order_relaxed);
        }
        factory.Reset();
        if (SUCCEEDED(comHr)) CoUninitialize();
    };
    if (workerCount <= 1u) {
        runWorker(&ctx);
    } else {
        auto tpCallback = [](PTP_CALLBACK_INSTANCE, PVOID param, PTP_WORK) {
            auto* c = static_cast<PoolContext*>(param);
            // Inline execution helper (MSVC allows stateless lambda decay)
            const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            ComPtr<IWICImagingFactory> factory;
            (void)CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
            const size_t total = c->images->size();
            for (;;) {
                const size_t idx = c->nextIndex->fetch_add(1u, std::memory_order_relaxed);
                if (idx >= total) break;
                const cgltf_image* image = (*c->images)[idx];
                const uint8_t* ptr = cgltf_buffer_view_data(image->buffer_view);
                bool downscaled = false;
                (*c->decoded)[idx] = LoadWicMemory(ptr, image->buffer_view->size, L"GLB embedded image",
                                                   factory.Get(), c->maxEdgeOverride, &downscaled);
                if (downscaled) c->anyDownscaled->store(true, std::memory_order_relaxed);
            }
            factory.Reset();
            if (SUCCEEDED(comHr)) CoUninitialize();
        };
        PTP_WORK work = CreateThreadpoolWork(tpCallback, &ctx, nullptr);
        if (work) {
            for (unsigned i = 1u; i < workerCount; ++i) SubmitThreadpoolWork(work);
            runWorker(&ctx);
            WaitForThreadpoolWorkCallbacks(work, FALSE);
            CloseThreadpoolWork(work);
        } else {
            runWorker(&ctx);
        }
    }
    for (size_t i = 0; i < count; ++i) {
        imgCache[uniqueImages[i]] = std::move(decoded[i]);
    }
    if (outAnyDownscaled && anyDownscaled.load(std::memory_order_relaxed)) {
        *outAnyDownscaled = true;
    }
}

static TextureWrap CgltfWrap(cgltf_wrap_mode mode) {
    if (mode == cgltf_wrap_mode_clamp_to_edge) return TextureWrap::Clamp;
    if (mode == cgltf_wrap_mode_mirrored_repeat) return TextureWrap::Mirror;
    return TextureWrap::Repeat;
}
static TextureSamplingData CgltfSampling(const cgltf_texture_view& tv) {
    TextureSamplingData s{};
    int tc = tv.texcoord;
    if (tv.has_transform) {
        s.offset = {tv.transform.offset[0], tv.transform.offset[1]};
        s.scale = {tv.transform.scale[0], tv.transform.scale[1]};
        s.rotation = tv.transform.rotation;
        if (tv.transform.has_texcoord) tc = tv.transform.texcoord;
    }
    s.texCoord = (uint8_t)(tc == 1 ? 1 : 0);
    if (tv.texture && tv.texture->sampler) {
        const cgltf_sampler* sampler=tv.texture->sampler;
        s.wrapU = CgltfWrap(sampler->wrap_s);
        s.wrapV = CgltfWrap(sampler->wrap_t);
        const bool nearestMag=sampler->mag_filter==cgltf_filter_type_nearest;
        const bool nearestMin=sampler->min_filter==cgltf_filter_type_nearest||sampler->min_filter==cgltf_filter_type_nearest_mipmap_nearest;
        if(nearestMag&&nearestMin)s.filter=TextureFilter::Nearest;
    }
    return s;
}

static bool LoadGltfModel(const std::wstring& path, ModelData& out, std::wstring& error,
                          bool collectTopology, unsigned maxTextureEdge = 0u,
                          bool deferHeavyTopology = false, bool* outHadDownscaled = nullptr) {
    std::vector<uint8_t> bytes;
    if (!ReadAll(path, bytes)) { error = L"无法读取文件。"; return false; }
    cgltf_options opts{}; opts.file.read = CgltfRead; opts.file.release = CgltfRelease;
    cgltf_data* data = nullptr;
    cgltf_result r = cgltf_parse(&opts, bytes.data(), bytes.size(), &data);
    if (r != cgltf_result_success || !data) { error = L"cgltf 解析失败。"; return false; }
    std::string utf8 = WideToUtf8(path);
    r = cgltf_load_buffers(&opts, data, utf8.c_str());
    if (r != cgltf_result_success) { cgltf_free(data); error = L"glTF 外部 buffer 读取失败。"; return false; }
    r = cgltf_validate(data);
    if (r != cgltf_result_success) { cgltf_free(data); error = L"glTF 结构校验失败。"; return false; }
    if (data->materials_count > kMaxPreviewMaterials) { cgltf_free(data); error = L"glTF 材质数量超过预览安全上限。"; return false; }

    // Pre-count geometry so vectors reserve once and heavy models can defer
    // synchronous shading-topology construction.
    std::uint64_t totalVerts = 0u, totalIndices = 0u;
    for (cgltf_size ni = 0; ni < data->nodes_count; ++ni) {
        cgltf_node* node = &data->nodes[ni];
        if (!node->mesh) continue;
        for (cgltf_size pi = 0; pi < node->mesh->primitives_count; ++pi) {
            const cgltf_primitive& prim = node->mesh->primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles && prim.type != cgltf_primitive_type_invalid) continue;
            const cgltf_accessor *pos = nullptr, *nor = nullptr;
            for (cgltf_size ai = 0; ai < prim.attributes_count; ++ai) {
                const auto& a = prim.attributes[ai];
                if (a.type == cgltf_attribute_type_position && a.index == 0) pos = a.data;
                else if (a.type == cgltf_attribute_type_normal && a.index == 0) nor = a.data;
            }
            if (!pos) continue;
            const std::uint64_t addIdx = static_cast<std::uint64_t>(prim.indices ? prim.indices->count : pos->count);
            totalIndices += addIdx;
            totalVerts += nor ? static_cast<std::uint64_t>(pos->count) : (addIdx / 3u) * 3u;
        }
    }
    const bool enableTopology = collectTopology && !(deferHeavyTopology && totalIndices > 300000u);
    ShadingTopologyCollector topology(enableTopology, shading::Identity::IndexedWithSeams);

    out = {}; out.sourcePath = path; out.formatLabel = LowerExt(path) == L".glb" ? L"GLB" : L"glTF";
    out.materials.push_back({});
    if (totalVerts <= kMaxPreviewVertices) out.vertices.reserve(static_cast<size_t>(totalVerts));
    if (totalIndices <= kMaxPreviewIndices) out.indices.reserve(static_cast<size_t>(totalIndices));

    // Overlap parallel texture decode with geometry extraction + bounds/tangents
    // using the OS threadpool (no ad-hoc thread lifecycle inside PreviewCore).
    std::unordered_map<const cgltf_image*, TextureImagePtr> imgCache;
    bool predecodeDownscaled = false;
    struct TexTaskCtx {
        const cgltf_data* data;
        std::unordered_map<const cgltf_image*, TextureImagePtr>* cache;
        unsigned maxEdge;
        bool* downscaled;
    } texCtx{data, &imgCache, maxTextureEdge, &predecodeDownscaled};
    PTP_WORK texWork = CreateThreadpoolWork(
        [](PTP_CALLBACK_INSTANCE, PVOID param, PTP_WORK) {
            auto* c = static_cast<TexTaskCtx*>(param);
            PredecodeCgltfImagesParallel(c->data, *c->cache, c->maxEdge, c->downscaled);
        },
        &texCtx, nullptr);
    struct TpWorkGuard {
        PTP_WORK w;
        ~TpWorkGuard() {
            if (w) {
                WaitForThreadpoolWorkCallbacks(w, FALSE);
                CloseThreadpoolWork(w);
            }
        }
    } texJoin{texWork};
    if (texWork) SubmitThreadpoolWork(texWork);
    else PredecodeCgltfImagesParallel(data, imgCache, maxTextureEdge, &predecodeDownscaled);

    std::unordered_map<const cgltf_material*, uint32_t> matMap;
    std::vector<const cgltf_material*> matOrder;
    auto registerMat = [&](const cgltf_material* mat) -> uint32_t {
        if (!mat) return 0u;
        auto it = matMap.find(mat);
        if (it != matMap.end()) return it->second;
        uint32_t ix = static_cast<uint32_t>(matOrder.size() + 1u);
        matMap[mat] = ix;
        matOrder.push_back(mat);
        return ix;
    };

    auto accessorRawPtr = [](const cgltf_accessor* acc) -> const uint8_t* {
        if (!acc || acc->is_sparse || !acc->buffer_view || !acc->buffer_view->buffer || !acc->buffer_view->buffer->data)
            return nullptr;
        return static_cast<const uint8_t*>(acc->buffer_view->buffer->data) +
               acc->buffer_view->offset + acc->offset;
    };

    bool budgetExceeded = false;
    for (cgltf_size ni = 0; ni < data->nodes_count; ++ni) {
        cgltf_node* node = &data->nodes[ni]; if (!node->mesh) continue;
        float world[16]; cgltf_node_transform_world(node, world);
        const float det = Determinant3(world);
        const bool reverseWinding = det >= 0.0f; // RH->LH adds one mirror; a mirrored node cancels it.
        const float tangentHandednessScale = det >= 0.0f ? -1.0f : 1.0f;
        const float m0=world[0],m1=world[1],m2=world[2],m4=world[4],m5=world[5],m6=world[6],m8=world[8],m9=world[9],m10=world[10],m12=world[12],m13=world[13],m14=world[14];
        const float c00=m5*m10-m6*m9, c01=m6*m8-m4*m10, c02=m4*m9-m5*m8;
        const float c10=m2*m9-m1*m10, c11=m0*m10-m2*m8, c12=m1*m8-m0*m9;
        const float c20=m1*m6-m2*m5,  c21=m2*m4-m0*m6,  c22=m0*m5-m1*m4;
        for (cgltf_size pi = 0; pi < node->mesh->primitives_count; ++pi) {
            cgltf_primitive& prim = node->mesh->primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles && prim.type != cgltf_primitive_type_invalid) continue;
            cgltf_accessor *pos=nullptr,*nor=nullptr,*uv0=nullptr,*uv1=nullptr,*tan=nullptr;
            for (cgltf_size ai=0; ai<prim.attributes_count; ++ai) {
                auto& a=prim.attributes[ai];
                if (a.type==cgltf_attribute_type_position && a.index==0) pos=a.data;
                else if (a.type==cgltf_attribute_type_normal && a.index==0) nor=a.data;
                else if (a.type==cgltf_attribute_type_texcoord && a.index==0) uv0=a.data;
                else if (a.type==cgltf_attribute_type_texcoord && a.index==1) uv1=a.data;
                else if (a.type==cgltf_attribute_type_tangent && a.index==0) tan=a.data;
            }
            if (!pos) continue;
            const std::uint64_t addIndices = static_cast<std::uint64_t>(prim.indices ? prim.indices->count : pos->count);
            // glTF without NORMAL has implicit flat normals. A shared corner
            // may belong to different face normals, so account for expansion
            // before allocating, within the same preview geometry budget.
            const std::uint64_t addVertices = nor
                ? static_cast<std::uint64_t>(pos->count) : (addIndices / 3u) * 3u;
            if (addVertices > kMaxPreviewVertices - std::min<std::uint64_t>(kMaxPreviewVertices, out.vertices.size()) ||
                addIndices > kMaxPreviewIndices - std::min<std::uint64_t>(kMaxPreviewIndices, out.indices.size())) {
                budgetExceeded = true; break;
            }
            uint32_t base = (uint32_t)out.vertices.size();
            const uint8_t* posPtr = (pos->type == cgltf_type_vec3 && pos->component_type == cgltf_component_type_r_32f) ? accessorRawPtr(pos) : nullptr;
            const uint8_t* norPtr = (nor && nor->type == cgltf_type_vec3 && nor->component_type == cgltf_component_type_r_32f) ? accessorRawPtr(nor) : nullptr;
            const uint8_t* uv0Ptr = (uv0 && uv0->type == cgltf_type_vec2 && uv0->component_type == cgltf_component_type_r_32f) ? accessorRawPtr(uv0) : nullptr;
            const uint8_t* uv1Ptr = (uv1 && uv1->type == cgltf_type_vec2 && uv1->component_type == cgltf_component_type_r_32f) ? accessorRawPtr(uv1) : nullptr;
            const uint8_t* tanPtr = (nor && tan && tan->type == cgltf_type_vec4 && tan->component_type == cgltf_component_type_r_32f) ? accessorRawPtr(tan) : nullptr;
            const auto readVertex = [&](cgltf_size vi) {
                float p[3]={0,0,0}, n[3]={0,1,0}, t0[2]={0,0}, t1[2]={0,0}, tg[4]={1,0,0,1};
                if (posPtr) std::memcpy(p, posPtr + vi * pos->stride, 12); else cgltf_accessor_read_float(pos,vi,p,3);
                if (nor) { if (norPtr) std::memcpy(n, norPtr + vi * nor->stride, 12); else cgltf_accessor_read_float(nor,vi,n,3); }
                if (uv0) { if (uv0Ptr) std::memcpy(t0, uv0Ptr + vi * uv0->stride, 8); else cgltf_accessor_read_float(uv0,vi,t0,2); }
                if (uv1) { if (uv1Ptr) std::memcpy(t1, uv1Ptr + vi * uv1->stride, 8); else cgltf_accessor_read_float(uv1,vi,t1,2); }
                else { t1[0]=t0[0]; t1[1]=t0[1]; }
                if (nor && tan) { if (tanPtr) std::memcpy(tg, tanPtr + vi * tan->stride, 16); else cgltf_accessor_read_float(tan,vi,tg,4); }
                Vertex v{};
                v.position = { m0*p[0]+m4*p[1]+m8*p[2]+m12, m1*p[0]+m5*p[1]+m9*p[2]+m13, -(m2*p[0]+m6*p[1]+m10*p[2]+m14) };
                {
                    float nx = c00*n[0]+c01*n[1]+c02*n[2];
                    float ny = c10*n[0]+c11*n[1]+c12*n[2];
                    float nz = -(c20*n[0]+c21*n[1]+c22*n[2]);
                    const float lenSq = nx*nx+ny*ny+nz*nz;
                    if (lenSq < 1.0e-20f) { v.normal = {0,1,0}; }
                    else { const float inv = 1.0f / std::sqrt(lenSq); v.normal = {nx*inv,ny*inv,nz*inv}; }
                }
                v.uv0={t0[0],t0[1]}; v.uv1={t1[0],t1[1]};
                if (nor && tan) {
                    float tx = m0*tg[0]+m4*tg[1]+m8*tg[2];
                    float ty = m1*tg[0]+m5*tg[1]+m9*tg[2];
                    float tz = -(m2*tg[0]+m6*tg[1]+m10*tg[2]);
                    const float lenSq = tx*tx+ty*ty+tz*tz;
                    if (lenSq < 1.0e-20f) { v.tangent = {0,1,0,tg[3]*tangentHandednessScale}; }
                    else { const float inv = 1.0f / std::sqrt(lenSq); v.tangent = {tx*inv,ty*inv,tz*inv,tg[3]*tangentHandednessScale}; }
                }
                return v;
            };
            if (nor) {
                const size_t oldSize = out.vertices.size();
                out.vertices.resize(oldSize + static_cast<size_t>(pos->count));
                Vertex* dst = out.vertices.data() + oldSize;
                for (cgltf_size vi=0; vi<pos->count; ++vi) dst[vi] = readVertex(vi);
            }
            uint32_t start=(uint32_t)out.indices.size();
            const auto positionAccessorId = static_cast<uint64_t>(pos-data->accessors);
            if (positionAccessorId > UINT32_MAX) topology.Disable();
            auto pushTri=[&](uint32_t a,uint32_t b,uint32_t c){
                if (reverseWinding) std::swap(b, c);
                if (nor) {
                    out.indices.push_back(base+a);out.indices.push_back(base+b);out.indices.push_back(base+c);
                } else {
                    Vertex face[3] = {readVertex(a), readVertex(b), readVertex(c)};
                    XMFLOAT3 normal{};
                    XMStoreFloat3(&normal, XMVector3Cross(
                        XMLoadFloat3(&face[1].position)-XMLoadFloat3(&face[0].position),
                        XMLoadFloat3(&face[2].position)-XMLoadFloat3(&face[0].position)));
                    normal = Normalize3(normal);
                    for (auto& corner : face) {
                        corner.normal = normal;
                        out.indices.push_back(static_cast<uint32_t>(out.vertices.size()));
                        out.vertices.push_back(corner);
                    }
                }
                if (enableTopology) {
                    const uint64_t accessor = positionAccessorId << 32u;
                    topology.Triangle(ni, accessor | a, accessor | b, accessor | c, out);
                }
            };
            if (prim.indices) {
                const cgltf_size idxCount = prim.indices->count;
                const uint8_t* idxRaw = accessorRawPtr(prim.indices);
                if (nor && !enableTopology && idxRaw &&
                    (prim.indices->component_type == cgltf_component_type_r_32u ||
                     prim.indices->component_type == cgltf_component_type_r_16u)) {
                    const cgltf_size triCount = idxCount / 3u;
                    const size_t oldIdxSize = out.indices.size();
                    out.indices.resize(oldIdxSize + static_cast<size_t>(triCount * 3u));
                    uint32_t* dst = out.indices.data() + oldIdxSize;
                    const size_t stride = prim.indices->stride;
                    if (prim.indices->component_type == cgltf_component_type_r_32u) {
                        for (cgltf_size t = 0; t < triCount; ++t) {
                            const size_t off = t * 3u;
                            uint32_t a, b, c;
                            std::memcpy(&a, idxRaw + (off) * stride, 4);
                            std::memcpy(&b, idxRaw + (off + 1u) * stride, 4);
                            std::memcpy(&c, idxRaw + (off + 2u) * stride, 4);
                            if (reverseWinding) std::swap(b, c);
                            dst[off] = base + a; dst[off + 1u] = base + b; dst[off + 2u] = base + c;
                        }
                    } else {
                        for (cgltf_size t = 0; t < triCount; ++t) {
                            const size_t off = t * 3u;
                            uint16_t a, b, c;
                            std::memcpy(&a, idxRaw + (off) * stride, 2);
                            std::memcpy(&b, idxRaw + (off + 1u) * stride, 2);
                            std::memcpy(&c, idxRaw + (off + 2u) * stride, 2);
                            if (reverseWinding) std::swap(b, c);
                            dst[off] = base + a; dst[off + 1u] = base + b; dst[off + 2u] = base + c;
                        }
                    }
                } else {
                    for (cgltf_size ii=0; ii+2<idxCount; ii+=3) {
                        pushTri((uint32_t)cgltf_accessor_read_index(prim.indices,ii),(uint32_t)cgltf_accessor_read_index(prim.indices,ii+1),(uint32_t)cgltf_accessor_read_index(prim.indices,ii+2));
                    }
                }
            } else {
                for (cgltf_size ii=0; ii+2<pos->count; ii+=3) pushTri((uint32_t)ii,(uint32_t)ii+1,(uint32_t)ii+2);
            }
            uint32_t count=(uint32_t)out.indices.size()-start;
            if (count) out.submeshes.push_back({start,count,registerMat(prim.material),{}});
        }
    }

    // Ensure background parallel texture decode has finished before reading imgCache.
    if (texJoin.w) {
        WaitForThreadpoolWorkCallbacks(texJoin.w, FALSE);
        CloseThreadpoolWork(texJoin.w);
        texJoin.w = nullptr;
    }

    std::unordered_set<const TextureImageData*> budgetTextures;
    std::uint64_t decodedTextureBytes = 0u;
    auto accountTexture = [&](const TextureImagePtr& image) {
        if (!image || !budgetTextures.insert(image.get()).second) return true;
        const std::uint64_t bytes = TextureBudgetBytes(image);
        if (bytes > kMaxDecodedTextureBytes - std::min(kMaxDecodedTextureBytes, decodedTextureBytes)) { budgetExceeded = true; return false; }
        decodedTextureBytes += bytes; return true;
    };
    out.materials.reserve(matOrder.size() + 1u);
    for (const cgltf_material* mat : matOrder) {
        MaterialData md{};
        md.sourceAuthored = true;
        if (mat->has_pbr_metallic_roughness) {
            const auto& p = mat->pbr_metallic_roughness;
            md.baseColor = {p.base_color_factor[0],p.base_color_factor[1],p.base_color_factor[2],p.base_color_factor[3]};
            md.metallic = std::clamp(p.metallic_factor,0.0f,1.0f);
            md.roughness = std::clamp(p.roughness_factor,0.02f,1.0f);
            md.baseColorTexture = LoadCgltfImage(p.base_color_texture,path,imgCache,nullptr,maxTextureEdge,&predecodeDownscaled);
            md.baseColorSampling = CgltfSampling(p.base_color_texture);
            auto mr = LoadCgltfImage(p.metallic_roughness_texture,path,imgCache,nullptr,maxTextureEdge,&predecodeDownscaled);
            if (mr) {
                md.roughnessTexture=mr; md.metallicTexture=mr;
                md.roughnessSampling=CgltfSampling(p.metallic_roughness_texture); md.roughnessSampling.channel=1;
                md.metallicSampling=md.roughnessSampling; md.metallicSampling.channel=2;
            }
        }
        if (mat->normal_texture.texture) {
            md.normalTexture=LoadCgltfImage(mat->normal_texture,path,imgCache,nullptr,maxTextureEdge,&predecodeDownscaled);
            md.normalScale=mat->normal_texture.scale!=0.0f?mat->normal_texture.scale:1.0f;
            md.normalSampling=CgltfSampling(mat->normal_texture);
        }
        if (mat->occlusion_texture.texture) {
            md.aoTexture=LoadCgltfImage(mat->occlusion_texture,path,imgCache,nullptr,maxTextureEdge,&predecodeDownscaled);
            md.ao=mat->occlusion_texture.scale!=0.0f?std::clamp(mat->occlusion_texture.scale,0.0f,1.0f):1.0f;
            md.aoSampling=CgltfSampling(mat->occlusion_texture); md.aoSampling.channel=0;
        }
        md.opacity = 1.0f;
        if (!accountTexture(md.baseColorTexture) || !accountTexture(md.normalTexture) ||
            !accountTexture(md.roughnessTexture) || !accountTexture(md.metallicTexture) ||
            !accountTexture(md.aoTexture) || !accountTexture(md.heightTexture) ||
            !accountTexture(md.opacityTexture)) { budgetExceeded = true; break; }
        md.doubleSided = mat->double_sided != 0;
        if (mat->alpha_mode == cgltf_alpha_mode_mask) { md.alphaMode=AlphaMode::Mask; md.alphaCutoff=mat->alpha_cutoff > 0.0f ? mat->alpha_cutoff : 0.5f; }
        else if (mat->alpha_mode == cgltf_alpha_mode_blend) md.alphaMode=AlphaMode::Blend;
        else md.alphaMode=AlphaMode::Opaque;
        out.materials.push_back(std::move(md));
    }

    cgltf_free(data);
    if (outHadDownscaled && predecodeDownscaled) *outHadDownscaled = true;
    if (budgetExceeded) { out = {}; error=L"glTF 几何/材质/纹理超过预览安全预算。"; return false; }
    if (out.empty()) { error=L"glTF 中没有可显示的三角网格。"; return false; }
    FinalizeBounds(out); topology.Finish(out); return true;
}

bool ReloadGltfTextures(const std::wstring& path, std::vector<MaterialData>& outMaterials,
                        unsigned maxTextureEdge) {
    outMaterials.clear();
    std::vector<uint8_t> bytes;
    if (!ReadAll(path, bytes)) return false;
    cgltf_options opts{}; opts.file.read = CgltfRead; opts.file.release = CgltfRelease;
    cgltf_data* data = nullptr;
    if (cgltf_parse(&opts, bytes.data(), bytes.size(), &data) != cgltf_result_success || !data) return false;
    std::string utf8 = WideToUtf8(path);
    if (cgltf_load_buffers(&opts, data, utf8.c_str()) != cgltf_result_success ||
        data->materials_count > kMaxPreviewMaterials) {
        cgltf_free(data);
        return false;
    }
    std::unordered_map<const cgltf_image*, TextureImagePtr> imgCache;
    PredecodeCgltfImagesParallel(data, imgCache, maxTextureEdge, nullptr);

    std::unordered_set<const cgltf_material*> seen;
    std::vector<const cgltf_material*> matOrder;
    for (cgltf_size ni = 0; ni < data->nodes_count; ++ni) {
        cgltf_node* node = &data->nodes[ni]; if (!node->mesh) continue;
        for (cgltf_size pi = 0; pi < node->mesh->primitives_count; ++pi) {
            cgltf_primitive& prim = node->mesh->primitives[pi];
            if (prim.type != cgltf_primitive_type_triangles && prim.type != cgltf_primitive_type_invalid) continue;
            if (!prim.material) continue;
            if (seen.insert(prim.material).second) matOrder.push_back(prim.material);
        }
    }
    outMaterials.push_back({});
    outMaterials.reserve(matOrder.size() + 1u);
    for (const cgltf_material* mat : matOrder) {
        MaterialData md{};
        if (mat->has_pbr_metallic_roughness) {
            const auto& p = mat->pbr_metallic_roughness;
            md.baseColorTexture = LoadCgltfImage(p.base_color_texture, path, imgCache, nullptr, maxTextureEdge, nullptr);
            auto mr = LoadCgltfImage(p.metallic_roughness_texture, path, imgCache, nullptr, maxTextureEdge, nullptr);
            if (mr) { md.roughnessTexture = mr; md.metallicTexture = mr; }
        }
        if (mat->normal_texture.texture) {
            md.normalTexture = LoadCgltfImage(mat->normal_texture, path, imgCache, nullptr, maxTextureEdge, nullptr);
        }
        if (mat->occlusion_texture.texture) {
            md.aoTexture = LoadCgltfImage(mat->occlusion_texture, path, imgCache, nullptr, maxTextureEdge, nullptr);
        }
        outMaterials.push_back(std::move(md));
    }
    cgltf_free(data);
    return outMaterials.size() > 1u;
}

// ---- STL -------------------------------------------------------------------

#pragma pack(push,1)
struct StlTriBin { float n[3], a[3], b[3], c[3]; uint16_t attr; };
#pragma pack(pop)

static bool LoadStlModel(const std::wstring& path, ModelData& out, std::wstring& error, bool collectTopology) {
    ShadingTopologyCollector topology(collectTopology, shading::Identity::ExactPosition);
    std::vector<uint8_t> bytes; if (!ReadAll(path,bytes) || bytes.size()<15) { error=L"STL 文件无法读取。"; return false; }
    out={}; out.sourcePath=path; out.formatLabel=L"STL"; out.materials.push_back({});
    bool binary=false; uint32_t triCount=0;
    if (bytes.size()>=84) {
        std::memcpy(&triCount,bytes.data()+80,4);
        const uint64_t need=84ull+(uint64_t)triCount*50ull;
        binary=(need==bytes.size());
        if (binary && triCount > kMaxStlPreviewTriangles) { error=L"STL 三角面数量超过预览安全上限。"; return false; }
        if (binary) topology.ReserveTriangles(triCount);
    }
    auto emit=[&](XMFLOAT3 a,XMFLOAT3 b,XMFLOAT3 c,XMFLOAT3 n){
        // Convert right-handed STL coordinates/normals/winding to the left-handed
        // preview coordinate convention used by ufbx (OBJ/FBX) and cgltf (glTF/GLB).
        a.z = -a.z;
        b.z = -b.z;
        c.z = -c.z;
        std::swap(b, c);
        if (std::abs(n.x)+std::abs(n.y)+std::abs(n.z)<1e-12f) {
            XMVECTOR A=XMLoadFloat3(&a),B=XMLoadFloat3(&b),C=XMLoadFloat3(&c);
            XMStoreFloat3(&n, XMVector3Cross(B-A,C-A));
            n = Normalize3(n);
        } else {
            n.z = -n.z;
            n = Normalize3(n);
        }
        uint32_t base=(uint32_t)out.vertices.size();
        Vertex va{};va.position=a;va.normal=n;va.uv0={0,0};va.uv1=va.uv0;va.tangent={1,0,0,1};
        Vertex vb=va;vb.position=b;Vertex vc=va;vc.position=c;
        out.vertices.push_back(va); out.vertices.push_back(vb); out.vertices.push_back(vc);
        out.indices.push_back(base);out.indices.push_back(base+1);out.indices.push_back(base+2);
        if (collectTopology) topology.Triangle(0,base,base+1u,base+2u,out);
    };
    try {
        if (binary) {
            const size_t vertCount = static_cast<size_t>(triCount) * 3u;
            out.vertices.reserve(vertCount);
            out.indices.reserve(vertCount);
            const uint8_t* p=bytes.data()+84;
            for (uint32_t i=0;i<triCount;i++,p+=50) { StlTriBin t{}; std::memcpy(&t,p,sizeof(t)); emit({t.a[0],t.a[1],t.a[2]},{t.b[0],t.b[1],t.b[2]},{t.c[0],t.c[1],t.c[2]},{t.n[0],t.n[1],t.n[2]}); }
        } else {
            std::string s((const char*)bytes.data(),bytes.size()); std::istringstream in(s); std::string tok; XMFLOAT3 n{},v[3]{}; int vc=0;
            while (in>>tok) { if (tok=="facet") { in>>tok; if(tok=="normal") in>>n.x>>n.y>>n.z; } else if(tok=="vertex") { in>>v[vc].x>>v[vc].y>>v[vc].z; if(++vc==3){ if (out.indices.size()/3u >= kMaxStlPreviewTriangles) { error=L"STL 三角面数量超过预览安全上限。"; return false; } emit(v[0],v[1],v[2],n); n={}; vc=0; } } }
        }
    } catch (const std::bad_alloc&) {
        out = {};
        error = L"STL 加载内存不足。";
        return false;
    }
    if(out.empty()){error=L"STL 中没有有效三角形。";return false;} out.submeshes.push_back({0,(uint32_t)out.indices.size(),0}); FinalizeBounds(out); topology.Finish(out); return true;
}

bool LoadModelAssetWithOptions(const std::wstring& path, ModelData& out, std::wstring& error,
                               const ModelLoadOptions& options) {
    const std::wstring ext=LowerExt(path);
    bool ok=false;
    const bool hasPolygonTopology = ext == L".fbx" || ext == L".obj";
    if(hasPolygonTopology) ok=LoadUfbxModel(path,out,error,options.collectShadingTopology);
    else if(ext==L".glb"||ext==L".gltf") ok=LoadGltfModel(path,out,error,options.collectShadingTopology,options.maxTextureEdge,options.deferHeavyTopology,options.outHadDownscaledTextures);
    else if(ext==L".stl") ok=LoadStlModel(path,out,error,options.collectShadingTopology);
    else { error=L"不支持的 3D 格式。"; return false; }
    if (!ok) return false;
    if (out.vertices.size() > kMaxPreviewVertices || out.indices.size() > kMaxPreviewIndices ||
        out.materials.size() > kMaxPreviewMaterials) {
        out={}; error=L"模型超过预览安全预算。"; return false;
    }
    if (!hasPolygonTopology) out.sourceFaces.triangles = out.indices.size() / 3u;
    return true;
}

bool LoadModelAsset(const std::wstring& path, ModelData& out, std::wstring& error, bool collectShadingTopology) {
    ModelLoadOptions opts{};
    opts.collectShadingTopology = collectShadingTopology;
    return LoadModelAssetWithOptions(path, out, error, opts);
}

shading::Status BuildModelShadingGeometry(const ModelData& original, const shading::Cache& cache,
    shading::Mode mode, unsigned angleDeg, size_t byteBudget, ModelShadingGeometry& output,
    const shading::Cancel& cancelled) {
    using shading::Status;
    if (angleDeg>180u || mode>shading::Mode::Angle || original.empty()) return Status::Invalid;
    if (cancelled && cancelled()) return Status::Cancelled;
    if (original.vertices.size()>kMaxPreviewVertices || original.indices.size()>kMaxPreviewIndices ||
        original.wireframeEdgeIndices.size()>kMaxPreviewIndices*2u) return Status::Budget;
    // The previous output remains alive until success. Charge its capacity
    // here, even when the caller reuses the same output object.
    const auto charge=[&](const auto& v) {
        using T=typename std::decay_t<decltype(v)>::value_type;
        if (v.capacity()>byteBudget/sizeof(T)) return false;
        byteBudget-=v.capacity()*sizeof(T);return true;
    };
    if (!charge(output.vertices) || !charge(output.indices) || !charge(output.wireframeEdgeIndices)) return Status::Budget;
    try {
        ModelShadingGeometry geometry;
        if (mode==shading::Mode::Original) {
            const uint64_t bytes=original.vertices.size()*sizeof(Vertex)+
                (original.indices.size()+original.wireframeEdgeIndices.size())*sizeof(uint32_t);
            if (bytes>byteBudget) return Status::Budget;
            const auto copy=[&](const auto& src,auto& dst) {
                dst.reserve(src.size());
                for (size_t i=0;i<src.size();++i) {
                    if (i%1024u==0u && cancelled && cancelled()) return false;
                    dst.push_back(src[i]);
                }
                return true;
            };
            if (!copy(original.vertices,geometry.vertices) || !copy(original.indices,geometry.indices) ||
                !copy(original.wireframeEdgeIndices,geometry.wireframeEdgeIndices)) return Status::Cancelled;
        } else {
            if (!original.shadingTopology) return Status::Invalid;
            const auto& source=*original.shadingTopology;
            // Reserve room for the final vertex copy while remap buffers are
            // still live, and for the solved corner normals retained by remap.
            const uint64_t maxVariantVertices=std::min<uint64_t>(kMaxPreviewVertices,
                original.indices.size()+original.wireframeEdgeIndices.size());
            const uint64_t vertexBytes=maxVariantVertices*sizeof(Vertex);
            const uint64_t normalBytes=source.corners.size()*sizeof(shading::CornerNormal);
            if (vertexBytes>byteBudget || normalBytes>byteBudget-vertexBytes) return Status::Budget;
            const size_t remapBudget=byteBudget-static_cast<size_t>(vertexBytes+normalBytes);
            const auto positions=[&](uint32_t i) {
                const auto& p=original.vertices[i].position;return shading::Position{p.x,p.y,p.z};
            };
            const auto importedNormals=[&](uint32_t i) {
                const auto& n=original.vertices[i].normal;return shading::Position{n.x,n.y,n.z};
            };
            const auto uv=[&](uint32_t i,unsigned set) {
                const auto& v=original.vertices[i];const auto& t=set==1u?v.uv1:v.uv0;
                return shading::TexCoord{t.x,t.y};
            };
            // Loader ranges are contiguous in original triangle order. Reject
            // malformed ranges instead of silently choosing another UV set.
            size_t end=0;
            for (const auto& submesh:original.submeshes) {
                if (submesh.indexStart!=end || submesh.indexCount%3u ||
                    submesh.indexCount>original.indices.size()-end || submesh.materialIndex>=original.materials.size()) return Status::Invalid;
                end+=submesh.indexCount;
            }
            if (!original.submeshes.empty() && end!=original.indices.size()) return Status::Invalid;
            size_t range=0;
            const auto normalUVSet=[&](size_t triangle) -> unsigned {
                if (original.submeshes.empty()) return 0u;
                while (range<original.submeshes.size() && triangle*3u>=
                    static_cast<size_t>(original.submeshes[range].indexStart)+original.submeshes[range].indexCount) ++range;
                if (range==original.submeshes.size()) return 2u;
                return original.materials[original.submeshes[range].materialIndex].normalSampling.texCoord;
            };
            std::vector<shading::CornerNormal> normals;
            auto status=shading::Solve(source,cache,mode,angleDeg,importedNormals,byteBudget,normals,cancelled);
            if (status!=Status::Ok) return status;
            shading::Remap remap;
            status=shading::BuildRemap(source,normals,original.vertices.size(),original.indices,original.wireframeEdgeIndices,
                positions,uv,normalUVSet,static_cast<size_t>(kMaxPreviewVertices),remapBudget,remap,cancelled);
            if (status!=Status::Ok) return status;
            geometry.vertices.reserve(remap.vertices.size());
            for (size_t i=0;i<remap.vertices.size();++i) {
                if (i%1024u==0u && cancelled && cancelled()) return Status::Cancelled;
                const auto& mapped=remap.vertices[i];
                Vertex v=original.vertices[mapped.originalRenderIndex];
                v.normal={static_cast<float>(mapped.normal[0]),static_cast<float>(mapped.normal[1]),static_cast<float>(mapped.normal[2])};
                v.tangent={static_cast<float>(mapped.tangent[0]),static_cast<float>(mapped.tangent[1]),
                    static_cast<float>(mapped.tangent[2]),static_cast<float>(mapped.tangent[3])};
                geometry.vertices.push_back(v);
            }
            geometry.indices=std::move(remap.indices);
            geometry.wireframeEdgeIndices=std::move(remap.wireIndices);
        }
        if (cancelled && cancelled()) return Status::Cancelled;
        output=std::move(geometry);
        return Status::Ok;
    } catch (const std::bad_alloc&) { return Status::Budget; }
}

// ---- OpenEXR ---------------------------------------------------------------

static bool HeaderHasLatLongEnvmap(const OPENEXR_IMF_NAMESPACE::Header& header) {
    const auto* attr=header.findTypedAttribute<OPENEXR_IMF_NAMESPACE::EnvmapAttribute>("envmap");
    return attr && attr->value()==OPENEXR_IMF_NAMESPACE::ENVMAP_LATLONG;
}

static void ConfigureOpenExrThreads() noexcept {
    static const bool configured = []() noexcept {
        // PreviewCore never owns/schedules threads. It only tells OpenEXR's
        // internal pool how much parallelism it may use; host lifecycle remains
        // outside the loader as required by the PreviewCore contract.
        const DWORD logicalProcessors = GetActiveProcessorCount(ALL_PROCESSOR_GROUPS);
        const unsigned desired = std::clamp<unsigned>(
            logicalProcessors ? static_cast<unsigned>(logicalProcessors) / 2u : 4u, 2u, 6u);
        OPENEXR_IMF_NAMESPACE::setGlobalThreadCount(static_cast<int>(desired));
        return true;
    }();
    (void)configured;
}

static bool IsHdrColorChannel(const OPENEXR_IMF_NAMESPACE::Channel* channel) noexcept {
    return channel && (channel->type == OPENEXR_IMF_NAMESPACE::HALF ||
        channel->type == OPENEXR_IMF_NAMESPACE::FLOAT) &&
        channel->xSampling == 1 && channel->ySampling == 1;
}

static float ExrReferencePresent(float value) noexcept {
    value = std::max(0.0f, value);
    value = value / (1.0f + value);
    return std::pow(std::clamp(value, 0.0f, 1.0f), 1.0f / 2.2f);
}

static void MaybeDumpExrCpuReference(const HdrImageData& image) noexcept {
    // Diagnostic only. Set QIEWER_EXR_CPU_REFERENCE=1 before launching Qiewer.
    // The dump happens after OpenEXR decode/window placement and before any GPU upload,
    // so it is an unambiguous CPU-side reference for EXR-vs-D3D investigations.
    const wchar_t* enabled = _wgetenv(L"QIEWER_EXR_CPU_REFERENCE");
    const wchar_t* verifyUpload = _wgetenv(L"QIEWER_EXR_GPU_UPLOAD_VERIFY");
    const bool dumpRequested = (enabled && *enabled && wcscmp(enabled, L"0") != 0) ||
        (verifyUpload && *verifyUpload && wcscmp(verifyUpload, L"0") != 0);
    if (!dumpRequested || image.empty()) return;
    try {
        wchar_t tempPath[MAX_PATH]{};
        const DWORD n = GetTempPathW(static_cast<DWORD>(std::size(tempPath)), tempPath);
        if (!n || n >= std::size(tempPath)) return;
        fs::path dir = fs::path(tempPath) / L"Qiewer" / L"exr_cpu_reference";
        std::error_code ec;
        fs::create_directories(dir, ec);
        if (ec) return;
        std::wstring stem = fs::path(image.sourcePath).stem().wstring();
        if (stem.empty()) stem = L"exr";
        const fs::path outPath = dir / (stem + L"_cpu_reference.ppm");
        std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out << "P6\n" << image.width << " " << image.height << "\n255\n";
        std::array<unsigned char, 3> rgb{};
        const size_t pixelCount = static_cast<size_t>(image.width) * static_cast<size_t>(image.height);
        for (size_t i = 0; i < pixelCount; ++i) {
            for (size_t c = 0; c < 3u; ++c) {
                const float linear = XMConvertHalfToFloat(image.rgba16[i * 4u + c]);
                rgb[c] = static_cast<unsigned char>(std::lround(
                    std::clamp(ExrReferencePresent(linear), 0.0f, 1.0f) * 255.0f));
            }
            out.write(reinterpret_cast<const char*>(rgb.data()), static_cast<std::streamsize>(rgb.size()));
        }
    } catch (...) {
        // Diagnostics must never affect EXR loading.
    }
}

static bool LoadExrFile(const std::wstring& path, HdrImageData& out, std::wstring& error, const pbr::CancelFn& cancelled, std::uint32_t maximumEdge = 0u, int* sourceWidth = nullptr, int* sourceHeight = nullptr) {
    try {
        ConfigureOpenExrThreads();
        const std::string utf8 = WideToUtf8(path);
        OPENEXR_IMF_NAMESPACE::InputFile file(utf8.c_str());
        const auto& header = file.header();
        const auto dw = header.dataWindow();
        const auto display = header.displayWindow();
        const auto windowSize = [](const auto& box, int64_t& width, int64_t& height) noexcept {
            width = static_cast<int64_t>(box.max.x) - static_cast<int64_t>(box.min.x) + 1;
            height = static_cast<int64_t>(box.max.y) - static_cast<int64_t>(box.min.y) + 1;
            return width > 0 && height > 0;
        };
        int64_t dataW64 = 0, dataH64 = 0, displayW64 = 0, displayH64 = 0;
        if (!windowSize(dw, dataW64, dataH64) || !windowSize(display, displayW64, displayH64)) {
            error=L"EXR dataWindow/displayWindow 尺寸无效。"; return false;
        }
        const uint64_t dataPixels = static_cast<uint64_t>(dataW64) * static_cast<uint64_t>(dataH64);
        const uint64_t displayPixels = static_cast<uint64_t>(displayW64) * static_cast<uint64_t>(displayH64);
        if (dataW64 > kMaxHdrPreviewEdge || dataH64 > kMaxHdrPreviewEdge || displayW64 > kMaxHdrPreviewEdge || displayH64 > kMaxHdrPreviewEdge ||
            dataPixels > kMaxHdrPreviewPixels || displayPixels > kMaxHdrPreviewPixels) {
            error=L"EXR dataWindow/displayWindow 超过预览安全预算。"; return false;
        }
        if (cancelled && cancelled()) { error=L"EXR 解码已取消。"; return false; }

        const auto& channels = header.channels();
        std::string rName="R",gName="G",bName="B",aName="A";
        auto validRgb = [&](const std::string& r, const std::string& g, const std::string& b) noexcept {
            return IsHdrColorChannel(channels.findChannel(r.c_str())) &&
                IsHdrColorChannel(channels.findChannel(g.c_str())) &&
                IsHdrColorChannel(channels.findChannel(b.c_str()));
        };
        bool hasR=IsHdrColorChannel(channels.findChannel(rName.c_str()));
        bool hasG=IsHdrColorChannel(channels.findChannel(gName.c_str()));
        bool hasB=IsHdrColorChannel(channels.findChannel(bName.c_str()));
        bool hasA=IsHdrColorChannel(channels.findChannel(aName.c_str()));
        if (!hasR || !hasG || !hasB) {
            // Layered EXR often uses beauty.R/G/B. Select only a complete, full-resolution
            // HALF/FLOAT RGB layer so UINT IDs/AOVs or subsampled channels cannot be
            // accidentally uploaded as the visible panorama.
            std::vector<std::string> prefixes;
            for (auto it=channels.begin(); it!=channels.end(); ++it) {
                const std::string n=it.name();
                if (n.size()>2 && n.compare(n.size()-2,2,".R")==0) prefixes.push_back(n.substr(0,n.size()-1));
            }
            std::sort(prefixes.begin(), prefixes.end());
            prefixes.erase(std::unique(prefixes.begin(), prefixes.end()), prefixes.end());
            for (const auto& pfx:prefixes) {
                const std::string rr=pfx+"R",gg=pfx+"G",bb=pfx+"B",aa=pfx+"A";
                if (validRgb(rr,gg,bb)) {
                    rName=rr;gName=gg;bName=bb;aName=aa;
                    hasR=hasG=hasB=true;
                    hasA=IsHdrColorChannel(channels.findChannel(aa.c_str()));
                    break;
                }
            }
        }
        if (!hasR || !hasG || !hasB) {
            error=L"EXR 没有完整的全分辨率 HALF/FLOAT RGB 或 layer.R/G/B 通道。"; return false;
        }

        const int dataW=static_cast<int>(dataW64);
        const int displayW=static_cast<int>(displayW64), displayH=static_cast<int>(displayH64);
        if (sourceWidth) *sourceWidth = displayW;
        if (sourceHeight) *sourceHeight = displayH;
        if (maximumEdge != 0u && std::max(displayW, displayH) > static_cast<int>(maximumEdge)) {
            // A real target first frame: decode only sampled scanlines into a
            // single full-width row, then sample columns. OpenEXR still owns
            // decompression (and may decode whole compression blocks); no full
            // data/display-window pixel allocation or second worker is needed.
            const double scale = static_cast<double>(maximumEdge) / std::max(displayW, displayH);
            out = {};
            out.width = std::max(1, static_cast<int>(std::lround(displayW * scale)));
            out.height = std::max(1, static_cast<int>(std::lround(displayH * scale)));
            out.sourcePath = path;
            out.rgba16.assign(static_cast<size_t>(out.width) * out.height * 4u, 0u);
            for (size_t i = 3u; i < out.rgba16.size(); i += 4u) out.rgba16[i] = 0x3c00u;
            std::vector<uint16_t> row(static_cast<size_t>(dataW) * 4u, 0u);
            for (size_t i = 3u; i < row.size(); i += 4u) row[i] = 0x3c00u;
            const size_t stride = sizeof(uint16_t) * 4u;
            char* base = reinterpret_cast<char*>(row.data()) -
                static_cast<ptrdiff_t>(dw.min.x) * static_cast<ptrdiff_t>(stride);
            OPENEXR_IMF_NAMESPACE::FrameBuffer fb;
            using OPENEXR_IMF_NAMESPACE::Slice;
            fb.insert(rName.c_str(), Slice(OPENEXR_IMF_NAMESPACE::HALF, base, stride, 0u, 1, 1, 0.0));
            fb.insert(gName.c_str(), Slice(OPENEXR_IMF_NAMESPACE::HALF, base + sizeof(uint16_t), stride, 0u, 1, 1, 0.0));
            fb.insert(bName.c_str(), Slice(OPENEXR_IMF_NAMESPACE::HALF, base + 2u * sizeof(uint16_t), stride, 0u, 1, 1, 0.0));
            if (hasA) fb.insert(aName.c_str(), Slice(OPENEXR_IMF_NAMESPACE::HALF, base + 3u * sizeof(uint16_t), stride, 0u, 1, 1, 1.0));
            file.setFrameBuffer(fb);
            for (int y = 0; y < out.height; ++y) {
                if (cancelled && cancelled()) { out = {}; error = L"EXR 解码已取消。"; return false; }
                const int64_t sy = static_cast<int64_t>(display.min.y) +
                    (static_cast<int64_t>(y) * displayH) / out.height;
                if (sy < dw.min.y || sy > dw.max.y) continue;
                file.readPixels(static_cast<int>(sy), static_cast<int>(sy));
                for (int x = 0; x < out.width; ++x) {
                    const int64_t sx = static_cast<int64_t>(display.min.x) +
                        (static_cast<int64_t>(x) * displayW) / out.width;
                    if (sx < dw.min.x || sx > dw.max.x) continue;
                    const size_t source = static_cast<size_t>(sx - dw.min.x) * 4u;
                    const size_t target = (static_cast<size_t>(y) * out.width + x) * 4u;
                    std::copy_n(row.data() + source, 4u, out.rgba16.data() + target);
                }
            }
            const double ratio = static_cast<double>(displayW) / displayH;
            out.explicitEquirectangular = HeaderHasLatLongEnvmap(header);
            out.suggestedEquirectangular = !out.explicitEquirectangular && std::abs(ratio - 2.0) < 0.08;
            return true;
        }
        const bool directDisplayWindow =
            dw.min.x==display.min.x && dw.min.y==display.min.y &&
            dw.max.x==display.max.x && dw.max.y==display.max.y;

        out={};
        out.width=displayW;
        out.height=displayH;
        out.sourcePath=path;

        std::vector<uint16_t> decoded;
        uint16_t* decodePixels=nullptr;
        size_t decodePixelCount=0u;
        if (directDisplayWindow) {
            // Common EXR case: dataWindow already is the visible canvas. Decode
            // directly into the final storage instead of allocating a second
            // full-resolution buffer and copying the whole image afterward.
            out.rgba16.assign(static_cast<size_t>(displayPixels)*4u,0u);
            decodePixels=out.rgba16.data();
            decodePixelCount=static_cast<size_t>(displayPixels);
        } else {
            decoded.assign(static_cast<size_t>(dataPixels)*4u,0u);
            decodePixels=decoded.data();
            decodePixelCount=static_cast<size_t>(dataPixels);
        }
        for (size_t i=0; i<decodePixelCount; ++i) decodePixels[i*4u+3u]=0x3c00u;

        const size_t pixelStride=sizeof(uint16_t)*4u;
        const size_t rowStride=static_cast<size_t>(dataW)*pixelStride;
        // OpenEXR addresses scanlines in absolute dataWindow coordinates. Anchor the
        // FrameBuffer so (dw.min.x,dw.min.y) maps to the decode target's first pixel.
        const ptrdiff_t origin = static_cast<ptrdiff_t>(dw.min.x) +
            static_cast<ptrdiff_t>(dw.min.y) * static_cast<ptrdiff_t>(dataW);
        char* base = reinterpret_cast<char*>(decodePixels) -
            origin * static_cast<ptrdiff_t>(pixelStride);
        OPENEXR_IMF_NAMESPACE::FrameBuffer fb;
        using OPENEXR_IMF_NAMESPACE::Slice;
        fb.insert(rName.c_str(),Slice(OPENEXR_IMF_NAMESPACE::HALF,base+0*sizeof(uint16_t),pixelStride,rowStride,1,1,0.0));
        fb.insert(gName.c_str(),Slice(OPENEXR_IMF_NAMESPACE::HALF,base+1*sizeof(uint16_t),pixelStride,rowStride,1,1,0.0));
        fb.insert(bName.c_str(),Slice(OPENEXR_IMF_NAMESPACE::HALF,base+2*sizeof(uint16_t),pixelStride,rowStride,1,1,0.0));
        if(hasA) fb.insert(aName.c_str(),Slice(OPENEXR_IMF_NAMESPACE::HALF,base+3*sizeof(uint16_t),pixelStride,rowStride,1,1,1.0));
        file.setFrameBuffer(fb);
        // Feed enough scanline blocks to OpenEXR's internal pool to make the
        // configured parallelism useful. 32 rows often exposed only one or two
        // compression blocks per call, leaving most worker threads idle.
        // 256 rows still keeps cooperative navigation cancellation bounded.
        constexpr int kExrCancelChunkRows = 256;
        for (int y=dw.min.y; y<=dw.max.y; y+=kExrCancelChunkRows) {
            if (cancelled && cancelled()) { out={}; error=L"EXR 解码已取消。"; return false; }
            file.readPixels(y, std::min(dw.max.y, y+kExrCancelChunkRows-1));
        }

        if (!directDisplayWindow) {
            out.rgba16.assign(static_cast<size_t>(displayPixels)*4u,0u);
            for (size_t i=0; i<static_cast<size_t>(displayPixels); ++i) out.rgba16[i*4u+3u]=0x3c00u;
            const int64_t copyMinX = std::max<int64_t>(dw.min.x, display.min.x);
            const int64_t copyMaxX = std::min<int64_t>(dw.max.x, display.max.x);
            const int64_t copyMinY = std::max<int64_t>(dw.min.y, display.min.y);
            const int64_t copyMaxY = std::min<int64_t>(dw.max.y, display.max.y);
            if (copyMinX <= copyMaxX && copyMinY <= copyMaxY) {
                const size_t copyPixels = static_cast<size_t>(copyMaxX-copyMinX+1);
                for (int64_t y=copyMinY; y<=copyMaxY; ++y) {
                    if (((y-copyMinY)&31)==0 && cancelled && cancelled()) {
                        out={}; error=L"EXR 解码已取消。"; return false;
                    }
                    const size_t srcX=static_cast<size_t>(copyMinX-dw.min.x);
                    const size_t srcY=static_cast<size_t>(y-dw.min.y);
                    const size_t dstX=static_cast<size_t>(copyMinX-display.min.x);
                    const size_t dstY=static_cast<size_t>(y-display.min.y);
                    std::memcpy(out.rgba16.data()+
                            (dstY*static_cast<size_t>(displayW)+dstX)*4u,
                        decoded.data()+
                            (srcY*static_cast<size_t>(dataW)+srcX)*4u,
                        copyPixels*4u*sizeof(uint16_t));
                }
            }
        }
        const double ratio=displayH>0?static_cast<double>(displayW)/static_cast<double>(displayH):0.0;
        out.explicitEquirectangular=HeaderHasLatLongEnvmap(header);
        out.suggestedEquirectangular=!out.explicitEquirectangular&&std::abs(ratio-2.0)<0.08;
        MaybeDumpExrCpuReference(out);
        return true;
    } catch(const std::bad_alloc&) { error=L"EXR 解码内存不足。"; return false; }
    catch(const std::exception&e){error=L"OpenEXR: "+Utf8ToWide(e.what()?std::string(e.what()):std::string("decode failed"));return false;}
    catch(...){error=L"OpenEXR 解码失败。";return false;}
}

struct RadianceInfo { int width=0,height=0; bool flipX=false,flipY=false; };
static bool ParseRadianceHeader(std::ifstream& f,RadianceInfo& info,std::wstring& error){
    std::string line;if(!std::getline(f,line)){error=L"HDR 文件头为空。";return false;}if(!line.empty()&&line.back()=='\r')line.pop_back();
    if(line.rfind("#?RADIANCE",0)!=0&&line.rfind("#?RGBE",0)!=0){error=L"不是 Radiance RGBE HDR 文件。";return false;}
    bool rgbe=false;
    while(std::getline(f,line)){if(!line.empty()&&line.back()=='\r')line.pop_back();if(line.empty())break;if(line.rfind("FORMAT=",0)==0){if(line=="FORMAT=32-bit_rle_rgbe")rgbe=true;else if(line.find("rgbe")!=std::string::npos)rgbe=true;}}
    if(!f){error=L"HDR 文件头不完整。";return false;}
    do{if(!std::getline(f,line)){error=L"HDR 缺少分辨率行。";return false;}if(!line.empty()&&line.back()=='\r')line.pop_back();}while(line.empty());
    std::istringstream iss(line);std::string a,b;int n1=0,n2=0;if(!(iss>>a>>n1>>b>>n2)){error=L"HDR 分辨率行无法解析。";return false;}
    auto axis=[](const std::string&t)->char{return t.size()==2?(char)std::toupper((unsigned char)t[1]):0;};
    if(axis(a)!='Y'||axis(b)!='X'||n1<=0||n2<=0||n1>(int)kMaxHdrPreviewEdge||n2>(int)kMaxHdrPreviewEdge){error=L"HDR 使用了不支持的方向或尺寸超过预览安全上限。";return false;}
    if(!rgbe){error=L"HDR 不是常见的 RGBE 编码。";return false;}
    info.height=n1;info.width=n2;info.flipY=a[0]=='+';info.flipX=b[0]=='-';return true;
}

// Pixel reads stay sequential after header parsing. Amortize stream sentry and
// file-buffer overhead across RLE tokens without seeking past unvalidated bytes.
class RadiancePixelReader {
public:
    explicit RadiancePixelReader(std::ifstream& source) : source_(source) {}
    bool Read(void* destination, size_t count) {
        auto* output = static_cast<uint8_t*>(destination);
        while (count != 0u) {
            if (!Available()) return false;
            const size_t take = std::min(count, size_ - offset_);
            std::memcpy(output, buffer_.data() + offset_, take);
            output += take;
            offset_ += take;
            count -= take;
        }
        return true;
    }
    bool Skip(size_t count) {
        while (count != 0u) {
            if (!Available()) return false;
            const size_t take = std::min(count, size_ - offset_);
            offset_ += take;
            count -= take;
        }
        return true;
    }
private:
    bool Available() {
        if (offset_ < size_) return true;
        if (!source_) return false;
        source_.read(reinterpret_cast<char*>(buffer_.data()),
            static_cast<std::streamsize>(buffer_.size()));
        size_ = static_cast<size_t>(source_.gcount());
        offset_ = 0u;
        return !source_.bad() && size_ != 0u;
    }
    std::ifstream& source_;
    std::array<uint8_t, 64u * 1024u> buffer_{};
    size_t offset_ = 0u;
    size_t size_ = 0u;
};

static bool DecodeRadianceScanline(RadiancePixelReader&f,int width,std::vector<uint8_t>&scan){
    scan.assign((size_t)width*4u,0);uint8_t head[4]{};if(!f.Read((char*)head,4))return false;
    if(width>=8&&width<=32767&&head[0]==2&&head[1]==2&&!(head[2]&0x80)&&(((int)head[2]<<8)|head[3])==width){
        for(int c=0;c<4;++c){int x=0;while(x<width){uint8_t code=0;if(!f.Read((char*)&code,1))return false;if(code>128){int count=code-128;if(count<=0||x+count>width)return false;uint8_t v=0;if(!f.Read((char*)&v,1))return false;for(int i=0;i<count;++i)scan[((size_t)(x+i))*4u+c]=v;x+=count;}else{int count=code;if(count<=0||x+count>width)return false;for(int i=0;i<count;++i){uint8_t v=0;if(!f.Read((char*)&v,1))return false;scan[((size_t)(x+i))*4u+c]=v;}x+=count;}}}return true;
    }
    std::array<uint8_t,4> prev{head[0],head[1],head[2],head[3]};int x=0,shift=0;
    auto put=[&](const std::array<uint8_t,4>&p){if(x>=width)return false;for(int c=0;c<4;++c)scan[(size_t)x*4u+c]=p[c];++x;return true;};
    if(!put(prev))return false;
    while(x<width){std::array<uint8_t,4>p{};if(!f.Read((char*)p.data(),4))return false;if(p[0]==1&&p[1]==1&&p[2]==1){if(shift>=16)return false;int count=(int)p[3]<<shift;if(count<=0||x+count>width)return false;for(int i=0;i<count;++i)if(!put(prev))return false;shift+=8;}else{prev=p;shift=0;if(!put(prev))return false;}}
    return true;
}

static bool SkipRadianceScanline(RadiancePixelReader& f, int width) {
    uint8_t head[4]{};
    if (!f.Read(reinterpret_cast<char*>(head), 4)) return false;

    // Modern Radiance RLE stores four channel streams. For rows that are not
    // sampled by the bounded proxy, consume the compressed stream without
    // expanding width*4 bytes into a temporary scanline.
    if (width >= 8 && width <= 32767 &&
        head[0] == 2 && head[1] == 2 && !(head[2] & 0x80) &&
        (((int)head[2] << 8) | head[3]) == width) {
        for (int c = 0; c < 4; ++c) {
            int x = 0;
            while (x < width) {
                uint8_t code = 0;
                if (!f.Read(reinterpret_cast<char*>(&code), 1)) return false;
                if (code > 128) {
                    const int count = code - 128;
                    if (count <= 0 || x + count > width) return false;
                    uint8_t value = 0;
                    if (!f.Read(reinterpret_cast<char*>(&value), 1)) return false;
                    x += count;
                } else {
                    const int count = code;
                    if (count <= 0 || x + count > width) return false;
                    if (!f.Skip(static_cast<size_t>(count))) return false;
                    x += count;
                }
            }
        }
        return true;
    }

    // Old RGBE scanline encoding may use chained repeat markers. No pixel
    // values are needed for a skipped row, only the logical output count.
    int x = 1;
    int shift = 0;
    while (x < width) {
        std::array<uint8_t, 4> pixel{};
        if (!f.Read(reinterpret_cast<char*>(pixel.data()), 4)) return false;
        if (pixel[0] == 1 && pixel[1] == 1 && pixel[2] == 1) {
            if (shift >= 16) return false;
            const int count = static_cast<int>(pixel[3]) << shift;
            if (count <= 0 || x + count > width) return false;
            x += count;
            shift += 8;
        } else {
            ++x;
            shift = 0;
        }
    }
    return true;
}

static uint16_t RgbeChannelToHalf(uint8_t value, uint8_t exponent) noexcept {
    // RGBE stores an 8-bit mantissa plus a shared exponent. The old hot loop
    // performed ldexp + clamp + float-to-half three times per pixel. A 4K HDR
    // therefore paid tens of millions of scalar conversions before upload.
    // Precompute the exact same mapping once (128 KiB) and reduce the pixel
    // loop to three cache-friendly table lookups.
    struct Lookup {
        std::array<uint16_t, 256u * 256u> values{};
        Lookup() noexcept {
            for (unsigned exponentValue = 1u; exponentValue < 256u; ++exponentValue) {
                const float scale = std::ldexp(
                    1.0f, static_cast<int>(exponentValue) - (128 + 8));
                const std::size_t base = static_cast<std::size_t>(exponentValue) << 8u;
                for (unsigned channel = 0u; channel < 256u; ++channel) {
                    const float linear = std::min(65504.0f, channel * scale);
                    values[base + channel] = XMConvertFloatToHalf(linear);
                }
            }
        }
    };
    static const Lookup lookup;
    return lookup.values[(static_cast<std::size_t>(exponent) << 8u) | value];
}

static bool LoadRadianceHdr(const std::wstring& path, HdrImageData& out,
                            std::wstring& error, const pbr::CancelFn& cancelled) {
    try {
        std::ifstream f(fs::path(path), std::ios::binary);
        if (!f) { error=L"无法打开 HDR 文件。"; return false; }
        RadianceInfo info;
        if (!ParseRadianceHeader(f, info, error)) return false;
        RadiancePixelReader compressedPixels(f);
        const uint64_t pixels=static_cast<uint64_t>(info.width)*static_cast<uint64_t>(info.height);
        if (!pixels || pixels>kMaxHdrPreviewPixels) {
            error=L"HDR 尺寸或内存需求过大。"; return false;
        }
        if (cancelled && cancelled()) { error=L"HDR 解码已取消。"; return false; }

        out={};
        out.width=info.width;
        out.height=info.height;
        out.sourcePath=path;
        out.rgba16.resize(static_cast<size_t>(pixels)*4u);
        std::vector<uint8_t> scan;
        for (int sy=0; sy<info.height; ++sy) {
            if ((sy&15)==0 && cancelled && cancelled()) {
                out={}; error=L"HDR 解码已取消。"; return false;
            }
            if (!DecodeRadianceScanline(compressedPixels, info.width, scan)) {
                error=L"HDR RGBE 像素数据损坏或截断。"; return false;
            }
            const int dy=info.flipY ? (info.height-1-sy) : sy;
            for (int sx=0; sx<info.width; ++sx) {
                const int dx=info.flipX ? (info.width-1-sx) : sx;
                const uint8_t* r=&scan[static_cast<size_t>(sx)*4u];
                const size_t di=(static_cast<size_t>(dy)*static_cast<size_t>(info.width)+
                    static_cast<size_t>(dx))*4u;
                out.rgba16[di]=RgbeChannelToHalf(r[0], r[3]);
                out.rgba16[di+1u]=RgbeChannelToHalf(r[1], r[3]);
                out.rgba16[di+2u]=RgbeChannelToHalf(r[2], r[3]);
                out.rgba16[di+3u]=0x3c00u;
            }
        }
        const double ratio=static_cast<double>(info.width)/static_cast<double>(info.height);
        out.explicitEquirectangular=false;
        out.suggestedEquirectangular=std::abs(ratio-2.0)<0.08;
        return true;
    } catch (const std::bad_alloc&) {
        error=L"HDR 解码内存不足。"; return false;
    } catch (...) {
        error=L"HDR 解码失败。"; return false;
    }
}

static bool LoadRadianceHdrBounded(const std::wstring& path, std::uint32_t maximumEdge,
                                   HdrImageData& out, int& sourceWidth, int& sourceHeight,
                                   std::wstring& error, const pbr::CancelFn& cancelled) {
    try {
        std::ifstream f(fs::path(path), std::ios::binary);
        if (!f) { error=L"无法打开 HDR 文件。"; return false; }
        RadianceInfo info;
        if (!ParseRadianceHeader(f, info, error)) return false;
        RadiancePixelReader compressedPixels(f);
        const uint64_t pixels=static_cast<uint64_t>(info.width)*static_cast<uint64_t>(info.height);
        if (!pixels || pixels>kMaxHdrPreviewPixels) { error=L"HDR 尺寸或内存需求过大。"; return false; }
        if (cancelled && cancelled()) { error=L"HDR 解码已取消。"; return false; }

        sourceWidth=info.width;
        sourceHeight=info.height;
        const std::uint32_t edge=std::max<std::uint32_t>(1u, maximumEdge);
        const double scale=std::min(1.0, static_cast<double>(edge) /
            static_cast<double>(std::max(info.width, info.height)));
        const int outWidth=std::max(1, static_cast<int>(std::lround(info.width*scale)));
        const int outHeight=std::max(1, static_cast<int>(std::lround(info.height*scale)));

        out={};
        out.width=outWidth;
        out.height=outHeight;
        out.sourcePath=path;
        out.rgba16.assign(static_cast<size_t>(outWidth)*static_cast<size_t>(outHeight)*4u, 0u);
        for (size_t i=0; i<static_cast<size_t>(outWidth)*static_cast<size_t>(outHeight); ++i) {
            out.rgba16[i*4u+3u]=0x3c00u;
        }

        // Radiance RGBE is a sequential scanline format. We still consume every
        // compressed row, but only convert/store the rows and columns that the
        // bounded proxy actually needs. This avoids millions of ldexp/half
        // conversions and the full-resolution float16 allocation on navigation.
        std::vector<int> outputRowForScanline(static_cast<size_t>(info.height), -1);
        for (int oy=0; oy<outHeight; ++oy) {
            const int displayY=std::min(info.height-1,
                static_cast<int>((static_cast<int64_t>(oy)*info.height)/outHeight));
            const int fileY=info.flipY ? (info.height-1-displayY) : displayY;
            outputRowForScanline[static_cast<size_t>(fileY)]=oy;
        }

        std::vector<uint8_t> scan;
        for (int sy=0; sy<info.height; ++sy) {
            if ((sy&15)==0 && cancelled && cancelled()) {
                out={}; error=L"HDR 解码已取消。"; return false;
            }
            const int oy=outputRowForScanline[static_cast<size_t>(sy)];
            if (oy<0) {
                if (!SkipRadianceScanline(compressedPixels, info.width)) {
                    out={}; error=L"HDR RGBE 像素数据损坏或截断。"; return false;
                }
                continue;
            }
            if (!DecodeRadianceScanline(compressedPixels, info.width, scan)) {
                out={}; error=L"HDR RGBE 像素数据损坏或截断。"; return false;
            }
            for (int ox=0; ox<outWidth; ++ox) {
                const int displayX=std::min(info.width-1,
                    static_cast<int>((static_cast<int64_t>(ox)*info.width)/outWidth));
                const int sx=info.flipX ? (info.width-1-displayX) : displayX;
                const uint8_t* r=&scan[static_cast<size_t>(sx)*4u];
                const size_t di=(static_cast<size_t>(oy)*static_cast<size_t>(outWidth)+
                    static_cast<size_t>(ox))*4u;
                out.rgba16[di]=RgbeChannelToHalf(r[0], r[3]);
                out.rgba16[di+1u]=RgbeChannelToHalf(r[1], r[3]);
                out.rgba16[di+2u]=RgbeChannelToHalf(r[2], r[3]);
            }
        }
        const double ratio=static_cast<double>(info.width)/static_cast<double>(info.height);
        out.explicitEquirectangular=false;
        out.suggestedEquirectangular=std::abs(ratio-2.0)<0.08;
        return true;
    } catch (const std::bad_alloc&) {
        out={}; error=L"HDR 解码内存不足。"; return false;
    } catch (...) {
        out={}; error=L"HDR 解码失败。"; return false;
    }
}

bool LoadHdrImageBounded(const std::wstring& path, std::uint32_t maximumEdge,
                         HdrImageData& out, int& sourceWidth, int& sourceHeight,
                         std::wstring& formatLabel, std::wstring& error,
                         const pbr::CancelFn& cancelled) {
    gHdrDecodeCount.fetch_add(1, std::memory_order_relaxed);
    sourceWidth=0;
    sourceHeight=0;
    const std::wstring ext=LowerExt(path);
    if (ext==L".hdr" || ext==L".pic") {
        formatLabel=L"HDR";
        return LoadRadianceHdrBounded(
            path, maximumEdge, out, sourceWidth, sourceHeight, error, cancelled);
    }
    if (ext==L".exr") {
        formatLabel=L"EXR";
        return LoadExrFile(path, out, error, cancelled,
            std::max<std::uint32_t>(1u, maximumEdge), &sourceWidth, &sourceHeight);
    }
    error=L"不支持的 HDR 图像格式。";
    return false;
}

bool LoadHdrImage(const std::wstring&path,HdrImageData&out,std::wstring&formatLabel,std::wstring&error,const pbr::CancelFn& cancelled){
    gHdrDecodeCount.fetch_add(1, std::memory_order_relaxed);
    const std::wstring ext=LowerExt(path);
    if(ext==L".exr"){formatLabel=L"EXR";return LoadExrFile(path,out,error,cancelled);}
    if(ext==L".hdr"||ext==L".pic"){formatLabel=L"HDR";return LoadRadianceHdr(path,out,error,cancelled);}
    error=L"不支持的 HDR 图像格式。";
    return false;
}

static bool ProbeExrEnvironment(const std::wstring& path,bool& explicitLatLong,bool& ratioHint) {
    explicitLatLong=false;ratioHint=false;try {const std::string utf8=WideToUtf8(path);OPENEXR_IMF_NAMESPACE::InputFile file(utf8.c_str());const auto dw=file.header().dataWindow();const int64_t w=(int64_t)dw.max.x-dw.min.x+1,h=(int64_t)dw.max.y-dw.min.y+1;if(w<=0||h<=0||w>(int64_t)kMaxHdrPreviewEdge||h>(int64_t)kMaxHdrPreviewEdge||static_cast<uint64_t>(w)*static_cast<uint64_t>(h)>kMaxHdrPreviewPixels)return false;explicitLatLong=HeaderHasLatLongEnvmap(file.header());ratioHint=std::abs((double)w/(double)h-2.0)<0.08;return true;} catch (...) { return false; }
}
static bool ProbeRadianceEnvironment(const std::wstring&path,bool&ratioHint){ratioHint=false;std::wstring e;std::ifstream f(fs::path(path),std::ios::binary);if(!f)return false;RadianceInfo i;if(!ParseRadianceHeader(f,i,e))return false;ratioHint=std::abs((double)i.width/(double)i.height-2.0)<0.08;return true;}

bool LoadNearbyEnvironmentImage(const std::wstring& sourcePath, HdrImageData& out, std::wstring& resolvedPath, std::wstring& error, const pbr::CancelFn& cancelled) {
    resolvedPath.clear();
    fs::path dir=fs::path(sourcePath).parent_path(); std::error_code ec;std::vector<fs::path> candidates;
    auto score=[](const fs::path&p){std::wstring s=Lower(p.stem().wstring());int v=0;if(s.find(L"hdri")!=std::wstring::npos)v+=8;if(s.find(L"environment")!=std::wstring::npos)v+=8;if(s.find(L"env")!=std::wstring::npos)v+=5;if(s.find(L"studio")!=std::wstring::npos)v+=4;return v;};
    for(auto&it:fs::directory_iterator(dir,ec)){
        if(cancelled&&cancelled()){error=L"HDRI 搜索已取消。";return false;}
        if(ec)break;if(!it.is_regular_file(ec))continue;const std::wstring ext=Lower(it.path().extension().wstring());if(ext!=L".exr"&&ext!=L".hdr"&&ext!=L".pic")continue;if(_wcsicmp(it.path().wstring().c_str(),sourcePath.c_str())==0)continue;
        bool explicitLat=false,ratio=false,ok=false;if(ext==L".exr")ok=ProbeExrEnvironment(it.path().wstring(),explicitLat,ratio);else ok=ProbeRadianceEnvironment(it.path().wstring(),ratio);if(ok&&(explicitLat||ratio))candidates.push_back(it.path());
    }
    if(candidates.empty())return false;
    std::sort(candidates.begin(),candidates.end(),[&](const fs::path&a,const fs::path&b){int sa=score(a),sb=score(b);if(sa!=sb)return sa>sb;return _wcsicmp(a.filename().c_str(),b.filename().c_str())<0;});
    if(candidates.size()>1&&score(candidates.front())==0)return false;
    HdrImageData img;std::wstring label,e;if(!LoadHdrImage(candidates.front().wstring(),img,label,e,cancelled)){error=e;return false;}if(!img.explicitEquirectangular&&!img.suggestedEquirectangular)return false;resolvedPath=candidates.front().wstring();out=std::move(img);return true;
}

// ---- PBR material set detection / preview primitives -----------------------

enum class MapKind { Unknown, BaseColor, Normal, Roughness, Metallic, AO, Height, Opacity, ORM, MetallicRoughness };

static std::wstring CompactName(std::wstring s) {
    s=Lower(std::move(s)); std::wstring out;out.reserve(s.size());for(wchar_t c:s)if(iswalnum(c))out.push_back(c);return out;
}

static bool MatchSuffix(const std::wstring& compact, const std::vector<std::wstring>& names, std::wstring& prefix, MapKind kind, MapKind& outKind) {
    for(const auto& n:names){if(compact.size()>=n.size()&&compact.compare(compact.size()-n.size(),n.size(),n)==0){prefix=compact.substr(0,compact.size()-n.size());outKind=kind;return true;}}return false;
}

static std::wstring StripMapDecorators(std::wstring stem) {
    stem=Lower(std::move(stem));
    auto trimToken=[&](const wchar_t* token){const size_t n=wcslen(token);if(stem.size()>=n&&stem.compare(stem.size()-n,n,token)==0){stem.resize(stem.size()-n);return true;}return false;};
    bool changed=true;while(changed){changed=false;for(const wchar_t* t:{L"_1k",L"_2k",L"_4k",L"_8k",L"_16k",L"-1k",L"-2k",L"-4k",L"-8k",L"-16k",L"_8bit",L"_16bit",L"-8bit",L"-16bit"})if(trimToken(t)){changed=true;break;}}
    return stem;
}

static MapKind ClassifyMapStem(const std::wstring& stem, std::wstring& compactPrefix) {
    const std::wstring c=CompactName(StripMapDecorators(stem)); MapKind k=MapKind::Unknown;
    if(MatchSuffix(c,{L"occlusionroughnessmetallic",L"ambientroughnessmetallic",L"orm",L"arm"},compactPrefix,MapKind::ORM,k))return k;
    if(MatchSuffix(c,{L"metallicroughness",L"metalrough",L"mr"},compactPrefix,MapKind::MetallicRoughness,k))return k;
    if(MatchSuffix(c,{L"basecolor",L"basecolour",L"albedo",L"diffuse",L"diff",L"color",L"colour",L"col"},compactPrefix,MapKind::BaseColor,k))return k;
    if(MatchSuffix(c,{L"normalgl",L"normaldx",L"norgl",L"nordx",L"normal",L"norm",L"nrm",L"nor"},compactPrefix,MapKind::Normal,k))return k;
    if(MatchSuffix(c,{L"roughness",L"rough"},compactPrefix,MapKind::Roughness,k))return k;
    if(MatchSuffix(c,{L"metallic",L"metalness",L"metal"},compactPrefix,MapKind::Metallic,k))return k;
    if(MatchSuffix(c,{L"ambientocclusion",L"occlusion",L"ao"},compactPrefix,MapKind::AO,k))return k;
    if(MatchSuffix(c,{L"displacement",L"displace",L"height",L"disp"},compactPrefix,MapKind::Height,k))return k;
    if(MatchSuffix(c,{L"opacity",L"alpha",L"transparency"},compactPrefix,MapKind::Opacity,k))return k;
    compactPrefix=c;return MapKind::Unknown;
}


static TextureImagePtr TextureFromGeneratedRgba(const pbr::Rgba8Image& image, const wchar_t* label) {
    if (image.Empty() || !image.width || !image.height) return {};
    auto out = std::make_shared<TextureImageData>();
    out->width = static_cast<int>(image.width);
    out->height = static_cast<int>(image.height);
    out->storage = TextureStorage::Rgba8;
    out->rgba8 = image.pixels;
    out->sourceLabel = label;
    return out;
}

static TextureImagePtr TextureFromGeneratedGray(const pbr::Gray8Image& image, const wchar_t* label) {
    if ((!image.uniform && image.Empty()) || !image.width || !image.height) return {};
    const std::uint32_t w = image.uniform ? 1u : image.width;
    const std::uint32_t h = image.uniform ? 1u : image.height;
    auto out = std::make_shared<TextureImageData>();
    out->width = static_cast<int>(w);
    out->height = static_cast<int>(h);
    out->storage = TextureStorage::Rgba8;
    out->rgba8.resize(static_cast<std::size_t>(w) * h * 4u);
    if (image.uniform) {
        const std::uint8_t v = image.uniformValue;
        out->rgba8 = {v, v, v, 255u};
    } else {
        for (std::size_t i = 0; i < image.pixels.size(); ++i) {
            const std::uint8_t v = image.pixels[i];
            out->rgba8[i * 4u + 0u] = v;
            out->rgba8[i * 4u + 1u] = v;
            out->rgba8[i * 4u + 2u] = v;
            out->rgba8[i * 4u + 3u] = 255u;
        }
    }
    out->sourceLabel = label;
    return out;
}

static pbr::Rgba8Image RgbaFromTexture(const TextureImagePtr& texture) {
    pbr::Rgba8Image out{};
    if (!texture || texture->storage != TextureStorage::Rgba8 || texture->rgba8.empty() ||
        texture->width <= 0 || texture->height <= 0) return out;
    out.width = static_cast<std::uint32_t>(texture->width);
    out.height = static_cast<std::uint32_t>(texture->height);
    out.pixels = texture->rgba8;
    return out;
}

static pbr::Gray8Image GrayFromTexture(const TextureImagePtr& texture, std::uint8_t channel) {
    pbr::Gray8Image out{};
    if (!texture || texture->storage != TextureStorage::Rgba8 || texture->rgba8.empty() ||
        texture->width <= 0 || texture->height <= 0) return out;
    out.width = static_cast<std::uint32_t>(texture->width);
    out.height = static_cast<std::uint32_t>(texture->height);
    out.pixels.resize(static_cast<std::size_t>(out.width) * out.height);
    const std::uint8_t c = std::min<std::uint8_t>(channel, 3u);
    for (std::size_t i = 0; i < out.pixels.size(); ++i) out.pixels[i] = texture->rgba8[i * 4u + c];
    return out;
}

static std::shared_ptr<pbr::Result> ResolveMapSetFromMaterial(const MaterialData& mat) {
    auto out = std::make_shared<pbr::Result>();
    out->diffuse = RgbaFromTexture(mat.baseColorTexture);
    out->normal = RgbaFromTexture(mat.normalTexture);
    out->roughness = GrayFromTexture(mat.roughnessTexture, mat.roughnessSampling.channel);
    out->ao = GrayFromTexture(mat.aoTexture, mat.aoSampling.channel);
    out->height = GrayFromTexture(mat.heightTexture, mat.heightSampling.channel);
    if (mat.metallicTexture) {
        out->metallic = GrayFromTexture(mat.metallicTexture, mat.metallicSampling.channel);
    } else {
        out->metallic.uniform = true;
        out->metallic.uniformValue = static_cast<std::uint8_t>(std::clamp(mat.metallic, 0.0f, 1.0f) * 255.0f + 0.5f);
        out->metallic.width = 1u;
        out->metallic.height = 1u;
    }
    return out;
}

static bool BuildMaterialFromFolder(const std::wstring& selectedTexture, MaterialData& mat,
                                    std::wstring& setName, std::wstring& error,
                                    const pbr::Params& generatorParams,
                                    const pbr::CancelFn& cancelled,
                                    std::shared_ptr<pbr::Result>* resolvedMapSetOut,
                                    bool forceSelectedAsBaseColor) {
    fs::path selected(selectedTexture); std::wstring selectedPrefix; MapKind selectedKind=ClassifyMapStem(selected.stem().wstring(),selectedPrefix);
    std::error_code ec; fs::path dir=selected.parent_path();
    struct Candidate{fs::path path;MapKind kind;std::wstring prefix;};std::vector<Candidate> items;
    for(auto&it:fs::directory_iterator(dir,ec)){if(ec)break;if(cancelled&&cancelled()){error=L"PBR 生成已取消。";return false;}if(!it.is_regular_file(ec)||!IsImageExt(Lower(it.path().extension().wstring())))continue;std::wstring pfx;MapKind k=ClassifyMapStem(it.path().stem().wstring(),pfx);if(k!=MapKind::Unknown)items.push_back({it.path(),k,pfx});}
    if(items.empty()&&!forceSelectedAsBaseColor){error=L"这个文件夹没有识别到 PBR 贴图命名。";return false;}
    bool selectedActsAsBaseColor=false;
    if(forceSelectedAsBaseColor){
        if(selectedKind==MapKind::Unknown) selectedPrefix=CompactName(StripMapDecorators(selected.stem().wstring()));
        selectedActsAsBaseColor=true;
    } else if(selectedKind==MapKind::Unknown){
        // Never jump to an unrelated material set just because one happens to exist in the folder.
        // A suffix-less selected image is accepted only when its own stem exactly matches a
        // recognized set prefix (eg. wood.jpg + wood_normal.png + wood_roughness.png).
        const std::wstring selectedStem=CompactName(StripMapDecorators(selected.stem().wstring()));
        bool related=false;for(const auto&i:items)if(i.prefix==selectedStem){related=true;break;}
        if(!related){error=L"这张图片本身不是可识别的 PBR 贴图，也没有与它同名的一套 PBR 贴图。";return false;}
        selectedPrefix=selectedStem;selectedActsAsBaseColor=true;
    }
    std::unordered_map<MapKind,fs::path> chosen;for(const auto&i:items){if(i.prefix==selectedPrefix&&!chosen.count(i.kind))chosen[i.kind]=i.path;}
    if(selectedActsAsBaseColor&&!chosen.count(MapKind::BaseColor))chosen[MapKind::BaseColor]=selected;
    if(chosen.empty()){error=L"没有找到与这张图同组的 PBR 贴图。";return false;}
    std::unordered_map<std::wstring,TextureImagePtr> cache;
    auto load=[&](MapKind k)->TextureImagePtr{auto it=chosen.find(k);if(it==chosen.end())return{};std::wstring key=Lower(it->second.wstring());auto ci=cache.find(key);if(ci!=cache.end())return ci->second;auto img=LoadTextureFile(it->second.wstring());cache[key]=img;return img;};
    mat={};mat.baseColor={1,1,1,1};mat.roughness=0.55f;mat.metallic=0.0f;mat.ao=1.0f;
    mat.baseColorTexture=load(MapKind::BaseColor);mat.normalTexture=load(MapKind::Normal);mat.roughnessTexture=load(MapKind::Roughness);mat.metallicTexture=load(MapKind::Metallic);mat.aoTexture=load(MapKind::AO);mat.heightTexture=load(MapKind::Height);mat.opacityTexture=load(MapKind::Opacity);
    auto nit=chosen.find(MapKind::Normal);if(mat.normalTexture&&nit!=chosen.end()){std::wstring ns=Lower(nit->second.stem().wstring());if(ns.find(L"normaldx")!=std::wstring::npos||ns.find(L"nordx")!=std::wstring::npos||ns.find(L"directx")!=std::wstring::npos||ns.find(L"_dx")!=std::wstring::npos)mat.normalYSign=-1.0f;}
    if(auto orm=load(MapKind::ORM)){
        if(!mat.aoTexture){mat.aoTexture=orm;mat.aoSampling.channel=0;}
        if(!mat.roughnessTexture){mat.roughnessTexture=orm;mat.roughnessSampling.channel=1;}
        if(!mat.metallicTexture){mat.metallicTexture=orm;mat.metallicSampling.channel=2;}
    }
    if(auto mr=load(MapKind::MetallicRoughness)){
        if(!mat.roughnessTexture){mat.roughnessTexture=mr;mat.roughnessSampling.channel=1;}
        if(!mat.metallicTexture){mat.metallicTexture=mr;mat.metallicSampling.channel=2;}
    }

    // Authored maps always win. Generate only missing channels from a decodable
    // RGBA BaseColor; DDS remains previewable but is not CPU-expanded just to infer maps.
    if (mat.baseColorTexture && mat.baseColorTexture->storage == TextureStorage::Rgba8 &&
        !mat.baseColorTexture->rgba8.empty()) {
        pbr::Map requested = pbr::Map::None;
        if (!mat.normalTexture) requested |= pbr::Map::Normal;
        if (!mat.roughnessTexture) requested |= pbr::Map::Roughness;
        if (!mat.aoTexture) requested |= pbr::Map::Ao;
        if (!mat.heightTexture) requested |= pbr::Map::Height;
        if (!mat.metallicTexture && generatorParams.inferMetallic) requested |= pbr::Map::Metallic;
        if (generatorParams.seamlessEnabled || generatorParams.delightEnabled) requested |= pbr::Map::Diffuse;
        if (pbr::Any(requested)) {
            auto generated = std::make_shared<pbr::Result>();
            pbr::Rgba8View view{};
            view.pixels = mat.baseColorTexture->rgba8.data();
            view.width = static_cast<std::uint32_t>(mat.baseColorTexture->width);
            view.height = static_cast<std::uint32_t>(mat.baseColorTexture->height);
            view.strideBytes = static_cast<std::size_t>(view.width) * 4u;
            if (!pbr::Generate(view, requested, generatorParams, *generated, cancelled)) {
                if (cancelled && cancelled()) { error=L"PBR 生成已取消。"; return false; }
                error=L"PBR 缺失贴图生成失败。"; return false;
            }
            if (!generated->diffuse.Empty()) mat.baseColorTexture=TextureFromGeneratedRgba(generated->diffuse,L"generated:diffuse");
            if (!mat.normalTexture&&!generated->normal.Empty()) mat.normalTexture=TextureFromGeneratedRgba(generated->normal,L"generated:normal");
            if (!mat.roughnessTexture&&!generated->roughness.Empty()) mat.roughnessTexture=TextureFromGeneratedGray(generated->roughness,L"generated:roughness");
            if (!mat.aoTexture&&!generated->ao.Empty()) mat.aoTexture=TextureFromGeneratedGray(generated->ao,L"generated:ao");
            if (!mat.heightTexture&&!generated->height.Empty()) mat.heightTexture=TextureFromGeneratedGray(generated->height,L"generated:height");
            if (!mat.metallicTexture&&!generated->metallic.Empty()&&!generated->metallic.uniform) mat.metallicTexture=TextureFromGeneratedGray(generated->metallic,L"generated:metallic");
        }
    }
    // Folder PBR maps are authored scalar maps, not glTF factors. A texture must
    // therefore be multiplied by 1 rather than the old default metallic=0 / roughness=.55.
    if(mat.roughnessTexture)mat.roughness=1.0f;
    if(mat.metallicTexture)mat.metallic=1.0f;
    if(mat.opacityTexture)mat.alphaMode=AlphaMode::Blend;
    int useful=(mat.baseColorTexture?1:0)+(mat.normalTexture?1:0)+(mat.roughnessTexture?1:0)+(mat.metallicTexture?1:0)+(mat.aoTexture?1:0)+(mat.heightTexture?1:0)+(mat.opacityTexture?1:0);
    if(useful<1){error=L"PBR 贴图文件存在，但当前解码器无法读取。";return false;}
    setName=selectedPrefix.empty()?selected.stem().wstring():selectedPrefix;
    if(resolvedMapSetOut) *resolvedMapSetOut=ResolveMapSetFromMaterial(mat);
    return true;
}

static void AddQuad(ModelData&m,uint32_t a,uint32_t b,uint32_t c,uint32_t d){m.indices.insert(m.indices.end(),{a,b,c,a,c,d});}

static void AddSubdividedCubeFace(ModelData& m, int subdivisions,
                                  const XMFLOAT3& center, const XMFLOAT3& uAxis,
                                  const XMFLOAT3& vAxis, const XMFLOAT3& normal) {
    const uint32_t base=static_cast<uint32_t>(m.vertices.size());
    const XMFLOAT4 tangent{uAxis.x,uAxis.y,uAxis.z,1.0f};
    for(int y=0;y<=subdivisions;++y){
        const float v=static_cast<float>(y)/static_cast<float>(subdivisions);
        const float sv=(v-0.5f)*2.0f;
        for(int x=0;x<=subdivisions;++x){
            const float u=static_cast<float>(x)/static_cast<float>(subdivisions);
            const float su=(u-0.5f)*2.0f;
            Vertex q{};
            q.position={center.x+uAxis.x*su+vAxis.x*sv,
                        center.y+uAxis.y*su+vAxis.y*sv,
                        center.z+uAxis.z*su+vAxis.z*sv};
            q.normal=normal; q.uv0={u,1.0f-v}; q.uv1=q.uv0; q.tangent=tangent;
            m.vertices.push_back(q);
        }
    }
    const uint32_t row=static_cast<uint32_t>(subdivisions+1);
    for(int y=0;y<subdivisions;++y)for(int x=0;x<subdivisions;++x){
        const uint32_t a=base+static_cast<uint32_t>(y)*row+static_cast<uint32_t>(x);
        const uint32_t b=a+1u,d=a+row,c=d+1u;
        AddQuad(m,a,d,c,b);
    }
}

ModelData BuildMaterialPreviewModel(const MaterialData& material,const std::wstring& sourcePath,const std::wstring& setName,PreviewShape shape){
    ModelData m{};m.sourcePath=sourcePath;m.formatLabel=L"PBR";m.materialSetName=setName;m.materialPreview=true;m.materials.push_back(material);
    if(shape==PreviewShape::Sphere){
        const int seg=128,rings=64;const float PI=3.14159265358979323846f;
        m.vertices.reserve((seg+1)*(rings+1));
        for(int y=0;y<=rings;++y){float v=(float)y/rings;float phi=v*PI;float sp=sinf(phi),cp=cosf(phi);for(int x=0;x<=seg;++x){float u=(float)x/seg;float th=u*2*PI;float st=sinf(th),ct=cosf(th);XMFLOAT3 p{sp*st,cp,sp*ct};Vertex vert{};vert.position=p;vert.normal=p;vert.uv0={u,v};vert.uv1=vert.uv0;vert.tangent={ct,0,-st,1};m.vertices.push_back(vert);}}
        for(int y=0;y<rings;++y)for(int x=0;x<seg;++x){uint32_t a=y*(seg+1)+x,b=a+1,d=(y+1)*(seg+1)+x,c=d+1;AddQuad(m,a,d,c,b);}
    } else if(shape==PreviewShape::Plane){
        const int n=128; m.vertices.reserve((n+1)*(n+1));
        for(int y=0;y<=n;++y)for(int x=0;x<=n;++x){float u=(float)x/n,v=(float)y/n;Vertex q{};q.position={(u-.5f)*2.0f,0,(v-.5f)*2.0f};q.normal={0,1,0};q.uv0={u,1-v};q.uv1=q.uv0;q.tangent={1,0,0,1};m.vertices.push_back(q);}for(int y=0;y<n;++y)for(int x=0;x<n;++x){uint32_t a=y*(n+1)+x,b=a+1,d=(y+1)*(n+1)+x,c=d+1;AddQuad(m,a,d,c,b);}
    } else if(shape==PreviewShape::Cylinder){
        const int seg=128, rows=32; const float PI=3.14159265358979323846f;
        m.vertices.reserve((seg+1)*(rows+1)+(seg+1)*2+2);
        for(int y=0;y<=rows;++y){float v=(float)y/rows;float py=v*2.0f-1.0f;for(int x=0;x<=seg;++x){float u=(float)x/seg;float th=u*2.0f*PI;float st=sinf(th),ct=cosf(th);Vertex q{};q.position={st,py,ct};q.normal={st,0,ct};q.uv0={u,1.0f-v};q.uv1=q.uv0;q.tangent={ct,0,-st,1};m.vertices.push_back(q);}}
        for(int y=0;y<rows;++y)for(int x=0;x<seg;++x){uint32_t a=y*(seg+1)+x,b=a+1,d=(y+1)*(seg+1)+x,c=d+1;AddQuad(m,a,d,c,b);}
        for(int cap=0;cap<2;++cap){const float py=cap?1.0f:-1.0f;const float ny=cap?1.0f:-1.0f;const uint32_t center=(uint32_t)m.vertices.size();Vertex c{};c.position={0,py,0};c.normal={0,ny,0};c.uv0={0.5f,0.5f};c.uv1=c.uv0;c.tangent={1,0,0,1};m.vertices.push_back(c);const uint32_t ring=(uint32_t)m.vertices.size();for(int x=0;x<=seg;++x){float u=(float)x/seg;float th=u*2.0f*PI;float st=sinf(th),ct=cosf(th);Vertex q{};q.position={st,py,ct};q.normal={0,ny,0};q.uv0={0.5f+st*0.5f,0.5f-ct*0.5f};q.uv1=q.uv0;q.tangent={1,0,0,1};m.vertices.push_back(q);}for(int x=0;x<seg;++x){if(cap)m.indices.insert(m.indices.end(),{center,ring+(uint32_t)x,ring+(uint32_t)x+1});else m.indices.insert(m.indices.end(),{center,ring+(uint32_t)x+1,ring+(uint32_t)x});}}
    } else {
        // Height displacement happens in the vertex shader. A 24-vertex cube only
        // moves its corners, so a valid authored Height map can look as if it does
        // nothing. Subdivide every face so Cube has deterministic, visible height
        // displacement comparable to Plane/Sphere/Cylinder.
        constexpr int n=32;
        m.vertices.reserve(6u*static_cast<size_t>(n+1)*static_cast<size_t>(n+1));
        AddSubdividedCubeFace(m,n,{0,0,1},{1,0,0},{0,-1,0},{0,0,1});
        AddSubdividedCubeFace(m,n,{0,0,-1},{-1,0,0},{0,-1,0},{0,0,-1});
        AddSubdividedCubeFace(m,n,{-1,0,0},{0,0,1},{0,-1,0},{-1,0,0});
        AddSubdividedCubeFace(m,n,{1,0,0},{0,0,-1},{0,-1,0},{1,0,0});
        AddSubdividedCubeFace(m,n,{0,1,0},{1,0,0},{0,0,1},{0,1,0});
        AddSubdividedCubeFace(m,n,{0,-1,0},{1,0,0},{0,0,-1},{0,-1,0});
    }
    m.submeshes.push_back({0,(uint32_t)m.indices.size(),0,{}});FinalizeBounds(m);return m;
}

bool LoadPbrMaterialPreview(const std::wstring& selectedTexture,PreviewShape shape,ModelData& out,std::wstring& error,
                            const pbr::Params& generatorParams,const pbr::CancelFn& cancelled,
                            std::shared_ptr<pbr::Result>* resolvedMapSet,bool forceSelectedAsBaseColor){MaterialData mat;std::wstring setName;if(!BuildMaterialFromFolder(selectedTexture,mat,setName,error,generatorParams,cancelled,resolvedMapSet,forceSelectedAsBaseColor))return false;out=BuildMaterialPreviewModel(mat,selectedTexture,setName,shape);return true;}

ModelData BuildPreviewGeometry(PreviewShape shape) {
    MaterialData material{};
    return BuildMaterialPreviewModel(material, L"", L"", shape);
}

bool BuildProceduralSkyEnvironment(ModelEnvironmentPreset preset, HdrImageData& out, std::wstring& error) {
    out = {};
    error.clear();
    if (preset != ModelEnvironmentPreset::BlueSky && preset != ModelEnvironmentPreset::Sunset) {
        error = L"不支持的程序化天空预设。";
        return false;
    }

    static std::mutex s_cacheMutex;
    static HdrImageData s_blueCache;
    static HdrImageData s_sunsetCache;
    {
        std::lock_guard<std::mutex> lock(s_cacheMutex);
        const HdrImageData& cached = preset == ModelEnvironmentPreset::BlueSky ? s_blueCache : s_sunsetCache;
        if (!cached.empty()) {
            out = cached;
            return true;
        }
    }

    constexpr int kWidth = 1536;
    constexpr int kHeight = 768;
    constexpr float kPi = 3.14159265358979323846f;
    constexpr float kDegToRad = kPi / 180.0f;

    struct Vec3 {
        float x = 0.0f, y = 0.0f, z = 0.0f;
        Vec3 operator+(const Vec3& o) const noexcept { return {x + o.x, y + o.y, z + o.z}; }
        Vec3 operator-(const Vec3& o) const noexcept { return {x - o.x, y - o.y, z - o.z}; }
        Vec3 operator*(float s) const noexcept { return {x * s, y * s, z * s}; }
        Vec3& operator+=(const Vec3& o) noexcept { x += o.x; y += o.y; z += o.z; return *this; }
    };
    auto lerpV = [](const Vec3& a, const Vec3& b, float t) noexcept {
        return Vec3{a.x + (b.x - a.x) * t, a.y + (b.y - a.y) * t, a.z + (b.z - a.z) * t};
    };
    auto smoothstep = [](float e0, float e1, float x) noexcept {
        const float t = std::clamp((x - e0) / (e1 - e0), 0.0f, 1.0f);
        return t * t * (3.0f - 2.0f * t);
    };
    auto boostChroma = [](const Vec3& c, float sat) noexcept {
        const float lum = 0.2126f * c.x + 0.7152f * c.y + 0.0722f * c.z;
        return Vec3{
            std::max(0.0f, lum + (c.x - lum) * sat),
            std::max(0.0f, lum + (c.y - lum) * sat),
            std::max(0.0f, lum + (c.z - lum) * sat)
        };
    };
    auto hash2 = [](int32_t ix, int32_t iy) noexcept {
        uint32_t n = static_cast<uint32_t>(ix) * 374761393u + static_cast<uint32_t>(iy) * 668265263u;
        n = (n ^ (n >> 13u)) * 1274126177u;
        n = n ^ (n >> 16u);
        return static_cast<float>(n) * (1.0f / 4294967295.0f);
    };
    auto valueNoise = [&](float x, float y) noexcept {
        const float fx0 = std::floor(x);
        const float fy0 = std::floor(y);
        const int32_t ix = static_cast<int32_t>(fx0);
        const int32_t iy = static_cast<int32_t>(fy0);
        const float fx = x - fx0;
        const float fy = y - fy0;
        const float ux = fx * fx * (3.0f - 2.0f * fx);
        const float uy = fy * fy * (3.0f - 2.0f * fy);
        const float a = hash2(ix, iy);
        const float b = hash2(ix + 1, iy);
        const float c = hash2(ix, iy + 1);
        const float d = hash2(ix + 1, iy + 1);
        return (a + (b - a) * ux) + ((c - a) + (a - b - c + d) * ux) * uy;
    };
    auto fbm = [&](float x, float y, int octaves) noexcept {
        float val = 0.0f;
        float amp = 0.5f;
        float norm = 0.0f;
        for (int o = 0; o < octaves; ++o) {
            val += amp * valueNoise(x, y);
            norm += amp;
            const float nx = (x * 0.80f - y * 0.60f) * 2.03f + 17.3f;
            const float ny = (x * 0.60f + y * 0.80f) * 2.03f + 31.7f;
            x = nx;
            y = ny;
            amp *= 0.5f;
        }
        return val / norm;
    };

    const bool sunset = preset == ModelEnvironmentPreset::Sunset;
    Vec3 sunDir = sunset ? Vec3{0.28f, 0.145f, 0.949f} : Vec3{0.34f, 0.50f, 0.796f};
    const float sunLen = std::sqrt(sunDir.x * sunDir.x + sunDir.y * sunDir.y + sunDir.z * sunDir.z);
    sunDir = sunDir * (1.0f / std::max(sunLen, 1e-6f));
    const float sunHorizLen = std::max(std::sqrt(sunDir.x * sunDir.x + sunDir.z * sunDir.z), 1e-6f);
    const float sunHx = sunDir.x / sunHorizLen;
    const float sunHz = sunDir.z / sunHorizLen;

    // AgX-compensated multi-stop atmospheric gradient (exposure = -0.5 EV in kImageShader)
    auto skyGradient = [&](float dx, float up, float dz, float azDot) noexcept -> Vec3 {
        const float sunDot = std::max(0.0f, dx * sunDir.x + up * sunDir.y + dz * sunDir.z);
        if (!sunset) {
            const Vec3 cHorizon{1.05f, 1.38f, 1.92f};
            const Vec3 cLow{0.28f, 0.68f, 1.65f};
            const Vec3 cMid{0.10f, 0.36f, 1.32f};
            const Vec3 cZenith{0.035f, 0.145f, 0.78f};
            Vec3 sky = lerpV(cHorizon, cLow, smoothstep(0.0f, 0.20f, up));
            sky = lerpV(sky, cMid, smoothstep(0.14f, 0.52f, up));
            sky = lerpV(sky, cZenith, smoothstep(0.45f, 1.00f, up));
            const float aureole = std::pow(sunDot, 5.0f) * 0.26f + std::pow(sunDot, 24.0f) * 0.45f;
            sky += Vec3{1.15f, 1.08f, 0.92f} * aureole;
            const float haze = std::exp(-up * 11.0f) * (0.28f + 0.14f * azDot);
            sky += Vec3{0.82f, 1.02f, 1.28f} * haze;
            return boostChroma(sky, 1.18f);
        }
        const float azMix = std::pow(azDot, 1.25f);
        const Vec3 c0 = lerpV({1.42f, 0.44f, 0.42f}, {2.55f, 0.56f, 0.22f}, azMix);
        const Vec3 c1 = lerpV({0.98f, 0.36f, 0.48f}, {2.25f, 0.34f, 0.22f}, azMix);
        const Vec3 c2 = lerpV({0.42f, 0.38f, 0.78f}, {1.28f, 0.36f, 0.46f}, azMix);
        const Vec3 c3 = lerpV({0.22f, 0.36f, 0.78f}, {0.38f, 0.50f, 0.94f}, azMix);
        const Vec3 c4 = lerpV({0.14f, 0.30f, 0.74f}, {0.16f, 0.34f, 0.82f}, azMix);
        Vec3 sky = lerpV(c0, c1, smoothstep(0.0f, 0.16f, up));
        sky = lerpV(sky, c2, smoothstep(0.11f, 0.35f, up));
        sky = lerpV(sky, c3, smoothstep(0.26f, 0.58f, up));
        sky = lerpV(sky, c4, smoothstep(0.50f, 1.00f, up));
        sky += Vec3{1.75f, 0.36f, 0.16f} * (std::pow(sunDot, 3.4f) * 0.54f);
        sky += Vec3{2.05f, 0.56f, 0.22f} * (std::pow(sunDot, 15.0f) * 1.18f);
        sky += Vec3{2.25f, 0.96f, 0.44f} * (std::pow(sunDot, 84.0f) * 2.25f);
        return boostChroma(sky, 1.30f);
    };

    HdrImageData generated;
    generated.width = kWidth;
    generated.height = kHeight;
    generated.explicitEquirectangular = true;
    generated.suggestedEquirectangular = true;
    generated.sourcePath = sunset ? L"procedural://sky/sunset" : L"procedural://sky/blue";
    generated.rgba16.resize(static_cast<size_t>(kWidth) * static_cast<size_t>(kHeight) * 4u);

    const float sunDiscInner = (sunset ? 1.35f : 1.25f) * kDegToRad;
    const float sunDiscOuter = (sunset ? 1.95f : 1.85f) * kDegToRad;
    const Vec3 blueCloudShadow{0.36f, 0.58f, 1.05f};
    const Vec3 blueCloudLit{1.85f, 1.92f, 2.05f};
    const Vec3 blueCirrusCol{1.50f, 1.68f, 1.95f};
    const Vec3 blueWaterDeep{0.020f, 0.095f, 0.28f};
    const Vec3 sunsetCloudDark{0.42f, 0.16f, 0.24f};
    const Vec3 sunsetCloudRose{1.95f, 0.32f, 0.26f};
    const Vec3 sunsetCloudOrange{2.75f, 0.62f, 0.22f};
    const Vec3 sunsetCloudGold{3.10f, 1.25f, 0.44f};
    const Vec3 sunsetWaterDeep{0.048f, 0.058f, 0.125f};

    for (int y = 0; y < kHeight; ++y) {
        const float v = (static_cast<float>(y) + 0.5f) / static_cast<float>(kHeight);
        const float lat = (0.5f - v) * kPi;
        const float cosLat = std::cos(lat);
        const float dy = std::sin(lat);
        const float up = std::max(0.0f, dy);
        const float down = std::max(0.0f, -dy);
        const float skyMask = smoothstep(-0.005f, 0.005f, dy);
        const float mist = std::exp(-std::abs(dy) * 32.0f) * 0.28f;
        const float tCloud = 1.35f / (up + 0.14f);
        const float tWater = 1.0f / std::max(down, 0.035f);
        const float horizFadeMain = smoothstep(0.015f, sunset ? 0.19f : 0.20f, dy);
        const float horizFadeWisp = smoothstep(sunset ? 0.03f : 0.04f, sunset ? 0.24f : 0.28f, dy);
        const float waterFade = smoothstep(0.0f, 0.025f, down);
        const float fresnel = sunset
            ? (0.22f + 0.78f * std::pow(1.0f - down, 3.2f))
            : (0.12f + 0.88f * std::pow(1.0f - down, 3.8f));

        for (int x = 0; x < kWidth; ++x) {
            const float u = (static_cast<float>(x) + 0.5f) / static_cast<float>(kWidth);
            const float lon = (u - 0.5f) * 2.0f * kPi;
            const float dx = cosLat * std::sin(lon);
            const float dz = cosLat * std::cos(lon);
            const float dirHl = std::max(std::sqrt(dx * dx + dz * dz), 1e-6f);
            const float azDot = std::max(0.0f, (dx * sunHx + dz * sunHz) / dirHl);
            const float sunDot = std::max(0.0f, dx * sunDir.x + dy * sunDir.y + dz * sunDir.z);

            Vec3 finalRgb{};
            if (skyMask > 0.0001f) {
                Vec3 sky = skyGradient(dx, up, dz, azDot);
                float cloudOcc = 0.0f;

                if (horizFadeMain > 0.0001f || horizFadeWisp > 0.0001f) {
                    const float cx = dx * tCloud;
                    const float cz = dz * tCloud;
                    if (!sunset) {
                        const float sx = cx * 0.56f + 3.1f;
                        const float sz = cz * 0.48f + 1.9f;
                        const float wx = fbm(sx + 1.3f, sz + 4.7f, 3) - 0.5f;
                        const float wz = fbm(sx + 6.1f, sz + 2.3f, 3) - 0.5f;
                        const float baseN = fbm(sx + wx * 0.48f, sz + wz * 0.48f, 5);
                        const float lightN = fbm(sx + wx * 0.48f + sunDir.x * 0.14f,
                                                 sz + wz * 0.48f + sunDir.z * 0.14f, 4);
                        const float cirrus = fbm(cx * 0.72f + 9.2f + wx * 0.65f, cz * 0.28f + 3.4f, 4);

                        const float covCum = smoothstep(0.47f, 0.70f, baseN);
                        const float covCir = smoothstep(0.51f, 0.77f, cirrus) * 0.46f;
                        const float alphaCum = covCum * horizFadeMain * 0.90f;
                        const float alphaCir = covCir * horizFadeWisp * 0.55f;

                        const float lit = std::clamp((baseN - lightN) * 4.5f + 0.58f, 0.0f, 1.0f);
                        const float silver = std::pow(sunDot, 8.0f) * (1.0f - covCum * 0.35f);
                        Vec3 cumCol = lerpV(blueCloudShadow, blueCloudLit, std::pow(lit, 0.85f));
                        cumCol += Vec3{0.65f, 0.64f, 0.58f} * (silver * 0.45f);
                        sky = lerpV(sky, blueCirrusCol, alphaCir);
                        sky = lerpV(sky, cumCol, alphaCum);
                        cloudOcc = std::clamp(alphaCum + alphaCir * 0.35f, 0.0f, 1.0f);
                    } else {
                        const float sx = cx * 0.46f + 4.3f;
                        const float sz = cz * 0.88f + 2.1f;
                        const float wx = fbm(sx + 2.7f, sz + 5.1f, 3) - 0.5f;
                        const float wz = fbm(sx + 7.9f, sz + 1.9f, 3) - 0.5f;
                        const float baseN = fbm(sx + wx * 0.52f, sz + wz * 0.42f, 5);
                        const float lightN = fbm(sx + wx * 0.52f + sunDir.x * 0.16f,
                                                 sz + wz * 0.42f + sunDir.z * 0.16f, 4);
                        const float cov = smoothstep(0.45f, 0.71f, baseN);
                        const float wisp = smoothstep(0.47f, 0.76f,
                            fbm(cx * 0.55f + 4.0f + wz * 0.5f, cz * 0.24f + 8.3f, 4)) * 0.50f;
                        const float alphaMain = cov * horizFadeMain * 0.88f;
                        const float alphaWisp = wisp * horizFadeWisp * 0.58f;

                        const float lit = std::clamp((baseN - lightN) * 4.8f + 0.50f, 0.0f, 1.0f);
                        const float warmProx = std::pow(sunDot, 2.0f);
                        const float silver = std::pow(sunDot, 7.0f) * (1.0f - cov * 0.45f);
                        const Vec3 litTint = lerpV(sunsetCloudRose, sunsetCloudOrange, warmProx);
                        Vec3 cloudCol = lerpV(sunsetCloudDark, litTint, std::pow(lit, 0.88f));
                        const float rim = (1.0f - cov) * cov * 4.0f * std::pow(sunDot, 1.6f) + silver * 0.95f;
                        cloudCol += sunsetCloudGold * (rim * 0.62f);

                        const Vec3 wispCol = lerpV({1.22f, 0.32f, 0.38f}, {2.25f, 0.64f, 0.34f},
                                                   std::pow(sunDot, 1.5f));
                        sky = lerpV(sky, wispCol, alphaWisp);
                        sky = lerpV(sky, cloudCol, alphaMain);
                        cloudOcc = std::clamp(alphaMain + alphaWisp * 0.3f, 0.0f, 1.0f);
                    }
                }

                // Crisp anti-aliased round sun disc (~13px wide at 1536x768, never squares!)
                const float sunAng = std::acos(std::clamp(sunDot, -1.0f, 1.0f));
                const float disc = 1.0f - smoothstep(sunDiscInner, sunDiscOuter, sunAng);
                Vec3 sunRgb{};
                if (!sunset) {
                    const float corona = std::exp(-sunAng * 16.0f) * 1.65f + std::exp(-sunAng * 5.0f) * 0.25f;
                    sunRgb = Vec3{8.5f, 8.2f, 7.2f} * disc + Vec3{1.9f, 1.85f, 1.72f} * corona;
                } else {
                    const float corona = std::exp(-sunAng * 14.0f) * 1.45f + std::exp(-sunAng * 4.5f) * 0.32f;
                    sunRgb = Vec3{7.5f, 3.8f, 1.45f} * disc + Vec3{2.2f, 0.92f, 0.28f} * corona;
                }
                sky += sunRgb * (1.0f - cloudOcc * 0.72f);
                finalRgb = sky;
            }

            if (skyMask < 0.9999f) {
                const Vec3 reflSky = skyGradient(dx, down, dz, azDot);
                const float ripple = fbm(dx * tWater * 1.4f, dz * tWater * 5.5f, 3) - 0.5f;
                const float ripple2 = fbm(dx * tWater * 2.8f + 4.2f, dz * tWater * 9.5f + 1.1f, 2) - 0.5f;
                const float wave = ripple * 0.038f + ripple2 * 0.018f;
                const float reflY = std::max(down + wave, 0.001f);
                const float rLen = std::sqrt(dx * dx + reflY * reflY + dz * dz);
                const float rDot = std::max(0.0f, (dx * sunDir.x + reflY * sunDir.y + dz * sunDir.z) / rLen);
                const float sparkle = smoothstep(0.08f, 0.30f, std::abs(wave) * 12.0f);

                Vec3 ground{};
                if (!sunset) {
                    ground = lerpV(blueWaterDeep, reflSky * 0.78f, fresnel);
                    const float glitter = std::pow(rDot, 40.0f) * 0.65f + std::pow(rDot, 220.0f) * 2.20f;
                    ground += Vec3{1.50f, 1.65f, 1.80f} * (glitter * (0.40f + 0.70f * sparkle) * waterFade);
                } else {
                    ground = lerpV(sunsetWaterDeep, reflSky * 0.85f, fresnel);
                    const float glitter = std::pow(rDot, 28.0f) * 1.15f + std::pow(rDot, 160.0f) * 3.40f;
                    ground += Vec3{2.75f, 0.68f, 0.26f} * (glitter * (0.45f + 0.75f * sparkle) * waterFade);
                }
                finalRgb = lerpV(ground, finalRgb, skyMask);
            }

            if (mist > 0.001f) {
                const Vec3 mistCol = !sunset
                    ? Vec3{0.88f, 1.18f, 1.62f}
                    : lerpV({1.28f, 0.38f, 0.38f}, {2.25f, 0.62f, 0.28f}, std::pow(sunDot, 1.5f));
                finalRgb = lerpV(finalRgb, mistCol, mist);
            }

            const size_t offset = (static_cast<size_t>(y) * static_cast<size_t>(kWidth) + static_cast<size_t>(x)) * 4u;
            generated.rgba16[offset + 0u] = XMConvertFloatToHalf(std::clamp(finalRgb.x, 0.0f, 10.0f));
            generated.rgba16[offset + 1u] = XMConvertFloatToHalf(std::clamp(finalRgb.y, 0.0f, 10.0f));
            generated.rgba16[offset + 2u] = XMConvertFloatToHalf(std::clamp(finalRgb.z, 0.0f, 10.0f));
            generated.rgba16[offset + 3u] = XMConvertFloatToHalf(1.0f);
        }
    }

    {
        std::lock_guard<std::mutex> lock(s_cacheMutex);
        HdrImageData& slot = preset == ModelEnvironmentPreset::BlueSky ? s_blueCache : s_sunsetCache;
        if (slot.empty()) slot = generated;
        out = slot;
    }
    return true;
}


} // namespace qiewer::preview
