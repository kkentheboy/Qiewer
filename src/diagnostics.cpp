#include "test_hooks.h"
#include "diagnostics.h"

#include <windows.h>
#include <dbghelp.h>
#include <shlobj.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <cwchar>
#include <cstdio>
#include <filesystem>
#include <iterator>
#include <string>
#include <vector>
#include <exception>

#pragma comment(lib, "shell32.lib")

#ifndef QIEWER_VERSION_WIDE
#define QIEWER_VERSION_WIDE L"unknown"
#endif

#if defined(QIEWER_HAS_GENERATED_SOURCE_FINGERPRINT)
#include "qiewer_source_fingerprint.h"
#endif
#ifndef QIEWER_SOURCE_FINGERPRINT
#define QIEWER_SOURCE_FINGERPRINT "unknown"
#endif

namespace fasticc {
namespace {

SRWLOCK gLogLock = SRWLOCK_INIT;
SRWLOCK gLogFolderLock = SRWLOCK_INIT;
std::atomic<bool> gInstalled{false};
std::wstring gLogFolder;
HANDLE gLogFile = INVALID_HANDLE_VALUE;
std::wstring gLogFilePath;

// Controlled timing evidence must survive short cross-thread log contention.
// Keep a bounded per-thread queue; no wait, worker, global scheduler or crash-
// time blocking acquisition is introduced. Normal diagnostics remain best-effort.
thread_local std::deque<std::string> gPendingTimingLines;
thread_local std::size_t gPendingTimingBytes = 0u;

bool IsControlledTimingCategory(const wchar_t* category) noexcept {
    static const bool controlled = []() noexcept {
        wchar_t value[8]{};
        return ::qiewer::test_hooks::ReadEnvironmentVariable(L"QIEWER_CONTROLLED_GUI_TEST", value, 8u) > 0u && value[0] == L'1';
    }();
    if (!controlled || !category) return false;
    return std::wcsncmp(category, L"NAV_", 4u) == 0 ||
        std::wcscmp(category, L"VIEWPORT_READY") == 0 ||
        std::wcscmp(category, L"NATIVE_COMMIT") == 0 ||
        std::wcscmp(category, L"HEAVY_ADMISSION_MEASURE") == 0 ||
        std::wcscmp(category, L"HEAVY_ADMISSION_TEST") == 0;
}

void RetainTimingLine(std::string line) {
    constexpr std::size_t maximumBytes = 1024u * 1024u;
    if (gPendingTimingLines.size() >= 256u ||
        line.size() > maximumBytes - gPendingTimingBytes) return;
    gPendingTimingLines.emplace_back(std::move(line));
    gPendingTimingBytes += gPendingTimingLines.back().size();
}

std::wstring ResolveLogFolder() {
    // Startup no longer primes the diagnostics path, so first-use can happen on
    // any worker. Never read/write gLogFolder without synchronization. Use
    // non-blocking locks so crash-time re-entry cannot deadlock if the fault
    // interrupted another diagnostics call while it owned this lock.
    if (TryAcquireSRWLockShared(&gLogFolderLock)) {
        const std::wstring cached = gLogFolder;
        ReleaseSRWLockShared(&gLogFolderLock);
        if (!cached.empty()) return cached;
    }
    PWSTR raw = nullptr;
    std::wstring folder;
    // Controlled GUI tests already isolate settings with this root. Keep their
    // diagnostics there too, so production-route tests do not touch user logs.
    constexpr wchar_t testRootVariable[] = L"QIEWER_CONTROLLED_GUI_TEST_ROOT";
    const DWORD rootLength = ::qiewer::test_hooks::ReadEnvironmentVariable(testRootVariable, nullptr, 0u);
    if (rootLength > 0u) {
        std::vector<wchar_t> buffer(rootLength);
        const DWORD copied = ::qiewer::test_hooks::ReadEnvironmentVariable(testRootVariable, buffer.data(), rootLength);
        if (copied > 0u && copied < rootLength) {
            folder = (std::filesystem::path(std::wstring(buffer.data(), copied)) / L"Logs").wstring();
        }
    }
    if (folder.empty() && SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, KF_FLAG_DEFAULT, nullptr, &raw)) && raw) {
        folder = (std::filesystem::path(raw) / L"Qiewer" / L"Logs").wstring();
    }
    CoTaskMemFree(raw);
    if (folder.empty()) {
        wchar_t temp[MAX_PATH]{};
        if (GetTempPathW(static_cast<DWORD>(std::size(temp)), temp) != 0) {
            folder = (std::filesystem::path(temp) / L"QiewerLogs").wstring();
        }
    }
    if (!folder.empty()) {
        std::error_code error;
        std::filesystem::create_directories(folder, error);
    }
    if (!folder.empty() && TryAcquireSRWLockExclusive(&gLogFolderLock)) {
        if (gLogFolder.empty()) gLogFolder = folder;
        else folder = gLogFolder;
        ReleaseSRWLockExclusive(&gLogFolderLock);
    }
    return folder;
}

