#include "raw_jpeg_browse_preference.h"

#include <windows.h>

#include <cwchar>
#include <initializer_list>
#include <iostream>
#include <string>
#include <vector>

namespace {

constexpr DWORD kWaitMilliseconds = 30000;
constexpr DWORD kCrashExitCode = 0xE7;

class TestFailure {};

[[noreturn]] void Fail(const std::wstring& message) {
    std::wcerr << L"FAIL: " << message << L" (GetLastError=" << GetLastError() << L")\n";
    throw TestFailure{};
}

void Check(bool condition, const wchar_t* message) {
    if (!condition) Fail(message);
}

class UniqueHandle {
public:
    explicit UniqueHandle(HANDLE handle = nullptr) noexcept : handle_(handle) {}
    UniqueHandle(const UniqueHandle&) = delete;
    UniqueHandle& operator=(const UniqueHandle&) = delete;

    UniqueHandle(UniqueHandle&& other) noexcept : handle_(other.handle_) {
        other.handle_ = nullptr;
    }
    UniqueHandle& operator=(UniqueHandle&& other) noexcept {
        if (this != &other) {
            Reset();
            handle_ = other.handle_;
            other.handle_ = nullptr;
        }
        return *this;
    }

    ~UniqueHandle() { Reset(); }

    explicit operator bool() const noexcept { return handle_ != nullptr; }
    HANDLE Get() const noexcept { return handle_; }

private:
    void Reset() noexcept {
        if (handle_) CloseHandle(handle_);
        handle_ = nullptr;
    }

    HANDLE handle_ = nullptr;
};

HANDLE CreateTestEvent(const std::wstring& name) {
    SetLastError(ERROR_SUCCESS);
    HANDLE event = CreateEventW(nullptr, TRUE, FALSE, name.c_str());
    if (event && GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(event);
        SetLastError(ERROR_ALREADY_EXISTS);
        return nullptr;
    }
    return event;
}

bool SignalNamedEvent(const std::wstring& name) {
    UniqueHandle event(OpenEventW(EVENT_MODIFY_STATE, FALSE, name.c_str()));
    return event && SetEvent(event.Get()) == TRUE;
}

bool WaitNamedEvent(const std::wstring& name) {
    UniqueHandle event(OpenEventW(SYNCHRONIZE, FALSE, name.c_str()));
    return event && WaitForSingleObject(event.Get(), kWaitMilliseconds) == WAIT_OBJECT_0;
}

std::wstring ModulePath() {
    std::vector<wchar_t> buffer(512);
    for (;;) {
        const DWORD length = GetModuleFileNameW(nullptr, buffer.data(), static_cast<DWORD>(buffer.size()));
        if (length == 0) return {};
        if (length + 1 < buffer.size()) return std::wstring(buffer.data(), length);
        buffer.resize(buffer.size() * 2);
    }
}

// Quote one argument according to the CommandLineToArgvW backslash rules.
std::wstring QuoteArgument(const std::wstring& value) {
    std::wstring quoted = L"\"";
    std::size_t backslashes = 0;
    for (const wchar_t character : value) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        if (character == L'\"') {
            quoted.append(backslashes * 2 + 1, L'\\');
            quoted.push_back(character);
            backslashes = 0;
            continue;
        }
        quoted.append(backslashes, L'\\');
        backslashes = 0;
        quoted.push_back(character);
    }
    quoted.append(backslashes * 2, L'\\');
    quoted.push_back(L'\"');
    return quoted;
}

std::wstring BuildCommandLine(const std::wstring& executable,
                              std::initializer_list<std::wstring> arguments) {
    std::wstring command = QuoteArgument(executable);
    for (const std::wstring& argument : arguments) {
        command.push_back(L' ');
        command += QuoteArgument(argument);
    }
    return command;
}

class ChildProcess {
public:
    ChildProcess() = default;
    ChildProcess(const ChildProcess&) = delete;
    ChildProcess& operator=(const ChildProcess&) = delete;
    ~ChildProcess() {
        if (!process_) return;
        if (WaitForSingleObject(process_.Get(), 0) == WAIT_TIMEOUT) {
            TerminateProcess(process_.Get(), 1);
            WaitForSingleObject(process_.Get(), kWaitMilliseconds);
        }
    }

    bool Launch(const std::wstring& executable,
                std::initializer_list<std::wstring> arguments) {
        std::wstring command = BuildCommandLine(executable, arguments);
        std::vector<wchar_t> mutableCommand(command.begin(), command.end());
        mutableCommand.push_back(L'\0');

        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION processInfo{};
        if (!CreateProcessW(executable.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE,
                            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT, nullptr, nullptr,
                            &startup, &processInfo)) {
            std::wcerr << L"FAIL: CreateProcessW error=" << GetLastError() << L"\n";
            return false;
        }
        process_ = UniqueHandle(processInfo.hProcess);
        thread_ = UniqueHandle(processInfo.hThread);
        return true;
    }

    void ExpectExit(DWORD expected, const wchar_t* message) {
        Check(process_.Get() != nullptr, L"child process handle is available");
        const DWORD waitResult = WaitForSingleObject(process_.Get(), kWaitMilliseconds);
        if (waitResult != WAIT_OBJECT_0) {
            Fail(std::wstring(message) + L" did not exit within the timeout");
        }
        DWORD exitCode = 0;
        Check(GetExitCodeProcess(process_.Get(), &exitCode) == TRUE, L"read child process exit code");
        if (exitCode != expected) {
            Fail(std::wstring(message) + L" returned " + std::to_wstring(exitCode) +
                 L", expected " + std::to_wstring(expected));
        }
    }

private:
    UniqueHandle process_;
    UniqueHandle thread_;
};

