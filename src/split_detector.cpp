#include "split_detector.h"
#include "split_session.h"
#ifdef FASTICC_HAVE_OPENCV
#include <opencv2/imgproc.hpp>
#endif

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <limits>
#include <numeric>
#include <new>
#include <tuple>
#include <utility>
#include <vector>

namespace fasticc {
namespace {

struct Pixel {
    float b = 0.0f;
    float g = 0.0f;
    float r = 0.0f;
};

struct AnalysisImage {
    int width = 0;
    int height = 0;
    std::vector<Pixel> pixels;
    // Optional OpenCV line evidence.  These are analysis-only 1D projections; the
    // original scalar detector remains authoritative and is always available.
    std::vector<float> verticalLineEvidence;
    std::vector<float> horizontalLineEvidence;
    float scaleX = 1.0f;
    float scaleY = 1.0f;
};

struct AxisStats {
    std::vector<float> edge;
    std::vector<float> uniformity;
    std::vector<Pixel> meanColor;
};

struct CandidateBand {
    int start = 0;
    int end = 0;
    float score = 0.0f;
};

float Luma(const Pixel& p) noexcept {
    return 0.0722f * p.b + 0.7152f * p.g + 0.2126f * p.r;
}

float ColorDistance(const Pixel& a, const Pixel& b) noexcept {
    const float db = a.b - b.b;
    const float dg = a.g - b.g;
    const float dr = a.r - b.r;
    return std::sqrt(db * db + dg * dg + dr * dr);
}

Pixel ReadPixel(const SplitImageView& image, std::uint32_t x, std::uint32_t y) noexcept {
    const std::uint8_t* p = image.bgra + static_cast<std::size_t>(y) * image.stride +
        static_cast<std::size_t>(x) * 4u;
    return Pixel{static_cast<float>(p[0]), static_cast<float>(p[1]), static_cast<float>(p[2])};
}

AnalysisImage MakeAnalysisImage(const SplitImageView& source) {
    AnalysisImage result;
    if (!source.Valid()) return result;
    constexpr int kMaximumEdge = 1600;
    const double factor = std::min(1.0, static_cast<double>(kMaximumEdge) /
        static_cast<double>(std::max(source.width, source.height)));
    result.width = std::max(2, static_cast<int>(std::lround(source.width * factor)));
    result.height = std::max(2, static_cast<int>(std::lround(source.height * factor)));
    result.scaleX = static_cast<float>(source.width) / static_cast<float>(result.width);
    result.scaleY = static_cast<float>(source.height) / static_cast<float>(result.height);
    result.pixels.resize(static_cast<std::size_t>(result.width) * result.height);

    // Keep the established nearest-sample analysis pixels exactly. OpenCV evidence below is
    // auxiliary only and must not silently change every legacy split statistic.
    for (int y = 0; y < result.height; ++y) {
        const std::uint32_t sy = std::min<std::uint32_t>(source.height - 1u,
            static_cast<std::uint32_t>((static_cast<std::uint64_t>(y) * source.height) /
                static_cast<std::uint32_t>(result.height)));
        for (int x = 0; x < result.width; ++x) {
            const std::uint32_t sx = std::min<std::uint32_t>(source.width - 1u,
                static_cast<std::uint32_t>((static_cast<std::uint64_t>(x) * source.width) /
                    static_cast<std::uint32_t>(result.width)));
            result.pixels[static_cast<std::size_t>(y) * result.width + x] = ReadPixel(source, sx, sy);
        }
    }

#ifdef FASTICC_HAVE_OPENCV
    try {
        cv::Mat src(static_cast<int>(source.height), static_cast<int>(source.width), CV_8UC4,
                    const_cast<std::uint8_t*>(source.bgra), source.stride);
        cv::Mat scaled;
        cv::resize(src, scaled, cv::Size(result.width, result.height), 0.0, 0.0, cv::INTER_AREA);
        cv::Mat gray, gx, gy, ax, ay, canny, verticalClosed, horizontalClosed;
        cv::cvtColor(scaled, gray, cv::COLOR_BGRA2GRAY);
        cv::Scharr(gray, gx, CV_32F, 1, 0, 1.0 / 32.0, 0.0, cv::BORDER_REFLECT_101);
        cv::Scharr(gray, gy, CV_32F, 0, 1, 1.0 / 32.0, 0.0, cv::BORDER_REFLECT_101);
        ax = cv::abs(gx); ay = cv::abs(gy);
        cv::Canny(gray, canny, 48.0, 128.0, 3, true);
        cv::morphologyEx(canny, verticalClosed, cv::MORPH_CLOSE,
            cv::getStructuringElement(cv::MORPH_RECT, cv::Size(1, 5)));
        cv::morphologyEx(canny, horizontalClosed, cv::MORPH_CLOSE,
            cv::getStructuringElement(cv::MORPH_RECT, cv::Size(5, 1)));
        cv::Mat gxMean, gyMean, vCoverage, hCoverage;
        cv::reduce(ax, gxMean, 0, cv::REDUCE_AVG, CV_32F);
        cv::reduce(ay, gyMean, 1, cv::REDUCE_AVG, CV_32F);
        cv::reduce(verticalClosed, vCoverage, 0, cv::REDUCE_AVG, CV_32F);
        cv::reduce(horizontalClosed, hCoverage, 1, cv::REDUCE_AVG, CV_32F);
        result.verticalLineEvidence.resize(static_cast<std::size_t>(result.width));
        result.horizontalLineEvidence.resize(static_cast<std::size_t>(result.height));
        for (int x = 0; x < result.width; ++x) {
            result.verticalLineEvidence[static_cast<std::size_t>(x)] =
                gxMean.at<float>(0, x) + 10.0f * (vCoverage.at<float>(0, x) / 255.0f);
        }
        for (int y = 0; y < result.height; ++y) {
            result.horizontalLineEvidence[static_cast<std::size_t>(y)] =
                gyMean.at<float>(y, 0) + 10.0f * (hCoverage.at<float>(y, 0) / 255.0f);
        }
    } catch (const cv::Exception&) {
        result.verticalLineEvidence.clear();
        result.horizontalLineEvidence.clear();
    } catch (const std::bad_alloc&) {
        result.verticalLineEvidence.clear();
        result.horizontalLineEvidence.clear();
    }
#endif
    return result;
}

const Pixel& At(const AnalysisImage& image, int x, int y) noexcept {
    x = std::clamp(x, 0, image.width - 1);
    y = std::clamp(y, 0, image.height - 1);
    return image.pixels[static_cast<std::size_t>(y) * image.width + x];
}

AxisStats ComputeAxisStats(const AnalysisImage& image, SplitOrientation orientation) {
    AxisStats stats;
    const int extent = orientation == SplitOrientation::Horizontal ? image.height : image.width;
    const int across = orientation == SplitOrientation::Horizontal ? image.width : image.height;
    stats.edge.assign(static_cast<std::size_t>(extent), 0.0f);
    stats.uniformity.assign(static_cast<std::size_t>(extent), 0.0f);
    stats.meanColor.assign(static_cast<std::size_t>(extent), Pixel{});
    const int step = std::max(1, across / 512);
    for (int i = 0; i < extent; ++i) {
        Pixel mean{};
        float meanL = 0.0f;
        float meanL2 = 0.0f;
        float edge = 0.0f;
        int count = 0;
        for (int j = 0; j < across; j += step) {
            const Pixel p = orientation == SplitOrientation::Horizontal ? At(image, j, i) : At(image, i, j);
            mean.r += p.r; mean.g += p.g; mean.b += p.b;
            const float l = Luma(p);
            meanL += l;
            meanL2 += l * l;
            if (i > 0) {
                const Pixel q = orientation == SplitOrientation::Horizontal ? At(image, j, i - 1) : At(image, i - 1, j);
                edge += std::abs(p.r - q.r) + std::abs(p.g - q.g) + std::abs(p.b - q.b);
            }
            ++count;
        }
        if (count > 0) {
            mean.r /= count; mean.g /= count; mean.b /= count;
            meanL /= count; meanL2 /= count;
            const float variance = std::max(0.0f, meanL2 - meanL * meanL);
            stats.meanColor[static_cast<std::size_t>(i)] = mean;
            stats.uniformity[static_cast<std::size_t>(i)] = 1.0f / (1.0f + std::sqrt(variance) / 6.0f);
            const float legacyEdge = count > 0 ? edge / (count * 3.0f) : 0.0f;
            const auto& cvEvidence = orientation == SplitOrientation::Horizontal
                ? image.horizontalLineEvidence : image.verticalLineEvidence;
            const float extra = static_cast<std::size_t>(i) < cvEvidence.size()
                ? cvEvidence[static_cast<std::size_t>(i)] : 0.0f;
            // Preserve legacy detector authority. OpenCV may only strengthen a location
            // that already has substantial legacy RGB-difference evidence; it cannot
            // manufacture a new split candidate from Canny/Scharr alone.
            const float gatedExtra = legacyEdge >= 3.0f ? 0.35f * extra : 0.0f;
            stats.edge[static_cast<std::size_t>(i)] = legacyEdge + std::min(gatedExtra, legacyEdge * 0.25f);
        }
    }
    if (extent > 2) {
        std::vector<float> smoothed = stats.edge;
        for (int i = 1; i + 1 < extent; ++i) {
            smoothed[static_cast<std::size_t>(i)] =
                (stats.edge[static_cast<std::size_t>(i - 1)] +
                 stats.edge[static_cast<std::size_t>(i)] * 2.0f +
                 stats.edge[static_cast<std::size_t>(i + 1)]) * 0.25f;
        }
        stats.edge.swap(smoothed);
    }
    return stats;
}

std::pair<float, float> MeanStd(const std::vector<float>& values) {
    if (values.empty()) return {0.0f, 0.0f};
    const double sum = std::accumulate(values.begin(), values.end(), 0.0);
    const double mean = sum / values.size();
    double variance = 0.0;
    for (float v : values) {
        const double d = v - mean;
        variance += d * d;
    }
    variance /= values.size();
    return {static_cast<float>(mean), static_cast<float>(std::sqrt(variance))};
}

int MapAnalysisCoordinate(int value, float scale, int sourceExtent) noexcept {
    return std::clamp(static_cast<int>(std::lround(value * scale)), 1, std::max(1, sourceExtent - 1));
}

SplitBoundary MapBand(
    const CandidateBand& band,
    SplitOrientation orientation,
    const AnalysisImage& analysis,
    const SplitImageView& source) {
    const float scale = orientation == SplitOrientation::Horizontal ? analysis.scaleY : analysis.scaleX;
    const int extent = static_cast<int>(orientation == SplitOrientation::Horizontal ? source.height : source.width);
    int start = MapAnalysisCoordinate(band.start, scale, extent);
    int end = MapAnalysisCoordinate(band.end, scale, extent);
    if (end <= start) end = std::min(extent - 1, start + 1);
    return SplitBoundary{orientation, SplitBoundaryType::SeparatorBand, start, end};
}

std::vector<float> SmoothGridStrength(const std::vector<float>& values, int radius) {
    if (values.empty()) return {};
    std::vector<double> prefix(values.size() + 1u, 0.0);
    for (std::size_t i = 0; i < values.size(); ++i) prefix[i + 1u] = prefix[i] + values[i];
    std::vector<float> result(values.size(), 0.0f);
    for (int i = 0; i < static_cast<int>(values.size()); ++i) {
        const int lo = std::max(0, i - radius);
        const int hi = std::min(static_cast<int>(values.size()) - 1, i + radius);
        result[static_cast<std::size_t>(i)] = static_cast<float>(
            (prefix[static_cast<std::size_t>(hi) + 1u] - prefix[static_cast<std::size_t>(lo)]) /
            static_cast<double>(hi - lo + 1));
    }
    return result;
}

std::vector<float> GridGlobalStrength(const AnalysisImage& image, bool verticalSeams) {
    const int extent = verticalSeams ? image.width : image.height;
    const int across = verticalSeams ? image.height : image.width;
    std::vector<float> strength(static_cast<std::size_t>(extent), 0.0f);
    for (int channel = 0; channel < 3; ++channel) {
        std::vector<float> means(static_cast<std::size_t>(extent), 0.0f);
        for (int i = 0; i < extent; ++i) {
            double total = 0.0;
            for (int j = 0; j < across; ++j) {
                const Pixel& pixel = verticalSeams ? At(image, i, j) : At(image, j, i);
                total += channel == 0 ? pixel.r : (channel == 1 ? pixel.g : pixel.b);
            }
            means[static_cast<std::size_t>(i)] = static_cast<float>(total / std::max(1, across));
        }
        std::vector<float> channelStrength(static_cast<std::size_t>(extent), 0.0f);
        for (int i = 1; i < extent; ++i) {
            channelStrength[static_cast<std::size_t>(i)] = std::abs(
                means[static_cast<std::size_t>(i)] - means[static_cast<std::size_t>(i - 1)]);
        }
        channelStrength = SmoothGridStrength(channelStrength, std::max(1, extent / 180));
        for (int i = 0; i < extent; ++i) {
            strength[static_cast<std::size_t>(i)] = std::max(
                strength[static_cast<std::size_t>(i)], channelStrength[static_cast<std::size_t>(i)]);
        }
    }
    return strength;
}

std::vector<int> ExtractGridPeaks(const std::vector<float>& strength, float minimumGapRatio) {
    if (strength.size() < 5u) return {};
    const auto [mean, stdev] = MeanStd(strength);
    const float threshold = mean + stdev;
    std::vector<int> raw;
    int runStart = -1;
    for (int i = 0; i <= static_cast<int>(strength.size()); ++i) {
        const bool pass = i < static_cast<int>(strength.size()) && strength[static_cast<std::size_t>(i)] >= threshold;
        if (pass && runStart < 0) runStart = i;
        if (!pass && runStart >= 0) {
            double weight = 0.0;
            double weightedPosition = 0.0;
            for (int p = runStart; p < i; ++p) {
                weight += strength[static_cast<std::size_t>(p)];
                weightedPosition += static_cast<double>(p) * strength[static_cast<std::size_t>(p)];
            }
            raw.push_back(weight > 0.0 ? static_cast<int>(std::lround(weightedPosition / weight)) : (runStart + i - 1) / 2);
            runStart = -1;
        }
    }
    const int extent = static_cast<int>(strength.size());
    const int edgeMargin = std::max(6, static_cast<int>(extent * 0.05f));
    raw.erase(std::remove_if(raw.begin(), raw.end(), [&](int p) {
        return p < edgeMargin || p > extent - 1 - edgeMargin;
    }), raw.end());
    const int minimumGap = std::max(6, static_cast<int>(extent * minimumGapRatio));
    std::vector<int> peaks;
    for (int p : raw) {
        if (peaks.empty() || p - peaks.back() >= minimumGap) peaks.push_back(p);
        else if (strength[static_cast<std::size_t>(p)] > strength[static_cast<std::size_t>(peaks.back())]) peaks.back() = p;
    }
    return peaks;
}

float GridSpansCv(const std::vector<int>& cuts, int total) {
    std::vector<int> bounds{0};
    bounds.insert(bounds.end(), cuts.begin(), cuts.end());
    bounds.push_back(total);
    std::sort(bounds.begin(), bounds.end());
    std::vector<float> spans;
    for (std::size_t i = 1; i < bounds.size(); ++i) spans.push_back(static_cast<float>(bounds[i] - bounds[i - 1]));
    const auto [mean, stdev] = MeanStd(spans);
    return mean > 0.0001f ? stdev / mean : 999.0f;
}

bool GridPeakCountAllows(const std::vector<int>& horizontal, const std::vector<int>& vertical, int divisions) {
    const int expected = divisions - 1;
    const int maximumMiss = std::max(1, (expected + 1) / 2);
    const auto valid = [&](std::size_t count) {
        return static_cast<int>(count) >= expected - maximumMiss && static_cast<int>(count) <= expected + 1;
    };
    return valid(horizontal.size()) && valid(vertical.size());
}

float GridSeamScore(const AnalysisImage& image, bool vertical, int position, int offset,
    int acrossBegin = 0, int acrossEnd = -1) {
    const int extent = vertical ? image.width : image.height;
    const int across = vertical ? image.height : image.width;
    if (acrossEnd < 0) acrossEnd = across;
    const int before = std::max(0, position - offset);
    const int after = std::min(extent - 1, position + offset);
    double total = 0.0;
    int count = 0;
    for (int j = std::max(0, acrossBegin); j < std::min(across, acrossEnd); j += 3) {
        const Pixel& a = vertical ? At(image, before, j) : At(image, j, before);
        const Pixel& b = vertical ? At(image, after, j) : At(image, j, after);
        total += (std::abs(a.r - b.r) + std::abs(a.g - b.g) + std::abs(a.b - b.b)) / 3.0;
        ++count;
    }
    return count > 0 ? static_cast<float>(total / count) : 0.0f;
}

std::vector<int> DetectReferenceGridSeams(const AnalysisImage& image, bool vertical, int divisions,
    float peakStdFactor, float peakRatioMinimum, float offsetRatioMaximum,
    int acrossBegin = 0, int acrossEnd = -1) {
    const int extent = vertical ? image.width : image.height;
    const int cell = std::max(1, extent / divisions);
    const int radius = std::clamp(static_cast<int>(std::lround(cell * 0.12f)), 8, 42);
    const int sampleOffset = std::max(2, radius / 3);
    std::vector<int> cuts;
    for (int seam = 1; seam < divisions; ++seam) {
        const int expected = static_cast<int>(std::lround(static_cast<double>(extent) * seam / divisions));
        const int lo = std::max(1, expected - radius);
        const int hi = std::min(extent - 2, expected + radius);
        std::vector<float> scores;
        scores.reserve(static_cast<std::size_t>(hi - lo + 1));
        for (int p = lo; p <= hi; ++p) scores.push_back(GridSeamScore(image, vertical, p, sampleOffset, acrossBegin, acrossEnd));
        const auto [mean, stdev] = MeanStd(scores);
        const auto best = std::max_element(scores.begin(), scores.end());
        if (best == scores.end()) continue;
        const int position = lo + static_cast<int>(std::distance(scores.begin(), best));
        if (*best < mean + peakStdFactor * stdev) continue;
        if (*best / std::max(mean, 0.000001f) < peakRatioMinimum) continue;
        if (std::abs(position - expected) / static_cast<float>(std::max(1, radius)) > offsetRatioMaximum) continue;
        cuts.push_back(position);
    }
    return cuts;
}

bool ReferenceGridCandidate(const AnalysisImage& image, int divisions, float peakStdFactor,
    float peakRatioMinimum, float offsetRatioMaximum) {
    const auto columns = DetectReferenceGridSeams(image, true, divisions, peakStdFactor, peakRatioMinimum, offsetRatioMaximum);
    const auto rows = DetectReferenceGridSeams(image, false, divisions, peakStdFactor, peakRatioMinimum, offsetRatioMaximum);
    if (columns.size() != static_cast<std::size_t>(divisions - 1) || rows.size() != static_cast<std::size_t>(divisions - 1)) return false;
    const float cvLimit = divisions == 4 ? 0.12f : 0.18f;
    const float positionTolerance = divisions == 4 ? 0.16f : 0.24f;
    if (GridSpansCv(columns, image.width) > cvLimit || GridSpansCv(rows, image.height) > cvLimit) return false;
    const auto positionsMatch = [&](const std::vector<int>& cuts, int total) {
        const float cell = static_cast<float>(total) / divisions;
        for (int i = 1; i < divisions; ++i) {
            if (std::abs(cuts[static_cast<std::size_t>(i - 1)] - cell * i) > cell * positionTolerance) return false;
        }
        return true;
    };
    if (!positionsMatch(columns, image.width) || !positionsMatch(rows, image.height)) return false;
    if (static_cast<float>(image.width) / divisions * image.scaleX < 60.0f ||
        static_cast<float>(image.height) / divisions * image.scaleY < 60.0f) return false;
    if (divisions == 2) {
        const int halfWidth = std::min(200, image.width) / 2;
        const int halfHeight = std::min(200, image.height) / 2;
        const int x0 = image.width / 2 - halfWidth;
        const int x1 = image.width / 2 + halfWidth;
        const int y0 = image.height / 2 - halfHeight;
        const int y1 = image.height / 2 + halfHeight;
        const auto centerColumn = DetectReferenceGridSeams(image, true, 2,
            std::max(0.90f, peakStdFactor - 0.20f), std::max(1.05f, peakRatioMinimum - 0.10f),
            std::min(1.40f, offsetRatioMaximum + 0.30f), y0, y1);
        const auto centerRow = DetectReferenceGridSeams(image, false, 2,
            std::max(0.90f, peakStdFactor - 0.20f), std::max(1.05f, peakRatioMinimum - 0.10f),
            std::min(1.40f, offsetRatioMaximum + 0.30f), x0, x1);
        if (centerColumn.size() != 1u || centerRow.size() != 1u) return false;
    }
    return true;
}

int DetectReferenceGrid(const AnalysisImage& image) {
    const std::vector<float> horizontalStrength = GridGlobalStrength(image, true);
    const std::vector<float> verticalStrength = GridGlobalStrength(image, false);
    for (int divisions : {4, 3, 2}) {
        const float gap = divisions == 4 ? 0.18f : (divisions == 3 ? 0.24f : 0.30f);
        const auto horizontalPeaks = ExtractGridPeaks(horizontalStrength, gap);
        const auto verticalPeaks = ExtractGridPeaks(verticalStrength, gap);
        if (!GridPeakCountAllows(horizontalPeaks, verticalPeaks, divisions)) continue;
        if (GridSpansCv(horizontalPeaks, image.width) > 0.60f || GridSpansCv(verticalPeaks, image.height) > 0.60f) continue;
        const float stdFactor = divisions == 4 ? 1.45f : 1.25f;
        const float ratioMinimum = divisions == 4 ? 1.28f : 1.18f;
        const float offsetMaximum = divisions == 4 ? 0.72f : 1.0f;
        if (ReferenceGridCandidate(image, divisions, stdFactor, ratioMinimum, offsetMaximum)) return divisions;
    }
    return 0;
}

CandidateBand DetectUniformBandNear(
    const AxisStats& stats,
    int anchor,
    int radius,
    float edgeMean,
    float edgeStd) {
    const int extent = static_cast<int>(stats.edge.size());
    if (extent <= 2) return {};
    const int begin = std::max(1, anchor - radius);
    const int end = std::min(extent - 2, anchor + radius);
    int bestStart = -1;
    int bestEnd = -1;
    float bestScore = 0.0f;
    for (int i = begin; i <= end;) {
        const bool lowTexture = stats.uniformity[static_cast<std::size_t>(i)] >= 0.84f;
        const bool notAnEdge = stats.edge[static_cast<std::size_t>(i)] <= edgeMean + edgeStd * 0.55f + 2.0f;
        if (!lowTexture || !notAnEdge) { ++i; continue; }
        const Pixel base = stats.meanColor[static_cast<std::size_t>(i)];
        int j = i + 1;
        while (j <= end && stats.uniformity[static_cast<std::size_t>(j)] >= 0.80f &&
               ColorDistance(base, stats.meanColor[static_cast<std::size_t>(j)]) <= 18.0f) {
            ++j;
        }
        const int thickness = j - i;
        if (thickness >= 2) {
            const float center = (i + j - 1) * 0.5f;
            const float distancePenalty = 1.0f - std::clamp(std::abs(center - anchor) / std::max(1.0f, static_cast<float>(radius)), 0.0f, 1.0f);
            const float score = thickness * (0.55f + 0.45f * distancePenalty);
            if (score > bestScore) { bestScore = score; bestStart = i; bestEnd = j; }
        }
        i = std::max(i + 1, j);
    }
    return CandidateBand{bestStart, bestEnd, bestScore};
}

SplitBoundary RefineOnAnalysis(
    const AnalysisImage& analysis,
    const SplitImageView& source,
    SplitOrientation orientation,
    int sourceAnchor) {
    const float scale = orientation == SplitOrientation::Horizontal ? analysis.scaleY : analysis.scaleX;
    const int sourceExtent = static_cast<int>(orientation == SplitOrientation::Horizontal ? source.height : source.width);
    const int analysisExtent = orientation == SplitOrientation::Horizontal ? analysis.height : analysis.width;
    const int anchor = std::clamp(static_cast<int>(std::lround(sourceAnchor / std::max(0.0001f, scale))), 1, analysisExtent - 2);
    const AxisStats stats = ComputeAxisStats(analysis, orientation);
    const auto [mean, stdev] = MeanStd(stats.edge);
    // Manual refinement belongs to the user's new anchor, not to the previous
    // automatic result. Keep the search local in source pixels so a dragged line
    // can never jump back across the image to an older strong seam.
    constexpr int kMaximumSourceSnapRadius = 12;
    const int radius = std::max(1, static_cast<int>(std::lround(
        kMaximumSourceSnapRadius / std::max(0.0001f, scale))));
    const CandidateBand band = DetectUniformBandNear(stats, anchor, radius, mean, stdev);
    if (band.start >= 0 && band.end > band.start) {
        SplitBoundary mapped = MapBand(band, orientation, analysis, source);
        if (std::abs(mapped.Center() - sourceAnchor) <= kMaximumSourceSnapRadius) return mapped;
    }
    int best = anchor;
    float peak = -1.0f;
    for (int i = std::max(1, anchor - radius); i <= std::min(analysisExtent - 2, anchor + radius); ++i) {
        const float distance = static_cast<float>(std::abs(i - anchor)) / std::max(1, radius);
        const float weighted = stats.edge[static_cast<std::size_t>(i)] * (1.0f - distance * 0.18f);
        if (weighted > peak) { peak = weighted; best = i; }
    }
    const int coordinate = MapAnalysisCoordinate(best, scale, sourceExtent);
    return SplitBoundary{orientation, SplitBoundaryType::DirectCut, coordinate, coordinate};
}

SplitDetectionResult BuildForcedGrid(
    const SplitImageView& source,
    const AnalysisImage&,
    int rows,
    int cols) {
    SplitDetectionResult result;
    const int clampedRows = std::clamp(rows, 1, 8);
    const int clampedCols = std::clamp(cols, 1, 8);
    result.sourceWidth = source.width;
    result.sourceHeight = source.height;
    // Grid dimensions are a manual layout contract. Put guides exactly at the
    // requested divisions and defer pixel-aware refinement until export.
    for (int k = 1; k < clampedRows; ++k) {
        const int coordinate = static_cast<int>(
            static_cast<std::uint64_t>(source.height) * k / clampedRows);
        result.boundaries.push_back({SplitOrientation::Horizontal,
            SplitBoundaryType::DirectCut, coordinate, coordinate});
    }
    for (int k = 1; k < clampedCols; ++k) {
        const int coordinate = static_cast<int>(
            static_cast<std::uint64_t>(source.width) * k / clampedCols);
        result.boundaries.push_back({SplitOrientation::Vertical,
            SplitBoundaryType::DirectCut, coordinate, coordinate});
    }
    result.confidence = 1.0f;
    NormalizeSplitDetectionResult(result);
    return result;
}

AnalysisImage MakeLongAnalysisImage(
    const SplitImageView& source,
    SplitOrientation orientation = SplitOrientation::Horizontal) {
    AnalysisImage result;
    if (!source.Valid()) return result;
    constexpr int kAnalysisWidth = 224;
    constexpr int kMaximumAnalysisHeight = 12000;
    const std::uint32_t crossSource = orientation == SplitOrientation::Horizontal
        ? source.width : source.height;
    const std::uint32_t axisSource = orientation == SplitOrientation::Horizontal
        ? source.height : source.width;
    const double widthFactor = crossSource > kAnalysisWidth
        ? static_cast<double>(kAnalysisWidth) / crossSource
        : 1.0;
    const double heightFactor = axisSource > kMaximumAnalysisHeight
        ? static_cast<double>(kMaximumAnalysisHeight) / axisSource
        : 1.0;
    // Keep source rows intact for ordinary long images. A stitched join can be
    // exactly one pixel high; scaling height together with width skips or blends it.
    result.width = std::max(1, static_cast<int>(std::lround(crossSource * widthFactor)));
    result.height = std::max(1, static_cast<int>(std::lround(axisSource * heightFactor)));
    result.scaleX = static_cast<float>(crossSource) / result.width;
    result.scaleY = static_cast<float>(axisSource) / result.height;
    result.pixels.resize(static_cast<std::size_t>(result.width) * result.height);
    for (int y = 0; y < result.height; ++y) {
        const std::uint32_t axis = std::min<std::uint32_t>(axisSource - 1u,
            static_cast<std::uint32_t>((static_cast<std::uint64_t>(y) * axisSource) /
                static_cast<std::uint32_t>(result.height)));
        for (int x = 0; x < result.width; ++x) {
            const std::uint32_t cross = std::min<std::uint32_t>(crossSource - 1u,
                static_cast<std::uint32_t>((static_cast<std::uint64_t>(x) * crossSource) /
                    static_cast<std::uint32_t>(result.width)));
            const std::uint32_t sx = orientation == SplitOrientation::Horizontal ? cross : axis;
            const std::uint32_t sy = orientation == SplitOrientation::Horizontal ? axis : cross;
            result.pixels[static_cast<std::size_t>(y) * result.width + x] = ReadPixel(source, sx, sy);
        }
    }
    return result;
}

float GrayValue(const Pixel& pixel) noexcept {
    return 0.114f * pixel.b + 0.587f * pixel.g + 0.299f * pixel.r;
}

std::vector<float> SmoothLongStrength(const std::vector<float>& values, int radius) {
    if (values.empty()) return {};
    radius = std::clamp(radius, 1, 5);
    std::vector<double> prefix(values.size() + 1u, 0.0);
    for (std::size_t i = 0; i < values.size(); ++i) prefix[i + 1u] = prefix[i] + values[i];
    std::vector<float> result(values.size(), 0.0f);
    for (int i = 0; i < static_cast<int>(values.size()); ++i) {
        const int left = std::max(0, i - radius);
        const int right = std::min(static_cast<int>(values.size()) - 1, i + radius);
        result[static_cast<std::size_t>(i)] = static_cast<float>(
            (prefix[static_cast<std::size_t>(right) + 1u] - prefix[static_cast<std::size_t>(left)]) /
            (right - left + 1));
    }
    return result;
}

template <typename PixelReader>
std::vector<float> LongBoundaryStrengthCore(
    int width, int height, PixelReader&& readPixel, bool smooth = true) {
    constexpr int kBins = 32;
    std::vector<float> strength(static_cast<std::size_t>(std::max(0, height)), 0.0f);
    if (width <= 0 || height <= 0) return strength;
    std::array<float, kBins> previous{};
    std::vector<float> previousRow(static_cast<std::size_t>(width), 0.0f);
    float previousMean = 0.0f;
    float previousStd = 0.0f;
    for (int y = 0; y < height; ++y) {
        std::array<float, kBins> signature{};
        std::array<int, kBins> counts{};
        double sum = 0.0;
        double sumSquares = 0.0;
        double pixelDifference = 0.0;
        for (int x = 0; x < width; ++x) {
            const float value = GrayValue(readPixel(x, y));
            if (y > 0) {
                pixelDifference += std::abs(value - previousRow[static_cast<std::size_t>(x)]);
            }
            previousRow[static_cast<std::size_t>(x)] = value;
            const int bucket = std::min(kBins - 1, x * kBins / std::max(1, width));
            signature[static_cast<std::size_t>(bucket)] += value;
            ++counts[static_cast<std::size_t>(bucket)];
            sum += value;
            sumSquares += value * value;
        }
        for (int bucket = 0; bucket < kBins; ++bucket) {
            if (counts[static_cast<std::size_t>(bucket)] > 0) {
                signature[static_cast<std::size_t>(bucket)] /= counts[static_cast<std::size_t>(bucket)];
            }
        }
        const float mean = static_cast<float>(sum / std::max(1, width));
        const float variance = static_cast<float>(sumSquares / std::max(1, width)) - mean * mean;
        const float stdev = std::sqrt(std::max(0.0f, variance));
        if (y > 0) {
            float signatureDifference = 0.0f;
            for (int bucket = 0; bucket < kBins; ++bucket) {
                signatureDifference += std::abs(signature[static_cast<std::size_t>(bucket)] -
                    previous[static_cast<std::size_t>(bucket)]);
            }
            // Preserve full-width photographic discontinuities. Averaging each bin
            // before comparing rows cancels opposing texture changes and caused
            // true joins to rank below horizons and subject edges.
            strength[static_cast<std::size_t>(y)] =
                static_cast<float>(pixelDifference / std::max(1, width)) +
                0.12f * (signatureDifference / kBins) +
                0.08f * std::abs(mean - previousMean) + 0.05f * std::abs(stdev - previousStd);
        }
        previous = signature;
        previousMean = mean;
        previousStd = stdev;
    }
    return smooth ? SmoothLongStrength(strength, std::max(1, height / 400)) : strength;
}

std::vector<float> LongBoundaryStrength(const AnalysisImage& image) {
    return LongBoundaryStrengthCore(image.width, image.height,
        [&image](int x, int y) { return At(image, x, y); }, false);
}

SplitBoundary ResolveLongBoundary(
    const SplitImageView& image,
    SplitOrientation orientation,
    int coarseCut) {
    const int extent = static_cast<int>(orientation == SplitOrientation::Horizontal ? image.height : image.width);
    const int cross = static_cast<int>(orientation == SplitOrientation::Horizontal ? image.width : image.height);
    const int clampedCut = extent > 1 ? std::clamp(coarseCut, 1, extent - 1) : std::max(0, coarseCut);
    if (extent <= 4 || cross <= 4) {
        return SplitBoundary{orientation, SplitBoundaryType::DirectCut, clampedCut, clampedCut};
    }

    const int searchRadius = std::clamp(cross / 12, 16, 48);
    const int startPos = std::max(0, coarseCut - searchRadius);
    const int endPos = std::min(extent - 1, coarseCut + searchRadius);
    const int count = endPos - startPos + 1;

    struct LineProfile {
        float r = 0.0f, g = 0.0f, b = 0.0f;
        float brightness = 0.0f;
        float texture = 0.0f;
        float diff = 0.0f;
    };
    const int sampleSteps = std::clamp(cross, 16, 64);
    const auto measureLine = [&](int pos) {
        LineProfile profile;
        float rSum = 0.0f, gSum = 0.0f, bSum = 0.0f;
        for (int s = 0; s < sampleSteps; ++s) {
            const int crossPos = static_cast<int>((static_cast<std::int64_t>(s) * (cross - 1)) / std::max(1, sampleSteps - 1));
            const Pixel p = (orientation == SplitOrientation::Horizontal)
                ? ReadPixel(image, static_cast<std::uint32_t>(crossPos), static_cast<std::uint32_t>(pos))
                : ReadPixel(image, static_cast<std::uint32_t>(pos), static_cast<std::uint32_t>(crossPos));
            rSum += p.r; gSum += p.g; bSum += p.b;
        }
        profile.r = rSum / sampleSteps;
        profile.g = gSum / sampleSteps;
        profile.b = bSum / sampleSteps;
        profile.brightness = (profile.r + profile.g + profile.b) / 3.0f;
        float textureSum = 0.0f;
        for (int s = 0; s < sampleSteps; ++s) {
            const int crossPos = static_cast<int>((static_cast<std::int64_t>(s) * (cross - 1)) /
                std::max(1, sampleSteps - 1));
            const Pixel p = (orientation == SplitOrientation::Horizontal)
                ? ReadPixel(image, static_cast<std::uint32_t>(crossPos), static_cast<std::uint32_t>(pos))
                : ReadPixel(image, static_cast<std::uint32_t>(pos), static_cast<std::uint32_t>(crossPos));
            const float sampleBrightness = (p.r + p.g + p.b) / 3.0f;
            textureSum += std::abs(sampleBrightness - profile.brightness);
        }
        profile.texture = textureSum / sampleSteps;
        return profile;
    };

    std::vector<LineProfile> profiles(count);
    for (int i = 0; i < count; ++i) {
        profiles[i] = measureLine(startPos + i);
    }

    float maxDiff = 0.0f;
    int peakIdx = count / 2;
    for (int i = 1; i < count; ++i) {
        const float dr = std::abs(profiles[i].r - profiles[i - 1].r);
        const float dg = std::abs(profiles[i].g - profiles[i - 1].g);
        const float db = std::abs(profiles[i].b - profiles[i - 1].b);
        profiles[i].diff = (dr + dg + db) / 3.0f;
        if (profiles[i].diff > maxDiff) {
            maxDiff = profiles[i].diff;
            peakIdx = i;
        }
    }

    // A manually placed anchor is deliberately approximate.  When its local
    // window contains a continuous bright, low-texture separator, prefer that
    // evidence over a nearby high-contrast subject edge.  If no such band is
    // present, return a DirectCut at the strongest seam so object edges and
    // highlights are never cropped out as a fake separator band.
    float bestSeparatorScore = 0.0f;
    int separatorIdx = -1;
    for (int i = 0; i < count; ++i) {
        const float bright = std::clamp((profiles[i].brightness - 218.0f) / 37.0f, 0.0f, 1.0f);
        const float flat = 1.0f - std::clamp(profiles[i].texture / 18.0f, 0.0f, 1.0f);
        const float score = bright * 0.78f + flat * 0.22f;
        if (bright >= 0.45f && flat >= 0.55f && score > bestSeparatorScore) {
            bestSeparatorScore = score;
            separatorIdx = i;
        }
    }
    if (separatorIdx < 0) {
        const int cut = std::clamp(startPos + peakIdx, 1, extent - 1);
        return SplitBoundary{orientation, SplitBoundaryType::DirectCut, cut, cut};
    }

    // Expand strictly through bright, low-texture separator rows. Expanding on
    // high row-to-row color diff pulled dark object edges/bevels into the
    // discarded band even though they were real image content.
    const auto isBandRow = [](const LineProfile& p) noexcept {
        return p.brightness >= 228.0f && p.texture <= 16.0f;
    };

    int leftIdx = separatorIdx;
    while (leftIdx > 0 && isBandRow(profiles[leftIdx - 1])) {
        --leftIdx;
    }

    int rightIdx = separatorIdx;
    while (rightIdx < count - 1 && isBandRow(profiles[rightIdx + 1])) {
        ++rightIdx;
    }

    int seamStart = startPos + leftIdx;
    if (leftIdx == 0) {
        const int minStart = std::max(1, startPos - searchRadius);
        while (seamStart > minStart && isBandRow(measureLine(seamStart - 1))) {
            --seamStart;
        }
    }
    int seamEnd = startPos + rightIdx + 1;
    if (rightIdx == count - 1) {
        const int maxEnd = std::min(extent - 1, endPos + 1 + searchRadius);
        while (seamEnd < maxEnd && isBandRow(measureLine(seamEnd))) {
            ++seamEnd;
        }
    }

    seamStart = std::clamp(seamStart, 1, extent - 1);
    seamEnd = std::clamp(seamEnd, 1, extent - 1);
    if (seamEnd <= seamStart) {
        return SplitBoundary{orientation, SplitBoundaryType::DirectCut, seamStart, seamStart};
    }
    return SplitBoundary{orientation, SplitBoundaryType::SeparatorBand, seamStart, seamEnd};
}

SplitDetectionResult BuildLong(
    const SplitImageView& source,
    const AnalysisImage& analysis,
    SplitOrientation orientation = SplitOrientation::Horizontal) {
    SplitDetectionResult result;
    result.kind = orientation == SplitOrientation::Horizontal
        ? SplitLayoutKind::LongImage : SplitLayoutKind::WideImage;
    result.sourceWidth = source.width;
    result.sourceHeight = source.height;
    result.rows = 1;
    result.cols = 1;
    (void)analysis;
    const AnalysisImage longAnalysis = MakeLongAnalysisImage(source, orientation);
    const std::vector<float> strength = LongBoundaryStrength(longAnalysis);
    const auto [mean, stdev] = MeanStd(strength);
    const float maximum = strength.empty() ? 0.0f : *std::max_element(strength.begin(), strength.end());
    // A long strip may contain many similarly sized panels. Basing these limits on
    // the total strip height made the detector increasingly suppress valid seams as
    // the image got longer (a 5:1 strip could keep only two central peaks). Panel
    // scale is tied to the strip width, not to the accumulated strip height.
    const float threshold = std::max(mean + 2.0f * stdev, maximum * 0.36f);
    const int minSegmentHeight = std::max(40, static_cast<int>(longAnalysis.width * 0.42f));
    const int minPeakDistance = std::max(32, static_cast<int>(longAnalysis.width * 0.36f));
    const int edgeMargin = std::max(6, static_cast<int>(longAnalysis.width * 0.08f));
    struct Peak { int index; float value; };
    std::vector<Peak> peaks;
    for (int y = 1; y + 1 < longAnalysis.height; ++y) {
        const float value = strength[static_cast<std::size_t>(y)];
        if (value < threshold) continue;
        if (value < strength[static_cast<std::size_t>(y - 1)] ||
            value < strength[static_cast<std::size_t>(y + 1)]) continue;
        peaks.push_back({y, value});
    }
    std::sort(peaks.begin(), peaks.end(), [](const Peak& a, const Peak& b) { return a.value > b.value; });
    std::vector<int> chosen;
    for (const Peak& peak : peaks) {
        if (peak.index < edgeMargin || peak.index > longAnalysis.height - 1 - edgeMargin) continue;
        if (peak.index <= minSegmentHeight || longAnalysis.height - peak.index <= minSegmentHeight) continue;
        bool tooClose = false;
        for (int existing : chosen) if (std::abs(existing - peak.index) < minPeakDistance) { tooClose = true; break; }
        if (tooClose) continue;
        chosen.push_back(peak.index);
    }
    std::sort(chosen.begin(), chosen.end());
    for (int y : chosen) {
        const int sourceExtent = static_cast<int>(orientation == SplitOrientation::Horizontal
            ? source.height : source.width);
        const int approximate = std::clamp(static_cast<int>(std::lround(y * longAnalysis.scaleY)),
            1, sourceExtent - 1);
        result.boundaries.push_back(ResolveLongBoundary(source, orientation, approximate));
    }
    if (orientation == SplitOrientation::Horizontal) {
        result.rows = static_cast<int>(result.boundaries.size()) + 1;
    } else {
        result.cols = static_cast<int>(result.boundaries.size()) + 1;
    }
    const float aspectEvidence = std::clamp(static_cast<float>(longAnalysis.height) /
        std::max(1.0f, static_cast<float>(longAnalysis.width)) / 3.0f, 0.0f, 1.0f);
    result.confidence = std::clamp(0.35f + aspectEvidence * 0.35f +
        std::min(0.30f, static_cast<float>(chosen.size()) * 0.08f), 0.0f, 1.0f);
    NormalizeSplitDetectionResult(result, result.kind);
    return result;
}

struct OuterMargins {
    int left = 0;
    int right = 0;
    int top = 0;
    int bottom = 0;
};

OuterMargins DetectOuterMargins(const SplitImageView& source) {
    OuterMargins margins{};
    if (!source.Valid() || source.width < 8u || source.height < 8u) return margins;

    const Pixel p00 = ReadPixel(source, 0u, 0u);
    const Pixel p10 = ReadPixel(source, source.width - 1u, 0u);
    const Pixel p01 = ReadPixel(source, 0u, source.height - 1u);
    const Pixel p11 = ReadPixel(source, source.width - 1u, source.height - 1u);

    const auto sameColor = [](const Pixel& a, const Pixel& b) {
        return ColorDistance(a, b) <= 24.0f;
    };
    const auto neutralClass = [](const Pixel& p) noexcept {
        if (p.r >= 228.0f && p.g >= 228.0f && p.b >= 228.0f) return 1;
        if (p.r <= 27.0f && p.g <= 27.0f && p.b <= 27.0f) return -1;
        return 0;
    };

    // Outer-margin removal is intentionally conservative.  The previous code
    // treated every pixel close to *any* image corner as background.  A flat or
    // low-texture photo panel could therefore be mistaken for a 45% border and
    // most of the real content was discarded during Split export.  A side now
    // gets a color reference only when both corners on that same side agree.
    struct SideReference {
        Pixel color{};
        bool valid = false;
        int neutral = 0;
    };
    const auto makeReference = [&](const Pixel& a, const Pixel& b) {
        SideReference ref;
        const int na = neutralClass(a);
        const int nb = neutralClass(b);
        if (sameColor(a, b) || (na != 0 && na == nb)) {
            ref.color = Pixel{(a.b + b.b) * 0.5f, (a.g + b.g) * 0.5f, (a.r + b.r) * 0.5f};
            ref.valid = true;
            ref.neutral = na == nb ? na : 0;
        }
        return ref;
    };

    const SideReference leftRef = makeReference(p00, p01);
    const SideReference rightRef = makeReference(p10, p11);
    const SideReference topRef = makeReference(p00, p10);
    const SideReference bottomRef = makeReference(p01, p11);

    const auto matchesReference = [&](const Pixel& p, const SideReference& ref) {
        if (!ref.valid) return false;
        if (ref.neutral > 0 && p.r >= 220.0f && p.g >= 220.0f && p.b >= 220.0f) return true;
        if (ref.neutral < 0 && p.r <= 35.0f && p.g <= 35.0f && p.b <= 35.0f) return true;
        return ColorDistance(p, ref.color) <= 26.0f;
    };

    // Do not crop an unbounded uniform area merely because it resembles the
    // edge color.  A margin is accepted only after a real transition to content
    // is observed before this conservative probe limit.  If the whole probe is
    // still "background", return zero rather than guessing and deleting content.
    const int maxMarginX = std::clamp(static_cast<int>(source.width / 5u), 8, 256);
    const int maxMarginY = std::clamp(static_cast<int>(source.height / 5u), 8, 256);
    const int samplesY = std::clamp(static_cast<int>(source.height), 24, 128);
    const int samplesX = std::clamp(static_cast<int>(source.width), 24, 128);

    const auto verticalLineBlank = [&](int x, const SideReference& ref) {
        if (!ref.valid) return false;
        int matches = 0;
        for (int s = 0; s < samplesY; ++s) {
            const std::uint32_t y = static_cast<std::uint32_t>(
                (static_cast<std::uint64_t>(s) * (source.height - 1u)) /
                std::max(1, samplesY - 1));
            if (matchesReference(ReadPixel(source, static_cast<std::uint32_t>(x), y), ref)) ++matches;
        }
        return matches >= static_cast<int>(samplesY * 0.92f);
    };
    const auto horizontalLineBlank = [&](int y, const SideReference& ref) {
        if (!ref.valid) return false;
        int matches = 0;
        for (int s = 0; s < samplesX; ++s) {
            const std::uint32_t x = static_cast<std::uint32_t>(
                (static_cast<std::uint64_t>(s) * (source.width - 1u)) /
                std::max(1, samplesX - 1));
            if (matchesReference(ReadPixel(source, x, static_cast<std::uint32_t>(y)), ref)) ++matches;
        }
        return matches >= static_cast<int>(samplesX * 0.92f);
    };

    const auto scanStart = [](int limit, const auto& isBlank) {
        if (limit <= 0 || !isBlank(0)) return 0;
        int margin = 0;
        for (int p = 0; p < limit; ++p) {
            if (!isBlank(p)) return margin;
            margin = p + 1;
        }
        return 0; // no content transition observed: too ambiguous to crop
    };
    const auto scanEnd = [](int extent, int limit, const auto& isBlank) {
        if (extent <= 0 || limit <= 0 || !isBlank(extent - 1)) return 0;
        int margin = 0;
        for (int offset = 0; offset < limit; ++offset) {
            const int p = extent - 1 - offset;
            if (!isBlank(p)) return margin;
            margin = offset + 1;
        }
        return 0; // no content transition observed: too ambiguous to crop
    };

    margins.left = scanStart(maxMarginX, [&](int x) { return verticalLineBlank(x, leftRef); });
    margins.right = scanEnd(static_cast<int>(source.width), maxMarginX,
        [&](int x) { return verticalLineBlank(x, rightRef); });
    margins.top = scanStart(maxMarginY, [&](int y) { return horizontalLineBlank(y, topRef); });
    margins.bottom = scanEnd(static_cast<int>(source.height), maxMarginY,
        [&](int y) { return horizontalLineBlank(y, bottomRef); });
    return margins;
}

}  // namespace

SplitDetectionResult DetectForcedGridSplit(const SplitImageView& image, int rows, int cols) {
    SplitDetectionResult empty;
    empty.sourceWidth = image.width;
    empty.sourceHeight = image.height;
    empty.rows = 1;
    empty.cols = 1;
    empty.kind = ResolveSplitLayoutKind(1, 1, image.width, image.height);
    if (!image.Valid() || rows < 1 || cols < 1) return empty;
    return BuildForcedGrid(image, MakeAnalysisImage(image), rows, cols);
}

SplitDetectionResult DetectLongImageSplit(const SplitImageView& image) {
    SplitDetectionResult empty;
    empty.kind = SplitLayoutKind::LongImage;
    empty.rows = 1;
    empty.cols = 1;
    empty.sourceWidth = image.width;
    empty.sourceHeight = image.height;
    if (!image.Valid()) return empty;
    return BuildLong(image, MakeAnalysisImage(image));
}

SplitDetectionResult DetectWideImageSplit(const SplitImageView& image) {
    SplitDetectionResult empty;
    empty.kind = SplitLayoutKind::WideImage;
    empty.rows = 1;
    empty.cols = 1;
    empty.sourceWidth = image.width;
    empty.sourceHeight = image.height;
    if (!image.Valid()) return empty;
    return BuildLong(image, MakeAnalysisImage(image), SplitOrientation::Vertical);
}

std::vector<SplitBoundary> ResolveLongExportBoundaries(
    const SplitImageView& image,
    const std::vector<SplitBoundary>& boundaries) {
    std::vector<SplitBoundary> resolved = boundaries;
    if (!image.Valid()) return resolved;
    for (auto& boundary : resolved) {
        if (boundary.start <= 0 || boundary.end >= static_cast<int>(
                boundary.orientation == SplitOrientation::Horizontal ? image.height : image.width)) {
            continue;
        }
        boundary = ResolveLongBoundary(image, boundary.orientation, boundary.Center());
    }

    const OuterMargins margins = DetectOuterMargins(image);
    bool hasLeft = false, hasRight = false, hasTop = false, hasBottom = false;
    for (const auto& b : resolved) {
        if (b.orientation == SplitOrientation::Vertical && b.start <= 0) hasLeft = true;
        if (b.orientation == SplitOrientation::Vertical && b.end >= static_cast<int>(image.width)) hasRight = true;
        if (b.orientation == SplitOrientation::Horizontal && b.start <= 0) hasTop = true;
        if (b.orientation == SplitOrientation::Horizontal && b.end >= static_cast<int>(image.height)) hasBottom = true;
    }
    if (!hasLeft && margins.left > 1) {
        resolved.push_back({SplitOrientation::Vertical, SplitBoundaryType::SeparatorBand, 0, margins.left});
    }
    if (!hasRight && margins.right > 1) {
        resolved.push_back({SplitOrientation::Vertical, SplitBoundaryType::SeparatorBand,
            static_cast<int>(image.width) - margins.right, static_cast<int>(image.width)});
    }
    if (!hasTop && margins.top > 1) {
        resolved.push_back({SplitOrientation::Horizontal, SplitBoundaryType::SeparatorBand, 0, margins.top});
    }
    if (!hasBottom && margins.bottom > 1) {
        resolved.push_back({SplitOrientation::Horizontal, SplitBoundaryType::SeparatorBand,
            static_cast<int>(image.height) - margins.bottom, static_cast<int>(image.height)});
    }
    return resolved;
}

SplitDetectionResult DetectSplitLayout(const SplitImageView& image) {
    SplitDetectionResult empty;
    empty.sourceWidth = image.width;
    empty.sourceHeight = image.height;
    empty.rows = 1;
    empty.cols = 1;
    empty.kind = ResolveSplitLayoutKind(1, 1, image.width, image.height);
    if (!image.Valid()) return empty;
    const AnalysisImage analysis = MakeAnalysisImage(image);

    if (static_cast<std::uint64_t>(image.width) >=
        static_cast<std::uint64_t>(image.height) * 2ull) {
        return BuildLong(image, analysis, SplitOrientation::Vertical);
    } else if (static_cast<std::uint64_t>(image.height) >=
        static_cast<std::uint64_t>(image.width) * 2ull) {
        return BuildLong(image, analysis);
    } else {
        const int gridDivisions = DetectReferenceGrid(analysis);
        if (gridDivisions >= 2) return BuildForcedGrid(image, analysis, gridDivisions, gridDivisions);
        else return BuildLong(image, analysis);
    }
}

SplitBoundary RefineSplitBoundary(
    const SplitImageView& image,
    SplitOrientation orientation,
    int anchorCoordinate) {
    if (!image.Valid()) {
        return SplitBoundary{orientation, SplitBoundaryType::DirectCut, anchorCoordinate, anchorCoordinate};
    }
    const int extent = static_cast<int>(orientation == SplitOrientation::Horizontal ? image.height : image.width);
    const int anchor = std::clamp(anchorCoordinate, 1, std::max(1, extent - 1));
    return RefineOnAnalysis(MakeAnalysisImage(image), image, orientation, anchor);
}

}  // namespace fasticc
