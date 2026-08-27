#pragma once

#include <initializer_list>
#include <string>

namespace fasticc {

std::wstring ToLower(std::wstring value);
std::wstring FullPath(const std::wstring& input);
bool SamePath(const std::wstring& left, const std::wstring& right);
bool HasExtension(
    const std::wstring& path,
    std::initializer_list<const wchar_t*> extensions);

}  // namespace fasticc
