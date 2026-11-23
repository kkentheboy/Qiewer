#pragma once

#ifdef _WIN32

#include <Windows.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <vector>

namespace fasticc::ipc {

inline constexpr std::uint64_t kPngWorkerMemoryLimitBytes = 1536ull * 1024ull * 1024ull;
inline constexpr std::uint64_t kThumbnailSelfCheckMemoryLimitBytes = 512ull * 1024ull * 1024ull;
inline constexpr std::uint64_t kPdfWorkerMemoryLimitBytes = 2048ull * 1024ull * 1024ull;
inline constexpr std::uint64_t kModelWorkerMemoryLimitBytes = 4096ull * 1024ull * 1024ull;
inline constexpr std::uint64_t kModelPreviewHostMemoryLimitBytes = 768ull * 1024ull * 1024ull;

// Execution-only child-process launcher. Owns no Session, cache, generation or
// business state; caller retains process/job handle lifetimes and cancellation.
struct BoundedProcessLaunchOptions {
    const wchar_t* applicationPath = nullptr;
    std::wstring commandLine;
    const HANDLE* inheritedHandles = nullptr;
    std::size_t inheritedHandleCount = 0u;
    DWORD priorityClass = NORMAL_PRIORITY_CLASS;
    bool enableEcoQos = false;
    bool unicodeEnvironment = false;
    DWORD jobLimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_ACTIVE_PROCESS;
    DWORD activeProcessLimit = 1u;
    std::uint64_t processMemoryLimitBytes = 0u;
    bool requireJobObject = true;
};

struct BoundedProcessHandles {
    HANDLE process = nullptr;
    HANDLE thread = nullptr;
    HANDLE job = nullptr;
    DWORD processId = 0u;
};

inline void ApplyBestEffortEcoQos(HANDLE process) noexcept {
#if defined(PROCESS_POWER_THROTTLING_CURRENT_VERSION) && defined(PROCESS_POWER_THROTTLING_EXECUTION_SPEED)
    if (!process) return;
    PROCESS_POWER_THROTTLING_STATE throttling{};
    throttling.Version = PROCESS_POWER_THROTTLING_CURRENT_VERSION;
    throttling.ControlMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    throttling.StateMask = PROCESS_POWER_THROTTLING_EXECUTION_SPEED;
    (void)SetProcessInformation(
        process, ProcessPowerThrottling, &throttling, sizeof(throttling));
#else
    (void)process;
#endif
}

inline bool LaunchBoundedChildProcess(
    const BoundedProcessLaunchOptions& options,
    BoundedProcessHandles& out,
    DWORD* win32Error = nullptr) {
    out = {};
    if (win32Error) *win32Error = ERROR_SUCCESS;
    if (options.commandLine.empty()) {
        if (win32Error) *win32Error = ERROR_INVALID_PARAMETER;
        return false;
    }

    std::vector<wchar_t> mutableCommand(options.commandLine.begin(), options.commandLine.end());
    mutableCommand.push_back(L'\0');

    const bool restrictHandles =
        options.inheritedHandles != nullptr && options.inheritedHandleCount > 0u;
    std::vector<std::byte> attributeStorage;
    std::vector<HANDLE> handleList;
    LPPROC_THREAD_ATTRIBUTE_LIST attributes = nullptr;
    struct AttributeGuard final {
        LPPROC_THREAD_ATTRIBUTE_LIST value = nullptr;
        ~AttributeGuard() {
            if (value) DeleteProcThreadAttributeList(value);
        }
    } attributeGuard{};

    if (restrictHandles) {
        SIZE_T attributeBytes = 0u;
        InitializeProcThreadAttributeList(nullptr, 1u, 0u, &attributeBytes);
        if (attributeBytes == 0u) {
            if (win32Error) *win32Error = GetLastError();
            return false;
        }
        attributeStorage.resize(attributeBytes);
        attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attributeStorage.data());
        if (!InitializeProcThreadAttributeList(attributes, 1u, 0u, &attributeBytes)) {
            if (win32Error) *win32Error = GetLastError();
            return false;
        }
        attributeGuard.value = attributes;
        handleList.assign(
            options.inheritedHandles,
            options.inheritedHandles + options.inheritedHandleCount);
        if (!UpdateProcThreadAttribute(
                attributes, 0u, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                handleList.data(),
                handleList.size() * sizeof(HANDLE),
                nullptr, nullptr)) {
            if (win32Error) *win32Error = GetLastError();
            return false;
        }
    }

