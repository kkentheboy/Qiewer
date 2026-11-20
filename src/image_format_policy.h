#pragma once

#include <string>
#include <string_view>

namespace fasticc {

bool IsRawExtension(std::wstring_view path);
bool IsPsdExtension(std::wstring_view path);
bool IsAiExtension(std::wstring_view path);
bool IsAutoExportImageExtension(std::wstring_view path);
bool IsJpegFamilyExtension(std::wstring_view path);
bool IsEditableExtension(std::wstring_view path);
bool IsAlphaCapableEditableExtension(std::wstring_view path);
bool IsImageExtension(std::wstring_view path);
bool IsFastPathPredecodeFormat(std::wstring_view path);
bool IsBrowseableFileExtension(const std::wstring& path);

}  // namespace fasticc
