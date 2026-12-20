void OnFontSelectionChanged() {
    if (g_loadingUi || !g_doc || g_selectedLayer < 0) return;
    fasticc::ScopedPerformanceStage timing(
        fasticc::PerformanceStage::PsdTextInput,
        CurrentPsdMetricsContext(
            g_previewGeneration.load(std::memory_order_relaxed), g_selectedLayer));

    int sel = static_cast<int>(SendMessageW(g_fontCombo, CB_GETCURSEL, 0, 0));
    if (sel < 0) return;
    LRESULT data = SendMessageW(g_fontCombo, CB_GETITEMDATA, sel, 0);
    if (data < 0 || static_cast<size_t>(data) >= g_fonts.size()) return;
    if (!BeginPendingTextEdit()) return;

    auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
    const auto& chosen = g_fonts[static_cast<size_t>(data)].postscript;
    g_recentFontPs.erase(std::remove_if(g_recentFontPs.begin(), g_recentFontPs.end(),
        [&](const std::wstring& value) { return _wcsicmp(value.c_str(), chosen.c_str()) == 0; }),
        g_recentFontPs.end());
    g_recentFontPs.insert(g_recentFontPs.begin(), chosen);
    if (g_recentFontPs.size() > 12) g_recentFontPs.resize(12);

    bool sameAsOnlyOriginal =
        li.originalFonts.size() == 1 &&
        IsSameInstalledFontIdentity(li.originalFonts[0], chosen);

    if (sameAsOnlyOriginal) {
        // Preserve the exact PSD font metadata spelling/resource index.
        // Do not rewrite it merely because DirectWrite exposes an alias.
        li.chosenFontPs.reset();
        li.fontChanged = false;
    } else {
        li.chosenFontPs = chosen;
        li.fontChanged = true;
    }
    RecomputeTextLayerDirty(li);
    UpdateFontStatusForLayer(li);
    RefreshUnifiedLayerRow(UnifiedLayerKind::Text, static_cast<size_t>(g_selectedLayer));
    UpdateDirtyStatus();
    RefreshTextOverflowWarningUi();
    ScheduleExactPreviewAsync();
}

UINT PsdWorkspaceDpi(HWND hwnd) noexcept {
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    if (PsdControlledGuiValidationMode()) {
        const UINT overrideDpi = g_controlledDpiOverride.load(std::memory_order_acquire);
        if (overrideDpi >= 96u) return overrideDpi;
    }
#endif
    const UINT dpi = hwnd ? GetDpiForWindow(hwnd) : 96u;
    return dpi == 0u ? 96u : dpi;
}

int PsdUiPx(HWND hwnd, int logical) noexcept {
    return MulDiv(logical, static_cast<int>(PsdWorkspaceDpi(hwnd)), 96);
}

void InvalidateOwnerDrawButton(HWND button) noexcept {
    if (button && IsWindow(button)) InvalidateRect(button, nullptr, FALSE);
}

void SetHoveredOwnerDrawButton(HWND button) noexcept {
    if (g_hoveredOwnerDrawButton == button) return;
    const HWND previous = g_hoveredOwnerDrawButton;
    g_hoveredOwnerDrawButton = button;
    InvalidateOwnerDrawButton(previous);
    InvalidateOwnerDrawButton(button);
}

