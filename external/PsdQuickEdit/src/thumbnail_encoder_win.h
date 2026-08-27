#pragma once

#include <cstdint>
#include <filesystem>
#include <vector>

std::vector<uint8_t> EncodeJpegRgbWic(
    const std::vector<uint8_t>& rgb,
    uint32_t width,
    uint32_t height);

void SaveRgbImageWic(
    const std::filesystem::path& path,
    const std::vector<uint8_t>& rgb,
    uint32_t width,
    uint32_t height,
    float jpegQuality = 0.92f);

void SaveRgbaImageWic(
    const std::filesystem::path& path,
    const std::vector<uint8_t>& rgb,
    const std::vector<uint8_t>& alpha,
    uint32_t width,
    uint32_t height,
    float jpegQuality = 0.92f);
