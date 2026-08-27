#include "path_utils.h"

#include <windows.h>

#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <filesystem>

namespace fasticc {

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
