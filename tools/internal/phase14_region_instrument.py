from pathlib import Path


def once(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    if count != 1:
        raise SystemExit(f"{label}: expected 1 anchor, got {count}")
    return text.replace(old, new, 1)


mp = Path("src/main.cpp")
m = mp.read_text(encoding="utf-8")
old = """        if (!advancedPreviewHost_.SurfaceReady()) return;
        if (!PreviewSurfacePresentationActiveOrPending()) {
            advancedPreviewHost_.SetParentOverlayOcclusions({});
            return;
        }
"""
new = """        fasticc::AppendDiagnosticLog(L\"REGDBG\",
            L\"sync-entry surfaceReady=\" + std::to_wstring(advancedPreviewHost_.SurfaceReady()) +
            L\" browse=\" + std::to_wstring(advancedPreviewHost_.Browse2DActive()) +
            L\" surfaceVisible=\" + std::to_wstring(advancedPreviewHost_.SurfaceVisible()) +
            L\" nav=\" + std::to_wstring(navigationProcessFeedbackActive_));
        if (!advancedPreviewHost_.SurfaceReady()) return;
        const bool regionPresentationActive = PreviewSurfacePresentationActiveOrPending();
        fasticc::AppendDiagnosticLog(L\"REGDBG\",
            L\"sync-present=\" + std::to_wstring(regionPresentationActive) +
            L\" browse=\" + std::to_wstring(advancedPreviewHost_.Browse2DActive()) +
            L\" surfaceVisible=\" + std::to_wstring(advancedPreviewHost_.SurfaceVisible()) +
            L\" nav=\" + std::to_wstring(navigationProcessFeedbackActive_) +
            L\" meta=\" + std::to_wstring(currentImageInfoHitRect_.left) + L\",\" +
                std::to_wstring(currentImageInfoHitRect_.top) + L\",\" +
                std::to_wstring(currentImageInfoHitRect_.right) + L\",\" +
                std::to_wstring(currentImageInfoHitRect_.bottom) +
            L\" badge=\" + std::to_wstring(currentImageFormatBadgeRect_.left) + L\",\" +
                std::to_wstring(currentImageFormatBadgeRect_.top) + L\",\" +
                std::to_wstring(currentImageFormatBadgeRect_.right) + L\",\" +
                std::to_wstring(currentImageFormatBadgeRect_.bottom));
        if (!regionPresentationActive) {
            advancedPreviewHost_.SetParentOverlayOcclusions({});
            return;
        }
"""
m = once(m, old, new, "main presentation diagnostic")
old2 = """        advancedPreviewHost_.SetParentOverlayOcclusions(occlusions);
    }

    void RevealToolbarForAdvancedPreview() {"""
new2 = """        fasticc::AppendDiagnosticLog(L\"REGDBG\",
            L\"sync-apply holes=\" + std::to_wstring(occlusions.size()) +
            L\" metadataEligible=\" + std::to_wstring(metadataEligible));
        advancedPreviewHost_.SetParentOverlayOcclusions(occlusions);
    }

    void RevealToolbarForAdvancedPreview() {"""
m = once(m, old2, new2, "main hole-count diagnostic")
old_draw = """    void DrawCurrentImageInfo(const D2D1_RECT_F&) {
        currentImageInfoHitRect_ = D2D1::RectF();
"""
new_draw = """    void DrawCurrentImageInfo(const D2D1_RECT_F&) {
        fasticc::AppendDiagnosticLog(L\"REGDBG\",
            L\"draw-info currentImage=\" + std::to_wstring(currentImage_ ? 1 : 0) +
            L\" surfaceReady=\" + std::to_wstring(advancedPreviewHost_.SurfaceReady()) +
            L\" browse=\" + std::to_wstring(advancedPreviewHost_.Browse2DActive()) +
            L\" surfaceVisible=\" + std::to_wstring(advancedPreviewHost_.SurfaceVisible()) +
            L\" nav=\" + std::to_wstring(navigationProcessFeedbackActive_) +
            L\" lastMeta=\" + std::to_wstring(lastMetadataHudText_.empty() ? 0 : 1));
        currentImageInfoHitRect_ = D2D1::RectF();
"""
m = once(m, old_draw, new_draw, "DrawCurrentImageInfo entry diagnostic")
old_band = """    void DrawNavigationMetadataBand(const D2D1_RECT_F& backgroundRect) {
"""
new_band = """    void DrawNavigationMetadataBand(const D2D1_RECT_F& backgroundRect) {
        fasticc::AppendDiagnosticLog(L\"REGDBG\",
            L\"draw-band active=\" + std::to_wstring(navigationProcessFeedbackActive_) +
            L\" surfaceReady=\" + std::to_wstring(advancedPreviewHost_.SurfaceReady()) +
            L\" browse=\" + std::to_wstring(advancedPreviewHost_.Browse2DActive()) +
            L\" surfaceVisible=\" + std::to_wstring(advancedPreviewHost_.SurfaceVisible()) +
            L\" rect=\" + std::to_wstring(backgroundRect.left) + L\",\" +
                std::to_wstring(backgroundRect.top) + L\",\" +
                std::to_wstring(backgroundRect.right) + L\",\" +
                std::to_wstring(backgroundRect.bottom));
"""
m = once(m, old_band, new_band, "DrawNavigationMetadataBand entry diagnostic")
mp.write_text(m, encoding="utf-8")

cp = Path("src/advanced_preview_host.cpp")
c = cp.read_text(encoding="utf-8")
c = once(c, '#include "advanced_preview_host.h"\n', '#include "advanced_preview_host.h"\n#include "diagnostics.h"\n', "host diagnostics include")
old3 = """    if (effective.empty()) {
        ResetAppliedParentOverlayOcclusion();
        return;
    }

    const LONG surfaceWidth = client.right - client.left;"""
new3 = """    fasticc::AppendDiagnosticLog(L\"REGDBG\",
        L\"host-region requested=\" + std::to_wstring(parentOverlayRequested_.size()) +
        L\" effective=\" + std::to_wstring(effective.size()) +
        L\" child=\" + std::to_wstring(client.left) + L\",\" + std::to_wstring(client.top) + L\",\" +
            std::to_wstring(client.right) + L\",\" + std::to_wstring(client.bottom) +
        L\" origin=\" + std::to_wstring(surfaceOrigin.x) + L\",\" + std::to_wstring(surfaceOrigin.y));
    if (effective.empty()) {
        ResetAppliedParentOverlayOcclusion();
        return;
    }

    const LONG surfaceWidth = client.right - client.left;"""
c = once(c, old3, new3, "host effective diagnostic")
old4 = """    if (SetWindowRgn(surface_, visible, TRUE) == 0) {
        DeleteObject(visible);
        return;
    }
    parentOverlayApplied_ = std::move(effective);"""
new4 = """    if (SetWindowRgn(surface_, visible, TRUE) == 0) {
        DeleteObject(visible);
        fasticc::AppendDiagnosticLog(L\"REGDBG\", L\"SetWindowRgn=FAIL\");
        return;
    }
    HRGN regionProbe = CreateRectRgn(0, 0, 0, 0);
    if (regionProbe) {
        const int regionType = GetWindowRgn(surface_, regionProbe);
        RECT regionBox{};
        const int boxType = GetRgnBox(regionProbe, &regionBox);
        std::wstring regionMessage = L\"SetWindowRgn=PASS type=\" + std::to_wstring(regionType) +
            L\" boxType=\" + std::to_wstring(boxType) + L\" box=\" +
            std::to_wstring(regionBox.left) + L\",\" + std::to_wstring(regionBox.top) + L\",\" +
            std::to_wstring(regionBox.right) + L\",\" + std::to_wstring(regionBox.bottom);
        for (std::size_t i = 0; i < effective.size(); ++i) {
            const LONG cx = (effective[i].rect.left + effective[i].rect.right) / 2;
            const LONG cy = (effective[i].rect.top + effective[i].rect.bottom) / 2;
            regionMessage += L\" hole\" + std::to_wstring(i) + L\"=\" +
                std::to_wstring(effective[i].rect.left) + L\",\" + std::to_wstring(effective[i].rect.top) + L\",\" +
                std::to_wstring(effective[i].rect.right) + L\",\" + std::to_wstring(effective[i].rect.bottom) +
                L\" centerInVisible=\" + std::to_wstring(PtInRegion(regionProbe, cx, cy));
        }
        fasticc::AppendDiagnosticLog(L\"REGDBG\", regionMessage);
        DeleteObject(regionProbe);
    }
    parentOverlayApplied_ = std::move(effective);"""
c = once(c, old4, new4, "host applied-region diagnostic")
cp.write_text(c, encoding="utf-8")
