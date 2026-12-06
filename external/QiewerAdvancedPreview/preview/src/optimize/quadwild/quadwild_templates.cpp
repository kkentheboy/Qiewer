#include "quadwild_core_internal.h"

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <new>
#include <stdexcept>
#include <utility>

namespace qiewer::preview::optimize::detail::quadwild {
namespace {

void SetError(std::wstring& error, const wchar_t* message) {
    error = message;
}

bool IsCancelled(const OptimizeCancelFn& cancelled) {
    return cancelled && cancelled();
}

bool CheckedAdd(std::uint64_t left, std::uint64_t right, std::uint64_t& result) {
    if (right > std::numeric_limits<std::uint64_t>::max() - left) {
        return false;
    }
    result = left + right;
    return true;
}

bool CheckedMultiply(std::uint64_t left, std::uint64_t right,
                     std::uint64_t& result) {
    if (left != 0u && right > std::numeric_limits<std::uint64_t>::max() / left) {
        return false;
    }
    result = left * right;
    return true;
}

bool AddTo(std::uint64_t value, std::uint64_t& total) {
    std::uint64_t sum = 0u;
    if (!CheckedAdd(total, value, sum)) {
        return false;
    }
    total = sum;
    return true;
}

Point2 Lerp(const Point2& from, const Point2& to, double t) {
    return {from[0] + (to[0] - from[0]) * t,
            from[1] + (to[1] - from[1]) * t};
}

Point2 Bilinear(const Point2& p00, const Point2& p10, const Point2& p11,
                const Point2& p01, double u, double v) {
    const double w00 = (1.0 - u) * (1.0 - v);
    const double w10 = u * (1.0 - v);
    const double w11 = u * v;
    const double w01 = (1.0 - u) * v;
    return {p00[0] * w00 + p10[0] * w10 + p11[0] * w11 + p01[0] * w01,
            p00[1] * w00 + p10[1] * w10 + p11[1] * w11 + p01[1] * w01};
}

bool QuadHasPositiveArea(const PatchTemplate& patch,
                         const std::array<std::uint32_t, 4>& quad) {
    for (std::size_t i = 0; i < quad.size(); ++i) {
        if (quad[i] >= patch.points.size()) {
            return false;
        }
        for (std::size_t j = i + 1u; j < quad.size(); ++j) {
            if (quad[i] == quad[j]) {
                return false;
            }
        }
    }
    if (quad[0] == quad[2] || quad[1] == quad[3]) {
        return false;
    }

    for (std::size_t i = 0; i < quad.size(); ++i) {
        const Point2& a = patch.points[quad[i]];
        const Point2& b = patch.points[quad[(i + 1u) % quad.size()]];
        const Point2& c = patch.points[quad[(i + 2u) % quad.size()]];
        const double abx = b[0] - a[0];
        const double aby = b[1] - a[1];
        const double bcx = c[0] - b[0];
        const double bcy = c[1] - b[1];
        const double turn = abx * bcy - aby * bcx;
        if (!std::isfinite(turn) || turn <= 0.0) {
            return false;
        }
    }

    double twiceArea = 0.0;
    for (std::size_t i = 0; i < quad.size(); ++i) {
        const Point2& a = patch.points[quad[i]];
        const Point2& b = patch.points[quad[(i + 1u) % quad.size()]];
        twiceArea += a[0] * b[1] - a[1] * b[0];
    }
    return std::isfinite(twiceArea) && twiceArea > 0.0;
}

std::uint32_t AddPoint(PatchTemplate& patch, const Point2& point) {
    const auto id = static_cast<std::uint32_t>(patch.points.size());
    patch.points.push_back(point);
    return id;
}

bool BuildRegularQuadTemplate(const std::vector<std::uint32_t>& sideSegments,
                              std::uint32_t maxVertices, PatchTemplate& candidate,
                              std::wstring& error,
                              const OptimizeCancelFn& cancelled) {
    if (sideSegments.size() != 4u || sideSegments[0] == 0u ||
        sideSegments[1] == 0u || sideSegments[2] == 0u ||
        sideSegments[3] == 0u) {
        SetError(error, L"A regular four-sided patch requires four positive side counts.");
        return false;
    }
    if (sideSegments[0] != sideSegments[2] ||
        sideSegments[1] != sideSegments[3]) {
        SetError(error, L"A regular four-sided patch requires equal opposite side counts.");
        return false;
    }

    const std::uint64_t width = sideSegments[0];
    const std::uint64_t height = sideSegments[1];
    std::uint64_t vertexWidth = 0u;
    std::uint64_t vertexHeight = 0u;
    std::uint64_t vertexCount = 0u;
    std::uint64_t quadCount = 0u;
    if (!CheckedAdd(width, 1u, vertexWidth) ||
        !CheckedAdd(height, 1u, vertexHeight) ||
        !CheckedMultiply(vertexWidth, vertexHeight, vertexCount) ||
        !CheckedMultiply(width, height, quadCount)) {
        SetError(error, L"The regular patch template size overflows its index budget.");
        return false;
    }
    if (vertexCount > maxVertices || vertexCount > UINT32_MAX) {
        SetError(error, L"The regular patch template exceeds maxVertices.");
        return false;
    }
    if (vertexCount > std::numeric_limits<std::size_t>::max() ||
        quadCount > std::numeric_limits<std::size_t>::max()) {
        SetError(error, L"The regular patch template exceeds the addressable allocation size.");
        return false;
    }
    if (IsCancelled(cancelled)) {
        SetError(error, L"Patch template generation was cancelled.");
        return false;
    }

    candidate.points.reserve(static_cast<std::size_t>(vertexCount));
    candidate.quads.reserve(static_cast<std::size_t>(quadCount));
    candidate.boundarySides.resize(4u);

    for (std::uint64_t j = 0u; j <= height; ++j) {
        if (IsCancelled(cancelled)) {
            SetError(error, L"Patch template generation was cancelled.");
            return false;
        }
        for (std::uint64_t i = 0u; i <= width; ++i) {
            if ((i & 0x3ffu) == 0u && IsCancelled(cancelled)) {
                SetError(error, L"Patch template generation was cancelled.");
                return false;
            }
            const double u = static_cast<double>(i) / static_cast<double>(width);
            const double v = static_cast<double>(j) / static_cast<double>(height);
            AddPoint(candidate, {u, v});
        }
    }

    const auto gridId = [vertexWidth](std::uint64_t i, std::uint64_t j) {
        return static_cast<std::uint32_t>(j * vertexWidth + i);
    };
    auto& side0 = candidate.boundarySides[0];
    auto& side1 = candidate.boundarySides[1];
    auto& side2 = candidate.boundarySides[2];
    auto& side3 = candidate.boundarySides[3];
    side0.reserve(static_cast<std::size_t>(width + 1u));
    side1.reserve(static_cast<std::size_t>(height + 1u));
    side2.reserve(static_cast<std::size_t>(width + 1u));
    side3.reserve(static_cast<std::size_t>(height + 1u));
    for (std::uint64_t i = 0u; i <= width; ++i) {
        if ((i & 0x3ffu) == 0u && IsCancelled(cancelled)) {
            SetError(error, L"Patch template generation was cancelled.");
            return false;
        }
        side0.push_back(gridId(i, 0u));
        side2.push_back(gridId(width - i, height));
    }
    for (std::uint64_t j = 0u; j <= height; ++j) {
        if ((j & 0x3ffu) == 0u && IsCancelled(cancelled)) {
            SetError(error, L"Patch template generation was cancelled.");
            return false;
        }
        side1.push_back(gridId(width, j));
        side3.push_back(gridId(0u, height - j));
    }

    for (std::uint64_t j = 0u; j < height; ++j) {
        if (IsCancelled(cancelled)) {
            SetError(error, L"Patch template generation was cancelled.");
            return false;
        }
        for (std::uint64_t i = 0u; i < width; ++i) {
            if ((i & 0x3ffu) == 0u && IsCancelled(cancelled)) {
                SetError(error, L"Patch template generation was cancelled.");
                return false;
            }
            const std::array<std::uint32_t, 4> quad = {
                gridId(i, j), gridId(i + 1u, j),
                gridId(i + 1u, j + 1u), gridId(i, j + 1u)};
            if (!QuadHasPositiveArea(candidate, quad)) {
                SetError(error, L"The regular patch produced a degenerate or reversed quad.");
                return false;
            }
            candidate.quads.push_back(quad);
        }
    }
    return true;
}

} // namespace

bool BuildPatchTemplate(const std::vector<std::uint32_t>& sideSegments,
                        const std::vector<std::uint32_t>& sectors,
                        std::uint32_t maxVertices, PatchTemplate& output,
                        std::wstring& error, const OptimizeCancelFn& cancelled) {
    PatchTemplate candidate;
    try {
        if (sideSegments.size() == 4u) {
            if (!sectors.empty()) {
                SetError(error, L"A regular four-sided patch does not use fan sectors.");
                return false;
            }
            if (!BuildRegularQuadTemplate(sideSegments, maxVertices, candidate,
                                          error, cancelled)) {
                return false;
            }
        } else {
            const std::size_t sideCount = sideSegments.size();
            if (sideCount != 3u && sideCount != 5u && sideCount != 6u) {
                SetError(error, L"Only 3-, 4-, 5-, and 6-sided patch templates are supported.");
                return false;
            }
            if (sectors.size() != sideCount) {
                SetError(error, L"A fan patch requires one positive sector per logical corner.");
                return false;
            }

            std::uint64_t boundaryCount = 0u;
            std::uint64_t sectorSum = 0u;
            std::uint64_t spokeInteriorCount = 0u;
            std::uint64_t blockInteriorCount = 0u;
            std::uint64_t quadCount = 0u;
            for (std::size_t i = 0; i < sideCount; ++i) {
                const std::uint32_t x = sectors[i];
                const std::uint32_t next = sectors[(i + 1u) % sideCount];
                const std::uint32_t opposite = sectors[(i + 2u) % sideCount];
                if (sideSegments[i] == 0u || x == 0u || next == 0u ||
                    opposite == 0u) {
                    SetError(error, L"Fan side counts and sector lengths must be positive.");
                    return false;
                }
                const std::uint64_t expectedSide =
                    static_cast<std::uint64_t>(x) + opposite;
                if (expectedSide != sideSegments[i]) {
                    SetError(error, L"Fan side counts must satisfy s_i = x_i + x_(i+2).");
                    return false;
                }
                if (!AddTo(sideSegments[i], boundaryCount) ||
                    !AddTo(x, sectorSum)) {
                    SetError(error, L"The fan patch vertex count overflows 64-bit arithmetic.");
                    return false;
                }

                const std::uint64_t blockInterior =
                    static_cast<std::uint64_t>(x - 1u) * (next - 1u);
                const std::uint64_t blockQuads =
                    static_cast<std::uint64_t>(x) * next;
                if (!AddTo(blockInterior, blockInteriorCount) ||
                    !AddTo(blockQuads, quadCount)) {
                    SetError(error, L"The fan patch template size overflows 64-bit arithmetic.");
                    return false;
                }
            }
            if (sectorSum < sideCount) {
                SetError(error, L"The fan patch sector lengths are invalid.");
                return false;
            }
            spokeInteriorCount = sectorSum - sideCount;

            std::uint64_t vertexCount = boundaryCount;
            if (!AddTo(1u, vertexCount) || !AddTo(spokeInteriorCount, vertexCount) ||
                !AddTo(blockInteriorCount, vertexCount)) {
                SetError(error, L"The fan patch vertex count overflows 64-bit arithmetic.");
                return false;
            }
            if (vertexCount > maxVertices || vertexCount > UINT32_MAX) {
                SetError(error, L"The fan patch template exceeds maxVertices.");
                return false;
            }
            if (vertexCount > std::numeric_limits<std::size_t>::max() ||
                quadCount > std::numeric_limits<std::size_t>::max()) {
                SetError(error, L"The fan patch template exceeds the addressable allocation size.");
                return false;
            }
            if (IsCancelled(cancelled)) {
                SetError(error, L"Patch template generation was cancelled.");
                return false;
            }

            candidate.points.reserve(static_cast<std::size_t>(vertexCount));
            candidate.quads.reserve(static_cast<std::size_t>(quadCount));
            candidate.boundarySides.resize(sideCount);

            constexpr double kPi = 3.141592653589793238462643383279502884;
            std::vector<std::uint32_t> corners(sideCount);
            for (std::size_t i = 0; i < sideCount; ++i) {
                if (IsCancelled(cancelled)) {
                    SetError(error, L"Patch template generation was cancelled.");
                    return false;
                }
                const double angle = kPi * 0.5 +
                    2.0 * kPi * static_cast<double>(i) / static_cast<double>(sideCount);
                corners[i] = AddPoint(candidate, {std::cos(angle), std::sin(angle)});
            }

            for (std::size_t i = 0; i < sideCount; ++i) {
                if (IsCancelled(cancelled)) {
                    SetError(error, L"Patch template generation was cancelled.");
                    return false;
                }
                auto& side = candidate.boundarySides[i];
                const std::uint32_t segments = sideSegments[i];
                side.reserve(static_cast<std::size_t>(segments) + 1u);
                side.push_back(corners[i]);
                const Point2& from = candidate.points[corners[i]];
                const Point2& to = candidate.points[corners[(i + 1u) % sideCount]];
                for (std::uint64_t k = 1u; k < segments; ++k) {
                    if ((k & 0x3ffu) == 0u && IsCancelled(cancelled)) {
                        SetError(error, L"Patch template generation was cancelled.");
                        return false;
                    }
                    const double t = static_cast<double>(k) /
                                     static_cast<double>(segments);
                    side.push_back(AddPoint(candidate, Lerp(from, to, t)));
                }
                side.push_back(corners[(i + 1u) % sideCount]);
            }

            std::vector<std::uint32_t> sideCenters(sideCount);
            Point2 center{0.0, 0.0};
            for (std::size_t i = 0; i < sideCount; ++i) {
                sideCenters[i] = candidate.boundarySides[i][sectors[i]];
                center[0] += candidate.points[sideCenters[i]][0];
                center[1] += candidate.points[sideCenters[i]][1];
            }
            center[0] /= static_cast<double>(sideCount);
            center[1] /= static_cast<double>(sideCount);
            const std::uint32_t centerId = AddPoint(candidate, center);

            std::vector<std::vector<std::uint32_t>> spokes(sideCount);
            for (std::size_t i = 0; i < sideCount; ++i) {
                if (IsCancelled(cancelled)) {
                    SetError(error, L"Patch template generation was cancelled.");
                    return false;
                }
                const std::uint32_t segments = sectors[(i + 1u) % sideCount];
                auto& spoke = spokes[i];
                spoke.reserve(static_cast<std::size_t>(segments) + 1u);
                spoke.push_back(sideCenters[i]);
                const Point2& from = candidate.points[sideCenters[i]];
                for (std::uint64_t k = 1u; k < segments; ++k) {
                    if ((k & 0x3ffu) == 0u && IsCancelled(cancelled)) {
                        SetError(error, L"Patch template generation was cancelled.");
                        return false;
                    }
                    const double t = static_cast<double>(k) /
                                     static_cast<double>(segments);
                    spoke.push_back(AddPoint(candidate, Lerp(from, center, t)));
                }
                spoke.push_back(centerId);
            }

            for (std::size_t i = 0; i < sideCount; ++i) {
                if (IsCancelled(cancelled)) {
                    SetError(error, L"Patch template generation was cancelled.");
                    return false;
                }
                const std::size_t previous = (i + sideCount - 1u) % sideCount;
                const std::uint32_t width = sectors[i];
                const std::uint32_t height = sectors[(i + 1u) % sideCount];
                const std::uint64_t gridWidth = static_cast<std::uint64_t>(width) + 1u;
                const std::uint64_t gridHeight = static_cast<std::uint64_t>(height) + 1u;
                std::uint64_t gridSize = 0u;
                if (!CheckedMultiply(gridWidth, gridHeight, gridSize) ||
                    gridSize > vertexCount ||
                    gridSize > std::numeric_limits<std::size_t>::max()) {
                    SetError(error, L"A fan block grid exceeds the checked allocation budget.");
                    return false;
                }
                std::vector<std::uint32_t> grid(static_cast<std::size_t>(gridSize), UINT32_MAX);
                const auto gridOffset = [gridWidth](std::uint64_t r, std::uint64_t t) {
                    return static_cast<std::size_t>(t * gridWidth + r);
                };
                const auto put = [&](std::uint64_t r, std::uint64_t t,
                                     std::uint32_t id) -> bool {
                    std::uint32_t& slot = grid[gridOffset(r, t)];
                    if (slot != UINT32_MAX && slot != id) {
                        return false;
                    }
                    slot = id;
                    return true;
                };

                const auto& currentSide = candidate.boundarySides[i];
                const auto& previousSide = candidate.boundarySides[previous];
                const std::uint32_t previousSegments = sideSegments[previous];
                for (std::uint64_t r = 0u; r <= width; ++r) {
                    if ((r & 0x3ffu) == 0u && IsCancelled(cancelled)) {
                        SetError(error, L"Patch template generation was cancelled.");
                        return false;
                    }
                    if (!put(r, 0u, currentSide[static_cast<std::size_t>(r)]) ||
                        !put(r, height, spokes[previous][static_cast<std::size_t>(r)])) {
                        SetError(error, L"Fan block corner identities do not match.");
                        return false;
                    }
                }
                for (std::uint64_t t = 0u; t <= height; ++t) {
                    if ((t & 0x3ffu) == 0u && IsCancelled(cancelled)) {
                        SetError(error, L"Patch template generation was cancelled.");
                        return false;
                    }
                    const std::uint64_t previousOffset =
                        static_cast<std::uint64_t>(previousSegments) - t;
                    if (!put(width, t, spokes[i][static_cast<std::size_t>(t)]) ||
                        !put(0u, t, previousSide[static_cast<std::size_t>(previousOffset)])) {
                        SetError(error, L"Fan block corner identities do not match.");
                        return false;
                    }
                }

                const Point2& p00 = candidate.points[corners[i]];
                const Point2& p10 = candidate.points[sideCenters[i]];
                const Point2& p11 = candidate.points[centerId];
                const Point2& p01 = candidate.points[sideCenters[previous]];
                for (std::uint64_t t = 1u; t < height; ++t) {
                    if (IsCancelled(cancelled)) {
                        SetError(error, L"Patch template generation was cancelled.");
                        return false;
                    }
                    const double v = static_cast<double>(t) / static_cast<double>(height);
                    for (std::uint64_t r = 1u; r < width; ++r) {
                        if ((r & 0x3ffu) == 0u && IsCancelled(cancelled)) {
                            SetError(error, L"Patch template generation was cancelled.");
                            return false;
                        }
                        const double u = static_cast<double>(r) / static_cast<double>(width);
                        const std::uint32_t id = AddPoint(
                            candidate, Bilinear(p00, p10, p11, p01, u, v));
                        if (!put(r, t, id)) {
                            SetError(error, L"Fan block interior vertex identity is invalid.");
                            return false;
                        }
                    }
                }

                for (std::uint64_t t = 0u; t < height; ++t) {
                    if (IsCancelled(cancelled)) {
                        SetError(error, L"Patch template generation was cancelled.");
                        return false;
                    }
                    for (std::uint64_t r = 0u; r < width; ++r) {
                        if ((r & 0x3ffu) == 0u && IsCancelled(cancelled)) {
                            SetError(error, L"Patch template generation was cancelled.");
                            return false;
                        }
                        const std::array<std::uint32_t, 4> quad = {
                            grid[gridOffset(r, t)], grid[gridOffset(r + 1u, t)],
                            grid[gridOffset(r + 1u, t + 1u)],
                            grid[gridOffset(r, t + 1u)]};
                        if (quad[0] == UINT32_MAX || quad[1] == UINT32_MAX ||
                            quad[2] == UINT32_MAX || quad[3] == UINT32_MAX ||
                            quad[0] == quad[1] || quad[1] == quad[2] ||
                            quad[2] == quad[3] || quad[3] == quad[0] ||
                            !QuadHasPositiveArea(candidate, quad)) {
                            SetError(error, L"The fan template produced an invalid or reversed quad.");
                            return false;
                        }
                        candidate.quads.push_back(quad);
                    }
                }
            }
        }
    } catch (const std::bad_alloc&) {
        SetError(error, L"Patch template allocation failed.");
        return false;
    } catch (const std::length_error&) {
        SetError(error, L"Patch template allocation exceeds the container limit.");
        return false;
    }

    if (IsCancelled(cancelled)) {
        SetError(error, L"Patch template generation was cancelled.");
        return false;
    }
    output = std::move(candidate);
    error.clear();
    return true;
}

} // namespace qiewer::preview::optimize::detail::quadwild