LRESULT CALLBACK OwnerDrawButtonHoverSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR) {
    if ((msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK || msg == WM_LBUTTONUP) &&
        g_popupToggleGuard.HandleButtonMouseMessage(hwnd, msg)) {
        return 0;
    }
    switch (msg) {
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
            SetHoveredOwnerDrawButton(hwnd);
            break;
        }
        case WM_MOUSELEAVE:
            if (g_hoveredOwnerDrawButton == hwnd) SetHoveredOwnerDrawButton(nullptr);
            break;
        case WM_NCDESTROY:
            if (g_hoveredOwnerDrawButton == hwnd) SetHoveredOwnerDrawButton(nullptr);
            RemoveWindowSubclass(hwnd, OwnerDrawButtonHoverSubclassProc, subclassId);
            break;
        default:
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void TrackOwnerDrawButton(HWND button) noexcept {
    if (button) SetWindowSubclass(button, OwnerDrawButtonHoverSubclassProc,
                                  kOwnerDrawButtonHoverSubclassId, 0);
}

void RecreatePsdUiFont(HWND hwnd) {
    const int fontHeight = -std::max(12, PsdUiPx(hwnd, qiewer::editorshell::kBodyFontLogicalPx));
    HFONT replacement = CreateFontW(fontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Microsoft YaHei UI");
    if (!replacement) return;
    HFONT previous = g_uiFont;
    g_uiFont = replacement;
    EnumChildWindows(hwnd, [](HWND child, LPARAM fontParam) -> BOOL {
        SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(fontParam), TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(g_uiFont));
    if (previous) DeleteObject(previous);
}


void SetWorkspaceTool(PsdWorkspaceTool tool) {
    if (tool == g_workspaceTool) return;
    if (g_textEditPending && tool != PsdWorkspaceTool::Text) {
        SetFocus(g_textEdit);
        return;
    }
    FinishPsdImageInteraction();
    g_propertyScroll = 0;
    g_workspaceTool = tool;
    if (tool == PsdWorkspaceTool::Batch) PopulateBatchList();
    const BOOL batchReady = (tool == PsdWorkspaceTool::Batch && PsdCanMutate()) ? TRUE : FALSE;
    for (HWND control : {g_batchSearchEdit, g_batchFilterCombo, g_batchNewContentEdit,
                         g_batchStageButton, g_batchCancelButton, g_batchConfirmButton,
                         g_batchList}) {
        if (control) EnableWindow(control, batchReady);
    }
    if (g_batchChooseImageButton) {
        const auto selectedBatch = SelectedBatchRef();
        EnableWindow(g_batchChooseImageButton,
            batchReady && selectedBatch && selectedBatch->first == UnifiedLayerKind::Image);
    }
    if (tool == PsdWorkspaceTool::Text && g_editorMode != 0) {
        const auto selected = CurrentUnifiedSelectionRef();
        if (selected && selected->kind == UnifiedLayerKind::Text) {
            SetEditorMode(0);
            LoadLayerIntoUi(static_cast<int>(selected->sourceIndex));
        }
    } else if ((tool == PsdWorkspaceTool::ImageReplace || tool == PsdWorkspaceTool::Transform) &&
               g_editorMode != 1) {
        const auto selected = CurrentUnifiedSelectionRef();
        if (selected && selected->kind == UnifiedLayerKind::Image) {
            SetEditorMode(1);
            LoadImageLayerIntoUi(static_cast<int>(selected->sourceIndex));
        }
    }
    Layout(g_hwnd);
    // Layout repaints the preview/chrome and the affected child controls. Do not
    // invalidate the full workspace on a tool switch: that erased canvas causes
    // the visible whole-window flash on rapid PSD editing clicks.
}

void RunPsdLayerRowAction(const UnifiedLayerRef& ref, PsdLayerRowAction action) {
    if (!g_doc || action == PsdLayerRowAction::None) return;
    const std::wstring disabled = PsdLayerActionDisabledReason(ref, action);
    if (!disabled.empty()) {
        SetPsdOperationStatus(disabled);
        return;
    }
    if (action == PsdLayerRowAction::EditContent) {
        SetWorkspaceTool(PsdWorkspaceTool::Text);
        if (g_selectedLayer == static_cast<int>(ref.sourceIndex) && g_textEdit) SetFocus(g_textEdit);
        return;
    }
    if (action == PsdLayerRowAction::ReplaceContent || action == PsdLayerRowAction::ReplaceSource) {
        SetWorkspaceTool(PsdWorkspaceTool::ImageReplace);
        if (g_selectedImageLayer == static_cast<int>(ref.sourceIndex)) ChooseReplacementImage();
        return;
    }
    if (action == PsdLayerRowAction::Move) {
        SetWorkspaceTool(PsdWorkspaceTool::SelectMove);
        if (g_imagePreview) SetFocus(g_imagePreview);
        SetPsdOperationStatus(g_clippingMoveMode == PsdClippingMoveMode::Linked
            ? L"移动模式：拖动选中图层或使用方向键；关联移动将同时移动可变换的剪贴子图层。"
            : L"移动模式：拖动选中图层或使用方向键；剪贴子图层保持独立坐标。");
        return;
    }
    if (action == PsdLayerRowAction::Scale) {
        if (ref.group) {
            SetWorkspaceTool(PsdWorkspaceTool::Transform);
            LoadGroupLayerIntoUi(ref);
            if (g_imageScaleTrack) SetFocus(g_imageScaleTrack);
            SetPsdOperationStatus(L"组缩放模式：使用滑轨或 W/H 数值等比缩放图层组，一次提交一条历史。");
        } else {
            SetWorkspaceTool(PsdWorkspaceTool::ImageReplace);
            if (g_imageScaleTrack) SetFocus(g_imageScaleTrack);
            SetPsdOperationStatus(L"可在下方属性区使用缩放滑轨或数值调整图层；滚轮只缩放画布。");
        }
        return;
    }
    if (action == PsdLayerRowAction::Reset) {
        if (ref.kind == UnifiedLayerKind::Text) {
            if (g_textEditPending) ConfirmPendingTextEdit();
            if (!g_doc || g_selectedLayer != static_cast<int>(ref.sourceIndex)) return;
            auto baseline = SnapshotPsdDocument(static_cast<int>(ref.sourceIndex));
            if (!baseline) return;
            auto& li = g_doc->info(ref.sourceIndex);
            li.translationX = 0;
            li.translationY = 0;
            li.dirty = li.nameChanged || HasVisualTextChange(li);
            if (CommitOperationFromBaseline(std::move(baseline), L"复位文字位置")) {
                LoadLayerIntoUi(static_cast<int>(ref.sourceIndex));
                ScheduleExactPreviewAsync();
            } else {
                LoadLayerIntoUi(static_cast<int>(ref.sourceIndex));
            }
            UpdateDirtyStatus();
        } else if (ref.kind == UnifiedLayerKind::Image &&
                   g_selectedImageLayer == static_cast<int>(ref.sourceIndex)) {
            ResetCurrentImageTransform();
        }
        return;
    }
    if (action == PsdLayerRowAction::Import) {
        SetPsdOperationStatus(disabled);
    }
}

LRESULT CALLBACK LayerListSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR) {
    switch (msg) {
        case WM_LBUTTONDOWN: {
            if (!g_doc || g_textEditPending) break;
            const LRESULT hit = SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, lParam);
            if (HIWORD(hit)) break;
            const int row = static_cast<int>(LOWORD(hit));
            const int selected = static_cast<int>(SendMessageW(hwnd, LB_GETCURSEL, 0, 0));
            if (row < 0 || row != selected || static_cast<size_t>(row) >= g_unifiedLayers.size()) break;
            RECT item{};
            if (SendMessageW(hwnd, LB_GETITEMRECT, static_cast<WPARAM>(row),
                    reinterpret_cast<LPARAM>(&item)) == LB_ERR) break;
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const auto hits = BuildPsdLayerRowActionHits(g_unifiedLayers[static_cast<size_t>(row)], item);
            for (const auto& button : hits) {
                if (!PtInRect(&button.rect, point)) continue;
                if (button.enabled) RunPsdLayerRowAction(g_unifiedLayers[static_cast<size_t>(row)], button.action);
                else SetPsdOperationStatus(button.reason);
                return 0;
            }
            break;
        }
        case WM_SETCURSOR: {
            if (LOWORD(lParam) == HTCLIENT) {
                POINT point{};
                if (GetCursorPos(&point) && ScreenToClient(hwnd, &point)) {
                    const LRESULT hit = SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, MAKELPARAM(point.x, point.y));
                    const int row = HIWORD(hit) ? -1 : static_cast<int>(LOWORD(hit));
                    if (row >= 0 && row == static_cast<int>(SendMessageW(hwnd, LB_GETCURSEL, 0, 0)) &&
                        static_cast<size_t>(row) < g_unifiedLayers.size()) {
                        RECT item{};
                        if (SendMessageW(hwnd, LB_GETITEMRECT, static_cast<WPARAM>(row),
                                reinterpret_cast<LPARAM>(&item)) != LB_ERR) {
                            for (const auto& button : BuildPsdLayerRowActionHits(
                                     g_unifiedLayers[static_cast<size_t>(row)], item)) {
                                if (PtInRect(&button.rect, point)) {
                                    SetCursor(LoadCursorW(nullptr, button.enabled ? IDC_HAND : IDC_ARROW));
                                    return TRUE;
                                }
                            }
                        }
                    }
                }
            }
            break;
        }
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, LayerListSubclassProc, subclassId);
            break;
        default:
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

bool ScrollPropertyWheel(WPARAM wParam, LPARAM lParam) {
    POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
    if (!g_hwnd || !g_propertyScrollBar || g_propertyScrollMaximum <= 0 ||
        !(GetWindowLongPtrW(g_propertyScrollBar, GWL_STYLE) & WS_VISIBLE)) return false;
    ScreenToClient(g_hwnd, &point);
    if (!PtInRect(&g_rightPropertiesRect, point)) return false;
    const int delta = GET_WHEEL_DELTA_WPARAM(wParam);
    if (!delta) return false;
    // Reuse the Inspector's native scroll command and logical row step. A
    // wheel over panel chrome must never scale the selected document image.
    const int steps = std::max(1, std::abs(delta) / WHEEL_DELTA);
    for (int i = 0; i < steps; ++i) {
        SendMessageW(g_hwnd, WM_VSCROLL,
            delta > 0 ? SB_LINEUP : SB_LINEDOWN,
            reinterpret_cast<LPARAM>(g_propertyScrollBar));
    }
    return true;
}

void Layout(HWND hwnd) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int clientW = std::max(1, static_cast<int>(rc.right - rc.left));
    const int clientH = std::max(1, static_cast<int>(rc.bottom - rc.top));
    const UINT dpi = PsdWorkspaceDpi(hwnd);
    const auto px = [dpi](int logical) noexcept {
        return MulDiv(logical, static_cast<int>(dpi), 96);
    };
    const auto makeRect = [&px](int left, int top, int right, int bottom) noexcept {
        return RECT{px(left), px(top), px(right), px(bottom)};
    };
    HDWP deferred = BeginDeferWindowPos(64);
    const auto move = [&px, &deferred](HWND control, int x, int y, int width, int height, BOOL) {
        if (!control) return;
        const int pxX = px(x), pxY = px(y);
        const int pxW = std::max(1, px(width)), pxH = std::max(1, px(height));
        if (deferred) {
            deferred = DeferWindowPos(deferred, control, nullptr, pxX, pxY, pxW, pxH,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOREDRAW);
        } else {
            SetWindowPos(control, nullptr, pxX, pxY, pxW, pxH,
                SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOREDRAW);
        }
    };
    std::vector<std::pair<HWND, bool>> visibilityChanges;
    const auto setVisible = [&visibilityChanges](HWND control, bool visible) {
        if (!control) return;
        for (auto& change : visibilityChanges) {
            if (change.first == control) {
                change.second = visible;
                return;
            }
        }
        visibilityChanges.emplace_back(control, visible);
    };
    // All editor layout math is authored in the same 96-DPI logical units as
    // Qiewer's main toolbar, then converted exactly once at the HWND boundary.
    // This prevents the PSD workspace from collapsing into tiny controls on 4K/
    // 150-250% displays while keeping the host image rectangle in device pixels.
    const int w = std::max(1, MulDiv(clientW, 96, static_cast<int>(dpi)));
    const int h = std::max(1, MulDiv(clientH, 96, static_cast<int>(dpi)));
    const RECT oldLeftPanelRect = g_leftPanelRect;
    const RECT oldTopPanelRect = g_topPanelRect;
    const RECT oldRightPanelRect = g_rightPanelRect;
    const RECT oldBottomPanelRect = g_bottomPanelRect;
    const RECT oldBatchPanelRect = g_batchPanelRect;
    const RECT oldCanvasRect = g_canvasRect;
    // Panel chrome is painted atomically by the preview surface. The legacy
    // STATIC helper windows stay hidden for the entire layout pass so they can
    // never flash above/below the preview during WM_SIZE/WM_DPICHANGED.
    for (HWND panel : {g_leftPanelBg, g_topPanelBg, g_rightPanelBg, g_bottomPanelBg, g_batchPanelBg}) {
        if (panel) setVisible(panel, false);
    }
    const int margin = qiewer::editorshell::kMargin;
    const int toolW = qiewer::editorshell::kRailWidth;
    const int toolButtonH = qiewer::editorshell::kToolButtonHeight;
    const int toolGap = qiewer::editorshell::kControlGap;
    const int bottomH = qiewer::editorshell::kBottomPanelHeight;
    const int bottomY = std::max(0, h - bottomH);
    const int rightW = std::min(qiewer::editorshell::kInspectorWidth,
        std::max(220, w - toolW - 1));
    if (g_layerList) SendMessageW(g_layerList, LB_SETITEMHEIGHT, 0,
        static_cast<LPARAM>(px(78)));
    const int canvasLeft = toolW;
    const int rightX = std::max(canvasLeft + 1, w - rightW);
    const int canvasRight = rightX;
    const int rightTop = 0;
    const auto split = qiewer::editorshell::BuildInspectorSplit(RECT{rightX,rightTop,rightX+rightW,bottomY},
        g_historyHeight,g_historyCollapsed);
    g_inspectorSplit = {makeRect(split.upper.left,split.upper.top,split.upper.right,split.upper.bottom),
        makeRect(split.divider.left,split.divider.top,split.divider.right,split.divider.bottom),
        makeRect(split.header.left,split.header.top,split.header.right,split.header.bottom),
        makeRect(split.history.left,split.history.top,split.history.right,split.history.bottom)};
    const int rightBottom = split.upper.bottom;
    const int rightH = std::max(1,rightBottom-rightTop);
    g_canvasRect = makeRect(canvasLeft, 0, canvasRight, bottomY);
    const bool batch = g_workspaceTool == PsdWorkspaceTool::Batch;

    // The PSD preview remains the same full Qiewer surface. The docked shell is
    // painted by that surface while the hollow middle retains the document
    // viewport; entering PSD edit does not create a second top-level owner.
    bool previewResized = false;
    if (g_imagePreview) {
        RECT previewClient{};
        if (!GetClientRect(g_imagePreview, &previewClient) ||
            previewClient.right != clientW || previewClient.bottom != clientH) {
            SetWindowPos(g_imagePreview, nullptr, 0, 0, clientW, clientH,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER | SWP_NOREDRAW);
            previewResized = true;
        }
        // The preview is the single backing surface for canvas + panel chrome.
        // Pin its z-order once per workspace creation; all later Layout() calls
        // preserve that order instead of forcing a z-order transaction on every
        // tool click/resize.
        if (!g_imagePreviewZOrderInitialized) {
            SetWindowPos(g_imagePreview, HWND_BOTTOM, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOREDRAW);
            g_imagePreviewZOrderInitialized = true;
        }
    }

    const int leftX = 0;
    const int leftY = 0;
    g_leftPanelRect = makeRect(leftX, leftY, leftX + toolW, bottomY);
    HWND tools[] = {g_toolSelectMoveButton, g_toolTextButton, g_toolImageButton,
                    g_toolTransformButton, g_toolBatchButton};
    int ty = 5;
    for (HWND tool : tools) {
        move(tool, leftX + 6, ty, toolW - 12, toolButtonH, TRUE);
        ty += toolButtonH + toolGap;
    }

    // Right Layers panel is the fixed inspector dock. Batch content may hide
    // its controls, but the shell remains flush with the right edge through the
    // footer so the image viewport never grows underneath it.
    g_rightPanelRect = makeRect(rightX, rightTop, rightX + rightW, bottomY);
    const int rp = 12;
    move(g_layerSearchEdit, rightX + rp, rightTop + rp, rightW - rp * 2, 30, TRUE);
    const int layersH = std::max(130, rightH * 2 / 5);
    const int layerListH = std::max(36, layersH - 90);
    const int filterW = std::max(40, rightW - rp * 2 - 70);
    move(g_layerViewFilter, rightX + rp, rightTop + 46, filterW, 200, TRUE);
    move(g_layerTargetMenu, rightX + rp + filterW + 4, rightTop + 46, 66, 30, TRUE);
    setVisible(g_layerViewFilter, !batch);
    setVisible(g_layerTargetMenu, !batch);
    g_rightLayersRect = batch ? RECT{} : makeRect(rightX, rightTop, rightX + rightW, rightTop + layersH);
    const int propertiesTop = rightTop + layersH + 8;
    g_rightPropertiesRect = batch ? RECT{} : makeRect(rightX, propertiesTop, rightX + rightW, rightBottom);
    move(g_layerList, rightX + rp, rightTop + 82, rightW - rp * 2, layerListH, TRUE);
    setVisible(g_layerSearchEdit, !batch);
    setVisible(g_layerList, !batch);
    for (HWND control : {g_textContentLabel, g_textEdit, g_textCancelButton, g_textConfirmButton}) setVisible(control, false);

    // Batch options remain an optional overlay inside the hollow center. They
    // are sized from the middle region so they never claim the fixed rails.
    constexpr int topH = qiewer::editorshell::kTopPanelHeight;
    int preferredTopW = 0;
    switch (g_workspaceTool) {
        case PsdWorkspaceTool::Text: preferredTopW = 620; break;
        case PsdWorkspaceTool::ImageReplace: preferredTopW = 780; break;
        case PsdWorkspaceTool::Transform: preferredTopW = 610; break;
        case PsdWorkspaceTool::Batch: preferredTopW = 420; break;
        default: preferredTopW = 0; break;
    }
    const int availableTopW = std::max(0, canvasRight - canvasLeft - margin * 2);
    const int topW = std::min(preferredTopW, availableTopW);
    const bool showTop = topW >= 320 && batch;
    const int topX = canvasLeft + std::max(margin, (canvasRight - canvasLeft - topW) / 2);
    const int topY = margin;
    g_topPanelRect = showTop ? makeRect(topX, topY, topX + topW, topY + topH) : RECT{};

    // Hide every option control first, then expose the active tool's compact set.
    for (HWND hnd : {g_textNameLabel, g_layerNameEdit, g_textFontLabel, g_fontCombo, g_fontSizeLabel,
                     g_fontSizeMinusButton, g_fontSizeEdit, g_fontSizePlusButton, g_textColorButton,
                     g_textAlignCombo, g_imageNameLabel, g_imageNameEdit, g_imageReplaceLabel, g_imagePathEdit,
                     g_imageChooseButton, g_imageFitLabel, g_imageFitCombo, g_imageScaleTrack,
                     g_imageTransformStatus, g_imageResetButton, g_imageOffsetXEdit, g_imageOffsetYEdit,
                     g_imageRotationEdit, g_imageOffsetXLabel, g_imageOffsetYLabel, g_imageRotationLabel,
                     g_containerXEdit, g_containerYEdit, g_containerWEdit, g_containerHEdit, g_containerRotationEdit,
                     g_containerXLabel, g_containerYLabel, g_containerWLabel, g_containerHLabel,
                     g_containerRotationLabel, g_layerAliasLabel, g_containerLockButton,
                     g_clippingIndependentButton, g_clippingLinkedButton, g_clippingCancelButton,
                     g_containerRestoreButton, g_batchSearchEdit, g_batchFilterCombo}) {
        if (hnd) setVisible(hnd, false);
    }
    if (!g_propertyScrollBar || !IsWindow(g_propertyScrollBar)) {
        g_propertyScrollBar = CreateWindowExW(0, L"SCROLLBAR", L"", WS_CHILD | SBS_VERT,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_PROPERTY_SCROLL)), GetModuleHandleW(nullptr), nullptr);
        // Layout creates this after the preview's one-time HWND_BOTTOM pass.
        // Keep its painted track and its actual mouse target above that surface.
        SetWindowPos(g_propertyScrollBar, HWND_TOP, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOREDRAW);
    }
    const int propW = std::max(80, rightW - rp * 2 - 18);
    const auto measureLabelH = [&](HWND control, int minH, int maxH) -> int {
        if (!control) return minH;
        const std::wstring text = GetWindowTextString(control);
        if (text.empty()) return minH;
        HDC hdc = GetDC(hwnd);
        if (!hdc) return minH;
        HGDIOBJ oldFont = g_uiFont ? SelectObject(hdc, g_uiFont) : nullptr;
        RECT calc{0, 0, std::max(1, px(propW)), 0};
        DrawTextW(hdc, text.c_str(), -1, &calc, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
        if (oldFont) SelectObject(hdc, oldFont);
        ReleaseDC(hwnd, hdc);
        const int logicalH = MulDiv(calc.bottom - calc.top, 96, static_cast<int>(dpi)) + 6;
        return std::clamp(logicalH, minH, maxH);
    };
    struct PropertyCell {
        HWND control = nullptr;
        int xOffset = 0;
        int width = 0;
        int yOffset = 0;
        int height = 26;
    };
    struct PropertyRowGroup {
        int height = 26;
        std::vector<PropertyCell> cells;
    };
    std::vector<PropertyRowGroup> layoutGroups;
    std::vector<std::pair<HWND, int>> propertyRows;
    const auto row = [&](HWND control, int height = 26) {
        if (!control) return;
        propertyRows.emplace_back(control, height);
        layoutGroups.push_back(PropertyRowGroup{height, {PropertyCell{control, 0, propW, 0, height}}});
    };
    const auto labeledRow = [&](HWND label, int labelW, HWND field, int height = 26) {
        if (!label && !field) return;
        PropertyRowGroup grp{height, {}};
        const int gap = 6;
        const int lw = std::min(labelW, std::max(24, propW / 2));
        if (label) {
            propertyRows.emplace_back(label, height);
            grp.cells.push_back(PropertyCell{label, 0, lw, 4, std::max(16, height - 6)});
        }
        if (field) {
            propertyRows.emplace_back(field, height);
            grp.cells.push_back(PropertyCell{field, lw + gap, std::max(36, propW - lw - gap), 0, height});
        }
        layoutGroups.push_back(std::move(grp));
    };
    const auto pairLabeledRow = [&](HWND l1, HWND f1, HWND l2, HWND f2, int labelW = 46, int height = 26) {
        PropertyRowGroup grp{height, {}};
        const int colGap = 8;
        const int innerGap = 4;
        const int colW = std::max(60, (propW - colGap) / 2);
        const int lw = std::min(labelW, std::max(24, colW / 2));
        const int fw = std::max(28, colW - lw - innerGap);
        if (l1) { propertyRows.emplace_back(l1, height); grp.cells.push_back(PropertyCell{l1, 0, lw, 4, std::max(16, height - 6)}); }
        if (f1) { propertyRows.emplace_back(f1, height); grp.cells.push_back(PropertyCell{f1, lw + innerGap, fw, 0, height}); }
        const int x2 = colW + colGap;
        if (l2) { propertyRows.emplace_back(l2, height); grp.cells.push_back(PropertyCell{l2, x2, lw, 4, std::max(16, height - 6)}); }
        if (f2) { propertyRows.emplace_back(f2, height); grp.cells.push_back(PropertyCell{f2, x2 + lw + innerGap, std::max(28, propW - x2 - lw - innerGap), 0, height}); }
        layoutGroups.push_back(std::move(grp));
    };
    const auto pairControlsRow = [&](HWND leftCtl, HWND rightCtl, int height = 28, int leftRatioPct = 50) {
        PropertyRowGroup grp{height, {}};
        const int gap = 8;
        const int w1 = std::max(40, (propW - gap) * leftRatioPct / 100);
        const int w2 = std::max(40, propW - gap - w1);
        if (leftCtl) { propertyRows.emplace_back(leftCtl, height); grp.cells.push_back(PropertyCell{leftCtl, 0, w1, 0, height}); }
        if (rightCtl) { propertyRows.emplace_back(rightCtl, height); grp.cells.push_back(PropertyCell{rightCtl, w1 + gap, w2, 0, height}); }
        layoutGroups.push_back(std::move(grp));
    };
    const auto tripleControlsRow = [&](HWND first, HWND second, HWND third, int height = 28) {
        PropertyRowGroup grp{height, {}};
        const int gap = 6;
        const int cellW = std::max(40, (propW - gap * 2) / 3);
        if (first) { propertyRows.emplace_back(first, height); grp.cells.push_back({first, 0, cellW, 0, height}); }
        if (second) { propertyRows.emplace_back(second, height); grp.cells.push_back({second, cellW + gap, cellW, 0, height}); }
        if (third) { propertyRows.emplace_back(third, height); grp.cells.push_back({third, (cellW + gap) * 2, std::max(40, propW - (cellW + gap) * 2), 0, height}); }
        layoutGroups.push_back(std::move(grp));
    };
    setVisible(g_imagePreviewHint, false);
    setVisible(g_layerAliasEdit, false);
    // Keep the editable PSD layer name at the top of the text inspector. At
    // compact heights, transient preview/status and presentation-alias rows
    // must not push this primary field below the initial viewport.
    if (!batch && g_workspaceTool == PsdWorkspaceTool::Text && g_editorMode == 0) {
        row(g_textNameLabel, 18); row(g_layerNameEdit);
    }
    if (!batch && g_imagePreviewSourceNote.find(L"using PSD embedded JPEG thumbnail fallback") != std::wstring::npos)
        row(g_imagePreviewHint, 40);
    if (!batch && g_infoLabel && GetWindowTextLengthW(g_infoLabel) > 0)
        row(g_infoLabel, measureLabelH(g_infoLabel, 20, 96));
    if (!batch && CurrentUnifiedSelectionRef())
        labeledRow(g_layerAliasLabel, 56, g_layerAliasEdit, 24);
    if (!batch && CurrentSelectionHasClippingChildren())
        tripleControlsRow(g_clippingIndependentButton, g_clippingLinkedButton, g_clippingCancelButton, 28);
    if (!batch && g_workspaceTool == PsdWorkspaceTool::Text && g_editorMode == 0) {
        row(g_textFontLabel, 18); row(g_fontCombo, 26);
        {
            PropertyRowGroup grp{26, {}};
            const int lw = 38, btnW = 26, gap = 4;
            const int editW = std::max(48, propW - lw - btnW * 2 - gap * 3);
            if (g_fontSizeLabel) { propertyRows.emplace_back(g_fontSizeLabel, 26); grp.cells.push_back({g_fontSizeLabel, 0, lw, 4, 20}); }
            if (g_fontSizeMinusButton) { propertyRows.emplace_back(g_fontSizeMinusButton, 26); grp.cells.push_back({g_fontSizeMinusButton, lw + gap, btnW, 0, 26}); }
            if (g_fontSizeEdit) { propertyRows.emplace_back(g_fontSizeEdit, 26); grp.cells.push_back({g_fontSizeEdit, lw + gap * 2 + btnW, editW, 0, 26}); }
            if (g_fontSizePlusButton) { propertyRows.emplace_back(g_fontSizePlusButton, 26); grp.cells.push_back({g_fontSizePlusButton, lw + gap * 3 + btnW + editW, btnW, 0, 26}); }
            layoutGroups.push_back(std::move(grp));
        }
        pairControlsRow(g_textColorButton, g_textAlignCombo, 28, 36);
        pairLabeledRow(g_containerXLabel, g_containerXEdit, g_containerYLabel, g_containerYEdit, 44, 26);
        pairLabeledRow(g_containerWLabel, g_containerWEdit, g_containerHLabel, g_containerHEdit, 52, 26);
        row(g_textContentLabel, measureLabelH(g_textContentLabel, 18, 64)); row(g_textEdit, 76);
        row(g_layerFeatureStatus, measureLabelH(g_layerFeatureStatus, 20, 260));
        row(g_fontStatus, measureLabelH(g_fontStatus, 20, 200));
        // Keep the transaction actions last so the Inspector can always scroll
        // to a reachable Confirm/Cancel pair, even with long status messages.
        pairControlsRow(g_textCancelButton, g_textConfirmButton, 28, 50);
    } else if (!batch && g_workspaceTool == PsdWorkspaceTool::ImageReplace && g_editorMode == 1) {
        labeledRow(g_imageNameLabel, 46, g_imageNameEdit, 26);
        row(g_imageChooseButton, 30);
        labeledRow(g_imageFitLabel, 36, g_imageFitCombo, 26);
        row(g_imageTransformStatus, measureLabelH(g_imageTransformStatus, 18, 48));
        row(g_imageScaleTrack, 28);
        pairLabeledRow(g_imageOffsetXLabel, g_imageOffsetXEdit, g_imageOffsetYLabel, g_imageOffsetYEdit, 44, 26);
        {
            PropertyRowGroup grp{26, {}};
            const int lw = 56, btnW = 58, gap = 6;
            const int editW = std::max(44, propW - lw - btnW - gap * 2);
            if (g_imageRotationLabel) { propertyRows.emplace_back(g_imageRotationLabel, 26); grp.cells.push_back({g_imageRotationLabel, 0, lw, 4, 20}); }
            if (g_imageRotationEdit) { propertyRows.emplace_back(g_imageRotationEdit, 26); grp.cells.push_back({g_imageRotationEdit, lw + gap, editW, 0, 26}); }
            if (g_imageResetButton) { propertyRows.emplace_back(g_imageResetButton, 26); grp.cells.push_back({g_imageResetButton, lw + gap * 2 + editW, btnW, 0, 26}); }
            layoutGroups.push_back(std::move(grp));
        }
        row(g_imageStatus, measureLabelH(g_imageStatus, 24, 320));
    } else if (!batch && g_workspaceTool == PsdWorkspaceTool::Transform && g_editorMode == 1) {
        labeledRow(g_imageNameLabel, 46, g_imageNameEdit, 26);
        pairLabeledRow(g_containerXLabel, g_containerXEdit, g_containerYLabel, g_containerYEdit, 44, 26);
        pairLabeledRow(g_containerWLabel, g_containerWEdit, g_containerHLabel, g_containerHEdit, 52, 26);
        labeledRow(g_containerRotationLabel, 56, g_containerRotationEdit, 26);
        pairControlsRow(g_containerLockButton, g_containerRestoreButton, 28, 50);
        row(g_imageStatus, measureLabelH(g_imageStatus, 24, 320));
    } else if (!batch) {
        if (g_editorMode == 1) {
            labeledRow(g_imageNameLabel, 46, g_imageNameEdit, 26);
            pairLabeledRow(g_containerXLabel, g_containerXEdit, g_containerYLabel, g_containerYEdit, 44, 26);
            pairLabeledRow(g_containerWLabel, g_containerWEdit, g_containerHLabel, g_containerHEdit, 52, 26);
            row(g_imageStatus, measureLabelH(g_imageStatus, 24, 320));
        } else {
            if (g_editorMode == 0) {
                pairLabeledRow(g_containerXLabel, g_containerXEdit, g_containerYLabel, g_containerYEdit, 44, 26);
                pairLabeledRow(g_containerWLabel, g_containerWEdit, g_containerHLabel, g_containerHEdit, 52, 26);
            } else if (const auto sel = CurrentUnifiedSelectionRef(); sel && sel->group) {
                pairLabeledRow(g_containerXLabel, g_containerXEdit, g_containerYLabel, g_containerYEdit, 44, 26);
                pairLabeledRow(g_containerWLabel, g_containerWEdit, g_containerHLabel, g_containerHEdit, 52, 26);
                if (g_workspaceTool == PsdWorkspaceTool::Transform ||
                    g_workspaceTool == PsdWorkspaceTool::ImageReplace) {
                    row(g_imageScaleTrack, 28);
                }
            }
            row(g_layerFeatureStatus, measureLabelH(g_layerFeatureStatus, 24, 260));
        }
    }
    for (HWND control : {g_textNameLabel, g_textFontLabel, g_fontSizeLabel, g_imageNameLabel, g_imageNameEdit,
            g_imageStatus, g_layerFeatureStatus, g_fontStatus, g_imageTransformStatus}) setVisible(control, false);
    const int rowGap = 6;
    int propertyContentHeight = 12;
    for (const auto& grp : layoutGroups) propertyContentHeight += grp.height + rowGap;
    const int propertyViewportHeight = std::max(1, rightBottom - propertiesTop - 12);
    g_propertyScrollMaximum = std::max(0, propertyContentHeight - propertyViewportHeight);
    g_propertyScroll = std::clamp(g_propertyScroll, 0, g_propertyScrollMaximum);
    int propertyY = propertiesTop + 6 - g_propertyScroll;
    for (const auto& grp : layoutGroups) {
        const bool fits = propertyY + grp.height > propertiesTop + 2 && propertyY < rightBottom - 2;
        // Combo drop-down height is execution-local native UI; the closed row
        // participates in the same geometry/scroll/focus decision as other fields.
        for (const auto& cell : grp.cells) {
            const bool combo = cell.control == g_fontCombo || cell.control == g_textAlignCombo || cell.control == g_imageFitCombo;
            move(cell.control, rightX + rp + cell.xOffset, propertyY + cell.yOffset,
                 cell.width, combo ? 220 : cell.height, TRUE);
            setVisible(cell.control, fits);
        }
        propertyY += grp.height + rowGap;
    }
    move(g_propertyScrollBar, rightX + rightW - 22, propertiesTop + 4, 14, propertyViewportHeight, TRUE);
    setVisible(g_propertyScrollBar, !batch && g_propertyScrollMaximum > 0);
    SCROLLINFO propertyScrollInfo{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
    propertyScrollInfo.nMin = 0; propertyScrollInfo.nMax = propertyContentHeight - 1;
    propertyScrollInfo.nPage = propertyViewportHeight; propertyScrollInfo.nPos = g_propertyScroll;
    SetScrollInfo(g_propertyScrollBar, SB_CTL, &propertyScrollInfo, TRUE);
    if (showTop) {
        move(g_batchSearchEdit, topX + 12, topY + 11, std::max(140, topW - 154), 28, TRUE); setVisible(g_batchSearchEdit, true);
        move(g_batchFilterCombo, topX + topW - 132, topY + 11, 120, 180, TRUE); setVisible(g_batchFilterCombo, true);
    }

    // Batch owns the content area while active. Keep its overlay inside the
    // hollow middle above the footer; the right inspector remains a fixed dock
    // even while its layer controls are hidden for batch mode.
    const int batchLeft = canvasLeft + margin;
    const int batchW = std::min(920, std::max(1, canvasRight - batchLeft - margin));
    const int batchX = batchLeft;
    const int batchTop = 72;
    const int batchBottomLimit = std::max(batchTop + 260, bottomY - margin - 12);
    const int batchH = std::min(560, std::max(260, batchBottomLimit - batchTop));
    const int batchY = batchTop;
    g_batchPanelRect = batch ? makeRect(batchX, batchY, batchX + batchW, batchY + batchH) : RECT{};
    for (HWND hnd : {g_batchList, g_batchNewContentEdit, g_batchChooseImageButton, g_batchStageButton,
                     g_batchCancelButton, g_batchConfirmButton}) if (hnd) setVisible(hnd, batch);
    if (batch) {
        const bool compactBatch = batchW < 500;
        const int actionW = compactBatch ? 72 : 92;
        const int actionGap = 6;
        const int listBottomReserve = compactBatch ? 144 : 112;
        move(g_batchList, batchX + 16, batchY + 16, batchW - 32,
             std::max(80, batchH - listBottomReserve), TRUE);
        if (compactBatch) {
            // Two-row footer keeps every batch action reachable without creating
            // negative edit widths on narrow/DPI-scaled windows.
            move(g_batchNewContentEdit, batchX + 16, batchY + batchH - 116,
                 std::max(80, batchW - 32), 30, TRUE);
            int rowX = batchX + 16;
            move(g_batchChooseImageButton, rowX, batchY + batchH - 80, actionW, 30, TRUE); rowX += actionW + actionGap;
            move(g_batchStageButton, rowX, batchY + batchH - 80, actionW, 30, TRUE);
            move(g_batchCancelButton, batchX + batchW - 16 - actionW * 2 - actionGap,
                 batchY + batchH - 44, actionW, 28, TRUE);
            move(g_batchConfirmButton, batchX + batchW - 16 - actionW,
                 batchY + batchH - 44, actionW, 28, TRUE);
        } else {
            move(g_batchNewContentEdit, batchX + 16, batchY + batchH - 84, batchW - 330, 30, TRUE);
            move(g_batchChooseImageButton, batchX + batchW - 306, batchY + batchH - 86, 92, 32, TRUE);
            move(g_batchStageButton, batchX + batchW - 208, batchY + batchH - 86, 92, 32, TRUE);
            move(g_batchCancelButton, batchX + batchW - 208, batchY + batchH - 46, 92, 30, TRUE);
            move(g_batchConfirmButton, batchX + batchW - 110, batchY + batchH - 46, 94, 30, TRUE);
        }
    }

    g_bottomPanelRect = RECT{};
    for (HWND control : {g_renderToImageButton,g_containerAdjustButton,g_containerRemoveButton,
            g_imageExportButton,g_saveButton,g_saveOriginalButton}) setVisible(control,false);
    if (!g_moreCommandsButton || !IsWindow(g_moreCommandsButton)) {
        g_moreCommandsButton=CreateWindowExW(0,L"BUTTON",L"更多",WS_CHILD|BS_OWNERDRAW,
            0,0,0,0,hwnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_MORE_COMMANDS)),GetModuleHandleW(nullptr),nullptr);
        TrackOwnerDrawButton(g_moreCommandsButton);
        // This control is created after the full-client preview's initial
        // HWND_BOTTOM pass; place it above that surface once at creation.
        SetWindowPos(g_moreCommandsButton,HWND_TOP,0,0,0,0,
            SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOREDRAW);
    }
    SendMessageW(g_moreCommandsButton,WM_SETFONT,reinterpret_cast<WPARAM>(g_uiFont),FALSE);
    const HWND actions[]{g_undoButton,g_redoButton,g_moreCommandsButton,g_closeButton};
    int actionY=bottomY-8-4*(toolButtonH+toolGap)+toolGap;
    for (HWND control : actions) {
        move(control,6,actionY,toolW-12,toolButtonH,TRUE);
        setVisible(control,actionY>=ty);
        actionY+=toolButtonH+toolGap;
    }
    // The save actions already communicate whether the document is dirty. Keep
    // the internal status HWND for existing state updates, but do not draw a
    // detached second strip above the session toolbar.
    setVisible(g_dirtyStatus, false);

    if (deferred) EndDeferWindowPos(deferred);
    bool childVisibilityChanged = false;
    for (const auto& [control, visible] : visibilityChanges) {
        // Compare the child's own layout state even when its workspace is
        // deferred/hidden. Ancestor visibility must not leave retired fields
        // visible or focused when the workspace is shown again.
        if (!control || (((GetWindowLongPtrW(control, GWL_STYLE) & WS_VISIBLE) != 0) == visible)) continue;
        childVisibilityChanged = true;
        if (!visible && GetFocus() == control) SetFocus(hwnd);
        ShowWindow(control, visible ? SW_SHOWNA : SW_HIDE);
    }

    // Keep obsolete form controls absent from the unified surface.
    for (HWND obsolete : {g_pathLabel, g_replaceEdit, g_replaceCurrentButton, g_replaceAllButton,
                          g_fontSearchEdit, g_fontAdobeButton,
                          g_fontGoogleButton, g_fontWebButton,
                          g_imageReplaceLabel, g_imagePathEdit}) {
        if (obsolete && IsWindowVisible(obsolete)) ShowWindow(obsolete, SW_HIDE);
    }
    for (HWND hnd : {g_toolSelectMoveButton, g_toolTextButton, g_toolImageButton, g_toolTransformButton,
                     g_toolBatchButton, g_layerSearchEdit, g_layerViewFilter, g_layerTargetMenu, g_layerAliasEdit, g_layerList, g_textContentLabel, g_textEdit, g_textCancelButton,
                     g_textConfirmButton, g_layerNameEdit, g_fontCombo, g_fontSizeEdit, g_textColorButton,
                     g_textAlignCombo, g_imageChooseButton, g_imageFitCombo, g_imageScaleTrack, g_imageResetButton,
                     g_imageOffsetXEdit, g_imageOffsetYEdit, g_imageRotationEdit, g_containerXEdit, g_containerYEdit, g_containerWEdit, g_containerHEdit, g_containerRotationEdit,
                     g_containerLockButton, g_containerRestoreButton, g_batchSearchEdit, g_batchFilterCombo,
                     g_batchList, g_batchNewContentEdit, g_batchChooseImageButton, g_batchStageButton,
                     g_batchCancelButton, g_batchConfirmButton, g_closeButton, g_saveOriginalButton, g_saveButton,
                     g_undoButton, g_redoButton, g_renderToImageButton, g_imageExportButton,
                     g_containerAdjustButton, g_containerRemoveButton, g_moreCommandsButton, g_dirtyStatus}) {
        if (hnd && IsWindowVisible(hnd)) {
            const UINT repaintFlags = (hnd == g_layerList || hnd == g_batchList)
                ? RDW_INVALIDATE | RDW_ERASE | RDW_FRAME : RDW_INVALIDATE | RDW_NOERASE | RDW_FRAME;
            RedrawWindow(hnd, nullptr, nullptr, repaintFlags);
        }
    }
    // Repaint moved native fields and static labels after the common controls,
    // so no-erase chrome invalidation cannot cancel their background refresh.
    for (const auto& [control, rowHeight] : propertyRows) {
        if (control && IsWindowVisible(control))
            RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_ERASE | RDW_FRAME);
    }
    // The preview owns the panel chrome. Repaint it only when its size or panel
    // geometry/visibility changed; ordinary value edits/tool clicks must not
    // trigger an unconditional full-canvas paint.
    const auto rectChanged = [](const RECT& a, const RECT& b) noexcept {
        return a.left != b.left || a.top != b.top || a.right != b.right || a.bottom != b.bottom;
    };
    const bool chromeGeometryChanged =
        rectChanged(oldCanvasRect, g_canvasRect) ||
        rectChanged(oldLeftPanelRect, g_leftPanelRect) ||
        rectChanged(oldTopPanelRect, g_topPanelRect) ||
        rectChanged(oldRightPanelRect, g_rightPanelRect) ||
        rectChanged(oldBottomPanelRect, g_bottomPanelRect) ||
        rectChanged(oldBatchPanelRect, g_batchPanelRect);
    if (g_imagePreview && (previewResized || chromeGeometryChanged || childVisibilityChanged)) {
        InvalidateRect(g_imagePreview, nullptr, FALSE);
    }
    UpdateDirtyStatus();
}