std::wstring TimestampText() {
    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t buffer[64]{};
    swprintf_s(buffer, L"%04u-%02u-%02u %02u:%02u:%02u.%03u",
        time.wYear, time.wMonth, time.wDay,
        time.wHour, time.wMinute, time.wSecond, time.wMilliseconds);
    return buffer;
}

std::wstring AsciiToWide(const char* text) {
    std::wstring output;
    if (!text) return output;
    while (*text) output.push_back(static_cast<unsigned char>(*text++));
    return output;
}

std::wstring ExecutableBuildIdentity() {
    // Keep the long-path scratch buffer off the exception-handling thread stack.
    // A 32K wchar_t local alone consumes 64 KiB and is unnecessary stack pressure
    // when diagnostics may itself run near a stack-exhaustion failure.
    std::vector<wchar_t> pathBuffer(32768u, L'\0');
    const DWORD length = GetModuleFileNameW(
        nullptr, pathBuffer.data(), static_cast<DWORD>(pathBuffer.size()));
    std::wstring path = length > 0u && length < pathBuffer.size()
        ? std::wstring(pathBuffer.data(), length)
        : std::wstring(L"<unknown>");
    WIN32_FILE_ATTRIBUTE_DATA data{};
    ULARGE_INTEGER write{};
    if (GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &data)) {
        write.HighPart = data.ftLastWriteTime.dwHighDateTime;
        write.LowPart = data.ftLastWriteTime.dwLowDateTime;
    }
    return std::wstring(L"Qiewer ") + QIEWER_VERSION_WIDE + L" stability closure; source=" +
        AsciiToWide(QIEWER_SOURCE_FINGERPRINT) +
        L"; built=" + AsciiToWide(__DATE__ " " __TIME__) +
        L"; exe=" + path + L"; exeWrite=" + std::to_wstring(write.QuadPart);
}

std::wstring CrashFileName(const wchar_t* extension) {
    SYSTEMTIME time{};
    GetLocalTime(&time);
    wchar_t buffer[128]{};
    swprintf_s(buffer, L"crash_%04u%02u%02u_%02u%02u%02u_%lu.%ls",
        time.wYear, time.wMonth, time.wDay,
        time.wHour, time.wMinute, time.wSecond,
        static_cast<unsigned long>(GetCurrentProcessId()), extension);
    return buffer;
}

// Only prune Qiewer dump names; never touch unrelated files or reparse points.
void PruneCrashDumps(const std::wstring& folder) noexcept {
    try {
        struct Dump { std::wstring name; FILETIME time; };
        std::vector<Dump> dumps;
        const auto root = std::filesystem::path(folder);
        WIN32_FIND_DATAW data{};
        HANDLE find = FindFirstFileW((root / L"crash_*.dmp").c_str(), &data);
        if (find == INVALID_HANDLE_VALUE) return;
        struct FindGuard { HANDLE handle; ~FindGuard() { FindClose(handle); } } guard{find};
        do {
            if (data.dwFileAttributes & (FILE_ATTRIBUTE_DIRECTORY | FILE_ATTRIBUTE_REPARSE_POINT)) continue;
            const std::wstring name = data.cFileName;
            // Existing crash_YYYYMMDD_HHMMSS_PID.dmp format.
            if (name.size() < 27 || name.compare(0, 6, L"crash_") != 0 ||
                name[14] != L'_' || name[21] != L'_' ||
                name.compare(name.size() - 4, 4, L".dmp") != 0) continue;
            bool valid = true;
            for (std::size_t i = 6; i < name.size() - 4; ++i) {
                if (i == 14 || i == 21) continue;
                if (name[i] < L'0' || name[i] > L'9') { valid = false; break; }
            }
            if (valid) dumps.push_back({name, data.ftLastWriteTime});
        } while (FindNextFileW(find, &data));
        std::sort(dumps.begin(), dumps.end(), [](const Dump& a, const Dump& b) {
            const auto order = CompareFileTime(&a.time, &b.time);
            return order != 0 ? order > 0 : a.name > b.name;
        });
        for (std::size_t i = 5; i < dumps.size(); ++i)
            (void)DeleteFileW((root / dumps[i].name).c_str());
    } catch (...) { /* Best effort only. */ }
}

