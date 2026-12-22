#include "psd_viewport_compositor.h"

#include "icc_color.h"

#include <d2d1effectauthor.h>
#include <d2d1effecthelpers.h>
#include <d2d1effects.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>
#include <wrl/client.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <cfloat>
#include <cmath>
#include <iomanip>
#include <sstream>
#include <unordered_map>
#include <unordered_set>

namespace qiewer::psdedit {
namespace {

using Microsoft::WRL::ComPtr;
constexpr size_t kSourceByteBudget = 512u * 1024u * 1024u;
constexpr size_t kMaximumGroupDepth = 64;

std::optional<ViewportBlend> ParseBlend(const std::string& mode) {
    if (mode == "norm" || mode == "pass") return ViewportBlend::Normal;
    if (mode == "mul ") return ViewportBlend::Multiply;
    if (mode == "scrn") return ViewportBlend::Screen;
    if (mode == "over") return ViewportBlend::Overlay;
    return std::nullopt;
}

bool WithinSourceBudget(psdtext::LayerBounds bounds, size_t available) {
    const uint64_t width = static_cast<int64_t>(bounds.right) - bounds.left;
    const uint64_t height = static_cast<int64_t>(bounds.bottom) - bounds.top;
    return bounds.valid() && width <= 16384 && height <= 16384 &&
        width * height <= available / 4u;
}

constexpr GUID kViewportEffect{
    0x1c6b1e3b, 0x8c9f, 0x4407, {0x8d, 0xf8, 0xf7, 0xe4, 0x85, 0x50, 0xad, 0x0c}};
constexpr GUID kViewportPixelShader{
    0x68280cf9, 0xa8fc, 0x463d, {0x9b, 0x51, 0x84, 0x00, 0xd3, 0x59, 0xec, 0xba}};

// Direct2D supplies one coordinate for each corresponding texture input.
// Pixels enter and leave premultiplied. Blend functions operate on straight
// document-space channels and the result is converted for display afterwards.
constexpr char kShader[] = R"hlsl(
Texture2D<float4> backdrop : register(t0);
Texture2D<float4> foreground : register(t1);
Texture2D<float4> mask : register(t2);
SamplerState backdropSampler : register(s0);
SamplerState foregroundSampler : register(s1);
SamplerState maskSampler : register(s2);
cbuffer Properties : register(b0) {
    float mode;
    float operation;
    float opacity;
    float maskMode;
};

float3 Blend(float3 base, float3 source, float mode) {
    if (mode == 1) return base * source;
    if (mode == 2) return base + source - base * source;
    if (mode == 3) return lerp(2 * base * source,
        1 - 2 * (1 - base) * (1 - source), step(0.5, base));
    return source;
}

float3 ToPhotoshopTextGamma(float3 srgb) {
    srgb = saturate(srgb);
    float3 linearRgb = lerp(srgb / 12.92, pow((srgb + 0.055) / 1.055, 2.4), step(0.04045, srgb));
    return pow(linearRgb, 1.0 / 1.45);
}

float3 FromPhotoshopTextGamma(float3 value) {
    float3 linearRgb = pow(saturate(value), 1.45);
    return lerp(linearRgb * 12.92, 1.055 * pow(linearRgb, 1.0 / 2.4) - 0.055, step(0.0031308, linearRgb));
}

float4 Composite(float4 position : SV_POSITION, float4 scene : SCENE_POSITION,
    float4 uv0 : TEXCOORD0, float4 uv1 : TEXCOORD1, float4 uv2 : TEXCOORD2) : SV_TARGET {
    float4 dst = backdrop.Sample(backdropSampler, uv0.xy);
    float4 src = foreground.Sample(foregroundSampler, uv1.xy);
    float4 maskSample = mask.Sample(maskSampler, uv2.xy);
    float coverage = maskMode < 0 ? 1 : saturate(maskSample.r + (1 - maskSample.a) * maskMode);
    float3 base = dst.rgb / max(dst.a, 0.000001);
    float3 source = src.rgb / max(src.a, 0.000001);
    float amount = opacity * coverage;
    float effectiveAlpha = src.a * amount;
    bool textGamma = mode >= 4 && operation == 0 && effectiveAlpha > 0 && dst.a > 0 && effectiveAlpha < 1;
    float blendMode = mode >= 4 ? mode - 4 : mode;
    if (textGamma) {
        base = ToPhotoshopTextGamma(base);
        source = ToPhotoshopTextGamma(source);
    }
    float3 mixed = Blend(base, source, blendMode);
    if (operation == 3) return lerp(dst, src, amount);
    if (operation == 2) return float4(lerp(dst.rgb, mixed * dst.a, amount), dst.a);
    src *= amount;
    if (operation == 1) return float4(lerp(dst.rgb, mixed * dst.a, src.a), dst.a);
    float alpha = src.a + dst.a * (1 - src.a);
    if (textGamma) {
        float3 textPremultiplied = (1 - src.a) * dst.a * base + (1 - dst.a) * src.a * source +
            src.a * dst.a * mixed;
        return float4(FromPhotoshopTextGamma(textPremultiplied / max(alpha, 0.000001)) * alpha, alpha);
    }
    return float4((1 - src.a) * dst.rgb + (1 - dst.a) * src.rgb + src.a * dst.a * mixed, alpha);
}
)hlsl";

HRESULT GetShader(ID3DBlob** bytecode) {
    struct CompiledShader {
        ComPtr<ID3DBlob> code;
        HRESULT status = D3DCompile(kShader, sizeof(kShader) - 1, nullptr,
            nullptr, nullptr, "Composite", "ps_4_0", D3DCOMPILE_OPTIMIZATION_LEVEL3, 0,
            code.GetAddressOf(), nullptr);
    };
    static const CompiledShader compiled;
    return FAILED(compiled.status) ? compiled.status : compiled.code.CopyTo(bytecode);
}

class BlendEffect final : public ID2D1EffectImpl, public ID2D1DrawTransform {
public:
    static HRESULT CALLBACK Create(IUnknown** result) {
        auto effect = new (std::nothrow) BlendEffect;
        *result = static_cast<ID2D1EffectImpl*>(effect);
        return effect ? S_OK : E_OUTOFMEMORY;
    }
    IFACEMETHODIMP QueryInterface(REFIID iid, void** result) override {
        *result = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(ID2D1EffectImpl))
            *result = static_cast<ID2D1EffectImpl*>(this);
        else if (iid == __uuidof(ID2D1DrawTransform) || iid == __uuidof(ID2D1Transform) ||
                 iid == __uuidof(ID2D1TransformNode))
            *result = static_cast<ID2D1DrawTransform*>(this);
        if (!*result) return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    IFACEMETHODIMP_(ULONG) AddRef() override { return ++references_; }
    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG remaining = --references_;
        if (!remaining) delete this;
        return remaining;
    }
    IFACEMETHODIMP Initialize(ID2D1EffectContext* context, ID2D1TransformGraph* graph) override {
        ComPtr<ID3DBlob> bytecode;
        HRESULT hr = GetShader(bytecode.GetAddressOf());
        if (SUCCEEDED(hr)) hr = context->LoadPixelShader(kViewportPixelShader,
            static_cast<BYTE*>(bytecode->GetBufferPointer()), static_cast<UINT32>(bytecode->GetBufferSize()));
        return FAILED(hr) ? hr : graph->SetSingleTransformNode(this);
    }
    IFACEMETHODIMP PrepareForRender(D2D1_CHANGE_TYPE) override {
        return draw_->SetPixelShaderConstantBuffer(
            reinterpret_cast<const BYTE*>(&properties_), sizeof(properties_));
    }
    IFACEMETHODIMP SetGraph(ID2D1TransformGraph*) override { return E_NOTIMPL; }
    IFACEMETHODIMP_(UINT32) GetInputCount() const override { return 3; }
    IFACEMETHODIMP SetDrawInfo(ID2D1DrawInfo* draw) override {
        draw_ = draw;
        return draw_->SetPixelShader(kViewportPixelShader);
    }
    IFACEMETHODIMP MapOutputRectToInputRects(const D2D1_RECT_L* output, D2D1_RECT_L* inputs,
        UINT32 count) const override {
        if (count != GetInputCount()) return E_INVALIDARG;
        std::fill_n(inputs, count, *output);
        return S_OK;
    }
    IFACEMETHODIMP MapInputRectsToOutputRect(const D2D1_RECT_L* input, const D2D1_RECT_L*,
        UINT32 count, D2D1_RECT_L* output, D2D1_RECT_L* opaque) override {
        if (count != GetInputCount()) return E_INVALIDARG;
        *output = {std::min(input[0].left, input[1].left), std::min(input[0].top, input[1].top),
            std::max(input[0].right, input[1].right), std::max(input[0].bottom, input[1].bottom)};
        *opaque = {};
        return S_OK;
    }
    IFACEMETHODIMP MapInvalidRect(UINT32, D2D1_RECT_L invalid, D2D1_RECT_L* output) const override {
        *output = invalid;
        return S_OK;
    }
    HRESULT SetProperties(D2D1_VECTOR_4F value) {
        properties_ = value;
        return S_OK;
    }
    D2D1_VECTOR_4F GetProperties() const { return properties_; }
private:
    std::atomic<ULONG> references_{1};
    ComPtr<ID2D1DrawInfo> draw_;
    D2D1_VECTOR_4F properties_{};
};

