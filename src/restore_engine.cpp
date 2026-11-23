#include "restore_engine.h"
#include "ipc/restore_worker_client_win.h"
#include "../third_party/restore_sdk/include/restore_sdk.h"

#include <opencv2/core.hpp>

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <iterator>
#include <mutex>
#include <string>
#include <type_traits>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace fasticc {
namespace {

std::string BoundedText(const char* value, std::size_t capacity) {
    if (!value || capacity == 0u) return {};
    std::size_t n = 0u;
    while (n < capacity && value[n] != '\0') ++n;
    return std::string(value, n);
}

#ifdef _WIN32
std::string WideToUtf8(const std::wstring& text) {
    if (text.empty()) return {};
    const int count = WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (count <= 0) return {};
    std::string output(static_cast<std::size_t>(count), '\0');
    if (WideCharToMultiByte(CP_UTF8, WC_ERR_INVALID_CHARS, text.data(), static_cast<int>(text.size()), output.data(), count, nullptr, nullptr) <= 0) return {};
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
#endif

class RestoreSdkRuntime final {
public:
    RestoreSdkRuntime() = default;
    ~RestoreSdkRuntime() { Shutdown(); }
    RestoreSdkRuntime(const RestoreSdkRuntime&) = delete;
    RestoreSdkRuntime& operator=(const RestoreSdkRuntime&) = delete;

    RestoreSdkRunStatus Process(const cv::Mat& input, cv::Mat& output, RestoreSdkDiagnostics& diagnostics, const std::function<bool()>& shouldCancel) {
        diagnostics = {};
        output.release();
        if (input.empty() || input.type() != CV_8UC3) {
            diagnostics.error = "Restore SDK requires non-empty CV_8UC3 BGR input";
            return RestoreSdkRunStatus::Failed;
        }
#ifdef _WIN32
        std::unique_lock<std::mutex> lock(mutex_);
        if (shouldCancel && shouldCancel()) return RestoreSdkRunStatus::Cancelled;
        if (!EnsureReady(diagnostics.error)) return RestoreSdkRunStatus::Unavailable;
        cv::Mat contiguous = input.isContinuous() ? input : input.clone();
        output.create(contiguous.size(), CV_8UC3);
        RestoreProcessRequest request{};
        requestInit_(&request);
        request.input.data = contiguous.ptr<std::uint8_t>();
        request.input.stride_bytes = contiguous.step;
        request.input.width = static_cast<std::uint32_t>(contiguous.cols);
        request.input.height = static_cast<std::uint32_t>(contiguous.rows);
        request.input.format = RESTORE_PIXEL_FORMAT_BGR8;
        request.output.data = output.ptr<std::uint8_t>();
        request.output.stride_bytes = output.step;
        request.output.width = static_cast<std::uint32_t>(output.cols);
        request.output.height = static_cast<std::uint32_t>(output.rows);
        request.output.format = RESTORE_PIXEL_FORMAT_BGR8;
        currentShouldCancel_ = &shouldCancel;
        RestoreProcessResult result{};
        processResultInit_(&result);
        const RestoreStatus status = contextProcess_(context_, &request, &result);
        currentShouldCancel_ = nullptr;
        diagnostics.totalMs = result.total_ms;
        diagnostics.mode = BoundedText(result.mode, sizeof(result.mode));
        diagnostics.repairRoute = BoundedText(result.repair_route, sizeof(result.repair_route));
        diagnostics.backendUsed = BoundedText(result.backend_used, sizeof(result.backend_used));
        diagnostics.deviceName = BoundedText(result.device_name, sizeof(result.device_name));
        diagnostics.error = BoundedText(result.error_message, sizeof(result.error_message));
        if (status == RESTORE_STATUS_OK) return RestoreSdkRunStatus::Success;
        output.release();
        if (status == RESTORE_STATUS_CANCELLED) return RestoreSdkRunStatus::Cancelled;
        if (diagnostics.error.empty()) diagnostics.error = "Restore SDK processing failed";
        return RestoreSdkRunStatus::Failed;
#else
        (void)shouldCancel;
        diagnostics.error = "Restore SDK Auto Optimize is available only on Windows";
        return RestoreSdkRunStatus::Unavailable;
#endif
    }

    void Trim() noexcept {
#ifdef _WIN32
        std::lock_guard<std::mutex> lock(mutex_);
        if (context_ && trimCaches_) (void)trimCaches_(context_);
#endif
    }

private:
#ifdef _WIN32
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

    static void StageCallback(void* user, const char*) {
        auto* self = static_cast<RestoreSdkRuntime*>(user);
        if (!self || !self->currentShouldCancel_ || !*self->currentShouldCancel_) return;
        try {
            if ((*self->currentShouldCancel_)() && self->context_ && self->contextCancel_) (void)self->contextCancel_(self->context_);
        } catch (...) {
        }
    }

    template <typename T>
    bool Load(T& target, const char* name) {
        target = reinterpret_cast<T>(GetProcAddress(module_, name));
        return target != nullptr;
    }

    bool EnsureReady(std::string& error) {
        if (context_ && module_) return true;
        ShutdownUnlocked();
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
        if (!Load(abiMajor_, "restore_sdk_abi_major") || !Load(abiMinor_, "restore_sdk_abi_minor") || !Load(configInit_, "restore_context_config_init") || !Load(requestInit_, "restore_process_request_init") || !Load(createResultInit_, "restore_context_create_result_init") || !Load(processResultInit_, "restore_process_result_init") || !Load(contextCreate_, "restore_context_create") || !Load(contextDestroy_, "restore_context_destroy") || !Load(contextProcess_, "restore_context_process") || !Load(contextCancel_, "restore_context_cancel") || !Load(trimCaches_, "restore_context_trim_caches")) {
            error = "restore_sdk.dll is missing an ABI v1 export";
            ShutdownUnlocked();
            return false;
        }
        if (abiMajor_() != RESTORE_SDK_ABI_MAJOR || abiMinor_() < RESTORE_SDK_ABI_MINOR) {
            error = "restore_sdk.dll ABI is incompatible with Qiewer";
            ShutdownUnlocked();
            return false;
        }
        std::filesystem::path cascadeRoot = EnvironmentPath(L"QIEWER_RESTORE_CASCADE_ROOT");
        if (cascadeRoot.empty() && !exeDir.empty()) cascadeRoot = exeDir / L"haarcascades";
        const std::string cascadeUtf8 = WideToUtf8(cascadeRoot.wstring());
        if (cascadeUtf8.empty()) {
            error = "Restore Haar cascade root is unavailable";
            ShutdownUnlocked();
            return false;
        }
        RestoreContextConfig config{};
        configInit_(&config);
        config.backend = RESTORE_BACKEND_AUTO;
        config.cascade_root_utf8 = cascadeUtf8.c_str();
        config.stage_callback = &RestoreSdkRuntime::StageCallback;
        config.stage_user = this;
        RestoreContextCreateResult createResult{};
        createResultInit_(&createResult);
        const RestoreStatus status = contextCreate_(&config, &createResult, &context_);
        if (status != RESTORE_STATUS_OK || !context_) {
            error = BoundedText(createResult.error_message, sizeof(createResult.error_message));
            if (error.empty()) error = "Restore SDK context creation failed";
            ShutdownUnlocked();
            return false;
        }
        return true;
    }

    void ShutdownUnlocked() noexcept {
        currentShouldCancel_ = nullptr;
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

public:
    void Shutdown() noexcept {
        std::lock_guard<std::mutex> lock(mutex_);
        ShutdownUnlocked();
    }

    std::mutex mutex_;
    HMODULE module_{nullptr};
    RestoreContext* context_{nullptr};
    const std::function<bool()>* currentShouldCancel_{nullptr};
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
#else
    void Shutdown() noexcept {}
#endif
};

} // namespace

class RestoreExecutionService::Impl final {
public:
    RestoreSdkRuntime runtime;
#ifdef _WIN32
    fasticc::ipc::restoreworker::RestoreWorkerClient workerClient;
#endif
};

RestoreExecutionService::RestoreExecutionService()
    : impl_(std::make_unique<Impl>()) {}

RestoreExecutionService::~RestoreExecutionService() {
    Shutdown();
}

RestoreSdkRunStatus RestoreExecutionService::Process(
    const cv::Mat& inputBgr8,
    cv::Mat& outputBgr8,
    RestoreSdkDiagnostics& diagnostics,
    const std::function<bool()>& shouldCancel) {
    if (!impl_) {
        return RestoreSdkRunStatus::Unavailable;
    }
    diagnostics = {};
    if (inputBgr8.empty() || inputBgr8.cols <= 0 || inputBgr8.rows <= 0 ||
        inputBgr8.type() != CV_8UC3) {
        return impl_->runtime.Process(inputBgr8, outputBgr8, diagnostics, shouldCancel);
    }
#ifdef _WIN32
    cv::Mat workerOutput(inputBgr8.rows, inputBgr8.cols, CV_8UC3);
    RestoreSdkRunStatus workerStatus = RestoreSdkRunStatus::Unavailable;
    RestoreSdkDiagnostics workerDiagnostics{};
    const auto outcome = impl_->workerClient.ProcessBgr8(
        static_cast<std::uint32_t>(inputBgr8.cols),
        static_cast<std::uint32_t>(inputBgr8.rows),
        static_cast<std::uint32_t>(inputBgr8.step[0]),
        inputBgr8.data,
        static_cast<std::uint32_t>(workerOutput.step[0]),
        workerOutput.data,
        workerStatus,
        workerDiagnostics,
        shouldCancel);
    if (outcome == fasticc::ipc::restoreworker::TransportOutcome::Completed) {
        diagnostics = workerDiagnostics;
        if (workerStatus == RestoreSdkRunStatus::Success) {
            outputBgr8 = std::move(workerOutput);
        }
        return workerStatus;
    }
    if (outcome == fasticc::ipc::restoreworker::TransportOutcome::Cancelled) {
        diagnostics = workerDiagnostics;
        return RestoreSdkRunStatus::Cancelled;
    }
    if (outcome == fasticc::ipc::restoreworker::TransportOutcome::TransportFailed) {
        diagnostics = workerDiagnostics;
        if (diagnostics.mode.empty()) {
            diagnostics.mode = "worker";
        }
        if (diagnostics.error.empty()) {
            diagnostics.error = "QiewerRestoreWorker transport failed";
        }
        return RestoreSdkRunStatus::Failed;
    }
#endif
    return impl_->runtime.Process(inputBgr8, outputBgr8, diagnostics, shouldCancel);
}

void RestoreExecutionService::Trim() noexcept {
    if (!impl_) {
        return;
    }
#ifdef _WIN32
    impl_->workerClient.Trim();
#endif
    impl_->runtime.Trim();
}

void RestoreExecutionService::Shutdown() noexcept {
    if (!impl_) {
        return;
    }
#ifdef _WIN32
    impl_->workerClient.Shutdown();
#endif
    impl_->runtime.Shutdown();
}

RestoreSdkRunStatus ProcessRestoreSdkBgr8(
    RestoreExecutionService& service,
    const cv::Mat& inputBgr8,
    cv::Mat& outputBgr8,
    RestoreSdkDiagnostics& diagnostics,
    const std::function<bool()>& shouldCancel) {
    return service.Process(inputBgr8, outputBgr8, diagnostics, shouldCancel);
}

} // namespace fasticc
