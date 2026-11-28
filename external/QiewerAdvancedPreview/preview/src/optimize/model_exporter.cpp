#include <qiewer_preview/optimize/model_exporter.h>
#include <qiewer_preview/format_catalogue.h>

#include <Windows.h>
#include <objbase.h>
#include <wincodec.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <iomanip>
#include <sstream>
#include <string>
#include <unordered_map>
#include <vector>

namespace qiewer::preview::optimize {

namespace {

template <typename T>
void SafeRelease(T*& p) noexcept {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

bool EncodeRgba8ToPng(const TextureImageData& tex, bool includeAlpha, std::vector<std::uint8_t>& outPng) {
    outPng.clear();
    if (tex.empty() || tex.storage != TextureStorage::Rgba8) return false;
    const UINT w = static_cast<UINT>(tex.width);
    const UINT h = static_cast<UINT>(tex.height);
    if (tex.rgba8.size() < static_cast<std::size_t>(w) * static_cast<std::size_t>(h) * 4u) return false;

    const HRESULT coHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    const bool didInit = SUCCEEDED(coHr);

    IWICImagingFactory* factory = nullptr;
    IStream* stream = nullptr;
    IWICBitmapEncoder* encoder = nullptr;
    IWICBitmapFrameEncode* frame = nullptr;
    IPropertyBag2* props = nullptr;
    bool ok = false;

    HRESULT hr = CoCreateInstance(
        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    if (SUCCEEDED(hr)) hr = CreateStreamOnHGlobal(nullptr, TRUE, &stream);
    if (SUCCEEDED(hr)) hr = factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, &encoder);
    if (SUCCEEDED(hr)) hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
    if (SUCCEEDED(hr)) hr = encoder->CreateNewFrame(&frame, &props);
    if (SUCCEEDED(hr)) hr = frame->Initialize(props);
    if (SUCCEEDED(hr)) hr = frame->SetSize(w, h);

    if (SUCCEEDED(hr)) {
        WICPixelFormatGUID pf = includeAlpha ? GUID_WICPixelFormat32bppBGRA : GUID_WICPixelFormat24bppBGR;
        hr = frame->SetPixelFormat(&pf);
        if (SUCCEEDED(hr)) {
            if (IsEqualGUID(pf, GUID_WICPixelFormat32bppBGRA)) {
                const UINT stride = w * 4u;
                std::vector<std::uint8_t> bgra(static_cast<std::size_t>(stride) * h);
                for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
                    bgra[i * 4u + 0u] = tex.rgba8[i * 4u + 2u];
                    bgra[i * 4u + 1u] = tex.rgba8[i * 4u + 1u];
                    bgra[i * 4u + 2u] = tex.rgba8[i * 4u + 0u];
                    bgra[i * 4u + 3u] = tex.rgba8[i * 4u + 3u];
                }
                hr = frame->WritePixels(h, stride, static_cast<UINT>(bgra.size()), bgra.data());
            } else {
                const UINT stride = w * 3u;
                std::vector<std::uint8_t> bgr(static_cast<std::size_t>(stride) * h);
                for (std::size_t i = 0; i < static_cast<std::size_t>(w) * h; ++i) {
                    bgr[i * 3u + 0u] = tex.rgba8[i * 4u + 2u];
                    bgr[i * 3u + 1u] = tex.rgba8[i * 4u + 1u];
                    bgr[i * 3u + 2u] = tex.rgba8[i * 4u + 0u];
                }
                hr = frame->WritePixels(h, stride, static_cast<UINT>(bgr.size()), bgr.data());
            }
        }
    }

    if (SUCCEEDED(hr)) hr = frame->Commit();
    if (SUCCEEDED(hr)) hr = encoder->Commit();
    if (SUCCEEDED(hr)) {
        STATSTG stat{};
        HGLOBAL hMem = nullptr;
        if (SUCCEEDED(stream->Stat(&stat, STATFLAG_NONAME)) &&
            stat.cbSize.QuadPart > 0u &&
            SUCCEEDED(GetHGlobalFromStream(stream, &hMem)) && hMem) {
            const SIZE_T sz = static_cast<SIZE_T>(stat.cbSize.QuadPart);
            const void* ptr = GlobalLock(hMem);
            if (ptr && sz > 0u) {
                outPng.resize(sz);
                std::memcpy(outPng.data(), ptr, sz);
                ok = true;
            }
            if (ptr) GlobalUnlock(hMem);
        }
    }

    SafeRelease(props);
    SafeRelease(frame);
    SafeRelease(encoder);
    SafeRelease(stream);
    SafeRelease(factory);
    if (didInit) CoUninitialize();
    return ok;
}

bool WriteAllBytes(const std::wstring& path, const void* data, std::size_t size, std::wstring& error) {
    HANDLE h = CreateFileW(
        path.c_str(), GENERIC_WRITE, 0u, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        error = L"无法打开导出文件进行写入。";
        return false;
    }
    const auto* ptr = static_cast<const std::uint8_t*>(data);
    std::size_t remaining = size;
    while (remaining > 0u) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(remaining, 16u * 1024u * 1024u));
        DWORD written = 0u;
        if (!WriteFile(h, ptr, chunk, &written, nullptr) || written != chunk) {
            CloseHandle(h);
            error = L"写入导出文件失败。";
            return false;
        }
        ptr += written;
        remaining -= written;
    }
    FlushFileBuffers(h);
    CloseHandle(h);
    return true;
}