HRESULT RegisterBlendEffect(ID2D1Factory1* factory) {
    ComPtr<ID2D1Properties> properties;
    if (SUCCEEDED(factory->GetEffectProperties(kViewportEffect, properties.GetAddressOf())))
        return S_OK;
    constexpr wchar_t xml[] = LR"xml(<?xml version='1.0'?>
<Effect>
  <Property name='DisplayName' type='string' value='PSD layer blend'/>
  <Property name='Author' type='string' value='Qiewer'/>
  <Property name='Category' type='string' value='Composite'/>
  <Property name='Description' type='string' value='Premultiplied PSD layer blend'/>
  <Inputs><Input name='Backdrop'/><Input name='Foreground'/><Input name='Mask'/></Inputs>
  <Property name='Parameters' type='vector4'>
    <Property name='DisplayName' type='string' value='Blend parameters'/>
    <Property name='Default' type='vector4' value='(0, 0, 1, -1)'/>
  </Property>
</Effect>)xml";
    const D2D1_PROPERTY_BINDING binding =
        D2D1_VALUE_TYPE_BINDING(L"Parameters", &BlendEffect::SetProperties, &BlendEffect::GetProperties);
    return factory->RegisterEffectFromString(kViewportEffect, xml, &binding, 1, &BlendEffect::Create);
}

    const auto rotatedBounds = [](const ViewportRect& rect, float degrees) -> ViewportRect {
        if (std::fabs(degrees) <= 1e-4f) return rect;
        const float cx = (rect.left + rect.right) * 0.5f;
        const float cy = (rect.top + rect.bottom) * 0.5f;
        const float rad = degrees * 3.14159265358979323846f / 180.0f;
        const float c = std::cos(rad), s = std::sin(rad);
        ViewportRect out{FLT_MAX, FLT_MAX, -FLT_MAX, -FLT_MAX};
        for (float px : {rect.left, rect.right}) {
            for (float py : {rect.top, rect.bottom}) {
                const float rx = cx + (px - cx) * c - (py - cy) * s;
                const float ry = cy + (px - cx) * s + (py - cy) * c;
                out.left = std::min(out.left, rx);
                out.right = std::max(out.right, rx);
                out.top = std::min(out.top, ry);
                out.bottom = std::max(out.bottom, ry);
            }
        }
        return out;
    };
    std::optional<psdtext::AlphaMaskRaster> RasterizeVectorMask(
        const psdtext::VectorMaskInfo& vm, uint32_t docW, uint32_t docH,
        const std::optional<psdtext::LayerRasterRequest>& sampling, size_t maxPixels) {
        if (!vm.valid || vm.disabled || !docW || !docH) return std::nullopt;
        if (vm.feather && *vm.feather != 0.0) return std::nullopt;
        const uint8_t density = vm.density.value_or(255u);
        const auto applyFlags = [&](uint8_t coverage) -> uint8_t {
            uint8_t v = vm.inverted ? static_cast<uint8_t>(255u - coverage) : coverage;
            if (density < 255u)
                v = static_cast<uint8_t>(255u - ((255u - v) * static_cast<unsigned>(density) + 127u) / 255u);
            return v;
        };
        const uint8_t bgCoverage = vm.initial_fill ? 255u : 0u;
        const uint8_t outsideValue = applyFlags(bgCoverage);

        struct Pt { double x, y; };
        std::vector<std::vector<Pt>> contours;
        double minX = docW, minY = docH, maxX = 0.0, maxY = 0.0;
        const auto evalCubic = [](double p0, double p1, double p2, double p3, double t) {
            const double u = 1.0 - t;
            return u * u * u * p0 + 3.0 * u * u * t * p1 + 3.0 * u * t * t * p2 + t * t * t * p3;
        };
        for (const auto& path : vm.paths) {
            if (path.knots.size() < 2) continue;
            std::vector<Pt> poly;
            const size_t n = path.knots.size();
            const size_t segs = path.closed ? n : (n - 1);
            for (size_t i = 0; i < segs; ++i) {
                const auto& a = path.knots[i];
                const auto& b = path.knots[(i + 1) % n];
                // PSD vmsk knot coordinates: [0]=prevY,[1]=prevX,[2]=anchorY,[3]=anchorX,[4]=nextY,[5]=nextX
                const double ax = a.coordinates[3] * docW, ay = a.coordinates[2] * docH;
                const double c1x = a.coordinates[5] * docW, c1y = a.coordinates[4] * docH;
                const double c2x = b.coordinates[1] * docW, c2y = b.coordinates[0] * docH;
                const double bx = b.coordinates[3] * docW, by = b.coordinates[2] * docH;
                const bool straight = (std::fabs(c1x - ax) < 1e-4 && std::fabs(c1y - ay) < 1e-4 &&
                                       std::fabs(c2x - bx) < 1e-4 && std::fabs(c2y - by) < 1e-4);
                const int steps = straight ? 1 : 12;
                for (int s = 0; s < steps; ++s) {
                    const double t = static_cast<double>(s) / steps;
                    const double px = evalCubic(ax, c1x, c2x, bx, t);
                    const double py = evalCubic(ay, c1y, c2y, by, t);
                    poly.push_back({px, py});
                    minX = std::min(minX, px); maxX = std::max(maxX, px);
                    minY = std::min(minY, py); maxY = std::max(maxY, py);
                }
            }
            if (!poly.empty()) {
                if (!path.closed) {
                    const auto& last = path.knots.back();
                    const double px = last.coordinates[3] * docW, py = last.coordinates[2] * docH;
                    poly.push_back({px, py});
                    minX = std::min(minX, px); maxX = std::max(maxX, px);
                    minY = std::min(minY, py); maxY = std::max(maxY, py);
                }
                if (poly.size() >= 3) contours.push_back(std::move(poly));
            }
        }
        psdtext::AlphaMaskRaster out;
        out.default_value = outsideValue;
        if (contours.empty() || maxX <= minX || maxY <= minY) return out;
        int32_t left = static_cast<int32_t>(std::floor(minX)) - 1;
        int32_t top = static_cast<int32_t>(std::floor(minY)) - 1;
        int32_t right = static_cast<int32_t>(std::ceil(maxX)) + 1;
        int32_t bottom = static_cast<int32_t>(std::ceil(maxY)) + 1;
        left = std::clamp<int32_t>(left, 0, static_cast<int32_t>(docW));
        top = std::clamp<int32_t>(top, 0, static_cast<int32_t>(docH));
        right = std::clamp<int32_t>(right, 0, static_cast<int32_t>(docW));
        bottom = std::clamp<int32_t>(bottom, 0, static_cast<int32_t>(docH));
        if (sampling && sampling->area.valid()) {
            left = std::max(left, sampling->area.left);
            top = std::max(top, sampling->area.top);
            right = std::min(right, sampling->area.right);
            bottom = std::min(bottom, sampling->area.bottom);
        }
        if (right <= left || bottom <= top) return out;
        const uint32_t step = (sampling && sampling->step > 1) ? sampling->step : 1u;
        const uint32_t w = 1u + static_cast<uint32_t>(right - left - 1) / step;
        const uint32_t h = 1u + static_cast<uint32_t>(bottom - top - 1) / step;
        if (w > 16384u || h > 16384u || static_cast<size_t>(w) * h > maxPixels) return std::nullopt;
        out.left = left; out.top = top; out.right = right; out.bottom = bottom;
        out.sample_width = w; out.sample_height = h;
        out.alpha.assign(static_cast<size_t>(w) * h, outsideValue);
        const uint8_t insideCoverage = static_cast<uint8_t>(255u - bgCoverage);
        constexpr int kSub = 4;
        std::vector<double> xs;
        for (uint32_t row = 0; row < h; ++row) {
            const double py0 = top + static_cast<double>(row) * step;
            for (int sy = 0; sy < kSub; ++sy) {
                const double y = py0 + (sy + 0.5) * step / kSub;
                xs.clear();
                for (const auto& poly : contours) {
                    const size_t m = poly.size();
                    for (size_t i = 0, j = m - 1; i < m; j = i++) {
                        const double y0 = poly[j].y, y1 = poly[i].y;
                        if ((y0 > y) != (y1 > y)) {
                            xs.push_back(poly[j].x + (y - y0) * (poly[i].x - poly[j].x) / (y1 - y0));
                        }
                    }
                }
                std::sort(xs.begin(), xs.end());
                for (size_t k = 0; k + 1 < xs.size(); k += 2) {
                    const double xStart = std::max(static_cast<double>(left), xs[k]);
                    const double xEnd = std::min(static_cast<double>(right), xs[k + 1]);
                    if (xEnd <= xStart) continue;
                    const uint32_t c0 = static_cast<uint32_t>(std::max(0.0, std::floor((xStart - left) / step)));
                    const uint32_t c1 = std::min(w, static_cast<uint32_t>(std::ceil((xEnd - left) / step)));
                    for (uint32_t col = c0; col < c1; ++col) {
                        const double px0 = left + static_cast<double>(col) * step;
                        int hits = 0;
                        for (int sx = 0; sx < kSub; ++sx) {
                            const double x = px0 + (sx + 0.5) * step / kSub;
                            if (x >= xStart && x < xEnd) ++hits;
                        }
                        if (hits == 0) continue;
                        const size_t idx = static_cast<size_t>(row) * w + col;
                        const int cur = out.alpha[idx];
                        const int delta = (static_cast<int>(applyFlags(insideCoverage)) - static_cast<int>(outsideValue)) * hits / (kSub * kSub);
                        out.alpha[idx] = static_cast<uint8_t>(std::clamp(cur + delta, 0, 255));
                    }
                }
            }
        }
        return out;
    }

} // namespace

ViewportPixels PremultiplyViewportPixels(psdtext::ImageRaster raster) {
    for (size_t i = 0; i + 3 < raster.rgba.size(); i += 4) {
        auto* pixel = raster.rgba.data() + i;
        const unsigned alpha = pixel[3];
        std::swap(pixel[0], pixel[2]);
        for (size_t channel = 0; channel < 3; ++channel)
            pixel[channel] = static_cast<uint8_t>((pixel[channel] * alpha + 127u) / 255u);
    }
    return {raster.width, raster.height, std::move(raster.rgba), {}};
}

psdtext::LayerRasterRequest SelectLayerRasterRequest(uint32_t width, uint32_t height,
    D2D1_RECT_F document, D2D1_RECT_F viewport) {
    if (!width || !height || width > INT32_MAX || height > INT32_MAX ||
        !(document.right > document.left && document.bottom > document.top)) return {};
    const double scaleX = (document.right - document.left) / static_cast<double>(width);
    const double scaleY = (document.bottom - document.top) / static_cast<double>(height);
    const auto sampling = std::clamp(1.0 / std::max(scaleX, scaleY), 1.0, 256.0);
    const uint32_t step = std::bit_floor(static_cast<uint32_t>(sampling));
    // Reuse the request inside a document-aligned padded region. At 1:1 and
    // above it includes native pixels plus a filter margin at the view edges.
    constexpr double alignment = 256;
    const double margin = 4.0 * step;
    const auto lower = [&](double edge, double origin, double scale, uint32_t limit) {
        const double offset = (edge - origin) / scale - margin;
        return static_cast<int32_t>(std::clamp(std::floor(offset / alignment) * alignment,
            0.0, static_cast<double>(limit)));
    };
    const auto upper = [&](double edge, double origin, double scale, uint32_t limit) {
        const double offset = (edge - origin) / scale + margin;
        return static_cast<int32_t>(std::clamp(std::ceil(offset / alignment) * alignment,
            0.0, static_cast<double>(limit)));
    };
    return {{lower(viewport.top, document.top, scaleY, height),
        lower(viewport.left, document.left, scaleX, width),
        upper(viewport.bottom, document.top, scaleY, height),
        upper(viewport.right, document.left, scaleX, width)}, step};
}

std::shared_ptr<const ViewportScene> TransformViewportLayers(
    const std::shared_ptr<const ViewportScene>& scene,
    std::span<const ViewportLayerUpdate> updates) {
    if (!scene || updates.empty()) return scene;
    const auto valid = [](const ViewportRect& r) {
        return std::isfinite(r.left) && std::isfinite(r.top) && std::isfinite(r.right) &&
            std::isfinite(r.bottom) && r.right > r.left && r.bottom > r.top;
    };
    std::unordered_map<size_t, const ViewportLayerUpdate*> map;
    map.reserve(updates.size());
    for (const auto& u : updates) {
        if (u.dx < INT32_MIN || u.dx > INT32_MAX || u.dy < INT32_MIN || u.dy > INT32_MAX) return {};
        if (u.placement && (!valid(u.placement->destination) ||
                            (u.placement->clip && !valid(*u.placement->clip)) ||
                            !std::isfinite(u.placement->rotationDegrees))) return {};
        if (u.maskBounds && !valid(*u.maskBounds)) return {};
        if (u.vectorMaskBounds && !valid(*u.vectorMaskBounds)) return {};
        map[u.recordIndex] = &u;
    }
    auto updated = std::make_shared<ViewportScene>(*scene);
    size_t applied = 0;
    const auto visit = [&](auto&& self, std::vector<ViewportLayer>& layers) -> bool {
        for (auto& layer : layers) {
            const auto found = map.find(layer.recordIndex);
            if (found != map.end()) {
                const auto& u = *found->second;
                if (layer.kind == ViewportLayer::Kind::Curves) {
                    if (u.maskBounds) {
                        layer.maskBounds = u.maskBounds;
                    } else if (layer.mask && (u.dx || u.dy) && (layer.maskLinked || u.moveUnlinkedMask)) {
                        ViewportRect r = layer.maskBounds.value_or(ViewportRect{
                            static_cast<float>(layer.mask->left), static_cast<float>(layer.mask->top),
                            static_cast<float>(layer.mask->right), static_cast<float>(layer.mask->bottom)});
                        r.left += static_cast<float>(u.dx); r.right += static_cast<float>(u.dx);
                        r.top += static_cast<float>(u.dy); r.bottom += static_cast<float>(u.dy);
                        layer.maskBounds = r;
                    }
                    if (u.vectorMaskBounds) {
                        layer.vectorMaskBounds = u.vectorMaskBounds;
                    } else if (layer.vectorMask && (u.dx || u.dy) && (layer.vectorMaskLinked || u.moveUnlinkedMask)) {
                        ViewportRect r = layer.vectorMaskBounds.value_or(ViewportRect{
                            static_cast<float>(layer.vectorMask->left), static_cast<float>(layer.vectorMask->top),
                            static_cast<float>(layer.vectorMask->right), static_cast<float>(layer.vectorMask->bottom)});
                        r.left += static_cast<float>(u.dx); r.right += static_cast<float>(u.dx);
                        r.top += static_cast<float>(u.dy); r.bottom += static_cast<float>(u.dy);
                        layer.vectorMaskBounds = r;
                    }
                    ++applied;
                } else if (layer.kind == ViewportLayer::Kind::Pixels && layer.pixels && layer.bounds.valid()) {
                    if (u.placement) {
                        layer.placement = u.placement;
                    } else if (u.dx || u.dy) {
                        const int64_t left = layer.bounds.left + u.dx, top = layer.bounds.top + u.dy;
                        const int64_t right = layer.bounds.right + u.dx, bottom = layer.bounds.bottom + u.dy;
                        if (left < INT32_MIN || top < INT32_MIN || right > INT32_MAX || bottom > INT32_MAX)
                            return false;
                        layer.bounds = {static_cast<int32_t>(top), static_cast<int32_t>(left),
                            static_cast<int32_t>(bottom), static_cast<int32_t>(right)};
                        if (layer.placement) {
                            const auto move = [&u](ViewportRect& rect) {
                                rect.left += static_cast<float>(u.dx); rect.right += static_cast<float>(u.dx);
                                rect.top += static_cast<float>(u.dy); rect.bottom += static_cast<float>(u.dy);
                            };
                            move(layer.placement->destination);
                            if (layer.placement->clip) move(*layer.placement->clip);
                        }
                    }
                    if (u.maskBounds) {
                        layer.maskBounds = u.maskBounds;
                    } else if (layer.mask && layer.maskLinked && (u.dx || u.dy)) {
                        ViewportRect r = layer.maskBounds.value_or(ViewportRect{
                            static_cast<float>(layer.mask->left), static_cast<float>(layer.mask->top),
                            static_cast<float>(layer.mask->right), static_cast<float>(layer.mask->bottom)});
                        r.left += static_cast<float>(u.dx); r.right += static_cast<float>(u.dx);
                        r.top += static_cast<float>(u.dy); r.bottom += static_cast<float>(u.dy);
                        layer.maskBounds = r;
                    }
                    if (u.vectorMaskBounds) {
                        layer.vectorMaskBounds = u.vectorMaskBounds;
                    } else if (layer.vectorMask && layer.vectorMaskLinked && (u.dx || u.dy)) {
                        ViewportRect r = layer.vectorMaskBounds.value_or(ViewportRect{
                            static_cast<float>(layer.vectorMask->left), static_cast<float>(layer.vectorMask->top),
                            static_cast<float>(layer.vectorMask->right), static_cast<float>(layer.vectorMask->bottom)});
                        r.left += static_cast<float>(u.dx); r.right += static_cast<float>(u.dx);
                        r.top += static_cast<float>(u.dy); r.bottom += static_cast<float>(u.dy);
                        layer.vectorMaskBounds = r;
                    }
                    ++applied;
                } else {
                    return false;
                }
            }
            if (!self(self, layer.children)) return false;
        }
        return true;
    };
    return (visit(visit, updated->layers) && applied == map.size()) ? updated : nullptr;
}

