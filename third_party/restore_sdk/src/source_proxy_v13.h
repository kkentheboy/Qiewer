#pragma once
#include <opencv2/core.hpp>

namespace restore::v13proxy {

// Match Python V13 source-context proxy semantics. 8-bit image sources use
// Pillow-compatible LANCZOS on the 8-bpc grid; float/high-bit sources use
// OpenCV Lanczos4. Internal/intermediate proxies do not use this helper.
cv::Mat makeSourceProxyV13(const cv::Mat& sourceRgb, bool sourceIsU8Grid, int maxDim);

} // namespace restore::v13proxy
