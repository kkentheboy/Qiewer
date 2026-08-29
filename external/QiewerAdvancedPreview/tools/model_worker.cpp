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

namespace {

using fasticc::ipc::ErrorCode;
using fasticc::ipc::MessageHeader;
using fasticc::ipc::ResourceLease;
using fasticc::ipc::SurfaceDescriptor;
using fasticc::ipc::UniqueWinHandle;
using namespace fasticc::ipc::model3d;

constexpr wchar_t kWorkerWindowClass[] = L"QiewerModelWorkerHiddenSurface";
constexpr int kBootstrapSurfaceEdge = 64;

LRESULT CALLBACK WorkerWndProc(HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
    return DefWindowProcW(hwnd, message, wParam, lParam);
}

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

    ~WorkerServer() {
        sharedHandle_.Reset();
        if (surface_) DestroyWindow(surface_);
    }

    bool Initialize(std::wstring& error) {
        HINSTANCE instance = GetModuleHandleW(nullptr);
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = WorkerWndProc;
        wc.hInstance = instance;
        wc.lpszClassName = kWorkerWindowClass;
        if (!GetClassInfoExW(instance, kWorkerWindowClass, &wc)) {
            if (!RegisterClassExW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
                error = L"3D worker: hidden window class registration failed.";
                return false;
            }
        }
        // D3D11CreateDeviceAndSwapChain derives its initial buffer extent from
        // the output HWND when the swap-chain width/height are zero. A 1x1
        // WS_OVERLAPPED window can have a zero-sized client area after non-client
        // chrome is applied, causing the worker to exit during initialization.
        // A hidden WS_POPUP gives the renderer a real bootstrap client surface;
        // the first LoadModel request immediately resizes it to the requested size.
        surface_ = CreateWindowExW(
            0u, kWorkerWindowClass, L"", WS_POPUP,
            0, 0, kBootstrapSurfaceEdge, kBootstrapSurfaceEdge,
            nullptr, nullptr, instance, nullptr);
        if (!surface_) {
            error = L"3D worker: hidden render surface creation failed.";
            return false;
        }
        if (!session_.Initialize(reinterpret_cast<qiewer::preview::NativeSurfaceHandle>(surface_), error)) {
            return false;
        }
        return true;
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
    HWND surface_ = nullptr;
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