std::shared_ptr<const ViewportScene> TranslateViewportLayer(
    const std::shared_ptr<const ViewportScene>& scene, size_t recordIndex, int64_t x, int64_t y) {
    if (!scene || scene->sampling) return {};
    const ViewportLayerUpdate update{recordIndex, x, y, std::nullopt, std::nullopt, std::nullopt, true};
    return TransformViewportLayers(scene, std::span<const ViewportLayerUpdate>(&update, 1));
}

std::shared_ptr<const ViewportScene> PlaceViewportLayer(
    const std::shared_ptr<const ViewportScene>& scene, size_t recordIndex, const ViewportPlacement& placement) {
    if (!scene || scene->sampling) return {};
    const ViewportLayerUpdate update{recordIndex, 0, 0, placement, std::nullopt, std::nullopt, false};
    return TransformViewportLayers(scene, std::span<const ViewportLayerUpdate>(&update, 1));
}

std::optional<size_t> HitTestViewportScene(
    const ViewportScene& scene,
    double docX,
    double docY,
    const ViewportHitTestOptions& options) {
    if (options.outHitTextBoxGap) *options.outHitTextBoxGap = false;
    if (!scene.width || !scene.height) return std::nullopt;
    const auto isSkipped = [&](size_t recordIndex) -> bool {
        return std::ranges::find(options.skipRecordIndices, recordIndex) != options.skipRecordIndices.end();
    };
    const auto maskRect = [](const psdtext::AlphaMaskRaster& mask) {
        return ViewportRect{static_cast<float>(mask.left), static_cast<float>(mask.top),
            static_cast<float>(mask.right), static_cast<float>(mask.bottom)};
    };
    const auto sampleMask = [&](const psdtext::AlphaMaskRaster* mask,
                                const std::optional<ViewportRect>& overrideRect,
                                double x, double y) -> uint8_t {
        if (!mask) return 255;
        const ViewportRect rect = overrideRect ? *overrideRect : maskRect(*mask);
        if (!(rect.right > rect.left && rect.bottom > rect.top)) return mask->default_value;
        if (x < rect.left || x >= rect.right || y < rect.top || y >= rect.bottom)
            return mask->default_value;
        const uint32_t mw = mask->sample_width ? mask->sample_width
            : static_cast<uint32_t>(std::max<int64_t>(0, static_cast<int64_t>(mask->right) - mask->left));
        const uint32_t mh = mask->sample_height ? mask->sample_height
            : static_cast<uint32_t>(std::max<int64_t>(0, static_cast<int64_t>(mask->bottom) - mask->top));
        if (!mw || !mh || mask->alpha.size() != static_cast<size_t>(mw) * mh)
            return mask->default_value;
        const double u = (x - rect.left) / (rect.right - rect.left);
        const double v = (y - rect.top) / (rect.bottom - rect.top);
        const uint32_t mx = std::min(mw - 1u, static_cast<uint32_t>(std::max(0.0, std::floor(u * mw))));
        const uint32_t my = std::min(mh - 1u, static_cast<uint32_t>(std::max(0.0, std::floor(v * mh))));
        return mask->alpha[static_cast<size_t>(my) * mw + mx];
    };
    const auto maskFactor = [&](const ViewportLayer& layer, double x, double y) -> double {
        double f = static_cast<double>(layer.opacity) * layer.fillOpacity;
        if (f <= 0.0) return 0.0;
        if (layer.mask) f *= sampleMask(layer.mask.get(), layer.maskBounds, x, y) / 255.0;
        if (f <= 0.0) return 0.0;
        if (layer.vectorMask) f *= sampleMask(layer.vectorMask.get(), layer.vectorMaskBounds, x, y) / 255.0;
        return f;
    };
    const auto layerBoundsRect = [](const ViewportLayer& layer) -> ViewportRect {
        if (layer.placement) return layer.placement->destination;
        return {static_cast<float>(layer.bounds.left), static_cast<float>(layer.bounds.top),
            static_cast<float>(layer.bounds.right), static_cast<float>(layer.bounds.bottom)};
    };
    const auto pointInLayer = [&](const ViewportLayer& layer, double x, double y,
                                  double& localU, double& localV) -> bool {
        if (layer.placement && layer.placement->clip) {
            const auto& c = *layer.placement->clip;
            if (x < c.left || x >= c.right || y < c.top || y >= c.bottom) return false;
        }
        const ViewportRect dest = layerBoundsRect(layer);
        const double dw = static_cast<double>(dest.right) - dest.left;
        const double dh = static_cast<double>(dest.bottom) - dest.top;
        if (!(dw > 0.0 && dh > 0.0)) return false;
        double lx = x, ly = y;
        if (layer.placement && std::fabs(layer.placement->rotationDegrees) > 1e-4f) {
            const double cx = (dest.left + dest.right) * 0.5;
            const double cy = (dest.top + dest.bottom) * 0.5;
            const double rad = -static_cast<double>(layer.placement->rotationDegrees) * 3.14159265358979323846 / 180.0;
            const double cs = std::cos(rad), sn = std::sin(rad);
            const double dx = x - cx, dy = y - cy;
            lx = cx + dx * cs - dy * sn;
            ly = cy + dx * sn + dy * cs;
        }
        if (lx < dest.left || lx >= dest.right || ly < dest.top || ly >= dest.bottom) return false;
        localU = (lx - dest.left) / dw;
        localV = (ly - dest.top) / dh;
        return true;
    };
    const auto pixelAlpha = [&](const ViewportLayer& layer, double groupAlpha) -> uint8_t {
        if (layer.kind != ViewportLayer::Kind::Pixels || !layer.pixels) return 0;
        const double mf = maskFactor(layer, docX, docY) * groupAlpha;
        if (mf <= 0.0) return 0;
        double u = 0.0, v = 0.0;
        if (!pointInLayer(layer, docX, docY, u, v)) return 0;
        const auto& px = *layer.pixels;
        if (!px.width || !px.height) return 0;
        const uint32_t sx = std::min(px.width - 1u, static_cast<uint32_t>(std::max(0.0, std::floor(u * px.width))));
        const uint32_t sy = std::min(px.height - 1u, static_cast<uint32_t>(std::max(0.0, std::floor(v * px.height))));
        const size_t idx = (static_cast<size_t>(sy) * px.width + sx) * 4u + 3u;
        double a = 0.0;
        if (scene.sourceDepth == 16 && idx < px.rgbaFloat.size()) a = std::clamp(static_cast<double>(px.rgbaFloat[idx]), 0.0, 1.0) * 255.0;
        else if (idx < px.bgra.size()) a = px.bgra[idx];
        return static_cast<uint8_t>(std::clamp(std::lround(a * mf), 0L, 255L));
    };
    const auto textBoxGapHit = [&](const ViewportLayer& layer, double groupAlpha) -> bool {
        if (layer.kind != ViewportLayer::Kind::Pixels) return false;
        const bool selectedText = options.selectedTextRecordIndex &&
            layer.recordIndex == *options.selectedTextRecordIndex;
        if (!layer.isText && !selectedText) return false;
        const double mf = maskFactor(layer, docX, docY) * groupAlpha;
        if (mf * 255.0 < options.alphaThreshold) return false;
        double u = 0.0, v = 0.0;
        return pointInLayer(layer, docX, docY, u, v);
    };

    const auto visit = [&](auto&& self, std::span<const ViewportLayer> layers,
                           double groupAlpha) -> std::optional<size_t> {
        size_t end = layers.size();
        while (end > 0) {
            size_t baseIdx = end - 1;
            while (baseIdx > 0 && layers[baseIdx].clipped) --baseIdx;
            const auto& base = layers[baseIdx];
            const size_t chainEnd = end;
            end = baseIdx;
            if (base.kind == ViewportLayer::Kind::Curves) continue;
            if (base.kind == ViewportLayer::Kind::PassThroughGroup ||
                base.kind == ViewportLayer::Kind::IsolatedGroup) {
                if (isSkipped(base.recordIndex)) continue;
                const double gAlpha = groupAlpha * maskFactor(base, docX, docY);
                if (gAlpha * 255.0 < options.alphaThreshold) continue;
                if (auto hit = self(self, base.children, gAlpha)) return hit;
                continue;
            }
            if (isSkipped(base.recordIndex)) continue;
            const bool baseRealHit = pixelAlpha(base, groupAlpha) >= options.alphaThreshold;
            const bool baseGapHit = !baseRealHit && textBoxGapHit(base, groupAlpha);
            if (!baseRealHit && !baseGapHit) continue;
            // Base is hit; test clipped children above it top-to-bottom.
            if (baseRealHit) {
                for (size_t ci = chainEnd; ci-- > baseIdx + 1;) {
                    const auto& child = layers[ci];
                    if (child.kind == ViewportLayer::Kind::Curves) continue;
                    if (isSkipped(child.recordIndex)) continue;
                    const bool childRealHit = pixelAlpha(child, groupAlpha) >= options.alphaThreshold;
                    const bool childGapHit = !childRealHit && textBoxGapHit(child, groupAlpha);
                    if (childRealHit || childGapHit) {
                        if (options.outHitTextBoxGap) *options.outHitTextBoxGap = childGapHit;
                        return child.recordIndex;
                    }
                }
            }
            if (options.outHitTextBoxGap) *options.outHitTextBoxGap = baseGapHit;
            return base.recordIndex;
        }
        return std::nullopt;
    };
    return visit(visit, scene.layers, 1.0);
}

