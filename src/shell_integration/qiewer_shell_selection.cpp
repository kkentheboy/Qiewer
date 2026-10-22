#include "qiewer_shell_selection.h"
#include "../../external/QiewerAdvancedPreview/preview/include/qiewer_preview/format_catalogue.h"

#include <shellapi.h>

#include <algorithm>
#include <array>
#include <cwctype>
#include <filesystem>
#include <string_view>

namespace qiewer::shell_integration {
namespace {

constexpr std::size_t kMaxModulePath = 32768u;
constexpr std::size_t kMaxCreateProcessCommand = 32767u;

bool IsUnifiedOpenShellPathSupported(const std::wstring& path) noexcept {
    try {
        std::wstring extension = std::filesystem::path(path).extension().wstring();
        std::transform(extension.begin(), extension.end(), extension.begin(), [](wchar_t value) {
            return static_cast<wchar_t>(towlower(value));
        });
        static constexpr std::array<std::wstring_view, 64> kExtensions = {
            L".jpg", L".jpeg", L".jpe", L".jfif", L".png", L".bmp", L".dib", L".rle",
            L".tif", L".tiff", L".webp", L".heic", L".heif", L".avif", L".jxr", L".wdp", L".hdp", L".ico",
            L".psd", L".psb",
            L".3fr", L".ari", L".arw", L".bay", L".cr2", L".cr3", L".crw", L".dcr",
            L".dng", L".erf", L".fff", L".gpr", L".iiq", L".k25", L".kdc", L".mef",
            L".mos", L".mrw", L".nef", L".nrw", L".orf", L".pef", L".raf", L".raw",
            L".rw2", L".rwl", L".sr2", L".srf", L".srw", L".x3f",
            L".ai", L".dds", L".exr", L".fbx", L".gif", L".glb", L".gltf",
            L".hdr", L".obj", L".pdf", L".pic", L".stl", L".svg", L".tga"};
        return std::find(kExtensions.begin(), kExtensions.end(), std::wstring_view(extension)) != kExtensions.end();
    } catch (...) {
        return false;
    }
}

std::wstring QuoteShellArgument(const std::wstring& value) {
    // CommandLineToArgvW consumes backslashes immediately before a quote.
    // This also matters for directory selections ending in a backslash.
    std::wstring quoted = L"\"";
    std::size_t backslashes = 0;
    for (wchar_t character : value) {
        if (character == L'\\') {
            ++backslashes;
            continue;
        }
        quoted.append(character == L'\"' ? backslashes * 2u + 1u : backslashes, L'\\');
        quoted.push_back(character);
        backslashes = 0;
    }
    quoted.append(backslashes * 2u, L'\\');
    quoted.push_back(L'\"');
    return quoted;
}

}  // namespace

std::wstring SiblingQiewerExecutable(HMODULE module) noexcept {
    wchar_t modulePath[kMaxModulePath]{};
    const DWORD length = GetModuleFileNameW(module, modulePath,
        static_cast<DWORD>(std::size(modulePath)));
    if (length == 0u || length >= std::size(modulePath)) return {};
    try {
        return (std::filesystem::path(modulePath).parent_path() / L"Qiewer.exe").wstring();
    } catch (...) {
        return {};
    }
}

HRESULT ExtractShellSelection(IDataObject* dataObject, std::vector<std::wstring>& paths,
    std::size_t maximumPaths, bool filterUnsupportedPaths) noexcept {
    paths.clear();
    if (!dataObject) return E_INVALIDARG;
    FORMATETC format{};
    format.cfFormat = CF_HDROP;
    format.dwAspect = DVASPECT_CONTENT;
    format.lindex = -1;
    format.tymed = TYMED_HGLOBAL;
    STGMEDIUM medium{};
    const HRESULT dataHr = dataObject->GetData(&format, &medium);
    if (FAILED(dataHr)) return dataHr;
    try {
        HDROP drop = reinterpret_cast<HDROP>(medium.hGlobal);
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0u);
        for (UINT index = 0u; index < count &&
            (maximumPaths == 0u || paths.size() < maximumPaths); ++index) {
            const UINT length = DragQueryFileW(drop, index, nullptr, 0u);
            if (length == 0u) continue;
            if (length >= kMaxCreateProcessCommand) {
                if (!filterUnsupportedPaths) {
                    MessageBoxW(nullptr,
                        L"所选文件路径过长，无法一次性启动格式转换。请减少路径长度后重试。",
                        L"Qiewer", MB_OK | MB_ICONWARNING);
                    ReleaseStgMedium(&medium);
                    return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
                }
                continue;
            }
            std::wstring path(static_cast<std::size_t>(length) + 1u, L'\0');
            if (DragQueryFileW(drop, index, path.data(), length + 1u) == 0u) continue;
            path.resize(length);
            if (filterUnsupportedPaths && !IsUnifiedOpenShellPathSupported(path)) continue;
            const bool duplicate = std::any_of(paths.begin(), paths.end(), [&](const std::wstring& existing) {
                return _wcsicmp(existing.c_str(), path.c_str()) == 0;
            });
            if (!duplicate) paths.push_back(std::move(path));
        }
    } catch (...) {
        ReleaseStgMedium(&medium);
        return E_OUTOFMEMORY;
    }
    ReleaseStgMedium(&medium);
    return paths.empty() ? S_FALSE : S_OK;
}

HRESULT LaunchQiewerForShellSelection(const std::wstring& executable,
    const std::vector<std::wstring>& paths, ShellSelectionLaunchMode mode) noexcept {
    if (executable.empty() || paths.empty()) return E_INVALIDARG;
    try {
        if (GetFileAttributesW(executable.c_str()) == INVALID_FILE_ATTRIBUTES) {
            const DWORD error = GetLastError();
            return HRESULT_FROM_WIN32(error == ERROR_SUCCESS ? ERROR_FILE_NOT_FOUND : error);
        }
        std::wstring command = QuoteShellArgument(executable);
        if (mode == ShellSelectionLaunchMode::QuickCompression) {
            // Both installed and DEV DropTargets share this transport. A PSD
            // export keeps the complete selection and never opens compression.
            const bool psdSelection = std::any_of(paths.begin(), paths.end(),
                [](const std::wstring& path) {
                    return qiewer::preview::HasFormatFeature(
                        qiewer::preview::DescribeFormat(path).features,
                        qiewer::preview::FormatFeature::Psd);
                });
            command += psdSelection ? L" --export-psd" : L" --quick-compress";
        } else if (paths.size() > 1u) {
            command += L" --compare-files";
        }
        for (const std::wstring& path : paths) {
            command += L" ";
            command += QuoteShellArgument(path);
        }
        // CreateProcessW rejects command lines at 32,768 WCHAR including the
        // terminator. Reject the complete selection rather than truncating it.
        if (command.size() >= kMaxCreateProcessCommand) {
            if (mode == ShellSelectionLaunchMode::QuickCompression) {
                MessageBoxW(nullptr,
                    L"所选文件过多，无法一次性启动格式转换。请减少选择后重试。",
                    L"Qiewer", MB_OK | MB_ICONWARNING);
            }
            return HRESULT_FROM_WIN32(ERROR_BUFFER_OVERFLOW);
        }
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        const BOOL created = CreateProcessW(executable.c_str(), command.data(), nullptr, nullptr,
            FALSE, 0, nullptr, nullptr, &startup, &process);
        if (!created) return HRESULT_FROM_WIN32(GetLastError());
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return S_OK;
    } catch (...) {
        return E_OUTOFMEMORY;
    }
}

}  // namespace qiewer::shell_integration
