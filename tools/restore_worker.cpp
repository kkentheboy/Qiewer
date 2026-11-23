#include <Windows.h>
#include <objbase.h>

#include "../third_party/restore_sdk/include/restore_sdk.h"
#include "ipc/overlapped_pipe_win.h"
#include "ipc/restore_worker_protocol.h"
#include "ipc/shared_surface_win.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <cwchar>
#include <filesystem>
#include <iterator>
#include <limits>
#include <string>
#include <utility>

namespace {

using namespace fasticc::ipc;
using namespace fasticc::ipc::restoreworker;
using MessageType = fasticc::ipc::restoreworker::MessageType;

constexpr DWORD kRestoreWorkerIdleTimeoutMs = 60000u;
constexpr DWORD kRestoreWorkerIoTimeoutMs = 30000u;

bool ReadExact(
    HANDLE pipe,
    void* data,
    DWORD bytes,
    DWORD timeoutMs = kRestoreWorkerIoTimeoutMs,
    pipe::IoStatus* outStatus = nullptr) noexcept {
    const auto status = pipe::ReadExactOverlapped(pipe, data, bytes, timeoutMs);
    if (outStatus) *outStatus = status;
    return status == pipe::IoStatus::Ok;
}

bool WriteExact(
    HANDLE pipe,
    const void* data,
    DWORD bytes,
    DWORD timeoutMs = kRestoreWorkerIoTimeoutMs) noexcept {
    return pipe::WriteExactOverlapped(pipe, data, bytes, timeoutMs) == pipe::IoStatus::Ok;
}

std::string BoundedText(const char* value, std::size_t capacity) {
    if (!value || capacity == 0u) return {};
    std::size_t n = 0u;
    while (n < capacity && value[n] != '\0') ++n;
    return std::string(value, n);
}

void CopyCString(char* dst, std::size_t cap, const std::string& src) noexcept {
    if (!dst || cap == 0u) return;
    const std::size_t n = (std::min)(src.size(), cap - 1u);
    if (n > 0u) std::memcpy(dst, src.data(), n);
    dst[n] = '\0';
}

std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int count = WideCharToMultiByte(
        CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
        nullptr, 0, nullptr, nullptr);
    if (count <= 0) return {};
    std::string output(static_cast<std::size_t>(count), '\0');
    if (WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()),
            output.data(), count, nullptr, nullptr) <= 0) {
        return {};
    }
    return output;
}

std::filesystem::path ExecutableDirectory() {
    wchar_t path[32768]{};
    const DWORD count = GetModuleFileNameW(nullptr, path, static_cast<DWORD>(std::size(path)));
    if (count == 0u || count >= std::size(path)) return {};
    return std::filesystem::path(path).parent_path();
}

std::filesystem::path EnvironmentPath(const wchar_t* name) {
    const DWORD required = GetEnvironmentVariableW(name, nullptr, 0);
    if (required <= 1u) return {};
    std::wstring value(static_cast<std::size_t>(required), L'\0');
    const DWORD written = GetEnvironmentVariableW(name, value.data(), required);
    if (written == 0u || written >= required) return {};
    value.resize(written);
    return std::filesystem::path(value);
}

class OutOfProcessRestoreSdk final {
public:
    OutOfProcessRestoreSdk() = default;
    ~OutOfProcessRestoreSdk() { Shutdown(); }
    OutOfProcessRestoreSdk(const OutOfProcessRestoreSdk&) = delete;
    OutOfProcessRestoreSdk& operator=(const OutOfProcessRestoreSdk&) = delete;

