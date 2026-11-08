#pragma once

#include <d2d1.h>
#include <dwrite.h>

#include <functional>

namespace fasticc {

struct EditorInspectorLayout;
enum class EditorCardId : unsigned char;

// AcquireBrush transfers one COM reference. The caller retains the render
// target, text formats and brush cache.
void DrawEditorInspectorCards(
    ID2D1RenderTarget& target, IDWriteTextFormat& textFormat,
    IDWriteTextFormat& hintFormat,
    const EditorInspectorLayout& layout, float cornerRadius, EditorCardId resetFeedback,
    const std::function<ID2D1SolidColorBrush*(const D2D1_COLOR_F&)>& acquireBrush);

}  // namespace fasticc
