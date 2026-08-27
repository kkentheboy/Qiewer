#pragma once

#include <windows.h>
#include <cstdint>

#include "custom_compression.h"

namespace fasticc {

bool ShowCustomCompressionDialog(
    HWND owner,
    HINSTANCE instance,
    UINT sourceWidth,
    UINT sourceHeight,
    std::uint64_t sourceBytes,
    CustomCompressionSpec& spec);

} // namespace fasticc
