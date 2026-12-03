#include <Windows.h>

#include <qiewer_preview/asset_loaders.h>
#include <qiewer_preview/optimize/model_exporter.h>
#include <qiewer_preview/optimize/model_optimize_pipeline.h>
#include <qiewer_preview/preview_session.h>

#include "ipc/model_worker_protocol.h"
#include "ipc/overlapped_pipe_win.h"
#include "ipc/shared_surface_win.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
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
    bool usedWarp = false;
    HRESULT hr = createDevice(D3D_DRIVER_TYPE_HARDWARE, levels, 2u);
    if (hr == E_INVALIDARG) hr = createDevice(D3D_DRIVER_TYPE_HARDWARE, level11Only, 1u);
    if (FAILED(hr)) {
        usedWarp = true;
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

    if (!InitializeCommonStates(usedWarp, error)) return false;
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
constexpr DWORD kWorkerIdleTimeoutMs = 45000u;
constexpr DWORD kWorkerIoTimeoutMs = 30000u;

bool ReadExact(HANDLE pipe, void* data, DWORD bytes, DWORD timeoutMs = kWorkerIoTimeoutMs,
               fasticc::ipc::pipe::IoStatus* outStatus = nullptr) noexcept {
    const auto status = fasticc::ipc::pipe::ReadExactOverlapped(pipe, data, bytes, timeoutMs);
    if (outStatus) *outStatus = status;
    return status == fasticc::ipc::pipe::IoStatus::Ok;
}

bool WriteExact(HANDLE pipe, const void* data, DWORD bytes, DWORD timeoutMs = kWorkerIoTimeoutMs) noexcept {
    return fasticc::ipc::pipe::WriteExactOverlapped(pipe, data, bytes, timeoutMs) ==
        fasticc::ipc::pipe::IoStatus::Ok;
}

class WorkerServer final {
public:
    explicit WorkerServer(UniqueWinHandle pipe, bool browse2dOnly = false)
        : pipe_(std::move(pipe)), browse2dOnly_(browse2dOnly) {}

    bool Initialize(std::wstring& error) {
        if (browse2dOnly_) {
            return true;
        }
        return session_.InitializeOffscreen(kBootstrapSurfaceEdge, kBootstrapSurfaceEdge, error);
    }

    int Run() {
        for (;;) {
            MessageHeader header{};
            const bool idle = currentPath_.empty() && !staged_.has_value() && !browse2dSurface_.IsValid();
            const DWORD headerTimeout = idle ? kWorkerIdleTimeoutMs : INFINITE;
            fasticc::ipc::pipe::IoStatus readStatus = fasticc::ipc::pipe::IoStatus::Error;
            if (!ReadExact(pipe_.Get(), &header, sizeof(header), headerTimeout, &readStatus)) {
                return 0;
            }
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
            if (type == MessageType::DecodeBrowse2D) {
                if (!HandleDecodeBrowse2D(header)) return 26;
                continue;
            }
            if (type == MessageType::ReleaseBrowse2DResource) {
                if (!HandleReleaseBrowse2DResource(header)) return 27;
                continue;
            }
            if (browse2dOnly_ &&
                (type == MessageType::LoadModel || type == MessageType::Resize ||
                 type == MessageType::ActivateStagedModel || type == MessageType::Environment ||
                 type == MessageType::Control || type == MessageType::OptimizeModel ||
                 type == MessageType::SwitchModelVariant || type == MessageType::ExportOptimizedModel ||
                 type == MessageType::SetModelMaterialPreset)) {
                if (header.payloadSize > 0u) {
                    std::vector<std::uint8_t> drain(header.payloadSize);
                    if (!ReadExact(pipe_.Get(), drain.data(), header.payloadSize)) {
                        return 28;
                    }
                }
                if (!SendError(
                        header,
                        Status::InvalidMessage,
                        L"3D worker: 3D requests are disabled in browse2d-only mode.")) {
                    return 28;
                }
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
            if (type == MessageType::SetModelMaterialPreset) {
                if (!HandleModelMaterialPreset(header)) return 32;
                continue;
            }
            if (type == MessageType::OptimizeModel) {
                if (!HandleOptimizeModel(header)) return 29;
                continue;
            }
            if (type == MessageType::SwitchModelVariant) {
                if (!HandleSwitchModelVariant(header)) return 30;
                continue;
            }
            if (type == MessageType::ExportOptimizedModel) {
                if (!HandleExportOptimizedModel(header)) return 31;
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
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        if (ValidateLoadPayload(payload, header.payloadSize) != ErrorCode::None) {
            return SendError(header, Status::InvalidPayload, L"3D worker: invalid model request.");
        }
        std::wstring path;
        if (!ReadPath(payload.pathChars, path)) return false;

        const std::uint64_t generation = header.generation.Value();
        if (sharedTexture_ &&
            (generation != currentGeneration_ || path != currentPath_ ||
             sharedDescriptor_.width != payload.width || sharedDescriptor_.height != payload.height)) {
            // The old host lease retains its last complete frame. A new scene
            // needs a fresh producer even at the same size: a retired material
            // or interaction frame may still hold the old mutex at key=1.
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

        const auto texSum = prepared.textureSummary;
        session_.ClearForNavigation();
        if (!session_.Commit(std::move(prepared), generation, path)) {
            return SendError(header, Status::LoadFailed, L"3D worker: model commit rejected.");
        }
        currentPath_ = path;
        currentGeneration_ = generation;
        originalTextureSummary_ = texSum;
        const auto sf = session_.Renderer().SourceModelFaces();
        originalTriangleCount_ = sf.triangles + sf.quads * 2u;
        optimizedResult_.reset();
        activeVariant_ = 0u;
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
        const auto texSum = staged_->textureSummary;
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
        originalTextureSummary_ = texSum;
        const auto sf = session_.Renderer().SourceModelFaces();
        originalTriangleCount_ = sf.triangles + sf.quads * 2u;
        optimizedResult_.reset();
        activeVariant_ = 0u;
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
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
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
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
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

    bool HandleModelMaterialPreset(const MessageHeader& header) {
        if (header.payloadSize != sizeof(ModelMaterialPresetPayload)) return false;
        ModelMaterialPresetPayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        if (payload.preset > 6u || payload.reserved[0] || payload.reserved[1] || payload.reserved[2])
            return SendError(header, Status::InvalidPayload, L"Invalid model material preset.");
        if (currentPath_.empty() || header.generation.Value() != currentGeneration_)
            return SendError(header, Status::Cancelled, L"Model material request is no longer current.");
        const auto prior = session_.ModelMaterialPreview();
        if (!session_.SetModelMaterialPreview(static_cast<qiewer::preview::ModelMaterialPreset>(payload.preset)))
            return SendError(header, Status::InvalidPayload, L"Model material is unavailable.");
        std::wstring error;
        if (!RenderAndPublish(error)) {
            session_.SetModelMaterialPreview(prior);
            return SendError(header, Status::RenderFailed, error);
        }
        return SendSurface(header);
    }

    bool HandleControl(const MessageHeader& header) {
        if (header.payloadSize != sizeof(ControlPayload)) return false;
        ControlPayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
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

    static qiewer::preview::optimize::ModelOptimizeOptions UnpackOptimizeOptions(
        const OptimizeModelPayload& p) noexcept {
        qiewer::preview::optimize::ModelOptimizeOptions o{};
        o.enableCleanup = (p.cleanupFlags & (1u << 0u)) != 0u;
        o.weldVertices = (p.cleanupFlags & (1u << 1u)) != 0u;
        o.cleanDegenerate = (p.cleanupFlags & (1u << 2u)) != 0u;
        o.unifyNormals = (p.cleanupFlags & (1u << 3u)) != 0u;
        o.fillSmallHoles = (p.cleanupFlags & (1u << 4u)) != 0u;
        o.removeTinyIslands = (p.cleanupFlags & (1u << 5u)) != 0u;
        o.taubinSmooth = (p.cleanupFlags & (1u << 6u)) != 0u;
        o.taubinIterations = p.taubinIterations;

        o.enableRetopo = (p.retopoFlags & (1u << 0u)) != 0u;
        o.useRatio = (p.retopoFlags & (1u << 1u)) != 0u;
        o.preserveSharpEdges = (p.retopoFlags & (1u << 2u)) != 0u;
        o.preserveBorders = (p.retopoFlags & (1u << 3u)) != 0u;
        o.targetTriangles = p.targetTriangles;
        o.targetRatio = p.targetRatio;
        o.sharpAngleDeg = p.sharpAngleDeg;
        o.faceType = static_cast<qiewer::preview::optimize::OptimizeFaceType>(p.faceType);
        o.symmetryAxis = static_cast<qiewer::preview::optimize::OptimizeSymmetryAxis>(p.symmetryAxis);
        o.symmetryCenter = static_cast<qiewer::preview::optimize::OptimizeSymmetryCenter>(p.symmetryCenter);

        o.enableBake = (p.bakeFlags & (1u << 0u)) != 0u;
        o.bakeBaseColor = (p.bakeFlags & (1u << 1u)) != 0u;
        o.bakeMetallicRoughness = (p.bakeFlags & (1u << 2u)) != 0u;
        o.bakeNormal = (p.bakeFlags & (1u << 3u)) != 0u;
        o.bakeAo = (p.bakeFlags & (1u << 4u)) != 0u;
        o.bakeOpacity = (p.bakeFlags & (1u << 5u)) != 0u;
        o.antiBleedNormalFilter = (p.bakeFlags & (1u << 6u)) != 0u;
        o.uvStrategy = static_cast<qiewer::preview::optimize::OptimizeUvStrategy>(p.uvStrategy);
        o.targetTextureSize = p.targetTextureSize;
        o.edgePaddingPx = p.edgePaddingPx;
        return o;
    }

    bool HandleOptimizeModel(const MessageHeader& header) {
        if (header.payloadSize != sizeof(OptimizeModelPayload)) {
            if (!DiscardExact(header.payloadSize)) return false;
            return SendError(header, Status::InvalidPayload, L"3D worker: invalid optimize payload.");
        }
        OptimizeModelPayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        if (ValidateOptimizePayload(payload, header.payloadSize) != ErrorCode::None) {
            return SendError(header, Status::InvalidPayload, L"3D worker: invalid optimize options.");
        }
        const std::uint64_t generation = header.generation.Value();
        if (currentPath_.empty() || generation != currentGeneration_) {
            return SendError(header, Status::Cancelled, L"3D worker: optimize request is stale.");
        }

        qiewer::preview::ModelData sourceModel{};
        std::wstring error;
        if (!qiewer::preview::LoadModelAsset(currentPath_, sourceModel, error)) {
            return SendError(header, Status::LoadFailed, error.empty() ? L"3D worker: failed to load source model." : error);
        }
        originalTextureSummary_ = qiewer::preview::optimize::AnalyzeModelTextures(sourceModel);
        originalTriangleCount_ = static_cast<std::uint64_t>(sourceModel.indices.size() / 3u);

        const auto opt = UnpackOptimizeOptions(payload);
        qiewer::preview::optimize::OptimizedModelResult optResult{};
        if (!qiewer::preview::optimize::RunModelOptimizePipeline(sourceModel, opt, optResult, error)) {
            return SendError(header, Status::InternalError, error.empty() ? L"3D worker: optimization failed." : error);
        }

        qiewer::preview::PreparedPreview prepared;
        if (!session_.PrepareModelFromData(*optResult.model, generation, currentPath_, prepared, error) ||
            !session_.ReplaceModelPreservingView(std::move(prepared), generation, currentPath_)) {
            return SendError(header, Status::RenderFailed, error.empty() ? L"3D worker: failed to upload optimized model." : error);
        }

        optimizedResult_ = std::move(optResult);
        activeVariant_ = 1u;
        if (!RenderAndPublish(error)) {
            return SendError(header, Status::RenderFailed, error);
        }
        return SendSurface(header);
    }

    bool HandleSwitchModelVariant(const MessageHeader& header) {
        if (header.payloadSize != sizeof(SwitchModelVariantPayload)) {
            if (!DiscardExact(header.payloadSize)) return false;
            return SendError(header, Status::InvalidPayload, L"3D worker: invalid variant payload.");
        }
        SwitchModelVariantPayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        if (ValidateSwitchVariantPayload(payload, header.payloadSize) != ErrorCode::None) {
            return SendError(header, Status::InvalidPayload, L"3D worker: invalid variant selection.");
        }
        const std::uint64_t generation = header.generation.Value();
        if (currentPath_.empty() || generation != currentGeneration_) {
            return SendError(header, Status::Cancelled, L"3D worker: variant switch is stale.");
        }

        std::wstring error;
        qiewer::preview::PreparedPreview prepared;
        if (payload.variant == 1u) {
            if (!optimizedResult_ || !optimizedResult_->model) {
                return SendError(header, Status::NoStagedModel, L"3D worker: no optimized model available.");
            }
            if (!session_.PrepareModelFromData(*optimizedResult_->model, generation, currentPath_, prepared, error) ||
                !session_.ReplaceModelPreservingView(std::move(prepared), generation, currentPath_)) {
                return SendError(header, Status::RenderFailed, error);
            }
            activeVariant_ = 1u;
        } else {
            if (!session_.PrepareAdvanced(
                    currentPath_, generation, qiewer::preview::AdvancedPreviewMode::Model3D,
                    prepared, error, {}, false, qiewer::preview::PreviewShape::Sphere, false) ||
                !session_.ReplaceModelPreservingView(std::move(prepared), generation, currentPath_)) {
                return SendError(header, Status::LoadFailed, error);
            }
            activeVariant_ = 0u;
        }
        if (!RenderAndPublish(error)) {
            return SendError(header, Status::RenderFailed, error);
        }
        return SendSurface(header);
    }

    bool HandleExportOptimizedModel(const MessageHeader& header) {
        if (header.payloadSize < sizeof(ExportOptimizedModelPayload)) {
            if (!DiscardExact(header.payloadSize)) return false;
            return SendError(header, Status::InvalidPayload, L"3D worker: truncated export payload.");
        }
        ExportOptimizedModelPayload payload{};
        if (!ReadExact(pipe_.Get(), &payload, sizeof(payload))) return false;
        if (ValidateExportOptimizedPayload(payload, header.payloadSize) != ErrorCode::None) {
            const std::uint32_t rem = header.payloadSize - static_cast<std::uint32_t>(sizeof(payload));
            if (rem > 0u && !DiscardExact(rem)) return false;
            return SendError(header, Status::InvalidPayload, L"3D worker: invalid export payload.");
        }
        std::wstring path;
        if (!ReadPath(payload.pathChars, path)) return false;
        const std::uint64_t generation = header.generation.Value();
        if (currentPath_.empty() || generation != currentGeneration_) {
            return SendError(header, Status::Cancelled, L"3D worker: export request is stale.");
        }
        if (!optimizedResult_ || !optimizedResult_->model) {
            return SendError(header, Status::NoStagedModel, L"3D worker: no optimized model to export.");
        }
        std::wstring error;
        const auto fmt = static_cast<qiewer::preview::optimize::ModelExportFormat>(payload.format);
        if (!qiewer::preview::optimize::ExportModelToFile(
                *optimizedResult_->model, &optimizedResult_->quadFaces, &optimizedResult_->triFaces,
                path, fmt, error)) {
            return SendError(header, Status::InternalError, error.empty() ? L"3D worker: model export failed." : error);
        }
        return SendResult(header, Status::Ok, {});
    }

    bool ReadPath(std::uint32_t chars, std::wstring& path) {
        if (chars == 0u || chars > kMaxPathChars) return false;
        path.assign(chars, L'\0');
        return ReadExact(pipe_.Get(), path.data(), chars * static_cast<DWORD>(sizeof(wchar_t)));
    }

    bool DiscardExact(std::uint32_t bytes) noexcept {
        std::array<std::byte, 4096u> scratch{};
        while (bytes != 0u) {
            const DWORD chunk = std::min<DWORD>(bytes, static_cast<DWORD>(scratch.size()));
            if (!ReadExact(pipe_.Get(), scratch.data(), chunk)) return false;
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
        if (!sharedHandle_ ||
            fasticc::ipc::ValidateSurfaceDescriptor(sharedDescriptor_) != ErrorCode::None) {
            return SendError(request, Status::SharedSurfaceFailed, L"3D worker: shared surface is invalid.");
        }
        // Protocol v1.3 pull model: keep sharedHandle_ worker-owned and transmit
        // only the local numeric handle value. The parent validates the complete
        // reply before pulling via DuplicateHandle(workerProcess, ...).
        ++leaseId_;
        if (leaseId_ == 0u) ++leaseId_;
        lease_.leaseId = leaseId_;
        lease_.handleValue = static_cast<std::uint64_t>(reinterpret_cast<std::uintptr_t>(sharedHandle_.Get()));
        SurfaceReadyPayload payload{};
        payload.surface = sharedDescriptor_;
        payload.lease = lease_;
        const auto sourceFaces = session_.Renderer().SourceModelFaces();
        payload.triangleCount = sourceFaces.triangles;
        payload.quadCount = sourceFaces.quads;
        payload.ngonCount = sourceFaces.ngons;
        payload.sourceBytes = sourceBytes_;
        payload.originalTriangleCount = originalTriangleCount_;
        payload.maxTextureEdge = originalTextureSummary_.maxTextureEdge;
        payload.materialCount = originalTextureSummary_.materialCount;
        payload.hasAnyTexture = originalTextureSummary_.hasAnyTexture;
        payload.textureChannelMask = originalTextureSummary_.channelMask;
        payload.hasAlphaMaterial = originalTextureSummary_.hasAlphaMaterial;
        payload.activeVariant = activeVariant_;
        payload.hasOptimizedVariant = (optimizedResult_ && optimizedResult_->model) ? 1u : 0u;
        payload.hasOriginalMaterial = session_.HasOriginalModelMaterial() ? 1u : 0u;
        payload.materialPreset = static_cast<std::uint8_t>(session_.ModelMaterialPreview());
        if (optimizedResult_) {
            payload.uvChartCount = optimizedResult_->stats.uvChartCount;
            payload.bakedTextureEdge = optimizedResult_->stats.bakedTextureWidth;
            payload.skippedUvAndBake = optimizedResult_->stats.skippedUvAndBake ? 1u : 0u;
        }
        MessageHeader response{};
        response.version = kModelProtocolVersion;
        response.type = WireType(MessageType::SurfaceReady);
        response.payloadSize = sizeof(payload);
        response.requestId = request.requestId;
        response.generation = request.generation;
        response.resourceId = lease_.resourceId;
        return WriteExact(pipe_.Get(), &response, sizeof(response)) &&
               WriteExact(pipe_.Get(), &payload, sizeof(payload));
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
        if (!WriteExact(pipe_.Get(), &response, sizeof(response)) ||
            !WriteExact(pipe_.Get(), &payload, sizeof(payload))) {
            return false;
        }
        return messageBytes == 0u || WriteExact(pipe_.Get(), message.data(), messageBytes);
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
        originalTextureSummary_ = {};
        originalTriangleCount_ = 0u;
        optimizedResult_.reset();
        activeVariant_ = 0u;
        lease_.handleValue = 0u;
        browse2dSurface_.Reset();
        browse2dLease_ = {};
        hasEnvironment_ = false;
        session_.RetireGpuPipeline();
        HeapCompact(GetProcessHeap(), 0);
    }

    bool HandleDecodeBrowse2D(const MessageHeader& header) {
        if (header.payloadSize < sizeof(DecodeBrowse2DPayload) ||
            header.payloadSize > fasticc::ipc::kMaxControlPayloadBytes) {
            return SendError(header, Status::InvalidPayload, L"3D worker: truncated 2D decode request.");
        }
        DecodeBrowse2DPayload req{};
        if (!ReadExact(pipe_.Get(), &req, sizeof(req))) return false;
        const std::uint32_t pathBytes = header.payloadSize - static_cast<std::uint32_t>(sizeof(req));
        if (ValidateDecodeBrowse2DPayload(req, header.payloadSize) != ErrorCode::None) {
            std::vector<std::uint8_t> drain(pathBytes);
            if (pathBytes && !ReadExact(pipe_.Get(), drain.data(), pathBytes)) return false;
            return SendError(header, Status::InvalidPayload, L"3D worker: invalid 2D decode request.");
        }
        std::wstring path(req.pathChars, L'\0');
        if (pathBytes && !ReadExact(pipe_.Get(), path.data(), pathBytes)) return false;

        browse2dSurface_.Reset();
        browse2dLease_ = {};

        qiewer::preview::Browse2DCpuPayload cpuPayload;
        std::uint32_t sourceWidth = 0u;
        std::uint32_t sourceHeight = 0u;
        std::wstring error;
        const bool ok = req.bounded != 0u
            ? session_.DecodeBrowse2DBounded(path, req.maximumEdge, cpuPayload, sourceWidth, sourceHeight, error)
            : session_.DecodeBrowse2D(path, cpuPayload, error);
        if (!ok || cpuPayload.empty()) {
            return SendError(
                header,
                Status::LoadFailed,
                error.empty() ? L"3D worker: 2D browse decode failed." : error);
        }

        Browse2DPayloadKind kind = Browse2DPayloadKind::HdrHalfRgba;
        const void* srcData = nullptr;
        std::uint64_t byteCount64 = 0u;
        std::uint32_t width = 0u;
        std::uint32_t height = 0u;
        std::uint8_t explicitEquirect = 0u;
        std::uint8_t suggestedEquirect = 0u;
        if (cpuPayload.kind == qiewer::preview::Browse2DCpuPayload::Kind::Hdr && cpuPayload.hdr) {
            kind = Browse2DPayloadKind::HdrHalfRgba;
            srcData = cpuPayload.hdr->rgba16.data();
            byteCount64 = static_cast<std::uint64_t>(cpuPayload.hdr->rgba16.size()) * sizeof(std::uint16_t);
            width = static_cast<std::uint32_t>(cpuPayload.hdr->width);
            height = static_cast<std::uint32_t>(cpuPayload.hdr->height);
            if (req.bounded == 0u) {
                sourceWidth = width;
                sourceHeight = height;
            }
            explicitEquirect = cpuPayload.hdr->explicitEquirectangular ? 1u : 0u;
            suggestedEquirect = cpuPayload.hdr->suggestedEquirectangular ? 1u : 0u;
        } else if (cpuPayload.kind == qiewer::preview::Browse2DCpuPayload::Kind::Texture && cpuPayload.texture) {
            const auto& tex = *cpuPayload.texture;
            if (tex.storage == qiewer::preview::TextureStorage::Dds) {
                kind = Browse2DPayloadKind::TextureDdsEncoded;
                srcData = tex.encoded.data();
                byteCount64 = static_cast<std::uint64_t>(tex.encoded.size());
            } else {
                kind = Browse2DPayloadKind::TextureRgba8;
                srcData = tex.rgba8.data();
                byteCount64 = static_cast<std::uint64_t>(tex.rgba8.size());
            }
            width = static_cast<std::uint32_t>(tex.width);
            height = static_cast<std::uint32_t>(tex.height);
            sourceWidth = width;
            sourceHeight = height;
        } else {
            return SendError(header, Status::LoadFailed, L"3D worker: unsupported 2D browse payload.");
        }

        if (!srcData || byteCount64 == 0u || byteCount64 > kMaxBrowse2DPayloadBytes ||
            byteCount64 > static_cast<std::uint64_t>((std::numeric_limits<std::uint32_t>::max)())) {
            return SendError(
                header,
                Status::SharedSurfaceFailed,
                L"3D worker: 2D decode payload exceeds shared-memory limit.");
        }

        fasticc::ipc::CpuSharedSurface surface = fasticc::ipc::CpuSharedSurface::Create(byteCount64, false);
        if (!surface.IsValid()) {
            return SendError(header, Status::SharedSurfaceFailed, L"3D worker: failed to allocate 2D shared buffer.");
        }
        std::memcpy(surface.Data(), srcData, static_cast<std::size_t>(byteCount64));

        ++resourceId_;
        if (resourceId_ == 0u) ++resourceId_;
        ++leaseId_;
        if (leaseId_ == 0u) ++leaseId_;
        browse2dSurface_ = std::move(surface);
        browse2dLease_ = browse2dSurface_.Lease(resourceId_, leaseId_);

        DecodeBrowse2DReadyPayload payload{};
        payload.lease = browse2dLease_;
        payload.kind = kind;
        payload.width = width;
        payload.height = height;
        payload.sourceWidth = sourceWidth;
        payload.sourceHeight = sourceHeight;
        payload.dataBytes = static_cast<std::uint32_t>(byteCount64);
        payload.explicitEquirectangular = explicitEquirect;
        payload.suggestedEquirectangular = suggestedEquirect;
        const std::size_t labelCopy = (std::min)(cpuPayload.formatLabel.size(), std::size_t{31u});
        if (labelCopy > 0u) {
            std::memcpy(payload.formatLabel, cpuPayload.formatLabel.data(), labelCopy * sizeof(wchar_t));
        }

        MessageHeader response{};
        response.version = kModelProtocolVersion;
        response.type = WireType(MessageType::DecodeBrowse2DReady);
        response.payloadSize = sizeof(payload);
        response.requestId = header.requestId;
        response.generation = header.generation;
        response.resourceId = browse2dLease_.resourceId;
        return WriteExact(pipe_.Get(), &response, sizeof(response)) &&
               WriteExact(pipe_.Get(), &payload, sizeof(payload));
    }

    bool HandleReleaseBrowse2DResource(const MessageHeader& header) {
        if (header.payloadSize != sizeof(ReleaseBrowse2DResourcePayload)) return false;
        ReleaseBrowse2DResourcePayload req{};
        if (!ReadExact(pipe_.Get(), &req, sizeof(req))) return false;
        if (browse2dSurface_.IsValid() &&
            req.resourceId == browse2dLease_.resourceId &&
            req.leaseId == browse2dLease_.leaseId) {
            browse2dSurface_.Reset();
            browse2dLease_ = {};
        }
        return true;
    }

    UniqueWinHandle pipe_{};
    bool browse2dOnly_ = false;
    qiewer::preview::PreviewSession session_{};
    std::optional<qiewer::preview::PreparedPreview> staged_{};
    std::wstring stagedPath_;
    std::uint64_t stagedGeneration_ = 0u;
    std::wstring currentPath_;
    std::uint64_t currentGeneration_ = 0u;
    std::uint64_t sourceBytes_ = 0u;
    qiewer::preview::optimize::ModelTextureSummary originalTextureSummary_{};
    std::uint64_t originalTriangleCount_ = 0u;
    std::optional<qiewer::preview::optimize::OptimizedModelResult> optimizedResult_{};
    std::uint8_t activeVariant_ = 0u;
    Microsoft::WRL::ComPtr<ID3D11Texture2D> sharedTexture_;
    Microsoft::WRL::ComPtr<IDXGIKeyedMutex> sharedMutex_;
    UniqueWinHandle sharedHandle_{};
    SurfaceDescriptor sharedDescriptor_{};
    ResourceLease lease_{};
    fasticc::ipc::CpuSharedSurface browse2dSurface_{};
    ResourceLease browse2dLease_{};
    std::uint64_t resourceId_ = 0u;
    std::uint64_t leaseId_ = 0u;
    bool hasEnvironment_ = false;
};

} // namespace

int wmain(int argc, wchar_t** argv) {
    if ((argc != 4 && argc != 5) || !argv[1] || !argv[2] || !argv[3] ||
        std::wcscmp(argv[1], L"--qiewer-model-worker") != 0 ||
        std::wcscmp(argv[2], L"--pipe") != 0 || !*argv[3]) {
        return 2;
    }
    bool browse2dOnly = false;
    if (argc == 5) {
        if (!argv[4] || std::wcscmp(argv[4], L"--browse2d-only") != 0) {
            return 2;
        }
        browse2dOnly = true;
    }
    UniqueWinHandle pipe;
    if (!fasticc::ipc::pipe::ConnectClientPipe(argv[3], pipe, 5000u)) {
        return 3;
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    WorkerServer server(std::move(pipe), browse2dOnly);
    std::wstring error;
    const bool initialized = server.Initialize(error);
    const int result = initialized ? server.Run() : 4;
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}
