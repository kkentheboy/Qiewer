#include <Windows.h>

#include "ipc/model_worker_client_win.h"

#include <chrono>
#include <cwchar>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using fasticc::ipc::model3d::ModelWorkerClient;
using fasticc::ipc::model3d::SurfaceReply;

namespace {

bool Check(bool condition, const char* message) {
    if (condition) return true;
    std::cerr << "FAIL: " << message << '\n';
    return false;
}

std::wstring Quote(const std::wstring& value) {
    std::wstring out = L"\"";
    for (const wchar_t ch : value) {
        if (ch == L'\"') out += L"\\\"";
        else out.push_back(ch);
    }
    out += L"\"";
    return out;
}

std::wstring CurrentExecutable() {
    std::wstring path(32768u, L'\0');
    const DWORD count = GetModuleFileNameW(nullptr, path.data(), static_cast<DWORD>(path.size()));
    if (count == 0u || count >= path.size()) return {};
    path.resize(count);
    return path;
}

bool WaitForProcessExit(HANDLE process, DWORD timeoutMs = 5000u) {
    return process && WaitForSingleObject(process, timeoutMs) == WAIT_OBJECT_0;
}

struct TempTree final {
    fs::path root;
    TempTree() {
        wchar_t tempPath[MAX_PATH]{};
        const DWORD count = GetTempPathW(MAX_PATH, tempPath);
        if (count == 0u || count >= MAX_PATH) return;
        root = fs::path(tempPath) /
            (L"QiewerModelWorkerHostCrash_" + std::to_wstring(GetCurrentProcessId()) + L"_" +
             std::to_wstring(GetTickCount64()));
        std::error_code ec;
        fs::create_directories(root, ec);
    }
    ~TempTree() {
        if (root.empty()) return;
        std::error_code ec;
        fs::remove_all(root, ec);
    }
};

bool WriteTriangleObj(const fs::path& path) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << "o Triangle\n"
            "v 0 0 0\n"
            "v 1 0 0\n"
            "v 0 1 0\n"
            "vt 0 0\nvt 1 0\nvt 0 1\n"
            "vn 0 0 1\n"
            "f 1/1/1 2/2/1 3/3/1\n";
    return static_cast<bool>(file);
}

int HostCrashChild(const fs::path& model, const fs::path& pidFile) {
    ModelWorkerClient client;
    std::wstring error;
    SurfaceReply initialSurface;
    if (!client.LoadModel(model.wstring(), 77u, 320u, 240u, false, &initialSurface, error)) {
        std::wcerr << L"child worker load failed: " << error << L'\n';
        return 21;
    }
    SurfaceReply resizedSurface;
    error.clear();
    if (!client.ResizeModel(77u, 480u, 320u, resizedSurface, error)) {
        std::wcerr << L"child worker resize failed: " << error << L'\n';
        return 25;
    }
    if (initialSurface.surface.width != 320u || initialSurface.surface.height != 240u ||
        resizedSurface.surface.width != 480u || resizedSurface.surface.height != 320u ||
        resizedSurface.lease.resourceId == initialSurface.lease.resourceId) {
        std::wcerr << L"child worker resize returned an invalid lease.\n";
        return 26;
    }
    const DWORD workerPid = client.WorkerProcessId();
    if (workerPid == 0u) return 22;
    {
        std::ofstream file(pidFile, std::ios::binary | std::ios::trunc);
        file << workerPid << '\n';
        file.flush();
        if (!file) return 23;
    }

    // The parent intentionally terminates this host process. ModelWorkerClient's
    // kill-on-close job handle must then be closed by Windows and kill the worker.
    Sleep(INFINITE);
    return 24;
}

bool ReadWorkerPid(const fs::path& path, DWORD& pid) {
    std::ifstream file(path, std::ios::binary);
    unsigned long value = 0u;
    if (!(file >> value) || value == 0u) return false;
    pid = static_cast<DWORD>(value);
    return true;
}

} // namespace

int wmain(int argc, wchar_t** argv) {
    if (argc == 4 && std::wcscmp(argv[1], L"--host-crash-child") == 0) {
        return HostCrashChild(fs::path(argv[2]), fs::path(argv[3]));
    }

    TempTree temp;
    if (!Check(!temp.root.empty(), "failed to create host-crash temp tree")) return 1;
    const fs::path model = temp.root / L"triangle.obj";
    const fs::path pidFile = temp.root / L"worker.pid";
    if (!Check(WriteTriangleObj(model), "failed to create host-crash model fixture")) return 1;

    const std::wstring exe = CurrentExecutable();
    if (!Check(!exe.empty(), "failed to resolve host-crash test executable")) return 1;
    std::wstring command = Quote(exe) + L" --host-crash-child " + Quote(model.wstring()) + L" " + Quote(pidFile.wstring());
    std::vector<wchar_t> mutableCommand(command.begin(), command.end());
    mutableCommand.push_back(L'\0');

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    PROCESS_INFORMATION process{};
    if (!Check(CreateProcessW(
            exe.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW,
            nullptr, nullptr, &startup, &process) != FALSE,
        "failed to launch host-crash child")) {
        return 1;
    }
    CloseHandle(process.hThread);

    DWORD workerPid = 0u;
    bool reported = false;
    for (int attempt = 0; attempt < 100; ++attempt) {
        if (ReadWorkerPid(pidFile, workerPid)) {
            reported = true;
            break;
        }
        if (WaitForSingleObject(process.hProcess, 0u) == WAIT_OBJECT_0) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
    }
    if (!Check(reported, "host-crash child did not report worker pid")) {
        TerminateProcess(process.hProcess, 0xD120u);
        WaitForProcessExit(process.hProcess);
        CloseHandle(process.hProcess);
        return 1;
    }

    HANDLE worker = OpenProcess(SYNCHRONIZE, FALSE, workerPid);
    if (!Check(worker != nullptr, "could not observe worker before host crash")) {
        TerminateProcess(process.hProcess, 0xD121u);
        WaitForProcessExit(process.hProcess);
        CloseHandle(process.hProcess);
        return 1;
    }

    if (!Check(TerminateProcess(process.hProcess, 0xD122u) != FALSE && WaitForProcessExit(process.hProcess),
               "host crash injection did not terminate child")) {
        CloseHandle(worker);
        CloseHandle(process.hProcess);
        return 1;
    }
    CloseHandle(process.hProcess);

    if (!Check(WaitForProcessExit(worker), "host crash left isolated 3D worker alive")) {
        CloseHandle(worker);
        return 1;
    }
    CloseHandle(worker);

    std::cout << "Qiewer model worker host-crash cleanup: PASS\n";
    return 0;
}
