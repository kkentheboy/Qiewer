#pragma once
#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string_view>

namespace fasticc {
// Return true when the whole non-EXIF marker must be discarded. Preserve
// unrelated Photoshop resources; neutralize only its old thumbnail resources.
inline bool DiscardOrSanitizeJpegPreviewMarker(int marker, unsigned char* p, std::size_t n) noexcept {
    if (!p || !n) return false;
    const std::string_view bytes(reinterpret_cast<const char*>(p), n);
    if (marker == 0xe0u && bytes.substr(0,5) == std::string_view("JFXX\0",5)) return true;
    if (marker == 0xe1u) {
        if (bytes.substr(0,6) == std::string_view("Exif\0\0",6)) return false;
        if (bytes.find("http://ns.adobe.com/xmp/extension/") == 0) return true;
        if (bytes.find("http://ns.adobe.com/xap/1.0/") == 0) {
            return bytes.find("Thumbnails") != std::string_view::npos ||
                bytes.find("PreviewImage") != std::string_view::npos ||
                bytes.find("HasExtendedXMP") != std::string_view::npos;
        }
    }
    if (marker != 0xedu || bytes.substr(0,14) != std::string_view("Photoshop 3.0\0",14)) return false;
    std::size_t at = 14;
    while (at < n) {
        if (n-at < 7 || std::memcmp(p+at,"8BIM",4) != 0) return true;
        const std::size_t id = (std::size_t(p[at+4]) << 8u) | p[at+5];
        const std::size_t nameBytes = (std::size_t(p[at+6]) + 2u) & ~std::size_t(1);
        if (nameBytes > n-at-6) return true;
        const std::size_t lengthAt = at + 6 + nameBytes;
        if (n-lengthAt < 4) return true;
        const std::size_t size = (std::size_t(p[lengthAt])<<24u) | (std::size_t(p[lengthAt+1])<<16u) |
            (std::size_t(p[lengthAt+2])<<8u) | p[lengthAt+3];
        const std::size_t dataAt = lengthAt+4;
        if (size > n-dataAt || (size & 1u) > n-dataAt-size) return true;
        if (id == 0x0409u || id == 0x040cu) {
            // Keep marker offsets and the unrelated resources unchanged.
            p[at+4] = static_cast<unsigned char>(0xffu);
            p[at+5] = static_cast<unsigned char>(0xffu);
            std::fill(p+dataAt,p+dataAt+size,static_cast<unsigned char>(0u));
        }
        at = dataAt + size + (size & 1u);
    }
    return false;
}
} // namespace fasticc
