#include "edit_recipe.h"

#include <algorithm>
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
    if (std::fabs(angle) <= 0.001f) {
        const std::size_t rowBytes = static_cast<std::size_t>(output->width) * 4u;
        for (std::uint32_t y = 0; y < output->height; ++y) {
            if ((y & 63u) == 0u && Cancelled(shouldCancel)) return nullptr;
            const BYTE* src = pixels.data() + (static_cast<std::size_t>(top + y) * source.width + left) * 4u;
            BYTE* dst = output->srgbPixels.data() + static_cast<std::size_t>(y) * rowBytes;
            std::memcpy(dst, src, rowBytes);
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
    const auto sampleChannel = [&](float sx, float sy, int channel) -> BYTE {
        sx = std::clamp(sx, 0.0f, static_cast<float>(source.width - 1u));
        sy = std::clamp(sy, 0.0f, static_cast<float>(source.height - 1u));
        const std::uint32_t x0 = static_cast<std::uint32_t>(std::floor(sx));
        const std::uint32_t y0 = static_cast<std::uint32_t>(std::floor(sy));
        const std::uint32_t x1 = std::min(source.width - 1u, x0 + 1u);
        const std::uint32_t y1 = std::min(source.height - 1u, y0 + 1u);
        const float fx = sx - static_cast<float>(x0);
        const float fy = sy - static_cast<float>(y0);
        const auto v = [&](std::uint32_t x, std::uint32_t y) -> float {
            return static_cast<float>(pixels[(static_cast<std::size_t>(y) * source.width + x) * 4u + channel]);
        };
        const float topValue = v(x0, y0) + (v(x1, y0) - v(x0, y0)) * fx;
        const float bottomValue = v(x0, y1) + (v(x1, y1) - v(x0, y1)) * fx;
        return static_cast<BYTE>(std::clamp(std::lround(topValue + (bottomValue - topValue) * fy), 0l, 255l));
    };
    for (std::uint32_t y = 0; y < output->height; ++y) {
        if ((y & 31u) == 0u && Cancelled(shouldCancel)) return nullptr;
        for (std::uint32_t x = 0; x < output->width; ++x) {
            const float localX = static_cast<float>(x) + 0.5f - halfWidth;
            const float localY = static_cast<float>(y) + 0.5f - halfHeight;
            const float sourceCenterX = centerX + localX * cosine - localY * sine;
            const float sourceCenterY = centerY + localX * sine + localY * cosine;
            const float sx = sourceCenterX - 0.5f;
            const float sy = sourceCenterY - 0.5f;
            const std::size_t dst = (static_cast<std::size_t>(y) * output->width + x) * 4u;
            for (int channel = 0; channel < 4; ++channel) {
                output->srgbPixels[dst + static_cast<std::size_t>(channel)] = sampleChannel(sx, sy, channel);
            }
        }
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
        const std::size_t count = static_cast<std::size_t>(source.width) * source.height;
        for (std::size_t index = 0; index < count; ++index) {
            if ((index & 65535u) == 0u && Cancelled(shouldCancel)) return nullptr;
            const std::size_t src = index * 4u;
            const std::size_t dst = (count - 1u - index) * 4u;
            std::memcpy(output->srgbPixels.data() + dst, pixels.data() + src, 4u);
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
    for (std::uint32_t y = 0; y < output->height; ++y) {
        if ((y & 63u) == 0u && Cancelled(shouldCancel)) return nullptr;
        for (std::uint32_t x = 0; x < output->width; ++x) {
            std::uint32_t sourceX = 0;
            std::uint32_t sourceY = 0;
            if (clockwise) {
                sourceX = y;
                sourceY = source.height - 1u - x;
            } else {
                sourceX = source.width - 1u - y;
                sourceY = x;
            }
            const std::size_t src = (static_cast<std::size_t>(sourceY) * source.width + sourceX) * 4u;
            const std::size_t dst = (static_cast<std::size_t>(y) * output->width + x) * 4u;
            std::memcpy(output->srgbPixels.data() + dst, pixels.data() + src, 4u);
        }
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
    for (std::uint32_t y = 0u; y < output->height; ++y) {
        if ((y & 63u) == 0u && Cancelled(shouldCancel)) return nullptr;
        const std::uint32_t sourceY = horizontal ? y : source.height - 1u - y;
        for (std::uint32_t x = 0u; x < output->width; ++x) {
            const std::uint32_t sourceX = horizontal ? source.width - 1u - x : x;
            const std::size_t src = (static_cast<std::size_t>(sourceY) * source.width + sourceX) * 4u;
            const std::size_t dst = (static_cast<std::size_t>(y) * output->width + x) * 4u;
            std::memcpy(output->srgbPixels.data() + dst, pixels.data() + src, 4u);
        }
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
        const float radiusF = std::clamp(operation.redactBrushRadius, 0.002f, 0.25f) *
            static_cast<float>(std::min(source.width, source.height));
        const int radius = std::max(2, static_cast<int>(std::lround(radiusF)));
        const auto stamp = [&](float fx, float fy) {
            const int cx = static_cast<int>(std::lround(fx));
            const int cy = static_cast<int>(std::lround(fy));
            const int rr = radius * radius;
            for (int yy = cy - radius; yy <= cy + radius; ++yy) {
                const int dy = yy - cy;
                const int remaining = rr - dy * dy;
                if (remaining < 0) continue;
                const int dx = static_cast<int>(std::floor(std::sqrt(static_cast<float>(remaining))));
                for (int xx = cx - dx; xx <= cx + dx; ++xx) mark(xx, yy);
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
            const int steps = std::max(1, static_cast<int>(std::ceil(distance / std::max(1.0f, radiusF * 0.45f))));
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