    void Process(
        std::uint32_t width,
        std::uint32_t height,
        std::uint32_t strideBytes,
        const std::uint8_t* inputBgr8,
        std::uint8_t* outputBgr8,
        RestoreReadyPayload& reply) {
        reply = {};
        std::string err;
        if (!EnsureReady(err)) {
            reply.status = Status::Unavailable;
            CopyCString(reply.error, sizeof(reply.error), err);
            return;
        }
        RestoreProcessRequest request{};
        requestInit_(&request);
        request.input.data = const_cast<std::uint8_t*>(inputBgr8);
        request.input.stride_bytes = strideBytes;
        request.input.width = width;
        request.input.height = height;
        request.input.format = RESTORE_PIXEL_FORMAT_BGR8;
        request.output.data = outputBgr8;
        request.output.stride_bytes = strideBytes;
        request.output.width = width;
        request.output.height = height;
        request.output.format = RESTORE_PIXEL_FORMAT_BGR8;
        RestoreProcessResult result{};
        processResultInit_(&result);
        const RestoreStatus status = contextProcess_(context_, &request, &result);
        reply.totalMs = result.total_ms;
        CopyCString(reply.mode, sizeof(reply.mode), BoundedText(result.mode, sizeof(result.mode)));
        CopyCString(reply.repairRoute, sizeof(reply.repairRoute), BoundedText(result.repair_route, sizeof(result.repair_route)));
        CopyCString(reply.backendUsed, sizeof(reply.backendUsed), BoundedText(result.backend_used, sizeof(result.backend_used)));
        CopyCString(reply.deviceName, sizeof(reply.deviceName), BoundedText(result.device_name, sizeof(result.device_name)));
        const std::string resErr = BoundedText(result.error_message, sizeof(result.error_message));
        if (status == RESTORE_STATUS_OK) {
            reply.status = Status::Ok;
            CopyCString(reply.error, sizeof(reply.error), resErr);
            return;
        }
        if (status == RESTORE_STATUS_CANCELLED) {
            reply.status = Status::Cancelled;
            CopyCString(reply.error, sizeof(reply.error), resErr);
            return;
        }
        reply.status = Status::Failed;
        CopyCString(reply.error, sizeof(reply.error),
            resErr.empty() ? std::string("Restore SDK processing failed") : resErr);
    }

    void Trim() noexcept {
        if (context_ && trimCaches_) (void)trimCaches_(context_);
    }

    void Shutdown() noexcept {
        if (context_ && contextDestroy_) contextDestroy_(context_);
        context_ = nullptr;
        if (module_) FreeLibrary(module_);
        module_ = nullptr;
        abiMajor_ = nullptr;
        abiMinor_ = nullptr;
        configInit_ = nullptr;
        requestInit_ = nullptr;
        createResultInit_ = nullptr;
        processResultInit_ = nullptr;
        contextCreate_ = nullptr;
        contextDestroy_ = nullptr;
        contextProcess_ = nullptr;
        contextCancel_ = nullptr;
        trimCaches_ = nullptr;
    }

private:
    using AbiFn = std::uint32_t (*)();
    using ConfigInitFn = void (*)(RestoreContextConfig*);
    using RequestInitFn = void (*)(RestoreProcessRequest*);
    using CreateResultInitFn = void (*)(RestoreContextCreateResult*);
    using ProcessResultInitFn = void (*)(RestoreProcessResult*);
    using ContextCreateFn = RestoreStatus (*)(const RestoreContextConfig*, RestoreContextCreateResult*, RestoreContext**);
    using ContextDestroyFn = void (*)(RestoreContext*);
    using ContextProcessFn = RestoreStatus (*)(RestoreContext*, const RestoreProcessRequest*, RestoreProcessResult*);
    using ContextCancelFn = RestoreStatus (*)(RestoreContext*);
    using TrimCachesFn = RestoreStatus (*)(RestoreContext*);

    template <typename T>
    bool Load(T& target, const char* name) {
        target = reinterpret_cast<T>(GetProcAddress(module_, name));
        return target != nullptr;
    }

