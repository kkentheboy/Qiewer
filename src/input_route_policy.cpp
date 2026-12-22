#include "input_route_policy.h"

namespace fasticc {

KeyRouteOwner ResolveKeyRoute(const KeyRouteContext& ctx, unsigned int key, bool /*controlDown*/) noexcept {
    // 1. 全局保护与输入法/文本编辑框拦截
    if (ctx.compareTransferLeaseActive) {
        return KeyRouteOwner::Ignore;
    }

    constexpr unsigned int kVkEscape = 0x1B;
    if (ctx.isTextEntryFocused) {
        if (key == kVkEscape) {
            if (ctx.editImeComposing) {
                return KeyRouteOwner::Ignore;
            }
            if (ctx.isThumbnailSearchEditFocused) {
                return KeyRouteOwner::ThumbnailBrowser;
            }
            return KeyRouteOwner::TextEntry;
        }
        return KeyRouteOwner::TextEntry;
    }

    if (ctx.contextPopupVisible && key == kVkEscape) {
        return KeyRouteOwner::ContextPopup;
    }

    // 2. 最高临时交互动作优先（Transient interactions）
    if (ctx.ocrBoxSelectionActive) {
        return KeyRouteOwner::OcrBoxSelection;
    }

    if (ctx.colorSamplerActive) {
        return KeyRouteOwner::ColorSampler;
    }
    if (ctx.ocrSplitWorkspaceActive) {
        return KeyRouteOwner::OcrWorkspace;
    }

    // 3. 主要模式优先（Major mode priority）
    if (ctx.pdfActive) {
        return KeyRouteOwner::Pdf;
    }
    if (ctx.aiElementOrPsdQuickActive) {
        return KeyRouteOwner::AiElementOrPsdQuick;
    }
    if (ctx.editWorkspaceActive) {
        return KeyRouteOwner::EditWorkspace;
    }
    // Thumbnail browsing is the active input surface above the underlying
    // Advanced/Compare viewer. Route its keys to the wall until it closes.
    if (ctx.thumbnailBrowserVisible) {
        return KeyRouteOwner::ThumbnailBrowser;
    }
    if (ctx.advanced3DActive) {
        return KeyRouteOwner::AdvancedPreview3D;
    }
    if (ctx.advanced2DActive) {
        return KeyRouteOwner::AdvancedPreview2D;
    }
    if (ctx.splitActive) {
        return KeyRouteOwner::SplitMode;
    }
    if (ctx.collageActive) {
        return KeyRouteOwner::CollageMode;
    }
    if (ctx.redactActive) {
        return KeyRouteOwner::RedactMode;
    }
    if (ctx.cropActive) {
        return KeyRouteOwner::CropMode;
    }
    if (ctx.chromaActive) {
        return KeyRouteOwner::ChromaMode;
    }
    if (ctx.sequenceActive) {
        return KeyRouteOwner::SequenceMode;
    }
    if (ctx.compressionCompareActive) {
        return KeyRouteOwner::CompressionCompareMode;
    }
    if (ctx.compareActive) {
        return KeyRouteOwner::CompareMode;
    }
    if (ctx.normalActive) {
        return KeyRouteOwner::NormalMode;
    }

    return KeyRouteOwner::Ignore;
}

EscapeActionTarget ResolveEscapeAction(const EscapeContext& ctx) noexcept {
    if (ctx.compareTransferLeaseActive) return EscapeActionTarget::None;
    if (ctx.isTextEntryFocused && ctx.editImeComposing) return EscapeActionTarget::ImeCancel;
    if (ctx.contextPopupVisible) return EscapeActionTarget::ContextPopup;
    if (ctx.ocrBoxSelectionActive) return EscapeActionTarget::OcrBoxSelection;
    if (ctx.isTextEntryFocused && ctx.isThumbnailSearchEditFocused) {
        return EscapeActionTarget::ThumbnailSearch;
    }
    // Preserve the pre-router contract: Esc in ordinary child edits only
    // returns focus to the canvas. PDF search/page edits are the sole exception
    // because their owning PDF workspace has explicit Esc semantics.
    if (ctx.isTextEntryFocused && !ctx.isPdfTextEntryFocused) {
        return EscapeActionTarget::TextEntryBlur;
    }
    if (ctx.colorSamplerActive) return EscapeActionTarget::ColorSampler;
    if (ctx.ocrSplitWorkspaceActive) return EscapeActionTarget::OcrWorkspace;
    // A focused native PDF search/page Edit retains its completed Escape.
    // With canvas/button focus, help still closes before the PDF workspace.
    if (ctx.pdfActive && ctx.isPdfTextEntryFocused && ctx.pdfSearchPanelActive)
        return EscapeActionTarget::PdfSearch;
    if (ctx.modeGuidancePopupVisible) return EscapeActionTarget::ModeGuidancePopup;
    if (ctx.rightGestureActive) return EscapeActionTarget::RightGesture;

    if (ctx.pdfActive) {
        if (ctx.pdfPageScrubActive) return EscapeActionTarget::PdfPageScrub;
        if (ctx.pdfPageSelectionActive) return EscapeActionTarget::PdfPageSelection;
        if (ctx.pdfSearchPanelActive) return EscapeActionTarget::PdfSearch;
        return EscapeActionTarget::PdfWorkspace;
    }
    if (ctx.aiElementOrPsdQuickActive) return EscapeActionTarget::QuickEditWorkspace;
    if (ctx.editWorkspaceActive) {
        // One-shot crop owns an exit transaction, not a two-step selection clear.
        // Full Editor retains its selection-first Escape behavior.
        if (ctx.editQuickCropActive) return EscapeActionTarget::EditQuickCrop;
        if (ctx.editCropHasPendingSelection) return EscapeActionTarget::EditCropSelection;
        if (ctx.editHasActiveTool) return EscapeActionTarget::EditTool;
        return EscapeActionTarget::EditWorkspace;
    }
    if (ctx.thumbnailBrowserVisible) return EscapeActionTarget::ThumbnailSearch;
    if (ctx.advancedPreviewActive) return EscapeActionTarget::AdvancedPreviewExit;
    if (ctx.advancedBrowse2DActive) return EscapeActionTarget::AdvancedBrowse2D;
    if (ctx.splitActive) return EscapeActionTarget::SplitMode;
    if (ctx.collageActive) return EscapeActionTarget::CollageMode;
    if (ctx.redactActive) return EscapeActionTarget::RedactMode;
    if (ctx.cropActive) return EscapeActionTarget::CropMode;
    if (ctx.chromaActive) {
        return ctx.chromaHasPendingAction
            ? EscapeActionTarget::ChromaPendingAction
            : EscapeActionTarget::ChromaMode;
    }
    if (ctx.compressionBusy) return EscapeActionTarget::CompressionBusy;
    if (ctx.compressionCompareActive) return EscapeActionTarget::CompressionMode;
    if (ctx.sequenceActive) return EscapeActionTarget::SequenceMode;
    if (ctx.compareActive) return EscapeActionTarget::CompareMode;
    if (ctx.overscrollActive) return EscapeActionTarget::NormalOverscroll;
    if (ctx.fullscreen) return EscapeActionTarget::Fullscreen;
    return EscapeActionTarget::None;
}

EnterActionTarget ResolveEnterAction(const EnterContext& ctx) noexcept {
    if (ctx.compareTransferLeaseActive) {
        return EnterActionTarget::None;
    }
    if (ctx.isTextEntryFocused) {
        return EnterActionTarget::TextEntry;
    }
    if (ctx.editWorkspaceActive && ctx.editCropActiveWithSelection) {
        return EnterActionTarget::EditCropConfirm;
    }
    if (ctx.splitActive) {
        return EnterActionTarget::SplitConfirm;
    }
    if (ctx.collageActive) {
        return EnterActionTarget::CollageConfirm;
    }
    if (ctx.redactActive) {
        return EnterActionTarget::RedactConfirm;
    }
    if (ctx.cropActiveWithSelection) {
        return EnterActionTarget::CropConfirm;
    }
    if (ctx.chromaActive) {
        return ctx.chromaHasPendingAction
            ? EnterActionTarget::ChromaPendingConfirm
            : EnterActionTarget::ChromaFinish;
    }
    if (ctx.thumbnailBrowserActive) {
        return ctx.thumbnailPopupExpanded
            ? EnterActionTarget::None
            : EnterActionTarget::ThumbnailBrowserOpen;
    }
    if (ctx.normalActive && ctx.normalCurrentIsPdf) {
        return EnterActionTarget::PdfDocumentOpen;
    }

    return EnterActionTarget::None;
}

DeleteActionTarget ResolveDeleteTarget(const DeleteContext& ctx) noexcept {
    if (ctx.compareTransferLeaseActive || ctx.isTextEntryFocused) {
        return DeleteActionTarget::None;
    }
    if (ctx.splitActive) {
        // Split resolves its hovered or selected line before entering this policy.
        // With no valid line target, Delete never falls through to the source.
        return ctx.splitHasBoundaryTarget
            ? DeleteActionTarget::SplitBoundary
            : DeleteActionTarget::None;
    }
    if (ctx.collageActive) {
        return ctx.collageHasSelection
            ? DeleteActionTarget::CollageSelection
            : DeleteActionTarget::None;
    }
    if (ctx.thumbnailBrowserVisible) {
        if (ctx.thumbnailHasSelection) {
            return DeleteActionTarget::ThumbnailSelection;
        }
        return DeleteActionTarget::None;
    }

    // 独立模式严格禁止穿透删除
    if (ctx.isCompareVisual || ctx.isChroma || ctx.sequenceActive ||
        ctx.editActive || ctx.pdfActive || ctx.advancedActive) {
        return DeleteActionTarget::None;
    }

    if (ctx.normalActive && ctx.normalHasValidSource && ctx.normalCanDelete) {
        return DeleteActionTarget::NormalCurrentFile;
    }

    return DeleteActionTarget::None;
}

const char* PointerInteractionOwnerName(PointerInteractionOwner owner) noexcept {
    switch (owner) {
        case PointerInteractionOwner::None: return "None";
        case PointerInteractionOwner::OcrBox: return "OcrBox";
        case PointerInteractionOwner::PdfSelection: return "PdfSelection";
        case PointerInteractionOwner::PdfPageScrub: return "PdfPageScrub";
        case PointerInteractionOwner::ThumbnailMarquee: return "ThumbnailMarquee";
        case PointerInteractionOwner::TemporaryGroupLeft: return "TemporaryGroupLeft";
        case PointerInteractionOwner::TemporaryGroupRight: return "TemporaryGroupRight";
        case PointerInteractionOwner::AdvancedPreviewOrbit: return "AdvancedPreviewOrbit";
        case PointerInteractionOwner::AdvancedPreviewLight: return "AdvancedPreviewLight";
        case PointerInteractionOwner::AdvancedPreviewPan: return "AdvancedPreviewPan";
        case PointerInteractionOwner::CompareCurtain: return "CompareCurtain";
        case PointerInteractionOwner::OcrSplitDivider: return "OcrSplitDivider";
        case PointerInteractionOwner::EditorHistoryDivider: return "EditorHistoryDivider";
        case PointerInteractionOwner::EditorAnnotationMove: return "EditorAnnotationMove";
        case PointerInteractionOwner::RedactGesture: return "RedactGesture";
        case PointerInteractionOwner::RedactRightLoop: return "RedactRightLoop";
        case PointerInteractionOwner::ComparePan: return "ComparePan";
        case PointerInteractionOwner::SequenceScrub: return "SequenceScrub";
        case PointerInteractionOwner::CropDrag: return "CropDrag";
        case PointerInteractionOwner::SplitDrag: return "SplitDrag";
        case PointerInteractionOwner::CollageDrag: return "CollageDrag";
        case PointerInteractionOwner::ViewportPan: return "ViewportPan";
        case PointerInteractionOwner::BrowseSideButton: return "BrowseSideButton";
        case PointerInteractionOwner::ThumbnailScrollbar: return "ThumbnailScrollbar";
        case PointerInteractionOwner::CompareCandidateStrip: return "CompareCandidateStrip";
    }
    return "Unknown";
}

}  // namespace fasticc
