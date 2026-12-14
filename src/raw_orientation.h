#pragma once

#include <cstdint>
#include <string>
#include <string_view>

namespace qiewer::raw {

struct RawOrientedDimensions {
    std::uint32_t width = 0u;
    std::uint32_t height = 0u;
};

struct RawSourceCoordinate {
    std::uint32_t x = 0u;
    std::uint32_t y = 0u;
};

inline std::uint32_t NormalizeRawOrientation(std::uint32_t orientation) noexcept {
    return orientation >= 1u && orientation <= 8u ? orientation : 1u;
}

inline RawOrientedDimensions OrientedRawDimensions(
    std::uint32_t width,
    std::uint32_t height,
    std::uint32_t orientation) noexcept {
    orientation = NormalizeRawOrientation(orientation);
    if (orientation >= 5u && orientation <= 8u) return {height, width};
    return {width, height};
}

inline RawSourceCoordinate MapOrientedRawPixelToSource(
    std::uint32_t outputX,
    std::uint32_t outputY,
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    std::uint32_t orientation) noexcept {
    orientation = NormalizeRawOrientation(orientation);
    switch (orientation) {
        case 2u: return {sourceWidth - 1u - outputX, outputY};
        case 3u: return {sourceWidth - 1u - outputX, sourceHeight - 1u - outputY};
        case 4u: return {outputX, sourceHeight - 1u - outputY};
        case 5u: return {outputY, outputX};
        case 6u: return {outputY, sourceHeight - 1u - outputX};
        case 7u: return {sourceWidth - 1u - outputY, sourceHeight - 1u - outputX};
        case 8u: return {sourceWidth - 1u - outputY, outputX};
        default: return {outputX, outputY};
    }
}

// Geometry from LibRaw's opened RAW, never from its embedded JPEG.
inline RawOrientedDimensions LibRawOpenedDimensions(std::uint32_t width,std::uint32_t height,int flip) noexcept {
    if (!width || !height) return {};
    if (flip > 89 || flip < -89) {
        const auto degrees=((flip%360)+360)%360;
        if (degrees==90 || degrees==270) return {height,width};
    } else if (flip>=4 && flip<=7) return {height,width};
    return {width,height};
}
inline void AppendRawDimensionsTrailer(std::wstring& text,RawOrientedDimensions dimensions) {
    if (!dimensions.width || !dimensions.height) return;
    text.push_back(L'\0'); text+=L"QRAW1:"+std::to_wstring(dimensions.width)+L"x"+std::to_wstring(dimensions.height);
}
inline RawOrientedDimensions TakeRawDimensionsTrailer(std::wstring& text) noexcept {
    const auto separator=text.find(L'\0'); if(separator==std::wstring::npos) return {};
    const std::wstring_view tail(text.data()+separator+1u,text.size()-separator-1u);
    RawOrientedDimensions result{};
    if(tail.substr(0,6)==L"QRAW1:") {
        std::size_t at=6;
        const auto number=[&](std::uint32_t& value) {
            const auto start=at;
            while(at<tail.size() && tail[at]>=L'0' && tail[at]<=L'9') {
                const auto digit=static_cast<std::uint32_t>(tail[at++]-L'0');
                if(value>(UINT32_MAX-digit)/10u) return false;
                value=value*10u+digit;
            }
            return at>start && value!=0u;
        };
        if(!number(result.width) || at>=tail.size() || tail[at++]!=L'x' || !number(result.height) || at!=tail.size()) result={};
    }
    text.resize(separator); return result;
}
}  // namespace qiewer::raw