struct ViewportResources::State {
    struct Level {
        std::shared_ptr<const ViewportScene> original;
        std::unordered_map<size_t, std::shared_ptr<const ViewportPixels>> pixels;
        std::unordered_map<std::string, std::shared_ptr<const ViewportPixels>> embeddedPixels;
        std::unordered_map<size_t, psdtext::LayerBounds> pixelBounds;
        std::unordered_map<size_t, std::shared_ptr<const psdtext::AlphaMaskRaster>> masks;
        std::unordered_map<size_t, std::shared_ptr<const psdtext::AlphaMaskRaster>> vectorMasks;
        std::unordered_map<size_t, std::shared_ptr<const psdtext::CurvesAdjustmentInfo>> curves;
        size_t bytes = 0;
        std::optional<psdtext::LayerRasterRequest> sampling;
    };
    std::weak_ptr<const psdtext::Document> owner;
    std::optional<Level> active;
    std::optional<Level> previous;

    void Retain(Level&& level, size_t editedBytes) {
        if (!active || active->sampling != level.sampling) previous = std::move(active);
        active = std::move(level);
        if (previous && previous->bytes > kSourceByteBudget - active->bytes - editedBytes)
            previous.reset();
    }
};

ViewportResources::ViewportResources() : state_(std::make_unique<State>()) {}
ViewportResources::~ViewportResources() = default;

void ViewportResources::Reset() noexcept {
    *state_ = {};
}

#if defined(QIEWER_ENABLE_TEST_HOOKS)
size_t ViewportResources::RetainedBytes() const noexcept {
    return (state_->active ? state_->active->bytes : 0) + (state_->previous ? state_->previous->bytes : 0);
}
#endif

std::shared_ptr<const ViewportScene> ViewportResources::Prepare(
    const std::shared_ptr<const psdtext::Document>& doc,
    std::span<const size_t> changedText, std::span<const ViewportTranslation> translations,
    const TextRaster& rasterizeText,
    const std::function<bool()>& canceled, std::string& reason,
    std::optional<psdtext::LayerRasterRequest> sampling, bool warmShader,
    std::span<const ViewportLayerOverride> overrides) {
    reason.clear();
    if (canceled && canceled()) return {};
    if (state_->owner.lock() != doc) {
        Reset();
        state_->owner = doc;
    }
    if (!doc || (doc->depth() != 8 && doc->depth() != 16) || doc->colorMode() != 3) {
        reason = "Viewport compositor requires RGB8 or RGB16 layer channels";
        return {};
    }
    const bool wide = doc->depth() == 16;
    if (wide && !changedText.empty()) {
        reason = "Current text rasterizer does not produce native RGB16 pixels";
        return {};
    }
    if (warmShader) {
        ComPtr<ID3DBlob> shader;
        if (FAILED(GetShader(shader.GetAddressOf()))) {
            reason = "Could not compile the PSD viewport pixel shader";
            return {};
        }
    }
    const bool original = changedText.empty() && translations.empty() && overrides.empty();
    std::unordered_map<size_t, const ViewportLayerOverride*> overrideMap;
    overrideMap.reserve(overrides.size());
    for (const auto& ov : overrides) overrideMap[ov.recordIndex] = &ov;
    const auto* settled = state_->active && state_->active->sampling == sampling ? &*state_->active :
        state_->previous && state_->previous->sampling == sampling ? &*state_->previous : nullptr;
    if (original && settled && settled->original) {
        auto scene = settled->original;
        if (state_->previous && settled == &*state_->previous) state_->active.swap(state_->previous);
        return scene;
    }
    // Share immutable payloads while preparing privately. Cancellation leaves both
    // successfully prepared sampling levels selectable with their original budgets.
    State::Level level = settled ? *settled : State::Level{};
    level.sampling = sampling;
    auto scene = std::make_shared<ViewportScene>();
    scene->width = doc->width();
    scene->height = doc->height();
    scene->sourceDepth = doc->depth();
    scene->sampling = sampling;
    if (fasticc::ExtractPsdDocumentIccProfile(doc->imageResourcePrefix(), scene->embeddedIcc) &&
        !fasticc::IsIccProfileRgb(scene->embeddedIcc)) {
        reason = "Incompatible PSD RGB profile";
        return {};
    }

    const size_t count = doc->layerRecordCount();
    std::vector<psdtext::LayerRecordInfo> records;
    records.reserve(count);
    std::vector<std::vector<size_t>> lists(count + 1);
    for (size_t i = 0; i < count; ++i) {
        if (canceled && canceled()) return {};
        const auto& record = records.emplace_back(doc->layerRecordInfo(i));
        if (!record.relationships_valid ||
            (record.parent_index && (*record.parent_index <= i || *record.parent_index >= count))) {
            reason = "Invalid PSD layer dependencies";
            return {};
        }
        if (record.section_type != psdtext::LayerSectionType::GroupEnd)
            lists[record.parent_index.value_or(count)].push_back(i);
    }
    size_t editedBytes = 0;
    auto build = [&](auto&& self, size_t parent, size_t depth, std::vector<ViewportLayer>& output) -> bool {
        if (depth > kMaximumGroupDepth) return false;
        std::optional<size_t> base;
        for (size_t index : lists[parent]) {
            const auto& record = records[index];
            const auto ovIt = overrideMap.find(index);
            const ViewportLayerOverride* ov = ovIt != overrideMap.end() ? ovIt->second : nullptr;
            const bool effectiveVisible = (ov && ov->visible.has_value()) ? *ov->visible : record.visible;
            const bool effectiveEmpty = record.kind == psdtext::LayerKind::Empty &&
                !(ov && ov->forceVisibleEmpty && ov->pixels);
            if (!record.clipping) base = effectiveVisible && !effectiveEmpty
                ? std::optional<size_t>(index) : std::nullopt;
            if (!effectiveVisible || effectiveEmpty) continue;
            if (record.clipping && !base) continue;
            if (canceled && canceled()) return false;
            const auto blend = ParseBlend(record.blend_mode);
            if (!blend || !doc->previewLayerHasDefaultBlending(index) ||
                (record.clipping && record.clipping_base_index != base)) {
                reason = "Unsupported blending or clipping dependency in PSD layer " + std::to_string(index);
                return false;
            }
            ViewportLayer layer;
            layer.recordIndex = index;
            layer.blend = *blend;
            layer.clipped = record.clipping != 0;
            layer.textGamma = !wide && record.text_index.has_value() && scene->embeddedIcc.empty();
            layer.isText = record.text_index.has_value();
            layer.opacity = record.opacity / 255.0f;
            layer.fillOpacity = record.fill_opacity / 255.0f;
            layer.bounds = record.bounds;
            bool cachedVectorShape = false;
            if (record.has_layer_effects) {
                bool supported = false;
                layer.overlay = doc->previewColorOverlay(index, supported);
                if (!supported || (layer.overlay && (wide || !ParseBlend(layer.overlay->blend_mode) ||
                    layer.fillOpacity != 1.0f || record.has_pixel_mask || record.has_vector_mask ||
                    record.kind == psdtext::LayerKind::Group || record.kind == psdtext::LayerKind::Adjustment))) {
                    reason = "Unsupported effects in PSD layer " + std::to_string(index);
                    return false;
                }
            }
            if (record.has_pixel_mask || record.has_vector_mask ||
                record.kind == psdtext::LayerKind::Adjustment) {
                const auto metadata = doc->layerMetadata(index);
                if (record.has_vector_mask && metadata.vector_mask && metadata.vector_mask->valid &&
                    record.kind == psdtext::LayerKind::Shape && record.has_alpha &&
                    !metadata.vector_mask->disabled && !metadata.vector_mask->inverted &&
                    (!metadata.vector_mask->feather || *metadata.vector_mask->feather == 0) &&
                    (!metadata.vector_mask->density || *metadata.vector_mask->density == 255)) {
                    const auto& blocks = doc->layerAdditionalBlocks(index);
                    cachedVectorShape = std::ranges::any_of(blocks,
                        [](const auto& block) { return block.key == "SoCo"; });
                }
                if (record.has_vector_mask && !cachedVectorShape &&
                    (!metadata.vector_mask || !metadata.vector_mask->valid)) {
                    reason = "Unsupported vector mask in PSD layer " + std::to_string(index);
                    return false;
                }
                if (record.has_vector_mask && !cachedVectorShape &&
                    metadata.vector_mask && metadata.vector_mask->valid && !metadata.vector_mask->disabled) {
                    if (wide) {
                        reason = "Unsupported RGB16 vector mask in PSD layer " + std::to_string(index);
                        return false;
                    }
                    auto cached = level.vectorMasks.find(index);
                    if (cached == level.vectorMasks.end()) {
                        const size_t available = kSourceByteBudget - level.bytes - editedBytes;
                        auto vmRaster = RasterizeVectorMask(*metadata.vector_mask, doc->width(), doc->height(),
                            sampling, available / 4u);
                        if (!vmRaster) {
                            reason = "Unsupported vector mask in PSD layer " + std::to_string(index);
                            return false;
                        }
                        auto resource = std::make_shared<const psdtext::AlphaMaskRaster>(std::move(*vmRaster));
                        level.bytes += resource->alpha.size() * 4u;
                        cached = level.vectorMasks.emplace(index, std::move(resource)).first;
                    }
                    layer.vectorMask = cached->second;
                    layer.vectorMaskLinked = metadata.vector_mask->linked_to_layer;
                }
                if (record.has_pixel_mask) {
                    if (wide) {
                        reason = "Unsupported RGB16 pixel mask in PSD layer " + std::to_string(index);
                        return false;
                    }
                    const auto& maskMeta = metadata.user_mask ? metadata.user_mask : metadata.real_mask;
                    layer.maskLinked = maskMeta && maskMeta->relative_to_layer;
                    auto cached = level.masks.find(index);
                    if (cached == level.masks.end()) {
                        const size_t available = kSourceByteBudget - level.bytes - editedBytes;
                        bool supported = false;
                        auto raster = doc->previewLayerMask(index, available / 4u, supported,
                            sampling ? &*sampling : nullptr);
                        if (!supported) return false;
                        std::shared_ptr<const psdtext::AlphaMaskRaster> resource;
                        if (raster) {
                            resource = std::make_shared<const psdtext::AlphaMaskRaster>(std::move(*raster));
                            level.bytes += resource->alpha.size() * 4u;
                        }
                        cached = level.masks.emplace(index, std::move(resource)).first;
                    }
                    layer.mask = cached->second;
                }
                if (record.kind == psdtext::LayerKind::Adjustment) {
                    if (wide || !metadata.curves.valid) return false;
                    layer.kind = ViewportLayer::Kind::Curves;
                    auto& cached = level.curves[index];
                    if (!cached) {
                        if (sizeof(metadata.curves) > kSourceByteBudget - level.bytes - editedBytes) return false;
                        cached = std::make_shared<const psdtext::CurvesAdjustmentInfo>(metadata.curves);
                        level.bytes += sizeof(metadata.curves);
                    }
                    layer.curves = cached;
                    if (ov && ov->maskBounds) layer.maskBounds = ov->maskBounds;
                    if (ov && ov->vectorMaskBounds) layer.vectorMaskBounds = ov->vectorMaskBounds;
                }
            }
            if (record.kind == psdtext::LayerKind::Group) {
                const bool pass = record.blend_mode == "pass";
                if (pass && layer.clipped) return false;
                layer.kind = pass ? ViewportLayer::Kind::PassThroughGroup : ViewportLayer::Kind::IsolatedGroup;
                if (!self(self, index, depth + 1, layer.children)) return false;
            } else if (layer.kind == ViewportLayer::Kind::Pixels) {
                const bool importedEmpty = record.kind == psdtext::LayerKind::Empty && ov && ov->forceVisibleEmpty && ov->pixels;
                if (!importedEmpty && record.kind != psdtext::LayerKind::Raster &&
                    record.kind != psdtext::LayerKind::Text && record.kind != psdtext::LayerKind::SmartObject &&
                    !cachedVectorShape) return false;
                const bool changed = record.text_index &&
                    std::ranges::find(changedText, *record.text_index) != changedText.end();
                const auto translation = std::ranges::find(translations, index, &ViewportTranslation::recordIndex);
                const bool translated = translation != translations.end();
                const bool requestPixels = sampling && !translated && (wide || !record.text_index) && !(ov && ov->pixels);
                if (ov && ov->pixels) {
                    layer.pixels = ov->pixels;
                    if (ov->bounds) layer.bounds = *ov->bounds;
                } else {
                    auto& cached = level.pixels[index];
                    if (wide && !level.pixelBounds.contains(index)) {
                        const size_t available = kSourceByteBudget - level.bytes;
                        auto raster = doc->previewLayerRaster16(index, sampling ? &*sampling : nullptr,
                            available / (4u * sizeof(float)));
                        if (!raster) return false;
                        layer.bounds = raster->bounds;
                        if (layer.bounds.valid()) {
                            level.bytes += raster->rgba.size() * sizeof(float);
                            cached = std::make_shared<const ViewportPixels>(ViewportPixels{
                                raster->width, raster->height, {}, std::move(raster->rgba)});
                        }
                        level.pixelBounds.emplace(index, layer.bounds);
                    } else if (!level.pixelBounds.contains(index) || changed) {
                        const size_t available = kSourceByteBudget - level.bytes - editedBytes;
                        std::optional<psdtext::ImageRaster> raster;
                        if (requestPixels && record.image_index) {
                            auto sampled = doc->previewImageLayerRaster(*record.image_index, *sampling, available / 4u);
                            if (!sampled) return false;
                            layer.bounds = {sampled->top, sampled->left, sampled->bottom, sampled->right};
                            raster = std::move(sampled->raster);
                        } else if (!WithinSourceBudget(record.bounds, available)) {
                            return false;
                        } else if (record.text_index) {
                            auto text = changed ? rasterizeText(*record.text_index)
                                                : doc->textLayerRaster(*record.text_index, true);
                            if (!text) return false;
                            layer.bounds = {text->top, text->left, text->bottom, text->right};
                            raster = std::move(text->raster);
                        } else if (record.image_index) {
                            raster = doc->imageLayerRawRaster(*record.image_index);
                        }
                        if (!raster || (!requestPixels && !WithinSourceBudget(layer.bounds, available)) ||
                            raster->rgba.size() > available) return false;
                        if (changed) {
                            editedBytes += raster->rgba.size();
                            layer.pixels = std::make_shared<const ViewportPixels>(PremultiplyViewportPixels(std::move(*raster)));
                        } else {
                            if (layer.bounds.valid()) {
                                auto instance = PremultiplyViewportPixels(std::move(*raster));
                                if (!requestPixels && record.kind == psdtext::LayerKind::SmartObject &&
                                    record.image_index) {
                                    const auto imageIndex = *record.image_index;
                                    const auto& id = doc->imageLayer(imageIndex).smart_object_id;
                                    if (!id.empty()) {
                                        auto source = level.embeddedPixels.find(id);
                                        const auto matches = [&](const ViewportPixels& pixels) {
                                            return pixels.width == instance.width && pixels.height == instance.height &&
                                                pixels.bgra == instance.bgra;
                                        };
                                        if (source != level.embeddedPixels.end()) {
                                            if (matches(*source->second)) cached = source->second;
                                        } else if (auto embedded = doc->previewEmbeddedSmartObjectRaster(
                                                       imageIndex, available / 4u)) {
                                            auto pixels = PremultiplyViewportPixels(std::move(*embedded));
                                            if (matches(pixels)) {
                                                cached = std::make_shared<const ViewportPixels>(std::move(pixels));
                                                level.bytes += cached->bgra.size();
                                                level.embeddedPixels.emplace(id, cached);
                                            }
                                        }
                                    }
                                }
                                if (!cached) {
                                    level.bytes += instance.bgra.size();
                                    cached = std::make_shared<const ViewportPixels>(std::move(instance));
                                }
                            }
                            level.pixelBounds.emplace(index, layer.bounds);
                        }
                    }
                    if (!layer.pixels) {
                        layer.pixels = cached;
                        layer.bounds = level.pixelBounds.at(index);
                    }
                }
                if (ov && ov->placement) layer.placement = ov->placement;
                if (ov && ov->maskBounds) layer.maskBounds = ov->maskBounds;
                if (ov && ov->vectorMaskBounds) layer.vectorMaskBounds = ov->vectorMaskBounds;
                if (translated) {
                    const auto& bounds = layer.bounds;
                    const int64_t left = bounds.left + translation->x, right = bounds.right + translation->x;
                    const int64_t top = bounds.top + translation->y, bottom = bounds.bottom + translation->y;
                    if (left < INT32_MIN || top < INT32_MIN || right > INT32_MAX || bottom > INT32_MAX)
                        return false;
                    layer.bounds = {static_cast<int32_t>(top), static_cast<int32_t>(left),
                        static_cast<int32_t>(bottom), static_cast<int32_t>(right)};
                    if (layer.mask && layer.maskLinked && !layer.maskBounds) {
                        layer.maskBounds = ViewportRect{
                            static_cast<float>(layer.mask->left + translation->x),
                            static_cast<float>(layer.mask->top + translation->y),
                            static_cast<float>(layer.mask->right + translation->x),
                            static_cast<float>(layer.mask->bottom + translation->y)};
                    }
                    if (layer.vectorMask && layer.vectorMaskLinked && !layer.vectorMaskBounds) {
                        layer.vectorMaskBounds = ViewportRect{
                            static_cast<float>(layer.vectorMask->left + translation->x),
                            static_cast<float>(layer.vectorMask->top + translation->y),
                            static_cast<float>(layer.vectorMask->right + translation->x),
                            static_cast<float>(layer.vectorMask->bottom + translation->y)};
                    }
                }
            }
            if (layer.kind == ViewportLayer::Kind::Curves) {
                const auto translation = std::ranges::find(translations, index, &ViewportTranslation::recordIndex);
                if (translation != translations.end()) {
                    if (layer.mask && !layer.maskBounds) {
                        layer.maskBounds = ViewportRect{
                            static_cast<float>(layer.mask->left + translation->x),
                            static_cast<float>(layer.mask->top + translation->y),
                            static_cast<float>(layer.mask->right + translation->x),
                            static_cast<float>(layer.mask->bottom + translation->y)};
                    }
                    if (layer.vectorMask && !layer.vectorMaskBounds) {
                        layer.vectorMaskBounds = ViewportRect{
                            static_cast<float>(layer.vectorMask->left + translation->x),
                            static_cast<float>(layer.vectorMask->top + translation->y),
                            static_cast<float>(layer.vectorMask->right + translation->x),
                            static_cast<float>(layer.vectorMask->bottom + translation->y)};
                    }
                }
            }
            output.push_back(std::move(layer));
        }
        return true;
    };
    if (!build(build, count, 0, scene->layers) || scene->layers.empty()) {
        if ((!canceled || !canceled()) && reason.empty())
            reason = "PSD layer stack exceeds the viewport compositor support or resource budget";
        return {};
    }
    if (canceled && canceled()) return {};
    if (original) level.original = scene;
    state_->Retain(std::move(level), editedBytes);
    return scene;
}

