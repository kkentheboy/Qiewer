void SetHoveredOwnerDrawCombo(WorkspaceState& s, HWND combo) noexcept {
    if (s.hoveredOwnerDrawCombo == combo) return;
    const HWND prev = s.hoveredOwnerDrawCombo;
    s.hoveredOwnerDrawCombo = combo;
    if (prev && IsWindow(prev)) InvalidateRect(prev, nullptr, FALSE);
    if (combo && IsWindow(combo)) InvalidateRect(combo, nullptr, FALSE);
}

LRESULT CALLBACK OwnerDrawComboSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData) {
    auto* s = reinterpret_cast<WorkspaceState*>(refData);
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            if (dc && s) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                const int w = rc.right - rc.left;
                const int h = rc.bottom - rc.top;
                if (w > 0 && h > 0) {
                    HDC memDc = CreateCompatibleDC(dc);
                    HBITMAP memBmp = memDc ? CreateCompatibleBitmap(dc, w, h) : nullptr;
                    HGDIOBJ oldBmp = (memDc && memBmp) ? SelectObject(memDc, memBmp) : nullptr;
                    const bool offscreen = memDc && memBmp && oldBmp;
                    if (memDc && !offscreen) {
                        if (memBmp) DeleteObject(memBmp);
                        DeleteDC(memDc);
                        memDc = nullptr;
                        memBmp = nullptr;
                    }
                    HDC targetDc = offscreen ? memDc : dc;
                    const RECT surface{0, 0, w, h};
                    const bool enabled = IsWindowEnabled(hwnd) != FALSE;
                    const bool dropped = SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != 0;
                    const bool focused = enabled && (GetFocus() == hwnd || dropped);
                    const bool hovered = enabled && s->hoveredOwnerDrawCombo == hwnd;
                    const COLORREF base = s->hasPropertyCard ? editorshell::kSurfaceCard : editorshell::kPanelColor;
                    const COLORREF fill = enabled ? editorshell::kSurfaceCard : editorshell::kGroupBg;
                    const COLORREF border = !enabled ? editorshell::kDividerColor
                        : focused ? editorshell::kToolAccent
                        : hovered ? editorshell::kToolSelectedBorder : editorshell::kControlBorder;
                    const float scale = static_cast<float>(WorkspaceDpi(s->hwnd)) / 96.0f;
                    editorshell::PaintSmoothRoundRect(
                        targetDc, surface,
                        static_cast<float>(UiPx(s->hwnd, editorshell::kInputRadius)),
                        base, true, fill, true, border, std::max(1.0f, scale));
                    const LRESULT sel = SendMessageW(hwnd, CB_GETCURSEL, 0, 0);
                    if (sel >= 0) {
                        const LRESULT len = SendMessageW(hwnd, CB_GETLBTEXTLEN, static_cast<WPARAM>(sel), 0);
                        if (len > 0 && len < 256) {
                            std::wstring itemText(static_cast<std::size_t>(len) + 1u, L'\0');
                            SendMessageW(hwnd, CB_GETLBTEXT, static_cast<WPARAM>(sel),
                                reinterpret_cast<LPARAM>(itemText.data()));
                            itemText.resize(static_cast<std::size_t>(len));
                            RECT textRc = surface;
                            textRc.left += UiPx(s->hwnd, 10);
                            textRc.right -= UiPx(s->hwnd, 24);
                            SetBkMode(targetDc, TRANSPARENT);
                            SetTextColor(targetDc, enabled ? editorshell::kTextPrimary : editorshell::kTextDisabled);
                            const HGDIOBJ oldFont = SelectObject(targetDc, UiFont(*s));
                            DrawTextW(targetDc, itemText.c_str(), -1, &textRc,
                                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                            SelectObject(targetDc, oldFont);
                        }
                    }
                    const int iconSize = std::max(10, UiPx(s->hwnd, 14));
                    const int iconX = surface.right - UiPx(s->hwnd, 7) - iconSize;
                    const int iconY = (surface.bottom - iconSize) / 2;
                    qiewer::lucide::Draw(targetDc, RECT{iconX, iconY, iconX + iconSize, iconY + iconSize},
                        qiewer::lucide::Icon::ChevronDown,
                        enabled ? editorshell::kNeutralIcon : editorshell::kTextDisabled);
                    if (offscreen) {
                        BitBlt(dc, 0, 0, w, h, memDc, 0, 0, SRCCOPY);
                        SelectObject(memDc, oldBmp);
                        DeleteObject(memBmp);
                        DeleteDC(memDc);
                    }
                }
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_MOUSEMOVE:
            if (s) {
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&track);
                SetHoveredOwnerDrawCombo(*s, hwnd);
            }
            break;
        case WM_MOUSELEAVE:
            if (s && s->hoveredOwnerDrawCombo == hwnd) SetHoveredOwnerDrawCombo(*s, nullptr);
            break;
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        case WM_ENABLE:
        case CB_SETCURSEL:
        case CB_SHOWDROPDOWN: {
            const LRESULT res = DefSubclassProc(hwnd, msg, wParam, lParam);
            InvalidateRect(hwnd, nullptr, FALSE);
            return res;
        }
        case WM_NCDESTROY:
            if (s && s->hoveredOwnerDrawCombo == hwnd) s->hoveredOwnerDrawCombo = nullptr;
            RemoveWindowSubclass(hwnd, OwnerDrawComboSubclassProc, subclassId);
            break;
        default:
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void UpdateOwnerDrawComboItemHeights(WorkspaceState& s) noexcept {
    const int itemH = std::max(20, UiPx(s.hwnd, 26));
    for (HWND combo : {s.colorFormatCombo, s.scaleCombo}) {
        if (!combo || !IsWindow(combo)) continue;
        SendMessageW(combo, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), itemH);
        SendMessageW(combo, CB_SETITEMHEIGHT, 0, itemH);
    }
}

