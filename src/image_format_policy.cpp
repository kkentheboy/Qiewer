#include "image_format_policy.h"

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

bool IsAutoExportImageExtension(std::wstring_view path) {
    return IsPsdExtension(path) || IsAiExtension(path) || IsRawExtension(path);
}

bool IsJpegFamilyExtension(std::wstring_view path) {
    return HasImageFeature(path, qiewer::preview::FormatFeature::JpegFamily);
}

bool IsEditableExtension(std::wstring_view path) {
    return HasImageFeature(path, qiewer::preview::FormatFeature::Editable);
}

bool IsAlphaCapableEditableExtension(std::wstring_view path) {
    return HasImageFeature(path, qiewer::preview::FormatFeature::AlphaCapableEditable);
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
