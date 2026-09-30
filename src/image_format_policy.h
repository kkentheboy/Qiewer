#pragma once

#include <string>

namespace fasticc {

bool IsRawExtension(const std::wstring& path);
bool IsPsdExtension(const std::wstring& path);
bool IsAiExtension(const std::wstring& path);
bool IsEditableExtension(const std::wstring& path);
bool IsAlphaCapableEditableExtension(const std::wstring& path);
bool IsImageExtension(const std::wstring& path);
bool IsFastPathPredecodeFormat(const std::wstring& path);
bool IsBrowseableFileExtension(const std::wstring& path);

}  // namespace fasticc
