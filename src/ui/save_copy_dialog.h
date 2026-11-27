#pragma once

#include "../save_policy.h"

#include <windows.h>

#include <string>

namespace fasticc {

struct SaveCopyDialogInput {
    std::wstring sourceFileName;
    std::wstring previewBaseName;
    bool sourceIsCmyk = false;
    bool hasMeaningfulAlpha = false;
    SaveFormat initialFormat = SaveFormat::Jpeg;
    SaveCopyColorSpace initialColorSpace = SaveCopyColorSpace::Rgb;
    int initialJpegQuality = 95;
};

struct SaveCopyDialogResult {
    bool accepted = false;
    SaveFormat format = SaveFormat::Jpeg;
    SaveCopyColorSpace colorSpace = SaveCopyColorSpace::Rgb;
    int jpegQuality = 95;
    bool setAsEditDefaultFormat = false;
    std::wstring customBaseName;
};

// Displays a modal Photoshop-style Save Copy dialog allowing the user to pick
// the output image format (JPEG / PNG / GIF / TIFF / BMP), JPEG quality,
// optional CMYK vs RGB color space when the source is CMYK, and whether to set
// the chosen format as the Edit Mode default.
SaveCopyDialogResult ShowSaveCopyOptionsDialog(
    HWND owner,
    HINSTANCE instance,
    const SaveCopyDialogInput& input);

}  // namespace fasticc
