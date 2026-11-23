#pragma once

#include "file_identity.h"

#ifdef _WIN32
#include <windows.h>
#include <wincodec.h>
#endif

#include <functional>
#include <string>

namespace fasticc {

#ifdef _WIN32
HRESULT ReencodePngNativeLossless(
    const std::wstring& sourcePath,
    const std::wstring& outputPath,
    IWICImagingFactory* factory,
    const std::function<bool()>& cancelled = {},
    FileIdentityRecord* outIdentity = nullptr);
#endif

}  // namespace fasticc
