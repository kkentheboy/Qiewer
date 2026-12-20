void SetFontForControl(DialogState& state, HWND control, HFONT font = nullptr) {
    HFONT chosen = font ? font : state.font;
    if (control && chosen) SendMessageW(control, WM_SETFONT,
        reinterpret_cast<WPARAM>(chosen), TRUE);
}

void RecreateFont(DialogState& state) {
    const UINT dpi = std::max<UINT>(96u, state.dpi);
    const auto create = [&](int logicalDip) {
        return CreateFontW(
            -MulDiv(logicalDip, static_cast<int>(dpi), 96),
            0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
            OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
            DEFAULT_PITCH | FF_DONTCARE, fasticc::UiTypography::family);
    };
    HFONT font = create(fasticc::UiTypography::body);
    HFONT emphasisFont = create(fasticc::UiTypography::body);
    HFONT titleFont = create(fasticc::UiTypography::section);
    HFONT smallFont = create(fasticc::UiTypography::auxiliary);
    if (!font || !emphasisFont || !titleFont || !smallFont) {
        for (HFONT replacement : {font, emphasisFont, titleFont, smallFont}) {
            if (replacement) DeleteObject(replacement);
        }
        return; // Keep every old font alive if this DPI allocation is incomplete.
    }

    const auto previous = std::array<HFONT, 4>{
        state.font, state.emphasisFont, state.titleFont, state.smallFont};
    state.font = font;
    state.emphasisFont = emphasisFont;
    state.titleFont = titleFont;
    state.smallFont = smallFont;

    for (HWND control : {
             state.formatLabel, state.formatCombo, state.qualityLabel, state.qualityEdit,
             state.qualitySuffix, state.maxLongEdgeLabel, state.maxLongEdgeEdit,
             state.maxLongEdgeSuffix, state.sizeLimitLabel, state.sizeLimitEdit,
             state.sizeLimitUnit, state.sizeLimitHint, state.outputLabel, state.outputDirectoryEdit,
             state.browseOutputButton, state.addButton, state.removeButton, state.clearButton,
             state.fileList, state.emptyLabel, state.progress, state.summary,
             state.startButton, state.cancelButton, state.closeButton}) {
        SetFontForControl(state, control);
    }
    SetFontForControl(state, state.alphaNotice, state.smallFont);
    if (state.fileList) {
        const HWND header = ListView_GetHeader(state.fileList);
        if (header) SendMessageW(header, WM_SETFONT,
            reinterpret_cast<WPARAM>(state.emphasisFont), TRUE);
    }
    // All native controls have accepted the new fonts; only now release the old set.
    for (HFONT oldFont : previous) if (oldFont) DeleteObject(oldFont);
}

