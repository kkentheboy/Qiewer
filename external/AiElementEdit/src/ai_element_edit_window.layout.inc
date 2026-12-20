void Layout(WorkspaceState& s) {
    RECT rc{};
    GetClientRect(s.hwnd, &rc);
    const int clientW = PositiveInt(RectWidthInt(rc));
    const int clientH = PositiveInt(RectHeightInt(rc));
    const UINT dpi = WorkspaceDpi(s.hwnd);
    const auto px = [dpi](int logical) noexcept {
        return MulDiv(logical, static_cast<int>(dpi), 96);
    };
    const auto makeRect = [&px](int left, int top, int right, int bottom) noexcept {
        return RECT{px(left), px(top), px(right), px(bottom)};
    };
    HDWP deferred = BeginDeferWindowPos(40);
    const auto move = [&px, &deferred](HWND control, int x, int y, int width, int height, BOOL) {
        if (!control) return;
        const int pxX = px(x), pxY = px(y), pxW = std::max(1, px(width)), pxH = std::max(1, px(height));
        if (deferred) {
            deferred = DeferWindowPos(deferred, control, nullptr, pxX, pxY, pxW, pxH,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOREDRAW);
        } else {
            SetWindowPos(control, nullptr, pxX, pxY, pxW, pxH,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOREDRAW);
        }
    };
    std::vector<std::pair<HWND, bool>> visibility;
    const auto setVisible = [&visibility](HWND control, bool visible) {
        if (!control) return;
        for (auto& item : visibility) {
            if (item.first == control) { item.second = visible; return; }
        }
        visibility.emplace_back(control, visible);
    };
    // Author the workspace in 96-DPI logical units, exactly like Qiewer's main
    // UI, and convert once at the HWND boundary. This keeps AI editor controls
    // readable and aligned on 150-250% / 4K displays.
    const int w = std::max(1, MulDiv(clientW, 96, static_cast<int>(dpi)));
    const int h = std::max(1, MulDiv(clientH, 96, static_cast<int>(dpi)));
    const int bottomH = editorshell::kBottomPanelHeight;
    const int bottomY = std::max(0, h - bottomH);

    // The canvas is the hollow middle of one contiguous editor shell. Keep the
    // three fixed sides in the same coordinate space as the child HWNDs so Fit,
    // hit testing, preview requests, and invalidation all avoid the docked
    // chrome rather than merely painting over it.
    constexpr int leftW = editorshell::kRailWidth;
    const int rightW = std::min(editorshell::kInspectorWidth,
        std::max(160, w - leftW - 1));
    const int leftX = 0;
    const int rightX = std::max(leftW + 1, w - rightW);
    s.canvasRect = makeRect(leftX + leftW, 0, rightX, bottomY);

    const bool colorMode = s.toolMode == ToolMode::SingleColor || s.toolMode == ToolMode::ColorCluster;
    // Properties are projected into the lower inspector, using the same
    // native controls and the existing color/transform owners.
    s.topPanelRect = RECT{};
    for (HWND control : {s.prevButton, s.pageLabel, s.nextButton, s.adjustmentTitle,
            s.colorSwatchButton, s.colorValueEdit, s.colorFormatCombo, s.opacityLabel,
            s.opacity, s.clusterLabel, s.clusterRange, s.resetButton, s.scaleCombo,
            s.exposureLabel, s.contrastLabel, s.saturationLabel, s.hueLabel,
            s.exposure, s.contrast, s.saturation, s.hue}) setVisible(control, false);

    s.leftPanelRect = makeRect(0, 0, leftX + leftW, bottomY);
    int ly = 5;
    move(s.selectToolButton, leftX + 6, ly, leftW - 12, editorshell::kToolButtonHeight, TRUE);
    ly += editorshell::kToolButtonHeight + editorshell::kControlGap;
    move(s.colorToolButton, leftX + 6, ly, leftW - 12, editorshell::kToolButtonHeight, TRUE);
    ly += editorshell::kToolButtonHeight + editorshell::kControlGap;
    move(s.clusterToolButton, leftX + 6, ly, leftW - 12, editorshell::kToolButtonHeight, TRUE);
    ly += editorshell::kToolButtonHeight + editorshell::kControlGap;
    move(s.transformToolButton, leftX + 6, ly, leftW - 12, editorshell::kToolButtonHeight, TRUE);

    const int rightTop = 0;
    const auto split = editorshell::BuildInspectorSplit(RECT{rightX, rightTop, rightX+rightW, bottomY},
        s.historyHeight, s.historyCollapsed, 1.0f, 316);
    s.inspectorSplit = {makeRect(split.upper.left,split.upper.top,split.upper.right,split.upper.bottom),
        makeRect(split.divider.left,split.divider.top,split.divider.right,split.divider.bottom),
        makeRect(split.header.left,split.header.top,split.header.right,split.header.bottom),
        makeRect(split.history.left,split.history.top,split.history.right,split.history.bottom)};
    const int rightBottom = split.upper.bottom;
    const int rightH = std::max(1, rightBottom - rightTop);
    s.rightPanelRect = makeRect(rightX, rightTop, rightX + rightW, bottomY);
    move(s.elementsTitle, rightX + 12, rightTop + 7, rightW - 24, 22, TRUE);
    move(s.prevButton, rightX + 12, rightTop + 32, 30, 28, TRUE);
    move(s.pageLabel, rightX + 48, rightTop + 34, rightW - 96, 24, TRUE);
    move(s.nextButton, rightX + rightW - 42, rightTop + 32, 30, 28, TRUE);
    for (HWND control : {s.prevButton, s.pageLabel, s.nextButton}) setVisible(control, true);
    move(s.searchEdit, rightX + 12, rightTop + 66, rightW - 24, editorshell::kInputHeight, TRUE);
    const int treeHeight = std::clamp(rightH * 2 / 5 - 68, 36, std::max(36, rightH - 228));
    move(s.tree, rightX + 12, rightTop + 100, rightW - 24, treeHeight, TRUE);
    const int propertyTop = rightTop + 108 + treeHeight;
    const int propertyBottom = rightBottom - 78;
    const int propertyViewport = std::max(1, propertyBottom - propertyTop);
    s.propertyViewportRect = makeRect(rightX, propertyTop, rightX + rightW, std::max(propertyTop, propertyBottom));
    if (!s.propertyScrollBar)
        s.propertyScrollBar = CreateWindowExW(0, L"SCROLLBAR", L"", WS_CHILD | SBS_VERT,
            0, 0, 0, 0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdPropertyScroll)), s.instance, nullptr);
    struct PropertyRow { HWND control; int height; HWND label = nullptr; HWND swatch = nullptr; };
    std::vector<PropertyRow> properties{{s.adjustmentTitle, 24}};
    if (colorMode) {
        // Keep the actual editable color value and its swatch on one row.
        // The format selector remains native and owns its existing input route.
        properties.insert(properties.end(), {{s.colorValueEdit, editorshell::kInputHeight, nullptr, s.colorSwatchButton},
            {s.colorFormatCombo, editorshell::kInputHeight}, {s.opacity, editorshell::kInputHeight, s.opacityLabel}});
        if (s.toolMode == ToolMode::ColorCluster)
            properties.push_back({s.clusterRange, editorshell::kInputHeight, s.clusterLabel});
        properties.push_back({s.resetButton, 32});
    }
    properties.push_back({s.scaleCombo, editorshell::kInputHeight});
    properties.push_back({s.status, 48});
    int propertyContent = 8;
    for (const auto& row : properties) propertyContent += row.height + 6;
    s.propertyScrollMaximum = std::max(0, propertyContent - propertyViewport);
    s.propertyScroll = std::clamp(s.propertyScroll, 0, s.propertyScrollMaximum);
    int propertyY = propertyTop - s.propertyScroll;
    const int propertyWidth = rightW - 24 - (s.propertyScrollMaximum > 0 ? 20 : 0);
    for (const auto& [control, height, label, swatch] : properties) {
        const bool fits = propertyY >= propertyTop && propertyY + height <= propertyBottom;
        const bool combo = control == s.colorFormatCombo || control == s.scaleCombo;
        const int labelWidth = label ? std::min(104, propertyWidth / 2) : 0;
        if (label) {
            move(label, rightX + 12, propertyY, labelWidth - 6, height, TRUE);
            setVisible(label, fits);
        }
        const int swatchWidth = swatch ? std::min(editorshell::kInputHeight, std::max(1, propertyWidth / 3)) : 0;
        const int swatchGap = swatch ? editorshell::kControlGap : 0;
        if (swatch) {
            move(swatch, rightX + 12, propertyY, swatchWidth, height, TRUE);
            setVisible(swatch, fits);
        }
        move(control, rightX + 12 + labelWidth + swatchWidth + swatchGap, propertyY,
            propertyWidth - labelWidth - swatchWidth - swatchGap, combo ? 220 : height, TRUE);
        setVisible(control, fits);
        propertyY += height + 6;
    }
    move(s.propertyScrollBar, rightX + rightW - 24, propertyTop, 14, propertyViewport, TRUE);
    setVisible(s.propertyScrollBar, s.propertyScrollMaximum > 0);
    SCROLLINFO info{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
    info.nMin = 0; info.nMax = propertyContent - 1; info.nPage = propertyViewport; info.nPos = s.propertyScroll;
    SetScrollInfo(s.propertyScrollBar, SB_CTL, &info, TRUE);
    const int contextActionY = rightTop + rightH - 70;
    const int contextActionW = std::max(76, (rightW - 30) / 2);
    move(s.exportGroupChildrenButton, rightX + 12, contextActionY, contextActionW,
         editorshell::kControlHeight, TRUE);
    move(s.photoshopButton, rightX + 18 + contextActionW, contextActionY, contextActionW,
         editorshell::kControlHeight, TRUE);
    move(s.selectionCount, rightX + 12, rightTop + rightH - 31, rightW - 24, 22, TRUE);

    s.bottomPanelRect = RECT{};
    for (HWND control : {s.exportGroupChildrenButton, s.photoshopButton, s.fitViewButton,
            s.fitArtworkButton, s.zoom100Button, s.exportButton}) setVisible(control, false);
    if (!s.moreCommandsButton) {
        s.moreCommandsButton = CreateWindowExW(0,L"BUTTON",L"更多",WS_CHILD|BS_OWNERDRAW,
            0,0,0,0,s.hwnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdMoreCommands)),s.instance,nullptr);
        TrackOwnerDrawButton(s, s.moreCommandsButton);
    }
    SetFont(s.moreCommandsButton,UiFont(s));
    const HWND actions[]{s.undoButton,s.redoButton,s.moreCommandsButton,s.closeButton};
    int actionY = bottomY - 8 - 4*(editorshell::kToolButtonHeight+editorshell::kControlGap) + editorshell::kControlGap;
    for (HWND control : actions) {
        move(control,6,actionY,leftW-12,editorshell::kToolButtonHeight,TRUE);
        setVisible(control,actionY >= ly+editorshell::kToolButtonHeight+editorshell::kControlGap);
        actionY += editorshell::kToolButtonHeight+editorshell::kControlGap;
    }
    if (deferred) EndDeferWindowPos(deferred);
    for (const auto& [control, visible] : visibility) SetVisible(control, visible);
    // Child controls were positioned with SWP_NOREDRAW. Repaint only their own
    // bounds and the docked frame; never erase/redraw the whole workspace.
    // Property rows can occupy a previous control's pixels after a tool switch.
    // Invalidate every visible row, including the newly shown color controls.
    for (const auto& row : properties) {
        for (HWND control : {row.control, row.label, row.swatch})
            if (control && IsWindowVisible(control))
                RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE);
    }
    for (HWND control : {s.prevButton, s.pageLabel, s.nextButton,
                         s.selectToolButton, s.colorToolButton, s.clusterToolButton, s.transformToolButton,
                         s.elementsTitle, s.searchEdit, s.tree, s.selectionCount, s.closeButton,
                         s.undoButton, s.redoButton, s.fitViewButton, s.fitArtworkButton, s.zoom100Button,
                         s.exportButton, s.exportGroupChildrenButton, s.photoshopButton, s.propertyScrollBar, s.moreCommandsButton}) {
        // A resized tree needs its native background erase; other fixed controls
        // retain the original no-erase repaint to avoid unnecessary flicker.
        const UINT repaintFlags = RDW_INVALIDATE | (control == s.tree ? RDW_ERASE : RDW_NOERASE);
        if (control && IsWindowVisible(control)) RedrawWindow(control, nullptr, nullptr, repaintFlags);
    }
    for (const RECT* panel : {&s.topPanelRect, &s.leftPanelRect, &s.rightPanelRect, &s.bottomPanelRect})
        InvalidateRect(s.hwnd, panel, FALSE);
}
