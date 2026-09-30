#include "source_proxy_v13.h"
#include "numpy_compat.h"

#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace restore::v13proxy {
namespace {

struct PillowCoeff8 {
    int first = 0;
    std::vector<std::int32_t> weights;
};

// Pillow Resample.c: PRECISION_BITS = 32 - 8 - 2 for the 8-bpc path.
constexpr int kPrecisionBits = 22;
constexpr std::int64_t kRoundHalf = std::int64_t{1} << (kPrecisionBits - 1);

inline double sinc(double x) {
    if (std::abs(x) < 1.0e-12) return 1.0;
    constexpr double pi = 3.141592653589793238462643383279502884;
    const double px = pi * x;
    return std::sin(px) / px;
}

inline double lanczos3(double x) {
    return std::abs(x) < 3.0 ? sinc(x) * sinc(x / 3.0) : 0.0;
}

std::vector<PillowCoeff8> coefficients(int inSize, int outSize) {
    std::vector<PillowCoeff8> table(static_cast<std::size_t>(outSize));
    const double scale = static_cast<double>(inSize) / static_cast<double>(outSize);
    const double filterScale = std::max(1.0, scale);
    const double support = 3.0 * filterScale;
    const double invFilterScale = 1.0 / filterScale;
    constexpr double fixedScale = static_cast<double>(1u << kPrecisionBits);

    for (int d = 0; d < outSize; ++d) {
        const double center = (static_cast<double>(d) + 0.5) * scale;
        int first = static_cast<int>(center - support + 0.5);
        int last = static_cast<int>(center + support + 0.5);
        first = std::max(0, first);
        last = std::min(inSize, last);

        std::vector<double> normalized(static_cast<std::size_t>(std::max(0, last - first)));
        double sum = 0.0;
        for (int i = first; i < last; ++i) {
            const double w = lanczos3((static_cast<double>(i) - center + 0.5) * invFilterScale);
            normalized[static_cast<std::size_t>(i - first)] = w;
            sum += w;
        }

        auto& c = table[static_cast<std::size_t>(d)];
        c.first = first;
        c.weights.resize(normalized.size());
        const double invSum = std::abs(sum) > 1.0e-20 ? 1.0 / sum : 0.0;
        for (std::size_t i = 0; i < normalized.size(); ++i) {
            const double q = normalized[i] * invSum * fixedScale;
            // Pillow normalize_coeffs_8bpc rounds half away from zero by adding
            // +/-0.5 before the integer cast.
            c.weights[i] = static_cast<std::int32_t>(q < 0.0 ? q - 0.5 : q + 0.5);
        }
    }
    return table;
}

inline std::uint8_t clip8(std::int64_t fixed) {
    if (fixed <= 0) return 0;
    const std::int64_t value = fixed >> kPrecisionBits;
    return static_cast<std::uint8_t>(std::min<std::int64_t>(255, value));
}

cv::Mat pillowLanczos3Rgb8(const cv::Mat& src, const cv::Size& dstSize) {
    CV_Assert(src.type() == CV_8UC3);
    if (src.size() == dstSize) return src.clone();

    const auto xcoef = coefficients(src.cols, dstSize.width);
    cv::Mat horizontal(src.rows, dstSize.width, CV_8UC3);
    cv::parallel_for_(cv::Range(0, src.rows), [&](const cv::Range& rows) {
        for (int y = rows.start; y < rows.end; ++y) {
            const cv::Vec3b* in = src.ptr<cv::Vec3b>(y);
            cv::Vec3b* out = horizontal.ptr<cv::Vec3b>(y);
            for (int x = 0; x < dstSize.width; ++x) {
                const auto& c = xcoef[static_cast<std::size_t>(x)];
                std::int64_t s0 = kRoundHalf, s1 = kRoundHalf, s2 = kRoundHalf;
                for (std::size_t k = 0; k < c.weights.size(); ++k) {
                    const cv::Vec3b& px = in[c.first + static_cast<int>(k)];
                    const std::int32_t w = c.weights[k];
                    s0 += static_cast<std::int64_t>(px[0]) * w;
                    s1 += static_cast<std::int64_t>(px[1]) * w;
                    s2 += static_cast<std::int64_t>(px[2]) * w;
                }
                out[x] = cv::Vec3b(clip8(s0), clip8(s1), clip8(s2));
            }
        }
    });

    const auto ycoef = coefficients(src.rows, dstSize.height);
    cv::Mat out(dstSize, CV_8UC3);
    cv::parallel_for_(cv::Range(0, dstSize.height), [&](const cv::Range& rows) {
        for (int y = rows.start; y < rows.end; ++y) {
            const auto& c = ycoef[static_cast<std::size_t>(y)];
            cv::Vec3b* row = out.ptr<cv::Vec3b>(y);
            for (int x = 0; x < dstSize.width; ++x) {
                std::int64_t s0 = kRoundHalf, s1 = kRoundHalf, s2 = kRoundHalf;
                for (std::size_t k = 0; k < c.weights.size(); ++k) {
                    const cv::Vec3b& px = horizontal.ptr<cv::Vec3b>(c.first + static_cast<int>(k))[x];
                    const std::int32_t w = c.weights[k];
                    s0 += static_cast<std::int64_t>(px[0]) * w;
                    s1 += static_cast<std::int64_t>(px[1]) * w;
                    s2 += static_cast<std::int64_t>(px[2]) * w;
                }
                row[x] = cv::Vec3b(clip8(s0), clip8(s1), clip8(s2));
            }
        }
    });
    return out;
}

cv::Mat quantizeRgb8Grid(const cv::Mat& sourceRgb) {
    CV_Assert(sourceRgb.type() == CV_32FC3);
    cv::Mat rgb8(sourceRgb.size(), CV_8UC3);
    cv::parallel_for_(cv::Range(0, sourceRgb.rows), [&](const cv::Range& rows) {
        for (int y = rows.start; y < rows.end; ++y) {
            const cv::Vec3f* in = sourceRgb.ptr<cv::Vec3f>(y);
            cv::Vec3b* out = rgb8.ptr<cv::Vec3b>(y);
            for (int x = 0; x < sourceRgb.cols; ++x) {
                for (int c = 0; c < 3; ++c) {
                    const float v = std::max(0.0f, std::min(1.0f, in[x][c]));
                    const int q = static_cast<int>(std::nearbyint(v * 255.0f));
                    out[x][c] = static_cast<std::uint8_t>(std::clamp(q, 0, 255));
                }
            }
        }
    });
    return rgb8;
}

} // namespace

cv::Mat makeSourceProxyV13(const cv::Mat& sourceRgb, bool sourceIsU8Grid, int maxDim) {
    CV_Assert(sourceRgb.type() == CV_32FC3);
    const int m = std::max(sourceRgb.rows, sourceRgb.cols);
    if (m <= maxDim) return sourceRgb.clone();

    const double scale = static_cast<double>(maxDim) / static_cast<double>(m);
    const cv::Size dstSize(
        std::max(1, static_cast<int>(npcompat::roundEven(sourceRgb.cols * scale))),
        std::max(1, static_cast<int>(npcompat::roundEven(sourceRgb.rows * scale))));

    if (sourceIsU8Grid) {
        const cv::Mat proxy8 = pillowLanczos3Rgb8(quantizeRgb8Grid(sourceRgb), dstSize);
        cv::Mat proxy;
        proxy8.convertTo(proxy, CV_32F, 1.0 / 255.0);
        return proxy;
    }

    cv::Mat proxy;
    cv::resize(sourceRgb, proxy, dstSize, 0.0, 0.0, cv::INTER_LANCZOS4);
    cv::min(proxy, 1.0, proxy);
    cv::max(proxy, 0.0, proxy);
    return proxy;
}

} // namespace restore::v13proxy
