#pragma once

#include "split_types.h"

namespace fasticc {

SplitDetectionResult DetectSplitLayout(const SplitImageView& image);
SplitDetectionResult DetectForcedGridSplit(const SplitImageView& image, int rows, int cols);
SplitDetectionResult DetectLongImageSplit(const SplitImageView& image);
SplitDetectionResult DetectWideImageSplit(const SplitImageView& image);
std::vector<SplitBoundary> ResolveLongExportBoundaries(
    const SplitImageView& image,
    const std::vector<SplitBoundary>& boundaries);
SplitBoundary RefineSplitBoundary(
    const SplitImageView& image,
    SplitOrientation orientation,
    int anchorCoordinate);

}  // namespace fasticc