bool ExportGlb(
    const ModelData& model,
    const std::wstring& outputPath,
    std::wstring& error,
    const OptimizeCancelFn& cancelled) {
    if (model.empty()) {
        error = L"导出 GLB 失败：模型数据为空。";
        return false;
    }
    if (cancelled && cancelled()) {
        error = L"导出已取消。";
        return false;
    }

    std::vector<std::uint8_t> bin;
    struct BufView final {
        std::size_t byteOffset = 0u;
        std::size_t byteLength = 0u;
        int target = 0; // 34962 ARRAY_BUFFER, 34963 ELEMENT_ARRAY_BUFFER, 0 image
    };
    std::vector<BufView> views;

    auto appendAligned = [&](const void* src, std::size_t bytes, int target) -> std::uint32_t {
        while ((bin.size() & 3u) != 0u) bin.push_back(0u);
        const std::size_t off = bin.size();
        bin.resize(off + bytes);
        if (bytes > 0u) std::memcpy(bin.data() + off, src, bytes);
        const std::uint32_t idx = static_cast<std::uint32_t>(views.size());
        views.push_back({off, bytes, target});
        return idx;
    };

    const std::size_t vCount = model.vertices.size();
    const std::size_t iCount = model.indices.size();

    std::vector<float> posBuf(vCount * 3u);
    std::vector<float> normBuf(vCount * 3u);
    std::vector<float> uvBuf(vCount * 2u);
    std::vector<float> tanBuf(vCount * 4u);
    bool hasAnyUv = false;

    float minP[3] = {FLT_MAX, FLT_MAX, FLT_MAX};
    float maxP[3] = {-FLT_MAX, -FLT_MAX, -FLT_MAX};
    for (std::size_t i = 0; i < vCount; ++i) {
        const Vertex& v = model.vertices[i];
        // PreviewCore stores D3D11 Left-Handed coordinates (z flipped on import);
        // invert Z back to standard glTF 2.0 Right-Handed coordinates on export.
        const float px = v.position.x;
        const float py = v.position.y;
        const float pz = -v.position.z;
        posBuf[i * 3u + 0u] = px;
        posBuf[i * 3u + 1u] = py;
        posBuf[i * 3u + 2u] = pz;
        minP[0] = std::min(minP[0], px); maxP[0] = std::max(maxP[0], px);
        minP[1] = std::min(minP[1], py); maxP[1] = std::max(maxP[1], py);
        minP[2] = std::min(minP[2], pz); maxP[2] = std::max(maxP[2], pz);

        normBuf[i * 3u + 0u] = v.normal.x;
        normBuf[i * 3u + 1u] = v.normal.y;
        normBuf[i * 3u + 2u] = -v.normal.z;

        uvBuf[i * 2u + 0u] = v.uv0.x;
        uvBuf[i * 2u + 1u] = v.uv0.y;
        if (std::abs(v.uv0.x) > 1.0e-6f || std::abs(v.uv0.y) > 1.0e-6f) hasAnyUv = true;

        tanBuf[i * 4u + 0u] = v.tangent.x;
        tanBuf[i * 4u + 1u] = v.tangent.y;
        tanBuf[i * 4u + 2u] = -v.tangent.z;
        tanBuf[i * 4u + 3u] = -v.tangent.w;
    }

    // Reverse triangle winding to match LH -> RH mirror so front faces remain outward
    std::vector<std::uint32_t> rhIndices = model.indices;
    for (std::size_t ii = 0; ii + 2u < rhIndices.size(); ii += 3u) {
        std::swap(rhIndices[ii + 1u], rhIndices[ii + 2u]);
    }

    const std::uint32_t bvIdx = appendAligned(rhIndices.data(), iCount * sizeof(std::uint32_t), 34963);
    const std::uint32_t bvPos = appendAligned(posBuf.data(), posBuf.size() * sizeof(float), 34962);
    const std::uint32_t bvNorm = appendAligned(normBuf.data(), normBuf.size() * sizeof(float), 34962);
    std::uint32_t bvUv = UINT32_MAX;
    std::uint32_t bvTan = UINT32_MAX;
    if (hasAnyUv) {
        bvUv = appendAligned(uvBuf.data(), uvBuf.size() * sizeof(float), 34962);
        bvTan = appendAligned(tanBuf.data(), tanBuf.size() * sizeof(float), 34962);
    }

    // Encode textures into PNG bufferViews (deduplicated by TextureImageData pointer)
    struct ImageEntry final {
        std::uint32_t bufferView = 0u;
    };
    std::vector<ImageEntry> images;
    std::unordered_map<const TextureImageData*, std::uint32_t> texMap;

    auto addTexture = [&](const TextureImagePtr& tex, bool withAlpha) -> int {
        if (!tex || tex->empty() || tex->storage != TextureStorage::Rgba8) return -1;
        auto it = texMap.find(tex.get());
        if (it != texMap.end()) return static_cast<int>(it->second);
        if (cancelled && cancelled()) return -1;
        std::vector<std::uint8_t> pngBytes;
        if (!EncodeRgba8ToPng(*tex, withAlpha, pngBytes) || pngBytes.empty()) return -1;
        const std::uint32_t bv = appendAligned(pngBytes.data(), pngBytes.size(), 0);
        const std::uint32_t imgIdx = static_cast<std::uint32_t>(images.size());
        images.push_back({bv});
        texMap[tex.get()] = imgIdx;
        return static_cast<int>(imgIdx);
    };

    std::size_t matIdx = 0u;
    if (!model.submeshes.empty() && model.submeshes[0].materialIndex < model.materials.size()) {
        matIdx = model.submeshes[0].materialIndex;
    }
    const MaterialData mat = matIdx < model.materials.size() ? model.materials[matIdx] : MaterialData{};
    const bool keepAlpha = (mat.alphaMode != AlphaMode::Opaque);
    const int baseTexIdx = addTexture(mat.baseColorTexture, keepAlpha);
    const int mrTexIdx = addTexture(
        mat.roughnessTexture ? mat.roughnessTexture : mat.metallicTexture, false);
    const int normTexIdx = addTexture(mat.normalTexture, false);
    const int aoTexIdx = (mat.aoTexture && mat.aoTexture.get() ==
                          (mat.roughnessTexture ? mat.roughnessTexture.get() : nullptr))
        ? mrTexIdx
        : addTexture(mat.aoTexture, false);

    if (cancelled && cancelled()) {
        error = L"导出已取消。";
        return false;
    }

    while ((bin.size() & 3u) != 0u) bin.push_back(0u);

    // Construct glTF 2.0 JSON chunk
    std::ostringstream js;
    js << std::fixed << std::setprecision(6);
    js << "{\"asset\":{\"version\":\"2.0\",\"generator\":\"Qiewer Model Optimizer\"},";
    js << "\"scene\":0,\"scenes\":[{\"nodes\":[0]}],";
    js << "\"nodes\":[{\"mesh\":0,\"name\":\"OptimizedModel\"}],";

    // Primitive attributes
    js << "\"meshes\":[{\"name\":\"OptimizedMesh\",\"primitives\":[{\"attributes\":{";
    js << "\"POSITION\":1,\"NORMAL\":2";
    int nextAccessor = 3;
    int uvAcc = -1;
    int tanAcc = -1;
    if (hasAnyUv) {
        uvAcc = nextAccessor++;
        tanAcc = nextAccessor++;
        js << ",\"TEXCOORD_0\":" << uvAcc << ",\"TANGENT\":" << tanAcc;
    }
    js << "},\"indices\":0,\"material\":0}]}],";

    // Material
    js << "\"materials\":[{\"name\":\"OptimizedMaterial\",\"doubleSided\":"
       << (mat.doubleSided ? "true" : "false") << ",\"pbrMetallicRoughness\":{";
    js << "\"baseColorFactor\":[" << mat.baseColor.x << "," << mat.baseColor.y << ","
       << mat.baseColor.z << "," << mat.baseColor.w << "],";
    js << "\"metallicFactor\":" << mat.metallic << ",\"roughnessFactor\":" << mat.roughness;
    if (baseTexIdx >= 0) js << ",\"baseColorTexture\":{\"index\":" << baseTexIdx << "}";
    if (mrTexIdx >= 0) js << ",\"metallicRoughnessTexture\":{\"index\":" << mrTexIdx << "}";
    js << "}";
    if (normTexIdx >= 0) {
        js << ",\"normalTexture\":{\"index\":" << normTexIdx << ",\"scale\":" << mat.normalScale << "}";
    }
    if (aoTexIdx >= 0) {
        js << ",\"occlusionTexture\":{\"index\":" << aoTexIdx << ",\"strength\":" << mat.ao << "}";
    }
    if (mat.alphaMode == AlphaMode::Mask) {
        js << ",\"alphaMode\":\"MASK\",\"alphaCutoff\":" << mat.alphaCutoff;
    } else if (mat.alphaMode == AlphaMode::Blend) {
        js << ",\"alphaMode\":\"BLEND\"";
    }
    js << "}],";

    if (!images.empty()) {
        js << "\"samplers\":[{\"magFilter\":9729,\"minFilter\":9987,\"wrapS\":10497,\"wrapT\":10497}],";
        js << "\"textures\":[";
        for (std::size_t i = 0; i < images.size(); ++i) {
            if (i > 0u) js << ",";
            js << "{\"sampler\":0,\"source\":" << i << "}";
        }
        js << "],\"images\":[";
        for (std::size_t i = 0; i < images.size(); ++i) {
            if (i > 0u) js << ",";
            js << "{\"bufferView\":" << images[i].bufferView << ",\"mimeType\":\"image/png\"}";
        }
        js << "],";
    }

    // Accessors
    js << "\"accessors\":[";
    js << "{\"bufferView\":" << bvIdx << ",\"componentType\":5125,\"count\":" << iCount << ",\"type\":\"SCALAR\"},";
    js << "{\"bufferView\":" << bvPos << ",\"componentType\":5126,\"count\":" << vCount << ",\"type\":\"VEC3\","
       << "\"min\":[" << minP[0] << "," << minP[1] << "," << minP[2] << "],"
       << "\"max\":[" << maxP[0] << "," << maxP[1] << "," << maxP[2] << "]},";
    js << "{\"bufferView\":" << bvNorm << ",\"componentType\":5126,\"count\":" << vCount << ",\"type\":\"VEC3\"}";
    if (hasAnyUv) {
        js << ",{\"bufferView\":" << bvUv << ",\"componentType\":5126,\"count\":" << vCount << ",\"type\":\"VEC2\"}";
        js << ",{\"bufferView\":" << bvTan << ",\"componentType\":5126,\"count\":" << vCount << ",\"type\":\"VEC4\"}";
    }
    js << "],";

    // BufferViews
    js << "\"bufferViews\":[";
    for (std::size_t i = 0; i < views.size(); ++i) {
        if (i > 0u) js << ",";
        js << "{\"buffer\":0,\"byteOffset\":" << views[i].byteOffset
           << ",\"byteLength\":" << views[i].byteLength;
        if (views[i].target != 0) js << ",\"target\":" << views[i].target;
        js << "}";
    }
    js << "],\"buffers\":[{\"byteLength\":" << bin.size() << "}]}";

    std::string jsonStr = js.str();
    while ((jsonStr.size() & 3u) != 0u) jsonStr.push_back(' ');

    const std::uint32_t totalLength =
        12u + 8u + static_cast<std::uint32_t>(jsonStr.size()) + 8u + static_cast<std::uint32_t>(bin.size());

    std::vector<std::uint8_t> glb;
    glb.reserve(totalLength);
    auto pushU32 = [&](std::uint32_t v) {
        const std::uint8_t b[4] = {
            static_cast<std::uint8_t>(v & 0xFFu),
            static_cast<std::uint8_t>((v >> 8u) & 0xFFu),
            static_cast<std::uint8_t>((v >> 16u) & 0xFFu),
            static_cast<std::uint8_t>((v >> 24u) & 0xFFu),
        };
        glb.insert(glb.end(), b, b + 4);
    };

    pushU32(0x46546C67u); // "glTF"
    pushU32(2u);          // version 2
    pushU32(totalLength);
    pushU32(static_cast<std::uint32_t>(jsonStr.size()));
    pushU32(0x4E4F534Au); // "JSON"
    glb.insert(glb.end(), jsonStr.begin(), jsonStr.end());
    pushU32(static_cast<std::uint32_t>(bin.size()));
    pushU32(0x004E4942u); // "BIN\0"
    glb.insert(glb.end(), bin.begin(), bin.end());

    return WriteAllBytes(outputPath, glb.data(), glb.size(), error);
}

