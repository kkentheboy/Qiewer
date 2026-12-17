#include "editor_inspector_paint.h"

#include "toolbar_layout.h"
#include "ui_theme.h"

#include <wrl/client.h>
#include <cwchar>
#include <algorithm>

namespace fasticc {

void DrawEditorInspectorCards(
    ID2D1RenderTarget& target, IDWriteTextFormat& textFormat,
    IDWriteTextFormat& hintFormat,
    const EditorInspectorLayout& layout, float cornerRadius, EditorCardId resetFeedback,
    const std::function<ID2D1SolidColorBrush*(const D2D1_COLOR_F&)>& acquireBrush) {
    const auto rect = [](const ToolbarRectF& bounds) {
        return D2D1::RectF(bounds.left, bounds.top, bounds.right, bounds.bottom);
    };
    const auto clip = rect(layout.clip);
    if (clip.right <= clip.left || clip.bottom <= clip.top) return;

    const auto brush = [&acquireBrush](const D2D1_COLOR_F& color) {
        Microsoft::WRL::ComPtr<ID2D1SolidColorBrush> result;
        result.Attach(acquireBrush(color));
        return result;
    };
    target.PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
    for (const auto& card : layout.cards) {
        const auto bounds = rect(card.bounds);
        if (bounds.bottom <= clip.top || bounds.top >= clip.bottom) continue;

        const auto fill = brush(D2D1::ColorF(1.0f, 1.0f, 1.0f));
        const auto border = brush(D2D1::ColorF(fasticc::UiPalette::kDivider.Rf(), fasticc::UiPalette::kDivider.Gf(), fasticc::UiPalette::kDivider.Bf(), 1.0f));
        const auto title = brush(D2D1::ColorF(fasticc::UiPalette::kTextPrimary.Rf(), fasticc::UiPalette::kTextPrimary.Gf(), fasticc::UiPalette::kTextPrimary.Bf(), 1.0f));
        const auto divider = brush(D2D1::ColorF(fasticc::UiPalette::kDivider.Rf(), fasticc::UiPalette::kDivider.Gf(), fasticc::UiPalette::kDivider.Bf(), 1.0f));
        const auto rounded = D2D1::RoundedRect(bounds, cornerRadius, cornerRadius);
        if (fill) target.FillRoundedRectangle(rounded, fill.Get());
        if (border) target.DrawRoundedRectangle(rounded, border.Get(), 1.0f);
        if (!title) continue;

        const auto titleRect = rect(card.titleText);
        auto headingRect = titleRect;
        const float hintWidth = card.canReset ? std::min(
            std::max(0.0f, titleRect.right - titleRect.left) * 0.45f,
            hintFormat.GetFontSize() * 4.8f) : 0.0f;
        if (card.inlineBrushSize) {
            // Keep the reset affordance in the title column, below the label,
            // instead of competing with the draggable track and numeric edit.
            headingRect.bottom = (titleRect.top + titleRect.bottom) * 0.5f;
        } else if (card.canReset) {
            headingRect.right = std::max(headingRect.left,
                titleRect.right - hintWidth - hintFormat.GetFontSize() * 0.5f);
        }
        target.DrawTextW(card.title, static_cast<UINT32>(std::wcslen(card.title)),
            &textFormat, headingRect, title.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        if (card.canReset) {
            const auto previousAlignment = hintFormat.GetTextAlignment();
            const auto previousParagraph = hintFormat.GetParagraphAlignment();
            hintFormat.SetTextAlignment(card.inlineBrushSize ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_TRAILING);
            hintFormat.SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            // Keep the smaller reset hint readable against the white card.
            const bool reset = card.id == resetFeedback;
            const auto hint = brush(reset ? D2D1::ColorF(41.0f / 255.0f, 110.0f / 255.0f, 77.0f / 255.0f)
                : D2D1::ColorF(fasticc::UiPalette::kTextMuted.Rf(), fasticc::UiPalette::kTextMuted.Gf(), fasticc::UiPalette::kTextMuted.Bf(), 1.0f));
            if (hint) {
                const wchar_t* resetHint = reset ? L"✓ 已重置" : L"双击重置";
                // Reserve only the helper's own column; the title is painted
                // separately above so neither string can overlap the other.
                auto hintRect = titleRect;
                if (card.inlineBrushSize) hintRect.top = headingRect.bottom;
                else hintRect.left = hintRect.right - hintWidth;
                target.DrawTextW(resetHint, static_cast<UINT32>(std::wcslen(resetHint)),
                    &hintFormat, hintRect, hint.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
            hintFormat.SetTextAlignment(previousAlignment);
            hintFormat.SetParagraphAlignment(previousParagraph);
        }
        if (divider && !card.inlineBrushSize) {
            target.DrawLine(D2D1::Point2F(card.divider.left, card.divider.top),
                D2D1::Point2F(card.divider.right, card.divider.top), divider.Get(), 1.0f);
        }
    }
    if (!layout.actions.empty()) {
        const auto& groupColor = UiPalette::kGroupBg;
        const auto segBgBrush = brush(D2D1::ColorF(groupColor.Rf(), groupColor.Gf(), groupColor.Bf()));
        if (segBgBrush) {
            const float pad = std::max(2.0f, cornerRadius * 0.35f);
            const float segRadius = std::max(4.0f, cornerRadius - 1.0f);
            auto paintGroup = [&](std::initializer_list<EditorInspectorActionId> ids) {
                bool any = false;
                D2D1_RECT_F group{};
                for (const auto& action : layout.actions) {
                    if (!action.visible) continue;
                    bool match = false;
                    for (const auto id : ids) {
                        if (action.id == id) { match = true; break; }
                    }
                    if (!match) continue;
                    if (!any) {
                        group = rect(action.bounds);
                        any = true;
                    } else {
                        group.left = std::min(group.left, action.bounds.left);
                        group.top = std::min(group.top, action.bounds.top);
                        group.right = std::max(group.right, action.bounds.right);
                        group.bottom = std::max(group.bottom, action.bounds.bottom);
                    }
                }
                if (any && group.bottom > clip.top && group.top < clip.bottom) {
                    group.left -= pad;
                    group.top -= pad * 0.8f;
                    group.right += pad;
                    group.bottom += pad * 0.8f;
                    target.FillRoundedRectangle(D2D1::RoundedRect(group, segRadius, segRadius), segBgBrush.Get());
                }
            };
            paintGroup({EditorInspectorActionId::MaskGlobal, EditorInspectorActionId::MaskLocal});
            paintGroup({EditorInspectorActionId::MaskBackgroundTransparent, EditorInspectorActionId::MaskBackgroundColor});
            paintGroup({EditorInspectorActionId::AnnotationBrush, EditorInspectorActionId::AnnotationRect,
                EditorInspectorActionId::AnnotationLasso, EditorInspectorActionId::AnnotationEraser});
            paintGroup({EditorInspectorActionId::TransformTabCrop, EditorInspectorActionId::TransformTabFixedSize,
                EditorInspectorActionId::TransformTabExpand});
        }
    }
    if (!layout.fieldLabels.empty()) {
        const auto labelBrush = brush(D2D1::ColorF(fasticc::UiPalette::kTextSecondary.Rf(), fasticc::UiPalette::kTextSecondary.Gf(), fasticc::UiPalette::kTextSecondary.Bf(), 1.0f));
        if (labelBrush) {
            const auto prevAlignment = hintFormat.GetTextAlignment();
            const auto prevParagraph = hintFormat.GetParagraphAlignment();
            hintFormat.SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            hintFormat.SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            for (const auto& label : layout.fieldLabels) {
                if (!label.visible || !label.text || !*label.text) continue;
                const auto labelRect = rect(label.bounds);
                if (labelRect.bottom <= clip.top || labelRect.top >= clip.bottom) continue;
                const auto previousLabelAlignment = hintFormat.GetTextAlignment();
                hintFormat.SetTextAlignment(label.sectionHeading
                    ? DWRITE_TEXT_ALIGNMENT_LEADING : DWRITE_TEXT_ALIGNMENT_CENTER);
                target.DrawTextW(label.text, static_cast<UINT32>(std::wcslen(label.text)),
                    &hintFormat, labelRect, labelBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
                hintFormat.SetTextAlignment(previousLabelAlignment);
            }
            hintFormat.SetTextAlignment(prevAlignment);
            hintFormat.SetParagraphAlignment(prevParagraph);
        }
    }
    // Text-only rows share the existing Inspector card paint and clip. Use
    // the standard text format; numeric emphasis comes from spacing and alignment.
    Microsoft::WRL::ComPtr<IDWriteFactory> factory;
    const auto valueBrush = brush(D2D1::ColorF(fasticc::UiPalette::kTextPrimary.Rf(), fasticc::UiPalette::kTextPrimary.Gf(), fasticc::UiPalette::kTextPrimary.Bf(), 1.0f));
    const auto dimensionLabelBrush = brush(D2D1::ColorF(UiPalette::kTextSecondary.Rf(), UiPalette::kTextSecondary.Gf(), UiPalette::kTextSecondary.Bf(), 1.0f));
    const auto previousAlignment = textFormat.GetTextAlignment();
    const auto previousParagraph = textFormat.GetParagraphAlignment();
    textFormat.SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
    textFormat.SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
    for (const auto& action : layout.actions) {
        if (!action.visible || action.readOnlyLabel.empty() || !valueBrush) continue;
        auto labelRect = rect(action.bounds);
        auto valueRect = labelRect;
        // Reserve the same three-character label column on both rows.
        const float available = std::max(0.0f, labelRect.right - labelRect.left);
        const float labelWidth = std::min(available * 0.32f, textFormat.GetFontSize() * 3.25f);
        labelRect.right = labelRect.left + labelWidth;
        valueRect.left = labelRect.right;
        textFormat.SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        target.DrawTextW(action.readOnlyLabel.c_str(), static_cast<UINT32>(action.readOnlyLabel.size()),
            &textFormat, labelRect, dimensionLabelBrush ? dimensionLabelBrush.Get() : valueBrush.Get(),
            D2D1_DRAW_TEXT_OPTIONS_CLIP);
        const float width = valueRect.right - valueRect.left;
        const float height = valueRect.bottom - valueRect.top;
        if (width <= 0.0f || height <= 0.0f) continue;
        if (!factory) {
            DWriteCreateFactory(DWRITE_FACTORY_TYPE_SHARED, __uuidof(IDWriteFactory),
                reinterpret_cast<IUnknown**>(factory.GetAddressOf()));
        }
        Microsoft::WRL::ComPtr<IDWriteTextLayout> textLayout;
        const UINT32 length = static_cast<UINT32>(action.readOnlyValue.size());
        if (factory && SUCCEEDED(factory->CreateTextLayout(action.readOnlyValue.c_str(), length,
                &textFormat, width, height, &textLayout)) && textLayout) {
            textLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            textLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            textLayout->SetFontWeight(DWRITE_FONT_WEIGHT_NORMAL, {0u, length});
            // Dimensions and DPI use the regular numeric role.
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED(textLayout->GetMetrics(&metrics)) && metrics.widthIncludingTrailingWhitespace > width) {
                // Allow compact numerical values in the narrowest supported
                // side panel, without using the smaller hint font.
                const float fontSize = textFormat.GetFontSize();
                const float fittedSize = std::max(fontSize * 0.85f,
                    fontSize * width / metrics.widthIncludingTrailingWhitespace);
                textLayout->SetFontSize(fittedSize, {0u, length});
            }
            target.DrawTextLayout(D2D1::Point2F(valueRect.left, valueRect.top),
                textLayout.Get(), valueBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        } else {
            textFormat.SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            target.DrawTextW(action.readOnlyValue.c_str(), length, &textFormat, valueRect,
                valueBrush.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
        }
    }
    textFormat.SetTextAlignment(previousAlignment);
    textFormat.SetParagraphAlignment(previousParagraph);
    target.PopAxisAlignedClip();
}

}  // namespace fasticc
