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
    HDWP deferred = BeginDeferWindowPos(44);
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

    const int w = std::max(1, MulDiv(clientW, 96, static_cast<int>(dpi)));
    const int h = std::max(1, MulDiv(clientH, 96, static_cast<int>(dpi)));
    const int bottomH = editorshell::kBottomPanelHeight;
    const int bottomY = std::max(0, h - bottomH);

    constexpr int leftW = editorshell::kRailWidth;
    const int rightW = std::min(editorshell::kInspectorWidth,
        std::max(160, w - leftW - 1));
    const int leftX = 0;
    const int rightX = std::max(leftW + 1, w - rightW);
    s.canvasRect = makeRect(leftX + leftW, 0, rightX, bottomY);

    const bool colorMode = s.toolMode == ToolMode::SingleColor || s.toolMode == ToolMode::ColorCluster;
    const bool multiPage = s.snapshot.pages.size() > 1;
    const bool showGroupChildren = s.selection.size() == 1 &&
        FindElement(s, s.selection.front()) &&
        FindElement(s, s.selection.front())->type == AiElementType::Group;

    s.topPanelRect = RECT{};
    for (HWND control : {s.prevButton, s.pageLabel, s.nextButton, s.adjustmentTitle,
            s.colorSwatchButton, s.colorValueEdit, s.colorFormatCombo, s.opacityLabel,
            s.opacity, s.clusterLabel, s.clusterRange, s.resetButton, s.scaleCombo,
            s.exportButton, s.exportGroupChildrenButton, s.photoshopButton,
            s.exposureLabel, s.contrastLabel, s.saturationLabel, s.hueLabel,
            s.exposure, s.contrast, s.saturation, s.hue}) setVisible(control, false);

    // Left icon rail
    s.leftPanelRect = makeRect(0, 0, leftX + leftW, bottomY);
    int ly = 5;
    move(s.selectToolButton, leftX + 6, ly, leftW - 12, editorshell::kToolButtonHeight, TRUE);
    ly += editorshell::kToolButtonHeight + editorshell::kControlGap;
    move(s.colorToolButton, leftX + 6, ly, leftW - 12, editorshell::kToolButtonHeight, TRUE);
    ly += editorshell::kToolButtonHeight + editorshell::kControlGap;
    move(s.clusterToolButton, leftX + 6, ly, leftW - 12, editorshell::kToolButtonHeight, TRUE);
    ly += editorshell::kToolButtonHeight + editorshell::kControlGap;
    move(s.transformToolButton, leftX + 6, ly, leftW - 12, editorshell::kToolButtonHeight, TRUE);

    // Right inspector dock aligned to PsdQuickEdit
    const int rightTop = 0;
    const auto split = editorshell::BuildInspectorSplit(RECT{rightX, rightTop, rightX + rightW, bottomY},
        s.historyHeight, s.historyCollapsed, 1.0f, 316);
    s.inspectorSplit = {makeRect(split.upper.left, split.upper.top, split.upper.right, split.upper.bottom),
        makeRect(split.divider.left, split.divider.top, split.divider.right, split.divider.bottom),
        makeRect(split.header.left, split.header.top, split.header.right, split.header.bottom),
        makeRect(split.history.left, split.history.top, split.history.right, split.history.bottom)};
    const int rightBottom = split.upper.bottom;
    s.rightPanelRect = makeRect(rightX, rightTop, rightX + rightW, bottomY);

    // Unified inspector header: [| Title        Undo Redo] + 1px divider
    const int headerH = editorshell::kInspectorHeaderHeight;
    s.inspectorHeaderRect = makeRect(rightX, rightTop, rightX + rightW, rightTop + headerH);
    const int headerBtnSize = editorshell::kInspectorHeaderBtnSize;
    const int headerBtnGap = editorshell::kInspectorHeaderBtnGap;
    const int headerBtnY = rightTop + (headerH - headerBtnSize) / 2;
    const int redoX = rightX + rightW - editorshell::kInspectorHeaderPadRight - headerBtnSize;
    const int undoX = redoX - headerBtnGap - headerBtnSize;
    move(s.undoButton, undoX, headerBtnY, headerBtnSize, headerBtnSize, TRUE);
    move(s.redoButton, redoX, headerBtnY, headerBtnSize, headerBtnSize, TRUE);
    setVisible(s.undoButton, true);
    setVisible(s.redoButton, true);

    const int contentTop = rightTop + headerH;
    const int contentH = std::max(1, rightBottom - contentTop);

    constexpr int rp = 12;
    constexpr int filterBtnW = 36;
    constexpr int filterGap = 6;
    move(s.filterButton, rightX + rp, contentTop + 10, filterBtnW, 30, TRUE);
    move(s.searchEdit, rightX + rp + filterBtnW + filterGap, contentTop + 10,
        std::max(80, rightW - rp * 2 - filterBtnW - filterGap), 30, TRUE);
    setVisible(s.filterButton, true);
    setVisible(s.searchEdit, true);

    int headerY = contentTop + 44;
    if (multiPage) {
        move(s.prevButton, rightX + rp, headerY, 28, 24, TRUE);
        move(s.pageLabel, rightX + rp + 32, headerY, rightW - rp * 2 - 64, 24, TRUE);
        move(s.nextButton, rightX + rightW - rp - 28, headerY, 28, 24, TRUE);
        for (HWND control : {s.prevButton, s.pageLabel, s.nextButton}) setVisible(control, true);
        headerY += 28;
    }

    move(s.elementsTitle, rightX + rp, headerY, rightW - rp * 2, 20, TRUE);
    const int treeTop = headerY + 22;

    // Reserve rounded white property card anchored in the middle like PsdQuickEdit:
    // top ~58% for search/layers, middle/lower card for parameters & actions, bottom status line.
    const int layersH = std::min(std::max(180, contentH * 58 / 100), std::max(180, contentH - 210));
    const int cardOuterPadX = 10;
    const int cardOuterGapY = 6;
    const int statusH = 24;
    const int footerStatusTop = std::max(contentTop + layersH, rightBottom - statusH);
    const int cardPadX = 11;
    const int cardPadY = 10;
    struct PropertyRow { HWND control; int height; HWND label = nullptr; HWND swatch = nullptr; HWND rightBtn = nullptr; };
    std::vector<PropertyRow> properties;
    if (colorMode) {
        properties.push_back({s.colorValueEdit, editorshell::kInputHeight, nullptr, s.colorSwatchButton});
        properties.push_back({s.colorFormatCombo, editorshell::kInputHeight});
        properties.push_back({s.opacity, editorshell::kInputHeight, s.opacityLabel});
        if (s.toolMode == ToolMode::ColorCluster)
            properties.push_back({s.clusterRange, editorshell::kInputHeight, s.clusterLabel});
        properties.push_back({s.resetButton, 30});
    }
    properties.push_back({s.exportButton, editorshell::kControlHeight, nullptr, nullptr, s.scaleCombo});
    if (showGroupChildren) {
        properties.push_back({s.exportGroupChildrenButton, 30, nullptr, nullptr, s.photoshopButton});
    }
    properties.push_back({s.status, 48});

    int propertyContent = cardPadY * 2;
    for (const auto& row : properties) propertyContent += row.height + 6;
    propertyContent = std::max(propertyContent - 6, 80);
    const int cardTop = contentTop + layersH + cardOuterGapY;
    const int cardBottom = std::max(cardTop + 40, footerStatusTop - cardOuterGapY);
    const int treeHeight = std::max(36, contentTop + layersH - 8 - treeTop);
    move(s.tree, rightX + rp - 2, treeTop, rightW - rp * 2 + 4, treeHeight, TRUE);

    s.hasPropertyCard = true;
    s.propertyCardRect = makeRect(rightX + cardOuterPadX, cardTop, rightX + rightW - cardOuterPadX, cardBottom);
    const int propertyTop = cardTop + cardPadY;
    const int propertyBottom = std::max(propertyTop + 1, cardBottom - cardPadY);
    const int propertyViewport = std::max(1, propertyBottom - propertyTop);
    s.propertyViewportRect = makeRect(rightX + cardOuterPadX, propertyTop, rightX + rightW - cardOuterPadX, propertyBottom);

    if (!s.propertyScrollBar)
        s.propertyScrollBar = CreateWindowExW(0, L"SCROLLBAR", L"", WS_CHILD | SBS_VERT,
            0, 0, 0, 0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdPropertyScroll)), s.instance, nullptr);

    const int innerContent = propertyContent - cardPadY * 2;
    s.propertyScrollMaximum = std::max(0, innerContent - propertyViewport);
    s.propertyScroll = std::clamp(s.propertyScroll, 0, s.propertyScrollMaximum);
    int propertyY = propertyTop - s.propertyScroll;
    const int innerX = rightX + cardOuterPadX + cardPadX;
    const int propertyWidth = std::max(80, rightW - (cardOuterPadX + cardPadX) * 2 - (s.propertyScrollMaximum > 0 ? 18 : 0));

    for (const auto& row : properties) {
        const bool fits = propertyY >= propertyTop && propertyY + row.height <= propertyBottom;
        const bool combo = row.control == s.colorFormatCombo || row.control == s.scaleCombo;
        if (row.control == s.exportButton && row.rightBtn == s.scaleCombo) {
            const int scaleW = std::min(92, std::max(72, propertyWidth * 36 / 100));
            const int gap = editorshell::kControlGap;
            move(row.rightBtn, innerX, propertyY, scaleW, 220, TRUE);
            setVisible(row.rightBtn, fits);
            move(row.control, innerX + scaleW + gap, propertyY, std::max(60, propertyWidth - scaleW - gap), row.height, TRUE);
            setVisible(row.control, fits);
        } else if (row.rightBtn) {
            const int gap = editorshell::kControlGap;
            const int leftW2 = std::max(50, (propertyWidth - gap) / 2);
            move(row.control, innerX, propertyY, leftW2, row.height, TRUE);
            setVisible(row.control, fits);
            move(row.rightBtn, innerX + leftW2 + gap, propertyY, std::max(50, propertyWidth - leftW2 - gap), row.height, TRUE);
            setVisible(row.rightBtn, fits);
        } else {
            const int labelWidth = row.label ? std::min(96, propertyWidth / 2) : 0;
            if (row.label) {
                move(row.label, innerX, propertyY, labelWidth - 6, row.height, TRUE);
                setVisible(row.label, fits);
            }
            const int swatchWidth = row.swatch ? std::min(editorshell::kInputHeight, std::max(1, propertyWidth / 3)) : 0;
            const int swatchGap = row.swatch ? editorshell::kControlGap : 0;
            if (row.swatch) {
                move(row.swatch, innerX, propertyY, swatchWidth, row.height, TRUE);
                setVisible(row.swatch, fits);
            }
            move(row.control, innerX + labelWidth + swatchWidth + swatchGap, propertyY,
                std::max(40, propertyWidth - labelWidth - swatchWidth - swatchGap), combo ? 220 : row.height, TRUE);
            setVisible(row.control, fits);
        }
        propertyY += row.height + 6;
    }

    move(s.propertyScrollBar, rightX + rightW - cardOuterPadX - 16, propertyTop, 14, propertyViewport, TRUE);
    setVisible(s.propertyScrollBar, s.propertyScrollMaximum > 0);
    SCROLLINFO info{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
    info.nMin = 0; info.nMax = innerContent - 1; info.nPage = propertyViewport; info.nPos = s.propertyScroll;
    SetScrollInfo(s.propertyScrollBar, SB_CTL, &info, TRUE);

    move(s.selectionCount, rightX + rp, footerStatusTop, rightW - rp * 2, statusH - 2, TRUE);

    s.bottomPanelRect = RECT{};
    for (HWND control : {s.fitViewButton, s.fitArtworkButton, s.zoom100Button}) setVisible(control, false);
    if (!s.moreCommandsButton) {
        s.moreCommandsButton = CreateWindowExW(0, L"BUTTON", L"更多", WS_CHILD | BS_OWNERDRAW,
            0, 0, 0, 0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdMoreCommands)), s.instance, nullptr);
        TrackOwnerDrawButton(s, s.moreCommandsButton);
    }
    SetFont(s.moreCommandsButton, UiFont(s));
    const HWND actions[]{s.moreCommandsButton,s.closeButton};
    int actionY = bottomY - 8 - 2 * (editorshell::kToolButtonHeight + editorshell::kControlGap) + editorshell::kControlGap;
    for (HWND control : actions) {
        move(control, 6, actionY, leftW - 12, editorshell::kToolButtonHeight, TRUE);
        setVisible(control, actionY >= ly + editorshell::kToolButtonHeight + editorshell::kControlGap);
        actionY += editorshell::kToolButtonHeight + editorshell::kControlGap;
    }
    if (deferred) EndDeferWindowPos(deferred);
    for (const auto& [control, visible] : visibility) SetVisible(control, visible);
    for (const auto& row : properties) {
        for (HWND control : {row.control, row.label, row.swatch})
            if (control && IsWindowVisible(control))
                RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE);
        if (row.rightBtn && IsWindowVisible(row.rightBtn))
            RedrawWindow(row.rightBtn, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE);
    }
    for (HWND control : {s.prevButton, s.pageLabel, s.nextButton,
                         s.selectToolButton, s.colorToolButton, s.clusterToolButton, s.transformToolButton,
                         s.elementsTitle, s.filterButton, s.searchEdit, s.tree, s.selectionCount, s.closeButton,
                         s.undoButton, s.redoButton, s.fitViewButton, s.fitArtworkButton, s.zoom100Button,
                         s.exportButton, s.exportGroupChildrenButton, s.photoshopButton, s.propertyScrollBar, s.moreCommandsButton}) {
        const UINT repaintFlags = RDW_INVALIDATE | (control == s.tree ? RDW_ERASE : RDW_NOERASE);
        if (control && IsWindowVisible(control)) RedrawWindow(control, nullptr, nullptr, repaintFlags);
    }
    for (const RECT* panel : {&s.topPanelRect, &s.leftPanelRect, &s.rightPanelRect, &s.bottomPanelRect})
        InvalidateRect(s.hwnd, panel, FALSE);
}
