#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cwchar>
#include <limits>
#include <string>

namespace fasticc {

inline std::wstring FormatDisplayAspectRatio(std::uint32_t width, std::uint32_t height) {
    if (width == 0u || height == 0u) return L"—";
    struct Ratio { double value; const wchar_t* label; };
    constexpr Ratio ratios[] = {
        {16.0 / 9.0, L"16:9"}, {3.0 / 2.0, L"3:2"}, {4.0 / 3.0, L"4:3"},
        {1.0, L"1:1"}, {3.0 / 4.0, L"3:4"}, {2.0 / 3.0, L"2:3"}, {9.0 / 16.0, L"9:16"}
    };
    const double actual = static_cast<double>(width) / static_cast<double>(height);
    const Ratio* best = &ratios[0];
    double bestError = std::numeric_limits<double>::infinity();
    for (const auto& ratio : ratios) {
        const double error = std::fabs(actual - ratio.value) / ratio.value;
        if (error < bestError) {
            bestError = error;
            best = &ratio;
        }
    }
    if (bestError <= 0.015) return best->label;
    wchar_t text[48]{};
    if (actual >= 1.0) std::swprintf(text, 48, L"%.1f:1", actual);
    else std::swprintf(text, 48, L"1:%.1f", 1.0 / actual);
    return text;
}

inline std::wstring FormatDisplayFileSize(std::uint64_t bytes) {
    wchar_t text[64]{};
    if (bytes >= 1024ull * 1024ull * 1024ull) {
        std::swprintf(text, 64, L"%.2f GB",
            static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
    } else if (bytes >= 1024ull * 1024ull) {
        std::swprintf(text, 64, L"%.1f MB",
            static_cast<double>(bytes) / (1024.0 * 1024.0));
    } else if (bytes >= 1024ull) {
        std::swprintf(text, 64, L"%.1f KB",
            static_cast<double>(bytes) / 1024.0);
    } else {
        std::swprintf(text, 64, L"%llu B",
            static_cast<unsigned long long>(bytes));
    }
    return text;
}

} // namespace fasticc