bool ExportBinaryStl(
    const ModelData& model,
    const std::wstring& outputPath,
    std::wstring& error,
    const OptimizeCancelFn& cancelled) {
    if (model.empty()) {
        error = L"导出 STL 失败：模型数据为空。";
        return false;
    }
    const std::uint32_t triCount = static_cast<std::uint32_t>(model.indices.size() / 3u);
    std::vector<std::uint8_t> out(84u + static_cast<std::size_t>(triCount) * 50u, 0u);
    const char headerText[] = "Exported by Qiewer 3D Model Optimizer";
    std::memcpy(out.data(), headerText, sizeof(headerText) - 1u);
    std::memcpy(out.data() + 80u, &triCount, sizeof(triCount));

    std::size_t off = 84u;
    for (std::uint32_t t = 0u; t < triCount; ++t) {
        if ((t & 4095u) == 0u && cancelled && cancelled()) {
            error = L"导出已取消。";
            return false;
        }
        const auto& a = model.vertices[model.indices[t * 3u + 0u]].position;
        const auto& b = model.vertices[model.indices[t * 3u + 1u]].position;
        const auto& c = model.vertices[model.indices[t * 3u + 2u]].position;
        const float e1x = b.x - a.x, e1y = b.y - a.y, e1z = b.z - a.z;
        const float e2x = c.x - a.x, e2y = c.y - a.y, e2z = c.z - a.z;
        float nx = e1y * e2z - e1z * e2y;
        float ny = e1z * e2x - e1x * e2z;
        float nz = e1x * e2y - e1y * e2x;
        const float len = std::sqrt(nx * nx + ny * ny + nz * nz);
        if (len > 1.0e-12f) { nx /= len; ny /= len; nz /= len; }
        const float record[12] = {nx, ny, nz, a.x, a.y, a.z, b.x, b.y, b.z, c.x, c.y, c.z};
        std::memcpy(out.data() + off, record, sizeof(record));
        off += 50u;
    }
    return WriteAllBytes(outputPath, out.data(), out.size(), error);
}

