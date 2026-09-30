#pragma once

#include <opencv2/core.hpp>

namespace restore::v2 {

// Python np.clip(dab, lo, hi) on a CV_32FC2 correction field.
// Implemented with xtensor so array semantics stay close to the golden source.
void clipAbDeltaInPlace(cv::Mat& dab, float lo, float hi);

// Python-style: out_lab[...,1:3] += dab.  The optional clamp exists only for
// normal branches that explicitly call np.clip before compose. Severe V65 is
// an early-return field and MUST pass clip_delta=false.
void composeLabAbDelta(cv::Mat& out_lab,
                       const cv::Mat& dab,
                       bool clip_delta,
                       float lo = -12.0f,
                       float hi = 12.0f);

} // namespace restore::v2
