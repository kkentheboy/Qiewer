#pragma once

#include "image_types.h"

#include <vector>

namespace fasticc {

// Builds a display-only monochrome preview by preserving OKLCH lightness L and
// forcing chroma C to zero (equivalent to OKLab a=b=0). The input/output pixel
// format is premultiplied BGRA8; alpha is preserved exactly.
bool ConvertPremultipliedBgraToOklchGray(
    const std::vector<BYTE>& source,
    UINT width,
    UINT height,
    std::vector<BYTE>& output);

}  // namespace fasticc
