from pathlib import Path


def once(text: str, old: str, new: str, label: str) -> str:
    count = text.count(old)
    if count != 1:
        raise SystemExit(f"{label}: expected 1 anchor, got {count}")
    return text.replace(old, new, 1)


hp = Path("src/advanced_preview_host.h")
h = hp.read_text(encoding="utf-8")
h = once(
    h,
    "    struct Completion {\n",
    "    struct ParentOverlayOcclusion {\n"
    "        RECT rect{};\n"
    "        int cornerRadiusPx = 0;\n"
    "    };\n\n"
    "    struct Completion {\n",
    "header occlusion struct",
)
old_comment = """    // The D3D swap-chain is a child HWND. Parent-painted floating toolbar chrome
    // would otherwise be clipped by that child even when toolbar button HWNDs are
    // above it. Exclude the toolbar footprint from the child region so the parent
    // can paint the panel/snapshot atomically over 3D/HDR content.
    void SetParentOverlayOcclusion(const RECT* parentRect, int cornerRadiusPx = 0);"""
new_comment = """    // The D3D swap-chain is a child HWND. Parent-painted chrome/HUD would otherwise
    // be hidden behind that child even when child-HWND controls are ordered above it.
    // Exclude all parent-painted overlay footprints from the child region so parent
    // D2D and child D3D compose into one visible surface.
    void SetParentOverlayOcclusions(const std::vector<ParentOverlayOcclusion>& parentOverlays);
    void SetParentOverlayOcclusion(const RECT* parentRect, int cornerRadiusPx = 0);"""
h = once(h, old_comment, new_comment, "header occlusion API")
old_state = """    // Keep the requested hole in owner-client coordinates. The applied window
    // region is surface-local and must be rebuilt whenever the D3D child moves
    // or resizes; otherwise SetWindowRgn keeps clipping against stale geometry.
    RECT parentOverlayRequestedRect_{};
    int parentOverlayRequestedRadiusPx_ = 0;
    bool parentOverlayRequested_ = false;
    RECT parentOverlayOcclusion_{};
    int parentOverlayOcclusionRadiusPx_ = 0;
    LONG parentOverlaySurfaceWidth_ = 0;
    LONG parentOverlaySurfaceHeight_ = 0;
    bool parentOverlayOcclusionActive_ = false;"""
new_state = """    // Keep requested holes in owner-client coordinates. Applied holes are
    // surface-local and are rebuilt whenever the D3D child moves or resizes.
    std::vector<ParentOverlayOcclusion> parentOverlayRequested_;
    std::vector<ParentOverlayOcclusion> parentOverlayApplied_;
    LONG parentOverlaySurfaceWidth_ = 0;
    LONG parentOverlaySurfaceHeight_ = 0;
    bool parentOverlayOcclusionActive_ = false;"""
h = once(h, old_state, new_state, "header occlusion state")
hp.write_text(h, encoding="utf-8")

cp = Path("src/advanced_preview_host.cpp")
c = cp.read_text(encoding="utf-8")
old_shutdown = """    parentOverlayRequestedRect_ = RECT{};
    parentOverlayRequestedRadiusPx_ = 0;
    parentOverlayRequested_ = false;
    parentOverlayOcclusion_ = RECT{};
    parentOverlayOcclusionRadiusPx_ = 0;
    parentOverlaySurfaceWidth_ = 0;
    parentOverlaySurfaceHeight_ = 0;
    parentOverlayOcclusionActive_ = false;"""
new_shutdown = """    parentOverlayRequested_.clear();
    parentOverlayApplied_.clear();
    parentOverlaySurfaceWidth_ = 0;
    parentOverlaySurfaceHeight_ = 0;
    parentOverlayOcclusionActive_ = false;"""
c = once(c, old_shutdown, new_shutdown, "host shutdown state")
block_start = c.find("void AdvancedPreviewHost::ResetAppliedParentOverlayOcclusion()")
block_end = c.find("void AdvancedPreviewHost::RefreshSurfaceVisibility()", block_start)
if block_start < 0 or block_end < 0:
    raise SystemExit("host occlusion implementation boundaries missing")
