#pragma once

#include <windows.h>
#include <objidl.h>

#include <cstddef>
#include <string>
#include <vector>

namespace qiewer::shell_integration {

// This CLSID is intentionally separate from the in-process format conversion
// class used by the installed shell extension.  The DEV preview registers this
// class as a LocalServer32 only; Explorer must never load a DEV DLL for it.
inline constexpr CLSID kDevShellDropHostClsid = {
    0xB6F57A3E, 0x7C8D, 0x4E4A, {0x9D, 0x31, 0x6D, 0x7F, 0x86, 0xC3, 0xA2, 0xB4}};
inline constexpr wchar_t kDevShellDropHostClsidString[] =
    L"{B6F57A3E-7C8D-4E4A-9D31-6D7F86C3A2B4}";
inline constexpr CLSID kDevExportImageDropHostClsid = {
    0xD4F8E2A1, 0x3B9C, 0x4E17, {0x8F, 0x24, 0x5A, 0x19, 0x7C, 0x3D, 0x8E, 0x42}};
inline constexpr wchar_t kDevExportImageDropHostClsidString[] =
    L"{D4F8E2A1-3B9C-4E17-8F24-5A197C3D8E42}";

enum class ShellSelectionLaunchMode {
    Open,
    QuickCompression,
    ExportImage,
};

struct ShellSelectionError {
    HRESULT code = S_OK;
    std::wstring text;
};

// Returns the Qiewer.exe next to module. Passing nullptr resolves the current
// process executable; a DLL should pass its own HMODULE. No registry lookup or
// process/session state is involved.
std::wstring SiblingQiewerExecutable(HMODULE module) noexcept;

// Returns the sibling DEV drop host used for isolated error notifications.
// This is a path calculation only; it does not register or start anything.
std::wstring SiblingQiewerShellDropHostExecutable(HMODULE module) noexcept;

// Starts only the sibling host's brief non-activating toast, never a Viewer task.
// Does not wait for dismissal. Callers must preserve the original operation
// HRESULT even if this best-effort notification cannot be started.
HRESULT NotifyShellSelectionError(HMODULE module, HRESULT code) noexcept;

// Quotes one Windows command-line argument using CommandLineToArgvW rules.
// The helper is shared by the isolated host so paths are never interpolated
// into an unquoted notification command.
std::wstring QuoteShellArgument(const std::wstring& value);

// Returns a stable, user-displayable description for a helper HRESULT. The
// HRESULT itself remains the authoritative error returned to the caller.
const wchar_t* ShellSelectionErrorText(HRESULT code) noexcept;

// Reads the complete CF_HDROP payload. A zero maximum means all paths. The
// conversion path deliberately keeps every path and returns an error when an
// individual path is too long rather than silently dropping it.
HRESULT ExtractShellSelection(IDataObject* dataObject, std::vector<std::wstring>& paths,
    std::size_t maximumPaths, bool filterUnsupportedPaths,
    ShellSelectionError* error = nullptr) noexcept;

// Builds the exact command that LaunchQiewerForShellSelection would submit.
// It is an explicit validation boundary: failures leave command empty and no
// process is started.
HRESULT BuildQiewerShellSelectionCommand(const std::wstring& executable,
    const std::vector<std::wstring>& paths, ShellSelectionLaunchMode mode,
    std::wstring& command, ShellSelectionError* error = nullptr) noexcept;

// Starts one sibling Qiewer process with the complete selection. The caller
// owns the process/session decision; this helper only validates and executes
// the command. CreateProcessW's 32767-character limit is reported as an error.
HRESULT LaunchQiewerForShellSelection(const std::wstring& executable,
    const std::vector<std::wstring>& paths, ShellSelectionLaunchMode mode,
    ShellSelectionError* error = nullptr) noexcept;

}  // namespace qiewer::shell_integration