std::wstring UniqueNameToken() {
    static LONG sequence = 0;
    const LONG serial = InterlockedIncrement(&sequence);
    return std::to_wstring(GetCurrentProcessId()) + L"." +
        std::to_wstring(GetTickCount64()) + L"." + std::to_wstring(serial);
}

int RunChild(int argc, wchar_t** argv) {
    if (argc < 5 || std::wcscmp(argv[1], L"--child") != 0) return 2;

    const std::wstring mappingName = argv[2];
    const std::wstring mode = argv[3];
    fasticc::RawJpegBrowsePreference preference;
    if (!preference.Initialize(mappingName.c_str())) return 10;

    if (mode == L"a") {
        if (argc != 6 || preference.PreferRaw()) return 11;
        preference.SetPreferRaw(true);
        if (!preference.PreferRaw() || !SignalNamedEvent(argv[4]) ||
            !WaitNamedEvent(argv[5])) return 12;
        return preference.PreferRaw() ? 0 : 13;
    }

    if (mode == L"b") {
        if (argc != 6) return 20;
        const bool sawRaw = preference.PreferRaw();
        if (!SignalNamedEvent(argv[4])) return 21;
        if (!sawRaw || !WaitNamedEvent(argv[5])) return 22;
        return preference.PreferRaw() ? 0 : 23;
    }

    if (mode == L"crash") {
        if (argc != 5 || preference.PreferRaw()) return 30;
        preference.SetPreferRaw(true);
        if (!preference.PreferRaw() || !SignalNamedEvent(argv[4])) return 31;
        if (!TerminateProcess(GetCurrentProcess(), kCrashExitCode)) return 32;
        return 33;
    }

    return 3;
}

void CheckDefaultJpg(const std::wstring& mappingName, const wchar_t* context) {
    fasticc::RawJpegBrowsePreference preference;
    Check(preference.Initialize(mappingName.c_str()), context);
    Check(!preference.PreferRaw(), L"a new mapping defaults to JPG");
}

int RunParent() {
    try {
        const std::wstring token = UniqueNameToken();
        const std::wstring mappingName = L"Local\\Qiewer.RawJpegBrowsePreference.Test." + token;
        const std::wstring aReadyName = mappingName + L".AReady";
        const std::wstring aReleaseName = mappingName + L".ARelease";
        const std::wstring bReadyName = mappingName + L".BReady";
        const std::wstring bCheckName = mappingName + L".BCheck";

        // Confirm the test-only mapping is created as JPG before any child sets RAW.
        CheckDefaultJpg(mappingName, L"initialize the test-only mapping");

        UniqueHandle aReady(CreateTestEvent(aReadyName));
        UniqueHandle aRelease(CreateTestEvent(aReleaseName));
        UniqueHandle bReady(CreateTestEvent(bReadyName));
        UniqueHandle bCheck(CreateTestEvent(bCheckName));
        Check(aReady.Get() != nullptr && aRelease.Get() != nullptr &&
                  bReady.Get() != nullptr && bCheck.Get() != nullptr,
              L"create test synchronization events");

        const std::wstring executable = ModulePath();
        Check(!executable.empty(), L"resolve test executable path");

        ChildProcess processA;
        Check(processA.Launch(executable, {L"--child", mappingName, L"a", aReadyName, aReleaseName}),
              L"launch process A");
        Check(WaitForSingleObject(aReady.Get(), kWaitMilliseconds) == WAIT_OBJECT_0,
              L"process A sets RAW and becomes ready");

        ChildProcess processB;
        Check(processB.Launch(executable, {L"--child", mappingName, L"b", bReadyName, bCheckName}),
              L"launch process B");
        Check(WaitForSingleObject(bReady.Get(), kWaitMilliseconds) == WAIT_OBJECT_0,
              L"process B joins and reads RAW");

        // A releases its mapping handle. B still owns the same mapping object and
        // checks the preference only after A has fully exited.
        Check(SetEvent(aRelease.Get()) == TRUE, L"release process A");
        processA.ExpectExit(0, L"process A");
        Check(SetEvent(bCheck.Get()) == TRUE, L"ask process B to re-read after A exits");
        processB.ExpectExit(0, L"process B retained RAW after process A exit");

        // Once the last normal host closes its handle, the named mapping object is
        // gone and a new instance receives the zero initialized JPG preference.
        CheckDefaultJpg(mappingName, L"reopen mapping after normal host shutdown");

        // Terminate a second host without running C++ destructors. The kernel must
        // still close its mapping handle so the next instance starts at JPG.
        const std::wstring crashReadyName = mappingName + L".CrashReady";
        CheckDefaultJpg(mappingName, L"reinitialize the single test mapping before abnormal exit");
        UniqueHandle crashReady(CreateTestEvent(crashReadyName));
        Check(crashReady.Get() != nullptr, L"create crash synchronization event");

        ChildProcess crashedProcess;
        Check(crashedProcess.Launch(executable,
                                    {L"--child", mappingName, L"crash", crashReadyName}),
              L"launch abnormal-exit process");
        Check(WaitForSingleObject(crashReady.Get(), kWaitMilliseconds) == WAIT_OBJECT_0,
              L"abnormal-exit process owns the mapping before termination");
        crashedProcess.ExpectExit(kCrashExitCode, L"abnormal-exit process");
        CheckDefaultJpg(mappingName, L"reopen mapping after abnormal host exit");

        std::wcout << L"RAW_JPEG_BROWSE_PREFERENCE=PASS\n";
        return 0;
    } catch (const TestFailure&) {
        return 1;
    }
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc > 1 && std::wcscmp(argv[1], L"--child") == 0) return RunChild(argc, argv);
    return RunParent();
}
