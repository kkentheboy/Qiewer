#pragma once

#include "ai_element_model.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace qiewer::aiedit {

enum class AiNeutralSourceKind : std::uint8_t {
    EmbeddedPdf = 0,
    NativeRecovery,
};

enum class AiNeutralNodeKind : std::uint8_t {
    Unknown = 0,
    Group,
    Path,
    Text,
    Image,
    Gradient,
};

enum class AiNeutralPathVerb : std::uint8_t {
    Unknown = 0,
    MoveTo,
    LineTo,
    BezierTo,
};

struct AiNeutralPathPoint {
    AiNeutralPathVerb verb = AiNeutralPathVerb::Unknown;
    double x = 0.0;
    double y = 0.0;
    bool closesContour = false;
};

struct AiNeutralAffineTransform {
    double a = 1.0;
    double b = 0.0;
    double c = 0.0;
    double d = 1.0;
    double e = 0.0;
    double f = 0.0;
};

struct AiNeutralPathGeometry {
    std::vector<AiNeutralPathPoint> points;
    bool Empty() const noexcept { return points.empty(); }
};

struct AiNeutralTextRun {
    std::wstring text;
    float fontSize = 0.0f;
    int renderMode = -1;
};

struct AiNeutralPaintStyle {
    bool fillEnabled = false;
    bool strokeEnabled = false;
    AiColorRgba8 fillColor{};
    AiColorRgba8 strokeColor{};
    float strokeWidth = 0.0f;
    int fillMode = 0;
    bool gradient = false;
};

struct AiNeutralClipMask {
    std::wstring clipKey;
    std::wstring maskKey;
    bool detectionAvailable = false;
    bool knownUnsupported = false;
};

struct AiNeutralImageResource {
    std::wstring key;
    bool embeddedPixelsMaterialized = false;
};

struct AiNeutralProvenance {
    AiNeutralSourceKind source = AiNeutralSourceKind::EmbeddedPdf;
    std::uint32_t pageIndex = 0;
    std::uint64_t backendObjectId = 0;
    std::uint64_t paintOrder = 0;
    std::vector<std::uint64_t> collapsedAncestorIds;
    std::vector<std::uint64_t> contributingObjectIds;
};

struct AiNeutralNode {
    std::uint64_t id = 0;
    AiNeutralNodeKind kind = AiNeutralNodeKind::Unknown;
    std::wstring name;
    AiRectF bounds{};
    bool visible = true;
    AiNeutralAffineTransform objectToPage{};
    AiNeutralPathGeometry path{};
    std::vector<AiNeutralTextRun> textRuns;
    AiNeutralPaintStyle style{};
    AiNeutralClipMask clipMask{};
    AiNeutralImageResource image{};
    AiNeutralProvenance provenance{};
    bool localRasterFallback = false;
    std::wstring fallbackReason;
    std::vector<AiNeutralNode> children;
};

struct AiNeutralPageStats {
    std::size_t sourceObjectCount = 0;
    std::size_t normalizedObjectCount = 0;
    std::size_t removedEmptyGroupCount = 0;
    std::size_t mergedDuplicatePathCount = 0;
    std::size_t localFallbackCount = 0;
};

struct AiNeutralPage {
    std::uint32_t pageIndex = 0;
    float widthPoints = 0.0f;
    float heightPoints = 0.0f;
    AiRectF artboardBounds{};
    std::vector<AiNeutralNode> roots;
    AiNeutralPageStats stats{};
};

struct AiNeutralDocument {
    std::wstring sourcePath;
    std::vector<AiNeutralPage> pages;
};

} // namespace qiewer::aiedit
