#include <Windows.h>

#include <qiewer_preview/preview_session.h>

#include "ipc/model_worker_protocol.h"
#include "ipc/shared_surface_win.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace qiewer::preview {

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

    Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
    Microsoft::WRL::ComPtr<IDXGIAdapter> adapter;
    Microsoft::WRL::ComPtr<IDXGIFactory2> factory;
    Microsoft::WRL::ComPtr<IDXGISwapChain1> compositionSwap;
    if (FAILED(device_.As(&dxgiDevice)) || !dxgiDevice ||
        FAILED(dxgiDevice->GetAdapter(&adapter)) || !adapter ||
        FAILED(adapter->GetParent(IID_PPV_ARGS(&factory))) || !factory) {
        error = L"PreviewCore: failed to resolve DXGI factory for offscreen worker.";
        return false;
    }
    width = std::max(1u, width);
    height = std::max(1u, height);
    DXGI_SWAP_CHAIN_DESC1 swapDesc{};
    swapDesc.Width = width;
    swapDesc.Height = height;
    swapDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    swapDesc.SampleDesc.Count = 1u;
    swapDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    swapDesc.BufferCount = 2u;
    swapDesc.Scaling = DXGI_SCALING_STRETCH;
    swapDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    swapDesc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
    if (FAILED(factory->CreateSwapChainForComposition(
            device_.Get(), &swapDesc, nullptr, &compositionSwap)) || !compositionSwap ||
        FAILED(compositionSwap.As(&swap_)) || !swap_) {
        error = L"PreviewCore: failed to create windowless DXGI composition swap chain.";
        return false;
    }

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

        ReleaseCommittedSurfaceOnly();
        session_.ClearForNavigation();
        if (!session_.Commit(std::move(prepared), generation, path)) {
            return SendError(header, Status::LoadFailed, L"3D worker: model commit rejected.");
        }
        currentPath_ = path;
        currentGeneration_ = generation;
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
        ReleaseCommittedSurfaceOnly();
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
        std::wstring error;
        if (!RenderAndPublish(error)) return SendError(header, Status::RenderFailed, error);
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
        case ControlCommand::Orbit:
            session_.Orbit(payload.x, payload.y);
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
        case ControlCommand::Focus:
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
        ++leaseId_;
        if (leaseId_ == 0u) ++leaseId_;
        lease_ = {};
        lease_.resourceId = resourceId_;
        lease_.leaseId = leaseId_;
        lease_.byteSize = sharedDescriptor_.byteSize;
        lease_.handleType = fasticc::ipc::HandleType::DxgiNtHandle;
        return true;
    }

    bool RenderAndPublish(std::wstring& error) {
        session_.Render();
        if (!EnsureSharedOutput(error)) return false;
        return session_.PublishSharedOutput(sharedTexture_.Get(), sharedMutex_.Get(), error);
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
        lease_.handleValue = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(parentHandle));
        SurfaceReadyPayload payload{};
        payload.surface = sharedDescriptor_;
        payload.lease = lease_;
        MessageHeader response{};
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
        sharedHandle_.Reset();
        sharedMutex_.Reset();
        sharedTexture_.Reset();
        sharedDescriptor_ = {};
        lease_ = {};
        hasEnvironment_ = false;
    }

    void ReleaseScene() noexcept {
        staged_.reset();
        stagedPath_.clear();
        stagedGeneration_ = 0u;
        session_.ClearForNavigation();
        currentPath_.clear();
        currentGeneration_ = 0u;
        ReleaseCommittedSurfaceOnly();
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
