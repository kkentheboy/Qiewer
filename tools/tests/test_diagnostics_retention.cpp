#include "diagnostics.h"
#include <windows.h>
#include <filesystem>
#include <fstream>
#include <string>
#include <iostream>
#include <iterator>

int wmain(int argc, wchar_t** argv) {
    namespace fs = std::filesystem;
    if (argc == 2 && std::wstring(argv[1]) == L"--verbose-child") {
        const auto childLog = fs::path(fasticc::DiagnosticLogPath());
        fasticc::AppendDiagnosticLogVerbose(L"JPEG_TRACE", L"verbose-child-marker");
        std::ifstream input(childLog, std::ios::binary);
        const std::string content((std::istreambuf_iterator<char>(input)), {});
        return content.find("verbose-child-marker") != std::string::npos ? 0 : 10;
    }
    const auto root = fs::temp_directory_path() / (L"QiewerDiagnostics-" +
        std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    fs::create_directories(root);
    if (!SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", root.c_str())) return 1;
    SetEnvironmentVariableW(L"QIEWER_VERBOSE_DIAGNOSTICS", L"0");
    const auto log = fs::path(fasticc::DiagnosticLogPath());
    const auto backup = fs::path(log.wstring() + L".1");
    fasticc::AppendDiagnosticLogVerbose(L"JPEG_TRACE", L"must not be recorded");
    if (fs::exists(log)) return 2;
    // A separate process is required because the verbosity flag is cached.
    SetEnvironmentVariableW(L"QIEWER_VERBOSE_DIAGNOSTICS", L"1");
    wchar_t exe[32768]{};
    if (!GetModuleFileNameW(nullptr, exe, static_cast<DWORD>(std::size(exe)))) return 7;
    std::wstring command = L"\"" + std::wstring(exe) + L"\" --verbose-child";
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION child{};
    if (!CreateProcessW(exe, command.data(), nullptr, nullptr, FALSE, 0u, nullptr, nullptr,
            &startup, &child)) return 8;
    const DWORD wait = WaitForSingleObject(child.hProcess, 15000u);
    DWORD exitCode = 1u;
    if (wait != WAIT_OBJECT_0) {
        // This is the retained handle of our own fixture child, never a user process.
        TerminateProcess(child.hProcess, 11u);
        WaitForSingleObject(child.hProcess, 5000u);
    }
    GetExitCodeProcess(child.hProcess, &exitCode);
    CloseHandle(child.hThread);
    CloseHandle(child.hProcess);
    if (wait != WAIT_OBJECT_0 || exitCode != 0u) return 9;
    SetEnvironmentVariableW(L"QIEWER_VERBOSE_DIAGNOSTICS", L"0");
    const std::wstring payload(1024u * 1024u, L'x');
    for (int i = 0; i < 10; ++i) fasticc::AppendDiagnosticLog(L"RETENTION_TEST", payload);
    if (!fs::exists(backup) || !fs::exists(log) || fs::file_size(backup) < 8ull * 1024 * 1024 ||
        fs::file_size(log) >= 8ull * 1024 * 1024) return 3;
    HANDLE blocked = CreateFileW(backup.c_str(), GENERIC_READ, FILE_SHARE_READ,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (blocked == INVALID_HANDLE_VALUE) return 4;
    for (int i = 0; i < 10; ++i) fasticc::AppendDiagnosticLog(L"ROTATION_BLOCKED", payload);
    CloseHandle(blocked);
    fasticc::AppendDiagnosticLog(L"ROTATION_RETRY", L"retry");
    if (!fs::exists(log) || fs::file_size(log) >= 8ull * 1024 * 1024) return 5;
    for (int i = 1; i <= 7; ++i) {
        std::ofstream dump(log.parent_path() / (L"crash_20261213_103000_" + std::to_wstring(i) + L".dmp"), std::ios::binary);
        dump << "fixture";
    }
    std::ofstream(log.parent_path() / L"unrelated.dmp") << "preserve";
    fasticc::PruneDiagnosticDumpsForTest();
    unsigned retained = 0;
    for (const auto& entry : fs::directory_iterator(log.parent_path()))
        if (entry.path().filename().wstring().rfind(L"crash_", 0u) == 0u) ++retained;
    if (retained != 5u || !fs::exists(log.parent_path() / L"unrelated.dmp")) return 6;
    std::error_code error;
    fs::remove_all(root, error);
    std::cout << "Diagnostic retention PASS\n";
    return 0;
}