    bool EnsureReady(std::string& error) {
        if (context_ && module_) return true;
        Shutdown();
        std::filesystem::path dllPath = EnvironmentPath(L"QIEWER_RESTORE_SDK_DLL");
        const std::filesystem::path exeDir = ExecutableDirectory();
        if (dllPath.empty() && !exeDir.empty()) dllPath = exeDir / L"restore_sdk.dll";
        if (dllPath.empty() || !std::filesystem::is_regular_file(dllPath)) {
            error = "restore_sdk.dll is missing";
            return false;
        }
        module_ = LoadLibraryW(dllPath.c_str());
        if (!module_) {
            error = "restore_sdk.dll could not be loaded";
            return false;
        }
        if (!Load(abiMajor_, "restore_sdk_abi_major") ||
            !Load(abiMinor_, "restore_sdk_abi_minor") ||
            !Load(configInit_, "restore_context_config_init") ||
            !Load(requestInit_, "restore_process_request_init") ||
            !Load(createResultInit_, "restore_context_create_result_init") ||
            !Load(processResultInit_, "restore_process_result_init") ||
            !Load(contextCreate_, "restore_context_create") ||
            !Load(contextDestroy_, "restore_context_destroy") ||
            !Load(contextProcess_, "restore_context_process") ||
            !Load(contextCancel_, "restore_context_cancel") ||
            !Load(trimCaches_, "restore_context_trim_caches")) {
            error = "restore_sdk.dll is missing an ABI v1 export";
            Shutdown();
            return false;
        }
        if (abiMajor_() != RESTORE_SDK_ABI_MAJOR || abiMinor_() < RESTORE_SDK_ABI_MINOR) {
            error = "restore_sdk.dll ABI is incompatible with Qiewer";
            Shutdown();
            return false;
        }
        std::filesystem::path cascadeRoot = EnvironmentPath(L"QIEWER_RESTORE_CASCADE_ROOT");
        if (cascadeRoot.empty() && !exeDir.empty()) cascadeRoot = exeDir / L"haarcascades";
        const std::string cascadeUtf8 = WideToUtf8(cascadeRoot.wstring());
        if (cascadeUtf8.empty()) {
            error = "Restore Haar cascade root is unavailable";
            Shutdown();
            return false;
        }
        RestoreContextConfig config{};
        configInit_(&config);
        config.backend = RESTORE_BACKEND_AUTO;
        config.cascade_root_utf8 = cascadeUtf8.c_str();
        RestoreContextCreateResult createResult{};
        createResultInit_(&createResult);
        const RestoreStatus status = contextCreate_(&config, &createResult, &context_);
        if (status != RESTORE_STATUS_OK || !context_) {
            error = BoundedText(createResult.error_message, sizeof(createResult.error_message));
            if (error.empty()) error = "Restore SDK context creation failed";
            Shutdown();
            return false;
        }
        return true;
    }

    HMODULE module_{nullptr};
    RestoreContext* context_{nullptr};
    AbiFn abiMajor_{nullptr};
    AbiFn abiMinor_{nullptr};
    ConfigInitFn configInit_{nullptr};
    RequestInitFn requestInit_{nullptr};
    CreateResultInitFn createResultInit_{nullptr};
    ProcessResultInitFn processResultInit_{nullptr};
    ContextCreateFn contextCreate_{nullptr};
    ContextDestroyFn contextDestroy_{nullptr};
    ContextProcessFn contextProcess_{nullptr};
    ContextCancelFn contextCancel_{nullptr};
    TrimCachesFn trimCaches_{nullptr};
};

class RestoreWorkerServer final {
public:
    explicit RestoreWorkerServer(UniqueWinHandle pipe) noexcept
        : pipe_(std::move(pipe)) {}

    int Run() {
        for (;;) {
            MessageHeader header{};
            pipe::IoStatus readStatus = pipe::IoStatus::Error;
            if (!ReadExact(pipe_.Get(), &header, sizeof(header), kRestoreWorkerIdleTimeoutMs, &readStatus)) {
                return 0;
            }
            if (restoreworker::ValidateHeader(header) != ErrorCode::None) {
                return 10;
            }
            const MessageType type = RestoreType(header);
            if (type == MessageType::Shutdown) {
                return header.payloadSize == 0u ? 0 : 11;
            }
            if (type == MessageType::Trim) {
                if (header.payloadSize != 0u) return 12;
                sdk_.Trim();
                HeapCompact(GetProcessHeap(), 0);
                continue;
            }
            if (type == MessageType::PrepareBuffer) {
                if (!HandlePrepareBuffer(header)) return 20;
                continue;
            }
            if (type == MessageType::ExecuteRestore) {
                if (!HandleExecuteRestore(header)) return 21;
                continue;
            }
            if (type == MessageType::ReleaseResource) {
                if (!HandleReleaseResource(header)) return 22;
                continue;
            }
            return 24;
        }
    }

private:
    bool HandlePrepareBuffer(const MessageHeader& header) {
        if (header.payloadSize != sizeof(PrepareBufferPayload)) return false;
        PrepareBufferPayload req{};
        if (!ReadExact(pipe_.Get(), &req, sizeof(req))) return false;
        activeSurface_.Reset();
        activeLease_ = {};
        if (req.totalBytes == 0u || req.totalBytes > kMaxRestoreSurfaceBytes) {
            return false;
        }
        CpuSharedSurface surface = CpuSharedSurface::Create(req.totalBytes, false);
        if (!surface.IsValid()) {
            return false;
        }
        ++resourceId_;
        if (resourceId_ == 0u) ++resourceId_;
        ++leaseId_;
        if (leaseId_ == 0u) ++leaseId_;
        activeSurface_ = std::move(surface);
        activeLease_ = activeSurface_.Lease(resourceId_, leaseId_);

        BufferReadyPayload ready{activeLease_};
        MessageHeader reply{};
        reply.version = kRestoreProtocolVersion;
        reply.type = WireType(MessageType::BufferReady);
        reply.payloadSize = sizeof(ready);
        reply.requestId = header.requestId;
        reply.generation = header.generation;
        reply.resourceId = activeLease_.resourceId;
        return WriteExact(pipe_.Get(), &reply, sizeof(reply)) &&
               WriteExact(pipe_.Get(), &ready, sizeof(ready));
    }

