#include "image_format_policy.h"

#include "path_utils.h"

namespace qiewer::integration {
bool ShouldIncludeInBrowse(const std::wstring& path);
}

namespace fasticc {

bool IsRawExtension(const std::wstring& path) {
    return HasExtension(path, {
        L".3fr", L".ari", L".arw", L".bay", L".cr2", L".cr3", L".crw",
        L".dcr", L".dng", L".erf", L".fff", L".gpr", L".iiq", L".k25",
        L".kdc", L".mef", L".mos", L".mrw", L".nef", L".nrw", L".orf",
        L".pef", L".raf", L".raw", L".rw2", L".rwl", L".sr2", L".srf",
        L".srw", L".x3f"
    });
}

bool IsPsdExtension(const std::wstring& path) {
    return HasExtension(path, {L".psd", L".psb"});
}

bool IsAiExtension(const std::wstring& path) {
    return HasExtension(path, {L".ai"});
}

bool IsEditableExtension(const std::wstring& path) {
    return HasExtension(path, {
        L".bmp", L".dib", L".rle", L".jpg", L".jpeg", L".jpe", L".jfif",
        L".png", L".tif", L".tiff", L".wdp", L".jxr", L".hdp"
    });
}

bool IsAlphaCapableEditableExtension(const std::wstring& path) {
    return HasExtension(path, {L".png", L".tif", L".tiff", L".wdp", L".jxr", L".hdp"});
}

bool IsImageExtension(const std::wstring& path) {
    if (IsRawExtension(path) || IsPsdExtension(path) || IsAiExtension(path)) {
        return true;
    }
    return HasExtension(path, {
        L".bmp", L".dib", L".rle",
        L".jpg", L".jpeg", L".jpe", L".jfif",
        L".png", L".gif",
        L".tif", L".tiff",
        L".wdp", L".jxr", L".hdp",
        L".ico", L".webp", L".heic", L".heif", L".avif", L".svg", L".dds", L".tga"
    });
}

bool IsFastPathPredecodeFormat(const std::wstring& path) {
    return HasExtension(path, {
        L".bmp", L".dib",
        L".jpg", L".jpeg", L".jpe", L".jfif",
        L".png", L".gif",
        L".webp",
        L".tif", L".tiff"
    });
}

bool IsBrowseableFileExtension(const std::wstring& path) {
    return IsImageExtension(path) || qiewer::integration::ShouldIncludeInBrowse(path);
}

}  // namespace fasticc