void LayoutControls(DialogState& state, int clientWidth, int clientHeight, bool force = false) {
    if (!state.hwnd || clientWidth <= 0 || clientHeight <= 0) return;
    if (!force && clientWidth == state.lastLayoutWidth &&
        clientHeight == state.lastLayoutHeight &&
        state.dpi == state.lastLayoutDpi) {
        return;
    }
    state.lastLayoutWidth = clientWidth;
    state.lastLayoutHeight = clientHeight;
    state.lastLayoutDpi = state.dpi;
    const int margin = Scale(state, 16);
    const int gap = Scale(state, 12);
    const int colGap = Scale(state, 14);
    const int controlHeight = Scale(state, qiewer::editorshell::kInputHeight);
    const int buttonHeight = Scale(state, 34);
    const int cardRight = clientWidth - margin;
    const int sourceNoteSpace = Scale(state, IsAutoExportIntent(state) ? 0 : 22);
    const int settingsTop = margin;
    const int settingsBottom = settingsTop + Scale(state, 184) + sourceNoteSpace;
    const int taskTop = settingsBottom + gap;
    const int footerBottom = clientHeight - margin;
    const int footerTop = footerBottom - Scale(state, 84);
    const int taskBottom = footerTop - gap;

    state.settingsCard = {margin, settingsTop, cardRight, settingsBottom};
    state.taskCard = {margin, taskTop, cardRight, taskBottom};
    state.footerCard = {margin, footerTop, cardRight, footerBottom};

    const int contentLeft = margin + Scale(state, 18);
    const int contentRight = cardRight - Scale(state, 18);
    const int contentWidth = std::max(0, contentRight - contentLeft);
    struct PendingPlacement {
        HWND control = nullptr;
        int x = 0;
        int y = 0;
        int width = 0;
        int height = 0;
    };
    std::vector<PendingPlacement> placements;
    placements.reserve(27);
    const auto place = [&placements](HWND control, int x, int y, int width, int height) {
        if (!control) return;
        placements.push_back(PendingPlacement{
            control, x, y, std::max(0, width), std::max(0, height)});
    };

    const int comboFieldHeight = std::max(16, controlHeight - Scale(state, 6));
    const int comboDropItemHeight = std::max(20, Scale(state, 28));
    for (HWND combo : {state.formatCombo, state.sizeLimitUnit}) {
        if (combo) {
            SendMessageW(combo, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), comboFieldHeight);
            SendMessageW(combo, CB_SETITEMHEIGHT, 0, comboDropItemHeight);
        }
    }

    const int availCols = std::max(0, contentWidth - 3 * colGap);
    const int wFormat = std::clamp(availCols * 18 / 100, Scale(state, 128), Scale(state, 170));
    const int wQuality = std::clamp(availCols * 28 / 100, Scale(state, 186), Scale(state, 286));
    const int wLongEdge = std::clamp(availCols * 26 / 100, Scale(state, 178), Scale(state, 250));
    const int wSizeLimit = std::max(Scale(state, 180), availCols - wFormat - wQuality - wLongEdge);

    const int xFormat = contentLeft;
    const int xQuality = xFormat + wFormat + colGap;
    const int xLongEdge = xQuality + wQuality + colGap;
    const int xSizeLimit = xLongEdge + wLongEdge + colGap;

    const int labelY = settingsTop + Scale(state, 42) + sourceNoteSpace;
    const int fieldY = labelY + Scale(state, 23);
    const int labelH = Scale(state, 20);

    // Column 1: Target format
    place(state.formatLabel, xFormat, labelY, wFormat, labelH);
    RECT comboBounds{};
    GetWindowRect(state.formatCombo, &comboBounds);
    const int comboHeight = comboBounds.bottom - comboBounds.top;
    const int comboY = fieldY + (comboHeight > 0 ? std::max(0, (controlHeight - comboHeight) / 2) : 0);
    place(state.formatCombo, xFormat, comboY, wFormat, Scale(state, 200));

    // Keep the label, track and numeric field on one line when the column has room.
    const int qualityEditW = Scale(state, 52);
    const int qualitySuffixW = Scale(state, 18);
    const int qualityLabelW = Scale(state, 70);
    const bool qualityInline = wQuality >= qualityLabelW + qualityEditW + qualitySuffixW + Scale(state, 80);
    const int trackX = xQuality + (qualityInline ? qualityLabelW : 0);
    place(state.qualityLabel, xQuality, qualityInline ? fieldY : labelY,
        qualityInline ? qualityLabelW : wQuality, qualityInline ? controlHeight : labelH);
    const int sliderW = std::max(Scale(state, 48), xQuality + wQuality - trackX - qualityEditW - qualitySuffixW - Scale(state, 4) * 2);
    const int qualityEditX = trackX + sliderW + Scale(state, 4);
    place(state.qualitySlider, trackX, fieldY + Scale(state, 2), sliderW, controlHeight - Scale(state, 4));
    place(state.qualityEdit, qualityEditX, fieldY, qualityEditW, controlHeight);
    place(state.qualitySuffix, qualityEditX + qualityEditW + Scale(state, 4), fieldY,
        qualitySuffixW, controlHeight);

    // Column 3: Max long edge
    place(state.maxLongEdgeLabel, xLongEdge, labelY, wLongEdge, labelH);
    const int longEdgeEditW = Scale(state, 70);
    place(state.maxLongEdgeEdit, xLongEdge, fieldY, longEdgeEditW, controlHeight);
    const int longEdgeSuffixX = xLongEdge + longEdgeEditW + Scale(state, 6);
    place(state.maxLongEdgeSuffix, longEdgeSuffixX, fieldY,
        std::max(0, xLongEdge + wLongEdge - longEdgeSuffixX), controlHeight);

    // Column 4: Size limit + unit + hint
    place(state.sizeLimitLabel, xSizeLimit, labelY, wSizeLimit, labelH);
    const int sizeEditW = Scale(state, 64);
    const int unitW = Scale(state, 56);
    const int unitX = xSizeLimit + sizeEditW + Scale(state, 6);
    const int hintX = unitX + unitW + Scale(state, 6);
    place(state.sizeLimitEdit, xSizeLimit, fieldY, sizeEditW, controlHeight);
    place(state.sizeLimitUnit, unitX, comboY, unitW, Scale(state, 120));
    place(state.sizeLimitHint, hintX, fieldY, std::max(0, contentRight - hintX), controlHeight);

    // Output directory row
    const int outputY = fieldY + controlHeight + Scale(state, 12);
    const int outputX = contentLeft + Scale(state, 72);
    const int browseWidth = Scale(state, 86);
    const int browseX = contentRight - browseWidth;
    place(state.outputLabel, contentLeft, outputY, outputX - contentLeft, controlHeight);
    place(state.outputDirectoryEdit, outputX, outputY, browseX - gap - outputX, controlHeight);
    place(state.browseOutputButton, browseX, outputY, browseWidth, controlHeight);
    place(state.alphaNotice, contentLeft, outputY + controlHeight + Scale(state, 6),
        contentWidth, Scale(state, 22));

    // Task header buttons
    const int taskActionsY = taskTop + Scale(state, 10);
    const int clearW = Scale(state, 64);
    const int removeW = Scale(state, 88);
    const int addW = Scale(state, 112);
    const int clearX = contentRight - clearW;
    const int removeX = clearX - Scale(state, 8) - removeW;
    const int addX = removeX - Scale(state, 8) - addW;
    place(state.addButton, addX, taskActionsY, addW, buttonHeight);
    place(state.removeButton, removeX, taskActionsY, removeW, buttonHeight);
    place(state.clearButton, clearX, taskActionsY, clearW, buttonHeight);

    // File list inside rounded frame
    const int listLeft = margin + Scale(state, 16);
    const int listTop = taskTop + Scale(state, 54);
    const int listRight = cardRight - Scale(state, 16);
    const int listBottom = std::max(listTop + 2, taskBottom - Scale(state, 14));
    state.listRect = {listLeft, listTop, listRight, listBottom};
    const int listInnerW = std::max(0, (listRight - listLeft) - 2);
    const int listInnerH = std::max(0, (listBottom - listTop) - 2);
    place(state.fileList, listLeft + 1, listTop + 1, listInnerW, listInnerH);
    const int headerHeight = Scale(state, 32);
    place(state.emptyLabel, listLeft + Scale(state, 12), listTop + 1 + headerHeight,
        std::max(0, listInnerW - Scale(state, 24)),
        std::max(0, listInnerH - headerHeight - Scale(state, 8)));
    LayoutColumns(state, listInnerW);

    for (HWND control : {state.qualityEdit, state.maxLongEdgeEdit,
                         state.sizeLimitEdit, state.outputDirectoryEdit}) {
        if (control) {
            SetWindowPos(control, nullptr, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    }

    // Footer
    const int footerY = footerTop + Scale(state, 44);
    const int startWidth = Scale(state, 132);
    const int cancelWidth = Scale(state, 110);
    const int closeWidth = Scale(state, 72);
    const int startX = contentRight - startWidth;
    const int cancelX = startX - Scale(state, 8) - cancelWidth;
    const int closeX = cancelX - Scale(state, 8) - closeWidth;
    // Always reserve two text lines, even when the queue is empty. Large
    // mixed-result counts and the cancellation message can wrap without
    // moving the progress bar or the action buttons.
    place(state.summary, contentLeft, footerTop + Scale(state, 5), contentWidth, Scale(state, 36));
    place(state.closeButton, closeX, footerY, closeWidth, buttonHeight);
    place(state.cancelButton, cancelX, footerY, cancelWidth, buttonHeight);
    place(state.startButton, startX, footerY, startWidth, buttonHeight);
    const int progressHeight = Scale(state, 8);
    place(state.progress, contentLeft, footerY + (buttonHeight - progressHeight) / 2,
        std::max(Scale(state, 80), closeX - contentLeft - gap * 2), progressHeight);
    constexpr UINT kDeferFlags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOCOPYBITS;
    bool deferredOk = false;
    if (!placements.empty()) {
        if (HDWP hdwp = BeginDeferWindowPos(static_cast<int>(placements.size()))) {
            for (const PendingPlacement& p : placements) {
                hdwp = DeferWindowPos(hdwp, p.control, nullptr, p.x, p.y, p.width, p.height, kDeferFlags);
                if (!hdwp) break;
            }
            if (hdwp && EndDeferWindowPos(hdwp)) {
                deferredOk = true;
            }
        }
        if (!deferredOk) {
            for (const PendingPlacement& p : placements) {
                SetWindowPos(p.control, nullptr, p.x, p.y, p.width, p.height, kDeferFlags);
            }
        }
    }
    for (HWND control : {state.qualityEdit, state.maxLongEdgeEdit,
                         state.sizeLimitEdit, state.outputDirectoryEdit}) {
        if (control) {
            SetWindowPos(control, nullptr, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
        }
    }
    // Resizing changes every rounded card's bounds; SWP_NOCOPYBITS prevents
    // stale child bits and SWP_FRAMECHANGED refreshes custom edit borders, so
    // only the dialog background/card area needs invalidation here.
    InvalidateRect(state.hwnd, nullptr, FALSE);
}