void PreparePsdCloseInteraction(HWND hwnd) {
    g_historyDividerDragging = false;
    FinishPsdImageInteraction();
    if (GetCapture() == g_imagePreview) ReleaseCapture();
    KillImagePreviewSettleTimer(hwnd);
    // This is only the close *request*. Leave exact preview, recovery and
    // font polling alive until the user accepts close; Cancel keeps editing.
}

void DiscardPsdAsyncMessage(UINT msg, LPARAM lParam) noexcept {
    switch (msg) {
        case WM_APP_PSD_OPEN_READY:
            delete reinterpret_cast<PsdOpenAsyncResult*>(lParam);
            break;
        case WM_APP_PSD_PREVIEW_READY:
            delete reinterpret_cast<PsdInitialPreviewAsyncResult*>(lParam);
            break;
        case WM_APP_IMAGE_PREVIEW_READY:
            delete reinterpret_cast<PreviewAsyncResult*>(lParam);
            break;
        case WM_APP_LAYER_THUMB_READY: {
            std::unique_ptr<LayerThumbReady> ready(reinterpret_cast<LayerThumbReady*>(lParam));
            if (ready) {
                std::lock_guard lock(g_layerThumbMutex);
                g_layerThumbPending.erase(ready->key);
            }
            break;
        }
        default:
            break;
    }
}

void DrainPsdAsyncMessages(HWND hwnd) noexcept {
    if (!hwnd) return;
    MSG pending{};
    while (PeekMessageW(&pending, hwnd, WM_APP_IMAGE_PREVIEW_READY,
                        WM_APP_PSD_PREVIEW_READY, PM_REMOVE)) {
        DiscardPsdAsyncMessage(pending.message, pending.lParam);
    }
}

void BeginPsdExitAnimation(HWND hwnd) {
    if (g_closing || !hwnd || !IsWindow(hwnd)) return;
    SaveLayerViewPreferences();
    g_psdReadiness = PsdWorkspaceReadiness::Closing;

    RECT currentPreviewRect{};
    if (g_imagePreview && IsWindow(g_imagePreview))
        currentPreviewRect = ImagePreviewDrawRect(g_imagePreview);
    const bool currentRectValid = currentPreviewRect.right > currentPreviewRect.left &&
        currentPreviewRect.bottom > currentPreviewRect.top;

    g_closing = true;
    CancelPsdOpenWork();
    CancelLayerThumbWork();
    StopPreviewWorker();
    KillTimer(hwnd, IDT_PSD_FONT_CATALOG);
    KillTimer(hwnd, IDT_PSD_TEXT_FONT_STATUS);
    StopImageScaleFrameTimer();
    KillImagePreviewSettleTimer(hwnd);
    g_entryAnimationStartedAt = 0u;
    if (g_imagePreview) KillTimer(g_imagePreview, IDT_EDITOR_ENTRY_ANIMATION);
    g_historyDividerDragging = false;
    g_previewDragging = false;
    g_previewDragFramePending = false;
    if (GetCapture() == g_imagePreview) ReleaseCapture();
    EnumChildWindows(hwnd, [](HWND child, LPARAM) -> BOOL {
        if (child != g_imagePreview) ShowWindow(child, SW_HIDE);
        return TRUE;
    }, 0);

    if (!g_closeAnimate || !g_animateEntry || !g_hostImageRectValid || !currentRectValid ||
        !g_imagePreview || !IsWindow(g_imagePreview)) {
        DestroyWindow(hwnd);
        return;
    }

    // The reverse transition is allowed to cross the editor rails and
    // inspector because the host image rectangle belongs to the parent view.
    // Expand the backing surface before the first exit paint; otherwise the
    // static docked frame is painted over the growing image on every frame.
    RECT fullClient{};
    GetClientRect(hwnd, &fullClient);
    g_canvasRect = fullClient;
    g_leftPanelRect = RECT{};
    g_topPanelRect = RECT{};
    g_rightPanelRect = RECT{};
    g_rightLayersRect = RECT{};
    g_rightPropertiesRect = RECT{};
    g_bottomPanelRect = RECT{};
    g_batchPanelRect = RECT{};
    g_inspectorSplit = {};

    g_exitAnimationStartRect = currentPreviewRect;
    g_exitAnimationStartedAt = qiewer::editorshell::MonotonicMillisecondsNow();
    g_exitAnimationActive = true;
    SetFocus(g_imagePreview);
    if (!SetTimer(g_imagePreview, IDT_EDITOR_EXIT_ANIMATION, 16, nullptr)) {
        g_exitAnimationActive = false;
        DestroyWindow(hwnd);
        return;
    }
    InvalidateRect(g_imagePreview, nullptr, FALSE);
}

LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (g_closing && (msg == WM_APP_IMAGE_PREVIEW_READY ||
                      msg == WM_APP_LAYER_THUMB_READY ||
                      msg == WM_APP_PSD_OPEN_READY ||
                      msg == WM_APP_PSD_PREVIEW_READY)) {
        DiscardPsdAsyncMessage(msg, lParam);
        return 0;
    }
    if (g_closing && msg == WM_DROPFILES) {
        DragFinish(reinterpret_cast<HDROP>(wParam));
        return 0;
    }
    if (g_closing && msg != WM_PAINT && msg != WM_ERASEBKGND && msg != WM_TIMER &&
        msg != WM_CLOSE && msg != WM_DESTROY && msg != WM_NCDESTROY) {
        return 0;
    }
    if (g_closing && msg == WM_TIMER) return 0;
    switch (msg) {
        case WM_ENABLE:
            if (!wParam && !g_closing) {
                if (g_imageInteractionBaseline || g_previewDragging)
                    CancelPsdImageInteraction();
                if (g_textEditPending) CancelPendingTextEdit();
            }
            break;
        case WM_SHOWWINDOW:
            if (!wParam && !g_closing) {
                if (g_imageInteractionBaseline || g_previewDragging)
                    CancelPsdImageInteraction();
                if (g_textEditPending) CancelPendingTextEdit();
                break;
            }
            if (wParam && !g_closing && g_animateEntry && g_hostImageRectValid &&
                !g_entryAnimationStartedAt && g_imagePreview) {
                g_entryAnimationStartedAt=qiewer::editorshell::MonotonicMillisecondsNow();SetTimer(g_imagePreview,IDT_EDITOR_ENTRY_ANIMATION,16,nullptr);
            }
            break;
        case WM_ERASEBKGND:
            return 1;

        case WM_CTLCOLORSTATIC: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            HWND child = reinterpret_cast<HWND>(lParam);
            SetTextColor(dc, qiewer::editorshell::kTextColor);
            if (child == g_textContentLabel && g_doc && g_selectedLayer >= 0 &&
                static_cast<size_t>(g_selectedLayer) < g_doc->layerCount() &&
                CachedTextOverflowBounds(static_cast<size_t>(g_selectedLayer))) {
                SetTextColor(dc, qiewer::editorshell::kFeedbackError);
            }
            SetBkMode(dc, TRANSPARENT);
            if (child == g_leftPanelBg || child == g_topPanelBg || child == g_rightPanelBg ||
                child == g_bottomPanelBg || child == g_batchPanelBg) {
                SetBkMode(dc, OPAQUE);
                SetBkColor(dc, qiewer::editorshell::kPanelColor);
                return reinterpret_cast<LRESULT>(g_panelBrush);
            }
            return reinterpret_cast<LRESULT>(g_panelBrush);
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, qiewer::editorshell::kTextPrimary);
            SetBkColor(dc, qiewer::editorshell::kSurfaceCard);
            return reinterpret_cast<LRESULT>(g_editBrush);
        }
        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            if (!dis) break;
            if (dis->CtlType == ODT_LISTBOX && dis->CtlID == IDC_LAYER_LIST &&
                dis->itemID != static_cast<UINT>(-1) && dis->itemID < g_unifiedLayers.size()) {
                const auto& ref = g_unifiedLayers[dis->itemID];
                const bool selected = (dis->itemState & ODS_SELECTED) != 0;
                const bool related = !selected && UnifiedLayerRowRelatedToSelection(ref);
                HBRUSH bg = CreateSolidBrush(selected ? qiewer::editorshell::kToolbarSelectedFill :
                    (related ? qiewer::editorshell::kToolbarHoverFill : qiewer::editorshell::kPanelColor));
                FillRect(dis->hDC, &dis->rcItem, bg); DeleteObject(bg);
                if (selected || related) {
                    HBRUSH frame = CreateSolidBrush(qiewer::editorshell::kToolbarSelectedBorder);
                    FrameRect(dis->hDC, &dis->rcItem, frame);
                    DeleteObject(frame);
                }
                const UINT dpi = PsdWorkspaceDpi(g_hwnd);
                const auto px = [dpi](int logical) { return MulDiv(logical, static_cast<int>(dpi), 96); };
                const int indent = static_cast<int>(ref.depth) * px(12);
                RECT thumbRc{dis->rcItem.left + px(10) + indent, dis->rcItem.top + px(5),
                             dis->rcItem.left + px(50) + indent, dis->rcItem.top + px(45)};
                if (ref.kind == UnifiedLayerKind::Other) {
                    RECT selector{dis->rcItem.left + px(4) + indent, dis->rcItem.top + px(5),
                                  dis->rcItem.left + px(14) + indent, dis->rcItem.bottom - px(4)};
                    HBRUSH selectorBrush = CreateSolidBrush(qiewer::editorshell::kBrandAccent);
                    RECT stripe{selector.left + px(2), selector.top + px(8),
                                selector.left + px(4), selector.bottom - px(6)};
                    if (UnifiedLayerIsClippingChild(ref) || selected) FillRect(dis->hDC, &stripe, selectorBrush);
                    DeleteObject(selectorBrush);
                } else if (UnifiedLayerIsClippingChild(ref)) {
                    HBRUSH connector = CreateSolidBrush(qiewer::editorshell::kBrandAccent);
                    RECT line{dis->rcItem.left + indent + px(1), dis->rcItem.top + px(3),
                              dis->rcItem.left + indent + px(3), dis->rcItem.bottom - px(3)};
                    FillRect(dis->hDC, &line, connector);
                    DeleteObject(connector);
                }
                HBRUSH thumbBg = CreateSolidBrush(qiewer::editorshell::kGroupBg);
                FillRect(dis->hDC, &thumbRc, thumbBg);
                DeleteObject(thumbBg);
                if (ref.kind != UnifiedLayerKind::Other) {
                    auto thumb = CachedLayerThumb(ref);
                    if (!thumb) RequestLayerThumbAsync(ref);
                    if (thumb && !thumb->bgra.empty()) {
                        BITMAPINFO bmi{}; bmi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
                        bmi.bmiHeader.biWidth=static_cast<LONG>(thumb->width);
                        bmi.bmiHeader.biHeight=-static_cast<LONG>(thumb->height);
                        bmi.bmiHeader.biPlanes=1; bmi.bmiHeader.biBitCount=32; bmi.bmiHeader.biCompression=BI_RGB;
                        const int tw=thumbRc.right-thumbRc.left, th=thumbRc.bottom-thumbRc.top;
                        StretchDIBits(dis->hDC, thumbRc.left, thumbRc.top, tw, th, 0,0,thumb->width,thumb->height,
                                      thumb->bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
                    }
                } else if (ref.group) {
                    SetTextColor(dis->hDC, qiewer::editorshell::kNeutralIcon); SetBkMode(dis->hDC, TRANSPARENT);
                    HFONT oldArrowFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiFont)) : nullptr;
                    DrawTextW(dis->hDC, g_collapsedGroupStackIndices.count(ref.stackIndex) ? L"▸" : L"▾",
                        -1, &thumbRc, DT_CENTER|DT_VCENTER|DT_SINGLELINE);
                    if (oldArrowFont) SelectObject(dis->hDC, oldArrowFont);
                } else {
                    SetBkMode(dis->hDC, TRANSPARENT);
                    SetTextColor(dis->hDC, qiewer::editorshell::kNeutralIcon);
                    HFONT oldTypeFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiFont)) : nullptr;
                    DrawTextW(dis->hDC, L"▧", -1, &thumbRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    if (oldTypeFont) SelectObject(dis->hDC, oldTypeFont);
                }
                // Mask/effect indicators are drawn on the thumbnail corner so
                // they remain readable without allocating fake mask pixels.
                bool hasMask = false;
                if (ref.kind == UnifiedLayerKind::Text) {
                    const auto& li = g_doc->info(ref.sourceIndex);
                    hasMask = li.hasPixelMask || li.hasVectorMask;
                } else if (ref.kind == UnifiedLayerKind::Image) {
                    const auto& ii = g_doc->imageInfo(ref.sourceIndex);
                    hasMask = ii.hasPixelMask || ii.hasVectorMask;
                } else {
                    const auto raw = g_doc->rawLayerInfo(ref.sourceIndex);
                    hasMask = raw.has_pixel_mask || raw.has_vector_mask;
                }
                if (hasMask) {
                    RECT maskRc{thumbRc.right - px(16), thumbRc.bottom - px(16), thumbRc.right, thumbRc.bottom};
                    HBRUSH maskBg = CreateSolidBrush(qiewer::editorshell::kSurfaceCard);
                    FillRect(dis->hDC, &maskRc, maskBg);
                    DeleteObject(maskBg);
                    HBRUSH maskBorder = CreateSolidBrush(qiewer::editorshell::kControlBorder);
                    FrameRect(dis->hDC, &maskRc, maskBorder);
                    DeleteObject(maskBorder);
                    SetBkMode(dis->hDC, TRANSPARENT);
                    SetTextColor(dis->hDC, qiewer::editorshell::kNeutralIcon);
                    HFONT oldMaskFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiFont)) : nullptr;
                    DrawTextW(dis->hDC, L"M", -1, &maskRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    if (oldMaskFont) SelectObject(dis->hDC, oldMaskFont);
                }
                const std::wstring primary = UnifiedLayerPrimaryName(ref);
                const std::wstring detail = UnifiedLayerDetailLine(ref);
                RECT primaryRc{thumbRc.right + px(8), dis->rcItem.top + px(2),
                               dis->rcItem.right - px(8), dis->rcItem.top + px(23)};
                RECT detailRc{thumbRc.right + px(8), dis->rcItem.top + px(21),
                              dis->rcItem.right - px(8), dis->rcItem.top + px(43)};
                const bool listDisabled = (dis->itemState & ODS_DISABLED) != 0;
                SetBkMode(dis->hDC, TRANSPARENT);
                SetTextColor(dis->hDC, listDisabled ? qiewer::editorshell::kTextDisabled :
                    (selected ? qiewer::editorshell::kToolSelectedText : qiewer::editorshell::kTextPrimary));
                HFONT oldFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiFont)) : nullptr;
                DrawTextW(dis->hDC, primary.c_str(), -1, &primaryRc,
                    DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
                SetTextColor(dis->hDC, listDisabled ? qiewer::editorshell::kTextDisabled :
                    qiewer::editorshell::kTextSecondary);
                DrawTextW(dis->hDC, detail.c_str(), -1, &detailRc,
                    DT_LEFT|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS|DT_NOPREFIX);
                if (oldFont) SelectObject(dis->hDC, oldFont);
                if (selected && g_doc) {
                    for (const auto& button : BuildPsdLayerRowActionHits(ref, dis->rcItem)) {
                        qiewer::editorshell::ButtonVisual visual{};
                        visual.background = button.enabled ? qiewer::editorshell::kSurfaceCard :
                            qiewer::editorshell::kGroupBg;
                        visual.text = button.enabled ? (button.action == PsdLayerRowAction::EditContent
                            ? qiewer::editorshell::kPrimarySubmit : qiewer::editorshell::kTextPrimary) :
                            qiewer::editorshell::kTextDisabled;
                        visual.border = qiewer::editorshell::kControlBorder;
                        visual.drawSurface = true;
                        visual.drawBorder = true;
                        const int radius = std::max(2, px(5));
                        qiewer::editorshell::DrawButtonFrame(dis->hDC, button.rect, radius, visual);
                        RECT labelRect = button.rect;
                        SetBkMode(dis->hDC, TRANSPARENT);
                        SetTextColor(dis->hDC, visual.text);
                        HFONT buttonFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiFont)) : nullptr;
                        DrawTextW(dis->hDC, button.label.c_str(), -1, &labelRect,
                            DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
                        if (buttonFont) SelectObject(dis->hDC, buttonFont);
                    }
                }
                return TRUE;
            }
            if (dis->CtlType != ODT_BUTTON) break;
            TrackOwnerDrawButton(dis->hwndItem);
            const int id = static_cast<int>(dis->CtlID);
            bool active = false;
            if (id == IDC_TOOL_SELECT_MOVE) active = g_workspaceTool == PsdWorkspaceTool::SelectMove;
            else if (id == IDC_TOOL_TEXT) active = g_workspaceTool == PsdWorkspaceTool::Text;
            else if (id == IDC_TOOL_IMAGE) active = g_workspaceTool == PsdWorkspaceTool::ImageReplace;
            else if (id == IDC_TOOL_TRANSFORM) active = g_workspaceTool == PsdWorkspaceTool::Transform;
            else if (id == IDC_TOOL_BATCH) active = g_workspaceTool == PsdWorkspaceTool::Batch;
            else if (id == IDC_CLIPPING_MOVE_INDEPENDENT) active = g_clippingMoveMode == PsdClippingMoveMode::Independent;
            else if (id == IDC_CLIPPING_MOVE_LINKED) active = g_clippingMoveMode == PsdClippingMoveMode::Linked;
            const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
            const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
            const bool hovered = !disabled &&
                (g_hoveredOwnerDrawButton == dis->hwndItem ||
                 (dis->itemState & ODS_HOTLIGHT) != 0 || GetCapture() == dis->hwndItem);
            wchar_t text[128]{};
            GetWindowTextW(dis->hwndItem, text, static_cast<int>(std::size(text)));
            const bool exitAction = wcsncmp(text, L"退出", 2) == 0;
            const auto visual = qiewer::editorshell::ResolveButtonVisual(
                !disabled, pressed, active, hovered, exitAction);
            const int buttonRadius = std::max(4, PsdUiPx(hwnd, 12));
            qiewer::editorshell::DrawButtonFrame(
                dis->hDC, dis->rcItem, buttonRadius, visual);
            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, visual.text);
            HFONT oldFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiFont)) : nullptr;
            RECT tr = dis->rcItem;
            qiewer::editorshell::ToolGlyph glyph = qiewer::editorshell::ToolGlyph::Select;
            bool drawGlyph = true;
            if (id == IDC_TOOL_SELECT_MOVE) glyph = qiewer::editorshell::ToolGlyph::Select;
            else if (id == IDC_TOOL_TEXT) glyph = qiewer::editorshell::ToolGlyph::Text;
            else if (id == IDC_TOOL_IMAGE) glyph = qiewer::editorshell::ToolGlyph::Image;
            else if (id == IDC_TOOL_TRANSFORM) glyph = qiewer::editorshell::ToolGlyph::Transform;
            else if (id == IDC_TOOL_BATCH) glyph = qiewer::editorshell::ToolGlyph::Batch;
            else if (id == IDC_UNDO) glyph = qiewer::editorshell::ToolGlyph::Undo;
            else if (id == IDC_REDO) glyph = qiewer::editorshell::ToolGlyph::Redo;
            else if (id == IDC_MORE_COMMANDS) glyph = qiewer::editorshell::ToolGlyph::Menu;
            else if (id == IDC_CLOSE_BUTTON) glyph = qiewer::editorshell::ToolGlyph::Exit;
            else drawGlyph = false;
            if (drawGlyph) {
                const int glyphSize=PsdUiPx(hwnd,qiewer::editorshell::kToolGlyphExtent);
                RECT glyphRect{(tr.left+tr.right-glyphSize)/2,(tr.top+tr.bottom-glyphSize)/2,
                    (tr.left+tr.right+glyphSize)/2,(tr.top+tr.bottom+glyphSize)/2};
                qiewer::editorshell::DrawToolGlyph(dis->hDC,glyphRect,visual.text,glyph);
            }
            if (!drawGlyph) DrawTextW(dis->hDC,text,-1,&tr,DT_CENTER|DT_VCENTER|DT_SINGLELINE|DT_END_ELLIPSIS);
            if (oldFont) SelectObject(dis->hDC, oldFont);
            return TRUE;
        }

        case WM_CREATE: {
            g_hwnd = hwnd;
            g_propertyScrollBar = nullptr; g_moreCommandsButton = nullptr; g_propertyScroll = 0;
            g_popupToggleGuard.Clear();
            g_imagePreviewZOrderInitialized = false;
            DragAcceptFiles(hwnd, TRUE);

            INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_TAB_CLASSES | ICC_BAR_CLASSES | ICC_LISTVIEW_CLASSES};
            InitCommonControlsEx(&icc);

            RecreatePsdUiFont(hwnd);
            g_panelBrush = CreateSolidBrush(qiewer::editorshell::kPanelColor);
            g_editBrush = CreateSolidBrush(qiewer::editorshell::kSurfaceCard);

            g_pathLabel = CreateWindowExW(0, L"STATIC", L"把 PSD / PSB 拖进窗口",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_PATH_LABEL)), nullptr, nullptr);

            g_infoLabel = CreateWindowExW(0, L"STATIC", L"PSD 编辑 · 左侧实时预览，右侧 Layers",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_INFO_LABEL)), nullptr, nullptr);

            g_closeButton = CreateWindowExW(0, L"BUTTON", L"退出", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CLOSE_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_closeButton);
            g_layerSearchEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_SEARCH_EDIT)), nullptr, nullptr);
            SendMessageW(g_layerSearchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索图层名 / 文字内容"));
            g_layerViewFilter = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | WS_VSCROLL,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_VIEW_FILTER)), nullptr, nullptr);
            for (const wchar_t* name : {L"快速编辑", L"完整图层", L"文字", L"图片", L"智能对象", L"高级/受限", L"受保护"})
                SendMessageW(g_layerViewFilter, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
            SendMessageW(g_layerViewFilter, CB_SETCURSEL, 1, 0);
            g_layerTargetMenu = CreateWindowExW(0, L"BUTTON", L"目标…", WS_CHILD | WS_VISIBLE | WS_TABSTOP,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_TARGET_MENU)), nullptr, nullptr);
            g_layerAliasEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_ALIAS_EDIT)), nullptr, nullptr);
            SendMessageW(g_layerAliasEdit, EM_SETLIMITTEXT, 128, 0);
            SendMessageW(g_layerAliasEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"快速编辑别名（不改 PSD）"));
            g_replaceEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REPLACE_EDIT)), nullptr, nullptr);
            SendMessageW(g_replaceEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"替换为…"));
            g_replaceCurrentButton = CreateWindowExW(0, L"BUTTON", L"替换当前", WS_CHILD | WS_VISIBLE,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REPLACE_CURRENT_BUTTON)), nullptr, nullptr);
            g_replaceAllButton = CreateWindowExW(0, L"BUTTON", L"全部替换", WS_CHILD | WS_VISIBLE,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REPLACE_ALL_BUTTON)), nullptr, nullptr);

            // v36: one unified layer panel; the right-side editor follows selection type.

            g_layerList = CreateWindowExW(0, L"LISTBOX", nullptr,
                WS_CHILD | WS_VISIBLE | LBS_NOTIFY | LBS_OWNERDRAWFIXED | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | WS_VSCROLL,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_LIST)), nullptr, nullptr);
            SendMessageW(g_layerList, LB_SETITEMHEIGHT, 0, PsdUiPx(hwnd, 78));
            SetWindowSubclass(g_layerList, LayerListSubclassProc, 1, 0);
            g_layerTooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT,
                CW_USEDEFAULT, CW_USEDEFAULT, hwnd, nullptr, nullptr, nullptr);
            if (g_layerTooltip) {
                TOOLINFOW toolInfo{};
                toolInfo.cbSize = sizeof(toolInfo);
                toolInfo.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
                toolInfo.hwnd = hwnd;
                toolInfo.uId = reinterpret_cast<UINT_PTR>(g_layerList);
                toolInfo.lpszText = LPSTR_TEXTCALLBACKW;
                SendMessageW(g_layerTooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&toolInfo));
                SendMessageW(g_layerTooltip, TTM_SETMAXTIPWIDTH, 0, 420);
            }

            g_textNameLabel = CreateWindowExW(0, L"STATIC", L"图层名",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(2003)), nullptr, nullptr);

            g_layerNameEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_NAME_EDIT)), nullptr, nullptr);

            g_textContentLabel = CreateWindowExW(0, L"STATIC", L"文字内容",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(2001)), nullptr, nullptr);

            g_textEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE |
                ES_AUTOVSCROLL | ES_WANTRETURN,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TEXT_EDIT)), nullptr, nullptr);

            g_textFontLabel = CreateWindowExW(0, L"STATIC", L"字体（仅当前文字层）",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(2002)), nullptr, nullptr);

            g_fontSearchEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_SEARCH_EDIT)), nullptr, nullptr);
            SendMessageW(g_fontSearchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索本机字体"));

            g_fontCombo = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
                WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | WS_VSCROLL,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_COMBO)), nullptr, nullptr);

            g_fontSizeLabel = CreateWindowExW(0, L"STATIC", L"字号", WS_CHILD | WS_VISIBLE,
                0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            g_fontSizeMinusButton = CreateWindowExW(0, L"BUTTON", L"−", WS_CHILD | WS_VISIBLE,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_SIZE_MINUS)), nullptr, nullptr);
            g_fontSizeEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_SIZE_EDIT)), nullptr, nullptr);
            g_fontSizePlusButton = CreateWindowExW(0, L"BUTTON", L"+", WS_CHILD | WS_VISIBLE,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_SIZE_PLUS)), nullptr, nullptr);

            g_fontStatus = CreateWindowExW(0, L"STATIC", L"字体：—",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_STATUS)), nullptr, nullptr);

            g_layerFeatureStatus = CreateWindowExW(0, L"STATIC", L"图层特性：—",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_FEATURE_STATUS)), nullptr, nullptr);

            g_fontAdobeButton = CreateWindowExW(0, L"BUTTON", L"Adobe Fonts",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_ADOBE_BUTTON)), nullptr, nullptr);
            g_fontGoogleButton = CreateWindowExW(0, L"BUTTON", L"Google Fonts",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_GOOGLE_BUTTON)), nullptr, nullptr);
            g_fontWebButton = CreateWindowExW(0, L"BUTTON", L"搜索字体下载",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_WEB_BUTTON)), nullptr, nullptr);

            g_imageNameLabel = CreateWindowExW(0, L"STATIC", L"图层名",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            g_imageNameEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_NAME_EDIT)), nullptr, nullptr);
            g_imageReplaceLabel = CreateWindowExW(0, L"STATIC", L"替换图片",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            g_imagePathEdit = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_READONLY, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_PATH_EDIT)), nullptr, nullptr);
            g_imageChooseButton = CreateWindowExW(0, L"BUTTON", L"选择图片…",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_CHOOSE_BUTTON)), nullptr, nullptr);
            g_imageFitLabel = CreateWindowExW(0, L"STATIC", L"适配",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            g_imageFitCombo = CreateWindowExW(WS_EX_CLIENTEDGE, L"COMBOBOX", nullptr,
                WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_FIT_COMBO)), nullptr, nullptr);
            SendMessageW(g_imageFitCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"适应（完整显示）"));
            SendMessageW(g_imageFitCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"填满（等比裁切）"));
            SendMessageW(g_imageFitCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"拉伸到原图层"));
            SendMessageW(g_imageFitCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"居中（原始尺寸）"));
            SendMessageW(g_imageFitCombo, CB_SETCURSEL, 0, 0);
            g_imageStatus = CreateWindowExW(0, L"STATIC", L"图像图层：—",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_STATUS)), nullptr, nullptr);

            g_imagePreview = CreateWindowExW(0, L"STATIC", nullptr,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | WS_CLIPSIBLINGS | SS_NOTIFY,
                0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_PREVIEW)), nullptr, nullptr);
            if (!g_imagePreview ||
                !SetWindowSubclass(g_imagePreview, ImagePreviewSubclassProc, 1, 0)) {
                MessageBoxW(hwnd,
                    L"图像预览画布创建失败。图像替换仍可保存，但实时预览不可用。",
                    L"图像预览", MB_OK | MB_ICONERROR);
            }
            g_imagePreviewHint = CreateWindowExW(0, L"STATIC",
                L"预览：黄框=原图层容器 · 左键拖动位置 · 滚轮缩放画布 · 图层缩放用属性/滑轨 · 方向键微调",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_PREVIEW_HINT)), nullptr, nullptr);
            g_imageScaleTrack = CreateWindowExW(0, TRACKBAR_CLASSW, nullptr,
                WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_AUTOTICKS,
                0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_SCALE_TRACK)), nullptr, nullptr);
            if (g_imageScaleTrack)
                SetWindowSubclass(g_imageScaleTrack, ImageScaleTrackSubclassProc, 1, 0);
            SendMessageW(g_imageScaleTrack, TBM_SETRANGE, TRUE, MAKELPARAM(25, 400));
            SendMessageW(g_imageScaleTrack, TBM_SETTICFREQ, 25, 0);
            SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE, 100);
            g_imageTransformStatus = CreateWindowExW(0, L"STATIC", L"缩放/位置：—",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_TRANSFORM_STATUS)), nullptr, nullptr);
            g_imageResetButton = CreateWindowExW(0, L"BUTTON", L"复位",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_RESET_BUTTON)), nullptr, nullptr);
            g_imageExportButton = CreateWindowExW(0, L"BUTTON", L"导出",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_EXPORT_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_imageExportButton);

            g_dirtyStatus = CreateWindowExW(0, L"STATIC", L"未修改", WS_CHILD | WS_VISIBLE | SS_LEFT,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_DIRTY_STATUS)), nullptr, nullptr);
            g_saveOriginalButton = CreateWindowExW(0, L"BUTTON", L"保存PSD",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SAVE_ORIGINAL_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_saveOriginalButton);
            g_saveButton = CreateWindowExW(0, L"BUTTON", L"保存副本",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_SAVE_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_saveButton);

            // Floating chrome backgrounds. They are siblings of the full-canvas
            // preview and use rounded window regions, so PSD editing never paints
            // a full-page sidebar/background over the Qiewer canvas.
            auto createPanel = [&](HWND& out) {
                out = CreateWindowExW(0, L"STATIC", nullptr,
                    WS_CHILD | WS_VISIBLE | SS_NOTIFY,
                    0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            };
            createPanel(g_leftPanelBg);
            createPanel(g_topPanelBg);
            createPanel(g_rightPanelBg);
            createPanel(g_bottomPanelBg);
            createPanel(g_batchPanelBg);

            auto createToolButton = [&](HWND& out, int id, const wchar_t* text) {
                out = CreateWindowExW(0, L"BUTTON", text,
                    WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                    0, 0, 0, 0, hwnd,
                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
                TrackOwnerDrawButton(out);
            };
            createToolButton(g_toolSelectMoveButton, IDC_TOOL_SELECT_MOVE, L"选择/移动");
            createToolButton(g_toolTextButton, IDC_TOOL_TEXT, L"文字");
            createToolButton(g_toolImageButton, IDC_TOOL_IMAGE, L"图片替换");
            createToolButton(g_toolTransformButton, IDC_TOOL_TRANSFORM, L"变换");
            createToolButton(g_toolBatchButton, IDC_TOOL_BATCH, L"批量修改");
            SetWindowTextW(g_toolSelectMoveButton, L"选择");
            SetWindowTextW(g_toolImageButton, L"图片");
            SetWindowTextW(g_toolBatchButton, L"批量");
            createToolButton(g_textCancelButton, IDC_TEXT_CANCEL, L"取消");
            createToolButton(g_textConfirmButton, IDC_TEXT_CONFIRM, L"确定");
            createToolButton(g_undoButton, IDC_UNDO, L"撤回");
            createToolButton(g_redoButton, IDC_REDO, L"重做");
            createToolButton(g_renderToImageButton, IDC_RENDER_TO_IMAGE, L"渲染为图片并编辑");
            createToolButton(g_containerAdjustButton, IDC_CONTAINER_ADJUST, L"调整容器");
            createToolButton(g_containerRemoveButton, IDC_CONTAINER_REMOVE, L"移除容器");
            createToolButton(g_containerRestoreButton, IDC_CONTAINER_RESTORE, L"恢复原容器");
            createToolButton(g_containerLockButton, IDC_CONTAINER_LOCK, L"锁定比例");
            createToolButton(g_clippingIndependentButton, IDC_CLIPPING_MOVE_INDEPENDENT, L"独立移动");
            createToolButton(g_clippingLinkedButton, IDC_CLIPPING_MOVE_LINKED, L"关联移动");
            createToolButton(g_clippingCancelButton, IDC_CLIPPING_MOVE_CANCEL, L"取消");
            createToolButton(g_textColorButton, IDC_TEXT_COLOR, L"颜色");

            auto createCompactEdit = [&](HWND& out, int id, const wchar_t* cue) {
                out = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT", nullptr,
                    WS_CHILD | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
                if (out && cue) SendMessageW(out, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue));
            };
            auto createFieldLabel = [&](HWND& out, const wchar_t* text) {
                out = CreateWindowExW(0, L"STATIC", text,
                    WS_CHILD | SS_LEFT | SS_NOPREFIX, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            };
            createFieldLabel(g_layerAliasLabel, L"快速别名");
            createFieldLabel(g_imageOffsetXLabel, L"X 偏移");
            createFieldLabel(g_imageOffsetYLabel, L"Y 偏移");
            createFieldLabel(g_imageRotationLabel, L"旋转 (°)");
            createFieldLabel(g_containerXLabel, L"X 位置");
            createFieldLabel(g_containerYLabel, L"Y 位置");
            createFieldLabel(g_containerWLabel, L"宽度 W");
            createFieldLabel(g_containerHLabel, L"高度 H");
            createFieldLabel(g_containerRotationLabel, L"旋转 (°)");
            createCompactEdit(g_containerXEdit, IDC_CONTAINER_X, L"X");
            createCompactEdit(g_containerYEdit, IDC_CONTAINER_Y, L"Y");
            createCompactEdit(g_containerWEdit, IDC_CONTAINER_W, L"W");
            createCompactEdit(g_containerHEdit, IDC_CONTAINER_H, L"H");
            createCompactEdit(g_containerRotationEdit, IDC_CONTAINER_ROTATION, L"旋转");
            createCompactEdit(g_imageOffsetXEdit, IDC_IMAGE_OFFSET_X, L"X");
            createCompactEdit(g_imageOffsetYEdit, IDC_IMAGE_OFFSET_Y, L"Y");
            createCompactEdit(g_imageRotationEdit, IDC_IMAGE_ROTATION, L"旋转");
            AttachPsdNumericScrubControls();

            g_textAlignCombo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TEXT_ALIGN)), nullptr, nullptr);
            for (const wchar_t* item : {L"左对齐", L"居中", L"右对齐"})
                SendMessageW(g_textAlignCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));

            g_batchSearchEdit = CreateWindowExW(0, L"EDIT", nullptr,
                WS_CHILD | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_SEARCH)), nullptr, nullptr);
            SendMessageW(g_batchSearchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索图层"));
            g_batchFilterCombo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | CBS_DROPDOWNLIST, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_FILTER)), nullptr, nullptr);
            for (const wchar_t* item : {L"全部", L"T文字", L"图片"})
                SendMessageW(g_batchFilterCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
            SendMessageW(g_batchFilterCombo, CB_SETCURSEL, 0, 0);
            g_batchList = CreateWindowExW(0, WC_LISTVIEWW, nullptr,
                WS_CHILD | LVS_REPORT | LVS_SINGLESEL | LVS_SHOWSELALWAYS | WS_VSCROLL,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_LIST)), nullptr, nullptr);
            ListView_SetExtendedListViewStyle(g_batchList, LVS_EX_FULLROWSELECT | LVS_EX_DOUBLEBUFFER);
            ListView_SetBkColor(g_batchList, qiewer::editorshell::kSurfaceCard);
            ListView_SetTextBkColor(g_batchList, qiewer::editorshell::kSurfaceCard);
            ListView_SetTextColor(g_batchList, qiewer::editorshell::kTextPrimary);
            g_batchRowImageList = ImageList_Create(48, 48, ILC_COLOR32 | ILC_MASK, 1, 1);
            if (g_batchRowImageList) {
                HBITMAP blank = CreateBitmap(48, 48, 1, 1, nullptr);
                ImageList_AddMasked(g_batchRowImageList, blank, RGB(0,0,0));
                DeleteObject(blank);
                ListView_SetImageList(g_batchList, g_batchRowImageList, LVSIL_SMALL);
            }
            const wchar_t* cols[] = {L"编号", L"缩略图", L"图层名", L"当前内容", L"新内容"};
            const int widths[] = {54, 72, 180, 260, 260};
            for (int ci = 0; ci < 5; ++ci) {
                LVCOLUMNW col{}; col.mask = LVCF_TEXT | LVCF_WIDTH; col.pszText = const_cast<wchar_t*>(cols[ci]); col.cx = widths[ci];
                ListView_InsertColumn(g_batchList, ci, &col);
            }
            createCompactEdit(g_batchNewContentEdit, IDC_BATCH_NEW_CONTENT, L"当前行的新内容 / 图片路径");
            createToolButton(g_batchChooseImageButton, IDC_BATCH_CHOOSE_IMAGE, L"选择图片");
            createToolButton(g_batchStageButton, IDC_BATCH_STAGE, L"写入当前行");
            createToolButton(g_batchCancelButton, IDC_BATCH_CANCEL, L"取消批量");
            createToolButton(g_batchConfirmButton, IDC_BATCH_CONFIRM, L"确认批量修改");

            // Old form-only helpers are retained internally for parser/backend
            // compatibility but are not part of the unified workspace surface.
            for (HWND obsolete : {g_pathLabel, g_replaceEdit, g_replaceCurrentButton,
                                  g_replaceAllButton, g_fontSearchEdit, g_fontAdobeButton,
                                  g_fontGoogleButton, g_fontWebButton, g_imagePreviewHint}) {
                if (obsolete) ShowWindow(obsolete, SW_HIDE);
            }

            for (HWND c : {g_pathLabel, g_infoLabel, g_closeButton, g_layerSearchEdit, g_layerViewFilter, g_layerTargetMenu, g_layerAliasEdit, g_replaceEdit,
                           g_replaceCurrentButton, g_replaceAllButton, g_layerList, g_textNameLabel, g_layerNameEdit,
                           g_textContentLabel, g_textEdit, g_textFontLabel, g_fontSearchEdit, g_fontCombo,
                           g_fontSizeLabel, g_fontSizeMinusButton, g_fontSizeEdit, g_fontSizePlusButton, g_fontStatus,
                           g_layerFeatureStatus, g_fontAdobeButton, g_fontGoogleButton, g_fontWebButton,
                           g_imageNameLabel, g_imageNameEdit, g_imageReplaceLabel,
                           g_imagePathEdit, g_imageChooseButton, g_imageFitLabel, g_imageFitCombo,
                           g_imageStatus, g_imagePreviewHint, g_imageScaleTrack, g_imageTransformStatus,
                           g_imageResetButton, g_imageExportButton, g_dirtyStatus, g_saveOriginalButton, g_saveButton,
                           g_toolSelectMoveButton, g_toolTextButton, g_toolImageButton, g_toolTransformButton,
                           g_toolBatchButton, g_textCancelButton, g_textConfirmButton, g_undoButton, g_redoButton,
                           g_renderToImageButton, g_containerAdjustButton, g_containerRemoveButton, g_containerRestoreButton,
                           g_containerXEdit, g_containerYEdit, g_containerWEdit, g_containerHEdit, g_containerRotationEdit,
                           g_imageOffsetXEdit, g_imageOffsetYEdit, g_imageRotationEdit,
                           g_imageOffsetXLabel, g_imageOffsetYLabel, g_imageRotationLabel,
                           g_containerXLabel, g_containerYLabel, g_containerWLabel, g_containerHLabel,
                           g_containerRotationLabel, g_layerAliasLabel,
                           g_containerLockButton, g_textColorButton, g_textAlignCombo, g_batchSearchEdit, g_batchFilterCombo,
                           g_clippingIndependentButton, g_clippingLinkedButton, g_clippingCancelButton,
                           g_batchList, g_batchNewContentEdit, g_batchChooseImageButton, g_batchStageButton,
                           g_batchCancelButton, g_batchConfirmButton}) {
                SetUiFont(c);
            }

            // Font enumeration can be surprisingly expensive; start a background
            // task before the user selects a text layer. Reuse the process cache.
            g_fontCatalogFailed = false;
            if (g_fontCatalogReady || PollFontCatalog()) PopulateFontCombo();
            if (!g_fontCatalogReady) StartFontCatalogLoad(hwnd);

            ClearDocumentUi();
            SetEditorMode(0);
            return 0;
        }

        case WM_SIZE:
            Layout(hwnd);
            QueueViewportRefinement();
            return 0;
