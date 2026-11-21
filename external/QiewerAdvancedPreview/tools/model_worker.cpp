#include <Windows.h>

#include <qiewer_preview/preview_session.h>

#include "ipc/model_worker_protocol.h"
#include "ipc/shared_surface_win.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace qiewer::preview {

namespace {

// The renderer historically targets IDXGISwapChain. The isolated worker must not
// own a HWND or a real presentation chain, so this adapter exposes one ordinary
// D3D11 render-target texture through only the small IDXGISwapChain surface that
// the renderer already consumes. Present is deliberately a no-op: pixels leave
// the worker only through the explicit DXGI shared-handle lease.
class HeadlessRenderTarget final : public IDXGISwapChain {
public:
    HeadlessRenderTarget(ID3D11Device* device, UINT width, UINT height)
        : device_(device), width_(std::max(1u, width)), height_(std::max(1u, height)) {
        status_ = Recreate();
    }

    HRESULT Status() const noexcept { return status_; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (InlineIsEqualGUID(riid, __uuidof(IUnknown)) ||
            InlineIsEqualGUID(riid, __uuidof(IDXGIObject)) ||
            InlineIsEqualGUID(riid, __uuidof(IDXGIDeviceSubObject)) ||
            InlineIsEqualGUID(riid, __uuidof(IDXGISwapChain))) {
            *object = static_cast<IDXGISwapChain*>(this);
            AddRef();
            return S_OK;
        }
        return E_NOINTERFACE;
    }

    ULONG STDMETHODCALLTYPE AddRef() override {
        return static_cast<ULONG>(InterlockedIncrement(&references_));
    }

    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = static_cast<ULONG>(InterlockedDecrement(&references_));
        if (remaining == 0u) delete this;
        return remaining;
    }

