#include "image_format_policy.h"

#include "path_utils.h"
#include <qiewer_preview/format_catalogue.h>

namespace qiewer::integration {
bool ShouldIncludeInBrowse(const std::wstring& path);
}

namespace fasticc {

namespace {

const qiewer::preview::FormatDescriptor& DescribeImageFormat(std::wstring_view path) {
    return qiewer::preview::DescribeFormat(path);
}

bool HasImageFeature(std::wstring_view path, qiewer::preview::FormatFeature feature) {
    const auto& format = DescribeImageFormat(path);
    return qiewer::preview::HasFormatFeature(format.features, feature);
}

}  // namespace

bool IsRawExtension(std::wstring_view path) {
    return HasImageFeature(path, qiewer::preview::FormatFeature::Raw);
}

bool IsPsdExtension(std::wstring_view path) {
    return HasImageFeature(path, qiewer::preview::FormatFeature::Psd);
}

bool IsAiExtension(std::wstring_view path) {
    return HasImageFeature(path, qiewer::preview::FormatFeature::Ai);
}

bool IsEditableExtension(std::wstring_view path) {
    return HasExtension(path, {
        L".bmp", L".dib", L".rle", L".jpg", L".jpeg", L".jpe", L".jfif",
        L".png", L".tif", L".tiff", L".wdp", L".jxr", L".hdp"
    });
}

bool IsAlphaCapableEditableExtension(std::wstring_view path) {
    return HasExtension(path, {L".png", L".tif", L".tiff", L".wdp", L".jxr", L".hdp"});
}

bool IsImageExtension(std::wstring_view path) {
    return HasImageFeature(path, qiewer::preview::FormatFeature::ImageExtension);
}

bool IsFastPathPredecodeFormat(std::wstring_view path) {
    return HasImageFeature(path, qiewer::preview::FormatFeature::FastPathPredecode);
}

bool IsBrowseableFileExtension(const std::wstring& path) {
    return IsImageExtension(path) || qiewer::integration::ShouldIncludeInBrowse(path);
}

}  // namespace fasticc