bool ExportObj(
    const ModelData& model,
    const std::vector<std::array<std::uint32_t, 4>>* quadFaces,
    const std::vector<std::array<std::uint32_t, 3>>* triFaces,
    const std::wstring& outputPath,
    std::wstring& error,
    const OptimizeCancelFn& cancelled) {
    if (model.empty()) {
        error = L"导出 OBJ 失败：模型数据为空。";
        return false;
    }

    bool hasUv = false;
    for (const auto& v : model.vertices) {
        if (std::abs(v.uv0.x) > 1.0e-6f || std::abs(v.uv0.y) > 1.0e-6f) {
            hasUv = true;
            break;
        }
    }

    std::string buf;
    buf.reserve(model.vertices.size() * 72u + model.indices.size() * 16u);
    buf += "# Exported by Qiewer 3D Model Optimizer\n";

    char line[160];
    for (std::size_t i = 0; i < model.vertices.size(); ++i) {
        const auto& p = model.vertices[i].position;
        // PreviewCore stores D3D11 Left-Handed coordinates (z flipped on import via ufbx);
        // invert Z back to standard Wavefront OBJ Right-Handed coordinates on export.
        std::snprintf(line, sizeof(line), "v %.6f %.6f %.6f\n", p.x, p.y, -p.z);
        buf += line;
    }
    if (hasUv) {
        for (std::size_t i = 0; i < model.vertices.size(); ++i) {
            const auto& uv = model.vertices[i].uv0;
            // OBJ uses bottom-left UV origin; flip V back from glTF/DX top-left origin
            std::snprintf(line, sizeof(line), "vt %.6f %.6f\n", uv.x, 1.0f - uv.y);
            buf += line;
        }
    }
    for (std::size_t i = 0; i < model.vertices.size(); ++i) {
        const auto& n = model.vertices[i].normal;
        std::snprintf(line, sizeof(line), "vn %.6f %.6f %.6f\n", n.x, n.y, -n.z);
        buf += line;
    }

    if (cancelled && cancelled()) {
        error = L"导出已取消。";
        return false;
    }

    auto emitIdx = [&](std::uint32_t idx) {
        const unsigned k = idx + 1u;
        if (hasUv) {
            std::snprintf(line, sizeof(line), " %u/%u/%u", k, k, k);
        } else {
            std::snprintf(line, sizeof(line), " %u//%u", k, k);
        }
        buf += line;
    };

    // Reverse face winding to match LH -> RH mirror so front faces remain outward
    const bool useNativePolys = quadFaces && !quadFaces->empty();
    if (useNativePolys) {
        for (const auto& q : *quadFaces) {
            buf += "f";
            emitIdx(q[0]); emitIdx(q[3]); emitIdx(q[2]); emitIdx(q[1]);
            buf += "\n";
        }
        if (triFaces) {
            for (const auto& t : *triFaces) {
                buf += "f";
                emitIdx(t[0]); emitIdx(t[2]); emitIdx(t[1]);
                buf += "\n";
            }
        }
    } else {
        for (std::size_t i = 0; i + 2u < model.indices.size(); i += 3u) {
            buf += "f";
            emitIdx(model.indices[i + 0u]);
            emitIdx(model.indices[i + 2u]);
            emitIdx(model.indices[i + 1u]);
            buf += "\n";
        }
    }

    return WriteAllBytes(outputPath, buf.data(), buf.size(), error);
}

} // namespace

