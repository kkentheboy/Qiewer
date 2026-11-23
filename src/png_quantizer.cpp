#include "png_quantizer.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <numeric>
#include <vector>

namespace fasticc {
namespace {

constexpr std::size_t kHistogramSize = 32u * 32u * 32u * 16u;

struct HistogramBin {
    std::uint32_t count = 0u;
    std::uint64_t sumR = 0u;
    std::uint64_t sumG = 0u;
    std::uint64_t sumB = 0u;
    std::uint64_t sumA = 0u;
};

struct QuantPoint {
    std::uint32_t key = 0u;
    std::uint32_t count = 0u;
    std::uint64_t sumR = 0u;
    std::uint64_t sumG = 0u;
    std::uint64_t sumB = 0u;
    std::uint64_t sumA = 0u;
    std::array<std::uint8_t, 4> average{};  // RGBA
};

struct QuantBox {
    std::size_t begin = 0u;
    std::size_t end = 0u;
    std::uint64_t weight = 0u;
    std::array<std::uint8_t, 4> minimum{};
    std::array<std::uint8_t, 4> maximum{};
};

const std::array<std::uint8_t, 65536>& UnpremultiplyLut() noexcept {
    static const std::array<std::uint8_t, 65536> lut = [] {
        std::array<std::uint8_t, 65536> values{};
        for (unsigned int alpha = 1u; alpha < 256u; ++alpha) {
            const std::size_t rowOffset = static_cast<std::size_t>(alpha) * 256u;
            const unsigned int halfAlpha = alpha / 2u;
            for (unsigned int comp = 0u; comp < 256u; ++comp) {
                const unsigned int val = (comp * 255u + halfAlpha) / alpha;
                values[rowOffset + comp] = static_cast<std::uint8_t>(std::min(val, 255u));
            }
        }
        return values;
    }();
    return lut;
}

std::uint8_t Unpremultiply(std::uint8_t component, std::uint8_t alpha) noexcept {
    return UnpremultiplyLut()[(static_cast<std::size_t>(alpha) << 8u) | component];
}

std::uint32_t HistogramKey(
    std::uint8_t red,
    std::uint8_t green,
    std::uint8_t blue,
    std::uint8_t alpha) noexcept {
    return (static_cast<std::uint32_t>(red >> 3u)) |
        (static_cast<std::uint32_t>(green >> 3u) << 5u) |
        (static_cast<std::uint32_t>(blue >> 3u) << 10u) |
        (static_cast<std::uint32_t>(alpha >> 4u) << 15u);
}

std::uint32_t HistogramKeyFromPbgra(const std::uint8_t* pixel) noexcept {
    const std::uint8_t alpha = pixel[3];
    const auto& lut = UnpremultiplyLut();
    const std::size_t alphaRow = static_cast<std::size_t>(alpha) << 8u;
    const std::uint8_t blue = lut[alphaRow | pixel[0]];
    const std::uint8_t green = lut[alphaRow | pixel[1]];
    const std::uint8_t red = lut[alphaRow | pixel[2]];
    return HistogramKey(red, green, blue, alpha);
}

QuantBox MeasureBox(const std::vector<QuantPoint>& points, std::size_t begin, std::size_t end) {
    QuantBox box;
    box.begin = begin;
    box.end = end;
    box.minimum.fill(255u);
    box.maximum.fill(0u);
    for (std::size_t index = begin; index < end; ++index) {
        const QuantPoint& point = points[index];
        box.weight += point.count;
        for (std::size_t channel = 0u; channel < 4u; ++channel) {
            box.minimum[channel] = std::min(box.minimum[channel], point.average[channel]);
            box.maximum[channel] = std::max(box.maximum[channel], point.average[channel]);
        }
    }
    if (begin >= end) {
        box.minimum.fill(0u);
        box.maximum.fill(0u);
    }
    return box;
}

unsigned int SplitChannel(const QuantBox& box) noexcept {
    // Alpha discontinuities are especially visible on edges, so give the alpha
    // range a modest extra weight when deciding which dimension to split.
    static constexpr std::array<double, 4> kWeights{1.0, 1.08, 0.92, 1.45};
    unsigned int best = 0u;
    double bestRange = -1.0;
    for (unsigned int channel = 0u; channel < 4u; ++channel) {
        const double range = static_cast<double>(box.maximum[channel] - box.minimum[channel]) *
            kWeights[channel];
        if (range > bestRange) {
            bestRange = range;
            best = channel;
        }
    }
    return best;
}

double SplitPriority(const QuantBox& box) noexcept {
    if (box.end <= box.begin + 1u || box.weight == 0u) return -1.0;
    const unsigned int channel = SplitChannel(box);
    const double range = static_cast<double>(box.maximum[channel] - box.minimum[channel]);
    return range * range * std::sqrt(static_cast<double>(box.weight));
}

std::uint32_t PackArgb(
    std::uint64_t sumR,
    std::uint64_t sumG,
    std::uint64_t sumB,
    std::uint64_t sumA,
    std::uint64_t count) noexcept {
    if (count == 0u) return 0u;
    const auto average = [count](std::uint64_t sum) -> std::uint32_t {
        return static_cast<std::uint32_t>(std::min<std::uint64_t>(255u, (sum + count / 2u) / count));
    };
    const std::uint32_t red = average(sumR);
    const std::uint32_t green = average(sumG);
    const std::uint32_t blue = average(sumB);
    const std::uint32_t alpha = average(sumA);
    return (alpha << 24u) | (red << 16u) | (green << 8u) | blue;
}

}  // namespace

bool BuildPbgraQuantizationPlan(
    const std::uint8_t* pbgra,
    unsigned int width,
    unsigned int height,
    const std::vector<unsigned int>& requestedColors,
    PngQuantizationPlan& output) {
    output = {};
    if (!pbgra || width == 0u || height == 0u || requestedColors.empty()) return false;
    std::vector<unsigned int> targets;
    try {
        targets = requestedColors;
        targets.erase(std::remove_if(targets.begin(), targets.end(), [](unsigned int value) {
            return value < 2u || value > 256u;
        }), targets.end());
        std::sort(targets.begin(), targets.end());
        targets.erase(std::unique(targets.begin(), targets.end()), targets.end());
    } catch (...) {
        return false;
    }
    if (targets.empty()) return false;

    const std::uint64_t pixelCount64 = static_cast<std::uint64_t>(width) * height;
    if (pixelCount64 > std::numeric_limits<std::size_t>::max()) return false;
    const std::size_t pixelCount = static_cast<std::size_t>(pixelCount64);

    std::vector<HistogramBin> histogram;
    try {
        histogram.resize(kHistogramSize);
    } catch (...) {
        return false;
    }

    const auto& unpremulLut = UnpremultiplyLut();
    for (std::size_t index = 0u; index < pixelCount; ++index) {
        const std::uint8_t* pixel = pbgra + index * 4u;
        const std::uint8_t alpha = pixel[3];
        const std::size_t alphaRow = static_cast<std::size_t>(alpha) << 8u;
        const std::uint8_t blue = unpremulLut[alphaRow | pixel[0]];
        const std::uint8_t green = unpremulLut[alphaRow | pixel[1]];
        const std::uint8_t red = unpremulLut[alphaRow | pixel[2]];
        const std::uint32_t key = HistogramKey(red, green, blue, alpha);
        HistogramBin& bin = histogram[key];
        if (bin.count == std::numeric_limits<std::uint32_t>::max()) return false;
        ++bin.count;
        bin.sumR += red;
        bin.sumG += green;
        bin.sumB += blue;
        bin.sumA += alpha;
    }

    std::vector<QuantPoint> points;
    try {
        points.reserve(std::min<std::size_t>(pixelCount, kHistogramSize));
        for (std::size_t key = 0u; key < histogram.size(); ++key) {
            const HistogramBin& bin = histogram[key];
            if (bin.count == 0u) continue;
            QuantPoint point;
            point.key = static_cast<std::uint32_t>(key);
            point.count = bin.count;
            point.sumR = bin.sumR;
            point.sumG = bin.sumG;
            point.sumB = bin.sumB;
            point.sumA = bin.sumA;
            point.average = {
                static_cast<std::uint8_t>((bin.sumR + bin.count / 2u) / bin.count),
                static_cast<std::uint8_t>((bin.sumG + bin.count / 2u) / bin.count),
                static_cast<std::uint8_t>((bin.sumB + bin.count / 2u) / bin.count),
                static_cast<std::uint8_t>((bin.sumA + bin.count / 2u) / bin.count)};
            points.push_back(point);
        }
    } catch (...) {
        return false;
    }
    // Histogram storage is no longer needed once points have been compacted.
    histogram.clear();
    if (points.empty()) return false;

    const unsigned int maximumTarget = targets.back();
    std::vector<QuantBox> boxes;
    std::vector<std::pair<unsigned int, std::vector<QuantBox>>> snapshots;
    try {
        boxes.reserve(maximumTarget);
        boxes.push_back(MeasureBox(points, 0u, points.size()));
        snapshots.reserve(targets.size());
    } catch (...) {
        return false;
    }

    const auto captureIfRequested = [&]() -> bool {
        const unsigned int count = static_cast<unsigned int>(boxes.size());
        if (!std::binary_search(targets.begin(), targets.end(), count)) return true;
        try {
            snapshots.emplace_back(count, boxes);
        } catch (...) {
            return false;
        }
        return true;
    };
    if (!captureIfRequested()) return false;

    while (boxes.size() < maximumTarget) {
        std::size_t selected = boxes.size();
        double bestPriority = -1.0;
        for (std::size_t index = 0u; index < boxes.size(); ++index) {
            const double priority = SplitPriority(boxes[index]);
            if (priority > bestPriority) {
                bestPriority = priority;
                selected = index;
            }
        }
        if (selected >= boxes.size() || bestPriority <= 0.0) break;

        QuantBox box = boxes[selected];
        const unsigned int channel = SplitChannel(box);
        std::sort(points.begin() + static_cast<std::ptrdiff_t>(box.begin),
                  points.begin() + static_cast<std::ptrdiff_t>(box.end),
                  [channel](const QuantPoint& left, const QuantPoint& right) {
                      if (left.average[channel] != right.average[channel]) {
                          return left.average[channel] < right.average[channel];
                      }
                      return left.key < right.key;
                  });

        const std::uint64_t half = (box.weight + 1u) / 2u;
        std::uint64_t cumulative = 0u;
        std::size_t split = box.begin + 1u;
        for (std::size_t index = box.begin; index + 1u < box.end; ++index) {
            cumulative += points[index].count;
            if (cumulative >= half) {
                split = index + 1u;
                break;
            }
        }
        if (split <= box.begin || split >= box.end) break;
        boxes[selected] = MeasureBox(points, box.begin, split);
        boxes.push_back(MeasureBox(points, split, box.end));
        if (!captureIfRequested()) return false;
    }

    // Any requested color count above the number of splittable color clusters
    // uses the final partition. It is still a valid <= requestedColors palette.
    std::vector<QuantBox> finalPartition;
    try {
        finalPartition = boxes;
        for (unsigned int target : targets) {
            const bool captured = std::any_of(snapshots.begin(), snapshots.end(), [target](const auto& item) {
                return item.first == target;
            });
            if (!captured) snapshots.emplace_back(target, finalPartition);
        }
    } catch (...) {
        return false;
    }

    // Assign one stable base index per final leaf. Later candidates only remap
    // this byte plane, avoiding another full RGBA histogram/unpremultiply pass.
    std::vector<QuantBox> finalBoxes = finalPartition;
    std::stable_sort(finalBoxes.begin(), finalBoxes.end(), [](const QuantBox& left, const QuantBox& right) {
        return left.weight > right.weight;
    });
    if (finalBoxes.empty() || finalBoxes.size() > 256u) return false;
    std::vector<std::uint16_t> baseLookup;
    try {
        baseLookup.assign(kHistogramSize, std::numeric_limits<std::uint16_t>::max());
        for (std::size_t baseIndex = 0u; baseIndex < finalBoxes.size(); ++baseIndex) {
            const QuantBox& box = finalBoxes[baseIndex];
            for (std::size_t pointIndex = box.begin; pointIndex < box.end; ++pointIndex) {
                baseLookup[points[pointIndex].key] = static_cast<std::uint16_t>(baseIndex);
            }
        }
        output.baseIndices.resize(pixelCount);
        for (std::size_t index = 0u; index < pixelCount; ++index) {
            const std::uint32_t key = HistogramKeyFromPbgra(pbgra + index * 4u);
            const std::uint16_t baseIndex = baseLookup[key];
            if (baseIndex == std::numeric_limits<std::uint16_t>::max() || baseIndex > 255u) {
                output = {};
                return false;
            }
            output.baseIndices[index] = static_cast<std::uint8_t>(baseIndex);
        }
        baseLookup.clear();
        baseLookup.shrink_to_fit();

        output.levels.reserve(targets.size());
        for (unsigned int target : targets) {
            auto snapshotIt = std::find_if(snapshots.begin(), snapshots.end(), [target](const auto& item) {
                return item.first == target;
            });
            if (snapshotIt == snapshots.end()) {
                output = {};
                return false;
            }
            std::vector<QuantBox> levelBoxes = snapshotIt->second;
            std::stable_sort(levelBoxes.begin(), levelBoxes.end(), [](const QuantBox& left, const QuantBox& right) {
                return left.weight > right.weight;
            });
            if (levelBoxes.empty() || levelBoxes.size() > target) {
                output = {};
                return false;
            }

            PngQuantizationLevel level;
            level.maximumColors = target;
            level.paletteArgb.reserve(std::max<std::size_t>(2u, levelBoxes.size()));
            for (const QuantBox& box : levelBoxes) {
                std::uint64_t sumR = 0u, sumG = 0u, sumB = 0u, sumA = 0u, count = 0u;
                for (std::size_t pointIndex = box.begin; pointIndex < box.end; ++pointIndex) {
                    const QuantPoint& point = points[pointIndex];
                    sumR += point.sumR;
                    sumG += point.sumG;
                    sumB += point.sumB;
                    sumA += point.sumA;
                    count += point.count;
                }
                level.paletteArgb.push_back(PackArgb(sumR, sumG, sumB, sumA, count));
            }
            while (level.paletteArgb.size() < 2u) {
                level.paletteArgb.push_back(level.paletteArgb.front());
            }

            level.baseIndexToLevelIndex.resize(finalBoxes.size(), 0u);
            for (std::size_t baseIndex = 0u; baseIndex < finalBoxes.size(); ++baseIndex) {
                const QuantBox& baseBox = finalBoxes[baseIndex];
                bool found = false;
                for (std::size_t levelIndex = 0u; levelIndex < levelBoxes.size(); ++levelIndex) {
                    const QuantBox& levelBox = levelBoxes[levelIndex];
                    if (baseBox.begin >= levelBox.begin && baseBox.end <= levelBox.end) {
                        level.baseIndexToLevelIndex[baseIndex] = static_cast<std::uint8_t>(levelIndex);
                        found = true;
                        break;
                    }
                }
                if (!found) {
                    output = {};
                    return false;
                }
            }
            output.levels.push_back(std::move(level));
        }
    } catch (...) {
        output = {};
        return false;
    }
    return true;
}

bool MaterializePbgraQuantizationLevel(
    const PngQuantizationPlan& plan,
    unsigned int maximumColors,
    PngIndexedImage& output) {
    output = {};
    const auto level = std::find_if(plan.levels.begin(), plan.levels.end(), [maximumColors](const PngQuantizationLevel& item) {
        return item.maximumColors == maximumColors;
    });
    if (level == plan.levels.end() || level->paletteArgb.size() < 2u ||
        level->paletteArgb.size() > maximumColors || plan.baseIndices.empty()) {
        return false;
    }
    try {
        output.paletteArgb = level->paletteArgb;
        output.indices.resize(plan.baseIndices.size());
    } catch (...) {
        output = {};
        return false;
    }
    for (std::size_t index = 0u; index < plan.baseIndices.size(); ++index) {
        const std::uint8_t baseIndex = plan.baseIndices[index];
        if (baseIndex >= level->baseIndexToLevelIndex.size()) {
            output = {};
            return false;
        }
        output.indices[index] = level->baseIndexToLevelIndex[baseIndex];
    }
    return true;
}

bool QuantizePbgraToIndexed(
    const std::uint8_t* pbgra,
    unsigned int width,
    unsigned int height,
    unsigned int maximumColors,
    PngIndexedImage& output) {
    PngQuantizationPlan plan;
    if (!BuildPbgraQuantizationPlan(pbgra, width, height, {maximumColors}, plan)) return false;
    return MaterializePbgraQuantizationLevel(plan, maximumColors, output);
}

}  // namespace fasticc
