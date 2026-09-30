#pragma once
#include "image_types.h"
#include <cstdint>
#include <memory>
#include <string>
#include <vector>
namespace fasticc {
enum class ImageLoadSourceKind : std::uint8_t { File, Clipboard };
struct ImageLoadSource {
    ImageLoadSourceKind kind = ImageLoadSourceKind::File;
    std::wstring path;
    std::wstring displayName;
    std::wstring displayFormat;
    std::shared_ptr<const std::vector<BYTE>> encodedBytes;
    bool Valid() const noexcept {
        return kind == ImageLoadSourceKind::File ? !path.empty() : encodedBytes && !encodedBytes->empty();
    }
};
} // namespace fasticc
