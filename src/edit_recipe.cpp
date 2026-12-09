#include "edit_recipe.h"
#include "thread_pool.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <limits>

namespace fasticc {
namespace {

bool Cancelled(const std::function<bool()>& shouldCancel) {
    return shouldCancel && shouldCancel();
}

int RestoreStatusRank(RestoreSdkRunStatus status) noexcept {
    switch (status) {
        case RestoreSdkRunStatus::Cancelled: return 4;
        case RestoreSdkRunStatus::Failed: return 3;
        case RestoreSdkRunStatus::Unavailable: return 2;
        case RestoreSdkRunStatus::Success: return 1;
    }
    return 3;
}

void MergeRestoreExecution(
    AutoOptimizeComponentsResult& destination,
    const AutoOptimizeComponentsResult& source) {
    if (!source.requested) return;
    if (!destination.requested) {
        destination = source;
        return;
    }
    const int destinationRank = RestoreStatusRank(destination.status);
    const int sourceRank = RestoreStatusRank(source.status);
    destination.degraded = destination.degraded || source.degraded;
    if (sourceRank >= destinationRank) {
        destination.status = source.status;
        destination.diagnostics = source.diagnostics;
        destination.luminance = source.luminance;
        destination.color = source.color;
    }
}

void MarkRestoreExecutionCancelled(AutoOptimizeComponentsResult& result) {
    if (!result.requested) return;
    result.status = RestoreSdkRunStatus::Cancelled;
    result.luminance.reset();
    result.color.reset();
    result.degraded = false;
    result.diagnostics.error = "Restore execution was cancelled";
}

bool CheckedPixelBufferSize(
    std::uint32_t width,
    std::uint32_t height,
    std::size_t& bytes) noexcept {
    bytes = 0u;
    if (width == 0u || height == 0u) return false;
    const std::size_t widthSize = static_cast<std::size_t>(width);
    const std::size_t heightSize = static_cast<std::size_t>(height);
    if (heightSize > std::numeric_limits<std::size_t>::max() / widthSize) return false;
    const std::size_t pixels = widthSize * heightSize;
    if (pixels > std::numeric_limits<std::size_t>::max() / 4u) return false;
    bytes = pixels * 4u;
    return true;
}

void CopyMetadata(const DecodedImage& source, DecodedImage& target) {
    target.usedEmbeddedIcc = source.usedEmbeddedIcc;
    target.ignoredBrokenIcc = source.ignoredBrokenIcc;
    target.sourceCmyk = source.sourceCmyk;
    target.fromRawPreview = source.fromRawPreview;
    target.fromPsdPreview = source.fromPsdPreview;
    target.sequenceProxy = source.sequenceProxy;
    target.displayProxy = source.displayProxy;
    target.progressiveDraft = source.progressiveDraft;
    target.firstFrameOnly = source.firstFrameOnly;
    target.animationSource = source.animationSource;
    target.maximumDecodedEdge = source.maximumDecodedEdge;
    target.outputWidth = source.outputWidth;
    target.outputHeight = source.outputHeight;
    target.editPreview = source.editPreview;
    target.recipeRevision = source.recipeRevision;
}

std::shared_ptr<DecodedImage> CloneSingleAuthoritativePlane(const DecodedImage& source) {
    auto output = std::make_shared<DecodedImage>();
    output->width = source.width;
    output->height = source.height;
    output->sourceWidth = source.sourceWidth;
    output->sourceHeight = source.sourceHeight;
    CopyMetadata(source, *output);
    const auto& pixels = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
    output->srgbPixels = pixels;
    output->displayPixels.clear();
    return output;
}

std::shared_ptr<DecodedImage> CropImage(
    const DecodedImage& source,
    const EditOperation& operation,
    const std::function<bool()>& shouldCancel) {
    const auto& pixels = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
    std::size_t sourceBytes = 0u;
    if (!CheckedPixelBufferSize(source.width, source.height, sourceBytes) ||
        pixels.size() < sourceBytes) return nullptr;
    const float l = std::clamp(std::min(operation.left, operation.right), 0.0f, 1.0f);
    const float r = std::clamp(std::max(operation.left, operation.right), 0.0f, 1.0f);
    const float t = std::clamp(std::min(operation.top, operation.bottom), 0.0f, 1.0f);
    const float b = std::clamp(std::max(operation.top, operation.bottom), 0.0f, 1.0f);
    const std::uint32_t left = std::min(source.width,
        static_cast<std::uint32_t>(std::floor(l * source.width)));
    const std::uint32_t top = std::min(source.height,
        static_cast<std::uint32_t>(std::floor(t * source.height)));
    const std::uint32_t right = std::min(source.width,
        static_cast<std::uint32_t>(std::ceil(r * source.width)));
    const std::uint32_t bottom = std::min(source.height,
        static_cast<std::uint32_t>(std::ceil(b * source.height)));
    if (right <= left || bottom <= top || right - left < 2u || bottom - top < 2u) return nullptr;

    auto output = std::make_shared<DecodedImage>();
    output->width = right - left;
    output->height = bottom - top;
    CopyMetadata(source, *output);
    output->sourceWidth = source.sourceWidth ? source.sourceWidth : source.width;
    output->sourceHeight = source.sourceHeight ? source.sourceHeight : source.height;
    std::size_t outputBytes = 0u;
    if (!CheckedPixelBufferSize(output->width, output->height, outputBytes)) return nullptr;
    output->srgbPixels.resize(outputBytes);

    float angle = std::fmod(operation.cropRotationDegrees, 360.0f);
    if (angle > 180.0f) angle -= 360.0f;
    if (angle < -180.0f) angle += 360.0f;
    const std::size_t rowsPerSlice = std::max<std::size_t>(
        16u, (65536u + std::max<std::uint32_t>(output->width, 1u) - 1u) /
             std::max<std::uint32_t>(output->width, 1u));
    if (std::fabs(angle) <= 0.001f) {
        const std::size_t rowBytes = static_cast<std::size_t>(output->width) * 4u;
        std::atomic_bool cancelled{false};
        const auto copyRows = [&](std::size_t firstRow, std::size_t lastRow) {
            for (std::size_t y = firstRow; y < lastRow; ++y) {
                if ((y & 63u) == 0u && Cancelled(shouldCancel)) {
                    cancelled.store(true, std::memory_order_relaxed);
                    return;
                }
                const BYTE* src = pixels.data() +
                    (static_cast<std::size_t>(top + y) * source.width + left) * 4u;
                BYTE* dst = output->srgbPixels.data() + y * rowBytes;
                std::memcpy(dst, src, rowBytes);
            }
        };
        if (!fasticc::ParallelFor(0u, output->height, rowsPerSlice, copyRows, shouldCancel,
                TaskPriority::Interactive) || cancelled.load(std::memory_order_relaxed)) {
            return nullptr;
        }
        output->displayPixels.clear();
        return output;
    }

    constexpr float kPi = 3.14159265358979323846f;
    const float radians = angle * kPi / 180.0f;
    const float cosine = std::cos(radians);
    const float sine = std::sin(radians);
    const float centerX = (static_cast<float>(left) + static_cast<float>(right)) * 0.5f;
    const float centerY = (static_cast<float>(top) + static_cast<float>(bottom)) * 0.5f;
    const float halfWidth = static_cast<float>(output->width) * 0.5f;
    const float halfHeight = static_cast<float>(output->height) * 0.5f;
    const auto catmullWeights = [](float t, std::array<float, 4>& w) noexcept {
        const float t2 = t * t;
        const float t3 = t2 * t;
        w[0] = -0.5f * t + t2 - 0.5f * t3;
        w[1] = 1.0f - 2.5f * t2 + 1.5f * t3;
        w[2] = 0.5f * t + 2.0f * t2 - 1.5f * t3;
        w[3] = -0.5f * t2 + 0.5f * t3;
    };

    std::atomic_bool cancelled{false};
    const int maxX = static_cast<int>(source.width) - 1;
    const int maxY = static_cast<int>(source.height) - 1;
    const auto sampleRows = [&](std::size_t firstRow, std::size_t lastRow) {
        std::array<float, 4> wx{};
        std::array<float, 4> wy{};
        for (std::size_t row = firstRow; row < lastRow; ++row) {
            if ((row & 31u) == 0u && Cancelled(shouldCancel)) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            const std::uint32_t y = static_cast<std::uint32_t>(row);
            const float localY = static_cast<float>(y) + 0.5f - halfHeight;
            for (std::uint32_t x = 0u; x < output->width; ++x) {
                const float localX = static_cast<float>(x) + 0.5f - halfWidth;
                const float sx = std::clamp(
                    centerX + localX * cosine - localY * sine - 0.5f,
                    0.0f, static_cast<float>(maxX));
                const float sy = std::clamp(
                    centerY + localX * sine + localY * cosine - 0.5f,
                    0.0f, static_cast<float>(maxY));
                const int ix = static_cast<int>(std::floor(sx));
                const int iy = static_cast<int>(std::floor(sy));
                catmullWeights(sx - static_cast<float>(ix), wx);
                catmullWeights(sy - static_cast<float>(iy), wy);

                float accum[4]{};
                for (int dy = -1; dy <= 2; ++dy) {
                    const int syIdx = std::clamp(iy + dy, 0, maxY);
                    const BYTE* srcRow = pixels.data() + static_cast<std::size_t>(syIdx) * source.width * 4u;
                    const float wyVal = wy[static_cast<std::size_t>(dy + 1)];
                    float rowChannels[4]{};
                    for (int dx = -1; dx <= 2; ++dx) {
                        const int sxIdx = std::clamp(ix + dx, 0, maxX);
                        const BYTE* ptr = srcRow + static_cast<std::size_t>(sxIdx) * 4u;
                        const float wxVal = wx[static_cast<std::size_t>(dx + 1)];
                        rowChannels[0] += static_cast<float>(ptr[0]) * wxVal;
                        rowChannels[1] += static_cast<float>(ptr[1]) * wxVal;
                        rowChannels[2] += static_cast<float>(ptr[2]) * wxVal;
                        rowChannels[3] += static_cast<float>(ptr[3]) * wxVal;
                    }
                    for (int c = 0; c < 4; ++c) accum[c] += rowChannels[c] * wyVal;
                }
                const std::size_t dst = (static_cast<std::size_t>(y) * output->width + x) * 4u;
                const BYTE alpha = static_cast<BYTE>(std::clamp(std::lround(accum[3]), 0l, 255l));
                output->srgbPixels[dst + 3u] = alpha;
                for (int c = 0; c < 3; ++c) {
                    output->srgbPixels[dst + static_cast<std::size_t>(c)] =
                        static_cast<BYTE>(std::clamp(std::lround(accum[c]), 0l, static_cast<long>(alpha)));
                }
            }
        }
    };
    if (!fasticc::ParallelFor(0u, output->height, rowsPerSlice, sampleRows, shouldCancel,
            TaskPriority::Interactive) || cancelled.load(std::memory_order_relaxed)) {
        return nullptr;
    }
    output->displayPixels.clear();
    return output;
}

std::shared_ptr<DecodedImage> RotateImage(
    const DecodedImage& source,
    int quarterTurns,
    const std::function<bool()>& shouldCancel) {
    const auto& pixels = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
    std::size_t sourceBytes = 0u;
    if (!CheckedPixelBufferSize(source.width, source.height, sourceBytes) ||
        pixels.size() < sourceBytes) return nullptr;
    int turns = quarterTurns % 4;
    if (turns < 0) turns += 4;
    if (turns == 0) return std::make_shared<DecodedImage>(source);
    if (turns == 2) {
        auto output = std::make_shared<DecodedImage>();
        output->width = source.width;
        output->height = source.height;
        CopyMetadata(source, *output);
        output->sourceWidth = source.sourceWidth ? source.sourceWidth : source.width;
        output->sourceHeight = source.sourceHeight ? source.sourceHeight : source.height;
        output->srgbPixels.resize(sourceBytes);
        std::atomic_bool cancelled{false};
        const std::size_t rowsPerSlice = std::max<std::size_t>(
            16u, (65536u + source.width - 1u) / source.width);
        const auto rotate180Rows = [&](std::size_t firstRow, std::size_t lastRow) {
            for (std::size_t y = firstRow; y < lastRow; ++y) {
                if ((y & 63u) == 0u && Cancelled(shouldCancel)) {
                    cancelled.store(true, std::memory_order_relaxed);
                    return;
                }
                const BYTE* srcRow = pixels.data() +
                    (static_cast<std::size_t>(source.height - 1u) - y) * source.width * 4u;
                BYTE* dstRow = output->srgbPixels.data() + y * source.width * 4u;
                for (std::uint32_t x = 0u; x < source.width; ++x) {
                    const std::size_t srcOff = static_cast<std::size_t>(source.width - 1u - x) * 4u;
                    const std::size_t dstOff = static_cast<std::size_t>(x) * 4u;
                    std::memcpy(dstRow + dstOff, srcRow + srcOff, 4u);
                }
            }
        };
        if (!fasticc::ParallelFor(0u, source.height, rowsPerSlice, rotate180Rows, shouldCancel,
                TaskPriority::Interactive) || cancelled.load(std::memory_order_relaxed)) {
            return nullptr;
        }
        output->displayPixels.clear();
        return output;
    }

    const bool clockwise = turns == 1;
    auto output = std::make_shared<DecodedImage>();
    output->width = source.height;
    output->height = source.width;
    CopyMetadata(source, *output);
    output->sourceWidth = source.sourceWidth ? source.sourceWidth : source.width;
    output->sourceHeight = source.sourceHeight ? source.sourceHeight : source.height;
    output->srgbPixels.resize(sourceBytes);

    constexpr std::uint32_t kTileEdge = 32u;
    const std::uint32_t tileRows = (output->height + kTileEdge - 1u) / kTileEdge;
    std::atomic_bool cancelled{false};
    const auto rotateTiles = [&](std::size_t firstTileY, std::size_t lastTileY) {
        for (std::size_t tileY = firstTileY; tileY < lastTileY; ++tileY) {
            if (Cancelled(shouldCancel)) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            const std::uint32_t y0 = static_cast<std::uint32_t>(tileY) * kTileEdge;
            const std::uint32_t y1 = std::min(output->height, y0 + kTileEdge);
            for (std::uint32_t x0 = 0u; x0 < output->width; x0 += kTileEdge) {
                const std::uint32_t x1 = std::min(output->width, x0 + kTileEdge);
                for (std::uint32_t y = y0; y < y1; ++y) {
                    BYTE* dstRow = output->srgbPixels.data() +
                        static_cast<std::size_t>(y) * output->width * 4u;
                    for (std::uint32_t x = x0; x < x1; ++x) {
                        const std::uint32_t sourceX = clockwise ? y : (source.width - 1u - y);
                        const std::uint32_t sourceY = clockwise ? (source.height - 1u - x) : x;
                        const std::size_t src =
                            (static_cast<std::size_t>(sourceY) * source.width + sourceX) * 4u;
                        std::memcpy(dstRow + static_cast<std::size_t>(x) * 4u, pixels.data() + src, 4u);
                    }
                }
            }
        }
    };
    if (!fasticc::ParallelFor(0u, tileRows, 1u, rotateTiles, shouldCancel,
            TaskPriority::Interactive) || cancelled.load(std::memory_order_relaxed)) {
        return nullptr;
    }
    output->displayPixels.clear();
    return output;
}

std::shared_ptr<DecodedImage> FlipImage(
    const DecodedImage& source,
    bool horizontal,
    const std::function<bool()>& shouldCancel) {
    const auto& pixels = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
    std::size_t expected = 0u;
    if (!CheckedPixelBufferSize(source.width, source.height, expected) ||
        pixels.size() < expected) return nullptr;

    auto output = std::make_shared<DecodedImage>();
    output->width = source.width;
    output->height = source.height;
    CopyMetadata(source, *output);
    output->sourceWidth = source.sourceWidth ? source.sourceWidth : source.width;
    output->sourceHeight = source.sourceHeight ? source.sourceHeight : source.height;
    output->srgbPixels.resize(expected);

    std::atomic_bool cancelled{false};
    const std::size_t rowBytes = static_cast<std::size_t>(source.width) * 4u;
    const std::size_t rowsPerSlice = std::max<std::size_t>(
        16u, (65536u + source.width - 1u) / source.width);
    const auto flipRows = [&](std::size_t firstRow, std::size_t lastRow) {
        for (std::size_t y = firstRow; y < lastRow; ++y) {
            if ((y & 63u) == 0u && Cancelled(shouldCancel)) {
                cancelled.store(true, std::memory_order_relaxed);
                return;
            }
            const std::uint32_t sourceY = horizontal
                ? static_cast<std::uint32_t>(y)
                : source.height - 1u - static_cast<std::uint32_t>(y);
            const BYTE* srcRow = pixels.data() + static_cast<std::size_t>(sourceY) * rowBytes;
            BYTE* dstRow = output->srgbPixels.data() + y * rowBytes;
            if (!horizontal) {
                std::memcpy(dstRow, srcRow, rowBytes);
            } else {
                for (std::uint32_t x = 0u; x < output->width; ++x) {
                    const std::size_t srcOff = static_cast<std::size_t>(source.width - 1u - x) * 4u;
                    const std::size_t dstOff = static_cast<std::size_t>(x) * 4u;
                    std::memcpy(dstRow + dstOff, srcRow + srcOff, 4u);
                }
            }
        }
    };
    if (!fasticc::ParallelFor(0u, output->height, rowsPerSlice, flipRows, shouldCancel,
            TaskPriority::Interactive) || cancelled.load(std::memory_order_relaxed)) {
        return nullptr;
    }
    output->displayPixels.clear();
    return output;
}



struct RedactMaskData {
    std::vector<BYTE> mask;
    std::uint32_t left = 0u;
    std::uint32_t top = 0u;
    std::uint32_t right = 0u;   // exclusive
    std::uint32_t bottom = 0u;  // exclusive
    bool any = false;
};

RedactMaskData BuildRedactMask(const DecodedImage& source, const EditOperation& operation) {
    RedactMaskData result;
    if (source.width == 0u || source.height == 0u || operation.redactPoints.empty()) return result;
    const std::size_t pixelCount = static_cast<std::size_t>(source.width) * source.height;
    if (source.width != 0u && pixelCount / source.width != source.height) return result;
    result.mask.assign(pixelCount, 0u);
    result.left = source.width;
    result.top = source.height;
    result.right = 0u;
    result.bottom = 0u;

    const auto mark = [&](int x, int y) {
        if (x < 0 || y < 0 || x >= static_cast<int>(source.width) || y >= static_cast<int>(source.height)) return;
        const std::size_t index = static_cast<std::size_t>(y) * source.width + static_cast<std::size_t>(x);
        if (result.mask[index] == 0u) result.mask[index] = 255u;
        result.any = true;
        result.left = std::min(result.left, static_cast<std::uint32_t>(x));
        result.top = std::min(result.top, static_cast<std::uint32_t>(y));
        result.right = std::max(result.right, static_cast<std::uint32_t>(x + 1));
        result.bottom = std::max(result.bottom, static_cast<std::uint32_t>(y + 1));
    };
    const auto toX = [&](float u) {
        return static_cast<float>(std::max<std::uint32_t>(1u, source.width) - 1u) * std::clamp(u, 0.0f, 1.0f);
    };
    const auto toY = [&](float v) {
        return static_cast<float>(std::max<std::uint32_t>(1u, source.height) - 1u) * std::clamp(v, 0.0f, 1.0f);
    };

    if (operation.redactTool == RedactToolKind::Rectangle && operation.redactPoints.size() >= 2u) {
        const int x0 = static_cast<int>(std::floor(std::min(toX(operation.redactPoints[0].u), toX(operation.redactPoints[1].u))));
        const int x1 = static_cast<int>(std::ceil(std::max(toX(operation.redactPoints[0].u), toX(operation.redactPoints[1].u))));
        const int y0 = static_cast<int>(std::floor(std::min(toY(operation.redactPoints[0].v), toY(operation.redactPoints[1].v))));
        const int y1 = static_cast<int>(std::ceil(std::max(toY(operation.redactPoints[0].v), toY(operation.redactPoints[1].v))));
        for (int y = y0; y <= y1; ++y) {
            for (int x = x0; x <= x1; ++x) mark(x, y);
        }
    } else if (operation.redactTool == RedactToolKind::Lasso && operation.redactPoints.size() >= 3u) {
        struct P { float x; float y; };
        std::vector<P> points;
        points.reserve(operation.redactPoints.size());
        float minY = static_cast<float>(source.height);
        float maxY = 0.0f;
        for (const RedactPoint& p : operation.redactPoints) {
            P q{toX(p.u), toY(p.v)};
            points.push_back(q);
            minY = std::min(minY, q.y);
            maxY = std::max(maxY, q.y);
        }
        const int y0 = std::max(0, static_cast<int>(std::floor(minY)));
        const int y1 = std::min(static_cast<int>(source.height) - 1, static_cast<int>(std::ceil(maxY)));
        std::vector<float> intersections;
        intersections.reserve(points.size());
        for (int y = y0; y <= y1; ++y) {
            intersections.clear();
            const float scanY = static_cast<float>(y) + 0.5f;
            for (std::size_t i = 0u; i < points.size(); ++i) {
                const P& a = points[i];
                const P& b = points[(i + 1u) % points.size()];
                if ((a.y <= scanY && b.y > scanY) || (b.y <= scanY && a.y > scanY)) {
                    const float t = (scanY - a.y) / (b.y - a.y);
                    intersections.push_back(a.x + (b.x - a.x) * t);
                }
            }
            std::sort(intersections.begin(), intersections.end());
            for (std::size_t i = 0u; i + 1u < intersections.size(); i += 2u) {
                const int x0 = std::max(0, static_cast<int>(std::ceil(intersections[i])));
                const int x1 = std::min(static_cast<int>(source.width) - 1,
                    static_cast<int>(std::floor(intersections[i + 1u])));
                for (int x = x0; x <= x1; ++x) mark(x, y);
            }
        }
    } else {
        // Radius is stored relative to the original short edge. A one-pixel
        // diameter must remain drawable on large originals and small proxies.
        const float normalizedRadius = std::isfinite(operation.redactBrushRadius)
            ? std::clamp(operation.redactBrushRadius, 0.0f, 0.25f) : 0.025f;
        const float radiusF = std::max(0.5f, normalizedRadius *
            static_cast<float>(std::min(source.width, source.height)));
        const int radius = static_cast<int>(std::floor(radiusF));
        // The discrete disk is invariant for this stroke. Build its row spans
        // once instead of repeating a square root and a bounds update per stamp.
        std::vector<int> rowHalfWidths(static_cast<std::size_t>(radius) + 1u);
        const double radiusSquared = static_cast<double>(radiusF) * radiusF;
        for (int dy = 0; dy <= radius; ++dy) {
            rowHalfWidths[static_cast<std::size_t>(dy)] = static_cast<int>(std::floor(
                std::sqrt(std::max(0.0, radiusSquared - static_cast<double>(dy) * dy))));
        }
        int lastCenterX = -1, lastCenterY = -1;
        const auto stamp = [&](float fx, float fy) {
            const int cx = static_cast<int>(std::lround(fx));
            const int cy = static_cast<int>(std::lround(fy));
            if (cx == lastCenterX && cy == lastCenterY) return;
            lastCenterX = cx;
            lastCenterY = cy;
            const int top = std::max(0, cy - radius);
            const int bottom = std::min(static_cast<int>(source.height) - 1, cy + radius);
            for (int yy = top; yy <= bottom; ++yy) {
                const int dx = rowHalfWidths[static_cast<std::size_t>(std::abs(yy - cy))];
                const int left = std::max(0, cx - dx);
                const int right = std::min(static_cast<int>(source.width) - 1, cx + dx);
                if (right < left) continue;
                const std::size_t index = static_cast<std::size_t>(yy) * source.width + left;
                std::fill_n(result.mask.data() + index, static_cast<std::size_t>(right - left + 1), BYTE{255});
                result.any = true;
                result.left = std::min(result.left, static_cast<std::uint32_t>(left));
                result.top = std::min(result.top, static_cast<std::uint32_t>(yy));
                result.right = std::max(result.right, static_cast<std::uint32_t>(right + 1));
                result.bottom = std::max(result.bottom, static_cast<std::uint32_t>(yy + 1));
            }
        };
        float prevX = toX(operation.redactPoints.front().u);
        float prevY = toY(operation.redactPoints.front().v);
        stamp(prevX, prevY);
        for (std::size_t i = 1u; i < operation.redactPoints.size(); ++i) {
            const float x = toX(operation.redactPoints[i].u);
            const float y = toY(operation.redactPoints[i].v);
            const float dx = x - prevX;
            const float dy = y - prevY;
            const float distance = std::sqrt(dx * dx + dy * dy);
            const int steps = std::max(1, static_cast<int>(std::ceil(distance / std::max(0.5f, radiusF * 0.45f))));
            for (int step = 1; step <= steps; ++step) {
                const float t = static_cast<float>(step) / static_cast<float>(steps);
                stamp(prevX + dx * t, prevY + dy * t);
            }
            prevX = x;
            prevY = y;
        }
    }
    if (!result.any) {
        result.mask.clear();
        result.left = result.top = result.right = result.bottom = 0u;
    }
    return result;
}

std::shared_ptr<DecodedImage> ApplyRedact(
    const DecodedImage& source,
    const EditOperation& operation,
    const std::function<bool()>& shouldCancel) {
    const auto& pixels = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
    std::size_t expected = 0u;
    if (!CheckedPixelBufferSize(source.width, source.height, expected) || pixels.size() < expected) return nullptr;
    RedactMaskData mask = BuildRedactMask(source, operation);
    if (!mask.any) return CloneSingleAuthoritativePlane(source);
    auto output = CloneSingleAuthoritativePlane(source);
    if (!output) return nullptr;

    if (operation.redactEffect == RedactEffectKind::Mosaic) {
        const std::uint32_t maximumEdge = std::max(source.width, source.height);
        const int block = std::clamp(static_cast<int>(std::lround(maximumEdge / 90.0)), 8, 48);
        const int left = static_cast<int>(mask.left);
        const int top = static_cast<int>(mask.top);
        const int right = static_cast<int>(mask.right);
        const int bottom = static_cast<int>(mask.bottom);
        const int firstBlockX = (left / block) * block;
        const int firstBlockY = (top / block) * block;
        for (int by = firstBlockY; by < bottom; by += block) {
            if ((by & 255) == 0 && Cancelled(shouldCancel)) return nullptr;
            for (int bx = firstBlockX; bx < right; bx += block) {
                const int x1 = std::min(static_cast<int>(source.width), bx + block);
                const int y1 = std::min(static_cast<int>(source.height), by + block);
                const int x0 = std::max(0, bx);
                const int y0 = std::max(0, by);
                std::uint64_t sums[3]{0u, 0u, 0u};
                std::uint64_t count = 0u;
                for (int y = y0; y < y1; ++y) {
                    for (int x = x0; x < x1; ++x) {
                        const std::size_t offset = (static_cast<std::size_t>(y) * source.width + static_cast<std::size_t>(x)) * 4u;
                        for (int c = 0; c < 3; ++c) sums[c] += pixels[offset + static_cast<std::size_t>(c)];
                        ++count;
                    }
                }
                if (count == 0u) continue;
                BYTE average[3]{};
                for (int c = 0; c < 3; ++c) average[c] = static_cast<BYTE>(sums[c] / count);
                for (int y = y0; y < y1; ++y) {
                    for (int x = x0; x < x1; ++x) {
                        const std::size_t pixelIndex = static_cast<std::size_t>(y) * source.width + static_cast<std::size_t>(x);
                        if (mask.mask[pixelIndex] == 0u) continue;
                        const std::size_t offset = pixelIndex * 4u;
                        for (int c = 0; c < 3; ++c) {
                            output->srgbPixels[offset + static_cast<std::size_t>(c)] = average[c];
                        }
                        // Preserve source alpha exactly; redaction changes colour/detail only.
                        output->srgbPixels[offset + 3u] = pixels[offset + 3u];
                    }
                }
            }
        }
    } else if (operation.redactEffect == RedactEffectKind::Blur) {
        const std::uint32_t maximumEdge = std::max(source.width, source.height);
        const int radius = std::clamp(static_cast<int>(std::lround(maximumEdge / 180.0)), 4, 28);
        const int x0 = static_cast<int>(mask.left);
        const int x1 = static_cast<int>(mask.right);
        const int y0 = static_cast<int>(mask.top);
        const int y1 = static_cast<int>(mask.bottom);
        const int workTop = std::max(0, y0 - radius);
        const int workBottom = std::min(static_cast<int>(source.height), y1 + radius);
        const int width = std::max(0, x1 - x0);
        const int rows = std::max(0, workBottom - workTop);
        if (width == 0 || rows == 0) return output;
        std::vector<BYTE> horizontal(static_cast<std::size_t>(width) * rows * 3u);
        for (int y = workTop; y < workBottom; ++y) {
            if ((y & 127) == 0 && Cancelled(shouldCancel)) return nullptr;
            std::uint32_t sums[3]{0u, 0u, 0u};
            int windowLeft = std::max(0, x0 - radius);
            int windowRight = std::min(static_cast<int>(source.width) - 1, x0 + radius);
            for (int xx = windowLeft; xx <= windowRight; ++xx) {
                const std::size_t off = (static_cast<std::size_t>(y) * source.width + static_cast<std::size_t>(xx)) * 4u;
                for (int c = 0; c < 3; ++c) sums[c] += pixels[off + static_cast<std::size_t>(c)];
            }
            for (int x = x0; x < x1; ++x) {
                if (x > x0) {
                    const int removeX = x - radius - 1;
                    const int addX = x + radius;
                    if (removeX >= 0) {
                        const std::size_t off = (static_cast<std::size_t>(y) * source.width + static_cast<std::size_t>(removeX)) * 4u;
                        for (int c = 0; c < 3; ++c) sums[c] -= pixels[off + static_cast<std::size_t>(c)];
                    }
                    if (addX < static_cast<int>(source.width)) {
                        const std::size_t off = (static_cast<std::size_t>(y) * source.width + static_cast<std::size_t>(addX)) * 4u;
                        for (int c = 0; c < 3; ++c) sums[c] += pixels[off + static_cast<std::size_t>(c)];
                    }
                    windowLeft = std::max(0, x - radius);
                    windowRight = std::min(static_cast<int>(source.width) - 1, x + radius);
                }
                const std::uint32_t count = static_cast<std::uint32_t>(windowRight - windowLeft + 1);
                const std::size_t dst = (static_cast<std::size_t>(y - workTop) * width + static_cast<std::size_t>(x - x0)) * 3u;
                for (int c = 0; c < 3; ++c) horizontal[dst + static_cast<std::size_t>(c)] = static_cast<BYTE>(sums[c] / std::max(1u, count));
            }
        }
        for (int x = x0; x < x1; ++x) {
            std::uint32_t sums[3]{0u, 0u, 0u};
            int windowTop = std::max(workTop, y0 - radius);
            int windowBottom = std::min(workBottom - 1, y0 + radius);
            for (int yy = windowTop; yy <= windowBottom; ++yy) {
                const std::size_t off = (static_cast<std::size_t>(yy - workTop) * width + static_cast<std::size_t>(x - x0)) * 3u;
                for (int c = 0; c < 3; ++c) sums[c] += horizontal[off + static_cast<std::size_t>(c)];
            }
            for (int y = y0; y < y1; ++y) {
                if (y > y0) {
                    const int removeY = y - radius - 1;
                    const int addY = y + radius;
                    if (removeY >= workTop) {
                        const std::size_t off = (static_cast<std::size_t>(removeY - workTop) * width + static_cast<std::size_t>(x - x0)) * 3u;
                        for (int c = 0; c < 3; ++c) sums[c] -= horizontal[off + static_cast<std::size_t>(c)];
                    }
                    if (addY < workBottom) {
                        const std::size_t off = (static_cast<std::size_t>(addY - workTop) * width + static_cast<std::size_t>(x - x0)) * 3u;
                        for (int c = 0; c < 3; ++c) sums[c] += horizontal[off + static_cast<std::size_t>(c)];
                    }
                    windowTop = std::max(workTop, y - radius);
                    windowBottom = std::min(workBottom - 1, y + radius);
                }
                const std::size_t pixelIndex = static_cast<std::size_t>(y) * source.width + static_cast<std::size_t>(x);
                if (mask.mask[pixelIndex] == 0u) continue;
                const std::uint32_t count = static_cast<std::uint32_t>(windowBottom - windowTop + 1);
                const std::size_t out = pixelIndex * 4u;
                for (int c = 0; c < 3; ++c) {
                    output->srgbPixels[out + static_cast<std::size_t>(c)] =
                        static_cast<BYTE>(sums[c] / std::max(1u, count));
                }
                output->srgbPixels[out + 3u] = pixels[out + 3u];
            }
        }
    } else {
        BYTE solidB = 0u;
        BYTE solidG = 0u;
        BYTE solidR = 0u;
        switch (operation.redactEffect) {
            case RedactEffectKind::SolidRed:   solidR = 255u; break;
            case RedactEffectKind::SolidGreen: solidG = 255u; break;
            case RedactEffectKind::SolidWhite: solidB = solidG = solidR = 255u; break;
            case RedactEffectKind::SolidBlack: break;
            default: break;
        }
        const int x0 = static_cast<int>(mask.left);
        const int x1 = static_cast<int>(mask.right);
        const int y0 = static_cast<int>(mask.top);
        const int y1 = static_cast<int>(mask.bottom);
        for (int y = y0; y < y1; ++y) {
            if ((y & 255) == 0 && Cancelled(shouldCancel)) return nullptr;
            for (int x = x0; x < x1; ++x) {
                const std::size_t pixelIndex = static_cast<std::size_t>(y) * source.width + static_cast<std::size_t>(x);
                if (mask.mask[pixelIndex] == 0u) continue;
                const std::size_t out = pixelIndex * 4u;
                const BYTE alpha = pixels[out + 3u];
                const auto premultiply = [alpha](BYTE channel) noexcept -> BYTE {
                    return static_cast<BYTE>((static_cast<unsigned>(channel) * alpha + 127u) / 255u);
                };
                output->srgbPixels[out + 0u] = premultiply(solidB);
                output->srgbPixels[out + 1u] = premultiply(solidG);
                output->srgbPixels[out + 2u] = premultiply(solidR);
                output->srgbPixels[out + 3u] = alpha;
            }
        }
    }
    output->displayPixels.clear();
    return output;
}

}  // namespace


RecipeDimensions ResolveEditRecipeDimensions(
    std::uint32_t sourceWidth,
    std::uint32_t sourceHeight,
    const EditRecipe& recipe) noexcept {
    RecipeDimensions dimensions{sourceWidth, sourceHeight};
    for (const EditOperation& operation : recipe.operations) {
        if (dimensions.width == 0u || dimensions.height == 0u) break;
        switch (operation.kind) {
            case EditOperationKind::Crop: {
                const float l = std::clamp(std::min(operation.left, operation.right), 0.0f, 1.0f);
                const float r = std::clamp(std::max(operation.left, operation.right), 0.0f, 1.0f);
                const float t = std::clamp(std::min(operation.top, operation.bottom), 0.0f, 1.0f);
                const float b = std::clamp(std::max(operation.top, operation.bottom), 0.0f, 1.0f);
                const std::uint32_t left = std::min(dimensions.width,
                    static_cast<std::uint32_t>(std::floor(l * dimensions.width)));
                const std::uint32_t top = std::min(dimensions.height,
                    static_cast<std::uint32_t>(std::floor(t * dimensions.height)));
                const std::uint32_t right = std::min(dimensions.width,
                    static_cast<std::uint32_t>(std::ceil(r * dimensions.width)));
                const std::uint32_t bottom = std::min(dimensions.height,
                    static_cast<std::uint32_t>(std::ceil(b * dimensions.height)));
                const std::uint32_t cropWidth = right > left ? right - left : 0u;
                const std::uint32_t cropHeight = bottom > top ? bottom - top : 0u;
                if (cropWidth < 2u || cropHeight < 2u) dimensions = {};
                else {
                    dimensions.width = cropWidth;
                    dimensions.height = cropHeight;
                }
                break;
            }
            case EditOperationKind::Rotate90: {
                int turns = operation.quarterTurns % 4;
                if (turns < 0) turns += 4;
                if ((turns & 1) != 0) std::swap(dimensions.width, dimensions.height);
                break;
            }
            case EditOperationKind::FlipHorizontal:
            case EditOperationKind::FlipVertical:
                break;
            case EditOperationKind::Scale: {
                const double factor = operation.scaleFactor;
                if (!std::isfinite(factor) || factor <= 0.0) { dimensions = {}; break; }
                const long double scaledWidth = static_cast<long double>(dimensions.width) * factor;
                const long double scaledHeight = static_cast<long double>(dimensions.height) * factor;
                if (scaledWidth > std::numeric_limits<std::uint32_t>::max() ||
                    scaledHeight > std::numeric_limits<std::uint32_t>::max()) {
                    dimensions = {};
                } else {
                    dimensions.width = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(std::llround(scaledWidth)));
                    dimensions.height = std::max<std::uint32_t>(1u, static_cast<std::uint32_t>(std::llround(scaledHeight)));
                }
                break;
            }
            case EditOperationKind::AutoOptimize:
            case EditOperationKind::ChromaKey:
            case EditOperationKind::Invert:
            case EditOperationKind::Redact:
                break;
        }
    }
    return dimensions;
}