struct ViewportCompositor::State {
    // Bound uploaded bitmaps and reserve space for retained D2D outputs.
    // Direct2D manages temporary execution surfaces.
    static constexpr size_t kUploadBudget = 512u * 1024u * 1024u;
    static constexpr size_t kSurfaceBudget = 64u * 1024u * 1024u;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    uint64_t uploads = 0;
    uint64_t backdropHits = 0;
    uint64_t groupHits = 0;
#endif
    template<class Source>
    struct Texture {
        std::weak_ptr<const Source> source;
        ComPtr<ID2D1Bitmap1> bitmap;
        size_t bytes = 0;
    };
    struct CachedOutput {
        ComPtr<ID2D1Image> image;
        size_t bytes = 0;
    };
    struct Tile {
        D2D1_RECT_F rect;
        CachedOutput output;
        CachedOutput backdrop;
        size_t backdropCount = 0;
        size_t nextBackdropCount = 0;
        std::unordered_map<const ViewportLayer*, CachedOutput> groups;
    };
    ComPtr<ID2D1DeviceContext> context;
    ComPtr<ID2D1Factory1> factory;
    std::unordered_map<const ViewportPixels*, Texture<ViewportPixels>> textures;
    std::unordered_map<const psdtext::AlphaMaskRaster*, Texture<psdtext::AlphaMaskRaster>> masks;
    std::shared_ptr<const ViewportScene> scene;
    std::vector<Tile> tiles;
    D2D1_RECT_F document{}, viewport{}, visibleViewport{};
    size_t uploadedBytes = 0;
    size_t cachedSurfaceBytes = 0;
    bool interactive = false;
    HRESULT status = S_OK;

    ComPtr<ID2D1Effect> Effect(REFCLSID clsid) {
        ComPtr<ID2D1Effect> effect;
        if (SUCCEEDED(status)) status = context->CreateEffect(clsid, effect.GetAddressOf());
        if (SUCCEEDED(status) && scene->sourceDepth == 16) {
            const auto precision = D2D1_BUFFER_PRECISION_32BPC_FLOAT;
            status = effect->SetValue(static_cast<UINT32>(D2D1_PROPERTY_PRECISION), D2D1_PROPERTY_TYPE_ENUM,
                reinterpret_cast<const BYTE*>(&precision), sizeof(precision));
        }
        return effect;
    }

    template<class Value>
    void Property(ID2D1Effect* effect, UINT32 index, const Value& value) {
        if (SUCCEEDED(status)) status = effect->SetValue(index, value);
    }

    ComPtr<ID2D1Image> Output(ID2D1Effect* effect) const {
        ComPtr<ID2D1Image> image;
        if (SUCCEEDED(status)) effect->GetOutput(image.GetAddressOf());
        return image;
    }

    ComPtr<ID2D1Image> Crop(ID2D1Image* input, bool cache = false) {
        auto effect = Effect(CLSID_D2D1Crop);
        if (effect) effect->SetInput(0, input);
        Property(effect.Get(), D2D1_CROP_PROP_RECT,
            D2D1_VECTOR_4F{viewport.left, viewport.top, viewport.right, viewport.bottom});
        if (cache) Property(effect.Get(), static_cast<UINT32>(D2D1_PROPERTY_CACHED), TRUE);
        return Output(effect.Get());
    }

    void Drop(CachedOutput& output) {
        output.image.Reset();
        cachedSurfaceBytes -= output.bytes;
        output.bytes = 0;
    }

    bool Retain(CachedOutput& output, ID2D1Image* input) {
        // Reserve a full RGBA32F surface, even for an RGB8 graph. Round each
        // dimension outward for tiles with a fractional viewport origin.
        const auto width = static_cast<size_t>(std::ceil(viewport.right) - std::floor(viewport.left));
        const auto height = static_cast<size_t>(std::ceil(viewport.bottom) - std::floor(viewport.top));
        const size_t bytes = width * height * 16u;
        if (bytes > kSurfaceBudget - cachedSurfaceBytes) return false;
        output.image = Crop(input, true);
        if (!output.image) return false;
        output.bytes = bytes;
        cachedSurfaceBytes += bytes;
        return true;
    }

    ComPtr<ID2D1Image> Flood(D2D1_VECTOR_4F color) {
        auto effect = Effect(CLSID_D2D1Flood);
        Property(effect.Get(), D2D1_FLOOD_PROP_COLOR, color);
        return Crop(Output(effect.Get()).Get());
    }

    static ViewportRect Rect(const psdtext::LayerBounds& bounds) {
        return {static_cast<float>(bounds.left), static_cast<float>(bounds.top),
            static_cast<float>(bounds.right), static_cast<float>(bounds.bottom)};
    }

    static ViewportRect EffectiveRect(const ViewportLayer& layer) {
        auto r = layer.placement ? rotatedBounds(layer.placement->destination, layer.placement->rotationDegrees)
                                 : Rect(layer.bounds);
        if (layer.placement && layer.placement->clip) {
            const auto& clip = *layer.placement->clip;
            r = {std::max(r.left, clip.left), std::max(r.top, clip.top),
                std::min(r.right, clip.right), std::min(r.bottom, clip.bottom)};
        }
        return r;
    }

