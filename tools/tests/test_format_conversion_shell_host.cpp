// Independent COM host: no registration, Explorer injection or registry access.
#include <windows.h>
#include <shlobj.h>
#include <tlhelp32.h>
#include <commctrl.h>
#include <filesystem>
#include <iostream>
#include <string>
#include <vector>
#include "../../src/shell_integration/qiewer_shell_selection.cpp"

namespace {
constexpr CLSID kConversionClass = {0x4b109c7b, 0xe95f, 0x4c82,
    {0x94, 0x05, 0x65, 0xeb, 0x6d, 0xbd, 0x64, 0xc1}};
struct WindowSearch { DWORD pid; HWND window = nullptr; unsigned int count = 0; };
BOOL CALLBACK FindBatchWindow(HWND window, LPARAM parameter) {
    auto& search = *reinterpret_cast<WindowSearch*>(parameter);
    DWORD pid = 0;
    GetWindowThreadProcessId(window, &pid);
    wchar_t name[100]{};
    if (pid == search.pid && IsWindowVisible(window) && GetClassNameW(window, name, 100) &&
        wcscmp(name, L"QiewerBatchConversionDialog") == 0) {
        search.window = window;
        ++search.count;
    }
    return TRUE;
}
HANDLE FindOwnedChild(const std::wstring& expected, DWORD& childPid, DWORD parentPid) {
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return nullptr;
    PROCESSENTRY32W entry{};
    entry.dwSize = sizeof(entry);
    HANDLE result = nullptr;
    if (Process32FirstW(snapshot, &entry)) do {
        if (entry.th32ParentProcessID != parentPid) continue;
        HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE | PROCESS_TERMINATE,
            FALSE, entry.th32ProcessID);
        if (!process) continue;
        wchar_t path[32768]{};
        DWORD length = 32768;
        if (QueryFullProcessImageNameW(process, 0, path, &length) &&
            _wcsicmp(path, expected.c_str()) == 0) {
            result = process;
            childPid = entry.th32ProcessID;
            break;
        }
        CloseHandle(process);
    } while (Process32NextW(snapshot, &entry));
    CloseHandle(snapshot);
    return result;
}
}

