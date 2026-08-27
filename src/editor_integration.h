#pragma once

#include <windows.h>
#include <string>
#include <functional>

namespace fasticc {

struct DetectedEditors {
    std::wstring photoshop;
    std::wstring lightroom;
    std::wstring illustrator;
};

DetectedEditors DetectInstalledEditors(const std::function<bool()>& shouldCancel = {});
std::wstring EditorExecutableDisplayName(const std::wstring& executable);
bool LaunchEditor(HWND owner, const std::wstring& executable, const std::wstring& filePath);
bool BrowseForExecutable(HWND owner, std::wstring& selectedPath);

} // namespace fasticc
