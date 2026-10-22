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

enum class ShellSelectionLaunchMode {
    Open,
    QuickCompression,
};

// Returns the Qiewer.exe next to module. Passing nullptr resolves the current
// process executable; a DLL should pass its own HMODULE. No registry lookup or
// process/session state is involved.
std::wstring SiblingQiewerExecutable(HMODULE module) noexcept;

// Reads the complete CF_HDROP payload. A zero maximum means all paths. The
// conversion path deliberately keeps every path and returns an error when an
// individual path is too long rather than silently dropping it.
HRESULT ExtractShellSelection(IDataObject* dataObject, std::vector<std::wstring>& paths,
    std::size_t maximumPaths, bool filterUnsupportedPaths) noexcept;

// Starts one sibling Qiewer process with the complete selection. The caller
// owns the process/session decision; this helper only validates and executes
// the command. CreateProcessW's 32767-character limit is reported as an error.
HRESULT LaunchQiewerForShellSelection(const std::wstring& executable,
    const std::vector<std::wstring>& paths, ShellSelectionLaunchMode mode) noexcept;

}  // namespace qiewer::shell_integration