void TrackOwnerDrawCombo(WorkspaceState& s, HWND combo) noexcept {
    if (!combo) return;
    const int itemH = std::max(20, UiPx(s.hwnd, 26));
    SendMessageW(combo, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), itemH);
    SendMessageW(combo, CB_SETITEMHEIGHT, 0, itemH);
    SetWindowSubclass(combo, OwnerDrawComboSubclassProc, kOwnerDrawComboSubclassId,
        reinterpret_cast<DWORD_PTR>(&s));
}

bool DrawOwnerComboItem(const WorkspaceState& s, DRAWITEMSTRUCT* draw) {
    if (!draw || draw->CtlType != ODT_COMBOBOX || !draw->hDC) return false;
    if (draw->CtlID != kIdColorFormat && draw->CtlID != kIdScale) return false;
    const bool selected = (draw->itemState & ODS_SELECTED) != 0;
    const bool disabled = (draw->itemState & ODS_DISABLED) != 0;
    const COLORREF bg = selected ? editorshell::kToolSelectedFill : editorshell::kSurfaceCard;
    HBRUSH fill = CreateSolidBrush(bg);
    if (fill) {
        FillRect(draw->hDC, &draw->rcItem, fill);
        DeleteObject(fill);
    }
    if (draw->itemID != static_cast<UINT>(-1)) {
        const LRESULT len = SendMessageW(draw->hwndItem, CB_GETLBTEXTLEN, draw->itemID, 0);
        if (len > 0 && len < 256) {
            std::wstring text(static_cast<std::size_t>(len) + 1u, L'\0');
            SendMessageW(draw->hwndItem, CB_GETLBTEXT, draw->itemID, reinterpret_cast<LPARAM>(text.data()));
            text.resize(static_cast<std::size_t>(len));
            RECT textRc = draw->rcItem;
            textRc.left += UiPx(s.hwnd, 10);
            textRc.right -= UiPx(s.hwnd, 8);
            SetBkMode(draw->hDC, TRANSPARENT);
            SetTextColor(draw->hDC, disabled ? editorshell::kTextDisabled
                : (selected ? editorshell::kToolSelectedText : editorshell::kTextPrimary));
            const HGDIOBJ oldFont = SelectObject(draw->hDC, UiFont(s));
            DrawTextW(draw->hDC, text.c_str(), -1, &textRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            SelectObject(draw->hDC, oldFont);
        }
    }
    return true;
}

LRESULT CALLBACK TreeHoverSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData) {
    auto* s = reinterpret_cast<WorkspaceState*>(refData);
    switch (msg) {
        case WM_MOUSEMOVE:
            if (s) {
                TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
                TrackMouseEvent(&track);
                TVHITTESTINFO hit{};
                hit.pt = POINT{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
                TreeView_HitTest(hwnd, &hit);
                if (hit.hItem != s->hoveredTreeItem) {
                    const HTREEITEM prev = s->hoveredTreeItem;
                    s->hoveredTreeItem = hit.hItem;
                    RECT r{};
                    if (prev && TreeView_GetItemRect(hwnd, prev, &r, FALSE)) InvalidateRect(hwnd, &r, FALSE);
                    if (hit.hItem && TreeView_GetItemRect(hwnd, hit.hItem, &r, FALSE)) InvalidateRect(hwnd, &r, FALSE);
                }
            }
            break;
        case WM_MOUSELEAVE:
            if (s && s->hoveredTreeItem) {
                const HTREEITEM prev = s->hoveredTreeItem;
                s->hoveredTreeItem = nullptr;
                RECT r{};
                if (TreeView_GetItemRect(hwnd, prev, &r, FALSE)) InvalidateRect(hwnd, &r, FALSE);
            }
            break;
        case WM_NCDESTROY:
            if (s) s->hoveredTreeItem = nullptr;
            RemoveWindowSubclass(hwnd, TreeHoverSubclassProc, subclassId);
            break;
        default:
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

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
    auto edit = [&](int id, COLORREF baseColor) {
        HWND h = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
            0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), s.instance, nullptr);
        SetFont(h, font);
        fasticc::EnableCenteredEditRoundedBorder(h, baseColor);
        return h; };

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

    s.elementsTitle = label(kIdElementsTitle, L"图层 / 元素");
    s.filterButton = button(kIdElementFilter, L"筛选");
    s.searchEdit = edit(kIdSearch, editorshell::kPanelColor);
    SendMessageW(s.searchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索元素 / 分组 / 颜色"));

    // Legacy adjustment controls are retained but hidden so existing saved/history
    // behavior is not silently removed while the AI editor moves to the PSD hierarchy.
    s.exposureLabel = label(0, L"曝光"); s.contrastLabel = label(0, L"对比");
    s.saturationLabel = label(0, L"饱和"); s.hueLabel = label(0, L"色相");
    s.exposure = slider(kIdExposure, -200, 200, 0); s.contrast = slider(kIdContrast, -100, 100, 0);
    s.saturation = slider(kIdSaturation, 0, 200, 100); s.hue = slider(kIdHue, -180, 180, 0);

    s.colorSwatchButton = button(kIdColorSwatch, L"选择颜色");
    s.colorValueEdit = edit(kIdColorValue, editorshell::kSurfaceCard);
    s.colorFormatCombo = CreateWindowExW(0, WC_COMBOBOXW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
        0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdColorFormat)), s.instance, nullptr);
    SetFont(s.colorFormatCombo, font);
    TrackOwnerDrawCombo(s, s.colorFormatCombo);
    SetWindowSubclass(s.colorValueEdit, ColorInputSubclassProc, kColorInputSubclassId, 0);
    SetWindowSubclass(s.colorFormatCombo, ColorInputSubclassProc, kColorInputSubclassId, 0);
    for (const wchar_t* text : {L"HEX", L"RGB", L"HSL", L"HSV", L"CMYK*", L"Lab D65", L"OKLCH"})
        SendMessageW(s.colorFormatCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text));
    SendMessageW(s.colorFormatCombo, CB_SETCURSEL, 0, 0);
    s.opacityLabel = label(0, L"透明 100%");
    s.opacity = slider(kIdOpacity, 0, 100, 100);
    editorshell::AttachPropertyTrackbarFullRepaint(s.opacity);
    s.clusterLabel = label(0, L"范围 35");
    s.clusterRange = slider(kIdClusterRange, 0, 100, 35);
    editorshell::AttachPropertyTrackbarFullRepaint(s.clusterRange);
    s.resetButton = button(kIdReset, L"重置");

    s.tree = CreateWindowExW(0, WC_TREEVIEWW, L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP |
        TVS_SHOWSELALWAYS | TVS_FULLROWSELECT | TVS_INFOTIP,
        0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdTree)), s.instance, nullptr);
    SetFont(s.tree, font);
    TreeView_SetBkColor(s.tree, editorshell::kPanelColor);
    TreeView_SetTextColor(s.tree, editorshell::kTextColor);
    TreeView_SetItemHeight(s.tree, std::max(30, UiPx(s.hwnd, 36)));
    TreeView_SetIndent(s.tree, std::max(10, UiPx(s.hwnd, 14)));
    SetWindowSubclass(s.tree, TreeHoverSubclassProc, kTreeHoverSubclassId, reinterpret_cast<DWORD_PTR>(&s));
    s.selectionCount = label(kIdSelectionCount, L"未选择");

    s.closeButton = button(kIdClose, L"退出"); s.undoButton = button(kIdUndo, L"撤回"); s.redoButton = button(kIdRedo, L"重做");
    s.fitViewButton = button(kIdFitView, L"内容居中");
    s.fitArtworkButton = button(kIdFitArtwork, L"适应内容");
    s.zoom100Button = button(kIdZoom100, L"100%");
    s.scaleCombo = CreateWindowExW(0, WC_COMBOBOXW, L"",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS,
        0,0,0,0, s.hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdScale)), s.instance, nullptr);
    SetFont(s.scaleCombo, font);
    TrackOwnerDrawCombo(s, s.scaleCombo);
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
    const bool focused = (dis->itemState & ODS_FOCUS) != 0;
    const int id = GetDlgCtrlID(dis->hwndItem);
    const bool hovered = !disabled &&
        (s.hoveredOwnerDrawButton == dis->hwndItem ||
         (dis->itemState & ODS_HOTLIGHT) != 0 || GetCapture() == dis->hwndItem);
    RECT r = dis->rcItem;
    const float scale = static_cast<float>(WorkspaceDpi(s.hwnd)) / 96.0f;

    if (id == kIdElementFilter) {
        const bool filterActive = s.elementFilter != ElementFilterKind::All;
        const COLORREF fFill = disabled ? editorshell::kGroupBg
            : pressed ? editorshell::kBrandPressedFill
            : hovered ? editorshell::kBrandHoverFill
            : (filterActive ? editorshell::kBrandLightFill : editorshell::kSurfaceCard);
        const COLORREF fBorder = disabled ? editorshell::kDividerColor
            : (focused ? editorshell::kPrimarySubmit
            : ((pressed || hovered || filterActive) ? editorshell::kBrandLightBorder
            : editorshell::kControlBorder));
        const COLORREF fInk = disabled ? editorshell::kTextDisabled
            : ((filterActive || hovered || pressed) ? editorshell::kBrandLightText
            : editorshell::kNeutralIcon);
        editorshell::PaintSmoothRoundRect(
            dis->hDC, r, static_cast<float>(UiPx(s.hwnd, editorshell::kInputRadius)),
            editorshell::kPanelColor, true, fFill, true, fBorder, std::max(1.0f, scale));
        const auto fIcon = s.elementFilter == ElementFilterKind::Group ? qiewer::lucide::Icon::FolderOpen
            : s.elementFilter == ElementFilterKind::Path ? qiewer::lucide::Icon::Shapes
            : s.elementFilter == ElementFilterKind::Text ? qiewer::lucide::Icon::Type
            : s.elementFilter == ElementFilterKind::Image ? qiewer::lucide::Icon::Image
            : s.elementFilter == ElementFilterKind::Shading ? qiewer::lucide::Icon::WandSparkles
            : s.elementFilter == ElementFilterKind::WithFill ? qiewer::lucide::Icon::Paintbrush
            : qiewer::lucide::Icon::TableOfContents;
        const int iconSz = std::max(12, UiPx(s.hwnd, 14));
        const int chevSz = std::max(8, UiPx(s.hwnd, 10));
        const int cy = (r.top + r.bottom) / 2;
        const int totalW = iconSz + UiPx(s.hwnd, 2) + chevSz;
        const int startX = (r.left + r.right - totalW) / 2;
        qiewer::lucide::Draw(dis->hDC,
            RECT{startX, cy - iconSz / 2, startX + iconSz, cy - iconSz / 2 + iconSz},
            fIcon, fInk, qiewer::lucide::kDefaultStrokeWidth);
        qiewer::lucide::Draw(dis->hDC,
            RECT{startX + iconSz + UiPx(s.hwnd, 2), cy - chevSz / 2,
                 startX + totalW, cy - chevSz / 2 + chevSz},
            qiewer::lucide::Icon::ChevronDown, fInk, qiewer::lucide::kDefaultStrokeWidth);
        return true;
    }

    const bool activeTool =
        (id == kIdSelectTool && s.toolMode == ToolMode::SelectMove) ||
        (id == kIdColorTool && s.toolMode == ToolMode::SingleColor) ||
        (id == kIdClusterTool && s.toolMode == ToolMode::ColorCluster) ||
        (id == kIdTransformTool && s.toolMode == ToolMode::Transform);
    wchar_t caption[128]{};
    GetWindowTextW(dis->hwndItem, caption, static_cast<int>(std::size(caption)));
    const bool exitAction = wcsncmp(caption, L"退出", 2) == 0;
    const bool primarySubmit = (id == kIdExport);
    const int buttonRadius = std::max(4, UiPx(s.hwnd, (id == kIdColorSwatch) ? editorshell::kInputRadius : editorshell::kButtonRadius));
    if (primarySubmit) {
        const COLORREF base = s.hasPropertyCard ? editorshell::kSurfaceCard : editorshell::kPanelColor;
        const COLORREF fill = disabled ? editorshell::ToColorRef(fasticc::UiPalette::kPrimarySubmitDisabled)
            : pressed ? editorshell::kPrimarySubmitPress
            : hovered ? editorshell::kPrimarySubmitHover : editorshell::kPrimarySubmit;
        editorshell::PaintSmoothRoundRect(
            dis->hDC, r, static_cast<float>(UiPx(s.hwnd, 7)),
            base, true, fill, true, fill, std::max(1.0f, scale));
        SetBkMode(dis->hDC, TRANSPARENT);
        SetTextColor(dis->hDC, disabled ? editorshell::kTextDisabled : RGB(255, 255, 255));
        SelectObject(dis->hDC, UiFont(s));
        DrawTextW(dis->hDC, caption, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        if (focused && !disabled) {
            RECT focus = r; InflateRect(&focus, -UiPx(s.hwnd, 3), -UiPx(s.hwnd, 3));
            DrawFocusRect(dis->hDC, &focus);
        }
        return true;
    }

    const bool isHeaderAction = (id == kIdUndo || id == kIdRedo);
    const auto visual = editorshell::ResolveButtonVisual(
        !disabled, pressed, activeTool, hovered, exitAction);
    editorshell::DrawButtonFrame(dis->hDC, r, buttonRadius, visual,
        isHeaderAction ? editorshell::kSurfaceCard : editorshell::kPanelColor);

    if (id == kIdColorSwatch && s.targetColor.valid) {
        RECT swatch = r;
        const int inset = std::max(3, UiPx(s.hwnd, 4));
        InflateRect(&swatch, -inset, -inset);
        editorshell::PaintSmoothRoundRect(
            dis->hDC, swatch, static_cast<float>(std::max(2, UiPx(s.hwnd, 3))),
            visual.background, true, RGB(s.targetColor.r, s.targetColor.g, s.targetColor.b),
            true, editorshell::kControlBorder, std::max(1.0f, scale));
    }

    if (id == kIdColorSwatch && !s.targetColor.valid) {
        const int extent = UiPx(s.hwnd, 16);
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
            const int glyphSize = UiPx(s.hwnd, (id == kIdPrevPage || id == kIdNextPage || isHeaderAction) ? 16 : editorshell::kToolGlyphExtent);
            RECT glyphRect{(r.left+r.right-glyphSize)/2,(r.top+r.bottom-glyphSize)/2,
                (r.left+r.right+glyphSize)/2,(r.top+r.bottom+glyphSize)/2};
            editorshell::DrawToolGlyph(dis->hDC,glyphRect,visual.text,glyph);
        }
        SetBkMode(dis->hDC, TRANSPARENT);
        SetTextColor(dis->hDC, visual.text);
        SelectObject(dis->hDC, UiFont(s));
        if (!drawGlyph) DrawTextW(dis->hDC, caption, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    if (focused && !disabled) {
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
                   s.filterButton, s.colorFormatCombo, s.colorValueEdit, s.colorSwatchButton, s.clusterRange, s.clusterLabel,
                   s.fitViewButton, s.fitArtworkButton, s.zoom100Button, s.exportGroupChildrenButton,
                   s.moreCommandsButton, s.selectionCount, s.exposureLabel, s.contrastLabel,
                   s.saturationLabel, s.hueLabel, s.opacityLabel}) SetFont(h, font);
    for (HWND title : {s.elementsTitle, s.adjustmentTitle}) SetFont(title, s.sectionFont ? s.sectionFont : font);
    const int margin = std::max(1, UiPx(s.hwnd, 6));
    for (HWND edit : {s.searchEdit, s.colorValueEdit})
        if (edit) SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN, MAKELPARAM(margin, margin));
    if (s.tree) {
        TreeView_SetItemHeight(s.tree, std::max(30, UiPx(s.hwnd, 36)));
        TreeView_SetIndent(s.tree, std::max(10, UiPx(s.hwnd, 14)));
    }
    UpdateOwnerDrawComboItemHeights(s);
}

