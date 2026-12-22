void CreateControls(WorkspaceState& s) {
    const HFONT font = UiFont(s);
    auto button = [&](int id, const wchar_t* text) {
        HWND h = CreateWindowExW(0, L"BUTTON", text, WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
            0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), s.instance, nullptr);
        SetFont(h, font); TrackOwnerDrawButton(s, h); return h; };
    auto label = [&](int id, const wchar_t* text) {
        // Status is a multiline summary; SS_CENTERIMAGE would force a single line.
        const DWORD style = id == kIdStatus ? SS_LEFT :
            (id == kIdPage ? SS_CENTER | SS_CENTERIMAGE : SS_LEFT | SS_CENTERIMAGE);
        HWND h = CreateWindowExW(0, L"STATIC", text, WS_CHILD | WS_VISIBLE | SS_NOPREFIX | style,
            0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), s.instance, nullptr); SetFont(h, font); return h; };
    auto slider = [&](int id, int lo, int hi, int pos) {
        HWND h = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | TBS_HORZ | TBS_NOTICKS,
            0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), s.instance, nullptr);
        SendMessageW(h, TBM_SETRANGE, TRUE, MAKELONG(lo, hi)); SendMessageW(h, TBM_SETPOS, TRUE, pos); return h; };
    auto edit = [&](int id) {
        HWND h = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), s.instance, nullptr); SetFont(h, font); return h; };

    // Keep the full action names on the HWND for accessibility. The compact
    // rail paints the directional glyph through the shared Lucide renderer.
    s.prevButton = button(kIdPrevPage, L"上一页"); s.nextButton = button(kIdNextPage, L"下一页");
    s.pageLabel = label(kIdPage, L"画板"); s.adjustmentTitle = label(kIdAdjustmentTitle, L"选择 / 移动");
    s.selectToolButton = button(kIdSelectTool, L"选择 / 移动");
    s.colorToolButton = button(kIdColorTool, L"单色修改");
    s.clusterToolButton = button(kIdClusterTool, L"颜色簇");
    s.transformToolButton = button(kIdTransformTool, L"移动 / 缩放");
    SetWindowTextW(s.selectToolButton, L"选择");
    SetWindowTextW(s.colorToolButton, L"单色");
    SetWindowTextW(s.clusterToolButton, L"色簇");
    SetWindowTextW(s.transformToolButton, L"变换");

    s.elementsTitle = label(kIdElementsTitle, L"图层 / 分组");
    s.searchEdit = edit(kIdSearch);
    SendMessageW(s.searchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索图层 / 分组 / 颜色"));

    // Legacy adjustment controls are retained but hidden so existing saved/history
    // behavior is not silently removed while the AI editor moves to the PSD hierarchy.
    s.exposureLabel = label(0, L"曝光"); s.contrastLabel = label(0, L"对比");
    s.saturationLabel = label(0, L"饱和"); s.hueLabel = label(0, L"色相");
    s.exposure = slider(kIdExposure, -200, 200, 0); s.contrast = slider(kIdContrast, -100, 100, 0);
    s.saturation = slider(kIdSaturation, 0, 200, 100); s.hue = slider(kIdHue, -180, 180, 0);

    s.colorSwatchButton = button(kIdColorSwatch, L"选择颜色");
    s.colorValueEdit = edit(kIdColorValue);
    s.colorFormatCombo = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST,
        0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdColorFormat)), s.instance, nullptr); SetFont(s.colorFormatCombo, font);
    SetWindowSubclass(s.colorValueEdit, ColorInputSubclassProc, kColorInputSubclassId, 0);
    SetWindowSubclass(s.colorFormatCombo, ColorInputSubclassProc, kColorInputSubclassId, 0);
    for (const wchar_t* text : {L"HEX", L"RGB", L"HSL", L"HSV", L"CMYK*", L"Lab D65", L"OKLCH"})
        SendMessageW(s.colorFormatCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    SendMessageW(s.colorFormatCombo, CB_SETCURSEL, 0, 0);
    s.opacityLabel = label(0, L"透明 100%");
    s.opacity = slider(kIdOpacity, 0, 100, 100);
    editorshell::AttachPropertyTrackbarFullRepaint(s.opacity);
    s.clusterLabel = label(kIdClusterLabel, L"范围 35");
    s.clusterRange = slider(kIdClusterRange, 0, 100, 35);
    editorshell::AttachPropertyTrackbarFullRepaint(s.clusterRange);
    s.resetButton = button(kIdReset, L"重置");

    s.tree = CreateWindowExW(0, WC_TREEVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
        TVS_HASBUTTONS | TVS_HASLINES | TVS_LINESATROOT | TVS_SHOWSELALWAYS | TVS_CHECKBOXES | TVS_FULLROWSELECT | TVS_INFOTIP,
        0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdTree)), s.instance, nullptr);
    SetFont(s.tree, font);
    TreeView_SetBkColor(s.tree, editorshell::kPanelColor);
    TreeView_SetTextColor(s.tree, editorshell::kTextColor);
    TreeView_SetItemHeight(s.tree, std::max(28, UiPx(s.hwnd, 36)));
    s.selectionCount = label(kIdSelectionCount, L"未选择");

    s.closeButton = button(kIdClose, L"退出"); s.undoButton = button(kIdUndo, L"撤回"); s.redoButton = button(kIdRedo, L"重做");
    s.fitViewButton = button(kIdFitView, L"内容居中");
    s.fitArtworkButton = button(kIdFitArtwork, L"适应内容");
    s.zoom100Button = button(kIdZoom100, L"100%");
    s.scaleCombo = CreateWindowExW(0, WC_COMBOBOXW, L"", WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST,
        0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdScale)), s.instance, nullptr); SetFont(s.scaleCombo, font);
    for (const wchar_t* text : {L"导出 1×", L"导出 2×", L"导出 4×"}) SendMessageW(s.scaleCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    SendMessageW(s.scaleCombo, CB_SETCURSEL, 0, 0);
    s.exportButton = button(kIdExport, L"导出选中");
    s.exportGroupChildrenButton = button(kIdExportGroupChildren, L"导出子项");
    s.photoshopButton = button(kIdPhotoshop, L"Photoshop");
    s.status = label(kIdStatus, L"正在解析 AI 元素…");
    ApplyWorkspaceFonts(s);
    UpdateClusterLabel(s);
    ApplyToolMode(s, ToolMode::SelectMove);
    UpdateButtons(s);
}