    bool HandleExecuteRestore(const MessageHeader& header) {
        if (header.payloadSize != sizeof(ExecuteRestorePayload)) return false;
        ExecuteRestorePayload req{};
        if (!ReadExact(pipe_.Get(), &req, sizeof(req))) return false;

        RestoreReadyPayload ready{};
        if (!activeSurface_.IsValid() ||
            req.resourceId != activeLease_.resourceId ||
            req.leaseId != activeLease_.leaseId ||
            req.width == 0u || req.height == 0u) {
            ready.status = Status::InvalidPayload;
            CopyCString(ready.error, sizeof(ready.error), "Restore worker: invalid buffer lease");
        } else {
            const std::uint64_t minRow = static_cast<std::uint64_t>(req.width) * 3u;
            const std::uint64_t frameBytes = static_cast<std::uint64_t>(req.strideBytes) * req.height;
            const std::uint64_t inEnd = static_cast<std::uint64_t>(req.inputOffset) + frameBytes;
            const std::uint64_t outEnd = static_cast<std::uint64_t>(req.outputOffset) + frameBytes;
            const bool disjoint = inEnd <= req.outputOffset || outEnd <= req.inputOffset;
            if (req.strideBytes < minRow || frameBytes == 0u || !disjoint ||
                inEnd > activeSurface_.ByteSize() || outEnd > activeSurface_.ByteSize()) {
                ready.status = Status::InvalidPayload;
                CopyCString(ready.error, sizeof(ready.error), "Restore worker: slice bounds overflow");
            } else {
                auto* base = static_cast<std::uint8_t*>(activeSurface_.Data());
                try {
                    sdk_.Process(
                        req.width, req.height, req.strideBytes,
                        base + req.inputOffset, base + req.outputOffset, ready);
                } catch (...) {
                    ready = {};
                    ready.status = Status::Failed;
                    CopyCString(ready.error, sizeof(ready.error), "Restore worker: unhandled SDK exception");
                }
            }
        }

        MessageHeader reply{};
        reply.version = kRestoreProtocolVersion;
        reply.type = WireType(MessageType::RestoreReady);
        reply.payloadSize = sizeof(ready);
        reply.requestId = header.requestId;
        reply.generation = header.generation;
        return WriteExact(pipe_.Get(), &reply, sizeof(reply)) &&
               WriteExact(pipe_.Get(), &ready, sizeof(ready));
    }

    bool HandleReleaseResource(const MessageHeader& header) {
        if (header.payloadSize != sizeof(ResourceReleasePayload)) return false;
        ResourceReleasePayload req{};
        if (!ReadExact(pipe_.Get(), &req, sizeof(req))) return false;
        if (activeSurface_.IsValid() &&
            req.resourceId == activeLease_.resourceId &&
            req.leaseId == activeLease_.leaseId) {
            activeSurface_.Reset();
            activeLease_ = {};
            HeapCompact(GetProcessHeap(), 0);
        }
        return true;
    }

    UniqueWinHandle pipe_{};
    OutOfProcessRestoreSdk sdk_{};
    CpuSharedSurface activeSurface_{};
    ResourceLease activeLease_{};
    ResourceId resourceId_ = 0u;
    LeaseId leaseId_ = 0u;
};

}  // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc != 4 || !argv[1] || !argv[2] || !argv[3] ||
        std::wcscmp(argv[1], L"--qiewer-restore-worker") != 0 ||
        std::wcscmp(argv[2], L"--pipe") != 0 || !*argv[3]) {
        return 2;
    }
    UniqueWinHandle pipe;
    if (!fasticc::ipc::pipe::ConnectClientPipe(argv[3], pipe, 5000u)) {
        return 3;
    }
    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    RestoreWorkerServer server(std::move(pipe));
    const int result = server.Run();
    if (SUCCEEDED(com)) CoUninitialize();
    return result;
}
