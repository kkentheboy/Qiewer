#include "editor_integration.h"

#include <commdlg.h>
#include <shellapi.h>
#include <filesystem>
#include <vector>
#include <algorithm>
#include <cwctype>

namespace fasticc {
namespace {

bool FileExists(const std::wstring& path) {
    const DWORD attributes = GetFileAttributesW(path.c_str());
    return attributes != INVALID_FILE_ATTRIBUTES &&
        (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

std::wstring ReadRegistryString(HKEY root, const std::wstring& subkey, const wchar_t* valueName) {
    HKEY key = nullptr;
    if (RegOpenKeyExW(root, subkey.c_str(), 0, KEY_QUERY_VALUE, &key) != ERROR_SUCCESS) return {};
    DWORD type = 0, bytes = 0;
    if (RegQueryValueExW(key, valueName, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS ||
        (type != REG_SZ && type != REG_EXPAND_SZ) || bytes < sizeof(wchar_t)) {
        RegCloseKey(key); return {};
    }
    std::vector<wchar_t> buffer(bytes / sizeof(wchar_t) + 2u, L'\0');
    if (RegQueryValueExW(key, valueName, nullptr, &type,
        reinterpret_cast<BYTE*>(buffer.data()), &bytes) != ERROR_SUCCESS) {
        RegCloseKey(key); return {};
    }
    RegCloseKey(key);
    std::wstring value(buffer.data());
    if (type == REG_EXPAND_SZ) {
        std::vector<wchar_t> expanded(32768, L'\0');
        const DWORD count = ExpandEnvironmentStringsW(value.c_str(), expanded.data(),
            static_cast<DWORD>(expanded.size()));
        if (count > 0 && count < expanded.size()) value = expanded.data();
    }
    return value;
}

int VersionScore(const std::wstring& name) {
    int best = 0;
    for (std::size_t index = 0; index < name.size();) {
        if (!iswdigit(name[index])) { ++index; continue; }
        int value = 0;
        while (index < name.size() && iswdigit(name[index])) {
            const int digit = name[index] - L'0';
            value = value > 100000 ? value : value * 10 + digit;
            ++index;
        }
        best = std::max(best, value);
    }
    return best;
}

std::wstring DetectAdobeExecutable(
    const wchar_t* executableName,
    const wchar_t* productNeedle,
    const std::function<bool()>& shouldCancel) {
    const std::wstring appPathKey =
        L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\App Paths\\" + std::wstring(executableName);
    for (HKEY root : {HKEY_CURRENT_USER, HKEY_LOCAL_MACHINE}) {
        if (shouldCancel && shouldCancel()) return {};
        const std::wstring path = ReadRegistryString(root, appPathKey, nullptr);
        if (FileExists(path)) return path;
    }

    struct Candidate { int version = 0; std::filesystem::path path; };
    std::vector<Candidate> candidates;
    auto scanProgramFiles = [&](const wchar_t* variable) {
        if (shouldCancel && shouldCancel()) return;
        std::vector<wchar_t> folder(32768u, L'\0');
        if (GetEnvironmentVariableW(variable, folder.data(), static_cast<DWORD>(folder.size())) == 0) return;
        const std::filesystem::path adobeRoot = std::filesystem::path(folder.data()) / L"Adobe";
        std::error_code error;
        if (!std::filesystem::exists(adobeRoot, error)) return;
        for (const auto& entry : std::filesystem::directory_iterator(adobeRoot, error)) {
            if (shouldCancel && shouldCancel()) return;
            if (error) { error.clear(); break; }
            const bool directory = entry.is_directory(error);
            if (error) { error.clear(); continue; }
            if (!directory) continue;
            const std::wstring name = entry.path().filename().wstring();
            if (productNeedle && *productNeedle) {
                std::wstring lowerName = name;
                std::wstring lowerNeedle = productNeedle;
                std::transform(lowerName.begin(), lowerName.end(), lowerName.begin(), [](wchar_t ch) {
                    return static_cast<wchar_t>(std::towlower(ch));
                });
                std::transform(lowerNeedle.begin(), lowerNeedle.end(), lowerNeedle.begin(), [](wchar_t ch) {
                    return static_cast<wchar_t>(std::towlower(ch));
                });
                if (lowerName.find(lowerNeedle) == std::wstring::npos) continue;
            }
            const auto addCandidateIfPresent = [&](const std::filesystem::path& executable) {
                std::error_code existsError;
                const bool exists = std::filesystem::exists(executable, existsError);
                if (!existsError && exists) candidates.push_back(Candidate{VersionScore(name), executable});
            };
            addCandidateIfPresent(entry.path() / executableName);
            if (_wcsicmp(executableName, L"Illustrator.exe") == 0) {
                addCandidateIfPresent(
                    entry.path() / L"Support Files" / L"Contents" / L"Windows" / executableName);
            }
        }
    };
    scanProgramFiles(L"ProgramFiles");
    if (shouldCancel && shouldCancel()) return {};
    scanProgramFiles(L"ProgramW6432");
    if (shouldCancel && shouldCancel()) return {};
    scanProgramFiles(L"ProgramFiles(x86)");
    std::sort(candidates.begin(), candidates.end(), [](const Candidate& left, const Candidate& right) {
        if (left.version != right.version) return left.version > right.version;
        return left.path.wstring() > right.path.wstring();
    });
    return candidates.empty() ? std::wstring{} : candidates.front().path.wstring();
}

} // namespace

DetectedEditors DetectInstalledEditors(const std::function<bool()>& shouldCancel) {
    DetectedEditors result;
    result.photoshop = DetectAdobeExecutable(L"Photoshop.exe", L"Photoshop", shouldCancel);
    if (shouldCancel && shouldCancel()) return {};
    result.lightroom = DetectAdobeExecutable(L"Lightroom.exe", L"Lightroom", shouldCancel);
    if (shouldCancel && shouldCancel()) return {};
    result.illustrator = DetectAdobeExecutable(L"Illustrator.exe", L"Illustrator", shouldCancel);
    if (shouldCancel && shouldCancel()) return {};
    return result;
}

std::wstring EditorExecutableDisplayName(const std::wstring& executable) {
    if (executable.empty()) return L"未设置";
    std::wstring leaf = std::filesystem::path(executable).stem().wstring();
    if (_wcsicmp(leaf.c_str(), L"Photoshop") == 0) return L"Photoshop";
    if (_wcsicmp(leaf.c_str(), L"Lightroom") == 0) return L"Lightroom Classic";
    if (_wcsicmp(leaf.c_str(), L"Illustrator") == 0) return L"Illustrator";
    return leaf.empty() ? L"未设置" : leaf;
}

bool LaunchEditor(HWND owner, const std::wstring& executable, const std::wstring& filePath) {
    if (executable.empty() || !FileExists(executable)) return false;
    const std::wstring parameters = filePath.empty() ? std::wstring{} : L"\"" + filePath + L"\"";
    const HINSTANCE result = ShellExecuteW(owner, L"open", executable.c_str(),
        parameters.empty() ? nullptr : parameters.c_str(), nullptr, SW_SHOWNORMAL);
    return reinterpret_cast<INT_PTR>(result) > 32;
}

bool BrowseForExecutable(HWND owner, std::wstring& selectedPath) {
    std::vector<wchar_t> buffer(32768, L'\0');
    if (!selectedPath.empty()) wcsncpy_s(buffer.data(), buffer.size(), selectedPath.c_str(), _TRUNCATE);
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = owner;
    dialog.lpstrFile = buffer.data();
    dialog.nMaxFile = static_cast<DWORD>(buffer.size());
    dialog.lpstrFilter = L"程序 (*.exe)\0*.exe\0所有文件 (*.*)\0*.*\0\0";
    dialog.lpstrTitle = L"选择编辑程序";
    dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetOpenFileNameW(&dialog)) return false;
    selectedPath = buffer.data();
    return !selectedPath.empty();
}

} // namespace fasticc