std::shared_ptr<DecodedImage> ApplyEditRecipe(
    const DecodedImage& source,
    const EditRecipe& recipe,
    const std::function<bool()>& shouldCancel,
    std::wstring* errorMessage,
    RestoreExecutionService* restoreService,
    AutoOptimizeComponentsResult* executionResult) {
    if (errorMessage) errorMessage->clear();
    if (executionResult) *executionResult = {};
    if (recipe.operations.empty()) return std::make_shared<DecodedImage>(source);
    const DecodedImage* current = &source;
    std::shared_ptr<DecodedImage> currentOwned;
    // A contiguous group of chroma operations shares one immutable baseline.
    // Add operations key the evolving image; subtract operations restore from
    // the state that existed before the group started.  Keeping a shared_ptr to
    // an already-owned state avoids copying a full-resolution image.
    const DecodedImage* chromaBaseline = nullptr;
    std::shared_ptr<DecodedImage> chromaBaselineOwned;
    AutoOptimizeComponentsResult aggregateRestore;
    for (const EditOperation& operation : recipe.operations) {
        if (Cancelled(shouldCancel)) {
            MarkRestoreExecutionCancelled(aggregateRestore);
            if (executionResult) *executionResult = aggregateRestore;
            if (errorMessage) *errorMessage = L"操作已取消。";
            return nullptr;
        }
        if (operation.kind == EditOperationKind::ChromaKey) {
            if (!chromaBaseline) {
                if (currentOwned) {
                    chromaBaselineOwned = currentOwned;
                    chromaBaseline = chromaBaselineOwned.get();
                } else {
                    chromaBaseline = &source;
                }
            }
        } else {
            chromaBaseline = nullptr;
            chromaBaselineOwned.reset();
        }

        std::shared_ptr<DecodedImage> next;
        switch (operation.kind) {
            case EditOperationKind::AutoOptimize: {
                AutoOptimizeComponentsResult operationResult;
                next = ApplyAutoOptimizeSplit(*current, operation.autoPlan,
                    std::clamp(operation.luminanceStrength, 0.0f, 1.0f),
                    std::clamp(operation.colorStrength, 0.0f, 1.0f), shouldCancel, false,
                    restoreService, errorMessage, &operationResult);
                MergeRestoreExecution(aggregateRestore, operationResult);
                if (operationResult.requested &&
                    (operationResult.status != RestoreSdkRunStatus::Success ||
                     operationResult.degraded) && !executionResult) {
                    if (errorMessage) {
                        *errorMessage = L"Restore SDK 未成功，无法确认自动优化结果。";
                    }
                    return nullptr;
                }
                break;
            }
            case EditOperationKind::Crop:
                next = CropImage(*current, operation, shouldCancel);
                break;
            case EditOperationKind::Rotate90:
                next = RotateImage(*current, operation.quarterTurns, shouldCancel);
                break;
            case EditOperationKind::FlipHorizontal:
                next = FlipImage(*current, true, shouldCancel);
                break;
            case EditOperationKind::FlipVertical:
                next = FlipImage(*current, false, shouldCancel);
                break;
            case EditOperationKind::Scale: {
                std::wstring error;
                ImageScaleOptions scaleOptions;
                scaleOptions.produceDisplayPixels = false;
                next = ScaleImage(*current, operation.scaleFactor, scaleOptions, &error, shouldCancel);
                if (!next && errorMessage && !error.empty()) *errorMessage = error;
                break;
            }
            case EditOperationKind::Invert: {
                // Copy only the authoritative colour plane.  Copying the monitor-
                // converted display plane as well used to double peak memory for
                // a full-resolution invert without contributing to the result.
                next = CloneSingleAuthoritativePlane(*current);
                std::vector<BYTE>& pixels = next->srgbPixels;
                for (std::size_t offset = 0; offset + 3u < pixels.size(); offset += 4u) {
                    const BYTE alpha = pixels[offset + 3u];
                    if (alpha == 0u) continue;
                    for (std::size_t channel = 0; channel < 3u; ++channel) {
                        const unsigned int straight = alpha == 255u ? pixels[offset + channel] :
                            std::min(255u, (static_cast<unsigned int>(pixels[offset + channel]) * 255u + alpha / 2u) / alpha);
                        const unsigned int inverted = 255u - straight;
                        pixels[offset + channel] = static_cast<BYTE>((inverted * alpha + 127u) / 255u);
                    }
                }
                next->displayPixels.clear();
                break;
            }
            case EditOperationKind::Redact:
                next = ApplyRedact(*current, operation, shouldCancel);
                break;
            case EditOperationKind::ChromaKey: {
                ChromaKeyOptions options;
                options.tolerance = std::clamp(operation.tolerance, 0, 100);
                options.edgeRadius = std::clamp(operation.edgeRadius, 1, 6);
                options.adaptiveEdge = true;
                options.maximumAdaptiveEdgeRadius = 6;
                options.connectivityStrictness = std::clamp(operation.connectivityStrictness, 0, 100);
                options.hasSeed = true;
                options.seedX = current->width == 0u ? 0u : std::min<std::uint32_t>(
                    current->width - 1u,
                    static_cast<std::uint32_t>(std::llround(
                        std::clamp(operation.seedU, 0.0f, 1.0f) * (current->width - 1u))));
                options.seedY = current->height == 0u ? 0u : std::min<std::uint32_t>(
                    current->height - 1u,
                    static_cast<std::uint32_t>(std::llround(
                        std::clamp(operation.seedV, 0.0f, 1.0f) * (current->height - 1u))));
                if (operation.chromaCombineMode == ChromaKeyCombineMode::Subtract && chromaBaseline) {
                    next = RestoreChromaKeySelection(
                        *current, *chromaBaseline, operation.chromaSample,
                        operation.chromaMode, options, errorMessage, shouldCancel);
                } else {
                    next = ApplyChromaKey(*current, operation.chromaSample,
                        operation.chromaMode, options, errorMessage, shouldCancel);
                }
                break;
            }
        }
        if (!next) {
            if (Cancelled(shouldCancel)) MarkRestoreExecutionCancelled(aggregateRestore);
            if (executionResult) *executionResult = aggregateRestore;
            if (errorMessage && errorMessage->empty()) *errorMessage = L"无法应用编辑配方。";
            return nullptr;
        }
        next->animationSrgbFrames.clear();
        next->animationDisplayFrames.clear();
        next->animationDelaysMs.clear();
        next->displayPixels.clear();
        currentOwned = std::move(next);
        current = currentOwned.get();
    }
    if (executionResult) *executionResult = aggregateRestore;
    if (currentOwned) {
        const std::uint32_t sourceWidth = source.sourceWidth ? source.sourceWidth : source.width;
        const std::uint32_t sourceHeight = source.sourceHeight ? source.sourceHeight : source.height;
        const RecipeDimensions outputDimensions = ResolveEditRecipeDimensions(
            sourceWidth, sourceHeight, recipe);
        currentOwned->sourceWidth = sourceWidth;
        currentOwned->sourceHeight = sourceHeight;
        currentOwned->outputWidth = outputDimensions.width;
        currentOwned->outputHeight = outputDimensions.height;
        currentOwned->editPreview = true;
        currentOwned->recipeRevision = recipe.revision;
        currentOwned->maximumDecodedEdge = currentOwned->displayProxy
            ? (source.maximumDecodedEdge
                ? source.maximumDecodedEdge
                : std::max(source.width, source.height))
            : 0u;
    }
    return currentOwned;
}

}  // namespace fasticc