RECT TreeExportRect(const WorkspaceState& s, HTREEITEM item) {
    RECT row{};
    if (!s.tree || !item || !TreeView_GetItemRect(s.tree, item, &row, FALSE)) return RECT{};
    RECT client{}; GetClientRect(s.tree, &client);
    const int size = std::max(20, UiPx(s.hwnd, 22));
    const int inset = std::max(5, UiPx(s.hwnd, 7));
    const int rowHeight = static_cast<int>(row.bottom - row.top);
    const int top = static_cast<int>(row.top) + PositiveInt((rowHeight - size) / 2);
    return RECT{client.right - size - inset, top, client.right - inset, top + size};
}

RECT TreeVisibilityRect(const WorkspaceState& s, HTREEITEM item) {
    const RECT exp = TreeExportRect(s, item);
    if (exp.right <= exp.left) return RECT{};
    const int size = static_cast<int>(exp.right - exp.left);
    const int gap = std::max(2, UiPx(s.hwnd, 2));
    return RECT{exp.left - gap - size, exp.top, exp.left - gap, exp.bottom};
}

RECT TreeChevronRect(const WorkspaceState& s, HTREEITEM item) {
    RECT row{};
    if (!s.tree || !item || !TreeView_GetItemRect(s.tree, item, &row, FALSE)) return RECT{};
    const auto it = s.idByItem.find(item);
    if (it == s.idByItem.end()) return RECT{};
    const auto* element = FindElement(s, it->second);
    if (!element || !element->hasChildren) return RECT{};
    const int depth = std::min<int>(static_cast<int>(element->depth), 6);
    const int left = static_cast<int>(row.left) + UiPx(s.hwnd, 8) + depth * UiPx(s.hwnd, 12);
    const int size = std::max(14, UiPx(s.hwnd, 16));
    const int rowHeight = static_cast<int>(row.bottom - row.top);
    const int top = static_cast<int>(row.top) + PositiveInt((rowHeight - size) / 2);
    return RECT{left, top, left + size, top + size};
}