#ifdef WM_DPICHANGED_AFTERPARENT
        case WM_DPICHANGED_AFTERPARENT:
            RecreatePsdUiFont(hwnd);
            // Layout() repositions/redraws visible controls and invalidates the
            // backing preview when DPI changes its panel geometry. Avoid a second
            // full workspace erase/repaint here.
            Layout(hwnd);
            QueueViewportRefinement();
            return 0;
#endif

        case WM_APP_PSD_OPEN_READY: {
            std::unique_ptr<PsdOpenAsyncResult> result(
                reinterpret_cast<PsdOpenAsyncResult*>(lParam));
            if (!result) return 0;
            const auto metricsContext = PsdMetricsContext(
                result->sessionGeneration,
                result->documentGeneration,
                result->requestGeneration,
                result->layer,
                result->revision);
            if (g_closing || hwnd != g_hwnd || !IsWindow(hwnd) ||
                result->sessionGeneration != g_sessionGeneration ||
                result->documentGeneration != g_documentGeneration ||
                result->requestGeneration != g_psdOpenGeneration.load(std::memory_order_relaxed)) {
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdOpen, metricsContext, L"stale");
                return 0;
            }

            g_psdOpenBusy = false;
            if (!result->error.empty() || !result->document) {
                KillTimer(hwnd, IDT_PSD_ASYNC_RECOVERY);
                g_psdDocumentViewportReady = false;
                g_psdReadiness = PsdWorkspaceReadiness::Failed;
                g_psdWorkspaceReadyInfoText.clear();
                ClearHostEntryPreview();
                UpdatePsdWorkspaceReadinessUiState();
                const std::wstring message = result->error.empty()
                    ? L"PSD 文档解析失败" : (L"打开失败：" + result->error);
                SetPsdDynamicLabelText(g_infoLabel, message);
                if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
                NotifyHostPsdReady(false);
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdOpen, metricsContext, L"failed");
                return 0;
            }

            if (!PsdSourceStillAtVersion(result->path, result->sourceVersion) ||
                !fasticc::SameFileIdentity(
                    result->openedIdentity,
                    fasticc::QueryFileIdentity(result->path, false))) {
                KillTimer(hwnd, IDT_PSD_ASYNC_RECOVERY);
                g_psdDocumentViewportReady = false;
                g_psdReadiness = PsdWorkspaceReadiness::Failed;
                g_psdWorkspaceReadyInfoText.clear();
                ClearHostEntryPreview();
                UpdatePsdWorkspaceReadinessUiState();
                SetPsdDynamicLabelText(g_infoLabel, L"PSD 在解析后已被外部修改，请重新打开。");
                NotifyHostPsdReady(false);
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdOpen, metricsContext, L"source_changed");
                return 0;
            }
            g_doc = std::move(result->document);
            g_openPath = result->path;
            g_openIdentity = result->openedIdentity;
            g_openVersion = result->sourceVersion;
            g_undoHistory.clear();
            g_redoHistory.clear();
            g_currentRevision = 0;
            g_savedRevision = 0;
            g_pendingTextBaseline.reset();
            g_textEditPending = false;
            g_imageInteractionBaseline.reset();
            g_imageInteractionLayer = -1;
            g_workspaceTool = PsdWorkspaceTool::SelectMove;
            g_canvasZoom = 1.0;
            g_clippingMoveMode = PsdClippingMoveMode::Independent;
            g_collapsedGroupStackIndices.clear();
            {
                std::lock_guard lock(g_layerThumbMutex);
                g_layerThumbCache.clear();
                g_layerThumbPending.clear();
            }

            // Keep showing the host viewer's already-decoded PSD frame while
            // the low-priority merged-preview stage is still running. Do not clear
            // that usable frame or synchronously rebuild pixels on the UI thread.
            g_imageNativeBasePreview = {};
            g_imageBasePreview = {};
            g_imageCompositedPreview = {};
            g_imagePreviewBgra.clear();
            g_imagePreviewSourceNote = L"正在生成 PSD 编辑预览…";
            g_psdDocumentViewportReady = false;
            g_psdReadiness = PsdWorkspaceReadiness::ModelReady;
            g_psdReadiness = PsdWorkspaceReadiness::PreviewPending;
            UpdateImagePreviewHint();

            SetWindowTextW(g_pathLabel, g_openPath.c_str());
            // Font catalog loading is independent of document-open completion.
            // Selection and layer browsing remain available while it runs.
            g_allUnifiedLayers = std::move(result->unifiedLayers);
            LoadLayerViewPreferences();
            ApplyLayerFilterPreserveSelection(false);
            const size_t editableCount = static_cast<size_t>(std::count_if(
                g_allUnifiedLayers.begin(), g_allUnifiedLayers.end(),
                [](const UnifiedLayerRef& ref) { return ref.kind != UnifiedLayerKind::Other; }));
            const PsdHeader h{result->version, result->depth, result->colorMode};
            std::wstring info = HeaderDescription(h) + L" · 可编辑图层 " +
                                std::to_wstring(editableCount) + L" 个 · PSD 编辑工作区";
            g_psdWorkspaceReadyInfoText = info;
            const std::wstring pendingInfo = info + L" · 正在生成编辑预览…";
            SetPsdDynamicLabelText(g_infoLabel, pendingInfo);
            UpdateDirtyStatus();
            Layout(hwnd);
            if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
            // The editor shell/layer index is ready; the exact merged
            // preview can replace the bounded host frame asynchronously.
            UpdatePsdWorkspaceReadinessUiState();
            if (g_closing || hwnd != g_hwnd || !IsWindow(hwnd)) {
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdOpen, metricsContext, L"stale");
                return 0;
            }
            NotifyHostPsdReady(true);
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdOpen, metricsContext, L"received");
            return 0;
        }

        case WM_APP_PSD_PREVIEW_READY: {
            std::unique_ptr<PsdInitialPreviewAsyncResult> result(
                reinterpret_cast<PsdInitialPreviewAsyncResult*>(lParam));
            if (!result) return 0;
            const auto metricsContext = PsdMetricsContext(
                result->sessionGeneration,
                result->documentGeneration,
                result->requestGeneration,
                result->layer,
                result->revision);
            if (g_closing || hwnd != g_hwnd || !IsWindow(hwnd) ||
                result->sessionGeneration != g_sessionGeneration ||
                result->documentGeneration != g_documentGeneration ||
                result->requestGeneration != g_psdOpenGeneration.load(std::memory_order_relaxed) ||
                result->revision != g_currentRevision ||
                !g_doc || _wcsicmp(result->path.c_str(), g_openPath.c_str()) != 0) {
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"stale");
                return 0;
            }
            if (!g_readyNotificationPending && !g_previewAsyncPending && !g_psdOpenBusy)
                KillTimer(hwnd, IDT_PSD_ASYNC_RECOVERY);
            const bool previewReady =
                !result->preview.rgb.empty() && result->preview.width && result->preview.height;
            if (previewReady) {
                g_imageBasePreview = std::move(result->preview);
                if (g_imageBasePreview.width == g_doc->documentWidth() &&
                    g_imageBasePreview.height == g_doc->documentHeight()) {
                    g_imageNativeBasePreview =
                        std::make_shared<const psdtext::RgbRaster>(g_imageBasePreview);
                }
                g_imagePreviewSourceNote = std::move(result->previewNote);
                UpdateImagePreviewHint();
                RebuildImagePreviewCache();
                g_psdDocumentViewportReady = !g_imageCompositedPreview.rgb.empty() &&
                    g_imageCompositedPreview.width > 0 && g_imageCompositedPreview.height > 0;
                if (g_psdDocumentViewportReady) {
                    ClearHostEntryPreview();
                }
            } else {
                g_imagePreviewSourceNote = result->previewNote.empty()
                    ? L"PSD 编辑预览生成失败，继续使用进入编辑前的预览"
                    : std::move(result->previewNote);
                UpdateImagePreviewHint();
            }
            if (!g_psdWorkspaceReadyInfoText.empty() && g_infoLabel) {
                SetPsdDynamicLabelText(g_infoLabel, g_psdWorkspaceReadyInfoText);
                InvalidateRect(g_infoLabel, nullptr, FALSE);
            }
            if (g_closing || hwnd != g_hwnd || !IsWindow(hwnd) ||
                result->sessionGeneration != g_sessionGeneration ||
                result->documentGeneration != g_documentGeneration ||
                result->requestGeneration != g_psdOpenGeneration.load(std::memory_order_relaxed) ||
                result->revision != g_currentRevision ||
                !g_doc || _wcsicmp(result->path.c_str(), g_openPath.c_str()) != 0) {
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"stale");
                return 0;
            }
            g_psdReadiness = (previewReady && g_psdDocumentViewportReady)
                ? PsdWorkspaceReadiness::PreviewReady
                : PsdWorkspaceReadiness::PreviewDegraded;
            if (PsdCanMutate()) {
                PrimeOriginalViewportAsync();
                if (g_selectedLayer >= 0) LoadLayerIntoUi(g_selectedLayer);
                else if (g_selectedImageLayer >= 0) LoadImageLayerIntoUi(g_selectedImageLayer);
                if (g_workspaceTool == PsdWorkspaceTool::Batch) {
                    PopulateBatchList();
                    for (HWND control : {g_batchSearchEdit, g_batchFilterCombo,
                                         g_batchNewContentEdit, g_batchStageButton,
                                         g_batchCancelButton, g_batchConfirmButton,
                                         g_batchList}) {
                        if (control) EnableWindow(control, TRUE);
                    }
                    if (g_batchChooseImageButton) {
                        const auto selectedBatch = SelectedBatchRef();
                        EnableWindow(g_batchChooseImageButton,
                            selectedBatch && selectedBatch->first == UnifiedLayerKind::Image);
                    }
                }
            }
            UpdatePsdWorkspaceReadinessUiState();
            if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
            // Even when the bounded composite could not be generated, the parsed
            // document and complete editor shell are now in a stable state. Reveal
            // once and let the editor show its explicit preview error instead of
            // leaving the Viewer loading overlay up forever.
            NotifyHostPsdReady(true);
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview,
                metricsContext,
                previewReady ? L"received" : L"failed");
            return 0;
        }

        case WM_APP_LAYER_THUMB_READY: {
            std::unique_ptr<LayerThumbReady> ready(reinterpret_cast<LayerThumbReady*>(lParam));
            if (!ready) return 0;

            // A text-move proxy is prepared from immutable source glyph and
            // background pixels. Other document revisions do not invalidate
            // that proof; only session/document ownership does. Ordinary image
            // previews remain revision-bound so stale pixels cannot appear.
            const bool stale =
                ready->sessionGeneration != g_sessionGeneration ||
                ready->documentGeneration != g_documentGeneration ||
                (!ready->textMoveProxyOnly && ready->revision != g_currentRevision);
            {
                std::lock_guard lock(g_layerThumbMutex);
                g_layerThumbPending.erase(ready->key);
                if (!stale && !ready->interactionSourceOnly && ready->bitmap)
                    g_layerThumbCache[ready->key] = ready->bitmap;
                if (g_layerThumbCache.size() > 256) g_layerThumbCache.clear();
            }
            if (stale) return 0;
            if (ready->textMoveProxyOnly) {
                // The source is immutable for this document generation. Only
                // the selected text target may replace its bounded cache.
                if (g_doc && g_selectedLayer >= 0 &&
                    ready->sourceIndex == static_cast<size_t>(g_selectedLayer)) {
                    if (!ready->textMoveProxy &&
                        TextMoveProxyCurrent(static_cast<size_t>(g_selectedLayer)) &&
                        g_textMoveProxy) {
                        return 0;
                    }
                    g_textMoveProxyDocument = g_documentGeneration;
                    g_textMoveProxyLayer = g_selectedLayer;
                    g_textMoveProxy = std::move(ready->textMoveProxy);
                    g_textMoveBackgroundBitmap.Reset();
                    g_textMoveGlyphBitmap.Reset();
                    if (!g_textEditPending && !g_imageInteractionBaseline) LoadLayerIntoUi(g_selectedLayer);
                    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
                }
                return 0;
            }
            if (ready->interactionSourceOnly) {
                if (g_doc && ready->sourceIndex < g_doc->imageLayerCount() && ready->interactionSource) {
                    bool keepSource = g_selectedImageLayer == static_cast<int>(ready->sourceIndex);
                    size_t cachedOverlappingSources = 0;
                    if (!keepSource && g_selectedImageLayer >= 0 &&
                        static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
                        const auto& selected = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                        const double roiLeft = std::min(selected.originalContainer.x, static_cast<double>(selected.left));
                        const double roiTop = std::min(selected.originalContainer.y, static_cast<double>(selected.top));
                        const double roiRight = std::max(
                            selected.originalContainer.x + selected.originalContainer.width, static_cast<double>(selected.right));
                        const double roiBottom = std::max(
                            selected.originalContainer.y + selected.originalContainer.height, static_cast<double>(selected.bottom));
                        const auto& candidate = g_doc->imageInfo(ready->sourceIndex);
                        keepSource = candidate.visible && candidate.right > roiLeft && candidate.left < roiRight &&
                            candidate.bottom > roiTop && candidate.top < roiBottom;
                        if (keepSource) {
                            for (size_t i = 0; i < g_doc->imageLayerCount(); ++i) {
                                if (i == static_cast<size_t>(g_selectedImageLayer)) continue;
                                const auto& image = g_doc->imageInfo(i);
                                if (image.visible && image.right > roiLeft && image.left < roiRight &&
                                    image.bottom > roiTop && image.top < roiBottom && image.interactionSourcePreview)
                                    ++cachedOverlappingSources;
                            }
                            if (cachedOverlappingSources >= 8) keepSource = false;
                        }
                    }
                    if (keepSource) {
                        auto& image = g_doc->imageInfo(ready->sourceIndex);
                        image.interactionSourcePreview = std::move(ready->interactionSource);
                        if (g_selectedImageLayer == static_cast<int>(ready->sourceIndex)) {
                            LoadImageLayerIntoUi(g_selectedImageLayer);
                            SetPsdOperationStatus(L"图层交互预览已准备完成。");
                        }
                    }
                } else if (g_selectedImageLayer == static_cast<int>(ready->sourceIndex)) {
                    SetPsdOperationStatus(L"无法准备图层交互预览；该图层的变换操作暂时不可用。");
                }
                return 0;
            }

            if (g_layerList) InvalidateRect(g_layerList, nullptr, FALSE);
            if (g_batchList && IsWindowVisible(g_batchList)) InvalidateRect(g_batchList, nullptr, FALSE);
            return 0;
        }

        case WM_APP_IMAGE_PREVIEW_READY: {
            std::unique_ptr<PreviewAsyncResult> result(
                reinterpret_cast<PreviewAsyncResult*>(lParam));
            if (!result) return 0;
            const auto metricsContext = PsdMetricsContext(
                result->sessionGeneration,
                result->documentGeneration,
                result->requestGeneration,
                result->layer,
                result->revision);
            const auto previewGeneration = g_previewGeneration.load(std::memory_order_relaxed);
            const bool currentRequest = result->generation == previewGeneration &&
                result->requestGeneration == previewGeneration &&
                result->sessionGeneration == g_sessionGeneration &&
                result->documentGeneration == g_documentGeneration;
            const bool viewportOnly = !result->exactReady && result->viewportScene;
            if (!currentRequest ||
                (result->viewportRequest != 0 &&
                 result->viewportRequest != g_previewViewportRequest.load(std::memory_order_relaxed)) ||
                result->revision != g_currentRevision || !g_doc ||
                result->operationKind != DescribePreviewOperation(*g_doc).kind) {
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview, metricsContext, L"stale");
                if (currentRequest && !viewportOnly && g_previewAsyncPending && PsdCanMutate())
                    ScheduleExactPreviewAsync();
                if (!g_readyNotificationPending && !g_psdOpenBusy && !PsdPreviewPending() &&
                    !g_previewAsyncPending)
                    KillTimer(hwnd, IDT_PSD_ASYNC_RECOVERY);
                return 0;
            }
            if (viewportOnly) {
                if (result->viewportSampling && result->viewportSampling != CurrentViewportSampling())
                    return 0;
                if (result->operationKind == PreviewOperationKind::None) {
                    g_originalViewportScene = std::move(result->viewportScene);
                    return 0;
                }
                if (!g_imageInteractionBaseline) g_viewportDragPreview = {};
                g_viewportScene = std::move(result->viewportScene);
                g_viewportSceneGeneration = result->generation;
                if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
                return 0;
            }
            g_previewAsyncPending = false;
            if (!g_readyNotificationPending && !g_psdOpenBusy && !PsdPreviewPending())
                KillTimer(hwnd, IDT_PSD_ASYNC_RECOVERY);


            g_textMoveProxyLive = false;
            if (result->nativeBase) {
                g_imageNativeBasePreview = std::move(result->nativeBase);
            }
            if (result->exactReady) {
                const bool viewportChanged = result->viewportSampling != CurrentViewportSampling();
                if (!g_imageInteractionBaseline) g_viewportDragPreview = {};
                g_viewportScene = viewportChanged ? nullptr : std::move(result->viewportScene);
                g_viewportSceneGeneration = result->generation;
                if (!g_viewportScene) g_viewportCompositor.Reset();
                g_imageCompositedPreview = std::move(result->exactPreview);
                g_imagePreviewBgra = std::move(result->exactBgra);
                g_exactPreviewGeneration = result->generation;
                const bool provisional = result->textFidelity == psdtext::TextCompositeFidelity::Provisional;
                g_imageStackApproxNote = provisional
                    ? L"文字合成未通过像素校验，已限制保存和导出。"
                    : std::move(result->exactNote);
                g_textOverflowWarnings = std::move(result->overflowWarnings);
                g_textOverflowGeneration = result->generation;
                g_textOverflowSession = result->sessionGeneration;
                g_textOverflowDocument = result->documentGeneration;
                g_textOverflowRevision = result->revision;
                RefreshTextOverflowWarningUi();
                g_previewExactBitmapDirty = true;
                g_previewD2dExactBitmap.Reset();
                UpdateImagePreviewHint();
                if (provisional) {
                    SetPsdOperationStatus(g_imageStackApproxNote);
                } else if (g_infoLabel && GetWindowTextString(g_infoLabel) == kPsdExactPreviewRendering) {
                    SetPsdOperationStatus(g_imageStackApproxNote.empty()
                        ? L"精确预览已完成。"
                        : L"预览已完成 · " + g_imageStackApproxNote);
                }
                if (viewportChanged) QueueViewportRefinement();
            }
            if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdExactPreview,
                metricsContext,
                result->textFidelity == psdtext::TextCompositeFidelity::Provisional ? L"provisional" :
                result->exactReady ? L"received" : L"failed");
            return 0;
        }

        case WM_TIMER:
            if (wParam == IDT_PSD_TEXT_FONT_STATUS) {
                KillTimer(hwnd, IDT_PSD_TEXT_FONT_STATUS);
                // Read the current Inspector layer: selection, Undo and Cancel
                // can all replace the draft after the timer was armed.
                if (g_fontCatalogReady && PsdCanMutate() && g_selectedLayer >= 0 &&
                    static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
                    UpdateFontStatusForLayer(g_doc->info(static_cast<size_t>(g_selectedLayer)));
                }
                return 0;
            }
            if (wParam == IDT_PSD_FONT_CATALOG) {
                const bool completed = PollFontCatalog();
                if (completed || !g_fontCatalogTask.valid()) {
                    KillTimer(hwnd, IDT_PSD_FONT_CATALOG);
                    if (g_fontCatalogReady) PopulateFontCombo();
                    if (g_doc && g_selectedLayer >= 0) LoadLayerIntoUi(g_selectedLayer);
                }
                return 0;
            }
            if (wParam == IDT_PSD_ASYNC_RECOVERY) {
                HandlePsdAsyncDeliveryRecovery();
                return 0;
            }
            if (g_imagePreviewSettleTimerId && wParam == g_imagePreviewSettleTimerId) {
                KillImagePreviewSettleTimer(hwnd);
                if (g_imageInteractionBaseline && !g_previewDragging &&
                    !g_previewScaleFramePending && !g_numericScrubState.active) {
                    CommitImageInteractionUiFeedback();
                    EndFastImageInteraction(true);
                }
                return 0;
            }
            if (wParam == IDT_IMAGE_EXACT_PREVIEW_QUEUE) {
                KillTimer(hwnd, IDT_IMAGE_EXACT_PREVIEW_QUEUE);
                if (!g_imageInteractionBaseline && g_doc &&
                    (HasPendingImagePreviewEdit() || g_doc->hasVisualTextEdit())) {
                    QueueExactPreviewAsync();
                }
                return 0;
            }
            if (wParam == IDT_IMAGE_SCALE_FRAME) {
                StopImageScaleFrameTimer();
                ApplyPendingImageScaleFrame(true);
                return 0;
            }
            break;

        case WM_DROPFILES: {
            HDROP drop = reinterpret_cast<HDROP>(wParam);
            if (PsdPreviewPending()) {
                DragFinish(drop);
                return 0;
            }
            wchar_t path[32768]{};
            if (DragQueryFileW(drop, 0, path, static_cast<UINT>(std::size(path))) > 0) {
                std::filesystem::path p(path);
                auto ext = Lower(p.extension().wstring());
                if (PsdCanMutate() && g_workspaceTool == PsdWorkspaceTool::Batch &&
                    (ext == L".png" || ext == L".jpg" || ext == L".jpeg" || ext == L".bmp" || ext == L".tif" || ext == L".tiff")) {
                    const auto selected = SelectedBatchRef();
                    if (selected && selected->first == UnifiedLayerKind::Image) {
                        SetWindowTextW(g_batchNewContentEdit, path);
                        StageBatchCurrentRow();
                    }
                } else if (ext == L".psd" || ext == L".psb") {
                    OpenPsd(path);
                } else if (PsdCanMutate() && g_editorMode == 1 && g_doc && g_selectedImageLayer >= 0 &&
                           (ext == L".png" || ext == L".jpg" || ext == L".jpeg" ||
                            ext == L".bmp" || ext == L".tif" || ext == L".tiff")) {
                    PrepareReplacementForCurrentImage(path);
                } else {
                    MessageBoxW(hwnd,
                        L"请拖入 PSD/PSB；选中左侧可替换图像/智能对象后，也可以直接拖入 JPG/PNG/BMP/TIFF。",
                        L"PSD 编辑 Demo", MB_OK | MB_ICONINFORMATION);
                }
            }
            DragFinish(drop);
            return 0;
        }

        case WM_MOUSEWHEEL: {
            // The preview owns Inspector, History and canvas wheel behavior.
            // A focused tool button can receive WM_MOUSEWHEEL first; once it
            // bubbles here, route it through the same preview transaction path.
            if (ScrollPropertyWheel(wParam, lParam)) return 0;
            if (g_imagePreview && IsWindow(g_imagePreview)) {
                SendMessageW(g_imagePreview, WM_MOUSEWHEEL, wParam, lParam);
                return 0;
            }
            break;
        }
        case WM_VSCROLL: {
            if (!PsdCanBrowse()) return 0;
            if (reinterpret_cast<HWND>(lParam) != g_propertyScrollBar) break;
            const int code = LOWORD(wParam);
            SCROLLINFO info{sizeof(SCROLLINFO), SIF_TRACKPOS}; GetScrollInfo(g_propertyScrollBar, SB_CTL, &info);
            if (code == SB_THUMBTRACK || code == SB_THUMBPOSITION) g_propertyScroll = info.nTrackPos;
            else if (code == SB_LINEUP) g_propertyScroll -= 36;
            else if (code == SB_LINEDOWN) g_propertyScroll += 36;
            else if (code == SB_PAGEUP) g_propertyScroll -= 120;
            else if (code == SB_PAGEDOWN) g_propertyScroll += 120;
            else if (code == SB_TOP) g_propertyScroll = 0;
            else if (code == SB_BOTTOM) g_propertyScroll = g_propertyScrollMaximum;
            Layout(hwnd); return 0;
        }
        case WM_HSCROLL: {
            if (!PsdCanMutate()) return 0;
            if (reinterpret_cast<HWND>(lParam) == g_imageScaleTrack && !g_loadingUi && g_doc && g_editorMode == 2) {
                const auto sel = CurrentUnifiedSelectionRef();
                if (sel && sel->group && GroupScaleCapability(*sel)) {
                    const int scrollCode = LOWORD(wParam);
                    if (scrollCode == TB_ENDTRACK && !g_imageInteractionBaseline) return 0;
                    const int scalePosition = static_cast<int>(SendMessageW(g_imageScaleTrack, TBM_GETPOS, 0, 0));
                    if (!BeginPsdGroupInteractionTransaction(*sel, true)) return 0;
                    if (!g_groupInteractionBaselineBounds) return 0;
                    const auto base = *g_groupInteractionBaselineBounds;
                    const double factor = std::clamp(scalePosition / 100.0, 0.25, 4.0);
                    const double cx = base.x + base.width * 0.5;
                    const double cy = base.y + base.height * 0.5;
                    const double nw = std::max(1.0, base.width * factor);
                    const double nh = std::max(1.0, base.height * factor);
                    ScaleGroupDescendantsFromBaseline(*sel, *g_imageInteractionBaseline, base,
                        LayerContainerState{cx - nw * 0.5, cy - nh * 0.5, nw, nh, 0.0});
                    UpdateViewportDragPreview();
                    UpdateGroupTransformUi();
                    const bool thumbGesture =
                        scrollCode == TB_THUMBTRACK || scrollCode == TB_THUMBPOSITION;
                    if (scrollCode == TB_ENDTRACK || !thumbGesture) {
                        EndFastImageInteraction(true);
                    } else if (g_imagePreview) {
                        InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
                    }
                }
                return 0;
            }
            if (reinterpret_cast<HWND>(lParam) == g_imageScaleTrack && !g_loadingUi &&
                g_doc && g_selectedImageLayer >= 0) {
                const size_t imageIndex = static_cast<size_t>(g_selectedImageLayer);
                const bool imageOwnsContainer =
                    g_doc->imageInfo(imageIndex).containerMode == ContainerMode::Removed;
                if (g_doc->imageContentTransformCapability(imageIndex) ||
                    (imageOwnsContainer && g_doc->imageContainerTransformCapability(imageIndex))) {
                    const int scrollCode = LOWORD(wParam);
                    if (scrollCode == TB_ENDTRACK && !g_imageInteractionBaseline) return 0;
                    const int scalePosition = static_cast<int>(SendMessageW(g_imageScaleTrack, TBM_GETPOS, 0, 0));
                    BeginFastImageInteraction(true);
                    if (!g_imageInteractionBaseline || g_imageInteractionLayer != g_selectedImageLayer)
                        return 0;
                    g_previewScaleLatestPos = scalePosition;
                    const bool scaleFramePending = g_previewScaleFramePending;
                    g_previewScaleFramePending = true;

                    const bool thumbGesture =
                        scrollCode == TB_THUMBTRACK || scrollCode == TB_THUMBPOSITION;
                    if (scrollCode == TB_ENDTRACK || !thumbGesture) {
                        // Flush the final thumb position before committing the
                        // single gesture. Line/page clicks are discrete operations.
                        StopImageScaleFrameTimer();
                        ApplyPendingImageScaleFrame(true);
                        CommitImageInteractionUiFeedback();
                        EndFastImageInteraction(true);
                    } else if (g_viewportDragPreview.base) {
                        if (!scaleFramePending && g_imagePreview)
                            InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
                    } else {
                        if (!ScheduleImageScaleFrame()) ApplyPendingImageScaleFrame(true);
                    }
                }
                return 0;
            }
            break;
        }

        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            const bool browseCommand = id == IDC_CLOSE_BUTTON ||
                id == IDC_LAYER_SEARCH_EDIT || id == IDC_LAYER_LIST ||
                id == IDC_LAYER_VIEW_FILTER || id == IDC_LAYER_TARGET_MENU || id == IDC_LAYER_ALIAS_EDIT ||
                id == IDC_TOOL_SELECT_MOVE || id == IDC_TOOL_TEXT ||
                id == IDC_TOOL_IMAGE || id == IDC_TOOL_TRANSFORM ||
                id == IDC_TOOL_BATCH;
            const bool recoveryCommand = (id == IDC_UNDO && CanRecoverFailedPreview()) ||
                (id == IDC_TEXT_CANCEL && CanCancelFailedTextEdit());
            if (!PsdCanMutate() && !browseCommand && !recoveryCommand) return 0;

            if (id==IDC_MORE_COMMANDS && code==BN_CLICKED) {
                HMENU menu=CreatePopupMenu(),file=CreatePopupMenu(),edit=CreatePopupMenu();
                if (!menu||!file||!edit) {for (HMENU m : {menu,file,edit}) if (m) DestroyMenu(m);return 0;}
                const auto add=[](HMENU m,HWND control) {
                    wchar_t caption[128]{};GetWindowTextW(control,caption,128);
                    AppendMenuW(m,MF_STRING|(IsWindowEnabled(control)?0:MF_GRAYED),GetDlgCtrlID(control),caption);
                };
                for (HWND h : {g_saveOriginalButton,g_saveButton,g_imageExportButton}) add(file,h);
                AppendMenuW(file,MF_SEPARATOR,0,nullptr);add(file,g_closeButton);
                for (HWND h : {g_undoButton,g_redoButton}) add(edit,h);
                AppendMenuW(edit,MF_SEPARATOR,0,nullptr);
                for (HWND h : {g_renderToImageButton,g_containerAdjustButton,g_containerRemoveButton}) add(edit,h);
                AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(file),L"文件");
                AppendMenuW(menu,MF_POPUP,reinterpret_cast<UINT_PTR>(edit),L"编辑");
                RECT r{};GetWindowRect(g_moreCommandsButton,&r);
                const UINT command=fasticc::TrackTogglePopupMenuEx(
                    menu, 0u, r.right, r.top, hwnd, g_moreCommandsButton, g_popupToggleGuard);
                DestroyMenu(menu);if (command) SendMessageW(hwnd,WM_COMMAND,MAKEWPARAM(command,BN_CLICKED),0);return 0;
            }

            if (code == BN_CLICKED) {
                if (id == IDC_TOOL_SELECT_MOVE) { SetWorkspaceTool(PsdWorkspaceTool::SelectMove); return 0; }
                if (id == IDC_TOOL_TEXT) { SetWorkspaceTool(PsdWorkspaceTool::Text); return 0; }
                if (id == IDC_TOOL_IMAGE) { SetWorkspaceTool(PsdWorkspaceTool::ImageReplace); return 0; }
                if (id == IDC_TOOL_TRANSFORM) { SetWorkspaceTool(PsdWorkspaceTool::Transform); return 0; }
                if (id == IDC_TOOL_BATCH) { SetWorkspaceTool(PsdWorkspaceTool::Batch); return 0; }
                if (id == IDC_CLIPPING_MOVE_INDEPENDENT || id == IDC_CLIPPING_MOVE_LINKED) {
                    if (id == IDC_CLIPPING_MOVE_LINKED && g_doc) {
                        const auto ref = CurrentUnifiedSelectionRef();
                        size_t stackIndex = 0;
                        bool isBase = false;
                        if (ref && ref->kind == UnifiedLayerKind::Text &&
                            ref->sourceIndex < g_doc->layerCount()) {
                            const auto& li = g_doc->info(ref->sourceIndex);
                            stackIndex = li.stackIndex;
                            isBase = li.clipping == 0;
                        } else if (ref && ref->kind == UnifiedLayerKind::Image &&
                                   ref->sourceIndex < g_doc->imageLayerCount()) {
                            const auto& ii = g_doc->imageInfo(ref->sourceIndex);
                            stackIndex = ii.stackIndex;
                            isBase = ii.clipping == 0;
                        }
                        if (!isBase || !HasDeclaredAttachedChildren(*g_doc, stackIndex)) {
                            SetPsdOperationStatus(L"请选择一个带剪贴子图层的基底图层来启用关联移动。");
                            return 0;
                        }
                        std::wstring reason;
                        if (!AttachedChildrenCanTransform(*g_doc, stackIndex, &reason)) {
                            SetPsdOperationStatus(reason);
                            return 0;
                        }
                    }
                    FinishPsdImageInteraction();
                    g_clippingMoveMode = id == IDC_CLIPPING_MOVE_LINKED
                        ? PsdClippingMoveMode::Linked : PsdClippingMoveMode::Independent;
                    SetPsdOperationStatus(g_clippingMoveMode == PsdClippingMoveMode::Linked
                        ? L"关联移动已启用：移动剪贴基底时，可变换的剪贴子图层会一起移动，并共用一条历史记录。"
                        : L"独立移动已启用：只移动当前图层，剪贴子图层保留自己的坐标。");
                    InvalidateOwnerDrawButton(g_clippingIndependentButton);
                    InvalidateOwnerDrawButton(g_clippingLinkedButton);
                    return 0;
                }
                if (id == IDC_CLIPPING_MOVE_CANCEL) {
                    if (g_imageInteractionBaseline || g_previewDragging)
                        CancelPsdImageInteraction();
                    g_clippingMoveMode = PsdClippingMoveMode::Independent;
                    SetPsdOperationStatus(L"已取消当前移动并恢复独立移动。");
                    InvalidateOwnerDrawButton(g_clippingIndependentButton);
                    InvalidateOwnerDrawButton(g_clippingLinkedButton);
                    return 0;
                }
                if (id == IDC_TEXT_CANCEL) { CancelPendingTextEdit(); return 0; }
                if (id == IDC_TEXT_CONFIRM) { ConfirmPendingTextEdit(); return 0; }
                if (id == IDC_UNDO) { UndoPsdOperation(); return 0; }
                if (id == IDC_REDO) { RedoPsdOperation(); return 0; }
                if (id == IDC_RENDER_TO_IMAGE) { RenderAsImageAndEdit(); return 0; }
                if (id == IDC_CONTAINER_ADJUST) { SetWorkspaceTool(PsdWorkspaceTool::Transform); LoadContainerControls(); return 0; }
                if (id == IDC_CONTAINER_REMOVE) { RemoveCurrentContainer(); Layout(hwnd); return 0; }
                if (id == IDC_CONTAINER_RESTORE) { RestoreCurrentContainer(); Layout(hwnd); return 0; }
                if (id == IDC_CONTAINER_LOCK && g_doc && g_selectedImageLayer >= 0) {
                    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                    ii.containerAspectLocked = !ii.containerAspectLocked;
                    SetWindowTextW(g_containerLockButton, ii.containerAspectLocked ? L"锁定比例" : L"自由比例");
                    InvalidateRect(g_containerLockButton, nullptr, TRUE);
                    return 0;
                }
                if (id == IDC_TEXT_COLOR && g_doc && g_selectedLayer >= 0) {
                    CHOOSECOLORW cc{};
                    static COLORREF custom[16]{};
                    const auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
                    const COLORREF initial = RGB(
                        static_cast<BYTE>(std::clamp(li.editedFillR, 0.0, 1.0) * 255.0),
                        static_cast<BYTE>(std::clamp(li.editedFillG, 0.0, 1.0) * 255.0),
                        static_cast<BYTE>(std::clamp(li.editedFillB, 0.0, 1.0) * 255.0));
                    cc.lStructSize = sizeof(cc); cc.hwndOwner = hwnd; cc.rgbResult = initial;
                    cc.lpCustColors = custom; cc.Flags = CC_FULLOPEN | CC_RGBINIT;
                    if (ChooseColorW(&cc)) {
                        if (!BeginPendingTextEdit()) return 0;
                        auto& editable = g_doc->info(static_cast<size_t>(g_selectedLayer));
                        editable.editedFillR = GetRValue(cc.rgbResult) / 255.0;
                        editable.editedFillG = GetGValue(cc.rgbResult) / 255.0;
                        editable.editedFillB = GetBValue(cc.rgbResult) / 255.0;
                        RecomputeTextLayerDirty(editable);
                        RefreshTextOverflowWarningUi();
                        ScheduleExactPreviewAsync();
                        UpdateDirtyStatus();
                    }
                    return 0;
                }
            }

            if (id == IDC_BATCH_SEARCH && code == EN_CHANGE && !g_loadingUi) { PopulateBatchList(); return 0; }
            if (id == IDC_BATCH_FILTER && code == CBN_SELCHANGE && !g_loadingUi) { PopulateBatchList(); return 0; }
            if (id == IDC_BATCH_CHOOSE_IMAGE && code == BN_CLICKED) { ChooseBatchImage(); return 0; }
            if (id == IDC_BATCH_STAGE && code == BN_CLICKED) { StageBatchCurrentRow(); return 0; }
            if (id == IDC_BATCH_CANCEL && code == BN_CLICKED) {
                g_batchPending.clear(); SetWindowTextW(g_batchNewContentEdit, L""); PopulateBatchList();
                SetWorkspaceTool(PsdWorkspaceTool::SelectMove); return 0;
            }
            if (id == IDC_BATCH_CONFIRM && code == BN_CLICKED) { ConfirmBatchEdits(); return 0; }

            if (id == IDC_CLOSE_BUTTON && code == BN_CLICKED) {
                SendMessageW(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            if (id == IDC_LAYER_SEARCH_EDIT && code == EN_CHANGE && !g_loadingUi) {
                g_revealedLayerStack.reset();
                ApplyLayerFilterPreserveSelection(true);
                return 0;
            }
            if (id == IDC_LAYER_VIEW_FILTER && code == CBN_SELCHANGE && !g_loadingUi) {
                const int selected = static_cast<int>(SendMessageW(g_layerViewFilter, CB_GETCURSEL, 0, 0));
                if (selected >= 0 && selected <= static_cast<int>(LayerViewFilter::Protected)) {
                    g_layerView = static_cast<LayerViewFilter>(selected);
                    g_revealedLayerStack.reset();
                    ApplyLayerFilterPreserveSelection(true);
                }
                return 0;
            }
            if (id == IDC_LAYER_TARGET_MENU && code == BN_CLICKED && PsdCanBrowse()) {
                const auto ref = CurrentUnifiedSelectionRef();
                if (!ref || g_textEditPending) return 0;
                const auto documentGeneration = g_documentGeneration;
                const auto sessionGeneration = g_sessionGeneration;
                HMENU menu = CreatePopupMenu();
                if (!menu) return 0;
                AppendMenuW(menu, MF_STRING, 1, L"加入快速编辑目标 / 常用");
                AppendMenuW(menu, MF_STRING, 2, L"从快速编辑目标排除");
                AppendMenuW(menu, MF_STRING, 3, L"恢复自动分类");
                RECT r{}; GetWindowRect(g_layerTargetMenu, &r);
                const UINT cmd = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_LEFTALIGN,
                    r.left, r.bottom, 0, hwnd, nullptr);
                DestroyMenu(menu);
                if (cmd && PsdCanBrowse() && !g_textEditPending &&
                    documentGeneration == g_documentGeneration && sessionGeneration == g_sessionGeneration)
                    SetQuickLayerTarget(*ref, cmd == 3 ? std::nullopt : std::optional<bool>(cmd == 1));
                return 0;
            }
            if (id == IDC_LAYER_ALIAS_EDIT && code == EN_CHANGE && !g_loadingUi && PsdCanBrowse()) {
                const auto ref = CurrentUnifiedSelectionRef();
                if (ref) {
                    const auto alias = GetWindowTextString(g_layerAliasEdit);
                    if (alias.empty()) g_layerAliases.erase(ref->stackIndex);
                    else g_layerAliases[ref->stackIndex] = alias;
                    g_layerViewPreferencesDirty = true;
                    RefreshUnifiedLayerRow(ref->kind, ref->sourceIndex);
                }
                return 0;
            }
            if (id == IDC_LAYER_ALIAS_EDIT && code == EN_KILLFOCUS && !g_loadingUi) {
                SaveLayerViewPreferences();
                return 0;
            }
            if (id == IDC_REPLACE_CURRENT_BUTTON && code == BN_CLICKED) {
                ReplaceTextFromSearch(false);
                return 0;
            }
            if (id == IDC_REPLACE_ALL_BUTTON && code == BN_CLICKED) {
                ReplaceTextFromSearch(true);
                return 0;
            }
            if (id == IDC_FONT_SEARCH_EDIT && code == EN_CHANGE && !g_loadingUi) {
                PopulateFontComboFiltered(GetWindowTextString(g_fontSearchEdit));
                return 0;
            }

            if (id == IDC_LAYER_LIST && code == LBN_DBLCLK) {
                const int row = static_cast<int>(SendMessageW(g_layerList, LB_GETCURSEL, 0, 0));
                if (row >= 0 && static_cast<size_t>(row) < g_unifiedLayers.size()) {
                    const auto ref = g_unifiedLayers[static_cast<size_t>(row)];
                    if (ref.group && g_layerView == LayerViewFilter::All && !g_textEditPending &&
                        GetWindowTextString(g_layerSearchEdit).empty()) {
                        if (!g_collapsedGroupStackIndices.erase(ref.stackIndex))
                            g_collapsedGroupStackIndices.insert(ref.stackIndex);
                        ApplyLayerFilterPreserveSelection(false);
                    }
                }
                return 0;
            }

            if (id == IDC_LAYER_LIST && code == LBN_SELCHANGE) {
                if (g_textEditPending) {
                    for (size_t i = 0; i < g_unifiedLayers.size(); ++i) {
                        if (g_unifiedLayers[i].kind == UnifiedLayerKind::Text &&
                            g_unifiedLayers[i].sourceIndex == g_pendingTextLayerIndex) {
                            SendMessageW(g_layerList, LB_SETCURSEL, static_cast<WPARAM>(i), 0);
                            break;
                        }
                    }
                    SetFocus(g_textEdit);
                    return 0;
                }
                if (const auto ref = CurrentUnifiedSelectionRef()) SelectUnifiedLayerByRef(*ref);
                return 0;
            }

            if (id == IDC_LAYER_NAME_EDIT && code == EN_CHANGE && !g_loadingUi) {
                if (g_doc && g_selectedLayer >= 0) {
                    fasticc::ScopedPerformanceStage timing(
                        fasticc::PerformanceStage::PsdTextInput,
                        CurrentPsdMetricsContext(
                            g_previewGeneration.load(std::memory_order_relaxed), g_selectedLayer));
                    if (!BeginPendingTextEdit(false)) return 0;
                    auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
                    li.editedName = GetWindowTextString(g_layerNameEdit);
                    li.nameChanged = li.editedName != li.originalName;
                    RecomputeTextLayerDirty(li);
                    RefreshUnifiedLayerRow(
                        UnifiedLayerKind::Text, static_cast<size_t>(g_selectedLayer));
                    UpdateDirtyStatus();
                }
                return 0;
            }

            if (id == IDC_TEXT_EDIT && code == EN_CHANGE && !g_loadingUi) {
                if (g_doc && g_selectedLayer >= 0) {
                    fasticc::ScopedPerformanceStage timing(
                        fasticc::PerformanceStage::PsdTextInput,
                        CurrentPsdMetricsContext(
                            g_previewGeneration.load(std::memory_order_relaxed), g_selectedLayer));
                    if (!BeginPendingTextEdit()) return 0;
                    auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
                    li.editedText = EditControlToPsdText(GetWindowTextString(g_textEdit));
                    RecomputeTextLayerDirty(li);
                    ScheduleExactPreviewAsync();
                    RefreshUnifiedLayerRow(
                        UnifiedLayerKind::Text, static_cast<size_t>(g_selectedLayer));
                    UpdateDirtyStatus();
                    // Font coverage is Inspector feedback; saving still checks
                    // every changed text layer against the active font.
                    if (!SetTimer(hwnd, IDT_PSD_TEXT_FONT_STATUS, PSD_TEXT_FONT_STATUS_DEBOUNCE_MS, nullptr))
                        UpdateFontStatusForLayer(li);
                }
                return 0;
            }

            if (id == IDC_FONT_SIZE_EDIT && code == EN_CHANGE && !g_loadingUi) {
                double value = 0.0;
                if (ParseFontSizeText(GetWindowTextString(g_fontSizeEdit), value)) {
                    ApplySelectedFontSize(value, false);
                }
                return 0;
            }
            if ((id == IDC_FONT_SIZE_MINUS || id == IDC_FONT_SIZE_PLUS) && code == BN_CLICKED) {
                if (g_doc && g_selectedLayer >= 0) {
                    const auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
                    const double step = (GetKeyState(VK_SHIFT) & 0x8000) ? 5.0 : 1.0;
                    ApplySelectedFontSize(li.editedFontSize + (id == IDC_FONT_SIZE_PLUS ? step : -step), true);
                }
                return 0;
            }

            if (id == IDC_FONT_COMBO && code == CBN_SELCHANGE) {
                OnFontSelectionChanged();
                return 0;
            }
            if (id == IDC_TEXT_ALIGN && code == CBN_SELCHANGE && !g_loadingUi && g_doc && g_selectedLayer >= 0) {
                fasticc::ScopedPerformanceStage timing(
                    fasticc::PerformanceStage::PsdTextInput,
                    CurrentPsdMetricsContext(
                        g_previewGeneration.load(std::memory_order_relaxed), g_selectedLayer));
                if (!BeginPendingTextEdit()) return 0;
                const int sel = static_cast<int>(SendMessageW(g_textAlignCombo, CB_GETCURSEL, 0, 0));
                auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
                li.editedJustification = sel == 2 ? 1 : (sel == 1 ? 2 : 0);
                RecomputeTextLayerDirty(li);
                RefreshTextOverflowWarningUi();
                ScheduleExactPreviewAsync();
                UpdateDirtyStatus();
                return 0;
            }

            if ((id == IDC_FONT_ADOBE_BUTTON || id == IDC_FONT_GOOGLE_BUTTON ||
                 id == IDC_FONT_WEB_BUTTON) && code == BN_CLICKED) {
                if (!g_fontSearchName.empty()) {
                    const std::string q = UrlEncodeUtf8(g_fontSearchName);
                    std::wstring url;
                    if (id == IDC_FONT_ADOBE_BUTTON) {
                        url = Utf8ToWide("https://fonts.adobe.com/search?query=" + q);
                    } else if (id == IDC_FONT_GOOGLE_BUTTON) {
                        url = Utf8ToWide("https://fonts.google.com/?query=" + q);
                    } else {
                        url = Utf8ToWide("https://www.bing.com/search?q=" + q + "+font+download");
                    }
                    OpenUrl(url);
                }
                return 0;
            }

            if (id == IDC_IMAGE_NAME_EDIT && code == EN_SETFOCUS && !g_loadingUi && g_doc) {
                g_imageNameBaseline = SnapshotPsdDocument(g_selectedImageLayer);
                if (!g_imageNameBaseline) SetPsdOperationStatus(L"无法创建图层名称撤销快照。");
                return 0;
            }
            if (id == IDC_IMAGE_NAME_EDIT && code == EN_KILLFOCUS && g_imageNameBaseline) {
                auto baseline = std::move(g_imageNameBaseline);
                CommitOperationFromBaseline(std::move(baseline), L"修改图层名");
                return 0;
            }
            if (id == IDC_IMAGE_NAME_EDIT && code == EN_CHANGE && !g_loadingUi) {
                if (g_doc && g_selectedImageLayer >= 0) {
                    if (!g_imageNameBaseline) {
                        g_imageNameBaseline = SnapshotPsdDocument(g_selectedImageLayer);
                        if (!g_imageNameBaseline) return 0;
                    }
                    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                    ii.editedName = GetWindowTextString(g_imageNameEdit);
                    ii.nameChanged = ii.editedName != ii.originalName;
                    ii.dirty = ii.nameChanged || ii.sourceImage != nullptr ||
                               ImageContentTransformChanged(ii) || ImageContainerChanged(ii);
                    RefreshUnifiedLayerRow(
                        UnifiedLayerKind::Image, static_cast<size_t>(g_selectedImageLayer));
                    UpdateDirtyStatus();
                }
                return 0;
            }

            if ((id == IDC_IMAGE_OFFSET_X || id == IDC_IMAGE_OFFSET_Y || id == IDC_IMAGE_ROTATION) &&
                code == EN_KILLFOCUS && !g_loadingUi && g_doc && g_selectedImageLayer >= 0) {
                double x=0.0, y=0.0, rotation=0.0;
                if (ParseDoubleControl(g_imageOffsetXEdit, x) && ParseDoubleControl(g_imageOffsetYEdit, y) &&
                    ParseDoubleControl(g_imageRotationEdit, rotation)) {
                    auto baseline = SnapshotPsdDocument(g_selectedImageLayer);
                    if (!baseline) return 0;
                    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                    const bool imageOwnsContainer = ii.containerMode == ContainerMode::Removed;
                    if (imageOwnsContainer && !g_doc->imageContainerTransformCapability(static_cast<size_t>(g_selectedImageLayer))) return 0;
                    if (!imageOwnsContainer && !g_doc->imageContentTransformCapability(static_cast<size_t>(g_selectedImageLayer))) return 0;
                    const bool changed = imageOwnsContainer
                        ? (std::fabs(ii.currentContainer.x - x) > 1e-6 ||
                           std::fabs(ii.currentContainer.y - y) > 1e-6 ||
                           std::fabs(ii.currentContainer.rotation - rotation) > 1e-6)
                        : (std::fabs(ii.offsetX - x) > 1e-6 ||
                           std::fabs(ii.offsetY - y) > 1e-6 ||
                           std::fabs(ii.imageRotation - rotation) > 1e-6);
                    if (changed) {
                        if (imageOwnsContainer) {
                            ii.currentContainer.x = x;
                            ii.currentContainer.y = y;
                            ii.currentContainer.rotation = rotation;
                            SyncImageBoundsFromContainer(ii);
                        } else {
                            ii.offsetX = x; ii.offsetY = y; ii.imageRotation = rotation;
                        }
                        ii.pendingRaster.reset();
                        ii.dirty = true;
                        if (ii.smartObjectEmbedded && !ii.smartObjectId.empty())
                            PropagateSharedSmartObjectEditState(static_cast<size_t>(g_selectedImageLayer), false);
                        CommitOperationFromBaseline(std::move(baseline), L"调整图片变换");
                        RebuildImagePreviewCache();
                        UpdateImageTransformUi();
                    }
                }
                return 0;
            }

            if ((id == IDC_CONTAINER_X || id == IDC_CONTAINER_Y || id == IDC_CONTAINER_W ||
                 id == IDC_CONTAINER_H || id == IDC_CONTAINER_ROTATION) && code == EN_KILLFOCUS && !g_loadingUi) {
                ApplyContainerControlsAsOperation();
                return 0;
            }

            if (id == IDC_IMAGE_CHOOSE_BUTTON && code == BN_CLICKED) {
                ChooseReplacementImage();
                return 0;
            }

            if (id == IDC_IMAGE_FIT_COMBO && code == CBN_SELCHANGE && !g_loadingUi) {
                if (g_doc && g_selectedImageLayer >= 0) {
                    const bool fast = BeginFastImageInteraction();
                    if (!g_imageInteractionBaseline) return 0;
                    auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                    const int mode = static_cast<int>(SendMessageW(g_imageFitCombo, CB_GETCURSEL, 0, 0));
                    if (mode >= 0 && mode <= static_cast<int>(ImageFitMode::Center)) ii.fitMode = static_cast<ImageFitMode>(mode);
                    ii.userScale = 1.0;
                    ii.offsetX = ii.offsetY = 0.0;
                    ii.imageRotation = 0.0;
                    ii.pendingRaster.reset();
                    ii.dirty = ii.nameChanged || ii.sourceImage != nullptr || ImageContainerChanged(ii);
                    if (ii.smartObjectEmbedded && !ii.smartObjectId.empty()) {
                        PropagateSharedSmartObjectEditState(
                            static_cast<size_t>(g_selectedImageLayer), false);
                    }
                    UpdateImageTransformUi();
                    SetPsdDynamicLabelText(g_imageStatus, BuildImageStatus(ii));
                    (void)fast;
                    UpdateViewportDragPreview();
                    EndFastImageInteraction(true);
                    UpdateDirtyStatus();
                }
                return 0;
            }

            if (id == IDC_IMAGE_RESET_BUTTON && code == BN_CLICKED) {
                ResetCurrentImageTransform();
                return 0;
            }

            if (id == IDC_IMAGE_EXPORT_BUTTON && code == BN_CLICKED) {
                ExportImageModulePreview();
                return 0;
            }

            if (id == IDC_SAVE_ORIGINAL_BUTTON && code == BN_CLICKED) {
                SaveOriginalDocument();
                return 0;
            }
            if (id == IDC_SAVE_BUTTON && code == BN_CLICKED) {
                SaveDocument();
                return 0;
            }
            break;
        }

        case WM_NOTIFY: {
            auto* hdr = reinterpret_cast<NMHDR*>(lParam);
            if (hdr && hdr->hwndFrom == g_layerTooltip && hdr->code == TTN_NEEDTEXTW) {
                auto* display = reinterpret_cast<NMTTDISPINFOW*>(lParam);
                g_layerTooltipText.clear();
                if (g_layerList && g_doc) {
                    POINT point{};
                    GetCursorPos(&point);
                    ScreenToClient(g_layerList, &point);
                    const LRESULT hit = SendMessageW(g_layerList, LB_ITEMFROMPOINT, 0,
                        MAKELPARAM(point.x, point.y));
                    const int row = HIWORD(hit) ? -1 : static_cast<int>(LOWORD(hit));
                    if (row >= 0 && static_cast<size_t>(row) < g_unifiedLayers.size()) {
                        const auto& ref = g_unifiedLayers[static_cast<size_t>(row)];
                        g_layerTooltipText = UnifiedLayerPrimaryName(ref) + L"\n" +
                            UnifiedLayerDetailLine(ref);
                    }
                }
                display->lpszText = g_layerTooltipText.empty()
                    ? const_cast<LPWSTR>(L"") : g_layerTooltipText.data();
                return 0;
            }
            if (hdr && hdr->hwndFrom == g_batchList && hdr->code == NM_CUSTOMDRAW) {
                auto* cd = reinterpret_cast<NMLVCUSTOMDRAW*>(lParam);
                if (cd->nmcd.dwDrawStage == CDDS_PREPAINT) return CDRF_NOTIFYITEMDRAW;
                if (cd->nmcd.dwDrawStage == CDDS_ITEMPREPAINT) return CDRF_NOTIFYSUBITEMDRAW;
                if (cd->nmcd.dwDrawStage == (CDDS_ITEMPREPAINT | CDDS_SUBITEM) && cd->iSubItem == 1) {
                    const int row = static_cast<int>(cd->nmcd.dwItemSpec);
                    LVITEMW item{}; item.mask = LVIF_PARAM; item.iItem = row;
                    if (ListView_GetItem(g_batchList, &item)) {
                        UnifiedLayerKind kind{}; size_t index=0;
                        if (DecodeBatchKey(static_cast<size_t>(item.lParam), kind, index)) {
                            UnifiedLayerRef ref{}; ref.kind=kind; ref.sourceIndex=index;
                            if (kind == UnifiedLayerKind::Text && index < g_doc->layerCount()) ref.stackIndex=g_doc->info(index).stackIndex;
                            else if (kind == UnifiedLayerKind::Image && index < g_doc->imageLayerCount()) ref.stackIndex=g_doc->imageInfo(index).stackIndex;
                            auto thumb = CachedLayerThumb(ref);
                            if (!thumb) RequestLayerThumbAsync(ref);
                            RECT cell{}; ListView_GetSubItemRect(g_batchList, row, 1, LVIR_BOUNDS, &cell);
                            HBRUSH bg = CreateSolidBrush((cd->nmcd.uItemState & CDIS_SELECTED) ? qiewer::editorshell::kBrandLightFill : qiewer::editorshell::kSurfaceCard);
                            FillRect(cd->nmcd.hdc, &cell, bg); DeleteObject(bg);
                            if (thumb && thumb->width && thumb->height && !thumb->bgra.empty()) {
                                const int cellHeight = static_cast<int>(cell.bottom - cell.top);
                                const int cellWidth = static_cast<int>(cell.right - cell.left);
                                const int maxSide = std::max(16, std::min(cellHeight - 6, cellWidth - 8));
                                const double scale = std::min(static_cast<double>(maxSide)/thumb->width, static_cast<double>(maxSide)/thumb->height);
                                const int dw = std::max(1, static_cast<int>(std::lround(thumb->width*scale)));
                                const int dh = std::max(1, static_cast<int>(std::lround(thumb->height*scale)));
                                const int dx = cell.left + (cell.right-cell.left-dw)/2;
                                const int dy = cell.top + (cell.bottom-cell.top-dh)/2;
                                BITMAPINFO bmi{}; bmi.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
                                bmi.bmiHeader.biWidth=static_cast<LONG>(thumb->width); bmi.bmiHeader.biHeight=-static_cast<LONG>(thumb->height);
                                bmi.bmiHeader.biPlanes=1; bmi.bmiHeader.biBitCount=32; bmi.bmiHeader.biCompression=BI_RGB;
                                SetStretchBltMode(cd->nmcd.hdc, HALFTONE);
                                StretchDIBits(cd->nmcd.hdc, dx,dy,dw,dh, 0,0,thumb->width,thumb->height, thumb->bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
                            }
                            return CDRF_SKIPDEFAULT;
                        }
                    }
                }
            }
            if (hdr && hdr->hwndFrom == g_batchList && hdr->code == LVN_ITEMCHANGED) {
                const auto selected = SelectedBatchRef();
                if (selected) {
                    const size_t key = BatchKey(selected->first, selected->second);
                    const auto it = g_batchPending.find(key);
                    const std::wstring value = it == g_batchPending.end() ? L"" : it->second.newContent;
                    g_loadingUi = true;
                    SetWindowTextW(g_batchNewContentEdit, value.c_str());
                    g_loadingUi = false;
                    EnableWindow(g_batchChooseImageButton, selected->first == UnifiedLayerKind::Image ? TRUE : FALSE);
                }
                return 0;
            }
            break;
        }

        case WM_KEYDOWN: {
            if (!PsdCanMutate() && wParam != VK_ESCAPE && wParam != VK_F1 &&
                !(wParam == 'Z' && CanRecoverFailedPreview()))
                return 0;
            const bool ctrl = g_controlledSaveSequenceActive && PsdControlledGuiValidationMode()
                ? g_controlledSaveCtrl : (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            const bool shift = g_controlledSaveSequenceActive && PsdControlledGuiValidationMode()
                ? g_controlledSaveShift : (GetKeyState(VK_SHIFT) & 0x8000) != 0;
            if (wParam == VK_F1 && !ctrl && GetFocus() == hwnd && !GetCapture()) {
                MessageBoxW(hwnd,
                    L"PSD 编辑\n左侧选择工具，右侧查看图层与属性；历史面板撤销或重做。\nCtrl+Z 撤销；Ctrl+Y 或 Ctrl+Shift+Z 重做。\n使用文件菜单保存、保存副本或导出。Esc/关闭会保护尚未保存的修改；文本编辑请先完成或取消当前输入。",
                    L"PSD 帮助", MB_OK | MB_ICONINFORMATION);
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                if (g_previewDragging || g_imageInteractionBaseline) {
                    CancelPsdImageInteraction();
                    return 0;
                }
                if (CanCancelFailedTextEdit()) { CancelPendingTextEdit(); return 0; }
                if (g_textEditPending) { CancelPendingTextEdit(); return 0; }
                if (g_workspaceTool == PsdWorkspaceTool::Batch) {
                    g_batchPending.clear();
                    if (g_batchNewContentEdit) SetWindowTextW(g_batchNewContentEdit, L"");
                    PopulateBatchList();
                    SetWorkspaceTool(PsdWorkspaceTool::SelectMove);
                    return 0;
                }
                SendMessageW(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            if (ctrl && ((shift && wParam == 'Z') || wParam == 'Y')) {
                RedoPsdOperation();
                return 0;
            }
            if (ctrl && wParam == 'Z') {
                UndoPsdOperation();
                return 0;
            }
            if (ctrl && wParam == 'S') {
                if (!g_textEditPending) {
                    if (shift) SaveDocument();
                    else SaveOriginalDocument();
                }
                return 0;
            }
            break;
        }

        case WM_CLOSE:
            if (g_forceClose) {
                if (g_imagePreview) KillTimer(g_imagePreview, IDT_EDITOR_EXIT_ANIMATION);
                g_exitAnimationActive = false;
                DestroyWindow(hwnd);
                return 0;
            }
            if (g_closing) return 0;
            if (!PsdCanMutate()) {
                // An exact-preview failure can leave a dirty, read-only
                // workspace. Never bypass the save gate and never trap the user.
                if (SessionDirty()) {
                    const int answer = PsdSaveMessageBox(hwnd,
                        L"当前 PSD 预览不可用，无法安全保存。\n\n确定 = 放弃未保存修改并退出\n取消 = 保留当前工作区",
                        L"退出 PSD 编辑", MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2);
                    if (answer != IDOK) return 0;
                }
                BeginPsdExitAnimation(hwnd);
                return 0;
            }
            PreparePsdCloseInteraction(hwnd);
            StoreCurrentLayerEdits();
            StoreCurrentImageEdits();
            if (g_textEditPending) {
                SetFocus(g_textEdit);
                PsdSaveMessageBox(hwnd, L"当前文字修改还没有确定。请先点“确定”或“取消”。",
                            L"PSD 编辑", MB_OK | MB_ICONINFORMATION);
                return 0;
            }
            if (SessionDirty()) {
                const int answer = PsdSaveMessageBox(hwnd,
                    L"PSD 有未保存修改。\n\n是 = 保存并退出\n否 = 放弃并退出\n取消 = 继续编辑",
                    L"退出 PSD 编辑", MB_YESNOCANCEL | MB_ICONWARNING | MB_DEFBUTTON3);
                if (answer == IDCANCEL) return 0;
                if (answer == IDYES) {
                    SaveOriginalDocument();
                    if (SessionDirty()) return 0;
                }
            }
            BeginPsdExitAnimation(hwnd);
            return 0;

        case WM_DESTROY: {
            SaveLayerViewPreferences();
            KillTimer(hwnd, IDT_PSD_FONT_CATALOG);
            KillTimer(hwnd, IDT_PSD_TEXT_FONT_STATUS);
            g_psdReadiness = PsdWorkspaceReadiness::Closing;
            CancelPsdImageInteraction();
            const std::uint64_t closingGeneration = g_sessionGeneration;
            const auto closeContext = CurrentPsdMetricsContext(
                g_psdOpenGeneration.load(std::memory_order_relaxed));
            {
                std::lock_guard<std::mutex> lock(g_psdOpenWorkerMutex);
                g_psdOpenGeneration.fetch_add(1, std::memory_order_relaxed);
                g_psdOpenPendingJob.reset();
            }
            EmitPsdMetricsOutcome(
                fasticc::PerformanceStage::PsdOpen, closeContext, L"close");
            g_psdOpenBusy = false;
            CancelLayerThumbWork();
            KillImagePreviewSettleTimer(hwnd);
            if (g_imagePreview) KillTimer(g_imagePreview, IDT_EDITOR_ENTRY_ANIMATION);
            if (g_imagePreview) KillTimer(g_imagePreview, IDT_EDITOR_EXIT_ANIMATION);
            StopImageScaleFrameTimer();
            StopPreviewWorker();
            DrainPsdAsyncMessages(hwnd);
            ReleasePreviewD2DTarget();
            g_previewD2dFactory.Reset();
            g_doc.reset();
            g_openPath.clear();
            g_openIdentity = {};
            g_openVersion = {};
            g_deferShowUntilReady = false;
            g_psdWorkspaceReadyInfoText.clear();
            g_readyNotified = false;
            g_readyNotificationPending = false;
            g_readyNotificationSuccess = true;
            ClearHostEntryPreview();
            if (g_uiFont) {
                DeleteObject(g_uiFont);
                g_uiFont = nullptr;
            }
            if (g_batchRowImageList) { ImageList_Destroy(g_batchRowImageList); g_batchRowImageList = nullptr; }
            if (g_panelBrush) { DeleteObject(g_panelBrush); g_panelBrush = nullptr; }
            if (g_editBrush) { DeleteObject(g_editBrush); g_editBrush = nullptr; }
            g_hwnd = nullptr;
            g_closing = false;
            g_closeAnimate = true;
            g_exitAnimationActive = false;
            g_exitAnimationStartRect = RECT{};
            g_exitAnimationStartedAt = 0u;
            g_hoveredOwnerDrawButton = nullptr;
            g_forceClose = false;
#if defined(QIEWER_ENABLE_TEST_HOOKS)
            g_controlledDpiOverride.store(0u, std::memory_order_release);
#endif
            if (g_parentHwnd && IsWindow(g_parentHwnd)) {
                PostMessageW(g_parentHwnd, qiewer::psdedit::kMessageQuickEditClosed,
                             static_cast<WPARAM>(closingGeneration), 0);
            }
            return 0;
        }
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// Heavy PSD workers are process-lifetime services. Workspace close only cancels
// generations/queues and therefore never blocks the UI on join(). The same
// public shutdown API is used by Viewer teardown and this finalizer fallback.
struct PsdBackgroundWorkerFinalizer {
    ~PsdBackgroundWorkerFinalizer() {
        qiewer::psdedit::ShutdownNativeExecution();
    }
};
PsdBackgroundWorkerFinalizer g_psdBackgroundWorkerFinalizer;