    ComPtr<ID2D1Image> Place(ID2D1Bitmap1* bitmap, const ViewportRect& bounds, float rotationDegrees = 0.0f) {
        if (FAILED(status)) return {};
        const auto size = bitmap->GetPixelSize();
        const float scaleX = (document.right - document.left) / scene->width;
        const float scaleY = (document.bottom - document.top) / scene->height;
        auto matrix = D2D1::Matrix3x2F(
            (bounds.right - bounds.left) * scaleX / size.width, 0,
            0, (bounds.bottom - bounds.top) * scaleY / size.height,
            document.left + bounds.left * scaleX, document.top + bounds.top * scaleY);
        if (std::fabs(rotationDegrees) > 1e-4f) {
            const D2D1_POINT_2F center = D2D1::Point2F(
                document.left + (bounds.left + bounds.right) * 0.5f * scaleX,
                document.top + (bounds.top + bounds.bottom) * 0.5f * scaleY);
            matrix = matrix * D2D1::Matrix3x2F::Rotation(rotationDegrees, center);
        }
        auto effect = Effect(CLSID_D2D12DAffineTransform);
        if (effect) effect->SetInput(0, bitmap);
        Property(effect.Get(), D2D1_2DAFFINETRANSFORM_PROP_TRANSFORM_MATRIX, matrix);
        Property(effect.Get(), D2D1_2DAFFINETRANSFORM_PROP_INTERPOLATION_MODE,
            static_cast<UINT32>(interactive ? D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_LINEAR :
                D2D1_2DAFFINETRANSFORM_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC));
        return Crop(Output(effect.Get()).Get());
    }

    ComPtr<ID2D1Image> Place(ID2D1Bitmap1* bitmap, const psdtext::LayerBounds& bounds) {
        return Place(bitmap, Rect(bounds));
    }

    ComPtr<ID2D1Image> Clip(ID2D1Image* input, const ViewportRect& rect) {
        auto effect = Effect(CLSID_D2D1Crop);
        if (effect) effect->SetInput(0, input);
        const float sx = (document.right - document.left) / scene->width;
        const float sy = (document.bottom - document.top) / scene->height;
        Property(effect.Get(), D2D1_CROP_PROP_RECT, D2D1_VECTOR_4F{
            document.left + rect.left * sx, document.top + rect.top * sy,
            document.left + rect.right * sx, document.top + rect.bottom * sy});
        return Output(effect.Get());
    }

    bool Visible(const ViewportRect& bounds, const D2D1_RECT_F& region) const {
        if (!(bounds.right > bounds.left && bounds.bottom > bounds.top)) return false;
        const float scaleX = (document.right - document.left) / scene->width;
        const float scaleY = (document.bottom - document.top) / scene->height;
        return document.left + bounds.left * scaleX < region.right &&
            document.left + bounds.right * scaleX > region.left &&
            document.top + bounds.top * scaleY < region.bottom &&
            document.top + bounds.bottom * scaleY > region.top;
    }

    bool Visible(const ViewportRect& bounds) const { return Visible(bounds, viewport); }
    bool Visible(const psdtext::LayerBounds& bounds) const { return Visible(Rect(bounds)); }

    D2D1_RECT_F Footprint(const ViewportRect& bounds) const {
        const float sx = (document.right - document.left) / scene->width;
        const float sy = (document.bottom - document.top) / scene->height;
        // The source and mask filters can affect adjacent physical pixels.
        constexpr float padding = 3;
        return {document.left + bounds.left * sx - padding, document.top + bounds.top * sy - padding,
            document.left + bounds.right * sx + padding, document.top + bounds.bottom * sy + padding};
    }

    static bool Intersects(D2D1_RECT_F a, D2D1_RECT_F b) {
        return a.left < b.right && a.right > b.left && a.top < b.bottom && a.bottom > b.top;
    }

    static bool SameLayerProperties(const ViewportLayer& a, const ViewportLayer& b) {
        return a.recordIndex == b.recordIndex && a.kind == b.kind && a.blend == b.blend &&
            a.clipped == b.clipped && a.opacity == b.opacity && a.fillOpacity == b.fillOpacity &&
            a.textGamma == b.textGamma && a.mask == b.mask && a.maskLinked == b.maskLinked &&
            a.vectorMask == b.vectorMask && a.vectorMaskLinked == b.vectorMaskLinked &&
            a.curves == b.curves && a.overlay == b.overlay;
    }

    static bool SameLayerGeometry(const ViewportLayer& a, const ViewportLayer& b) {
        return a.pixels == b.pixels && a.placement == b.placement && a.bounds == b.bounds &&
            a.maskBounds == b.maskBounds && a.vectorMaskBounds == b.vectorMaskBounds;
    }

    static bool SameLayer(const ViewportLayer& a, const ViewportLayer& b) {
        return SameLayerProperties(a, b) && SameLayerGeometry(a, b) &&
            std::ranges::equal(a.children, b.children, SameLayer);
    }

    static bool SameBindings(const ViewportLayer& a, const ViewportLayer& b) {
        return a.pixels == b.pixels && a.mask == b.mask && a.vectorMask == b.vectorMask &&
            std::ranges::equal(a.children, b.children, SameBindings);
    }

    bool DirtyRegions(const std::vector<ViewportLayer>& before, const std::vector<ViewportLayer>& after,
        std::vector<D2D1_RECT_F>& regions) const {
        if (before.size() != after.size()) return false;
        for (size_t i = 0; i < before.size(); ++i) {
            const auto& a = before[i];
            const auto& b = after[i];
            if (!SameLayerProperties(a, b)) return false;
            if (a.kind != ViewportLayer::Kind::Pixels) {
                if (a.maskBounds != b.maskBounds || a.vectorMaskBounds != b.vectorMaskBounds) return false;
                if (!DirtyRegions(a.children, b.children, regions)) return false;
                continue;
            }
            if (!SameLayerGeometry(a, b)) {
                regions.push_back(Footprint(EffectiveRect(a)));
                regions.push_back(Footprint(EffectiveRect(b)));
                if (a.maskBounds != b.maskBounds) {
                    if (a.maskBounds) regions.push_back(Footprint(*a.maskBounds));
                    if (b.maskBounds) regions.push_back(Footprint(*b.maskBounds));
                }
                if (a.vectorMaskBounds != b.vectorMaskBounds) {
                    if (a.vectorMaskBounds) regions.push_back(Footprint(*a.vectorMaskBounds));
                    if (b.vectorMaskBounds) regions.push_back(Footprint(*b.vectorMaskBounds));
                }
            }
        }
        return true;
    }

    bool RebindGroups(Tile& tile, const std::vector<ViewportLayer>& before,
        const std::vector<ViewportLayer>& after) {
        if (tile.groups.empty()) return false;
        decltype(tile.groups) retained;
        const auto walk = [&](auto&& self, const std::vector<ViewportLayer>& oldLayers,
                              const std::vector<ViewportLayer>& newLayers) -> void {
            for (size_t i = 0; i < std::min(oldLayers.size(), newLayers.size()); ++i) {
                const auto& a = oldLayers[i];
                const auto& b = newLayers[i];
                if (a.recordIndex != b.recordIndex || a.kind != b.kind) continue;
                const auto found = tile.groups.find(&a);
                if (found != tile.groups.end() && std::ranges::equal(a.children, b.children, SameLayer)) {
                    retained.emplace(&b, std::move(found->second));
                    tile.groups.erase(found);
                }
                self(self, a.children, b.children);
            }
        };
        walk(walk, before, after);
        const bool dropped = !tile.groups.empty();
        for (auto& [layer, group] : tile.groups) Drop(group);
        tile.groups = std::move(retained);
        return dropped;
    }

    void SetTiles(const std::shared_ptr<const ViewportScene>& previous, D2D1_RECT_F visible,
        bool reusable) {
        reusable = reusable && previous && scene->width == previous->width &&
            scene->height == previous->height && scene->sourceDepth == previous->sourceDepth &&
            scene->sampling == previous->sampling && scene->embeddedIcc == previous->embeddedIcc;
        if (reusable) {
            const auto& before = previous->layers;
            const auto& after = scene->layers;
            const auto mismatch = std::mismatch(before.begin(), before.end(), after.begin(), after.end(), SameLayer);
            size_t prefix = static_cast<size_t>(mismatch.second - after.begin());
            // Keep a clipping base and its members in the same compositing pass.
            while (prefix && prefix < after.size() && after[prefix].clipped) --prefix;
            std::vector<D2D1_RECT_F> changed;
            const bool localized = DirtyRegions(before, after, changed);
            for (auto& tile : tiles) {
                const bool droppedGroup = RebindGroups(tile, before, after);
                const bool droppedBackdrop = tile.backdropCount > prefix;
                if (droppedBackdrop) {
                    Drop(tile.backdrop);
                    tile.backdropCount = 0;
                }
                tile.nextBackdropCount = prefix < after.size() ? prefix : 0;
                if (!localized || droppedGroup ||
                    std::ranges::any_of(changed, [&](auto rect) { return Intersects(tile.rect, rect); }))
                    Drop(tile.output);
            }
            return;
        }
        tiles.clear();
        cachedSurfaceBytes = 0;
        const float width = visible.right - visible.left, height = visible.bottom - visible.top;
        if (width <= 1024 && height <= 1024) {
            tiles.emplace_back(Tile{.rect = visible});
            return;
        }
        constexpr float edge = 512;
        for (float y = visible.top; y < visible.bottom; y += edge) {
            for (float x = visible.left; x < visible.right; x += edge) {
                tiles.emplace_back(Tile{.rect = {x, y, std::min(x + edge, visible.right),
                    std::min(y + edge, visible.bottom)}});
            }
        }
    }

    void PruneTextures() {
        std::unordered_set<const ViewportPixels*> activePixels;
        std::unordered_set<const psdtext::AlphaMaskRaster*> activeMasks;
        const auto walk = [&](auto&& self, const std::vector<ViewportLayer>& layers) -> void {
            for (const auto& layer : layers) {
                if (layer.pixels && Visible(EffectiveRect(layer), visibleViewport))
                    activePixels.insert(layer.pixels.get());
                if (layer.mask) {
                    const ViewportRect bounds = layer.maskBounds.value_or(Rect(psdtext::LayerBounds{
                        layer.mask->top, layer.mask->left, layer.mask->bottom, layer.mask->right}));
                    if (Visible(bounds, visibleViewport)) activeMasks.insert(layer.mask.get());
                }
                if (layer.vectorMask) {
                    const ViewportRect bounds = layer.vectorMaskBounds.value_or(Rect(psdtext::LayerBounds{
                        layer.vectorMask->top, layer.vectorMask->left,
                        layer.vectorMask->bottom, layer.vectorMask->right}));
                    if (Visible(bounds, visibleViewport)) activeMasks.insert(layer.vectorMask.get());
                }
                self(self, layer.children);
            }
        };
        walk(walk, scene->layers);
        const auto prune = [&](auto& cache, const auto& active) {
            std::erase_if(cache, [&](const auto& entry) {
                if (active.contains(entry.first) && !entry.second.source.expired()) return false;
                uploadedBytes -= entry.second.bytes;
                return true;
            });
        };
        prune(textures, activePixels);
        prune(masks, activeMasks);
    }

    template<class Source>
    ID2D1Bitmap1* Upload(std::unordered_map<const Source*, Texture<Source>>& cache,
        const std::shared_ptr<const Source>& source, uint32_t width, uint32_t height,
        const uint8_t* pixels, uint32_t pitch, DXGI_FORMAT format) {
        if (FAILED(status)) return nullptr;
        auto& texture = cache[source.get()];
        if (texture.source.lock() == source && texture.bitmap) return texture.bitmap.Get();
        uploadedBytes -= texture.bytes;
        texture = {};
        const size_t bytes = static_cast<size_t>(pitch) * height;
        if (bytes > kUploadBudget - uploadedBytes) {
            status = E_OUTOFMEMORY;
            return nullptr;
        }
        const auto properties = D2D1::BitmapProperties1(D2D1_BITMAP_OPTIONS_NONE,
            D2D1::PixelFormat(format, D2D1_ALPHA_MODE_PREMULTIPLIED), 96, 96);
        status = context->CreateBitmap(D2D1::SizeU(width, height), pixels, pitch, &properties,
            texture.bitmap.ReleaseAndGetAddressOf());
        if (SUCCEEDED(status)) {
            texture.source = source;
            texture.bytes = bytes;
            uploadedBytes += bytes;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
            ++uploads;
#endif
        }
        return texture.bitmap.Get();
    }

