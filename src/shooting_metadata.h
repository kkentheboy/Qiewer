#pragma once

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cwchar>
#include <iterator>
#include <string>
#include <string_view>

namespace fasticc {

struct ShootingMetadata {
    std::wstring camera;
    std::wstring lens;
    double focalLength = 0.0;
    double fNumber = 0.0;
    double exposureSeconds = 0.0;
    double iso = 0.0;
};

inline std::wstring ShootingMetadataText(std::wstring_view value) {
    std::wstring text;
    text.reserve((std::min)(value.size(), std::size_t{96}));
    for (const wchar_t ch : value.substr(0, 96)) {
        if (ch == L'\0') break;
        text += ch < L' ' ? L' ' : ch;
    }
    const auto begin = text.find_first_not_of(L' ');
    return begin == std::wstring::npos
        ? std::wstring{} : text.substr(begin, text.find_last_not_of(L' ') - begin + 1);
}

inline std::wstring ShootingMetadataText(std::string_view value) {
    value = value.substr(0, 96);
    if (value.empty()) return {};
    wchar_t wide[96]{};
    int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
        static_cast<int>(value.size()), wide, static_cast<int>(std::size(wide)));
    if (count == 0) count = MultiByteToWideChar(CP_ACP, 0, value.data(),
        static_cast<int>(value.size()), wide, static_cast<int>(std::size(wide)));
    return ShootingMetadataText(std::wstring_view(wide, static_cast<std::size_t>(count)));
}

inline std::wstring ShootingCameraName(const std::wstring& make, const std::wstring& model) {
    if (make.empty() || model.empty()) return model.empty() ? make : model;
    const int makeLength = static_cast<int>(make.size());
    if (model.size() >= make.size() &&
        CompareStringOrdinal(make.data(), makeLength, model.data(), makeLength, TRUE) == CSTR_EQUAL &&
        (model.size() == make.size() || model[make.size()] == L' ')) return model;
    return make + L" " + model;
}

inline std::wstring FormatShootingMetadata(const ShootingMetadata& metadata) {
    const auto valid = [](double value) { return std::isfinite(value) && value > 0.0; };
    const auto number = [](double value) {
        wchar_t text[32]{};
        swprintf_s(text, L"%.4g", value);
        return std::wstring(text);
    };
    if (metadata.camera.empty() && metadata.lens.empty() && !valid(metadata.focalLength) &&
        !valid(metadata.fNumber) && !valid(metadata.exposureSeconds) && !valid(metadata.iso)) {
        return L"此文件未记录拍摄参数";
    }
    const std::wstring missing = L"未记录";
    std::wstring shutter = missing;
    if (valid(metadata.exposureSeconds)) {
        const double inverse = 1.0 / metadata.exposureSeconds;
        shutter = metadata.exposureSeconds < 0.3 && std::isfinite(inverse) && inverse <= 1.0e6
            ? L"1/" + std::to_wstring(static_cast<unsigned>(std::lround(inverse))) + L" s"
            : number(metadata.exposureSeconds) + L" s";
    }
    const std::wstring iso = valid(metadata.iso) && metadata.iso <= 1.0e9
        ? std::to_wstring(static_cast<unsigned>(std::lround(metadata.iso))) : missing;
    return L"机身 " + (metadata.camera.empty() ? missing : metadata.camera) +
        L"\n镜头 " + (metadata.lens.empty() ? missing : metadata.lens) +
        L"\n焦距 " + (valid(metadata.focalLength) ? number(metadata.focalLength) + L" mm" : missing) +
        L" · 光圈 " + (valid(metadata.fNumber) ? L"f/" + number(metadata.fNumber) : missing) +
        L" · 快门 " + shutter + L" · ISO " + iso;
}

} // namespace fasticc
