#include "path_utils.h"

#include <windows.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <filesystem>
#include <vector>

namespace fasticc {

LogicalPathKey MakeLogicalPathKey(const std::wstring& input,
    const std::wstring& capturedCwd, PathCasePolicy policy) {
    LogicalPathKey key;
    if (input.empty() || input.find(L'\0') != std::wstring::npos) return key;
    std::wstring path = input;
    // Extended and device paths deliberately bypass Win32 lexical translation.
    if (path.rfind(L"\\\\?\\", 0u) == 0u || path.rfind(L"\\\\.\\", 0u) == 0u ||
        path.rfind(L"\\??\\", 0u) == 0u) {
        key.value_ = path;
        key.displayPath_ = path;
        return key;
    }
    std::replace(path.begin(), path.end(), L'/', L'\\');
    // Slash-translated spellings are not valid extended/device namespaces.
    if (path.rfind(L"\\\\?\\", 0u) == 0u || path.rfind(L"\\\\.\\", 0u) == 0u) return key;
    const auto absolute = [](const std::wstring& p) {
        return p.rfind(L"\\\\", 0u) == 0u ||
            (p.size() >= 3u && iswalpha(p[0]) && p[1] == L':' && p[2] == L'\\');
    };
    if (!absolute(path)) {
        // Drive-relative and root-relative paths depend on hidden per-drive cwd.
        if (path[0] == L'\\' || path.find(L':') != std::wstring::npos ||
            !absolute(capturedCwd)) return key;
        path = capturedCwd + L"\\" + path;
        std::replace(path.begin(), path.end(), L'/', L'\\');
    }
    std::wstring root;
    std::size_t offset = 0u;
    if (path.rfind(L"\\\\", 0u) == 0u) {
        const auto serverEnd = path.find(L'\\', 2u);
        if (serverEnd == std::wstring::npos || serverEnd == 2u) return key;
        const auto shareEnd = path.find(L'\\', serverEnd + 1u);
        const auto end = shareEnd == std::wstring::npos ? path.size() : shareEnd;
        if (end == serverEnd + 1u) return key;
        if (path[serverEnd - 1u] == L'.' || path[serverEnd - 1u] == L' ' ||
            path[end - 1u] == L'.' || path[end - 1u] == L' ') return key;
        root = path.substr(0u, end) + L"\\";
        offset = end;
    } else {
        root = path.substr(0u, 3u);
        root[0] = static_cast<wchar_t>(towupper(root[0]));
        offset = 3u;
    }
    std::vector<std::wstring> components;
    while (offset < path.size()) {
        const auto end = path.find(L'\\', offset);
        const auto part = path.substr(offset, end == std::wstring::npos ? end : end - offset);
        if (part == L"..") {
            if (!components.empty()) components.pop_back();
        } else if (!part.empty() && part != L".") {
            // Normal Win32 trims these spellings; do not guess the target.
            if (part.back() == L'.' || part.back() == L' ' ||
                part.find_first_of(L":*?\"<>|") != std::wstring::npos) return key;
            components.push_back(part);
        }
        if (end == std::wstring::npos) break;
        offset = end + 1u;
    }
    key.displayPath_ = root;
    for (const auto& part : components) {
        if (key.displayPath_.back() != L'\\') key.displayPath_ += L'\\';
        key.displayPath_ += part;
    }
    key.policy_ = policy;
    key.folded_ = policy == PathCasePolicy::Insensitive;
    key.value_ = key.displayPath_;
    if (key.folded_) {
        // Invariant Windows case mapping, independent of the process C locale.
        const int size = LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE,
            key.value_.data(), static_cast<int>(key.value_.size()), nullptr, 0, nullptr, nullptr, 0);
        if (size <= 0) return {};
        std::wstring folded(static_cast<std::size_t>(size), L'\0');
        if (LCMapStringEx(LOCALE_NAME_INVARIANT, LCMAP_UPPERCASE,
            key.value_.data(), static_cast<int>(key.value_.size()), folded.data(), size,
            nullptr, nullptr, 0) != size) return {};
        // Linguistic expansions must not merge names that Windows ordinal
        // insensitive comparison still distinguishes (for example sharp-s/SS).
        if (CompareStringOrdinal(key.value_.data(), static_cast<int>(key.value_.size()),
                folded.data(), size, TRUE) != CSTR_EQUAL) {
            key.folded_ = false;
            return key;
        }
        key.value_ = std::move(folded);
    }
    return key;
}

PathCasePolicy QueryFolderPathCasePolicy(const std::wstring& directory) noexcept {
    try {
        const auto key = MakeLogicalPathKey(directory, FullPath(L"."));
        if (key.empty() || key.DisplayPath().rfind(L"\\\\?\\", 0u) == 0u ||
            key.DisplayPath().rfind(L"\\\\.\\", 0u) == 0u) return PathCasePolicy::Unknown;
        auto path = std::filesystem::path(key.DisplayPath());
        for (;;) {
            const HANDLE handle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
            if (handle == INVALID_HANDLE_VALUE) return PathCasePolicy::Unknown;
            FILE_CASE_SENSITIVE_INFO info{};
            FILE_ATTRIBUTE_TAG_INFO attributes{};
            const bool regularDirectory = GetFileInformationByHandleEx(handle, FileAttributeTagInfo,
                &attributes, static_cast<DWORD>(sizeof(attributes))) != FALSE &&
                (attributes.FileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) == 0u;
            const bool known = GetFileInformationByHandleEx(handle, FileCaseSensitiveInfo,
                &info, static_cast<DWORD>(sizeof(info))) != FALSE;
            CloseHandle(handle);
            if (!known || !regularDirectory) return PathCasePolicy::Unknown;
            if ((info.Flags & FILE_CS_FLAG_CASE_SENSITIVE_DIR) != 0u) return PathCasePolicy::Sensitive;
            const auto parent = path.parent_path();
            if (parent.empty() || parent == path) break;
            path = parent;
        }
        return PathCasePolicy::Insensitive;
    } catch (...) { return PathCasePolicy::Unknown; }
}

std::wstring ToLower(std::wstring value) {
    std::transform(value.begin(), value.end(), value.begin(), [](wchar_t ch) {
        return static_cast<wchar_t>(towlower(ch));
    });
    return value;
}

std::wstring FullPath(const std::wstring& input) {
    if (input.empty()) {
        return {};
    }

    DWORD required = GetFullPathNameW(input.c_str(), 0, nullptr, nullptr);
    if (required == 0) {
        return input;
    }

    std::wstring result(required, L'\0');
    DWORD written = GetFullPathNameW(input.c_str(), required, result.data(), nullptr);
    if (written == 0 || written >= required) {
        return input;
    }
    result.resize(written);
    return result;
}

bool SamePath(const std::wstring& left, const std::wstring& right) {
    return _wcsicmp(left.c_str(), right.c_str()) == 0;
}

bool HasExtension(
    const std::wstring& path,
    const std::initializer_list<const wchar_t*> extensions) {
    const std::wstring extension = ToLower(std::filesystem::path(path).extension().wstring());
    for (const wchar_t* candidate : extensions) {
        if (extension == candidate) {
            return true;
        }
    }
    return false;
}

}  // namespace fasticc