    ComPtr<ID2D1Image> Source(const ViewportLayer& layer, ID2D1Image* blank, Tile& tile) {
        if (layer.kind == ViewportLayer::Kind::IsolatedGroup) {
            const auto found = tile.groups.find(&layer);
            if (found != tile.groups.end()) {
#if defined(QIEWER_ENABLE_TEST_HOOKS)
                ++groupHits;
#endif
                return found->second.image;
            }
            auto group = Stack(layer.children, blank, blank, tile);
            CachedOutput cached;
            if (SUCCEEDED(status) && Retain(cached, group.Get())) {
                group = cached.image;
                tile.groups.emplace(&layer, std::move(cached));
            }
            return group;
        }
        if (!Visible(EffectiveRect(layer))) return blank;
        if (!layer.pixels || !layer.pixels->width || !layer.pixels->height ||
            layer.pixels->width > context->GetMaximumBitmapSize() ||
            layer.pixels->height > context->GetMaximumBitmapSize()) {
            status = E_INVALIDARG;
            return {};
        }
        const auto& pixels = *layer.pixels;
        const bool wide = scene->sourceDepth == 16;
        const size_t components = static_cast<size_t>(pixels.width) * pixels.height * 4u;
        if (wide ? pixels.rgbaFloat.size() != components : pixels.bgra.size() != components) {
            status = E_INVALIDARG;
            return {};
        }
        const auto* data = wide ? reinterpret_cast<const uint8_t*>(pixels.rgbaFloat.data()) : pixels.bgra.data();
        auto* bitmap = Upload(textures, layer.pixels, pixels.width, pixels.height, data,
            pixels.width * (wide ? 16u : 4u), wide ? DXGI_FORMAT_R32G32B32A32_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM);
        auto image = layer.placement
            ? Place(bitmap, layer.placement->destination, layer.placement->rotationDegrees)
            : Place(bitmap, layer.bounds);
        if (layer.placement && layer.placement->clip && SUCCEEDED(status))
            image = Clip(image.Get(), *layer.placement->clip);
        if (!layer.overlay || FAILED(status)) return image;
        const auto& overlay = *layer.overlay;
        const auto mode = ParseBlend(overlay.blend_mode);
        if (!mode) {
            status = E_INVALIDARG;
            return {};
        }
        auto color = Flood({overlay.rgb[0], overlay.rgb[1], overlay.rgb[2], 1});
        return Composite(image.Get(), color.Get(), blank, layer, *mode, 2, overlay.opacity);
    }

    ComPtr<ID2D1Image> BuildMaskCoverage(const std::shared_ptr<const psdtext::AlphaMaskRaster>& mask,
        const std::optional<ViewportRect>& boundsOverride, ID2D1Image* blank, float& maskMode) {
        if (!mask) {
            maskMode = -1;
            return blank;
        }
        const psdtext::LayerBounds rawBounds{mask->top, mask->left, mask->bottom, mask->right};
        const ViewportRect bounds = boundsOverride.value_or(Rect(rawBounds));
        maskMode = mask->default_value / 255.0f;
        if (!Visible(bounds) || !rawBounds.valid()) return blank;
        const uint32_t width = mask->sample_width ? mask->sample_width
            : static_cast<uint32_t>(static_cast<int64_t>(rawBounds.right) - rawBounds.left);
        const uint32_t height = mask->sample_height ? mask->sample_height
            : static_cast<uint32_t>(static_cast<int64_t>(rawBounds.bottom) - rawBounds.top);
        if (!width || !height || width > context->GetMaximumBitmapSize() ||
            height > context->GetMaximumBitmapSize() ||
            mask->alpha.size() != static_cast<size_t>(width) * height) {
            status = E_INVALIDARG;
            return {};
        }
        const auto found = masks.find(mask.get());
        if (found != masks.end() && found->second.source.lock() == mask && found->second.bitmap)
            return Place(found->second.bitmap.Get(), bounds);
        std::vector<uint8_t> coveragePixels(mask->alpha.size() * 4u);
        for (size_t i = 0; i < mask->alpha.size(); ++i) {
            coveragePixels[i * 4u + 2u] = mask->alpha[i];
            coveragePixels[i * 4u + 3u] = 255;
        }
        return Place(Upload(masks, mask, width, height, coveragePixels.data(), width * 4u,
            DXGI_FORMAT_B8G8R8A8_UNORM), bounds);
    }

    ComPtr<ID2D1Image> Composite(ID2D1Image* backdrop, ID2D1Image* source,
        ID2D1Image* blank, const ViewportLayer& layer, ViewportBlend blend, float operation, float opacity) {
        float maskMode = -1;
        ComPtr<ID2D1Image> coverage = BuildMaskCoverage(layer.mask, layer.maskBounds, blank, maskMode);
        if (FAILED(status)) return {};
        if (layer.vectorMask) {
            float vecMode = -1;
            ComPtr<ID2D1Image> vecCoverage = BuildMaskCoverage(
                layer.vectorMask, layer.vectorMaskBounds, blank, vecMode);
            if (FAILED(status)) return {};
            auto effect = Effect(kViewportEffect);
            if (effect) {
                effect->SetInput(0, backdrop);
                effect->SetInput(1, source);
                effect->SetInput(2, coverage.Get());
            }
            const float mode = static_cast<float>(blend) + (layer.textGamma ? 4.0f : 0.0f);
            Property(effect.Get(), 0, D2D1_VECTOR_4F{mode, operation, opacity, maskMode});
            auto first = Output(effect.Get());
            auto secondEffect = Effect(kViewportEffect);
            if (secondEffect) {
                secondEffect->SetInput(0, backdrop);
                secondEffect->SetInput(1, first.Get());
                secondEffect->SetInput(2, vecCoverage.Get());
            }
            Property(secondEffect.Get(), 0, D2D1_VECTOR_4F{0.0f, 3.0f, 1.0f, vecMode});
            return Output(secondEffect.Get());
        }
        auto effect = Effect(kViewportEffect);
        if (effect) {
            effect->SetInput(0, backdrop);
            effect->SetInput(1, source);
            effect->SetInput(2, coverage.Get());
        }
        const float mode = static_cast<float>(blend) + (layer.textGamma ? 4.0f : 0.0f);
        Property(effect.Get(), 0, D2D1_VECTOR_4F{mode, operation, opacity, maskMode});
        return Output(effect.Get());
    }

    ComPtr<ID2D1Image> ApplyCurves(const ViewportLayer& layer, ID2D1Image* backdrop, ID2D1Image* blank) {
        const auto& curves = layer.curves;
        if (!curves || !curves->valid) {
            status = E_INVALIDARG;
            return {};
        }
        auto lookup = Effect(CLSID_D2D1TableTransfer);
        if (!lookup) return {};
        lookup->SetInput(0, backdrop);
        const std::array<UINT32, 3> tableProperties{
            D2D1_TABLETRANSFER_PROP_RED_TABLE, D2D1_TABLETRANSFER_PROP_GREEN_TABLE,
            D2D1_TABLETRANSFER_PROP_BLUE_TABLE};
        for (size_t channel = 0; channel < tableProperties.size(); ++channel) {
            std::array<float, 256> table{};
            for (size_t entry = 0; entry < table.size(); ++entry) {
                const auto value = curves->has_lut[channel + 1] ? curves->lut[channel + 1][entry] : entry;
                table[entry] = static_cast<float>(curves->has_lut[0] ? curves->lut[0][value] : value) / 255.0f;
            }
            status = lookup->SetValue(tableProperties[channel], D2D1_PROPERTY_TYPE_BLOB,
                reinterpret_cast<const BYTE*>(table.data()), sizeof(table));
            if (FAILED(status)) return {};
        }
        return Composite(backdrop, Output(lookup.Get()).Get(), blank, layer, layer.blend, 2,
            layer.opacity * layer.fillOpacity);
    }

    ComPtr<ID2D1Image> Stack(std::span<const ViewportLayer> layers, ID2D1Image* backdrop,
        ID2D1Image* blank, Tile& tile) {
        ComPtr<ID2D1Image> result = backdrop;
        for (size_t i = 0; SUCCEEDED(status) && i < layers.size(); ++i) {
            const auto& layer = layers[i];
            if (layer.clipped) { status = E_INVALIDARG; break; }
            if (layer.kind == ViewportLayer::Kind::PassThroughGroup) {
                auto through = Stack(layer.children, result.Get(), blank, tile);
                if (layer.opacity < 1.0f || layer.fillOpacity < 1.0f || layer.mask || layer.vectorMask)
                    result = Composite(result.Get(), through.Get(), blank, layer, ViewportBlend::Normal, 3,
                        layer.opacity * layer.fillOpacity);
                else
                    result = std::move(through);
            } else if (layer.kind == ViewportLayer::Kind::Curves) {
                result = ApplyCurves(layer, result.Get(), blank);
            } else {
                auto source = Source(layer, blank, tile);
                if (i + 1 < layers.size() && layers[i + 1].clipped) {
                    source = Composite(blank, source.Get(), blank, layer, ViewportBlend::Normal, 0,
                        layer.fillOpacity);
                    // Clip members modify the base color while preserving its
                    // original alpha. Composite the clipping group only once.
                    while (SUCCEEDED(status) && i + 1 < layers.size() && layers[i + 1].clipped) {
                        const auto& child = layers[++i];
                        if (child.kind == ViewportLayer::Kind::Curves)
                            source = ApplyCurves(child, source.Get(), blank);
                        else
                            source = Composite(source.Get(), Source(child, blank, tile).Get(), blank, child,
                                child.blend, 1, child.opacity * child.fillOpacity);
                    }
                    ViewportLayer group;
                    group.textGamma = layer.textGamma;
                    result = Composite(result.Get(), source.Get(), blank, group, layer.blend, 0, layer.opacity);
                } else if (source.Get() != blank) {
                    result = Composite(result.Get(), source.Get(), blank, layer, layer.blend, 0,
                        layer.opacity * layer.fillOpacity);
                }
            }
        }
        return result;
    }

    HRESULT Build(Tile& tile) {
        viewport = tile.rect;
        auto blank = Flood({0, 0, 0, 0});
        const std::span<const ViewportLayer> layers = scene->layers;
        ComPtr<ID2D1Image> backdrop = blank;
        size_t first = tile.backdropCount;
        if (tile.backdrop.image) {
            backdrop = tile.backdrop.image;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
            ++backdropHits;
#endif
        } else if (tile.nextBackdropCount) {
            first = tile.nextBackdropCount;
            backdrop = Stack(layers.first(first), blank.Get(), blank.Get(), tile);
            if (SUCCEEDED(status) && Retain(tile.backdrop, backdrop.Get())) {
                tile.backdropCount = first;
                backdrop = tile.backdrop.image;
            }
        }
        auto image = Stack(layers.subspan(first), backdrop.Get(), blank.Get(), tile);
        if (FAILED(status)) return status;
        if (!scene->embeddedIcc.empty()) {
            ComPtr<ID2D1ColorContext> working, display;
            status = context->CreateColorContext(D2D1_COLOR_SPACE_CUSTOM, scene->embeddedIcc.data(),
                static_cast<UINT32>(scene->embeddedIcc.size()), working.GetAddressOf());
            if (SUCCEEDED(status)) status = context->CreateColorContext(D2D1_COLOR_SPACE_SRGB,
                nullptr, 0, display.GetAddressOf());
            auto transform = Effect(CLSID_D2D1ColorManagement);
            if (transform) transform->SetInput(0, image.Get());
            Property(transform.Get(), D2D1_COLORMANAGEMENT_PROP_SOURCE_COLOR_CONTEXT, working.Get());
            Property(transform.Get(), D2D1_COLORMANAGEMENT_PROP_DESTINATION_COLOR_CONTEXT, display.Get());
            image = Output(transform.Get());
        }
        if (!Retain(tile.output, image.Get()))
            tile.output.image = Crop(image.Get());
        return status;
    }
};