int wmain(int argc, wchar_t** argv) {
    if (argc == 2 && wcscmp(argv[1], L"--quote-only") == 0) {
        const std::vector<std::wstring> paths = {
            L"", L"C:\\", L"C:\\photo folder\\", L"C:\\photo folder\\a.jpg",
            L"\\\\server\\share\\", L"quoted\"value", L"C:\\double\\\\"};
        std::wstring command = L"host.exe";
        for (const auto& path : paths) {
            command += L" " + qiewer::shell_integration::QuoteShellArgument(path);
        }
        int count = 0;
        LPWSTR* parsed = CommandLineToArgvW(command.c_str(), &count);
        bool passed = parsed && count == static_cast<int>(paths.size() + 1u);
        for (std::size_t i = 0; passed && i < paths.size(); ++i) passed = paths[i] == parsed[i + 1u];
        if (parsed) LocalFree(parsed);
        std::cout << (passed ? "PASS" : "FAIL") << ": shell arguments round-trip without launching a viewer\n";
        return passed ? 0 : 1;
    }
    if (argc != 4 && argc != 5) return 2;
    const bool localServer = argc == 5;
    const std::filesystem::path dll = std::filesystem::absolute(argv[1]);
    const std::filesystem::path source = std::filesystem::absolute(argv[2]);
    const std::filesystem::path root = std::filesystem::absolute(argv[3]) /
        (L"host-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
    std::filesystem::create_directories(root);
    const auto first = root / (L"first photo" + source.extension().wstring());
    const auto second = root / (L"second photo" + source.extension().wstring());
    std::filesystem::copy_file(source, first);
    std::filesystem::copy_file(source, second);
    SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST", L"1");
    SetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", root.c_str());
    SetEnvironmentVariableW(L"TEMP", root.c_str());
    SetEnvironmentVariableW(L"TMP", root.c_str());
    if (FAILED(CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED))) return 3;
    HMODULE module = localServer ? nullptr : LoadLibraryW(dll.c_str());
    if (!localServer && !module) return 4;
    PROCESS_INFORMATION server{};
    HANDLE ready = nullptr;
    CLSID isolated{};
    bool serverReady = true;
    if (localServer) {
        CoCreateGuid(&isolated);
        wchar_t guid[50]{}; StringFromGUID2(isolated, guid, 50);
        const std::wstring eventName = L"Local\\QiewerShellHostTest-" + std::to_wstring(GetCurrentProcessId());
        ready = CreateEventW(nullptr, TRUE, FALSE, eventName.c_str());
        std::wstring command = L"\"" + dll.wstring() + L"\" --isolated-test " + guid + L" \"" + eventName + L"\"";
        STARTUPINFOW startup{}; startup.cb = sizeof(startup);
        serverReady = ready && CreateProcessW(dll.c_str(), command.data(), nullptr, nullptr,
            FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &startup, &server);
        if (serverReady) serverReady = WaitForSingleObject(ready, 10000) == WAIT_OBJECT_0;
    }
    using GetClassObject = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
    const auto getClass = module ? reinterpret_cast<GetClassObject>(GetProcAddress(module, "DllGetClassObject")) : nullptr;
    IClassFactory* factory = nullptr;
    IDropTarget* target = nullptr;
    IDataObject* data = nullptr;
    PIDLIST_ABSOLUTE folder = ILCreateFromPathW(root.c_str());
    PIDLIST_ABSOLUTE firstId = ILCreateFromPathW(first.c_str());
    PIDLIST_ABSOLUTE secondId = ILCreateFromPathW(second.c_str());
    bool passed = (localServer ? serverReady : getClass != nullptr) && folder && firstId && secondId;
    HRESULT hr = E_FAIL;
    if (passed && localServer) hr = CoCreateInstance(isolated, nullptr, CLSCTX_LOCAL_SERVER, IID_PPV_ARGS(&target));
    else if (passed) {
        hr = getClass(kConversionClass, IID_PPV_ARGS(&factory));
        if (SUCCEEDED(hr)) hr = factory->CreateInstance(nullptr, IID_PPV_ARGS(&target));
    }
    if (SUCCEEDED(hr)) {
        PCUITEMID_CHILD children[] = {ILFindLastID(firstId), ILFindLastID(secondId)};
        hr = SHCreateDataObject(folder, 2, children, nullptr, IID_PPV_ARGS(&data));
    }
    DWORD effect = DROPEFFECT_COPY;
    POINTL point{};
    if (SUCCEEDED(hr)) hr = target->DragEnter(data, 0, point, &effect);
    passed = SUCCEEDED(hr) && effect == DROPEFFECT_COPY;
    if (passed) hr = target->Drop(data, 0, point, &effect);
    passed = passed && SUCCEEDED(hr);
    DWORD pid = 0;
    HANDLE process = nullptr;
    WindowSearch search{};
    const ULONGLONG deadline = GetTickCount64() + 30000;
    while (passed && GetTickCount64() < deadline) {
        if (!process) process = FindOwnedChild((dll.parent_path() / L"Qiewer.exe").wstring(), pid,
            localServer ? server.dwProcessId : GetCurrentProcessId());
        if (process) {
            search = {pid};
            EnumWindows(FindBatchWindow, reinterpret_cast<LPARAM>(&search));
            if (search.window) break;
            if (WaitForSingleObject(process, 0) == WAIT_OBJECT_0) break;
        }
        Sleep(20);
    }
    passed = passed && process && search.window && search.count == 1;
    if (passed) {
        DWORD_PTR count = 0;
        passed = SendMessageTimeoutW(GetDlgItem(search.window, 6209), LVM_GETITEMCOUNT,
            0, 0, SMTO_ABORTIFHUNG, 5000, &count) && count == 2;
        if (source.extension() == L".psd" || source.extension() == L".psb") {
            wchar_t title[80]{};
            GetWindowTextW(search.window, title, 80);
            passed = passed && wcscmp(title, L"PSD / PSB 导出图片") == 0;
            const ULONGLONG exportDeadline = GetTickCount64() + 30000;
            bool exported = false;
            while (passed && GetTickCount64() < exportDeadline) {
                exported = (std::filesystem::exists(root / L"first photo.png") ||
                    std::filesystem::exists(root / L"first photo.jpg")) &&
                    (std::filesystem::exists(root / L"second photo.png") ||
                    std::filesystem::exists(root / L"second photo.jpg"));
                if (exported) break;
                Sleep(20);
            }
            passed = passed && exported;
        }
    }
    // The process is our direct child launched by this Drop call. Request normal
    // cancellation/close and wait for its executor; never terminate a user viewer.
    if (search.window) PostMessageW(search.window, WM_CLOSE, 0, 0);
    if (process) {
        const DWORD completion = WaitForSingleObject(process, 30000);
        if (completion == WAIT_TIMEOUT) {
            // This retained handle belongs only to our verified direct child.
            // A broken close must not leave a test-created viewer behind.
            TerminateProcess(process, 1);
            WaitForSingleObject(process, 5000);
        }
        passed = completion == WAIT_OBJECT_0 && passed;
        CloseHandle(process);
    }
    if (data) data->Release();
    if (target) target->Release();
    if (factory) factory->Release();
    CoTaskMemFree(secondId);
    CoTaskMemFree(firstId);
    CoTaskMemFree(folder);
    if (module) FreeLibrary(module);
    if (server.hProcess) {
        const DWORD completed = WaitForSingleObject(server.hProcess, 35000);
        if (completed != WAIT_OBJECT_0) { TerminateProcess(server.hProcess, 1); passed = false; }
        DWORD code = 1; GetExitCodeProcess(server.hProcess, &code);
        passed = passed && code == 0;
        CloseHandle(server.hProcess); CloseHandle(server.hThread);
    }
    if (ready) CloseHandle(ready);
    CoUninitialize();
    std::cout << (passed ? "PASS" : "FAIL")
        << (localServer ? ": isolated out-of-process RPC" : ": isolated in-process factory")
        << " conversion COM factory + CF_HDROP -> one two-row batch window\n";
    return passed ? 0 : 1;
}
