#pragma once

#include <cstdint>
#include <cmath>
#include <string>
#include <vector>

namespace qiewer::aiedit {

enum class AiElementType : std::uint8_t {
    Unknown = 0,
    Group,
    Path,
    Text,
    Image,
    Shading,
};

struct AiRectF {
    float left = 0.0f;
    float bottom = 0.0f;
    float right = 0.0f;
    float top = 0.0f;
    bool Valid() const noexcept { return right > left && top > bottom; }
};

struct AiColorRgba8 {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 255;
    bool valid = false;
};

struct AiElementAdjustment {
    float exposure = 0.0f;   // stops, [-2, 2]
    float contrast = 0.0f;   // [-1, 1]
    float saturation = 1.0f; // [0, 2]
    float hueDegrees = 0.0f; // [-180, 180]
    float opacity = 1.0f;    // [0, 1]

    bool IsIdentity() const noexcept {
        return std::fabs(exposure) < 0.0001f && std::fabs(contrast) < 0.0001f &&
            std::fabs(saturation - 1.0f) < 0.0001f && std::fabs(hueDegrees) < 0.0001f &&
            std::fabs(opacity - 1.0f) < 0.0001f;
    }
};

struct AiElementSnapshot {
    std::uint64_t id = 0;
    std::uint64_t parentId = 0;
    AiElementType type = AiElementType::Unknown;
    AiRectF bounds{};
    std::wstring name;
    std::uint32_t depth = 0;
    std::uint64_t paintOrder = 0;
    bool visible = true;
    bool hasChildren = false;
    AiColorRgba8 fillColor{};
    AiColorRgba8 originalFillColor{};
    AiElementAdjustment adjustment{};
};

struct AiPageSnapshot {
    std::uint32_t pageIndex = 0;
    float widthPoints = 0.0f;
    float heightPoints = 0.0f;
    // PDF page coordinates of the original Illustrator artboard.  Do not assume
    // that every PDF-compatible AI starts at (0, 0): CropBox/MediaBox can carry
    // a non-zero origin and artwork may legitimately live outside this box.
    AiRectF artboardBounds{};
    // Fast pre-index artwork hint. Native Illustrator private-data recovery can
    // know this bound before PDFium walks the element tree, so an AI whose art
    // lives outside the artboard does not spend its first visible frame looking
    // like an empty page. The indexed element tree remains authoritative later.
    AiRectF initialArtworkBounds{};
    std::vector<AiElementSnapshot> elements;
};

struct AiDocumentSnapshot {
    std::wstring path;
    std::wstring runtimePath;
    bool supportsIsolation = false;
    bool supportsFillColorEditing = false;
    bool supportsTransform = false;
    std::vector<AiPageSnapshot> pages;
};

struct AiBitmap {
    std::uint32_t width = 0;
    std::uint32_t height = 0;
    std::vector<std::uint8_t> bgra;
    bool Empty() const noexcept { return width == 0 || height == 0 || bgra.empty(); }
};

const wchar_t* AiElementTypeLabel(AiElementType type) noexcept;

} // namespace qiewer::aiedit
