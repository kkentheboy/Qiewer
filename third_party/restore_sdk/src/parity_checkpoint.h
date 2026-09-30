#pragma once

#include <opencv2/core.hpp>
#include <filesystem>
#include <string>

namespace restore::parity {

bool writeNpyF32(const std::filesystem::path& path, const cv::Mat& mat, std::string* error = nullptr);
bool writeText(const std::filesystem::path& path, const std::string& text, std::string* error = nullptr);
void emit(const std::filesystem::path& dir, const char* name, const cv::Mat& mat) noexcept;

} // namespace restore::parity