bool TreeHighContrastEnabled() noexcept {
    HIGHCONTRASTW contrast{sizeof(contrast)};
    return SystemParametersInfoW(SPI_GETHIGHCONTRAST, sizeof(contrast), &contrast, 0) &&
        (contrast.dwFlags & HCF_HIGHCONTRASTON) != 0;
}

bool IsClusterRelatedElement(const WorkspaceState& s, const AiElementSnapshot& element) noexcept {
    if (s.toolMode != ToolMode::ColorCluster || !s.clusterBaseColor.valid ||
        !ElementSupportsDirectFillColorEdit(element)) return false;
    const auto sourceIt = s.clusterSourceColors.find(element.id);
    if (sourceIt == s.clusterSourceColors.end()) return false;
    const int range = s.clusterRange ? static_cast<int>(SendMessageW(s.clusterRange, TBM_GETPOS, 0, 0)) : 35;
    const double threshold = 0.003 + static_cast<double>(std::clamp(range, 0, 100)) / 100.0 * 0.35;
    return OklabDistance(sourceIt->second, s.clusterBaseColor) <= threshold;
}

void DrawTreeRowActions(const WorkspaceState& s, NMTVCUSTOMDRAW* draw) {
    if (!draw || !draw->nmcd.hdc || !s.tree) return;
    const auto item = reinterpret_cast<HTREEITEM>(draw->nmcd.dwItemSpec);
    RECT row{};
    if (!item || !TreeView_GetItemRect(s.tree, item, &row, FALSE)) return;
    const int rowW = std::max(1, static_cast<int>(row.right - row.left));
    const int rowH = std::max(1, static_cast<int>(row.bottom - row.top));

    HDC memDc = CreateCompatibleDC(draw->nmcd.hdc);
    HBITMAP memBmp = memDc ? CreateCompatibleBitmap(draw->nmcd.hdc, rowW, rowH) : nullptr;
    HGDIOBJ oldMemBmp = (memDc && memBmp) ? SelectObject(memDc, memBmp) : nullptr;
    const bool buffered = oldMemBmp && oldMemBmp != HGDI_ERROR;
    HDC dc = buffered ? memDc : draw->nmcd.hdc;
    const int ox = buffered ? -static_cast<int>(row.left) : 0;
    const int oy = buffered ? -static_cast<int>(row.top) : 0;
    const auto toLocal = [ox, oy](const RECT& r) -> RECT {
        return RECT{r.left + ox, r.top + oy, r.right + ox, r.bottom + oy};
    };
    const RECT localRow = toLocal(row);

    const bool highContrast = TreeHighContrastEnabled();
    const COLORREF panelBg = highContrast ? GetSysColor(COLOR_WINDOW) : editorshell::kPanelColor;
    HBRUSH panelBrush = CreateSolidBrush(panelBg);
    if (panelBrush) { FillRect(dc, &localRow, panelBrush); DeleteObject(panelBrush); }

    const auto it = s.idByItem.find(item);
    if (it == s.idByItem.end()) {
        // Overflow hint row
        wchar_t buf[256]{};
        TVITEMW tvi{};
        tvi.mask = TVIF_TEXT;
        tvi.hItem = item;
        tvi.pszText = buf;
        tvi.cchTextMax = static_cast<int>(std::size(buf));
        TreeView_GetItem(s.tree, &tvi);
        RECT textRc = localRow;
        textRc.left += UiPx(s.hwnd, 12);
        textRc.right -= UiPx(s.hwnd, 8);
        SetBkMode(dc, TRANSPARENT);
        SetTextColor(dc, highContrast ? GetSysColor(COLOR_GRAYTEXT) : editorshell::kTextSecondary);
        SelectObject(dc, UiFont(s));
        DrawTextW(dc, buf, -1, &textRc, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
        if (buffered) {
            BitBlt(draw->nmcd.hdc, row.left, row.top, rowW, rowH, memDc, 0, 0, SRCCOPY);
            SelectObject(memDc, oldMemBmp);
        }
        if (memBmp) DeleteObject(memBmp);
        if (memDc) DeleteDC(memDc);
        return;
    }

    const auto* element = FindElement(s, it->second);
    if (!element) {
        if (buffered) { SelectObject(memDc, oldMemBmp); }
        if (memBmp) DeleteObject(memBmp);
        if (memDc) DeleteDC(memDc);
        return;
    }

    const bool selected = std::find(s.selection.begin(), s.selection.end(), it->second) != s.selection.end();
    const bool related = !selected && IsClusterRelatedElement(s, *element);
    const bool hovered = !selected && s.hoveredTreeItem == item;
    const float scale = static_cast<float>(WorkspaceDpi(s.hwnd)) / 96.0f;

    RECT card = localRow;
    InflateRect(&card, -UiPx(s.hwnd, 2), -UiPx(s.hwnd, 1));
    const COLORREF cardFill = highContrast ? GetSysColor(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW)
        : selected ? editorshell::kToolSelectedFill
        : related ? editorshell::kBrandHoverFill
        : hovered ? editorshell::kToolbarHoverFill
        : element->visible ? editorshell::kSurfaceCard : RGB(0xED, 0xED, 0xF0);
    const COLORREF cardBorder = highContrast ? GetSysColor(selected ? COLOR_HIGHLIGHT : COLOR_WINDOW)
        : selected ? editorshell::kToolSelectedBorder
        : related ? editorshell::kBrandLightBorder
        : hovered ? editorshell::kBrandLightBorder
        : editorshell::kDividerColor;
    if (highContrast) {
        HBRUSH b = CreateSolidBrush(cardFill);
        if (b) { FillRect(dc, &card, b); DeleteObject(b); }
    } else {
        editorshell::PaintSmoothRoundRect(
            dc, card, 6.0f * scale, panelBg, true, cardFill, true, cardBorder, std::max(1.0f, scale));
    }

    const COLORREF ink = highContrast ? GetSysColor(selected ? COLOR_HIGHLIGHTTEXT : COLOR_WINDOWTEXT)
        : selected ? editorshell::kToolSelectedText
        : element->visible ? editorshell::kTextPrimary : RGB(0x8C, 0x8C, 0x94);
    const COLORREF mutedInk = highContrast ? ink
        : selected ? editorshell::kToolSelectedText : editorshell::kTextSecondary;

    const int depth = std::min<int>(static_cast<int>(element->depth), 6);
    int cursorX = localRow.left + UiPx(s.hwnd, 8) + depth * UiPx(s.hwnd, 12);

    // Disclosure chevron for groups
    const int chevSz = std::max(12, UiPx(s.hwnd, 14));
    if (element->hasChildren) {
        const RECT chevRc = toLocal(TreeChevronRect(s, item));
        const UINT state = TreeView_GetItemState(s.tree, item, TVIS_EXPANDED);
        const bool expanded = (state & TVIS_EXPANDED) != 0;
        const int cy = (chevRc.top + chevRc.bottom) / 2;
        const int cx = (chevRc.left + chevRc.right) / 2;
        qiewer::lucide::Draw(dc, RECT{cx - chevSz / 2, cy - chevSz / 2, cx + chevSz / 2, cy + chevSz / 2},
            expanded ? qiewer::lucide::Icon::ChevronDown : qiewer::lucide::Icon::ChevronRight,
            highContrast ? ink : editorshell::kNeutralIcon, qiewer::lucide::kDefaultStrokeWidth);
        cursorX = chevRc.right + UiPx(s.hwnd, 2);
    } else {
        cursorX += std::max(14, UiPx(s.hwnd, 16)) + UiPx(s.hwnd, 2);
    }

    // Swatch or type icon
    const int glyphSz = std::max(14, UiPx(s.hwnd, 16));
    const int glyphTop = (localRow.top + localRow.bottom - glyphSz) / 2;
    const RECT glyphRc{cursorX, glyphTop, cursorX + glyphSz, glyphTop + glyphSz};
    if (ElementSupportsDirectFillColorEdit(*element) && !highContrast) {
        editorshell::PaintSmoothRoundRect(
            dc, glyphRc, 3.0f * scale, cardFill,
            true, RGB(element->fillColor.r, element->fillColor.g, element->fillColor.b),
            true, editorshell::kControlBorder, std::max(1.0f, scale));
    } else {
        const auto typeIcon = element->type == AiElementType::Group ? qiewer::lucide::Icon::FolderOpen
            : element->type == AiElementType::Text ? qiewer::lucide::Icon::Type
            : element->type == AiElementType::Image ? qiewer::lucide::Icon::Image
            : element->type == AiElementType::Shading ? qiewer::lucide::Icon::WandSparkles
            : qiewer::lucide::Icon::Shapes;
        qiewer::lucide::Draw(dc, glyphRc, typeIcon,
            highContrast ? ink : (selected ? editorshell::kToolSelectedText : editorshell::kNeutralIcon),
            qiewer::lucide::kDefaultStrokeWidth);
    }
    cursorX = glyphRc.right + UiPx(s.hwnd, 7);

    // Right actions: Eye (visibility) + Download (export row)
    const RECT exportRc = toLocal(TreeExportRect(s, item));
    const RECT visRc = toLocal(TreeVisibilityRect(s, item));
    const int actionIconSz = std::max(12, UiPx(s.hwnd, 14));
    const auto drawActionIcon = [&](const RECT& box, qiewer::lucide::Icon icon, COLORREF color) {
        const int cx = (box.left + box.right) / 2;
        const int cy = (box.top + box.bottom) / 2;
        qiewer::lucide::Draw(dc,
            RECT{cx - actionIconSz / 2, cy - actionIconSz / 2, cx + actionIconSz / 2, cy + actionIconSz / 2},
            icon, color, qiewer::lucide::kDefaultStrokeWidth);
    };
    drawActionIcon(visRc,
        element->visible ? qiewer::lucide::Icon::Eye : qiewer::lucide::Icon::EyeOff,
        highContrast ? ink : (!element->visible ? editorshell::kTextDisabled
            : (hovered || selected ? editorshell::kToolSelectedText : editorshell::kNeutralIcon)));
    if (hovered || selected) {
        drawActionIcon(exportRc, qiewer::lucide::Icon::Download,
            highContrast ? ink : (selected ? editorshell::kToolSelectedText : editorshell::kNeutralIcon));
    }

    // Muted type tag before actions when there is enough room
    const int textRightLimit = visRc.left - UiPx(s.hwnd, 4);
    const wchar_t* typeText = AiElementTypeLabel(element->type);
    const int typeTagW = UiPx(s.hwnd, 32);
    int nameRight = textRightLimit;
    SetBkMode(dc, TRANSPARENT);
    SelectObject(dc, UiFont(s));
    if (textRightLimit - cursorX > UiPx(s.hwnd, 110)) {
        RECT tagRc{textRightLimit - typeTagW, localRow.top, textRightLimit, localRow.bottom};
        SetTextColor(dc, mutedInk);
        DrawTextW(dc, typeText, -1, &tagRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        nameRight = tagRc.left - UiPx(s.hwnd, 4);
    }

    RECT nameRc{cursorX, localRow.top, std::max(cursorX, nameRight), localRow.bottom};
    SetTextColor(dc, ink);
    DrawTextW(dc, element->name.c_str(), -1, &nameRc,
        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);

    if (buffered) {
        BitBlt(draw->nmcd.hdc, row.left, row.top, rowW, rowH, memDc, 0, 0, SRCCOPY);
        SelectObject(memDc, oldMemBmp);
    }
    if (memBmp) DeleteObject(memBmp);
    if (memDc) DeleteDC(memDc);
}