new_block = r'''void AdvancedPreviewHost::ResetAppliedParentOverlayOcclusion() {
    if (parentOverlayOcclusionActive_ && surface_ && IsWindow(surface_)) {
        SetWindowRgn(surface_, nullptr, TRUE);
    }
    parentOverlayOcclusionActive_ = false;
    parentOverlayApplied_.clear();
    parentOverlaySurfaceWidth_ = 0;
    parentOverlaySurfaceHeight_ = 0;
}

void AdvancedPreviewHost::ApplyParentOverlayOcclusion() {
    if (!surfaceReady_ || !surface_ || !IsWindow(surface_)) return;
    if (parentOverlayRequested_.empty()) {
        ResetAppliedParentOverlayOcclusion();
        return;
    }

    RECT surfaceScreen{};
    if (!GetWindowRect(surface_, &surfaceScreen)) {
        ResetAppliedParentOverlayOcclusion();
        return;
    }
    POINT surfaceOrigin{surfaceScreen.left, surfaceScreen.top};
    if (!ScreenToClient(owner_, &surfaceOrigin)) {
        ResetAppliedParentOverlayOcclusion();
        return;
    }

    RECT client{};
    if (!GetClientRect(surface_, &client)) {
        ResetAppliedParentOverlayOcclusion();
        return;
    }

    std::vector<ParentOverlayOcclusion> effective;
    effective.reserve(parentOverlayRequested_.size());
    for (const ParentOverlayOcclusion& requested : parentOverlayRequested_) {
        RECT cut{
            requested.rect.left - surfaceOrigin.x,
            requested.rect.top - surfaceOrigin.y,
            requested.rect.right - surfaceOrigin.x,
            requested.rect.bottom - surfaceOrigin.y};
        RECT clipped{};
        if (!IntersectRect(&clipped, &client, &cut) ||
            clipped.right <= clipped.left || clipped.bottom <= clipped.top) continue;
        effective.push_back(ParentOverlayOcclusion{cut, std::max(0, requested.cornerRadiusPx)});
    }
    if (effective.empty()) {
        ResetAppliedParentOverlayOcclusion();
        return;
    }

    const LONG surfaceWidth = client.right - client.left;
    const LONG surfaceHeight = client.bottom - client.top;
    bool sameApplied = parentOverlayOcclusionActive_ &&
        parentOverlaySurfaceWidth_ == surfaceWidth && parentOverlaySurfaceHeight_ == surfaceHeight &&
        parentOverlayApplied_.size() == effective.size();
    if (sameApplied) {
        for (std::size_t i = 0; i < effective.size(); ++i) {
            if (!EqualRect(&parentOverlayApplied_[i].rect, &effective[i].rect) ||
                parentOverlayApplied_[i].cornerRadiusPx != effective[i].cornerRadiusPx) {
                sameApplied = false;
                break;
            }
        }
    }
    if (sameApplied) return;

    HRGN visible = CreateRectRgn(client.left, client.top, client.right, client.bottom);
    if (!visible) return;
    for (const ParentOverlayOcclusion& overlay : effective) {
        const int radius = overlay.cornerRadiusPx;
        HRGN hole = radius > 0
            ? CreateRoundRectRgn(overlay.rect.left, overlay.rect.top, overlay.rect.right, overlay.rect.bottom,
                                 radius * 2, radius * 2)
            : CreateRectRgn(overlay.rect.left, overlay.rect.top, overlay.rect.right, overlay.rect.bottom);
        if (!hole) {
            DeleteObject(visible);
            return;
        }
        const int combined = CombineRgn(visible, visible, hole, RGN_DIFF);
        DeleteObject(hole);
        if (combined == ERROR) {
            DeleteObject(visible);
            return;
        }
    }
    if (SetWindowRgn(surface_, visible, TRUE) == 0) {
        DeleteObject(visible);
        return;
    }
    parentOverlayApplied_ = std::move(effective);
    parentOverlaySurfaceWidth_ = surfaceWidth;
    parentOverlaySurfaceHeight_ = surfaceHeight;
    parentOverlayOcclusionActive_ = true;
}

void AdvancedPreviewHost::SetParentOverlayOcclusions(
    const std::vector<ParentOverlayOcclusion>& parentOverlays) {
    parentOverlayRequested_.clear();
    parentOverlayRequested_.reserve(parentOverlays.size());
    for (const ParentOverlayOcclusion& overlay : parentOverlays) {
        if (overlay.rect.right <= overlay.rect.left || overlay.rect.bottom <= overlay.rect.top) continue;
        parentOverlayRequested_.push_back(
            ParentOverlayOcclusion{overlay.rect, std::max(0, overlay.cornerRadiusPx)});
    }
    ApplyParentOverlayOcclusion();
}

void AdvancedPreviewHost::SetParentOverlayOcclusion(const RECT* parentRect, int cornerRadiusPx) {
    if (!parentRect || parentRect->right <= parentRect->left || parentRect->bottom <= parentRect->top) {
        SetParentOverlayOcclusions({});
        return;
    }
    SetParentOverlayOcclusions({ParentOverlayOcclusion{*parentRect, std::max(0, cornerRadiusPx)}});
}

'''
c = c[:block_start] + new_block + c[block_end:]
cp.write_text(c, encoding="utf-8")

mp = Path("src/main.cpp")
m = mp.read_text(encoding="utf-8")
m = once(
    m,
    "    D2D1_RECT_F currentImageInfoHitRect_{};",
    "    D2D1_RECT_F currentImageInfoHitRect_{};\n    D2D1_RECT_F currentImageFormatBadgeRect_{};",
    "metadata format-badge rect member",
)
sync_start = m.find("    void SyncAdvancedPreviewToolbarOcclusion() {")
sync_end = m.find("    void RevealToolbarForAdvancedPreview() {", sync_start)
if sync_start < 0 or sync_end < 0:
    raise SystemExit("SyncAdvancedPreviewToolbarOcclusion boundaries missing")