    HRESULT STDMETHODCALLTYPE SetPrivateData(REFGUID, UINT, const void*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE SetPrivateDataInterface(REFGUID, const IUnknown*) override { return E_NOTIMPL; }
    HRESULT STDMETHODCALLTYPE GetPrivateData(REFGUID, UINT*, void*) override { return E_NOTIMPL; }

    HRESULT STDMETHODCALLTYPE GetParent(REFIID, void** parent) override {
        if (!parent) return E_POINTER;
        *parent = nullptr;
        return E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE GetDevice(REFIID riid, void** device) override {
        if (!device) return E_POINTER;
        *device = nullptr;
        return device_ ? device_->QueryInterface(riid, device) : E_NOINTERFACE;
    }

    HRESULT STDMETHODCALLTYPE Present(UINT, UINT) override {
        ++presentCount_;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetBuffer(UINT buffer, REFIID riid, void** surface) override {
        if (!surface) return E_POINTER;
        *surface = nullptr;
        if (buffer != 0u || !texture_) return DXGI_ERROR_INVALID_CALL;
        return texture_->QueryInterface(riid, surface);
    }

    HRESULT STDMETHODCALLTYPE SetFullscreenState(BOOL fullscreen, IDXGIOutput*) override {
        return fullscreen ? DXGI_ERROR_NOT_CURRENTLY_AVAILABLE : S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFullscreenState(BOOL* fullscreen, IDXGIOutput** target) override {
        if (!fullscreen) return E_POINTER;
        *fullscreen = FALSE;
        if (target) *target = nullptr;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetDesc(DXGI_SWAP_CHAIN_DESC* desc) override {
        if (!desc) return E_POINTER;
        *desc = {};
        desc->BufferDesc.Width = width_;
        desc->BufferDesc.Height = height_;
        desc->BufferDesc.Format = format_;
        desc->SampleDesc.Count = 1u;
        desc->BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc->BufferCount = 1u;
        desc->OutputWindow = nullptr;
        desc->Windowed = TRUE;
        desc->SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE ResizeBuffers(
        UINT, UINT width, UINT height, DXGI_FORMAT format, UINT) override {
        if (width != 0u) width_ = width;
        if (height != 0u) height_ = height;
        if (format != DXGI_FORMAT_UNKNOWN) format_ = format;
        status_ = Recreate();
        return status_;
    }

    HRESULT STDMETHODCALLTYPE ResizeTarget(const DXGI_MODE_DESC* target) override {
        if (target) {
            if (target->Width != 0u) width_ = target->Width;
            if (target->Height != 0u) height_ = target->Height;
            if (target->Format != DXGI_FORMAT_UNKNOWN) format_ = target->Format;
        }
        return S_OK;
    }

    HRESULT STDMETHODCALLTYPE GetContainingOutput(IDXGIOutput** output) override {
        if (!output) return E_POINTER;
        *output = nullptr;
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetFrameStatistics(DXGI_FRAME_STATISTICS* statistics) override {
        if (!statistics) return E_POINTER;
        *statistics = {};
        return E_NOTIMPL;
    }

    HRESULT STDMETHODCALLTYPE GetLastPresentCount(UINT* count) override {
        if (!count) return E_POINTER;
        *count = presentCount_;
        return S_OK;
    }

private:
    ~HeadlessRenderTarget() = default;

    HRESULT Recreate() {
        texture_.Reset();
        if (!device_ || width_ == 0u || height_ == 0u || format_ == DXGI_FORMAT_UNKNOWN) return E_FAIL;
        D3D11_TEXTURE2D_DESC desc{};
        desc.Width = width_;
        desc.Height = height_;
        desc.MipLevels = 1u;
        desc.ArraySize = 1u;
        desc.Format = format_;
        desc.SampleDesc.Count = 1u;
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
        return device_->CreateTexture2D(&desc, nullptr, &texture_);
    }

    LONG references_ = 1;
    Microsoft::WRL::ComPtr<ID3D11Device> device_;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> texture_;
    UINT width_ = 1u;
    UINT height_ = 1u;
    DXGI_FORMAT format_ = DXGI_FORMAT_R8G8B8A8_UNORM;
    HRESULT status_ = E_FAIL;
    UINT presentCount_ = 0u;
};

} // namespace

bool D3D11PreviewRenderer::InitializeOffscreen(unsigned width, unsigned height, std::wstring& error) {
    hostSurface_ = nullptr;
    swap_.Reset();
    device_.Reset();
    ctx_.Reset();

    D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL level11Only[] = {D3D_FEATURE_LEVEL_11_0};
    D3D_FEATURE_LEVEL got{};
    auto createDevice = [&](D3D_DRIVER_TYPE driver, const D3D_FEATURE_LEVEL* requested, UINT count) {
        device_.Reset();
        ctx_.Reset();
        return D3D11CreateDevice(
            nullptr, driver, nullptr, 0u, requested, count,
            D3D11_SDK_VERSION, &device_, &got, &ctx_);
    };
    HRESULT hr = createDevice(D3D_DRIVER_TYPE_HARDWARE, levels, 2u);
    if (hr == E_INVALIDARG) hr = createDevice(D3D_DRIVER_TYPE_HARDWARE, level11Only, 1u);
    if (FAILED(hr)) {
        hr = createDevice(D3D_DRIVER_TYPE_WARP, levels, 2u);
        if (hr == E_INVALIDARG) hr = createDevice(D3D_DRIVER_TYPE_WARP, level11Only, 1u);
    }
    if (FAILED(hr) || !device_ || !ctx_) {
        error = L"PreviewCore: hardware and WARP offscreen D3D11 device creation failed.";
        return false;
    }

    width = std::max(1u, width);
    height = std::max(1u, height);
    auto* headless = new HeadlessRenderTarget(device_.Get(), width, height);
    if (FAILED(headless->Status())) {
        headless->Release();
        error = L"PreviewCore: failed to create headless D3D11 render target.";
        return false;
    }
    swap_.Attach(headless);

    auto addressMode = [](TextureWrap wrap) {
        switch (wrap) {
        case TextureWrap::Clamp: return D3D11_TEXTURE_ADDRESS_CLAMP;
        case TextureWrap::Mirror: return D3D11_TEXTURE_ADDRESS_MIRROR;
        default: return D3D11_TEXTURE_ADDRESS_WRAP;
        }
    };

    D3D11_RASTERIZER_DESC raster{};
    raster.FillMode = D3D11_FILL_SOLID;
    raster.CullMode = D3D11_CULL_NONE;
    raster.DepthClipEnable = TRUE;
    if (FAILED(device_->CreateRasterizerState(&raster, &raster_))) {
        error = L"创建双面 RasterizerState 失败。";
        return false;
    }
    raster.CullMode = D3D11_CULL_BACK;
    if (FAILED(device_->CreateRasterizerState(&raster, &rasterCull_))) {
        error = L"创建背面剔除 RasterizerState 失败。";
        return false;
    }
    raster.FillMode = D3D11_FILL_WIREFRAME;
    raster.CullMode = D3D11_CULL_NONE;
    if (FAILED(device_->CreateRasterizerState(&raster, &wireRaster_))) {
        error = L"创建线框 RasterizerState 失败。";
        return false;
    }
    raster.CullMode = D3D11_CULL_BACK;
    if (FAILED(device_->CreateRasterizerState(&raster, &wireRasterCull_))) {
        error = L"创建线框背面剔除 RasterizerState 失败。";
        return false;
    }

    D3D11_DEPTH_STENCIL_DESC depthState{};
    depthState.DepthEnable = TRUE;
    depthState.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    depthState.DepthFunc = D3D11_COMPARISON_LESS;
    if (FAILED(device_->CreateDepthStencilState(&depthState, &depthWriteState_))) {
        error = L"创建 DepthState 失败。";
        return false;
    }
    depthState.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    if (FAILED(device_->CreateDepthStencilState(&depthState, &depthReadState_))) {
        error = L"创建透明 DepthState 失败。";
        return false;
    }

    D3D11_BLEND_DESC blend{};
    blend.RenderTarget[0].BlendEnable = TRUE;
    blend.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    blend.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    blend.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    blend.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    blend.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(device_->CreateBlendState(&blend, &alphaBlendState_))) {
        error = L"创建透明 BlendState 失败。";
        return false;
    }

    for (int filter = 0; filter < 2; ++filter) {
        for (int wrapU = 0; wrapU < 3; ++wrapU) {
            for (int wrapV = 0; wrapV < 3; ++wrapV) {
                D3D11_SAMPLER_DESC sampler{};
                sampler.Filter = filter == 0 ? D3D11_FILTER_ANISOTROPIC : D3D11_FILTER_MIN_MAG_MIP_POINT;
                sampler.AddressU = addressMode(static_cast<TextureWrap>(wrapU));
                sampler.AddressV = addressMode(static_cast<TextureWrap>(wrapV));
                sampler.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
                sampler.MaxAnisotropy = filter == 0 ? 8u : 1u;
                sampler.MaxLOD = D3D11_FLOAT32_MAX;
                const std::size_t index = static_cast<std::size_t>(filter) * 9u +
                    static_cast<std::size_t>(wrapU) * 3u + static_cast<std::size_t>(wrapV);
                if (FAILED(device_->CreateSamplerState(&sampler, &materialSamplers_[index]))) {
                    error = L"创建材质采样器失败。";
                    return false;
                }
            }
        }
    }

    D3D11_SAMPLER_DESC environmentSampler{};
    environmentSampler.Filter = D3D11_FILTER_ANISOTROPIC;
    environmentSampler.AddressU = D3D11_TEXTURE_ADDRESS_WRAP;
    environmentSampler.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    environmentSampler.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    environmentSampler.MaxAnisotropy = 8u;
    environmentSampler.MaxLOD = D3D11_FLOAT32_MAX;
    if (FAILED(device_->CreateSamplerState(&environmentSampler, &environmentSampler_))) {
        error = L"创建环境采样器失败。";
        return false;
    }

    if (!CreateShaders(error)) return false;
    width_ = width;
    height_ = height;
    if (!CreateTargets(width_, height_)) {
        error = L"PreviewCore: failed to create offscreen worker render targets.";
        return false;
    }
    return true;
}

} // namespace qiewer::preview

namespace {

using fasticc::ipc::ErrorCode;
using fasticc::ipc::MessageHeader;
using fasticc::ipc::ResourceLease;
using fasticc::ipc::SurfaceDescriptor;
using fasticc::ipc::UniqueWinHandle;
using namespace fasticc::ipc::model3d;

constexpr unsigned kBootstrapSurfaceEdge = 64u;

bool ReadExact(HANDLE handle, void* data, DWORD bytes) noexcept {
    auto* cursor = static_cast<std::byte*>(data);
    DWORD remaining = bytes;
    while (remaining != 0u) {
        DWORD read = 0u;
        if (!ReadFile(handle, cursor, remaining, &read, nullptr) || read == 0u) return false;
        cursor += read;
        remaining -= read;
    }
    return true;
}

bool WriteExact(HANDLE handle, const void* data, DWORD bytes) noexcept {
    const auto* cursor = static_cast<const std::byte*>(data);
    DWORD remaining = bytes;
    while (remaining != 0u) {
        DWORD written = 0u;
        if (!WriteFile(handle, cursor, remaining, &written, nullptr) || written == 0u) return false;
        cursor += written;
        remaining -= written;
    }
    return true;
}

bool ParseHandle(const wchar_t* text, HANDLE& out) noexcept {
    if (!text || !*text) return false;
    wchar_t* end = nullptr;
    const unsigned long long value = _wcstoui64(text, &end, 10);
    if (!end || *end != L'\0' || value == 0u) return false;
    out = reinterpret_cast<HANDLE>(static_cast<std::uintptr_t>(value));
    return out != INVALID_HANDLE_VALUE;
}

class WorkerServer final {
public:
    WorkerServer(HANDLE commandRead, HANDLE responseWrite, HANDLE parentProcess)
        : commandRead_(commandRead), responseWrite_(responseWrite), parentProcess_(parentProcess) {}

    bool Initialize(std::wstring& error) {
        return session_.InitializeOffscreen(kBootstrapSurfaceEdge, kBootstrapSurfaceEdge, error);
    }

    int Run() {
        for (;;) {
            MessageHeader header{};
            if (!ReadExact(commandRead_, &header, sizeof(header))) return 0;
            const ErrorCode envelopeError = fasticc::ipc::model3d::ValidateHeader(header);
            if (envelopeError != ErrorCode::None) {
                SendError(header, Status::InvalidMessage, L"3D worker: malformed protocol envelope.");
                return 10;
            }
            const MessageType type = ModelType(header);
            if (type == MessageType::Shutdown) return header.payloadSize == 0u ? 0 : 11;
            if (type == MessageType::ReleaseScene) {
                if (header.payloadSize != 0u) {
                    SendError(header, Status::InvalidPayload, L"3D worker: invalid release payload.");
                    return 12;
                }
                ReleaseScene();
                continue;
            }
            if (type == MessageType::LoadModel) {
                if (!HandleLoad(header)) return 20;
                continue;
            }
            if (type == MessageType::Resize) {
                if (!HandleResize(header)) return 25;
                continue;
            }
            if (type == MessageType::ActivateStagedModel) {
                if (!HandleActivate(header)) return 21;
                continue;
            }
            if (type == MessageType::Environment) {
                if (!HandleEnvironment(header)) return 22;
                continue;
            }
            if (type == MessageType::Control) {
                if (!HandleControl(header)) return 23;
                continue;
            }
            SendError(header, Status::InvalidMessage, L"3D worker: unsupported request type.");
            return 24;
        }
    }

private:
    bool HandleLoad(const MessageHeader& header) {
        if (header.payloadSize < sizeof(LoadModelPayload)) {
            return SendError(header, Status::InvalidPayload, L"3D worker: truncated model request.");
        }
        LoadModelPayload payload{};
        if (!ReadExact(commandRead_, &payload, sizeof(payload))) return false;
        if (ValidateLoadPayload(payload, header.payloadSize) != ErrorCode::None) {
            return SendError(header, Status::InvalidPayload, L"3D worker: invalid model request.");
        }
        std::wstring path;
        if (!ReadPath(payload.pathChars, path)) return false;

        const std::uint64_t generation = header.generation.Value();
        if (sharedTexture_ &&
            (sharedDescriptor_.width != payload.width || sharedDescriptor_.height != payload.height)) {
            ReleaseCommittedSurfaceOnly();
        }
        session_.Resize(payload.width, payload.height);
        qiewer::preview::PreparedPreview prepared;
        std::wstring error;
        if (!session_.PrepareAdvanced(
                path, generation, qiewer::preview::AdvancedPreviewMode::Model3D,
                prepared, error, {}, false, qiewer::preview::PreviewShape::Sphere, false)) {
            return SendError(header, Status::LoadFailed, error.empty() ? L"3D worker: model load failed." : error);
        }
        if (payload.stageOnly != 0u) {
            staged_ = std::move(prepared);
            stagedPath_ = path;
            stagedGeneration_ = generation;
            return SendResult(header, Status::Ok, {});
        }

        session_.ClearForNavigation();
        if (!session_.Commit(std::move(prepared), generation, path)) {
            return SendError(header, Status::LoadFailed, L"3D worker: model commit rejected.");
        }
        currentPath_ = path;
        currentGeneration_ = generation;
        ReadSourceSize();
        staged_.reset();
        if (!RenderAndPublish(error)) {
            return SendError(header, Status::RenderFailed, error);
        }
        return SendSurface(header);
    }

    bool HandleActivate(const MessageHeader& header) {
        if (header.payloadSize != 0u) {
            return SendError(header, Status::InvalidPayload, L"3D worker: invalid activate payload.");
        }
        const std::uint64_t generation = header.generation.Value();
        if (!staged_ || stagedGeneration_ != generation || stagedPath_.empty()) {
            return SendError(header, Status::NoStagedModel, L"3D worker: staged model is unavailable or stale.");
        }
        const std::wstring path = stagedPath_;
        session_.ClearForNavigation();
        if (!session_.Commit(std::move(*staged_), generation, path)) {
            staged_.reset();
            return SendError(header, Status::LoadFailed, L"3D worker: staged model commit rejected.");
        }
        staged_.reset();
        stagedPath_.clear();
        stagedGeneration_ = 0u;
        currentPath_ = path;
        currentGeneration_ = generation;
        ReadSourceSize();
        std::wstring error;
        if (!RenderAndPublish(error)) return SendError(header, Status::RenderFailed, error);
        return SendSurface(header);
    }

    bool HandleResize(const MessageHeader& header) {
        if (header.payloadSize != sizeof(ResizePayload)) {
            if (!DiscardExact(header.payloadSize)) return false;
            return SendError(header, Status::InvalidPayload, L"3D worker: invalid resize payload.");
        }
        ResizePayload payload{};
        if (!ReadExact(commandRead_, &payload, sizeof(payload))) return false;
        if (ValidateResizePayload(payload, header.payloadSize) != ErrorCode::None) {
            return SendError(header, Status::InvalidPayload, L"3D worker: invalid resize dimensions.");
        }

        const std::uint64_t generation = header.generation.Value();
        if (currentPath_.empty() || generation != currentGeneration_) {
            // The host owns generation invalidation. A stale resize must not
            // mutate the worker scene or replace the currently usable lease.
            return SendError(header, Status::Cancelled, L"3D worker: resize request is stale.");
        }

        if (sharedTexture_ &&
            (sharedDescriptor_.width != payload.width || sharedDescriptor_.height != payload.height)) {
            // The host keeps its imported old surface alive while it waits for
            // this reply. Releasing our producer references here therefore does
            // not blank the old frame; the new lease is adopted only after the
            // host validates the complete SurfaceReady response.
            ReleaseCommittedSurfaceOnly();
        }
        session_.Resize(payload.width, payload.height);

        std::wstring error;
        if (!RenderAndPublish(error)) {
            return SendError(header, Status::RenderFailed,
                error.empty() ? L"3D worker: resize render failed." : error);
        }
        if (!sharedTexture_ || sharedDescriptor_.width != payload.width ||
            sharedDescriptor_.height != payload.height) {
            return SendError(header, Status::SharedSurfaceFailed,
                L"3D worker: resized shared surface dimensions do not match request.");
        }
        return SendSurface(header);
    }

    bool HandleEnvironment(const MessageHeader& header) {
        if (header.payloadSize < sizeof(EnvironmentPayload)) {
            return SendError(header, Status::InvalidPayload, L"3D worker: truncated environment request.");
        }
        EnvironmentPayload payload{};
        if (!ReadExact(commandRead_, &payload, sizeof(payload))) return false;
        if (ValidateEnvironmentPayload(payload, header.payloadSize) != ErrorCode::None) {
            return SendError(header, Status::InvalidPayload, L"3D worker: invalid environment request.");
        }
        std::wstring path;
        if (!ReadPath(payload.pathChars, path)) return false;
        if (currentPath_.empty() || header.generation.Value() != currentGeneration_) {
            return SendError(header, Status::Cancelled, L"3D worker: environment request is stale.");
        }
        qiewer::preview::PreparedPreview prepared;
        std::wstring error;
        const bool preparedOk = payload.explicitPath != 0u
            ? session_.PrepareEnvironmentFile(currentPath_, path, currentGeneration_, prepared, error)
            : session_.PrepareEnvironment(path, currentGeneration_, prepared, error);
        if (!preparedOk || !session_.Commit(std::move(prepared), currentGeneration_, currentPath_)) {
            return SendError(header, Status::LoadFailed, error.empty() ? L"3D worker: environment load failed." : error);
        }
        hasEnvironment_ = true;
        if (!RenderAndPublish(error)) return SendError(header, Status::RenderFailed, error);
        return SendResult(header, Status::Ok, {});
    }

    bool HandleControl(const MessageHeader& header) {
        if (header.payloadSize != sizeof(ControlPayload)) return false;
        ControlPayload payload{};
        if (!ReadExact(commandRead_, &payload, sizeof(payload))) return false;
        if (ValidateControlPayload(payload, header.payloadSize) != ErrorCode::None) return false;
        if (currentPath_.empty() || header.generation.Value() != currentGeneration_) return true;

        switch (payload.command) {
        case ControlCommand::Fit:
            session_.Execute(qiewer::preview::PreviewCommand::Fit);
            break;
        case ControlCommand::Reset:
            session_.Execute(qiewer::preview::PreviewCommand::Reset);
            break;
        case ControlCommand::ToggleEnvironment:
            session_.Execute(qiewer::preview::PreviewCommand::ToggleEnvironment);
            break;
        case ControlCommand::ToggleWireframe:
            session_.Execute(qiewer::preview::PreviewCommand::ToggleWireframe);
            break;
        case ControlCommand::ToggleSmoothShading:
            session_.Execute(qiewer::preview::PreviewCommand::ToggleSmoothShading);
            break;
        case ControlCommand::Orbit:
            session_.Orbit(payload.x, payload.y);
            break;
        case ControlCommand::Roll:
            session_.Roll(payload.x);
            break;
        case ControlCommand::ResetRoll:
            session_.ResetRoll();
            break;
        case ControlCommand::OrbitLight:
            session_.OrbitLight(payload.x, payload.y);
            break;
        case ControlCommand::Pan:
            session_.Pan(payload.x, payload.y);
            break;
        case ControlCommand::Zoom:
            session_.Zoom(payload.x);
            break;
        case ControlCommand::AdjustFocalLength:
            session_.AdjustFocalLength(payload.x);
            break;
        case ControlCommand::Focus:
            // Focus coordinates are remote-surface pixels. The host maps its
            // actual display area to the current lease before sending them;
            // reject an out-of-date/invalid mapping instead of converting an
            // arbitrary value to an unchecked renderer index.
            if (!std::isfinite(payload.x) || !std::isfinite(payload.y) ||
                payload.x < 0.0f || payload.y < 0.0f ||
                payload.x >= static_cast<float>(sharedDescriptor_.width) ||
                payload.y >= static_cast<float>(sharedDescriptor_.height)) {
                return true;
            }
            session_.FocusAtScreen(static_cast<int>(payload.x), static_cast<int>(payload.y));
            break;
        default:
            return false;
        }
        std::wstring error;
        return RenderAndPublish(error);
    }

    bool ReadPath(std::uint32_t chars, std::wstring& path) {
        if (chars == 0u || chars > kMaxPathChars) return false;
        path.assign(chars, L'\0');
        return ReadExact(commandRead_, path.data(), chars * static_cast<DWORD>(sizeof(wchar_t)));
    }

    bool DiscardExact(std::uint32_t bytes) noexcept {
        std::array<std::byte, 4096u> scratch{};
        while (bytes != 0u) {
            const DWORD chunk = std::min<DWORD>(bytes, static_cast<DWORD>(scratch.size()));
            if (!ReadExact(commandRead_, scratch.data(), chunk)) return false;
            bytes -= chunk;
        }
        return true;
    }

    bool EnsureSharedOutput(std::wstring& error) {
        if (sharedTexture_ && sharedMutex_ && sharedHandle_) return true;
        HANDLE raw = nullptr;
        if (!session_.CreateSharedOutput(sharedTexture_, sharedMutex_, raw, error)) return false;
        sharedHandle_.Reset(raw);
        D3D11_TEXTURE2D_DESC desc{};
        sharedTexture_->GetDesc(&desc);
        sharedDescriptor_ = {};
        sharedDescriptor_.width = desc.Width;
        sharedDescriptor_.height = desc.Height;
        sharedDescriptor_.rowStrideBytes = desc.Width * 4u;
        sharedDescriptor_.byteSize = static_cast<std::uint64_t>(sharedDescriptor_.rowStrideBytes) * desc.Height;
        sharedDescriptor_.pixelFormat = fasticc::ipc::WirePixelFormat::Rgba8Unorm;
        sharedDescriptor_.transport = fasticc::ipc::SurfaceTransport::DxgiSharedNtHandle;
        sharedDescriptor_.handleType = fasticc::ipc::HandleType::DxgiNtHandle;
        ++resourceId_;
        if (resourceId_ == 0u) ++resourceId_;
        lease_ = {};
        lease_.resourceId = resourceId_;
        lease_.byteSize = sharedDescriptor_.byteSize;
        lease_.handleType = fasticc::ipc::HandleType::DxgiNtHandle;
        return true;
    }

    bool RenderAndPublish(std::wstring& error) {
        session_.Render();
        if (!EnsureSharedOutput(error)) return false;
        return session_.PublishSharedOutput(sharedTexture_.Get(), sharedMutex_.Get(), error);
    }

    void ReadSourceSize() {
        std::error_code error;
        const auto bytes = std::filesystem::file_size(currentPath_, error);
        sourceBytes_ = error ? 0u : bytes;
    }

    bool SendSurface(const MessageHeader& request) {
        if (!sharedHandle_ || !parentProcess_ ||
            fasticc::ipc::ValidateSurfaceDescriptor(sharedDescriptor_) != ErrorCode::None) {
            return SendError(request, Status::SharedSurfaceFailed, L"3D worker: shared surface is invalid.");
        }
        HANDLE parentHandle = nullptr;
        if (!DuplicateHandle(
                GetCurrentProcess(), sharedHandle_.Get(), parentProcess_, &parentHandle,
                0u, FALSE, DUPLICATE_SAME_ACCESS) || !parentHandle) {
            return SendError(request, Status::HandleTransferFailed, L"3D worker: shared handle transfer failed.");
        }
        ++leaseId_;
        if (leaseId_ == 0u) ++leaseId_;
        lease_.leaseId = leaseId_;
        lease_.handleValue = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(parentHandle));
        SurfaceReadyPayload payload{};
        payload.surface = sharedDescriptor_;
        payload.lease = lease_;
        const auto sourceFaces = session_.Renderer().SourceModelFaces();
        payload.triangleCount = sourceFaces.triangles;
        payload.quadCount = sourceFaces.quads;
        payload.ngonCount = sourceFaces.ngons;
        payload.sourceBytes = sourceBytes_;
        MessageHeader response{};
        response.version = kModelProtocolVersion;
        response.type = WireType(MessageType::SurfaceReady);
        response.payloadSize = sizeof(payload);
        response.requestId = request.requestId;
        response.generation = request.generation;
        response.resourceId = lease_.resourceId;
        if (WriteExact(responseWrite_, &response, sizeof(response)) &&
            WriteExact(responseWrite_, &payload, sizeof(payload))) {
            return true;
        }

        // The duplicated handle lives in the parent process. If the response did
        // not arrive, close that remote duplicate explicitly so a broken pipe
        // cannot strand a resource lease in Qiewer.
        HANDLE localDuplicate = nullptr;
        if (DuplicateHandle(
                parentProcess_, parentHandle, GetCurrentProcess(), &localDuplicate,
                0u, FALSE, DUPLICATE_SAME_ACCESS | DUPLICATE_CLOSE_SOURCE)) {
            if (localDuplicate) CloseHandle(localDuplicate);
        }
        return false;
    }

    bool SendResult(const MessageHeader& request, Status status, const std::wstring& message) {
        return SendTextResponse(request, status == Status::Ok ? MessageType::Result : MessageType::Error, status, message);
    }

    bool SendError(const MessageHeader& request, Status status, const std::wstring& message) {
        return SendTextResponse(request, MessageType::Error, status, message);
    }

    bool SendTextResponse(
        const MessageHeader& request,
        MessageType type,
        Status status,
        const std::wstring& rawMessage) {
        const std::wstring message = rawMessage.substr(0u, kMaxErrorChars);
        ResultPayload payload{};
        payload.status = status;
        payload.messageChars = static_cast<std::uint32_t>(message.size());
        const std::uint32_t messageBytes = payload.messageChars * static_cast<std::uint32_t>(sizeof(wchar_t));
        MessageHeader response{};
        response.version = kModelProtocolVersion;
        response.type = WireType(type);
        response.payloadSize = sizeof(payload) + messageBytes;
        response.requestId = request.requestId;
        response.generation = request.generation;
        response.resourceId = request.resourceId;
        if (!WriteExact(responseWrite_, &response, sizeof(response)) ||
            !WriteExact(responseWrite_, &payload, sizeof(payload))) {
            return false;
        }
        return messageBytes == 0u || WriteExact(responseWrite_, message.data(), messageBytes);
    }

    void ReleaseCommittedSurfaceOnly() noexcept {
    // The worker reuses one D3D11 device/context across scene generations.
    // Synchronously retire context bindings and complete pending GPU work
    // before dropping shared-surface and scene references, ensuring the
    // driver and DXGI runtime reclaim allocations without memory growth.
    session_.RetireGpuPipeline();
        sharedHandle_.Reset();
        sharedMutex_.Reset();
        sharedTexture_.Reset();
        sharedDescriptor_ = {};
        lease_ = {};
        hasEnvironment_ = false;
        session_.RetireGpuPipeline();
    }

    void ReleaseScene() noexcept {
        staged_.reset();
        stagedPath_.clear();
        stagedGeneration_ = 0u;
        session_.ClearForNavigation();
        currentPath_.clear();
        currentGeneration_ = 0u;
        sourceBytes_ = 0u;
        lease_.handleValue = 0u;
        hasEnvironment_ = false;
        session_.RetireGpuPipeline();
        HeapCompact(GetProcessHeap(), 0);
    }

    HANDLE commandRead_ = nullptr;
    HANDLE responseWrite_ = nullptr;
    HANDLE parentProcess_ = nullptr;
    qiewer::preview::PreviewSession session_{};
    std::optional<qiewer::preview::PreparedPreview> staged_{};
    std::wstring stagedPath_;
    std::uint64_t stagedGeneration_ = 0u;
    std::wstring currentPath_;
    std::uint64_t currentGeneration_ = 0u;
    std::uint64_t sourceBytes_ = 0u;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> sharedTexture_;
    Microsoft::WRL::ComPtr<IDXGIKeyedMutex> sharedMutex_;
    UniqueWinHandle sharedHandle_{};
    SurfaceDescriptor sharedDescriptor_{};
    ResourceLease lease_{};
    std::uint64_t resourceId_ = 0u;
    std::uint64_t leaseId_ = 0u;
    bool hasEnvironment_ = false;
};

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 5 || !argv[1] || std::wcscmp(argv[1], L"--qiewer-model-worker") != 0) return 2;
    HANDLE commandRead = nullptr;
    HANDLE responseWrite = nullptr;
    HANDLE parentProcess = nullptr;
    if (!ParseHandle(argv[2], commandRead) || !ParseHandle(argv[3], responseWrite) ||
        !ParseHandle(argv[4], parentProcess)) {
        return 3;
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    WorkerServer server(commandRead, responseWrite, parentProcess);
    std::wstring error;
    const bool initialized = server.Initialize(error);
    const int result = initialized ? server.Run() : 4;
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}