ViewportCompositor::ViewportCompositor() : state_(std::make_unique<State>()) {}
ViewportCompositor::~ViewportCompositor() = default;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
uint64_t ViewportCompositor::UploadCount() const noexcept { return state_->uploads; }
ViewportCacheStats ViewportCompositor::CacheStats() const noexcept {
    return {state_->uploadedBytes, state_->cachedSurfaceBytes, state_->backdropHits, state_->groupHits};
}
#endif

void ViewportCompositor::Reset() noexcept {
    *state_ = {};
}

HRESULT ViewportCompositor::Draw(ID2D1DeviceContext* context, std::shared_ptr<const ViewportScene> scene,
    D2D1_RECT_F document, D2D1_RECT_F viewport, bool interactive) try {
    if (!context || !scene || !scene->width || !scene->height) return E_INVALIDARG;
    if (scene->sourceDepth == 16 && !context->IsBufferPrecisionSupported(D2D1_BUFFER_PRECISION_32BPC_FLOAT))
        return D2DERR_INSUFFICIENT_DEVICE_CAPABILITIES;
    viewport = {std::max(viewport.left, document.left), std::max(viewport.top, document.top),
        std::min(viewport.right, document.right), std::min(viewport.bottom, document.bottom)};
    if (viewport.right <= viewport.left || viewport.bottom <= viewport.top) return S_FALSE;
    if (scene->sampling) {
        const auto needed = SelectLayerRasterRequest(scene->width, scene->height, document, viewport);
        const auto& current = *scene->sampling;
        if (!needed.area.valid() || needed.step < current.step ||
            needed.area.left < current.area.left || needed.area.top < current.area.top ||
            needed.area.right > current.area.right || needed.area.bottom > current.area.bottom) return S_FALSE;
    }
    if (!std::isfinite(viewport.left) || !std::isfinite(viewport.top) ||
        viewport.right - viewport.left > 16384 || viewport.bottom - viewport.top > 16384)
        return E_INVALIDARG;
    auto& state = *state_;
    if (state.context.Get() != context) {
        Reset();
        ComPtr<ID2D1Factory> factory;
        context->GetFactory(factory.GetAddressOf());
        HRESULT hr = factory.As(&state.factory);
        if (SUCCEEDED(hr)) hr = RegisterBlendEffect(state.factory.Get());
        if (FAILED(hr)) return hr;
        state.context = context;
    }
    const auto equal = [](const D2D1_RECT_F& lhs, const D2D1_RECT_F& rhs) {
        return lhs.left == rhs.left && lhs.top == rhs.top &&
            lhs.right == rhs.right && lhs.bottom == rhs.bottom;
    };
    const bool sameGeometry = equal(state.document, document) && equal(state.visibleViewport, viewport) &&
        state.interactive == interactive;
    if (state.scene != scene || !sameGeometry) {
        auto previous = std::move(state.scene);
        state.scene = std::move(scene);
        state.document = document;
        state.visibleViewport = viewport;
        state.interactive = interactive;
        state.SetTiles(previous, viewport, sameGeometry && SUCCEEDED(state.status));
        if (!sameGeometry || !previous || !std::ranges::equal(previous->layers, state.scene->layers,
            State::SameBindings))
            state.PruneTextures();
        state.status = S_OK;
        for (auto& tile : state.tiles) {
            if (!tile.output.image && FAILED(state.Build(tile))) break;
        }
    }
    if (SUCCEEDED(state.status)) {
        for (const auto& tile : state.tiles)
            context->DrawImage(tile.output.image.Get());
    }
    return state.status;
} catch (const std::bad_alloc&) {
    Reset();
    return E_OUTOFMEMORY;
}

std::optional<psdtext::RgbRaster> RenderViewportSceneFullResolution(
    const std::shared_ptr<const ViewportScene>& scene,
    std::string& note,
    bool applyDisplayIcc,
    bool flattenOpaqueWhite,
    const std::function<bool()>& canceled) {
    note.clear();
    if (!scene || scene->width == 0 || scene->height == 0) {
        note = "Viewport scene is empty.";
        return std::nullopt;
    }
    const uint64_t totalPixels = static_cast<uint64_t>(scene->width) * scene->height;
    if (totalPixels > 134217728ull) {
        note = "Document exceeds the 128 MP full-resolution compositor budget.";
        return std::nullopt;
    }
    if (canceled && canceled()) {
        note = "Full-resolution render canceled.";
        return std::nullopt;
    }

    auto formatHr = [](const char* step, HRESULT hr) {
        std::ostringstream oss;
        oss << step << " (HRESULT=0x" << std::hex << std::uppercase << static_cast<uint32_t>(hr) << ")";
        return oss.str();
    };

    std::shared_ptr<const ViewportScene> effectiveScene = scene;
    if (!applyDisplayIcc && !scene->embeddedIcc.empty()) {
        auto copy = std::make_shared<ViewportScene>(*scene);
        copy->embeddedIcc.clear();
        effectiveScene = std::move(copy);
    }

    ComPtr<ID3D11Device> d3d;
    ComPtr<ID3D11DeviceContext> immediate;
    HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
        D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
        d3d.GetAddressOf(), nullptr, immediate.GetAddressOf());
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr,
            D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION,
            d3d.GetAddressOf(), nullptr, immediate.GetAddressOf());
    }
    if (FAILED(hr)) {
        note = formatHr("Failed to create D3D11 device for full-resolution PSD render", hr);
        return std::nullopt;
    }
    ComPtr<IDXGIDevice> dxgi;
    hr = d3d.As(&dxgi);
    if (FAILED(hr)) {
        note = formatHr("Failed to query DXGI device", hr);
        return std::nullopt;
    }
    ComPtr<ID2D1Factory1> factory;
    hr = D2D1CreateFactory(D2D1_FACTORY_TYPE_SINGLE_THREADED, factory.GetAddressOf());
    if (FAILED(hr)) {
        note = formatHr("Failed to create D2D1 factory", hr);
        return std::nullopt;
    }
    ComPtr<ID2D1Device> d2dDevice;
    hr = factory->CreateDevice(dxgi.Get(), d2dDevice.GetAddressOf());
    if (FAILED(hr)) {
        note = formatHr("Failed to create D2D1 device", hr);
        return std::nullopt;
    }
    ComPtr<ID2D1DeviceContext> context;
    hr = d2dDevice->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, context.GetAddressOf());
    if (FAILED(hr)) {
        note = formatHr("Failed to create D2D1 device context", hr);
        return std::nullopt;
    }
    context->SetDpi(96.0f, 96.0f);

    psdtext::RgbRaster out;
    out.width = scene->width;
    out.height = scene->height;
    out.rgb.resize(static_cast<size_t>(totalPixels) * 3u);
    if (!flattenOpaqueWhite) {
        out.alpha.resize(static_cast<size_t>(totalPixels));
    }

    ViewportCompositor compositor;
    constexpr uint32_t kChunk = 2048u;
    ComPtr<ID2D1Bitmap1> target;
    ComPtr<ID2D1Bitmap1> readable;
    uint32_t cachedW = 0, cachedH = 0;

    for (uint32_t ty = 0; ty < scene->height; ty += kChunk) {
        const uint32_t ch = std::min(kChunk, scene->height - ty);
        for (uint32_t tx = 0; tx < scene->width; tx += kChunk) {
            if (canceled && canceled()) {
                note = "Full-resolution render canceled.";
                return std::nullopt;
            }
            const uint32_t cw = std::min(kChunk, scene->width - tx);
            if (!target || !readable || cachedW != cw || cachedH != ch) {
                context->SetTarget(nullptr);
                target.Reset();
                readable.Reset();
                const auto targetProps = D2D1::BitmapProperties1(
                    D2D1_BITMAP_OPTIONS_TARGET,
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                    96.0f, 96.0f);
                hr = context->CreateBitmap(D2D1::SizeU(cw, ch), nullptr, 0, &targetProps, target.GetAddressOf());
                if (FAILED(hr)) {
                    note = formatHr("Failed to create D2D1 tile render target", hr);
                    return std::nullopt;
                }
                const auto readProps = D2D1::BitmapProperties1(
                    D2D1_BITMAP_OPTIONS_CPU_READ | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
                    D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
                    96.0f, 96.0f);
                hr = context->CreateBitmap(D2D1::SizeU(cw, ch), nullptr, 0, &readProps, readable.GetAddressOf());
                if (FAILED(hr)) {
                    note = formatHr("Failed to create D2D1 tile readback bitmap", hr);
                    return std::nullopt;
                }
                cachedW = cw;
                cachedH = ch;
            }

            context->SetTarget(target.Get());
            context->BeginDraw();
            context->Clear(flattenOpaqueWhite
                ? D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f)
                : D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f));
            const D2D1_RECT_F docRect{
                -static_cast<float>(tx),
                -static_cast<float>(ty),
                static_cast<float>(scene->width) - static_cast<float>(tx),
                static_cast<float>(scene->height) - static_cast<float>(ty)};
            const D2D1_RECT_F viewRect{0.0f, 0.0f, static_cast<float>(cw), static_cast<float>(ch)};
            const HRESULT drawHr = compositor.Draw(context.Get(), effectiveScene, docRect, viewRect, false);
            const HRESULT endHr = context->EndDraw();
            if (FAILED(drawHr) || drawHr == S_FALSE) {
                note = formatHr("Full-resolution ViewportCompositor Draw failed", drawHr);
                return std::nullopt;
            }
            if (FAILED(endHr)) {
                note = formatHr("Full-resolution D2D1 EndDraw failed", endHr);
                return std::nullopt;
            }

            context->SetTarget(nullptr);
            hr = readable->CopyFromBitmap(nullptr, target.Get(), nullptr);
            if (FAILED(hr)) {
                note = formatHr("Failed to copy D2D1 tile for readback", hr);
                return std::nullopt;
            }
            D2D1_MAPPED_RECT mapped{};
            hr = readable->Map(D2D1_MAP_OPTIONS_READ, &mapped);
            if (FAILED(hr)) {
                note = formatHr("Failed to map D2D1 tile for readback", hr);
                return std::nullopt;
            }
            for (uint32_t y = 0; y < ch; ++y) {
                const uint8_t* srcRow = mapped.bits + static_cast<size_t>(y) * mapped.pitch;
                const size_t dstBase = static_cast<size_t>(ty + y) * scene->width + tx;
                for (uint32_t x = 0; x < cw; ++x) {
                    const uint8_t b = srcRow[x * 4u + 0u];
                    const uint8_t g = srcRow[x * 4u + 1u];
                    const uint8_t r = srcRow[x * 4u + 2u];
                    const uint8_t a = srcRow[x * 4u + 3u];
                    const size_t p3 = (dstBase + x) * 3u;
                    if (flattenOpaqueWhite) {
                        out.rgb[p3 + 0u] = r;
                        out.rgb[p3 + 1u] = g;
                        out.rgb[p3 + 2u] = b;
                    } else {
                        out.alpha[dstBase + x] = a;
                        if (a == 255u) {
                            out.rgb[p3 + 0u] = r;
                            out.rgb[p3 + 1u] = g;
                            out.rgb[p3 + 2u] = b;
                        } else if (a == 0u) {
                            out.rgb[p3 + 0u] = 0u;
                            out.rgb[p3 + 1u] = 0u;
                            out.rgb[p3 + 2u] = 0u;
                        } else {
                            out.rgb[p3 + 0u] = static_cast<uint8_t>(std::min(255u, (static_cast<unsigned>(r) * 255u + a / 2u) / a));
                            out.rgb[p3 + 1u] = static_cast<uint8_t>(std::min(255u, (static_cast<unsigned>(g) * 255u + a / 2u) / a));
                            out.rgb[p3 + 2u] = static_cast<uint8_t>(std::min(255u, (static_cast<unsigned>(b) * 255u + a / 2u) / a));
                        }
                    }
                }
            }
            readable->Unmap();
        }
    }

    note = "Full-resolution S3 ViewportCompositor render.";
    return out;
}

} // namespace qiewer::psdedit