ModelExportFormat ResolveDefaultExportFormat(
    const std::wstring& sourcePath,
    const ModelTextureSummary& summary) noexcept {
    const std::wstring_view ext = detail::ExtensionView(sourcePath);
    if (detail::EqualsExtension(ext, L".stl")) {
        return ModelExportFormat::Stl;
    }
    if (detail::EqualsExtension(ext, L".obj") && summary.hasAnyTexture == 0u) {
        return ModelExportFormat::Obj;
    }
    // .glb -> .glb; textured .obj / .gltf / proprietary .fbx -> self-contained .glb
    return ModelExportFormat::Glb;
}

const wchar_t* ExportFormatExtension(ModelExportFormat format) noexcept {
    switch (format) {
    case ModelExportFormat::Stl: return L".stl";
    case ModelExportFormat::Obj: return L".obj";
    case ModelExportFormat::Glb:
    case ModelExportFormat::Auto:
    default:
        return L".glb";
    }
}

bool ExportModelToFile(
    const ModelData& model,
    const std::vector<std::array<std::uint32_t, 4>>* quadFaces,
    const std::vector<std::array<std::uint32_t, 3>>* triFaces,
    const std::wstring& outputPath,
    ModelExportFormat format,
    std::wstring& error,
    const OptimizeCancelFn& cancelled) {
    if (outputPath.empty()) {
        error = L"导出路径为空。";
        return false;
    }
    if (format == ModelExportFormat::Auto) {
        format = ResolveDefaultExportFormat(model.sourcePath, AnalyzeModelTextures(model));
    }
    switch (format) {
    case ModelExportFormat::Stl:
        return ExportBinaryStl(model, outputPath, error, cancelled);
    case ModelExportFormat::Obj:
        return ExportObj(model, quadFaces, triFaces, outputPath, error, cancelled);
    case ModelExportFormat::Glb:
    default:
        return ExportGlb(model, outputPath, error, cancelled);
    }
}

} // namespace qiewer::preview::optimize