new_sync = r'''    void SyncAdvancedPreviewToolbarOcclusion() {
        if (!advancedPreviewHost_.SurfaceReady()) return;
        if (!PreviewSurfacePresentationActiveOrPending()) {
            advancedPreviewHost_.SetParentOverlayOcclusions({});
            return;
        }

        RECT client{};
        GetClientRect(hwnd_, &client);
        std::vector<fasticc::AdvancedPreviewHost::ParentOverlayOcclusion> occlusions;
        const auto appendOcclusion = [&](const D2D1_RECT_F& rect, int cornerRadiusPx) {
            if (rect.right <= rect.left || rect.bottom <= rect.top) return;
            RECT cut{
                static_cast<LONG>(std::floor(rect.left)),
                static_cast<LONG>(std::floor(rect.top)),
                static_cast<LONG>(std::ceil(rect.right)),
                static_cast<LONG>(std::ceil(rect.bottom))};
            RECT clipped{};
            if (IntersectRect(&clipped, &client, &cut) &&
                clipped.right > clipped.left && clipped.bottom > clipped.top) {
                occlusions.push_back(
                    fasticc::AdvancedPreviewHost::ParentOverlayOcclusion{cut, std::max(0, cornerRadiusPx)});
            }
        };

        if (!toolbarSuppressedForLiveWindowResize_ && startupControlsVisible_) {
            appendOcclusion(ToolbarPanelRect(), Ui(static_cast<int>(kToolbarPanelRadius)));
        }

        const bool metadataEligible = workspaceMode_ == WorkspaceMode::Normal &&
            !IsCompareVisualMode() && !SequenceActive() && !IsChromaMode() &&
            !pdfRuntime_.DocumentActive() &&
            (currentImage_ || (navigationProcessFeedbackActive_ && !lastMetadataHudText_.empty()));
        if (metadataEligible) {
            appendOcclusion(currentImageInfoHitRect_, Ui(5));
            appendOcclusion(currentImageFormatBadgeRect_, Ui(5));
        }
        advancedPreviewHost_.SetParentOverlayOcclusions(occlusions);
    }

'''
m = m[:sync_start] + new_sync + m[sync_end:]

draw_start = m.find("    void DrawCurrentImageInfo(")
draw_end = m.find("    void Paint() {", draw_start)
if draw_start < 0 or draw_end < 0:
    raise SystemExit("DrawCurrentImageInfo boundaries missing")
draw = m[draw_start:draw_end]
draw = once(
    draw,
    "        currentImageInfoHitRect_ = D2D1::RectF();\n",
    "        currentImageInfoHitRect_ = D2D1::RectF();\n        currentImageFormatBadgeRect_ = D2D1::RectF();\n",
    "DrawCurrentImageInfo rect reset",
)
draw = once(
    draw,
    "            SequenceActive() || IsChromaMode() || pdfRuntime_.DocumentActive()) return;",
    "            SequenceActive() || IsChromaMode() || pdfRuntime_.DocumentActive()) { SyncAdvancedPreviewToolbarOcclusion(); return; }",
    "DrawCurrentImageInfo initial guard",
)
draw = once(
    draw,
    "        if (infoOpacity <= 0.001f) return;",
    "        if (infoOpacity <= 0.001f) { SyncAdvancedPreviewToolbarOcclusion(); return; }",
    "DrawCurrentImageInfo opacity guard",
)
draw = once(
    draw,
    "        if (!currentImage_ && !retainedDuringNavigation) return;",
    "        if (!currentImage_ && !retainedDuringNavigation) { SyncAdvancedPreviewToolbarOcclusion(); return; }",
    "DrawCurrentImageInfo image guard",
)
draw = once(
    draw,
    "            if (width == 0u || height == 0u) return;",
    "            if (width == 0u || height == 0u) { SyncAdvancedPreviewToolbarOcclusion(); return; }",
    "DrawCurrentImageInfo dimension guard",
)
draw = once(
    draw,
    "        } else {\n            return;\n        }",
    "        } else {\n            SyncAdvancedPreviewToolbarOcclusion();\n            return;\n        }",
    "DrawCurrentImageInfo fallback guard",
)
draw = once(
    draw,
    "        currentImageInfoHitRect_ = backgroundRect;",
    "        currentImageInfoHitRect_ = backgroundRect;\n        currentImageFormatBadgeRect_ = hasFormatLabel ? formatBadgeRect : D2D1::RectF();\n        SyncAdvancedPreviewToolbarOcclusion();",
    "DrawCurrentImageInfo geometry sync",
)
m = m[:draw_start] + draw + m[draw_end:]
mp.write_text(m, encoding="utf-8")