bool DrawOwnerButton(const WorkspaceState& s, DRAWITEMSTRUCT* dis) {
    if (!dis || dis->CtlType != ODT_BUTTON || !dis->hDC) return false;
    const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
    const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
    const int id = GetDlgCtrlID(dis->hwndItem);
    const bool activeTool =
        (id == kIdSelectTool && s.toolMode == ToolMode::SelectMove) ||
        (id == kIdColorTool && s.toolMode == ToolMode::SingleColor) ||
        (id == kIdClusterTool && s.toolMode == ToolMode::ColorCluster) ||
        (id == kIdTransformTool && s.toolMode == ToolMode::Transform);
    RECT r = dis->rcItem;
    const bool hovered = !disabled &&
        (s.hoveredOwnerDrawButton == dis->hwndItem ||
         (dis->itemState & ODS_HOTLIGHT) != 0 || GetCapture() == dis->hwndItem);
    wchar_t caption[128]{};
    GetWindowTextW(dis->hwndItem, caption, static_cast<int>(std::size(caption)));
    const bool exitAction = wcsncmp(caption, L"退出", 2) == 0;
    const auto visual = editorshell::ResolveButtonVisual(
        !disabled, pressed, activeTool, hovered, exitAction);
    const int buttonRadius = std::max(4, UiPx(s.hwnd, 10));
    editorshell::DrawButtonFrame(dis->hDC, r, buttonRadius, visual);

    if (id == kIdColorSwatch && s.targetColor.valid) {
        RECT swatch = r;
        const int inset = std::max(3, UiPx(s.hwnd, 5));
        InflateRect(&swatch, -inset, -inset);
        HBRUSH brush = CreateSolidBrush(RGB(s.targetColor.r, s.targetColor.g, s.targetColor.b));
        const HGDIOBJ oldBrush = SelectObject(dis->hDC, brush);
        const HGDIOBJ oldPen = SelectObject(dis->hDC, GetStockObject(NULL_PEN));
        RoundRect(dis->hDC, swatch.left, swatch.top, swatch.right, swatch.bottom,
                  std::max(3, buttonRadius / 2), std::max(3, buttonRadius / 2));
        SelectObject(dis->hDC, oldPen);
        SelectObject(dis->hDC, oldBrush);
        DeleteObject(brush);
    }

    if (id == kIdColorSwatch && !s.targetColor.valid) {
        const int extent = UiPx(s.hwnd, 18);
        RECT glyph{(r.left+r.right-extent)/2, (r.top+r.bottom-extent)/2,
            (r.left+r.right+extent)/2, (r.top+r.bottom+extent)/2};
        editorshell::DrawToolGlyph(dis->hDC, glyph, visual.text, editorshell::ToolGlyph::Color);
    }
    if (id != kIdColorSwatch) {
        editorshell::ToolGlyph glyph = editorshell::ToolGlyph::Select;
        bool drawGlyph = true;
        switch (id) {
            case kIdSelectTool: glyph = editorshell::ToolGlyph::Select; break;
            case kIdColorTool: glyph = editorshell::ToolGlyph::Color; break;
            case kIdClusterTool: glyph = editorshell::ToolGlyph::Cluster; break;
            case kIdTransformTool: glyph = editorshell::ToolGlyph::Transform; break;
            case kIdUndo: glyph = editorshell::ToolGlyph::Undo; break;
            case kIdRedo: glyph = editorshell::ToolGlyph::Redo; break;
            case kIdMoreCommands: glyph = editorshell::ToolGlyph::Menu; break;
            case kIdClose: glyph = editorshell::ToolGlyph::Exit; break;
            case kIdPrevPage: glyph = editorshell::ToolGlyph::ChevronLeft; break;
            case kIdNextPage: glyph = editorshell::ToolGlyph::ChevronRight; break;
            default: drawGlyph = false; break;
        }
        if (drawGlyph) {
            const int glyphSize = UiPx(s.hwnd, (id == kIdPrevPage || id == kIdNextPage) ? 18 : editorshell::kToolGlyphExtent);
            RECT glyphRect{(r.left+r.right-glyphSize)/2,(r.top+r.bottom-glyphSize)/2,
                (r.left+r.right+glyphSize)/2,(r.top+r.bottom+glyphSize)/2};
            editorshell::DrawToolGlyph(dis->hDC,glyphRect,visual.text,glyph);
        }
        SetBkMode(dis->hDC, TRANSPARENT);
        SetTextColor(dis->hDC, visual.text);
        SelectObject(dis->hDC, UiFont(s));
        if (!drawGlyph) DrawTextW(dis->hDC, caption, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    if ((dis->itemState & ODS_FOCUS) != 0 && !disabled) {
        RECT focus = r; const int focusInset = std::max(2, UiPx(s.hwnd, 4));
        InflateRect(&focus, -focusInset, -focusInset); DrawFocusRect(dis->hDC, &focus);
    }
    return true;
}

void ApplyWorkspaceFonts(WorkspaceState& s) {
    const HFONT font = UiFont(s);
    for (HWND h : {s.tree, s.closeButton, s.exportButton, s.photoshopButton, s.undoButton, s.redoButton,
                   s.prevButton, s.nextButton, s.scaleCombo, s.exposure, s.contrast, s.saturation, s.hue,
                   s.opacity, s.resetButton, s.status, s.pageLabel, s.adjustmentTitle, s.selectToolButton,
                   s.colorToolButton, s.clusterToolButton, s.transformToolButton, s.elementsTitle, s.searchEdit,
                   s.colorFormatCombo, s.colorValueEdit, s.colorSwatchButton, s.clusterRange, s.clusterLabel,
                   s.fitViewButton, s.fitArtworkButton, s.zoom100Button, s.exportGroupChildrenButton,
                   s.moreCommandsButton, s.selectionCount, s.exposureLabel, s.contrastLabel,
                   s.saturationLabel, s.hueLabel, s.opacityLabel}) SetFont(h, font);
    for (HWND title : {s.elementsTitle, s.adjustmentTitle}) SetFont(title, s.sectionFont ? s.sectionFont : font);
    const int margin = std::max(1, UiPx(s.hwnd, 6));
    for (HWND edit : {s.searchEdit, s.colorValueEdit})
        if (edit) SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(margin, margin));
    if (s.tree) TreeView_SetItemHeight(s.tree, std::max(28, UiPx(s.hwnd, 36)));
}

RECT TreeExportRect(const WorkspaceState& s, HTREEITEM item) {
    RECT row{};
    if (!s.tree || !item || !TreeView_GetItemRect(s.tree, item, &row, FALSE)) return RECT{};
    RECT client{}; GetClientRect(s.tree, &client);
    const int size = std::max(22, UiPx(s.hwnd, 24));
    const int inset = std::max(3, UiPx(s.hwnd, 4));
    const int rowTop = static_cast<int>(row.top);
    const int rowHeight = static_cast<int>(row.bottom - row.top);
    const int topInset = PositiveInt((rowHeight - size) / 2);
    const int top = rowTop + topInset;
    return RECT{client.right - size - inset, top, client.right - inset, top + size};
}

bool TreeHighContrastEnabled() noexcept {
    HIGHCONTRASTW contrast{sizeof(contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
        (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

void DrawTreeRowActions(const WorkspaceState& s, NMTVCUSTOMDRAW* draw) {
    if (!draw || !draw->nmcd.hdc) return;
    const auto item = reinterpret_cast<HTREEITEM>(draw->nmcd.dwItemSpec);
    const auto it = s.idByItem.find(item);
    if (it == s.idByItem.end()) return;
    const bool selected = std::find(s.selection.begin(), s.selection.end(), it->second) != s.selection.end();
    RECT action = TreeExportRect(s, item);
    if (action.right <= action.left || action.bottom <= action.top) return;
    // The export affordance is a real existing row action, not a text glyph.
    const bool highContrast = TreeHighContrastEnabled();
    const COLORREF background = highContrast ? GetSysColor(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW) :
        (selected ? editorshell::kToolSelectedFill : editorshell::kPanelColor);
    const COLORREF ink = highContrast ? GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT) :
        (selected ? editorshell::kToolSelectedText : editorshell::kTextPrimary);
    // Native tree labels can extend underneath the existing row-export action.
    // Ellipsize only the text rectangle; leave disclosure/checkbox hit areas intact.
    RECT labelRect{};
    if (TreeView_GetItemRect(s.tree, item, &labelRect, TRUE) &&
        labelRect.left < action.left && labelRect.right > action.left) {
        const auto* element = FindElement(s, it->second);
        if (element) {
            labelRect.right = action.left;
            const int saved = SaveDC(draw->nmcd.hdc);
            if (saved) {
                IntersectClipRect(draw->nmcd.hdc, labelRect.left, labelRect.top, labelRect.right, labelRect.bottom);
                HBRUSH labelBg = CreateSolidBrush(background);
                if (labelBg) { FillRect(draw->nmcd.hdc, &labelRect, labelBg); DeleteObject(labelBg); }
                SetBkMode(draw->nmcd.hdc, TRANSPARENT);
                SelectObject(draw->nmcd.hdc, UiFont(s));
                SetTextColor(draw->nmcd.hdc, ink);
                labelRect.right = std::max(labelRect.left, labelRect.right - UiPx(s.hwnd, 3));
                const auto label = TreeElementLabel(*element);
                DrawTextW(draw->nmcd.hdc, label.c_str(), -1, &labelRect,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                if ((draw->nmcd.uItemState & CDIS_FOCUS) && GetFocus() == s.tree)
                    DrawFocusRect(draw->nmcd.hdc, &labelRect);
                RestoreDC(draw->nmcd.hdc, saved);
            }
        }
    }
    HBRUSH bg = CreateSolidBrush(background);
    FillRect(draw->nmcd.hdc, &action, bg); DeleteObject(bg);
    RECT glyph = action;
    const int pad = std::max(2, UiPx(s.hwnd, 4));
    InflateRect(&glyph, -pad, -pad);
    qiewer::lucide::Draw(draw->nmcd.hdc, glyph, qiewer::lucide::Icon::Download,
        highContrast ? ink : (selected ? editorshell::kToolSelectedText : editorshell::kNeutralIcon));
}