LONG WINAPI CrashFilter(EXCEPTION_POINTERS* pointers) {
    const DWORD code = pointers && pointers->ExceptionRecord
        ? pointers->ExceptionRecord->ExceptionCode : 0u;
    wchar_t message[160]{};
    swprintf_s(message, L"Unhandled exception 0x%08lX, thread=%lu",
        static_cast<unsigned long>(code), static_cast<unsigned long>(GetCurrentThreadId()));
    AppendDiagnosticLog(L"CRASH", std::wstring(message) + L"; " + ExecutableBuildIdentity());

    const std::wstring folder = ResolveLogFolder();
    if (!folder.empty()) {
        const std::wstring dumpPath = (std::filesystem::path(folder) / CrashFileName(L"dmp")).wstring();
        HANDLE file = CreateFileW(dumpPath.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
            nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (file != INVALID_HANDLE_VALUE) {
            MINIDUMP_EXCEPTION_INFORMATION exceptionInfo{};
            exceptionInfo.ThreadId = GetCurrentThreadId();
            exceptionInfo.ExceptionPointers = pointers;
            exceptionInfo.ClientPointers = FALSE;
            constexpr MINIDUMP_TYPE kCrashDumpType = static_cast<MINIDUMP_TYPE>(
                MiniDumpWithThreadInfo | MiniDumpWithIndirectlyReferencedMemory);
            HMODULE dbghelp = LoadLibraryW(L"dbghelp.dll");
            if (dbghelp) {
                const auto miniDumpWriteDump = reinterpret_cast<decltype(&MiniDumpWriteDump)>(
                    GetProcAddress(dbghelp, "MiniDumpWriteDump"));
                if (miniDumpWriteDump) {
                    miniDumpWriteDump(
                        GetCurrentProcess(), GetCurrentProcessId(), file,
                        kCrashDumpType,
                        pointers ? &exceptionInfo : nullptr, nullptr, nullptr);
                }
                FreeLibrary(dbghelp);
            }
            CloseHandle(file);
            PruneCrashDumps(folder);
        }
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

void TerminateHandler() noexcept {
    AppendDiagnosticLog(L"TERMINATE", L"std::terminate invoked");
    // Raise a noncontinuable SEH exception so the installed unhandled-exception
    // filter produces the same minidump path as native access violations.
    RaiseException(0xE0450001u, EXCEPTION_NONCONTINUABLE, 0, nullptr);
    TerminateProcess(GetCurrentProcess(), 3u);
}

}  // namespace

#if defined(QIEWER_ENABLE_TEST_HOOKS)
void PruneDiagnosticDumpsForTest() {
    PruneCrashDumps(ResolveLogFolder());
}
#endif

std::wstring DiagnosticLogPath() {
    const std::wstring folder = ResolveLogFolder();
    return folder.empty() ? std::wstring{} :
        (std::filesystem::path(folder) / L"Qiewer.log").wstring();
}

void AppendDiagnosticLog(const wchar_t* category, const std::wstring& message) noexcept {
    try {
        const std::wstring path = DiagnosticLogPath();
        if (path.empty()) return;
        // Build/convert the complete line before taking the SRW lock. Allocation
        // failures must never leave the process-wide diagnostics lock held.
        const std::wstring line = L"[" + TimestampText() + L"][" +
            (category ? category : L"INFO") + L"][pid=" +
            std::to_wstring(GetCurrentProcessId()) + L"][tid=" +
            std::to_wstring(GetCurrentThreadId()) + L"] " + message + L"\r\n";
        const int bytesNeeded = WideCharToMultiByte(CP_UTF8, 0, line.c_str(),
            static_cast<int>(line.size()), nullptr, 0, nullptr, nullptr);
        if (bytesNeeded <= 0) return;
        std::string utf8(static_cast<std::size_t>(bytesNeeded), '\0');
        WideCharToMultiByte(CP_UTF8, 0, line.c_str(), static_cast<int>(line.size()),
            utf8.data(), bytesNeeded, nullptr, nullptr);

        // Never block in diagnostics. If a fault occurs while this thread already
        // owns the SRW lock, a blocking reacquire from CrashFilter would deadlock.
        // Dropping one diagnostic line is safer than hanging the process forever.
        if (!TryAcquireSRWLockExclusive(&gLogLock)) {
            if (IsControlledTimingCategory(category)) RetainTimingLine(std::move(utf8));
            return;
        }
        struct LockRelease {
            ~LockRelease() { ReleaseSRWLockExclusive(&gLogLock); }
        } lockRelease;
        // Keep one append handle for the process lifetime. Verbose navigation
        // diagnostics are emitted several times per frame; opening and closing the
        // log for every line made the diagnostics path itself part of input latency.
        // The handle remains shareable for readers/deletion, and a failed write
        // invalidates it so the next diagnostic can reopen cleanly.
        if (gLogFile == INVALID_HANDLE_VALUE || gLogFilePath != path) {
            if (gLogFile != INVALID_HANDLE_VALUE) CloseHandle(gLogFile);
            gLogFile = CreateFileW(path.c_str(), FILE_APPEND_DATA | FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            gLogFilePath = gLogFile != INVALID_HANDLE_VALUE ? path : std::wstring{};
        }
        // Rotate only at the size boundary. A second process may have rotated
        // the mapped file already; reopen the current path before rechecking.
        // Failure to rename (e.g. a reader denying delete) leaves the original
        // intact and subsequent writes retry rather than disabling logging.
        constexpr LONGLONG kLogLimit = 8ll * 1024 * 1024;
        LARGE_INTEGER logSize{};
        if (gLogFile != INVALID_HANDLE_VALUE && GetFileSizeEx(gLogFile, &logSize) &&
            logSize.QuadPart >= kLogLimit) {
            const std::wstring backup = path + L".1";
            HANDLE rotation = CreateMutexW(nullptr, FALSE, L"Local\\Qiewer.DiagnosticLogRotation");
            if (rotation) {
                const DWORD wait = WaitForSingleObject(rotation, 0u);
                if (wait == WAIT_OBJECT_0 || wait == WAIT_ABANDONED) {
                    CloseHandle(gLogFile);
                    gLogFile = CreateFileW(path.c_str(), FILE_APPEND_DATA | FILE_READ_ATTRIBUTES,
                        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                        nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                    if (gLogFile != INVALID_HANDLE_VALUE &&
                        GetFileSizeEx(gLogFile, &logSize) && logSize.QuadPart >= kLogLimit) {
                        CloseHandle(gLogFile);
                        gLogFile = INVALID_HANDLE_VALUE;
                        (void)MoveFileExW(path.c_str(), backup.c_str(), MOVEFILE_REPLACE_EXISTING);
                        gLogFile = CreateFileW(path.c_str(), FILE_APPEND_DATA | FILE_READ_ATTRIBUTES,
                            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                            nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                    }
                    ReleaseMutex(rotation);
                }
                CloseHandle(rotation);
            }
        }
        if (gLogFile != INVALID_HANDLE_VALUE) {
            while (!gPendingTimingLines.empty()) {
                const auto& pending = gPendingTimingLines.front();
                DWORD pendingWritten = 0u;
                if (!WriteFile(gLogFile, pending.data(), static_cast<DWORD>(pending.size()), &pendingWritten, nullptr) ||
                    pendingWritten != pending.size()) {
                    CloseHandle(gLogFile);
                    gLogFile = INVALID_HANDLE_VALUE;
                    break;
                }
                gPendingTimingBytes -= pending.size();
                gPendingTimingLines.pop_front();
            }
        }
        if (gLogFile != INVALID_HANDLE_VALUE) {
            DWORD written = 0;
            if (!WriteFile(gLogFile, utf8.data(), static_cast<DWORD>(utf8.size()), &written, nullptr)) {
                CloseHandle(gLogFile);
                gLogFile = INVALID_HANDLE_VALUE;
                gLogFilePath.clear();
            }
        }
    } catch (...) {
        // Diagnostics must never be able to crash the viewer.
    }
}

void PrepareCurrentThreadCrashDiagnostics() noexcept {
    // Reserve emergency stack for SEH/minidump handling. This does not hide a
    // stack-overflow bug; it makes the fault diagnosable instead of letting the
    // crash reporter itself run out of stack while handling 0xC00000FD.
    ULONG guarantee = 64u * 1024u;
    SetThreadStackGuarantee(&guarantee);
}

bool VerboseDiagnosticsEnabled() noexcept {
    static const bool enabled = []() noexcept {
        wchar_t value[8]{};
        const DWORD length = ::qiewer::test_hooks::ReadEnvironmentVariable(
            L"QIEWER_VERBOSE_DIAGNOSTICS", value, static_cast<DWORD>(std::size(value)));
        return length > 0u && value[0] != L'0';
    }();
    return enabled;
}

void AppendDiagnosticLogVerbose(const wchar_t* category, const std::wstring& message) noexcept {
    if (VerboseDiagnosticsEnabled()) AppendDiagnosticLog(category, message);
}

void InstallCrashDiagnostics() {
    PrepareCurrentThreadCrashDiagnostics();
    bool expected = false;
    if (!gInstalled.compare_exchange_strong(expected, true)) return;
    // Do not touch the filesystem on normal startup. Log-directory creation and
    // dbghelp loading are deferred until an actual diagnostic/crash requires them.
    SetUnhandledExceptionFilter(CrashFilter);
    std::set_terminate(TerminateHandler);
}

}  // namespace fasticc