    DWORD creationFlags = CREATE_NO_WINDOW | CREATE_SUSPENDED | options.priorityClass;
    if (options.unicodeEnvironment) creationFlags |= CREATE_UNICODE_ENVIRONMENT;
    if (restrictHandles) creationFlags |= EXTENDED_STARTUPINFO_PRESENT;

    PROCESS_INFORMATION processInfo{};
    BOOL created = FALSE;
    if (restrictHandles) {
        STARTUPINFOEXW startup{};
        startup.StartupInfo.cb = sizeof(startup);
        startup.lpAttributeList = attributes;
        created = CreateProcessW(
            options.applicationPath,
            mutableCommand.data(),
            nullptr,
            nullptr,
            TRUE,
            creationFlags,
            nullptr,
            nullptr,
            &startup.StartupInfo,
            &processInfo);
    } else {
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        created = CreateProcessW(
            options.applicationPath,
            mutableCommand.data(),
            nullptr,
            nullptr,
            FALSE,
            creationFlags,
            nullptr,
            nullptr,
            &startup,
            &processInfo);
    }
    if (!created) {
        if (win32Error) *win32Error = GetLastError();
        return false;
    }

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    bool jobBound = false;
    DWORD jobError = ERROR_SUCCESS;
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        DWORD flags = options.jobLimitFlags;
        if ((flags & JOB_OBJECT_LIMIT_ACTIVE_PROCESS) != 0u) {
            limits.BasicLimitInformation.ActiveProcessLimit =
                options.activeProcessLimit == 0u ? 1u : options.activeProcessLimit;
        }
        if (options.processMemoryLimitBytes > 0u) {
            flags |= JOB_OBJECT_LIMIT_PROCESS_MEMORY;
            const std::uint64_t maxSizeT =
                static_cast<std::uint64_t>((std::numeric_limits<SIZE_T>::max)());
            limits.ProcessMemoryLimit = static_cast<SIZE_T>(
                options.processMemoryLimitBytes > maxSizeT
                    ? maxSizeT
                    : options.processMemoryLimitBytes);
        }
        limits.BasicLimitInformation.LimitFlags = flags;
        if (SetInformationJobObject(
                job, JobObjectExtendedLimitInformation, &limits, sizeof(limits)) &&
            AssignProcessToJobObject(job, processInfo.hProcess)) {
            jobBound = true;
        } else {
            jobError = GetLastError();
            CloseHandle(job);
            job = nullptr;
        }
    } else {
        jobError = GetLastError();
    }

    if (!jobBound && options.requireJobObject) {
        TerminateProcess(processInfo.hProcess, 0xE102u);
        CloseHandle(processInfo.hThread);
        CloseHandle(processInfo.hProcess);
        if (win32Error) *win32Error = jobError != ERROR_SUCCESS ? jobError : ERROR_ACCESS_DENIED;
        return false;
    }

    if (options.enableEcoQos) {
        ApplyBestEffortEcoQos(processInfo.hProcess);
    }

    if (ResumeThread(processInfo.hThread) == static_cast<DWORD>(-1)) {
        const DWORD resumeError = GetLastError();
        if (job) {
            TerminateJobObject(job, 0xE103u);
            CloseHandle(job);
        } else {
            TerminateProcess(processInfo.hProcess, 0xE103u);
        }
        CloseHandle(processInfo.hThread);
        CloseHandle(processInfo.hProcess);
        if (win32Error) *win32Error = resumeError;
        return false;
    }

    out.process = processInfo.hProcess;
    out.thread = processInfo.hThread;
    out.job = job;
    out.processId = processInfo.dwProcessId;
    return true;
}

}  // namespace fasticc::ipc

#endif  // _WIN32
