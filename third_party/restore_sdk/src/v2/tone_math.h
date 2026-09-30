#pragma once

#include <opencv2/core.hpp>
#include <vector>

namespace restore::v2 {

// Exact structural tone application contract for Python V13
// _arch_apply_tone_target(). The tone model/LUT is built elsewhere; this
// function owns only the spatial application semantics.
cv::Mat applyArchToneTarget(const cv::Mat& full_L,
                            const std::vector<float>& lut);

// Python guided-filter scalar primitive used by tone/low-key owners.
// OpenCV boxFilter is used directly; there is no custom convolution loop.
cv::Mat guidedFilterExact(const cv::Mat& guide,
                          const cv::Mat& src,
                          int radius,
                          float eps);

} // namespace restore::v2
