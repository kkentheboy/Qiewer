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

void SetHoveredOwnerDrawCombo(HWND combo) noexcept {
    if (g_hoveredOwnerDrawCombo == combo) return;
    const HWND previous = g_hoveredOwnerDrawCombo;
    g_hoveredOwnerDrawCombo = combo;
    if (previous && IsWindow(previous)) InvalidateRect(previous, nullptr, FALSE);
    if (combo && IsWindow(combo)) InvalidateRect(combo, nullptr, FALSE);
}

std::wstring ReadComboDisplayText(HWND combo) {
    if (!combo) return {};
    const LRESULT sel = SendMessageW(combo, CB_GETCURSEL, 0, 0);
    if (sel >= 0) {
        const LRESULT len = SendMessageW(combo, CB_GETLBTEXTLEN, static_cast<WPARAM>(sel), 0);
        if (len > 0 && len < 512) {
            std::wstring text(static_cast<size_t>(len) + 1u, L'\0');
            SendMessageW(combo, CB_GETLBTEXT, static_cast<WPARAM>(sel),
                reinterpret_cast<LPARAM>(text.data()));
            text.resize(static_cast<size_t>(len));
            return text;
        }
    }
    const int winLen = GetWindowTextLengthW(combo);
    if (winLen > 0 && winLen < 512) {
        std::wstring text(static_cast<size_t>(winLen) + 1u, L'\0');
        GetWindowTextW(combo, text.data(), winLen + 1);
        text.resize(static_cast<size_t>(winLen));
        return text;
    }
    return {};
}

LRESULT CALLBACK OwnerDrawComboSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            if (dc) {
                RECT rc{};
                GetClientRect(hwnd, &rc);
                const int w = rc.right - rc.left;
                const int h = rc.bottom - rc.top;
                if (w > 0 && h > 0) {
                    HDC memDc = CreateCompatibleDC(dc);
                    HBITMAP memBmp = memDc ? CreateCompatibleBitmap(dc, w, h) : nullptr;
                    HGDIOBJ oldBmp = (memDc && memBmp) ? SelectObject(memDc, memBmp) : nullptr;
                    const bool offscreen = memDc && memBmp && oldBmp && oldBmp != HGDI_ERROR;
                    if (memDc && !offscreen) {
                        if (memBmp) DeleteObject(memBmp);
                        DeleteDC(memDc);
                        memDc = nullptr;
                        memBmp = nullptr;
                    }
                    HDC targetDc = offscreen ? memDc : dc;
                    const RECT surface{0, 0, w, h};
                    const UINT dpi = PsdWorkspaceDpi(hwnd);
                    const float scale = static_cast<float>(dpi) / 96.0f;
                    const bool enabled = IsWindowEnabled(hwnd) != FALSE;
                    const bool dropped = SendMessageW(hwnd, CB_GETDROPPEDSTATE, 0, 0) != 0;
                    const bool focused = enabled && (GetFocus() == hwnd || dropped);
                    const bool hovered = enabled && g_hoveredOwnerDrawCombo == hwnd;
                    const COLORREF fill = enabled
                        ? qiewer::editorshell::kSurfaceCard : qiewer::editorshell::kGroupBg;
                    const COLORREF border = !enabled ? qiewer::editorshell::kDividerColor
                        : focused ? qiewer::editorshell::kPrimarySubmit
                        : hovered ? qiewer::editorshell::kBrandLightBorder
                        : qiewer::editorshell::kControlBorder;
                    const float borderW = focused ? std::max(1.0f, 1.5f * scale) : std::max(1.0f, scale);
                    const bool isCardCombo = hwnd == g_fontCombo || hwnd == g_imageFitCombo;
                    const COLORREF outerBg = isCardCombo
                        ? qiewer::editorshell::kSurfaceCard : qiewer::editorshell::kPanelColor;
                    qiewer::editorshell::PaintSmoothRoundRect(
                        targetDc, surface, 5.0f * scale,
                        outerBg, true, fill, true, border, borderW);

                    const std::wstring text = ReadComboDisplayText(hwnd);
                    if (!text.empty()) {
                        RECT textRc = surface;
                        textRc.left += PsdUiPx(hwnd, 9);
                        textRc.right -= PsdUiPx(hwnd, 24);
                        SetBkMode(targetDc, TRANSPARENT);
                        SetTextColor(targetDc, enabled
                            ? qiewer::editorshell::kTextPrimary : qiewer::editorshell::kTextDisabled);
                        HFONT oldFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(targetDc, g_uiFont)) : nullptr;
                        DrawTextW(targetDc, text.c_str(), -1, &textRc,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                        if (oldFont) SelectObject(targetDc, oldFont);
                    }

                    const int iconSize = std::max(10, PsdUiPx(hwnd, 14));
                    const int iconX = surface.right - PsdUiPx(hwnd, 7) - iconSize;
                    const int iconY = (surface.bottom - iconSize) / 2;
                    const RECT iconRc{iconX, iconY, iconX + iconSize, iconY + iconSize};
                    qiewer::lucide::Draw(targetDc, iconRc, qiewer::lucide::Icon::ChevronDown,
                        enabled ? qiewer::editorshell::kNeutralIcon : qiewer::editorshell::kTextDisabled);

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
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
            SetHoveredOwnerDrawCombo(hwnd);
            break;
        }
        case WM_MOUSELEAVE:
            if (g_hoveredOwnerDrawCombo == hwnd) SetHoveredOwnerDrawCombo(nullptr);
            break;
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        case WM_ENABLE:
            InvalidateRect(hwnd, nullptr, FALSE);
            break;
        case WM_NCDESTROY:
            if (g_hoveredOwnerDrawCombo == hwnd) g_hoveredOwnerDrawCombo = nullptr;
            RemoveWindowSubclass(hwnd, OwnerDrawComboSubclassProc, subclassId);
            break;
        default:
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void UpdateOwnerDrawComboItemHeights(HWND owner) noexcept {
    if (!owner) return;
    const int itemH = std::max(20, PsdUiPx(owner, 24));
    for (HWND combo : {g_layerViewFilter, g_fontCombo, g_imageFitCombo, g_textAlignCombo,
            g_batchFilterCombo, g_batchReviewFilterCombo, g_batchImgFitCombo}) {
        if (!combo || !IsWindow(combo)) continue;
        SendMessageW(combo, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), itemH);
        SendMessageW(combo, CB_SETITEMHEIGHT, 0, itemH);
    }
}

void TrackOwnerDrawCombo(HWND combo) noexcept {
    if (!combo) return;
    const int itemH = std::max(20, PsdUiPx(GetParent(combo), 24));
    SendMessageW(combo, CB_SETITEMHEIGHT, static_cast<WPARAM>(-1), itemH);
    SendMessageW(combo, CB_SETITEMHEIGHT, 0, itemH);
    SetWindowSubclass(combo, OwnerDrawComboSubclassProc, kOwnerDrawComboSubclassId, 0);
}

void ApplyMultilineEditInnerMargins(HWND edit) noexcept {
    if (!edit || !IsWindow(edit)) return;
    RECT client{};
    if (!GetClientRect(edit, &client)) return;
    const int padX = std::max(4, PsdUiPx(edit, 6));
    const int padY = std::max(3, PsdUiPx(edit, 4));
    RECT inner{padX, padY, std::max(padX + 1, static_cast<int>(client.right) - padX),
        std::max(padY + 1, static_cast<int>(client.bottom) - padY)};
    SendMessageW(edit, EM_SETRECT, 0, reinterpret_cast<LPARAM>(&inner));
}

LRESULT CALLBACK MultilineTextEditSubclassProc(
    HWND edit, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData) {
    switch (msg) {
        case WM_NCCALCSIZE: {
            const int inset = std::max(2, PsdUiPx(edit, 3));
            RECT& rect = wParam ? reinterpret_cast<NCCALCSIZE_PARAMS*>(lParam)->rgrc[0]
                : *reinterpret_cast<RECT*>(lParam);
            if (rect.right - rect.left > inset * 2) {
                rect.left += inset;
                rect.right -= inset;
            }
            if (rect.bottom - rect.top > inset * 2) {
                rect.top += inset;
                rect.bottom -= inset;
            }
            return DefSubclassProc(edit, msg, wParam, lParam);
        }
        case WM_NCPAINT: {
            const LRESULT res = DefSubclassProc(edit, msg, wParam, lParam);
            RECT wr{};
            if (!GetWindowRect(edit, &wr)) return res;
            const int w = wr.right - wr.left;
            const int h = wr.bottom - wr.top;
            if (w <= 0 || h <= 0) return res;
            HDC dc = GetWindowDC(edit);
            if (dc) {
                const int inset = std::max(2, PsdUiPx(edit, 3));
                ExcludeClipRect(dc, inset, inset, std::max(inset, w - inset), std::max(inset, h - inset));
                const UINT dpi = PsdWorkspaceDpi(edit);
                const float scale = static_cast<float>(dpi) / 96.0f;
                const bool enabled = IsWindowEnabled(edit) != FALSE;
                const bool focused = enabled && GetFocus() == edit;
                const COLORREF outerBg = refData
                    ? static_cast<COLORREF>(refData & 0x00FFFFFFu)
                    : qiewer::editorshell::kSurfaceCard;
                const COLORREF border = !enabled ? qiewer::editorshell::kDividerColor
                    : focused ? qiewer::editorshell::kPrimarySubmit
                    : qiewer::editorshell::kControlBorder;
                const float borderW = focused ? std::max(1.0f, 1.5f * scale) : std::max(1.0f, scale);
                qiewer::editorshell::PaintSmoothRoundRect(
                    dc, RECT{0, 0, w, h}, 6.0f * scale,
                    outerBg, true, qiewer::editorshell::kSurfaceCard,
                    true, border, borderW);
                ReleaseDC(edit, dc);
            }
            return res;
        }
        case WM_SIZE:
        case WM_SETFONT: {
            const LRESULT res = DefSubclassProc(edit, msg, wParam, lParam);
            ApplyMultilineEditInnerMargins(edit);
            return res;
        }
        case WM_SETFOCUS:
        case WM_KILLFOCUS:
        case WM_ENABLE: {
            const LRESULT res = DefSubclassProc(edit, msg, wParam, lParam);
            RedrawWindow(edit, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME);
            return res;
        }
        case WM_NCDESTROY:
            RemoveWindowSubclass(edit, MultilineTextEditSubclassProc, subclassId);
            break;
        default:
            break;
    }
    return DefSubclassProc(edit, msg, wParam, lParam);
}

void EnableMultilineEditRoundedBorder(
    HWND edit, COLORREF outerBg = qiewer::editorshell::kSurfaceCard) noexcept {
    if (!edit || !IsWindow(edit)) return;
    SetWindowSubclass(edit, MultilineTextEditSubclassProc, kMultilineTextEditSubclassId,
        static_cast<DWORD_PTR>(outerBg & 0x00FFFFFFu));
    SetWindowPos(edit, nullptr, 0, 0, 0, 0,
        SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    ApplyMultilineEditInnerMargins(edit);
}

std::optional<std::uint32_t> CurrentSelectedTextLayerRgb() noexcept {
    if (!g_doc || g_selectedLayer < 0 ||
        static_cast<size_t>(g_selectedLayer) >= g_doc->layerCount()) {
        return std::nullopt;
    }
    const auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
    const auto byte = [](double v) noexcept -> std::uint32_t {
        return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0));
    };
    return (byte(li.editedFillR) << 16) | (byte(li.editedFillG) << 8) | byte(li.editedFillB);
}

void RecreatePsdUiFont(HWND hwnd) {
    const int fontHeight = -std::max(12, PsdUiPx(hwnd, qiewer::editorshell::kBodyFontLogicalPx));
    HFONT replacement = CreateFontW(fontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, fasticc::UiTypography::family);
    if (!replacement) return;
    const int smallFontHeight = -std::max(11, PsdUiPx(hwnd, fasticc::UiTypography::auxiliary));
    HFONT replacementBold = CreateFontW(fontHeight, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, fasticc::UiTypography::family);
    HFONT replacementSmall = CreateFontW(smallFontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, fasticc::UiTypography::family);
    HFONT replacementSmallBold = CreateFontW(smallFontHeight, 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, fasticc::UiTypography::family);
    HFONT replacementItalic = CreateFontW(smallFontHeight, 0, 0, 0, FW_SEMIBOLD, TRUE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, fasticc::UiTypography::family);
    HFONT replacementMono = CreateFontW(fontHeight, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_DONTCARE, L"Consolas");
    HFONT previous = g_uiFont;
    HFONT previousBold = g_uiBoldFont;
    HFONT previousSmall = g_uiSmallFont;
    HFONT previousSmallBold = g_uiSmallBoldFont;
    HFONT previousItalic = g_uiItalicFont;
    HFONT previousMono = g_monoFont;
    g_uiFont = replacement;
    g_uiBoldFont = replacementBold;
    g_uiSmallFont = replacementSmall;
    g_uiSmallBoldFont = replacementSmallBold;
    g_uiItalicFont = replacementItalic;
    g_monoFont = replacementMono;
    EnumChildWindows(hwnd, [](HWND child, LPARAM fontParam) -> BOOL {
        SendMessageW(child, WM_SETFONT, static_cast<WPARAM>(fontParam), TRUE);
        return TRUE;
    }, reinterpret_cast<LPARAM>(g_uiFont));
    if (previous) DeleteObject(previous);
    if (previousBold) DeleteObject(previousBold);
    if (previousSmall) DeleteObject(previousSmall);
    if (previousSmallBold) DeleteObject(previousSmallBold);
    if (previousItalic) DeleteObject(previousItalic);
    if (previousMono) DeleteObject(previousMono);
}


bool PsdImageContentAdjustActive() noexcept {
    return g_workspaceTool == PsdWorkspaceTool::SelectMove &&
        g_imageContentAdjustMode && g_doc && g_editorMode == 1 &&
        g_selectedImageLayer >= 0 &&
        static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount();
}

bool CanEnterImageContentAdjustMode(size_t imageIndex, std::wstring* reason) {
    if (!g_doc || !PsdCanMutate() || imageIndex >= g_doc->imageLayerCount()) {
        if (reason) *reason = L"当前无法调整容器内图片。";
        return false;
    }
    const auto& ii = g_doc->imageInfo(imageIndex);
    if (ii.curvesAdjustment) {
        if (reason) *reason = L"调整图层不支持内容裁切调整。";
        return false;
    }
    const auto cap = ii.containerMode == ContainerMode::Removed
        ? g_doc->imageContainerTransformCapability(imageIndex)
        : g_doc->imageContentTransformCapability(imageIndex);
    if (!cap) {
        if (reason) *reason = cap.reason;
        return false;
    }
    return true;
}

void SetImageContentAdjustMode(bool active, bool commitPendingInteraction) {
    if (active) {
        if (g_workspaceTool != PsdWorkspaceTool::SelectMove || g_editorMode != 1 ||
            g_selectedImageLayer < 0) return;
        std::wstring reason;
        if (!CanEnterImageContentAdjustMode(static_cast<size_t>(g_selectedImageLayer), &reason)) {
            if (!reason.empty()) SetPsdOperationStatus(reason);
            return;
        }
        if (commitPendingInteraction) FinishPsdImageInteraction();
        g_imageContentAdjustMode = true;
        if (g_containerAdjustButton) {
            SetWindowTextW(g_containerAdjustButton, L"完成调整");
            EnableWindow(g_containerAdjustButton, TRUE);
        }
        SetPsdOperationStatus(L"容器内图片调整：拖动或方向键调整内部偏移，Esc / Enter / 双击完成调整。");
    } else {
        if (commitPendingInteraction) FinishPsdImageInteraction();
        g_imageContentAdjustMode = false;
        if (g_containerAdjustButton) {
            SetWindowTextW(g_containerAdjustButton, L"调整容器内图片");
            const bool canAdjust = g_doc && g_selectedImageLayer >= 0 &&
                static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount() &&
                CanEnterImageContentAdjustMode(static_cast<size_t>(g_selectedImageLayer));
            EnableWindow(g_containerAdjustButton, canAdjust ? TRUE : FALSE);
        }
    }
    g_propertyScroll = 0;
    RefreshPsdInspectorLayout();
    if (g_imagePreview) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
}

std::optional<size_t> BatchRowKey(int row) {
    if (row < 0 || static_cast<size_t>(row) >= g_batchSession.visibleKeys.size()) return std::nullopt;
    return g_batchSession.visibleKeys[static_cast<size_t>(row)];
}

int BatchRowForKey(size_t key) {
    const auto it = std::find(g_batchSession.visibleKeys.begin(), g_batchSession.visibleKeys.end(), key);
    return it == g_batchSession.visibleKeys.end() ? -1
        : static_cast<int>(it - g_batchSession.visibleKeys.begin());
}

int BatchRowHeaderHeightPx(HWND hwnd) noexcept {
    return std::max(36, PsdUiPx(hwnd, 42));
}

bool BatchListKeyExpanded(size_t key) noexcept {
    return g_batchSession.selectedKeys.size() <= 1 &&
        g_batchSession.expandedKey.has_value() && *g_batchSession.expandedKey == key;
}

int DesiredBatchRowHeightPx(HWND hwnd, int row) noexcept {
    const int headerH = BatchRowHeaderHeightPx(hwnd);
    const auto key = BatchRowKey(row);
    if (!key || !BatchListKeyExpanded(*key)) return headerH;
    UnifiedLayerKind kind{}; size_t idx = 0;
    if (!DecodeBatchKey(*key, kind, idx)) return headerH;
    if (kind == UnifiedLayerKind::Text && g_doc && idx < g_doc->layerCount()) {
        const auto& li = g_doc->info(idx);
        const bool canAutoFit = li.paragraphText && li.hasTextBox && TextVisualEditCapability(*g_doc, idx).supported;
        return headerH + PsdUiPx(hwnd, canAutoFit ? 204 : 176);
    }
    return headerH + PsdUiPx(hwnd, 108);
}

void SyncBatchListItemHeights(HWND hwnd) {
    if (!g_batchList || !IsWindow(g_batchList)) return;
    const int count = static_cast<int>(SendMessageW(g_batchList, LB_GETCOUNT, 0, 0));
    bool changed = false;
    for (int i = 0; i < count; ++i) {
        const int target = DesiredBatchRowHeightPx(hwnd, i);
        const int cur = static_cast<int>(SendMessageW(g_batchList, LB_GETITEMHEIGHT, i, 0));
        if (cur != target) {
            SendMessageW(g_batchList, LB_SETITEMHEIGHT, i, target);
            changed = true;
        }
    }
    if (changed) InvalidateRect(g_batchList, nullptr, FALSE);
}

bool BatchListRowRect(int row, RECT& out) noexcept {
    out = RECT{};
    if (!g_batchList || row < 0) return false;
    return SendMessageW(g_batchList, LB_GETITEMRECT, row, reinterpret_cast<LPARAM>(&out)) != LB_ERR;
}

int BatchListHitTestRow(POINT pt) noexcept {
    if (!g_batchList) return -1;
    const LRESULT hit = SendMessageW(g_batchList, LB_ITEMFROMPOINT, 0, MAKELPARAM(pt.x, pt.y));
    if (HIWORD(hit) != 0) return -1;
    const int row = static_cast<int>(LOWORD(hit));
    if (row < 0 || static_cast<size_t>(row) >= g_batchSession.visibleKeys.size()) return -1;
    RECT rc{};
    if (!BatchListRowRect(row, rc) || !PtInRect(&rc, pt)) return -1;
    return row;
}

void BatchListEnsureVisible(int row) {
    if (!g_batchList || row < 0) return;
    const int count = static_cast<int>(SendMessageW(g_batchList, LB_GETCOUNT, 0, 0));
    if (row >= count) return;
    RECT client{};
    GetClientRect(g_batchList, &client);
    RECT rc{};
    if (!BatchListRowRect(row, rc)) return;
    if (rc.top >= client.top && rc.bottom <= client.bottom) return;
    if (rc.top < client.top || (rc.bottom - rc.top) >= (client.bottom - client.top)) {
        SendMessageW(g_batchList, LB_SETTOPINDEX, row, 0);
        return;
    }
    int top = std::max(0, static_cast<int>(SendMessageW(g_batchList, LB_GETTOPINDEX, 0, 0)));
    while (top < row) {
        ++top;
        SendMessageW(g_batchList, LB_SETTOPINDEX, top, 0);
        if (!BatchListRowRect(row, rc) || rc.bottom <= client.bottom) break;
    }
}

RECT BatchRowHeaderRect(const RECT& row) {
    const int hh = BatchRowHeaderHeightPx(g_batchList);
    return RECT{row.left, row.top, row.right, std::min(row.bottom, row.top + hh)};
}

RECT BatchRowAdjustRect(const RECT& row) {
    const RECT header = BatchRowHeaderRect(row);
    return RECT{header.right - PsdUiPx(g_batchList, 28),
        header.top + PsdUiPx(g_batchList, 6), header.right - PsdUiPx(g_batchList, 6),
        header.bottom - PsdUiPx(g_batchList, 6)};
}

RECT BatchRowChooseRect(const RECT& row) {
    const RECT adjust = BatchRowAdjustRect(row);
    return RECT{adjust.left - PsdUiPx(g_batchList, 68), adjust.top,
        adjust.left - PsdUiPx(g_batchList, 4), adjust.bottom};
}

void CommitBatchInlineText() {
    if (!g_batchSession.inlineEditKey || !g_batchNewContentEdit || g_loadingUi) return;
    const size_t key = *g_batchSession.inlineEditKey;
    if (g_batchSession.imeComposing) {
        if (HIMC context = ImmGetContext(g_batchNewContentEdit)) {
            ImmNotifyIME(context, NI_COMPOSITIONSTR, CPS_COMPLETE, 0);
            ImmReleaseContext(g_batchNewContentEdit, context);
        }
        g_batchSession.imeComposing = false;
    }
    StageBatchTextDraft(key, GetWindowTextString(g_batchNewContentEdit));
}

void EndBatchInlineEdit(bool commit) {
    if (commit) CommitBatchInlineText();
    g_batchSession.inlineEditKey.reset();
    g_batchSession.imeComposing = false;
}

void HideBatchTextEditor() {
    if (!g_batchNewContentEdit ||
        !(GetWindowLongPtrW(g_batchNewContentEdit, GWL_STYLE) & WS_VISIBLE)) return;
    if (GetFocus() == g_batchNewContentEdit && g_hwnd) SetFocus(g_hwnd);
    ShowWindow(g_batchNewContentEdit, SW_HIDE);
}

void HideBatchDrawerControls() {
    HideBatchTextEditor();
    for (HWND hnd : {g_batchFontSizeLabel, g_batchFontSizeEdit, g_batchFontSizeUnitLabel,
                     g_batchAutoFitCheck, g_batchMinFontSizeLabel, g_batchMinFontSizeEdit, g_batchMinFontSizeUnitLabel,
                     g_batchAutoFitHintLabel, g_batchAutoClampCheck, g_batchChooseImageButton,
                     g_batchImgBoundaryFreeButton, g_batchImgBoundaryFrameButton,
                     g_batchImgFitOpt0Button, g_batchImgFitOpt1Button, g_batchImgFitOpt2Button,
                     g_batchImgFitCombo, g_batchImgScaleTrack,
                     g_batchImgScaleEdit, g_batchImgOffsetXEdit, g_batchImgOffsetYEdit, g_batchImgRotationEdit,
                     g_batchImgResetFrameButton, g_batchLocateButton, g_batchFitCanvasButton, g_batchPropResetRowButton}) {
        if (hnd && IsWindowVisible(hnd)) ShowWindow(hnd, SW_HIDE);
    }
}

void PositionBatchExpandedControls() {
    if (g_batchSession.positioningEditor) return;
    if (g_workspaceTool != PsdWorkspaceTool::Batch || !g_batchList || !g_hwnd || !g_doc) {
        HideBatchDrawerControls();
        return;
    }
    const bool multiSel = g_batchSession.selectedKeys.size() > 1;
    if (multiSel || !g_batchSession.expandedKey) {
        // Multi-select common actions are laid out by Layout() in a compact strip above the footer.
        if (!multiSel) HideBatchDrawerControls();
        else HideBatchTextEditor();
        return;
    }
    const size_t key = *g_batchSession.expandedKey;
    const int row = BatchRowForKey(key);
    UnifiedLayerKind kind{}; size_t idx = 0;
    if (row < 0 || !DecodeBatchKey(key, kind, idx)) {
        HideBatchDrawerControls();
        return;
    }
    RECT rowRc{}, client{};
    GetClientRect(g_batchList, &client);
    if (!BatchListRowRect(row, rowRc)) {
        HideBatchDrawerControls();
        return;
    }
    const int headerH = BatchRowHeaderHeightPx(g_hwnd);
    RECT drawer{rowRc.left, rowRc.top + headerH, rowRc.right, rowRc.bottom};
    if (drawer.bottom <= client.top + 4 || drawer.top >= client.bottom - 4 ||
        drawer.top < client.top || drawer.bottom > client.bottom) {
        HideBatchDrawerControls();
        return;
    }
    g_batchSession.positioningEditor = true;
    const auto px = [](int logical) { return PsdUiPx(g_hwnd, logical); };
    const auto place = [](HWND hnd, int x, int y, int w, int h, bool show) {
        if (!hnd) return;
        if (!show) {
            if (hnd == g_batchNewContentEdit) HideBatchTextEditor();
            else if (IsWindowVisible(hnd)) ShowWindow(hnd, SW_HIDE);
            return;
        }
        SetWindowPos(hnd, HWND_TOP, x, y, std::max(1, w), std::max(1, h),
            SWP_NOACTIVATE | SWP_SHOWWINDOW | SWP_NOCOPYBITS);
        InvalidateRect(hnd, nullptr, TRUE);
    };
    MapWindowPoints(g_batchList, g_hwnd, reinterpret_cast<POINT*>(&drawer), 2);
    const int padX = px(10);
    const int cx = drawer.left + padX;
    const int cw = std::max(80, static_cast<int>(drawer.right - drawer.left) - padX * 2);
    const int gap = px(6);
    int cy = drawer.top + px(6);

    if (kind == UnifiedLayerKind::Text && idx < g_doc->layerCount()) {
        // Hide image-only controls
        for (HWND hnd : {g_batchChooseImageButton, g_batchImgBoundaryFreeButton, g_batchImgBoundaryFrameButton,
                         g_batchImgFitOpt0Button, g_batchImgFitOpt1Button, g_batchImgFitOpt2Button,
                         g_batchImgFitCombo, g_batchImgScaleTrack, g_batchImgScaleEdit,
                         g_batchImgOffsetXEdit, g_batchImgOffsetYEdit, g_batchImgRotationEdit, g_batchImgResetFrameButton}) {
            place(hnd, 0, 0, 1, 1, false);
        }
        const auto& li = g_doc->info(idx);
        const bool canAutoFit = li.paragraphText && li.hasTextBox && TextVisualEditCapability(*g_doc, idx).supported;
        const auto pitFit = g_batchPending.find(key);
        const bool autoFitOn = canAutoFit && (pitFit == g_batchPending.end() ? true : pitFit->second.autoFitEnabled);

        const int editH = px(64);
        if (g_batchNewContentEdit) {
            place(g_batchNewContentEdit, cx, cy, cw, editH, true);
        }
        cy += editH + px(8);

        // Row 2: 字号 [ 70 ] pt
        const int lblW = px(30);
        const int ptW = px(52);
        const int unitW = px(20);
        place(g_batchFontSizeLabel, cx, cy + px(2), lblW, px(22), true);
        place(g_batchFontSizeEdit, cx + lblW + px(4), cy, ptW, px(24), true);
        place(g_batchFontSizeUnitLabel, cx + lblW + px(4) + ptW + px(4), cy + px(2), unitW, px(22), true);
        cy += px(24) + px(6);

        // Row 3: [x] 超框自动缩小   最小 [ 59 ] pt (hidden when unchecked or point text)
        place(g_batchAutoFitHintLabel, 0, 0, 1, 1, false);
        if (canAutoFit) {
            const int chkW = px(108);
            place(g_batchAutoFitCheck, cx, cy + px(1), chkW, px(22), true);
            if (autoFitOn) {
                const int minLblX = cx + chkW + px(4);
                const int minLblW = px(30);
                const int minEditW = px(46);
                const int minEditX = minLblX + minLblW + px(2);
                place(g_batchMinFontSizeLabel, minLblX, cy + px(2), minLblW, px(22), true);
                place(g_batchMinFontSizeEdit, minEditX, cy, minEditW, px(24), true);
                place(g_batchMinFontSizeUnitLabel, minEditX + minEditW + px(4), cy + px(2), unitW, px(22), true);
            } else {
                place(g_batchMinFontSizeLabel, 0, 0, 1, 1, false);
                place(g_batchMinFontSizeEdit, 0, 0, 1, 1, false);
                place(g_batchMinFontSizeUnitLabel, 0, 0, 1, 1, false);
            }
            cy += px(24) + px(6);
        } else {
            place(g_batchAutoFitCheck, 0, 0, 1, 1, false);
            place(g_batchMinFontSizeLabel, 0, 0, 1, 1, false);
            place(g_batchMinFontSizeEdit, 0, 0, 1, 1, false);
            place(g_batchMinFontSizeUnitLabel, 0, 0, 1, 1, false);
        }

        // Row 4: [x] 自动避免超出画布 (per-layer, default ON)
        place(g_batchAutoClampCheck, cx, cy, cw, px(22), true);
        cy += px(22) + px(8);

        // Row 5: [ 定位图层 ] [ 拉回画布 ] [ 恢复本行 ]
        const int b3 = std::max(40, (cw - gap * 2) / 3);
        place(g_batchLocateButton, cx, cy, b3, px(26), true);
        place(g_batchFitCanvasButton, cx + b3 + gap, cy, b3, px(26), true);
        place(g_batchPropResetRowButton, cx + (b3 + gap) * 2, cy, cw - (b3 + gap) * 2, px(26), true);
    } else if (kind == UnifiedLayerKind::Image && idx < g_doc->imageLayerCount()) {
        // Hide text-only and advanced image controls; keep one clean row: [选择图片] [恢复本行].
        for (HWND hnd : {g_batchNewContentEdit, g_batchFontSizeLabel, g_batchFontSizeEdit, g_batchFontSizeUnitLabel,
                         g_batchAutoFitCheck, g_batchMinFontSizeLabel, g_batchMinFontSizeEdit,
                         g_batchMinFontSizeUnitLabel, g_batchAutoFitHintLabel, g_batchAutoClampCheck,
                         g_batchImgFitCombo, g_batchImgScaleTrack, g_batchImgScaleEdit,
                         g_batchImgOffsetXEdit, g_batchImgOffsetYEdit, g_batchImgRotationEdit,
                         g_batchImgResetFrameButton, g_batchFitCanvasButton, g_batchLocateButton}) {
            place(hnd, 0, 0, 1, 1, false);
        }
        const int halfW = std::max(48, (cw - gap) / 2);
        place(g_batchChooseImageButton, cx, cy, halfW, px(28), true);
        place(g_batchPropResetRowButton, cx + halfW + gap, cy, cw - halfW - gap, px(28), true);
        cy += px(28) + px(6);
        const auto pitImg = g_batchPending.find(key);
        const auto& ii = g_doc->imageInfo(idx);
        const bool canFree = !ii.smartObject || g_doc->canRewriteSmartObjectBounds(idx);
        const bool isFree = (pitImg != g_batchPending.end() && pitImg->second.freeBoundsOverridden)
            ? (pitImg->second.freeBounds && canFree)
            : (ii.containerMode == ContainerMode::Removed && canFree);
        // Row 2: Boundary mode [整图显示 | 框内裁切]
        const int seg2W = std::max(48, (cw - gap) / 2);
        place(g_batchImgBoundaryFreeButton, cx, cy, seg2W, px(26), true);
        place(g_batchImgBoundaryFrameButton, cx + seg2W + gap, cy, cw - seg2W - gap, px(26), true);
        if (g_batchImgBoundaryFreeButton) EnableWindow(g_batchImgBoundaryFreeButton, canFree ? TRUE : FALSE);
        cy += px(26) + px(6);
        // Row 3: Fit mode segments synchronized with single-layer inspector
        if (isFree) {
            if (g_batchImgFitOpt0Button) SetWindowTextW(g_batchImgFitOpt0Button, L"贴合原大小");
            if (g_batchImgFitOpt1Button) SetWindowTextW(g_batchImgFitOpt1Button, L"铺满");
            if (g_batchImgFitOpt2Button) SetWindowTextW(g_batchImgFitOpt2Button, L"1:1");
        } else {
            if (g_batchImgFitOpt0Button) SetWindowTextW(g_batchImgFitOpt0Button, L"铺满框内");
            if (g_batchImgFitOpt1Button) SetWindowTextW(g_batchImgFitOpt1Button, L"完整放入");
            if (g_batchImgFitOpt2Button) SetWindowTextW(g_batchImgFitOpt2Button, L"拉伸");
        }
        const int seg3W = std::max(36, (cw - gap * 2) / 3);
        place(g_batchImgFitOpt0Button, cx, cy, seg3W, px(26), true);
        place(g_batchImgFitOpt1Button, cx + seg3W + gap, cy, seg3W, px(26), true);
        place(g_batchImgFitOpt2Button, cx + (seg3W + gap) * 2, cy, cw - (seg3W + gap) * 2, px(26), true);
    }
    g_batchSession.positioningEditor = false;
}

void PositionBatchInlineEditor() {
    PositionBatchExpandedControls();
}

void SelectBatchRow(int row, bool toggleExpand = false, bool focusList = false) {
    const auto key = BatchRowKey(row);
    if (!key) return;
    const bool changed = g_batchSession.activeKey != key;
    if (changed) EndBatchInlineEdit(true);
    g_batchSession.applyingListSelection = true;
    SendMessageW(g_batchList, LB_SETSEL, FALSE, -1);
    SendMessageW(g_batchList, LB_SETSEL, TRUE, row);
    SendMessageW(g_batchList, LB_SETCARETINDEX, row, FALSE);
    g_batchSession.activeKey = key;
    g_batchSession.selectedKeys = {*key};
    if (toggleExpand && g_batchSession.expandedKey == key) {
        g_batchSession.expandedKey.reset();
    } else {
        g_batchSession.expandedKey = key;
    }
    g_batchSession.applyingListSelection = false;
    if (g_hwnd) SyncBatchListItemHeights(g_hwnd);
    BatchListEnsureVisible(row);
    if (changed && g_doc) {
        UnifiedLayerKind kind{}; size_t index = 0;
        if (DecodeBatchKey(*key, kind, index)) {
            if (auto rect = BatchLayerDocRect(*g_doc, kind, index)) PanCanvasToShowDocRect(*rect, false);
        }
        if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
    }
    UpdateBatchPropertyControls();
    PositionBatchExpandedControls();
    if (focusList && g_batchList) SetFocus(g_batchList);
    InvalidateRect(g_batchList, nullptr, FALSE);
}

std::optional<std::wstring> WriteClipboardImageToTempPng(HWND owner) {
    if (!OpenClipboard(owner)) return std::nullopt;
    struct ClipGuard { ~ClipGuard() { CloseClipboard(); } } guard;

    std::error_code ec;
    const std::filesystem::path dir = std::filesystem::temp_directory_path(ec) / L"QiewerPsdPaste";
    if (ec) return std::nullopt;
    std::filesystem::create_directories(dir, ec);
    if (ec) return std::nullopt;
    static std::atomic<uint64_t> counter{0};
    const std::filesystem::path outPath = dir / (L"paste_" +
        std::to_wstring(GetCurrentProcessId()) + L"_" +
        std::to_wstring(GetTickCount64()) + L"_" +
        std::to_wstring(++counter) + L".png");

    // 1. Registered "PNG" clipboard format (preserves alpha & exact encoded bytes).
    const UINT pngFmt = RegisterClipboardFormatW(L"PNG");
    if (pngFmt != 0 && IsClipboardFormatAvailable(pngFmt)) {
        if (HANDLE hPng = GetClipboardData(pngFmt)) {
            const SIZE_T sz = GlobalSize(hPng);
            if (sz > 8 && sz <= 64u * 1024u * 1024u) {
                if (const auto* bytes = static_cast<const uint8_t*>(GlobalLock(hPng))) {
                    std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
                    bool ok = ofs.is_open();
                    if (ok) ofs.write(reinterpret_cast<const char*>(bytes), static_cast<std::streamsize>(sz));
                    ok = ok && ofs.good();
                    GlobalUnlock(hPng);
                    if (ok) return outPath.wstring();
                    std::error_code rmEc;
                    std::filesystem::remove(outPath, rmEc);
                }
            }
        }
    }

    // 2. CF_DIBV5 / CF_DIB -> RGBA -> EncodePngRgbaWic.
    UINT dibFmt = 0;
    if (IsClipboardFormatAvailable(CF_DIBV5)) dibFmt = CF_DIBV5;
    else if (IsClipboardFormatAvailable(CF_DIB)) dibFmt = CF_DIB;
    if (dibFmt == 0) return std::nullopt;
    HANDLE hDib = GetClipboardData(dibFmt);
    if (!hDib) return std::nullopt;
    const SIZE_T dibSize = GlobalSize(hDib);
    if (dibSize < sizeof(BITMAPINFOHEADER)) return std::nullopt;
    const auto* raw = static_cast<const uint8_t*>(GlobalLock(hDib));
    if (!raw) return std::nullopt;
    struct UnlockGuard { HANDLE h; ~UnlockGuard() { GlobalUnlock(h); } } unlock{hDib};

    const auto* bih = reinterpret_cast<const BITMAPINFOHEADER*>(raw);
    if (bih->biSize < sizeof(BITMAPINFOHEADER) || bih->biSize > dibSize) return std::nullopt;
    const int32_t w = bih->biWidth;
    const int32_t hSigned = bih->biHeight;
    const bool topDown = hSigned < 0;
    const int32_t h = topDown ? -hSigned : hSigned;
    const uint16_t bpp = bih->biBitCount;
    if (w <= 0 || h <= 0 || w > 16384 || h > 16384) return std::nullopt;
    if (bpp != 24 && bpp != 32) return std::nullopt;

    const DWORD compression = bih->biCompression;
    uint32_t rMask = 0x00FF0000u, gMask = 0x0000FF00u, bMask = 0x000000FFu, aMask = 0xFF000000u;
    size_t pixelOffset = bih->biSize;
    if (compression == BI_BITFIELDS) {
        if (bih->biSize == sizeof(BITMAPINFOHEADER)) {
            if (dibSize < bih->biSize + 12) return std::nullopt;
            const auto* masks = reinterpret_cast<const DWORD*>(raw + bih->biSize);
            rMask = masks[0]; gMask = masks[1]; bMask = masks[2]; aMask = 0;
            pixelOffset += 12;
        } else if (bih->biSize >= sizeof(BITMAPV4HEADER) && dibSize >= sizeof(BITMAPV4HEADER)) {
            const auto* v4 = reinterpret_cast<const BITMAPV4HEADER*>(raw);
            rMask = v4->bV4RedMask; gMask = v4->bV4GreenMask; bMask = v4->bV4BlueMask; aMask = v4->bV4AlphaMask;
        } else {
            return std::nullopt;
        }
    } else if (compression != BI_RGB) {
        return std::nullopt;
    }
    if (bih->biClrUsed > 0) {
        if (bih->biClrUsed > 256u) return std::nullopt;
        pixelOffset += static_cast<size_t>(bih->biClrUsed) * sizeof(RGBQUAD);
    }
    if (pixelOffset > dibSize) return std::nullopt;
    const size_t stride = ((static_cast<size_t>(w) * bpp + 31u) / 32u) * 4u;
    if (stride * static_cast<size_t>(h) > dibSize - pixelOffset) return std::nullopt;

    auto extractMasked = [](uint32_t val, uint32_t mask) -> uint8_t {
        if (mask == 0) return 255;
        uint32_t shift = 0;
        uint32_t tmp = mask;
        while ((tmp & 1u) == 0u) { tmp >>= 1u; ++shift; }
        const uint32_t m = mask >> shift;
        const uint32_t c = (val & mask) >> shift;
        return m == 0 ? 0 : static_cast<uint8_t>((c * 255u + m / 2u) / m);
    };

    psdtext::ImageRaster raster;
    raster.width = static_cast<uint32_t>(w);
    raster.height = static_cast<uint32_t>(h);
    raster.rgba.resize(static_cast<size_t>(w) * static_cast<size_t>(h) * 4u);
    bool anyNonZeroAlpha = false;
    for (int32_t y = 0; y < h; ++y) {
        const int32_t srcY = topDown ? y : (h - 1 - y);
        const uint8_t* srcRow = raw + pixelOffset + static_cast<size_t>(srcY) * stride;
        uint8_t* dstRow = raster.rgba.data() + static_cast<size_t>(y) * static_cast<size_t>(w) * 4u;
        for (int32_t x = 0; x < w; ++x) {
            if (bpp == 32) {
                uint32_t px = 0;
                std::memcpy(&px, srcRow + static_cast<size_t>(x) * 4u, 4);
                dstRow[x * 4 + 0] = extractMasked(px, rMask);
                dstRow[x * 4 + 1] = extractMasked(px, gMask);
                dstRow[x * 4 + 2] = extractMasked(px, bMask);
                const uint8_t a = (aMask != 0) ? extractMasked(px, aMask) : 255;
                if (a != 0) anyNonZeroAlpha = true;
                dstRow[x * 4 + 3] = a;
            } else {
                dstRow[x * 4 + 0] = srcRow[x * 3 + 2];
                dstRow[x * 4 + 1] = srcRow[x * 3 + 1];
                dstRow[x * 4 + 2] = srcRow[x * 3 + 0];
                dstRow[x * 4 + 3] = 255;
                anyNonZeroAlpha = true;
            }
        }
    }
    if (bpp == 32 && !anyNonZeroAlpha) {
        for (size_t i = 3; i < raster.rgba.size(); i += 4) raster.rgba[i] = 255;
    }

    try {
        const auto pngBytes = EncodePngRgbaWic(raster);
        std::ofstream ofs(outPath, std::ios::binary | std::ios::trunc);
        if (!ofs.is_open()) return std::nullopt;
        ofs.write(reinterpret_cast<const char*>(pngBytes.data()), static_cast<std::streamsize>(pngBytes.size()));
        if (!ofs.good()) {
            std::error_code rmEc;
            std::filesystem::remove(outPath, rmEc);
            return std::nullopt;
        }
        return outPath.wstring();
    } catch (...) {
        return std::nullopt;
    }
}

bool BatchImagePathSupported(const std::filesystem::path& path);
std::vector<std::wstring> BatchDropPaths(HDROP drop);

bool TryPasteClipboardIntoBatchRow(size_t key) {
    UnifiedLayerKind kind{}; size_t index = 0;
    if (!PsdCanMutate() || !g_doc || !DecodeBatchKey(key, kind, index)) return false;

    if (kind == UnifiedLayerKind::Image) {
        if (index >= g_doc->imageLayerCount() || !g_doc->imageSourceReplacementCapability(index)) return false;
        // 1. Try CF_HDROP (copied image file path from Explorer / Qiewer).
        std::optional<std::wstring> filePath;
        if (IsClipboardFormatAvailable(CF_HDROP) && OpenClipboard(g_hwnd)) {
            if (HANDLE hDrop = GetClipboardData(CF_HDROP)) {
                const auto paths = BatchDropPaths(reinterpret_cast<HDROP>(hDrop));
                std::error_code ec;
                if (paths.size() == 1u && BatchImagePathSupported(paths.front()) &&
                    std::filesystem::is_regular_file(paths.front(), ec)) {
                    filePath = paths.front();
                }
            }
            CloseClipboard();
        }
        // 2. Try clipboard bitmap / PNG pixels.
        if (!filePath) {
            filePath = WriteClipboardImageToTempPng(g_hwnd);
        }
        if (!filePath) return false;
        StageBatchImageFile(key, *filePath);
        g_batchSession.statusHint = L"已粘贴替换图片";
        UpdateBatchFooterAndHeaderUi();
        return true;
    }

    if (kind != UnifiedLayerKind::Text || index >= g_doc->layerCount() ||
        !TextVisualEditCapability(*g_doc, index)) return false;
    if (!OpenClipboard(g_hwnd)) return false;
    std::wstring pasted;
    bool gotText = false;
    if (HANDLE hData = GetClipboardData(CF_UNICODETEXT)) {
        if (const auto* raw = static_cast<const wchar_t*>(GlobalLock(hData))) {
            pasted = raw;
            GlobalUnlock(hData);
            gotText = true;
        }
    }
    CloseClipboard();
    if (!gotText) return false;
    StageBatchTextDraft(key, pasted);
    if (g_batchNewContentEdit && g_batchSession.expandedKey == key) {
        g_loadingUi = true;
        SetWindowTextW(g_batchNewContentEdit, PsdTextToEditControl(pasted).c_str());
        g_loadingUi = false;
    }
    g_batchSession.statusHint = L"已粘贴替换文字";
    UpdateBatchFooterAndHeaderUi();
    return true;
}

bool BeginBatchInlineEdit(int row) {
    const auto key = BatchRowKey(row);
    UnifiedLayerKind kind{}; size_t index = 0;
    if (!key || !PsdCanMutate() || !g_doc || !DecodeBatchKey(*key, kind, index) ||
        kind != UnifiedLayerKind::Text || index >= g_doc->layerCount() ||
        !TextVisualEditCapability(*g_doc, index)) return false;
    const bool entering = g_batchSession.inlineEditKey != key;
    if (entering) {
        EndBatchInlineEdit(true);
        SelectBatchRow(row, false, false);
        g_batchSession.inlineEditKey = key;
        const auto it = g_batchPending.find(*key);
        const std::wstring text = it != g_batchPending.end() && it->second.contentOverridden
            ? it->second.newContent : g_doc->info(index).editedText;
        const std::wstring editVal = PsdTextToEditControl(text);
        const bool loading = g_loadingUi;
        g_loadingUi = true;
        SetWindowTextW(g_batchNewContentEdit, editVal.c_str());
        g_loadingUi = loading;
    }
    PositionBatchExpandedControls();
    if (g_batchSession.inlineEditKey != key || !g_batchNewContentEdit) return false;
    EnableWindow(g_batchNewContentEdit, TRUE);
    SetFocus(g_batchNewContentEdit);
    if (entering) SendMessageW(g_batchNewContentEdit, EM_SETSEL, 0, -1);
    return true;
}

bool BeginBatchTextEditAtCanvasPoint(double x, double y) {
    const auto hit = HitTestWorkspaceLayerImpl(x, y, {}, nullptr);
    if (!hit || hit->kind != UnifiedLayerKind::Text || !g_doc || !PsdCanMutate() ||
        !TextVisualEditCapability(*g_doc, hit->sourceIndex)) return false;
    const size_t key = BatchKey(hit->kind, hit->sourceIndex);
    EndBatchInlineEdit(true);
    if (BatchRowForKey(key) < 0) {
        g_batchSession.typeFilter = 0;
        g_batchSession.reviewFilter = 0;
        const bool loading = g_loadingUi;
        g_loadingUi = true;
        SetWindowTextW(g_batchSearchEdit, L"");
        SendMessageW(g_batchReviewFilterCombo, CB_SETCURSEL, 0, 0);
        g_loadingUi = loading;
        PopulateBatchList(false);
    }
    const int row = BatchRowForKey(key);
    if (row < 0) return false;
    // Select & expand the row without auto-grabbing caret; ready for Ctrl+V or manual click.
    SelectBatchRow(row, false, true);
    return true;
}

void AdvanceBatchInlineEdit() {
    if (!g_batchSession.inlineEditKey || g_batchSession.imeComposing) return;
    CommitBatchInlineText();
    const int current = BatchRowForKey(*g_batchSession.inlineEditKey);
    const int total = static_cast<int>(SendMessageW(g_batchList, LB_GETCOUNT, 0, 0));
    for (int row = current + 1; row < total; ++row) {
        const auto key = BatchRowKey(row);
        UnifiedLayerKind kind{}; size_t index = 0;
        if (key && DecodeBatchKey(*key, kind, index) && kind == UnifiedLayerKind::Text &&
            g_doc && index < g_doc->layerCount() && TextVisualEditCapability(*g_doc, index)) {
            SelectBatchRow(row, false, true);
            return;
        }
    }
}

LRESULT CALLBACK BatchNewContentEditSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR) {
    if (msg == WM_IME_STARTCOMPOSITION) {
        g_batchSession.imeComposing = true;
    } else if (msg == WM_IME_ENDCOMPOSITION) {
        g_batchSession.imeComposing = false;
        if (!g_loadingUi && g_workspaceTool == PsdWorkspaceTool::Batch) CommitBatchInlineText();
    } else if (msg == WM_KEYDOWN && wParam == VK_RETURN &&
               (GetKeyState(VK_CONTROL) & 0x8000) != 0) {
        AdvanceBatchInlineEdit();
        return 0;
    } else if (msg == WM_CHAR && (wParam == 10 ||
               (wParam == 13 && (GetKeyState(VK_CONTROL) & 0x8000) != 0))) {
        return 0;
    } else if (msg == WM_SETFOCUS) {
        if (g_batchSession.expandedKey) {
            g_batchSession.inlineEditKey = g_batchSession.expandedKey;
        }
    } else if (msg == WM_GETDLGCODE) {
        return DefSubclassProc(hwnd, msg, wParam, lParam) | DLGC_WANTALLKEYS;
    } else if (msg == WM_KILLFOCUS && !g_batchSession.positioningEditor) {
        CommitBatchInlineText();
        PostMessageW(g_hwnd, WM_APP_PSD_BATCH_EDITOR_BLUR,
            static_cast<WPARAM>(g_documentGeneration), static_cast<LPARAM>(g_sessionGeneration));
    } else if (msg == WM_CHAR && wParam == 1) {
        SendMessageW(hwnd, EM_SETSEL, 0, -1);
        return 0;
    } else if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, BatchNewContentEditSubclassProc, subclassId);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void ToggleBatchRowChecked(size_t key) {
    if (BatchHasDraft()) {
        auto it = g_batchPending.find(key);
        if (it != g_batchPending.end()) {
            it->second.enabled = !it->second.enabled;
            BuildAndQueueBatchTrial(true);
        }
    } else {
        if (g_batchSession.checkedForExport.count(key)) g_batchSession.checkedForExport.erase(key);
        else g_batchSession.checkedForExport.insert(key);
    }
    if (g_batchList) InvalidateRect(g_batchList, nullptr, FALSE);
    UpdateBatchFooterAndHeaderUi();
}

LRESULT CALLBACK BatchListSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR) {
    switch (msg) {
        case WM_ERASEBKGND: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            if (dc && g_panelBrush) {
                RECT client{};
                GetClientRect(hwnd, &client);
                const int count = static_cast<int>(SendMessageW(hwnd, LB_GETCOUNT, 0, 0));
                int bottomOfItems = 0;
                if (count > 0) {
                    RECT lastItem{};
                    if (SendMessageW(hwnd, LB_GETITEMRECT, static_cast<WPARAM>(count - 1),
                            reinterpret_cast<LPARAM>(&lastItem)) != LB_ERR) {
                        bottomOfItems = lastItem.bottom;
                    }
                }
                if (bottomOfItems < client.bottom) {
                    RECT emptyRc{client.left, std::max<LONG>(client.top, bottomOfItems),
                        client.right, client.bottom};
                    FillRect(dc, &emptyRc, g_panelBrush);
                }
            }
            return 1;
        }
        case WM_LBUTTONDOWN: {
            const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const int row = BatchListHitTestRow(pt);
            if (row >= 0) {
                RECT rect{};
                BatchListRowRect(row, rect);
                const RECT header = BatchRowHeaderRect(rect);
                if (!PtInRect(&header, pt)) {
                    // Drawer area (covered by child controls when expanded); keep default behavior.
                    return 0;
                }
                const auto key = BatchRowKey(row);
                if (!key) return 0;
                UnifiedLayerKind kind{}; size_t index = 0;
                if (DecodeBatchKey(*key, kind, index)) {
                    const RECT choose = BatchRowChooseRect(rect);
                    if (kind == UnifiedLayerKind::Image && PtInRect(&choose, pt) &&
                        g_doc && index < g_doc->imageLayerCount() &&
                        g_doc->imageSourceReplacementCapability(index).supported) {
                        SelectBatchRow(row, false, true);
                        ChooseBatchImage();
                        return 0;
                    }
                    const bool mod = ((GetKeyState(VK_CONTROL) & 0x8000) != 0) ||
                        ((GetKeyState(VK_SHIFT) & 0x8000) != 0);
                    if (mod) {
                        // Let LISTBOX handle multi-selection natively, then collapse drawers.
                        break;
                    }
                    // Single click: expand/collapse inline drawer right under this row; keep focus on list (NO auto caret!).
                    SelectBatchRow(row, true, true);
                    return 0;
                }
            }
            // Clicking blank area below items must NOT fall through to default LISTBOX handling,
            // which otherwise selects the bottom-most row.
            EndBatchInlineEdit(true);
            g_batchSession.applyingListSelection = true;
            SendMessageW(hwnd, LB_SETSEL, FALSE, -1);
            g_batchSession.activeKey.reset();
            g_batchSession.selectedKeys.clear();
            g_batchSession.expandedKey.reset();
            g_batchSession.applyingListSelection = false;
            if (g_hwnd) SyncBatchListItemHeights(g_hwnd);
            UpdateBatchPropertyControls();
            PositionBatchExpandedControls();
            if (g_hwnd) Layout(g_hwnd);
            InvalidateRect(hwnd, nullptr, FALSE);
            if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
            SetFocus(hwnd);
            return 0;
        }
        case WM_LBUTTONDBLCLK: {
            const POINT pt{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const int row = BatchListHitTestRow(pt);
            if (row >= 0 && g_doc) {
                if (const auto key = BatchRowKey(row)) {
                    UnifiedLayerKind k{}; size_t idx = 0;
                    if (DecodeBatchKey(*key, k, idx)) {
                        if (auto docRc = BatchLayerDocRect(*g_doc, k, idx)) {
                            PanCanvasToShowDocRect(*docRc, true);
                        }
                    }
                    return 0;
                }
            }
            return 0;
        }
        case WM_KEYDOWN: {
            const bool ctrl = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
            if (ctrl && wParam == 'V') {
                if (g_batchSession.activeKey && TryPasteClipboardIntoBatchRow(*g_batchSession.activeKey)) {
                    return 0;
                }
                return 0;
            }
            if (wParam == VK_F2) {
                const int caret = static_cast<int>(SendMessageW(hwnd, LB_GETCARETINDEX, 0, 0));
                BeginBatchInlineEdit(caret);
                return 0;
            }
            if (ctrl && wParam == 'A') {
                g_batchSession.applyingListSelection = true;
                SendMessageW(hwnd, LB_SETSEL, TRUE, -1);
                g_batchSession.selectedKeys.clear();
                for (size_t k : g_batchSession.visibleKeys) g_batchSession.selectedKeys.insert(k);
                g_batchSession.expandedKey.reset();
                g_batchSession.applyingListSelection = false;
                if (g_hwnd) SyncBatchListItemHeights(g_hwnd);
                UpdateBatchPropertyControls();
                if (g_hwnd) Layout(g_hwnd);
                return 0;
            }
            if (wParam == VK_SPACE) {
                return 0;
            }
            if (wParam == VK_RETURN && g_batchSession.activeKey && g_doc) {
                UnifiedLayerKind k{}; size_t idx = 0;
                if (DecodeBatchKey(*g_batchSession.activeKey, k, idx)) {
                    if (auto docRc = BatchLayerDocRect(*g_doc, k, idx)) PanCanvasToShowDocRect(*docRc, true);
                }
                return 0;
            }
            if ((wParam == VK_UP || wParam == VK_DOWN) && !ctrl &&
                (GetKeyState(VK_SHIFT) & 0x8000) == 0) {
                const int count = static_cast<int>(SendMessageW(hwnd, LB_GETCOUNT, 0, 0));
                if (count > 0) {
                    int caret = static_cast<int>(SendMessageW(hwnd, LB_GETCARETINDEX, 0, 0));
                    caret = wParam == VK_UP ? std::max(0, caret - 1) : std::min(count - 1, caret + 1);
                    SelectBatchRow(caret, false, true);
                }
                return 0;
            }
            break;
        }
        case WM_MOUSEWHEEL:
        case WM_VSCROLL:
        case WM_HSCROLL:
        case WM_SIZE: {
            ClearBatchDropHover();
            const LRESULT result = DefSubclassProc(hwnd, msg, wParam, lParam);
            PositionBatchExpandedControls();
            return result;
        }
        case WM_NCDESTROY:
            RemoveWindowSubclass(hwnd, BatchListSubclassProc, subclassId);
            break;
        default:
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void ClearBatchDropHover() {
    if (!g_batchSession.dropHoverKey) return;
    g_batchSession.dropHoverKey.reset();
    if (g_batchList) InvalidateRect(g_batchList, nullptr, FALSE);
}

bool BatchImagePathSupported(const std::filesystem::path& path) {
    const auto ext = Lower(path.extension().wstring());
    const auto& supported = BatchSupportedImageExts();
    return std::find(supported.begin(), supported.end(), ext) != supported.end();
}

std::optional<size_t> BatchImageDropKey(POINT workspacePoint) {
    if (!g_doc || !PsdCanMutate() || g_workspaceTool != PsdWorkspaceTool::Batch ||
        !g_batchList || !(GetWindowLongPtrW(g_batchList, GWL_STYLE) & WS_VISIBLE)) return std::nullopt;
    MapWindowPoints(g_hwnd, g_batchList, &workspacePoint, 1);
    RECT client{};
    GetClientRect(g_batchList, &client);
    if (!PtInRect(&client, workspacePoint)) return std::nullopt;
    const auto key = BatchRowKey(BatchListHitTestRow(workspacePoint));
    UnifiedLayerKind kind{}; size_t index = 0;
    if (!key || !DecodeBatchKey(*key, kind, index) || kind != UnifiedLayerKind::Image ||
        index >= g_doc->imageLayerCount() || !g_doc->imageSourceReplacementCapability(index))
        return std::nullopt;
    return key;
}

std::vector<std::wstring> BatchDropPaths(HDROP drop) {
    std::vector<std::wstring> paths;
    // Two entries suffice to reject a multi-file input without an unbounded copy.
    const UINT count = std::min(2u, DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0));
    for (UINT i = 0; i < count; ++i) {
        const UINT length = DragQueryFileW(drop, i, nullptr, 0);
        if (!length || length >= 32768u) return {};
        std::wstring path(length + 1u, L'\0');
        if (DragQueryFileW(drop, i, path.data(), length + 1u) != length) return {};
        path.resize(length);
        paths.push_back(std::move(path));
    }
    return paths;
}

bool BatchDropIsPackage(const std::vector<std::wstring>& paths) {
    if (paths.size() != 1u) return false;
    std::error_code error;
    return Lower(std::filesystem::path(paths.front()).extension().wstring()) == L".xlsx" ||
        std::filesystem::is_directory(paths.front(), error);
}

bool HandleBatchFileDrop(const std::vector<std::wstring>& paths, POINT point) {
    ClearBatchDropHover();
    if (!PsdCanMutate() || g_workspaceTool != PsdWorkspaceTool::Batch) return false;
    if (paths.size() != 1u) {
        g_batchSession.statusHint = L"请逐列拖入单张图片，或使用替换包。";
    } else if (BatchDropIsPackage(paths)) {
        StartBatchPackageImport(g_hwnd, paths.front());
        return true;
    } else {
        const auto key = BatchImageDropKey(point); // Recheck the live row on release.
        std::error_code error;
        if (key && BatchImagePathSupported(paths.front()) &&
            std::filesystem::is_regular_file(paths.front(), error)) {
            StageBatchImageFile(*key, paths.front());
            return true;
        }
        g_batchSession.statusHint = L"请将支持的单张图片拖到可替换的图片行。";
    }
    UpdateBatchFooterAndHeaderUi();
    return false;
}

class BatchRowDropTarget final : public IDropTarget {
    ULONG references_ = 1;
    HWND workspace_;
    std::vector<std::wstring> paths_;

    static std::vector<std::wstring> ReadPaths(IDataObject* object) {
        FORMATETC format{CF_HDROP, nullptr, DVASPECT_CONTENT, -1, TYMED_HGLOBAL};
        STGMEDIUM medium{};
        if (!object || FAILED(object->GetData(&format, &medium))) return {};
        struct Release { STGMEDIUM* value; ~Release() { ReleaseStgMedium(value); } } release{&medium};
        if (medium.tymed != TYMED_HGLOBAL || !medium.hGlobal) return {};
        return BatchDropPaths(reinterpret_cast<HDROP>(medium.hGlobal));
    }
    HRESULT Hover(POINTL point, DWORD* effect) {
        if (!effect) return E_POINTER;
        const DWORD allowed = *effect;
        *effect = DROPEFFECT_NONE;
        POINT local{point.x, point.y};
        ScreenToClient(workspace_, &local);
        const auto key = paths_.size() == 1u && BatchImagePathSupported(paths_.front())
            ? BatchImageDropKey(local) : std::nullopt;
        if (g_batchSession.dropHoverKey != key) {
            g_batchSession.dropHoverKey = key;
            if (g_batchList) InvalidateRect(g_batchList, nullptr, FALSE);
        }
        if ((allowed & DROPEFFECT_COPY) && (key ||
            (PsdCanMutate() && g_workspaceTool == PsdWorkspaceTool::Batch && BatchDropIsPackage(paths_))))
            *effect = DROPEFFECT_COPY;
        return S_OK;
    }
public:
    explicit BatchRowDropTarget(HWND workspace) : workspace_(workspace) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** object) override {
        if (!object) return E_POINTER;
        *object = nullptr;
        if (iid != IID_IUnknown && iid != IID_IDropTarget) return E_NOINTERFACE;
        *object = static_cast<IDropTarget*>(this); AddRef(); return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const ULONG remaining = --references_;
        if (!remaining) delete this;
        return remaining;
    }
    HRESULT STDMETHODCALLTYPE DragEnter(IDataObject* object, DWORD, POINTL point, DWORD* effect) override {
        try {
            paths_ = ReadPaths(object);
            if (paths_.size() > 1u) {
                g_batchSession.statusHint = L"请逐列拖入单张图片，或使用替换包。";
                UpdateBatchFooterAndHeaderUi();
            }
            return Hover(point, effect);
        }
        catch (...) { ClearBatchDropHover(); if (effect) *effect = DROPEFFECT_NONE; return E_FAIL; }
    }
    HRESULT STDMETHODCALLTYPE DragOver(DWORD, POINTL point, DWORD* effect) override {
        try { return Hover(point, effect); }
        catch (...) { ClearBatchDropHover(); if (effect) *effect = DROPEFFECT_NONE; return E_FAIL; }
    }
    HRESULT STDMETHODCALLTYPE DragLeave() override {
        paths_.clear(); ClearBatchDropHover(); return S_OK;
    }
    HRESULT STDMETHODCALLTYPE Drop(IDataObject* object, DWORD, POINTL point, DWORD* effect) override {
        if (!effect) return E_POINTER;
        const DWORD allowed = *effect;
        *effect = DROPEFFECT_NONE;
        try {
            POINT local{point.x, point.y}; ScreenToClient(workspace_, &local);
            if ((allowed & DROPEFFECT_COPY) && HandleBatchFileDrop(ReadPaths(object), local))
                *effect = DROPEFFECT_COPY;
        } catch (...) { ClearBatchDropHover(); }
        paths_.clear();
        ClearBatchDropHover();
        return S_OK;
    }
};

void UpdateBatchRowHeight(HWND hwnd) {
    SyncBatchListItemHeights(hwnd);
}

void UpdateBatchFooterAndHeaderUi() {
    if (g_workspaceTool != PsdWorkspaceTool::Batch) return;
    const bool hasDraft = BatchHasDraft();
    // Both transitions are real layout changes, without waiting for WM_SIZE.
    // Their space is reserved even while the buttons are hidden.
    if (g_hwnd && (g_batchSession.layout.showCompare != hasDraft ||
        g_batchSession.layout.showFooterActions != hasDraft)) Layout(g_hwnd);
    const size_t enabledCnt = BatchEnabledCount();
    size_t errCnt = 0, warnCnt = 0;
    BatchIssueCounts(errCnt, warnCnt);
    const bool canMutate = PsdCanMutate();
    if (g_batchConfirmButton) {
        const std::wstring label = enabledCnt > 0
            ? (L"应用 " + std::to_wstring(enabledCnt) + L" 项")
            : L"应用";
        if (GetWindowTextString(g_batchConfirmButton) != label) {
            SetWindowTextW(g_batchConfirmButton, label.c_str());
        }
        const bool ready = hasDraft && canMutate && !g_batchSession.trialBusy &&
            !g_batchSession.importBusy && errCnt == 0 && enabledCnt > 0 &&
            g_batchSession.trialPreviewReady &&
            g_batchSession.trialReadySequence == g_batchSession.draftSequence;
        EnableWindow(g_batchConfirmButton, ready ? TRUE : FALSE);
        InvalidateOwnerDrawButton(g_batchConfirmButton);
    }
    if (g_batchCancelButton) {
        EnableWindow(g_batchCancelButton, hasDraft ? TRUE : FALSE);
        InvalidateOwnerDrawButton(g_batchCancelButton);
    }
    if (g_batchCompareBeforeButton) InvalidateOwnerDrawButton(g_batchCompareBeforeButton);
    if (g_batchCompareAfterButton) InvalidateOwnerDrawButton(g_batchCompareAfterButton);
    if (g_batchTypeTextButton) InvalidateOwnerDrawButton(g_batchTypeTextButton);
    if (g_batchTypeImageButton) InvalidateOwnerDrawButton(g_batchTypeImageButton);
    if (g_batchTypeAllButton) InvalidateOwnerDrawButton(g_batchTypeAllButton);
    if (g_batchNextIssueButton) {
        EnableWindow(g_batchNextIssueButton, (errCnt + warnCnt > 0) ? TRUE : FALSE);
    }
    if (g_batchShowIssuesButton) {
        size_t totalIssues = errCnt + warnCnt;
        size_t visibleIssues = 0;
        for (size_t k : g_batchSession.visibleKeys) {
            const auto pit = g_batchPending.find(k);
            if (pit != g_batchPending.end() && !pit->second.enabled) continue;
            bool e = false, w = false;
            BatchKeySeverity(k, e, w);
            if (e || w) ++visibleIssues;
        }
        const size_t hidden = totalIssues > visibleIssues ? (totalIssues - visibleIssues) : 0;
        if (hidden > 0) {
            SetWindowTextW(g_batchShowIssuesButton, (L"查看 " + std::to_wstring(hidden) + L" 个问题").c_str());
        }
    }
    if (g_imagePreview && PsdPanelRectVisible(g_batchSession.layout.panel)) {
        InvalidateRect(g_imagePreview, &g_batchSession.layout.panel, FALSE);
    }
}

void UpdateBatchPropertyControls() {
    if (g_workspaceTool != PsdWorkspaceTool::Batch || !g_doc) return;
    g_loadingUi = true;
    const size_t selCount = g_batchSession.selectedKeys.size();
    const bool multiSelect = selCount > 1;
    std::optional<size_t> activeKey = g_batchSession.activeKey;
    bool allText = selCount > 0;
    bool allImage = selCount > 0;
    for (size_t k : g_batchSession.selectedKeys) {
        UnifiedLayerKind kind{}; size_t idx = 0;
        if (!DecodeBatchKey(k, kind, idx)) { allText = allImage = false; continue; }
        if (kind != UnifiedLayerKind::Text) allText = false;
        if (kind != UnifiedLayerKind::Image) allImage = false;
    }
    if (!multiSelect && activeKey) {
        UnifiedLayerKind kind{}; size_t idx = 0;
        if (DecodeBatchKey(*activeKey, kind, idx)) {
            const auto pit = g_batchPending.find(*activeKey);
            if (kind == UnifiedLayerKind::Text && idx < g_doc->layerCount()) {
                const auto& li = g_doc->info(idx);
                const std::wstring textVal = (pit != g_batchPending.end() && pit->second.contentOverridden)
                    ? pit->second.newContent : li.editedText;
                if (g_batchNewContentEdit && !g_batchSession.inlineEditKey) {
                    SetWindowTextW(g_batchNewContentEdit, PsdTextToEditControl(textVal).c_str());
                }
                const double curPt = (pit != g_batchPending.end() && pit->second.fontSizeOverridden)
                    ? pit->second.fontSize : li.editedFontSize;
                if (g_batchFontSizeEdit && GetFocus() != g_batchFontSizeEdit) {
                    SetWindowTextW(g_batchFontSizeEdit, qiewer::psdbatch::FormatBatchFontSize(curPt).c_str());
                }
                const bool textEditable = TextVisualEditCapability(*g_doc, idx).supported;
                const bool canAutoFit = li.paragraphText && li.hasTextBox && textEditable;
                const bool autoFitOn = canAutoFit && (pit == g_batchPending.end() ? true : pit->second.autoFitEnabled);
                if (g_batchAutoFitCheck) {
                    EnableWindow(g_batchAutoFitCheck, canAutoFit ? TRUE : FALSE);
                    SendMessageW(g_batchAutoFitCheck, BM_SETCHECK,
                        autoFitOn ? BST_CHECKED : BST_UNCHECKED, 0);
                }
                if (g_batchAutoClampCheck) {
                    const auto ait = g_batchSession.autoClampByKey.find(*activeKey);
                    const bool clampOn = (ait == g_batchSession.autoClampByKey.end()) ? true : ait->second;
                    EnableWindow(g_batchAutoClampCheck, textEditable ? TRUE : FALSE);
                    SendMessageW(g_batchAutoClampCheck, BM_SETCHECK,
                        clampOn ? BST_CHECKED : BST_UNCHECKED, 0);
                }
                if (g_batchMinFontSizeEdit && GetFocus() != g_batchMinFontSizeEdit) {
                    const double minPt = (pit != g_batchPending.end() && pit->second.autoFitMinFontSize >= 6.0)
                        ? pit->second.autoFitMinFontSize : std::max(6.0, std::floor(curPt * 0.85));
                    SetWindowTextW(g_batchMinFontSizeEdit, qiewer::psdbatch::FormatBatchFontSize(minPt).c_str());
                }
                if (g_batchMinFontSizeEdit) EnableWindow(g_batchMinFontSizeEdit, (canAutoFit && autoFitOn) ? TRUE : FALSE);
                if (g_batchMinFontSizeLabel) EnableWindow(g_batchMinFontSizeLabel, (canAutoFit && autoFitOn) ? TRUE : FALSE);
                if (g_batchMinFontSizeUnitLabel) EnableWindow(g_batchMinFontSizeUnitLabel, (canAutoFit && autoFitOn) ? TRUE : FALSE);
                if (g_batchFontSizeLabel) EnableWindow(g_batchFontSizeLabel, textEditable ? TRUE : FALSE);
                if (g_batchFontSizeUnitLabel) EnableWindow(g_batchFontSizeUnitLabel, textEditable ? TRUE : FALSE);
                if (g_batchFontSizeEdit) EnableWindow(g_batchFontSizeEdit, textEditable ? TRUE : FALSE);
                if (g_batchNewContentEdit) EnableWindow(g_batchNewContentEdit, textEditable ? TRUE : FALSE);
                if (g_batchChooseImageButton) EnableWindow(g_batchChooseImageButton, FALSE);
            } else if (kind == UnifiedLayerKind::Image && idx < g_doc->imageLayerCount()) {
                const auto& ii = g_doc->imageInfo(idx);
                if (g_batchChooseImageButton) EnableWindow(g_batchChooseImageButton, g_doc->imageSourceReplacementCapability(idx).supported ? TRUE : FALSE);
                const ImageFitMode mode = (pit != g_batchPending.end() && pit->second.fitModeOverridden) ? pit->second.fitMode : ii.fitMode;
                if (g_batchImgFitCombo) {
                    int csel = 0; // 0=沿用, 1=填满, 2=完整显示
                    if (pit != g_batchPending.end() && pit->second.fitModeOverridden) {
                        csel = (mode == ImageFitMode::Cover) ? 1 : (mode == ImageFitMode::Contain ? 2 : 0);
                    }
                    SendMessageW(g_batchImgFitCombo, CB_SETCURSEL, csel, 0);
                }
                const double scalePct = ((pit != g_batchPending.end() && pit->second.transformOverridden) ? pit->second.userScale : ii.userScale) * 100.0;
                const double offX = (pit != g_batchPending.end() && pit->second.transformOverridden) ? pit->second.offsetX : ii.offsetX;
                const double offY = (pit != g_batchPending.end() && pit->second.transformOverridden) ? pit->second.offsetY : ii.offsetY;
                const double rot = (pit != g_batchPending.end() && pit->second.transformOverridden) ? pit->second.imageRotation : ii.imageRotation;
                if (g_batchImgBoundaryFreeButton) InvalidateRect(g_batchImgBoundaryFreeButton, nullptr, FALSE);
                if (g_batchImgBoundaryFrameButton) InvalidateRect(g_batchImgBoundaryFrameButton, nullptr, FALSE);
                if (g_batchImgFitOpt0Button) InvalidateRect(g_batchImgFitOpt0Button, nullptr, FALSE);
                if (g_batchImgFitOpt1Button) InvalidateRect(g_batchImgFitOpt1Button, nullptr, FALSE);
                if (g_batchImgFitOpt2Button) InvalidateRect(g_batchImgFitOpt2Button, nullptr, FALSE);
                if (g_batchImgScaleTrack) SendMessageW(g_batchImgScaleTrack, TBM_SETPOS, TRUE, static_cast<LPARAM>(std::clamp(static_cast<int>(std::lround(scalePct)), 25, 400)));
                if (g_batchImgScaleEdit && GetFocus() != g_batchImgScaleEdit) SetWindowTextW(g_batchImgScaleEdit, (std::to_wstring(static_cast<int>(std::lround(scalePct))) + L"%").c_str());
                if (g_batchImgOffsetXEdit && GetFocus() != g_batchImgOffsetXEdit) SetDoubleControl(g_batchImgOffsetXEdit, offX);
                if (g_batchImgOffsetYEdit && GetFocus() != g_batchImgOffsetYEdit) SetDoubleControl(g_batchImgOffsetYEdit, offY);
                if (g_batchImgRotationEdit && GetFocus() != g_batchImgRotationEdit) SetDoubleControl(g_batchImgRotationEdit, rot);
            }
            if (g_batchFitCanvasButton) {
                const ITextDocument& evalDoc = g_batchSession.trialDoc ? *g_batchSession.trialDoc : *g_doc;
                const auto geom = ComputeLayerCanvasGeometry(evalDoc, kind, idx);
                EnableWindow(g_batchFitCanvasButton, (!geom.isFullBleedBackground && geom.outsideCanvas()) ? TRUE : FALSE);
            }
            if (g_batchPropResetRowButton) EnableWindow(g_batchPropResetRowButton, pit != g_batchPending.end() ? TRUE : FALSE);
        }
    } else if (multiSelect) {
        if (g_batchFontSizeEdit) EnableWindow(g_batchFontSizeEdit, allText ? TRUE : FALSE);
        if (g_batchAutoFitCheck) EnableWindow(g_batchAutoFitCheck, allText ? TRUE : FALSE);
        if (g_batchMinFontSizeEdit) EnableWindow(g_batchMinFontSizeEdit, allText ? TRUE : FALSE);
        if (g_batchImgFitCombo) EnableWindow(g_batchImgFitCombo, allImage ? TRUE : FALSE);
        if (g_batchImgResetFrameButton) EnableWindow(g_batchImgResetFrameButton, allImage ? TRUE : FALSE);
        if (g_batchPropResetRowButton) EnableWindow(g_batchPropResetRowButton, FALSE);
    }
    if (g_batchSortButton) {
        SetWindowTextW(g_batchSortButton, g_batchSession.sortByVisualOrder ? L"视觉序" : L"图层序");
        InvalidateOwnerDrawButton(g_batchSortButton);
    }
    g_loadingUi = false;
}

void StartBatchModeToast() {
    g_batchModeToastStartedAt = GetTickCount64();
    g_batchModeToastActive = true;
    g_batchModeToastFading = false;
    if (g_imagePreview && IsWindow(g_imagePreview)) {
        SetTimer(g_imagePreview, IDT_BATCH_MODE_TOAST, BATCH_MODE_TOAST_HOLD_MS, nullptr);
        InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
    }
}

void StopBatchModeToast() {
    const bool wasActive = g_batchModeToastActive;
    g_batchModeToastActive = false;
    g_batchModeToastFading = false;
    if (g_imagePreview && IsWindow(g_imagePreview)) {
        KillTimer(g_imagePreview, IDT_BATCH_MODE_TOAST);
        if (wasActive) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
    }
}

void SetWorkspaceTool(PsdWorkspaceTool tool) {
    if (tool == g_workspaceTool) return;
    if (g_textEditPending && tool != PsdWorkspaceTool::SelectMove) {
        SetFocus(g_textEdit);
        return;
    }
    if (g_workspaceTool == PsdWorkspaceTool::Batch && tool != PsdWorkspaceTool::Batch) {
        EndBatchInlineEdit(true);
        ClearBatchDropHover();
        if (!ConfirmLeaveBatchWithDraft(g_hwnd, L"退出批量模式")) return;
        StopBatchModeToast();
    }
    FinishPsdImageInteraction();
    g_imageContentAdjustMode = false;
    if (g_containerAdjustButton) SetWindowTextW(g_containerAdjustButton, L"调整容器内图片");
    g_propertyScroll = 0;
    g_workspaceTool = tool;
    if (tool == PsdWorkspaceTool::Batch) {
        if (g_batchSession.typeFilter != 1) g_batchSession.typeFilter = 0;
        PopulateBatchList(false);
        StartBatchModeToast();
    }
    const BOOL batchReady = (tool == PsdWorkspaceTool::Batch && PsdCanMutate()) ? TRUE : FALSE;
    for (HWND control : {g_batchSearchEdit, g_batchFilterCombo, g_batchNewContentEdit,
                         g_batchStageButton, g_batchCancelButton, g_batchConfirmButton,
                         g_batchList, g_batchPackageButton, g_batchCompareBeforeButton,
                         g_batchCompareAfterButton, g_batchTypeTextButton, g_batchTypeImageButton,
                         g_batchTypeAllButton, g_batchReviewFilterCombo, g_batchShowIssuesButton,
                         g_batchNextIssueButton, g_batchPropToggleButton, g_batchLocateButton}) {
        if (control) EnableWindow(control, batchReady);
    }
    if (g_batchChooseImageButton) {
        const auto selectedBatch = SelectedBatchRef();
        EnableWindow(g_batchChooseImageButton,
            batchReady && selectedBatch && selectedBatch->first == UnifiedLayerKind::Image);
    }
    Layout(g_hwnd);
    if (tool == PsdWorkspaceTool::Batch) {
        UpdateBatchPropertyControls();
        UpdateBatchFooterAndHeaderUi();
    }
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
    if (g_workspaceTool != PsdWorkspaceTool::SelectMove) SetWorkspaceTool(PsdWorkspaceTool::SelectMove);
    const auto current = CurrentUnifiedSelectionRef();
    if (!current || !SameUnifiedLayer(*current, ref)) SelectUnifiedLayerByRef(ref);
    if (action == PsdLayerRowAction::EditContent) {
        if (g_selectedLayer == static_cast<int>(ref.sourceIndex) && g_textEdit && IsWindowEnabled(g_textEdit)) {
            if (!IsWindowVisible(g_textEdit) && g_hwnd) Layout(g_hwnd);
            SetFocus(g_textEdit);
            SendMessageW(g_textEdit, EM_SETSEL, 0, -1);
        }
        return;
    }
    if (action == PsdLayerRowAction::ReplaceContent || action == PsdLayerRowAction::ReplaceSource ||
        action == PsdLayerRowAction::Import) {
        if (g_selectedImageLayer == static_cast<int>(ref.sourceIndex)) ChooseReplacementImage();
        return;
    }
    if (action == PsdLayerRowAction::AdjustContent) {
        if (g_selectedImageLayer == static_cast<int>(ref.sourceIndex)) SetImageContentAdjustMode(true);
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
}

void InvalidateLayerListRow(HWND list, int row) noexcept {
    if (!list || row < 0) return;
    RECT item{};
    if (SendMessageW(list, LB_GETITEMRECT, static_cast<WPARAM>(row), reinterpret_cast<LPARAM>(&item)) != LB_ERR) {
        InvalidateRect(list, &item, FALSE);
    }
}

void ApplyLayerSearchEditMargins(HWND edit) noexcept {
    if (!edit || !IsWindow(edit)) return;
    const int leftMargin = std::max(16, PsdUiPx(edit, 22));
    const int rightMargin = std::max(3, PsdUiPx(edit, 4));
    SendMessageW(edit, EM_SETMARGINS, EC_LEFTMARGIN | EC_RIGHTMARGIN,
        MAKELPARAM(leftMargin, rightMargin));
}

LRESULT CALLBACK LayerSearchEditSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR) {
    if (msg == WM_PAINT) {
        const LRESULT res = DefSubclassProc(hwnd, msg, wParam, lParam);
        HDC dc = GetDC(hwnd);
        if (dc) {
            RECT client{};
            GetClientRect(hwnd, &client);
            const int ch = static_cast<int>(client.bottom - client.top);
            const int iconSize = std::clamp(PsdUiPx(hwnd, 14), 10, std::max(10, ch));
            const int iconX = std::max(1, PsdUiPx(hwnd, 2));
            const int iconY = (ch - iconSize) / 2;
            const RECT iconRc{iconX, iconY, iconX + iconSize, iconY + iconSize};
            qiewer::lucide::Draw(dc, iconRc, qiewer::lucide::Icon::Search,
                qiewer::editorshell::kTextSecondary, qiewer::lucide::kDefaultStrokeWidth);
            ReleaseDC(hwnd, dc);
        }
        return res;
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, LayerSearchEditSubclassProc, subclassId);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

void DrawLayerRowMaskBadge(HDC dc, const RECT& badgeRc, float scale, COLORREF outerBg) noexcept {
    const int w = static_cast<int>(badgeRc.right - badgeRc.left);
    const int h = static_cast<int>(badgeRc.bottom - badgeRc.top);
    if (w <= 2 || h <= 2) return;
    qiewer::editorshell::PaintSmoothRoundRect(
        dc, badgeRc, 2.0f * scale, outerBg,
        true, qiewer::editorshell::kSurfaceCard,
        true, qiewer::editorshell::kTextPrimary, std::max(1.0f, scale));
    const int inset = std::max(2, static_cast<int>(std::lround(2.5f * scale)));
    const int cx = static_cast<int>(badgeRc.left) + w / 2;
    const int cy = static_cast<int>(badgeRc.top) + h / 2;
    const int rx = std::max(1, w / 2 - inset);
    const int ry = std::max(1, h / 2 - inset);
    HBRUSH dotBrush = CreateSolidBrush(qiewer::editorshell::kNeutralIcon);
    HPEN nullPen = CreatePen(PS_NULL, 0, 0);
    if (dotBrush && nullPen) {
        const HGDIOBJ oldBrush = SelectObject(dc, dotBrush);
        const HGDIOBJ oldPen = SelectObject(dc, nullPen);
        Ellipse(dc, cx - rx, cy - ry, cx + rx + 1, cy + ry + 1);
        SelectObject(dc, oldPen);
        SelectObject(dc, oldBrush);
    }
    if (nullPen) DeleteObject(nullPen);
    if (dotBrush) DeleteObject(dotBrush);
}

void DrawLayerRowSCurve(HDC dc, const RECT& thumbRc, float scale) noexcept {
    const int pad = std::max(4, static_cast<int>(std::lround(5.0f * scale)));
    const int left = static_cast<int>(thumbRc.left) + pad;
    const int right = static_cast<int>(thumbRc.right) - pad;
    const int top = static_cast<int>(thumbRc.top) + pad;
    const int bottom = static_cast<int>(thumbRc.bottom) - pad;
    if (right <= left || bottom <= top) return;
    HPEN refPen = CreatePen(PS_SOLID, 1, qiewer::editorshell::kDividerColor);
    if (refPen) {
        const HGDIOBJ oldPen = SelectObject(dc, refPen);
        MoveToEx(dc, left, bottom, nullptr);
        LineTo(dc, right, top);
        SelectObject(dc, oldPen);
        DeleteObject(refPen);
    }
    const int w = right - left;
    const int h = bottom - top;
    const POINT pts[4] = {
        {left, bottom},
        {left + w / 2, bottom - h / 6},
        {left + w / 2, top + h / 6},
        {right, top},
    };
    LOGBRUSH lb{BS_SOLID, qiewer::editorshell::kNeutralIcon, 0};
    HPEN curvePen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND,
        static_cast<DWORD>(std::max(1, static_cast<int>(std::lround(1.6f * scale)))), &lb, 0, nullptr);
    if (!curvePen) curvePen = CreatePen(PS_SOLID, 1, qiewer::editorshell::kNeutralIcon);
    if (curvePen) {
        const HGDIOBJ oldPen = SelectObject(dc, curvePen);
        PolyBezier(dc, pts, 4);
        SelectObject(dc, oldPen);
        DeleteObject(curvePen);
    }
}

void DrawLayerRowDashedBox(HDC dc, const RECT& thumbRc, int radiusPx) noexcept {
    HPEN dashPen = CreatePen(PS_DASH, 1, qiewer::editorshell::kTextDisabled);
    const HGDIOBJ nullBrush = GetStockObject(NULL_BRUSH);
    if (dashPen) {
        const HGDIOBJ oldPen = SelectObject(dc, dashPen);
        const HGDIOBJ oldBrush = SelectObject(dc, nullBrush);
        RoundRect(dc, thumbRc.left, thumbRc.top, thumbRc.right, thumbRc.bottom,
            radiusPx * 2, radiusPx * 2);
        SelectObject(dc, oldBrush);
        SelectObject(dc, oldPen);
        DeleteObject(dashPen);
    }
}

struct AliasDialogState {
    HWND hwnd = nullptr;
    HWND edit = nullptr;
    HWND okBtn = nullptr;
    HWND cancelBtn = nullptr;
    std::wstring label;
    std::wstring value;
    bool accepted = false;
    bool done = false;
};

constexpr int IDC_ALIAS_DLG_EDIT = 1;
constexpr int IDC_ALIAS_DLG_OK = 2;
constexpr int IDC_ALIAS_DLG_CANCEL = 3;

LRESULT CALLBACK AliasDialogEditSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR refData) {
    auto* state = reinterpret_cast<AliasDialogState*>(refData);
    if (msg == WM_KEYDOWN && state) {
        if (wParam == VK_RETURN) {
            state->value = GetWindowTextString(hwnd);
            state->accepted = true;
            state->done = true;
            DestroyWindow(state->hwnd);
            return 0;
        }
        if (wParam == VK_ESCAPE) {
            state->accepted = false;
            state->done = true;
            DestroyWindow(state->hwnd);
            return 0;
        }
    }
    if (msg == WM_NCDESTROY) {
        RemoveWindowSubclass(hwnd, AliasDialogEditSubclassProc, subclassId);
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

LRESULT CALLBACK AliasDialogWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<AliasDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT client{};
            GetClientRect(hwnd, &client);
            FillRect(dc, &client, g_panelBrush ? g_panelBrush : reinterpret_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
            if (state && !state->label.empty()) {
                RECT labelRc{PsdUiPx(hwnd, 16), PsdUiPx(hwnd, 14),
                    client.right - PsdUiPx(hwnd, 16), PsdUiPx(hwnd, 36)};
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, qiewer::editorshell::kTextSecondary);
                HFONT oldFont = g_uiSmallFont ? reinterpret_cast<HFONT>(SelectObject(dc, g_uiSmallFont)) : nullptr;
                DrawTextW(dc, state->label.c_str(), -1, &labelRc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                if (oldFont) SelectObject(dc, oldFont);
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLOREDIT: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, qiewer::editorshell::kTextPrimary);
            SetBkColor(dc, qiewer::editorshell::kSurfaceCard);
            return reinterpret_cast<LRESULT>(g_editBrush ? g_editBrush : GetStockObject(WHITE_BRUSH));
        }
        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            if (!dis || dis->CtlType != ODT_BUTTON) break;
            const bool isOk = dis->CtlID == IDC_ALIAS_DLG_OK;
            const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
            const float scale = static_cast<float>(PsdWorkspaceDpi(hwnd)) / 96.0f;
            const COLORREF fill = isOk
                ? (pressed ? qiewer::editorshell::kPrimarySubmitPress : qiewer::editorshell::kPrimarySubmit)
                : (pressed ? qiewer::editorshell::kBrandPressedFill : qiewer::editorshell::kSurfaceCard);
            const COLORREF border = isOk ? fill : qiewer::editorshell::kControlBorder;
            const COLORREF text = isOk ? qiewer::editorshell::kSurfaceCard : qiewer::editorshell::kTextPrimary;
            qiewer::editorshell::PaintSmoothRoundRect(
                dis->hDC, dis->rcItem, 6.0f * scale, qiewer::editorshell::kPanelColor,
                true, fill, !isOk, border, std::max(1.0f, scale));
            wchar_t caption[64]{};
            GetWindowTextW(dis->hwndItem, caption, 64);
            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, text);
            HFONT drawFont = (isOk && g_uiBoldFont) ? g_uiBoldFont : g_uiFont;
            HFONT oldFont = drawFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, drawFont)) : nullptr;
            DrawTextW(dis->hDC, caption, -1, &dis->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            if (oldFont) SelectObject(dis->hDC, oldFont);
            return TRUE;
        }
        case WM_COMMAND:
            if (!state) break;
            if (LOWORD(wParam) == IDC_ALIAS_DLG_OK && HIWORD(wParam) == BN_CLICKED) {
                state->value = GetWindowTextString(state->edit);
                state->accepted = true;
                state->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (LOWORD(wParam) == IDC_ALIAS_DLG_CANCEL && HIWORD(wParam) == BN_CLICKED) {
                state->accepted = false;
                state->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            if (state) {
                state->accepted = false;
                state->done = true;
            }
            DestroyWindow(hwnd);
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool PromptLayerAliasDialog(HWND owner, const std::wstring& layerName,
    const std::wstring& currentAlias, std::wstring& outAlias) {
    if (!owner || !IsWindow(owner)) return false;
    static constexpr wchar_t kClassName[] = L"QiewerPsdLayerAliasDialog";
    static bool registered = false;
    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = AliasDialogWndProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClassName;
        registered = RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        if (!registered) return false;
    }
    AliasDialogState state;
    state.label = L"为图层「" + layerName + L"」设置快速别名（留空清除，不改 PSD）";
    state.value = currentAlias;
    const UINT dpi = PsdWorkspaceDpi(owner);
    const auto px = [dpi](int logical) { return MulDiv(logical, static_cast<int>(dpi), 96); };
    const int clientW = px(340);
    const int clientH = px(124);
    RECT windowRect{0, 0, clientW, clientH};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectExForDpi(&windowRect, style, FALSE, WS_EX_DLGMODALFRAME, dpi);
    const int winW = windowRect.right - windowRect.left;
    const int winH = windowRect.bottom - windowRect.top;
    RECT ownerRect{};
    GetWindowRect(owner, &ownerRect);
    const int x = ownerRect.left + (ownerRect.right - ownerRect.left - winW) / 2;
    const int y = ownerRect.top + (ownerRect.bottom - ownerRect.top - winH) / 2;
    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, L"编辑快速别名",
        style, x, y, winW, winH, owner, nullptr, instance, &state);
    if (!dlg) return false;
    state.hwnd = dlg;
    state.edit = CreateWindowExW(0, L"EDIT", currentAlias.c_str(),
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
        px(16), px(40), px(308), px(30), dlg,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ALIAS_DLG_EDIT)), instance, nullptr);
    state.cancelBtn = CreateWindowExW(0, L"BUTTON", L"取消",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        px(164), px(82), px(76), px(28), dlg,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ALIAS_DLG_CANCEL)), instance, nullptr);
    state.okBtn = CreateWindowExW(0, L"BUTTON", L"确定",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        px(248), px(82), px(76), px(28), dlg,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_ALIAS_DLG_OK)), instance, nullptr);
    if (g_uiFont) {
        SendMessageW(state.edit, WM_SETFONT, reinterpret_cast<WPARAM>(g_uiFont), FALSE);
        SendMessageW(state.cancelBtn, WM_SETFONT, reinterpret_cast<WPARAM>(g_uiFont), FALSE);
        SendMessageW(state.okBtn, WM_SETFONT, reinterpret_cast<WPARAM>(g_uiBoldFont ? g_uiBoldFont : g_uiFont), FALSE);
    }
    SendMessageW(state.edit, EM_SETLIMITTEXT, 128, 0);
    SendMessageW(state.edit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"输入快速编辑别名"));
    fasticc::EnableCenteredEditRoundedBorder(state.edit, qiewer::editorshell::kPanelColor);
    SetWindowSubclass(state.edit, AliasDialogEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(&state));
    EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(state.edit);
    SendMessageW(state.edit, EM_SETSEL, 0, -1);
    MSG msg{};
    while (!state.done && IsWindow(dlg)) {
        const BOOL ret = GetMessageW(&msg, nullptr, 0, 0);
        if (ret <= 0) {
            if (ret == 0) PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            state.accepted = false;
            state.done = true;
            DestroyWindow(dlg);
            continue;
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetActiveWindow(owner);
    }
    if (state.accepted) outAlias = state.value;
    return state.accepted;
}

struct BatchSyncConfirmDialogState {
    bool accepted = false;
    bool done = false;
    std::wstring header;
    std::wstring footer;
    bool layoutChanged = false;
    HWND edit = nullptr;
    HWND okBtn = nullptr;
    HWND cancelBtn = nullptr;
};

constexpr int IDC_BATCH_SYNC_DLG_OK = 1911;
constexpr int IDC_BATCH_SYNC_DLG_CANCEL = 1912;

LRESULT CALLBACK BatchSyncConfirmDlgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    auto* state = reinterpret_cast<BatchSyncConfirmDialogState*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    switch (msg) {
        case WM_NCCREATE: {
            auto* cs = reinterpret_cast<CREATESTRUCTW*>(lParam);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(cs->lpCreateParams));
            return TRUE;
        }
        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);
            RECT client{};
            GetClientRect(hwnd, &client);
            FillRect(dc, &client, g_panelBrush ? g_panelBrush : reinterpret_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
            if (state) {
                const int pad = PsdUiPx(hwnd, 16);
                const int headerH = PsdUiPx(hwnd, state->layoutChanged ? 44 : 24);
                SetBkMode(dc, TRANSPARENT);
                if (!state->header.empty()) {
                    RECT hdrRc{pad, PsdUiPx(hwnd, 14), client.right - pad, PsdUiPx(hwnd, 14) + headerH};
                    SetTextColor(dc, qiewer::editorshell::kTextPrimary);
                    HFONT hf = g_uiBoldFont ? g_uiBoldFont : g_uiFont;
                    HFONT oldF = hf ? reinterpret_cast<HFONT>(SelectObject(dc, hf)) : nullptr;
                    DrawTextW(dc, state->header.c_str(), -1, &hdrRc,
                        DT_LEFT | DT_VCENTER | DT_WORDBREAK | DT_NOPREFIX);
                    if (oldF) SelectObject(dc, oldF);
                }
                if (!state->footer.empty()) {
                    const int btnH = PsdUiPx(hwnd, 30);
                    const int footerBottom = client.bottom - pad - btnH - PsdUiPx(hwnd, 8);
                    RECT ftrRc{pad, footerBottom - PsdUiPx(hwnd, 22), client.right - pad, footerBottom};
                    SetTextColor(dc, qiewer::editorshell::kTextSecondary);
                    HFONT ff = g_uiSmallFont ? g_uiSmallFont : g_uiFont;
                    HFONT oldF = ff ? reinterpret_cast<HFONT>(SelectObject(dc, ff)) : nullptr;
                    DrawTextW(dc, state->footer.c_str(), -1, &ftrRc,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                    if (oldF) SelectObject(dc, oldF);
                }
            }
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORSTATIC: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            SetTextColor(dc, qiewer::editorshell::kTextPrimary);
            SetBkColor(dc, qiewer::editorshell::kSurfaceCard);
            return reinterpret_cast<LRESULT>(g_editBrush ? g_editBrush : GetStockObject(WHITE_BRUSH));
        }
        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            if (!dis || dis->CtlType != ODT_BUTTON) break;
            const bool isOk = dis->CtlID == IDC_BATCH_SYNC_DLG_OK;
            const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
            const bool focused = (dis->itemState & ODS_FOCUS) != 0;
            const float scale = static_cast<float>(PsdWorkspaceDpi(hwnd)) / 96.0f;
            const COLORREF fill = isOk
                ? (pressed ? qiewer::editorshell::kPrimarySubmitPress : qiewer::editorshell::kPrimarySubmit)
                : (pressed ? qiewer::editorshell::kBrandPressedFill : qiewer::editorshell::kSurfaceCard);
            const COLORREF border = isOk
                ? fill
                : (focused ? qiewer::editorshell::kPrimarySubmit : qiewer::editorshell::kControlBorder);
            const COLORREF text = isOk ? qiewer::editorshell::kSurfaceCard : qiewer::editorshell::kTextPrimary;
            qiewer::editorshell::PaintSmoothRoundRect(
                dis->hDC, dis->rcItem, 6.0f * scale, qiewer::editorshell::kPanelColor,
                true, fill, !isOk, border, std::max(1.0f, scale));
            wchar_t caption[64]{};
            GetWindowTextW(dis->hwndItem, caption, 64);
            SetBkMode(dis->hDC, TRANSPARENT);
            SetTextColor(dis->hDC, text);
            HFONT drawFont = (isOk && g_uiBoldFont) ? g_uiBoldFont : g_uiFont;
            HFONT oldFont = drawFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, drawFont)) : nullptr;
            DrawTextW(dis->hDC, caption, -1, &dis->rcItem, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
            if (oldFont) SelectObject(dis->hDC, oldFont);
            return TRUE;
        }
        case WM_COMMAND:
            if (!state) break;
            if (LOWORD(wParam) == IDC_BATCH_SYNC_DLG_OK && HIWORD(wParam) == BN_CLICKED) {
                state->accepted = true;
                state->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            if (LOWORD(wParam) == IDC_BATCH_SYNC_DLG_CANCEL && HIWORD(wParam) == BN_CLICKED) {
                state->accepted = false;
                state->done = true;
                DestroyWindow(hwnd);
                return 0;
            }
            break;
        case WM_CLOSE:
            if (state) { state->accepted = false; state->done = true; }
            DestroyWindow(hwnd);
            return 0;
        case WM_DESTROY:
            if (state) state->done = true;
            return 0;
        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool ShowBatchSyncConfirmDialog(
    HWND owner,
    const std::vector<BatchSyncChangeItem>& items,
    bool layoutChanged,
    const std::wstring& layoutMsg,
    const std::vector<std::wstring>& globalWarnings) {
    if (items.empty() || !owner || !IsWindow(owner)) return false;
    size_t textCount = 0;
    size_t imageCount = 0;
    std::wstring body;
    for (const auto& item : items) {
        if (item.isImage) ++imageCount;
        else ++textCount;
        if (!body.empty()) body += L"\r\n\r\n";
        body += item.summaryLine;
    }
    std::wstring header = L"检测到 " + std::to_wstring(items.size()) + L" 项变化（" +
        std::to_wstring(textCount) + L" 条文字、" + std::to_wstring(imageCount) + L" 张图片）";
    if (layoutChanged) {
        header += L"\n注意：" + (layoutMsg.empty() ? L"源 PSD 版面有变化，请仔细核对。" : layoutMsg);
    }
    std::wstring footer = L"确认后将立即替换以上图层，可在历史记录或点击撤回（Ctrl+Z）恢复。";
    if (!globalWarnings.empty()) {
        footer = L"另有 " + std::to_wstring(globalWarnings.size()) + L" 行未匹配到图层已跳过；" + footer;
    }

    static constexpr wchar_t kClassName[] = L"QiewerPsdBatchSyncConfirmDialog";
    static bool registered = false;
    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!registered) {
        WNDCLASSEXW wc{sizeof(wc)};
        wc.lpfnWndProc = BatchSyncConfirmDlgProc;
        wc.hInstance = instance;
        wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
        wc.lpszClassName = kClassName;
        registered = RegisterClassExW(&wc) != 0 || GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
        if (!registered) {
            const std::wstring fallback = header + L"\n\n" + body + L"\n\n" + footer;
            return MessageBoxW(owner, fallback.c_str(), L"确认同步修改", MB_OKCANCEL | MB_ICONQUESTION | MB_DEFBUTTON1) == IDOK;
        }
    }

    BatchSyncConfirmDialogState state;
    state.header = std::move(header);
    state.footer = std::move(footer);
    state.layoutChanged = layoutChanged;

    const UINT dpi = PsdWorkspaceDpi(owner);
    const auto px = [dpi](int logical) { return MulDiv(logical, static_cast<int>(dpi), 96); };
    const int clientW = px(540);
    const int clientH = px(layoutChanged ? 388 : 362);
    RECT windowRect{0, 0, clientW, clientH};
    const DWORD style = WS_POPUP | WS_CAPTION | WS_SYSMENU;
    AdjustWindowRectExForDpi(&windowRect, style, FALSE, WS_EX_DLGMODALFRAME, dpi);
    const int winW = windowRect.right - windowRect.left;
    const int winH = windowRect.bottom - windowRect.top;
    RECT ownerRect{};
    if (!GetWindowRect(owner, &ownerRect)) {
        ownerRect = RECT{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    }
    const int x = ownerRect.left + (ownerRect.right - ownerRect.left - winW) / 2;
    const int y = ownerRect.top + (ownerRect.bottom - ownerRect.top - winH) / 2;

    HWND dlg = CreateWindowExW(WS_EX_DLGMODALFRAME, kClassName, L"确认同步修改",
        style, x, y, winW, winH, owner, nullptr, instance, &state);
    if (!dlg) return false;

    const int pad = px(16);
    const int cw = std::max(100, clientW - pad * 2);
    const int headerH = px(layoutChanged ? 44 : 24);
    const int editTop = px(14) + headerH + px(8);
    const int btnH = px(30);
    const int btnW = px(92);
    const int btnY = clientH - pad - btnH;
    const int footerTop = btnY - px(8) - px(22);
    const int editH = std::max(80, footerTop - px(6) - editTop);

    state.edit = CreateWindowExW(0, L"EDIT", body.c_str(),
        WS_CHILD | WS_VISIBLE | WS_VSCROLL | WS_TABSTOP | ES_MULTILINE | ES_READONLY | ES_AUTOVSCROLL,
        pad, editTop, cw, editH, dlg, nullptr, instance, nullptr);
    state.cancelBtn = CreateWindowExW(0, L"BUTTON", L"取消",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        pad + cw - btnW, btnY, btnW, btnH, dlg,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_SYNC_DLG_CANCEL)), instance, nullptr);
    state.okBtn = CreateWindowExW(0, L"BUTTON", L"确认替换",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
        pad + cw - btnW * 2 - px(8), btnY, btnW, btnH, dlg,
        reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_SYNC_DLG_OK)), instance, nullptr);

    if (g_uiFont) {
        SendMessageW(state.edit, WM_SETFONT, reinterpret_cast<WPARAM>(g_uiFont), FALSE);
        SendMessageW(state.cancelBtn, WM_SETFONT, reinterpret_cast<WPARAM>(g_uiFont), FALSE);
        SendMessageW(state.okBtn, WM_SETFONT, reinterpret_cast<WPARAM>(g_uiBoldFont ? g_uiBoldFont : g_uiFont), FALSE);
    }
    EnableMultilineEditRoundedBorder(state.edit, qiewer::editorshell::kPanelColor);

    EnableWindow(owner, FALSE);
    ShowWindow(dlg, SW_SHOW);
    SetFocus(state.okBtn);
    MSG msg{};
    while (!state.done && IsWindow(dlg)) {
        const BOOL ret = GetMessageW(&msg, nullptr, 0, 0);
        if (ret <= 0) {
            if (ret == 0) PostQuitMessage(static_cast<int>(msg.wParam));
            break;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_ESCAPE) {
            state.accepted = false;
            state.done = true;
            DestroyWindow(dlg);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == VK_RETURN && msg.hwnd != state.cancelBtn) {
            state.accepted = true;
            state.done = true;
            DestroyWindow(dlg);
            continue;
        }
        if (msg.message == WM_KEYDOWN && msg.wParam == 'A' &&
            (GetKeyState(VK_CONTROL) & 0x8000) != 0 && msg.hwnd == state.edit) {
            SendMessageW(state.edit, EM_SETSEL, 0, -1);
            continue;
        }
        if (!IsDialogMessageW(dlg, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }
    if (IsWindow(owner)) {
        EnableWindow(owner, TRUE);
        SetActiveWindow(owner);
    }
    return state.accepted;
}

LRESULT CALLBACK LayerListSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR) {
    switch (msg) {
        case WM_ERASEBKGND: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            if (dc && g_panelBrush) {
                RECT client{};
                GetClientRect(hwnd, &client);
                const int count = static_cast<int>(SendMessageW(hwnd, LB_GETCOUNT, 0, 0));
                int bottomOfItems = 0;
                if (count > 0) {
                    RECT last{};
                    if (SendMessageW(hwnd, LB_GETITEMRECT, static_cast<WPARAM>(count - 1),
                            reinterpret_cast<LPARAM>(&last)) != LB_ERR) {
                        bottomOfItems = static_cast<int>(last.bottom);
                    }
                }
                if (bottomOfItems < client.bottom) {
                    RECT emptyRc{client.left, std::max<LONG>(client.top, bottomOfItems),
                        client.right, client.bottom};
                    FillRect(dc, &emptyRc, g_panelBrush);
                }
            }
            return 1;
        }
        case WM_MOUSEMOVE: {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, hwnd, 0};
            TrackMouseEvent(&track);
            const LRESULT hit = SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, lParam);
            const int row = HIWORD(hit) ? -1 : static_cast<int>(LOWORD(hit));
            const int validRow = (row >= 0 && static_cast<size_t>(row) < g_unifiedLayers.size()) ? row : -1;
            int hoverEyeRow = -1;
            int actionIndex = -1;
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            if (validRow >= 0 && g_doc) {
                RECT item{};
                if (SendMessageW(hwnd, LB_GETITEMRECT, static_cast<WPARAM>(validRow),
                        reinterpret_cast<LPARAM>(&item)) != LB_ERR) {
                    const RECT eyeRc = BuildPsdLayerRowEyeHitRect(hwnd, item);
                    if (PtInRect(&eyeRc, point)) {
                        hoverEyeRow = validRow;
                    } else if (validRow == static_cast<int>(SendMessageW(hwnd, LB_GETCURSEL, 0, 0))) {
                        const auto hits = BuildPsdLayerRowActionHits(g_unifiedLayers[static_cast<size_t>(validRow)], item);
                        for (size_t i = 0; i < hits.size(); ++i) {
                            if (PtInRect(&hits[i].rect, point)) {
                                actionIndex = static_cast<int>(i);
                                break;
                            }
                        }
                    }
                }
            }
            if (validRow != g_layerHoverRow || actionIndex != g_layerHoverActionIndex ||
                hoverEyeRow != g_layerHoverEyeRow) {
                const int oldRow = g_layerHoverRow;
                const int oldEyeRow = g_layerHoverEyeRow;
                g_layerHoverRow = validRow;
                g_layerHoverActionIndex = actionIndex;
                g_layerHoverEyeRow = hoverEyeRow;
                InvalidateLayerListRow(hwnd, oldRow);
                if (oldEyeRow != oldRow) InvalidateLayerListRow(hwnd, oldEyeRow);
                if (validRow != oldRow && validRow != oldEyeRow) InvalidateLayerListRow(hwnd, validRow);
            }
            break;
        }
        case WM_MOUSELEAVE: {
            if (g_layerHoverRow >= 0 || g_layerHoverActionIndex >= 0 || g_layerHoverEyeRow >= 0) {
                const int oldRow = g_layerHoverRow;
                const int oldEyeRow = g_layerHoverEyeRow;
                g_layerHoverRow = -1;
                g_layerHoverActionIndex = -1;
                g_layerHoverEyeRow = -1;
                InvalidateLayerListRow(hwnd, oldRow);
                if (oldEyeRow != oldRow) InvalidateLayerListRow(hwnd, oldEyeRow);
            }
            break;
        }
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: {
            if (!g_doc) break;
            const LRESULT hit = SendMessageW(hwnd, LB_ITEMFROMPOINT, 0, lParam);
            if (HIWORD(hit)) break;
            const int row = static_cast<int>(LOWORD(hit));
            if (row < 0 || static_cast<size_t>(row) >= g_unifiedLayers.size()) break;
            RECT item{};
            if (SendMessageW(hwnd, LB_GETITEMRECT, static_cast<WPARAM>(row),
                    reinterpret_cast<LPARAM>(&item)) == LB_ERR) break;
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            const RECT eyeRc = BuildPsdLayerRowEyeHitRect(hwnd, item);
            if (PtInRect(&eyeRc, point)) {
                if (PsdCanMutate() && !g_textEditPending) {
                    ToggleUnifiedLayerVisibility(g_unifiedLayers[static_cast<size_t>(row)]);
                }
                return 0;
            }
            if (msg == WM_LBUTTONDBLCLK || g_textEditPending) break;
            const int selected = static_cast<int>(SendMessageW(hwnd, LB_GETCURSEL, 0, 0));
            if (row != selected) break;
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
                    if (row >= 0 && static_cast<size_t>(row) < g_unifiedLayers.size()) {
                        RECT item{};
                        if (SendMessageW(hwnd, LB_GETITEMRECT, static_cast<WPARAM>(row),
                                reinterpret_cast<LPARAM>(&item)) != LB_ERR) {
                            const RECT eyeRc = BuildPsdLayerRowEyeHitRect(hwnd, item);
                            if (PtInRect(&eyeRc, point)) {
                                SetCursor(LoadCursorW(nullptr,
                                    (PsdCanMutate() && !g_textEditPending) ? IDC_HAND : IDC_ARROW));
                                return TRUE;
                            }
                            if (row == static_cast<int>(SendMessageW(hwnd, LB_GETCURSEL, 0, 0))) {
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
            }
            break;
        }
        case WM_NCDESTROY:
            g_layerHoverRow = -1;
            g_layerHoverActionIndex = -1;
            g_layerHoverEyeRow = -1;
            RemoveWindowSubclass(hwnd, LayerListSubclassProc, subclassId);
            break;
        default:
            break;
    }
    return DefSubclassProc(hwnd, msg, wParam, lParam);
}

bool IsInspectorCardControl(HWND control) noexcept {
    if (!control) return false;
    return control == g_layerNameEdit || control == g_textContentLabel || control == g_textEdit ||
        control == g_fontCombo || control == g_fontSizeMinusButton || control == g_fontSizeEdit || control == g_fontSizeTrack ||
        control == g_fontSizePlusButton || control == g_textColorButton ||
        control == g_textAlignLeftButton || control == g_textAlignCenterButton ||
        control == g_textAlignRightButton ||
        control == g_textAutoFitCheck || control == g_textAutoFitMinLabel ||
        control == g_textAutoFitMinEdit || control == g_textAutoFitMinUnitLabel ||
        control == g_textCancelButton ||
        control == g_textConfirmButton || control == g_imageChooseButton ||
        control == g_imageExportBitmapButton ||
        control == g_imageChooseFrameButton ||
        control == g_imageBoundaryFreeButton || control == g_imageBoundaryFrameButton ||
        control == g_imageFitOpt0Button || control == g_imageFitOpt1Button ||
        control == g_imageFitOpt2Button ||
        control == g_imageFitLabel || control == g_imageFitCombo || control == g_imageScaleTrack || control == g_imageScaleEdit ||
        control == g_imageResetButton || control == g_imageOffsetXEdit || control == g_imageOffsetYEdit ||
        control == g_imageRotationEdit || control == g_imageRotationTrack || control == g_imageOffsetXLabel ||
        control == g_imageOffsetYLabel || control == g_imageRotationLabel ||
        control == g_containerXEdit || control == g_containerYEdit ||
        control == g_containerWEdit || control == g_containerHEdit ||
        control == g_containerRotationEdit || control == g_containerRotationTrack || control == g_containerXLabel ||
        control == g_containerYLabel || control == g_containerWLabel ||
        control == g_containerHLabel || control == g_containerRotationLabel ||
        control == g_containerLockButton || control == g_containerAdjustButton ||
        control == g_containerRestoreButton || control == g_clippingIndependentButton ||
        control == g_clippingLinkedButton || control == g_clippingCancelButton ||
        control == g_imagePreviewHint;
}

bool IsTextAlignSegmentId(int id) noexcept {
    return id == IDC_TEXT_ALIGN_LEFT || id == IDC_TEXT_ALIGN_CENTER || id == IDC_TEXT_ALIGN_RIGHT;
}

int CurrentSelectedTextJustification() noexcept {
    if (!g_doc || g_selectedLayer < 0 ||
        static_cast<size_t>(g_selectedLayer) >= g_doc->layerCount()) return 0;
    return g_doc->info(static_cast<size_t>(g_selectedLayer)).editedJustification;
}

PsdInspectorState ResolveInspectorState() {
    if (!g_doc) return PsdInspectorState::NoSelection;
    if (g_editorMode == 0 && g_selectedLayer >= 0 &&
        static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
        const size_t idx = static_cast<size_t>(g_selectedLayer);
        const auto& li = g_doc->info(idx);
        UnifiedLayerRef ref{};
        ref.kind = UnifiedLayerKind::Text;
        ref.sourceIndex = idx;
        ref.stackIndex = li.stackIndex;
        const bool fullyProtected = (li.protectionFlags & 0x80000000u) != 0 ||
            !TextVisualEditCapability(*g_doc, idx).supported &&
            !g_doc->textContainerTransformCapability(idx).supported;
        if (fullyProtected) return PsdInspectorState::ProtectedLayer;
        return PsdInspectorState::TextLayer;
    }
    if (g_editorMode == 1 && g_selectedImageLayer >= 0 &&
        static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
        const size_t idx = static_cast<size_t>(g_selectedImageLayer);
        const auto& ii = g_doc->imageInfo(idx);
        if (ii.curvesAdjustment) return PsdInspectorState::AdjustmentLayer;
        if (ii.emptyLayer && !ii.sourceImage) return PsdInspectorState::EmptyLayer;
        const bool fullyProtected = (ii.protectionFlags & 0x80000000u) != 0;
        const bool canReplace = g_doc->imageSourceReplacementCapability(idx).supported;
        const bool canContent = g_doc->imageContentTransformCapability(idx).supported;
        const bool canContainer = g_doc->imageContainerTransformCapability(idx).supported;
        if (fullyProtected || (!canReplace && !canContent && !canContainer))
            return PsdInspectorState::ProtectedLayer;
        if (g_imageContentAdjustMode) return PsdInspectorState::ImageContentAdjust;
        if (ii.smartObject) return PsdInspectorState::SmartObject;
        return PsdInspectorState::PixelContainer;
    }
    const auto sel = CurrentUnifiedSelectionRef();
    if (!sel) return PsdInspectorState::NoSelection;
    if (sel->group) return PsdInspectorState::GroupLayer;
    const auto raw = g_doc->rawLayerInfo(sel->sourceIndex);
    if (raw.adjustment_or_fill) return PsdInspectorState::AdjustmentLayer;
    return PsdInspectorState::ProtectedLayer;
}

std::wstring PsdInspectorStateMetaLabel(PsdInspectorState state) {
    switch (state) {
        case PsdInspectorState::NoSelection: return L"单位 px";
        case PsdInspectorState::TextLayer: return L"文字图层";
        case PsdInspectorState::PixelContainer: return L"像素图层";
        case PsdInspectorState::ImageContentAdjust: return L"内容调整";
        case PsdInspectorState::SmartObject: return L"智能对象";
        case PsdInspectorState::GroupLayer: return L"图层组";
        case PsdInspectorState::AdjustmentLayer: return L"调整图层";
        case PsdInspectorState::ProtectedLayer: return L"受保护";
        case PsdInspectorState::EmptyLayer: return L"空图层";
    }
    return L"单位 px";
}

void UpdateInspectorMetaStrings(PsdInspectorState state) {
    if (!g_doc) {
        g_inspectorMetaLeft = L"未打开文档";
        g_inspectorMetaRight.clear();
        return;
    }
    const PsdHeader hdr{g_docHeaderVersion, g_docHeaderDepth, g_docHeaderColorMode};
    std::wstring left = g_hasDocHeader ? HeaderDescription(hdr) : L"PSD";
    if (g_doc->documentWidth() > 0 && g_doc->documentHeight() > 0) {
        left += L" · " + std::to_wstring(g_doc->documentWidth()) +
            L" × " + std::to_wstring(g_doc->documentHeight());
    }
    g_inspectorMetaLeft = std::move(left);
    g_inspectorMetaRight = PsdInspectorStateMetaLabel(state);
}

PsdSemanticTone ClassifyFontStatusTone(const std::wstring& text, bool needsSearch) noexcept {
    if (text.empty()) return PsdSemanticTone::Neutral;
    if (text.find(L"不可用") != std::wstring::npos ||
        text.find(L"无法创建") != std::wstring::npos) return PsdSemanticTone::Error;
    if (needsSearch || text.find(L"⚠") != std::wstring::npos ||
        text.find(L"缺 ") != std::wstring::npos ||
        text.find(L"未在 Windows 确认") != std::wstring::npos ||
        text.find(L"不支持") != std::wstring::npos) return PsdSemanticTone::Warning;
    if (text.find(L"✓") != std::wstring::npos ||
        text.find(L"全部有字形") != std::wstring::npos) return PsdSemanticTone::Success;
    return PsdSemanticTone::Neutral;
}

std::wstring FormatProtectionFlagsSummary(uint32_t flags) {
    if (flags & 0x80000000u) return L"完全锁定";
    std::wstring out;
    const auto add = [&](const wchar_t* label) {
        if (!out.empty()) out += L" / ";
        out += label;
    };
    if (flags & 0x01u) add(L"透明度锁定");
    if (flags & 0x02u) add(L"复合内容锁定");
    if (flags & 0x04u) add(L"位置锁定");
    return out;
}

std::wstring FriendlyBlendModeName(const std::string& mode) {
    if (mode == "norm") return L"正常";
    if (mode == "mul ") return L"正片叠底";
    if (mode == "scrn") return L"滤色";
    if (mode == "over") return L"叠加";
    if (mode == "pass") return L"穿透";
    if (mode == "dark") return L"变暗";
    if (mode == "lite") return L"变亮";
    if (mode == "sLit") return L"柔光";
    if (mode == "hLit") return L"强光";
    if (mode == "diff") return L"差值";
    if (mode.empty()) return L"正常";
    return Utf8ToWide(mode);
}

size_t CountGroupChildren(size_t groupStackIndex) {
    if (!g_doc) return 0;
    size_t count = 0;
    const size_t rawCount = g_doc->rawLayerCount();
    for (size_t i = 0; i < rawCount; ++i) {
        const auto info = g_doc->rawLayerInfo(i);
        if (info.parent_index && *info.parent_index == groupStackIndex) ++count;
    }
    return count;
}

std::wstring FormatImageClipBlendSummary(const ImageLayerUiInfo& ii) {
    std::wstring out;
    if (ii.clipping != 0 && g_doc) {
        const std::wstring baseName = FindClippingBaseName(*g_doc, ii.stackIndex);
        out = baseName.empty() ? L"剪贴层" : (L"剪贴基底：" + baseName);
    } else if (g_doc) {
        const auto attached = CollectAttachedChildrenForBase(*g_doc, ii.stackIndex);
        const size_t total = attached.imageIndices.size() + attached.textIndices.size();
        if (total > 0) out = L"联动 " + std::to_wstring(total) + L" 个剪贴层";
    }
    if (!out.empty()) out += L" · ";
    const int opacityPct = static_cast<int>(std::lround(std::clamp(static_cast<int>(ii.opacity), 0, 255) * 100.0 / 255.0));
    out += L"不透明度 " + std::to_wstring(opacityPct) + L"% · " + FriendlyBlendModeName(ii.blendMode);
    if (ii.hasPixelMask) out += L" · 蒙版";
    return out;
}

std::wstring FormatMaskSummary(const ImageLayerUiInfo& ii) {
    if (!ii.hasPixelMask) return L"无像素蒙版";
    const auto& b = ii.originalMaskBounds;
    const int mw = std::max(0, b.right - b.left);
    const int mh = std::max(0, b.bottom - b.top);
    return L"蒙版 " + std::to_wstring(mw) + L"×" + std::to_wstring(mh) +
        L" px · 框外值 " + std::to_wstring(ii.maskDefaultValue);
}

LRESULT CALLBACK PropertyScrollBarSubclassProc(
    HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam, UINT_PTR subclassId, DWORD_PTR dragOffset) {
    if (msg == WM_PAINT || msg == WM_PRINTCLIENT || msg == WM_LBUTTONDOWN ||
        msg == WM_LBUTTONDBLCLK || msg == WM_MOUSEMOVE) {
        RECT client{};
        GetClientRect(hwnd, &client);
        SCROLLINFO scroll{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
        GetScrollInfo(hwnd, SB_CTL, &scroll);
        const int range = std::max(1, scroll.nMax - scroll.nMin + 1);
        const int thumbHeight = std::min(static_cast<int>(client.bottom),
            std::max(PsdUiPx(hwnd, 18), MulDiv(client.bottom, static_cast<int>(scroll.nPage), range)));
        const int travel = std::max(0L, client.bottom - thumbHeight);
        const int maximum = std::max(0, range - static_cast<int>(scroll.nPage));
        const int thumbTop = maximum > 0 ? MulDiv(scroll.nPos - scroll.nMin, travel, maximum) : 0;
        if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
            const int y = GET_Y_LPARAM(lParam);
            if (y >= thumbTop && y < thumbTop + thumbHeight) {
                SetWindowSubclass(hwnd, PropertyScrollBarSubclassProc, subclassId, static_cast<DWORD_PTR>(y - thumbTop + 1));
                SetCapture(hwnd);
            } else {
                SendMessageW(GetParent(hwnd), WM_VSCROLL, y < thumbTop ? SB_PAGEUP : SB_PAGEDOWN,
                    reinterpret_cast<LPARAM>(hwnd));
            }
            return 0;
        }
        if (msg == WM_MOUSEMOVE) {
            if (dragOffset && GetCapture() == hwnd) {
                const int top = std::clamp(GET_Y_LPARAM(lParam) - static_cast<int>(dragOffset - 1), 0, travel);
                g_propertyScroll = travel > 0 ? MulDiv(top, maximum, travel) : 0;
                Layout(GetParent(hwnd));
            }
            return 0;
        }
        if (msg == WM_PAINT || msg == WM_PRINTCLIENT) {
            PAINTSTRUCT paint{};
            HDC dc = msg == WM_PAINT ? BeginPaint(hwnd, &paint) : reinterpret_cast<HDC>(wParam);
            HBRUSH background = CreateSolidBrush(qiewer::editorshell::kSurfaceCard);
            FillRect(dc, &client, background);
            DeleteObject(background);
            if (maximum > 0 && thumbHeight > 0) {
                const int width = std::max(3, PsdUiPx(hwnd, 3));
                const int x = (client.right - width) / 2;
                const RECT thumb{x, thumbTop, x + width, thumbTop + thumbHeight};
                qiewer::editorshell::PaintSmoothRoundRect(dc, thumb, width / 2.0f,
                    qiewer::editorshell::kSurfaceCard, true, qiewer::editorshell::kNeutralIcon,
                    false, qiewer::editorshell::kNeutralIcon, 0.0f);
            }
            if (msg == WM_PAINT) EndPaint(hwnd, &paint);
            return 0;
        }
    }
    if (msg == WM_LBUTTONUP) {
        SetWindowSubclass(hwnd, PropertyScrollBarSubclassProc, subclassId, 0);
        if (GetCapture() == hwnd) ReleaseCapture();
        return 0;
    }
    if (msg == WM_CAPTURECHANGED) SetWindowSubclass(hwnd, PropertyScrollBarSubclassProc, subclassId, 0);
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, PropertyScrollBarSubclassProc, subclassId);
    const LRESULT result = DefSubclassProc(hwnd, msg, wParam, lParam);
    if (msg == SBM_SETSCROLLINFO || msg == SBM_SETPOS || msg == SBM_SETRANGE || msg == WM_KEYDOWN) {
        RedrawWindow(hwnd, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
    }
    return result;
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
    (void)margin;
    const int toolW = qiewer::editorshell::kRailWidth;
    const int toolButtonH = qiewer::editorshell::kToolButtonHeight;
    const int toolGap = qiewer::editorshell::kControlGap;
    const int bottomH = qiewer::editorshell::kBottomPanelHeight;
    const int bottomY = std::max(0, h - bottomH);
    const bool batch = g_workspaceTool == PsdWorkspaceTool::Batch;
    const int rightW = batch
        ? std::min(w >= 820 ? 320 : 286, std::max(220, w - toolW - 1))
        : std::min(qiewer::editorshell::kInspectorWidth, std::max(220, w - toolW - 1));
    SyncLayerListItemHeights(hwnd);
    const int canvasLeft = toolW;
    const int rightX = std::max(canvasLeft + 1, w - rightW);
    const int canvasRight = rightX;
    const int rightTop = 0;
    const auto split = qiewer::editorshell::BuildInspectorSplit(RECT{rightX,rightTop,rightX+rightW,bottomY},
        g_historyHeight, g_historyCollapsed);
    g_inspectorSplit = qiewer::editorshell::InspectorSplit{
        makeRect(split.upper.left,split.upper.top,split.upper.right,split.upper.bottom),
        makeRect(split.divider.left,split.divider.top,split.divider.right,split.divider.bottom),
        makeRect(split.header.left,split.header.top,split.header.right,split.header.bottom),
        makeRect(split.history.left,split.history.top,split.history.right,split.history.bottom)};
    const int rightBottom = split.upper.bottom;
    g_canvasRect = makeRect(canvasLeft, 0, canvasRight, bottomY);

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
    HWND tools[] = {g_toolSelectMoveButton, g_toolBatchButton};
    int ty = 5;
    for (HWND tool : tools) {
        move(tool, leftX + 6, ty, toolW - 12, toolButtonH, TRUE);
        ty += toolButtonH + toolGap;
    }

    // Right Layers panel is the fixed inspector dock. Batch content may hide
    // its controls, but the shell remains flush with the right edge through the
    // footer so the image viewport never grows underneath it.
    g_rightPanelRect = makeRect(rightX, rightTop, rightX + rightW, bottomY);
    const int headerH = qiewer::editorshell::kInspectorHeaderHeight;
    g_inspectorHeaderRect = makeRect(rightX, rightTop, rightX + rightW, rightTop + headerH);
    const int headerBtnSize = qiewer::editorshell::kInspectorHeaderBtnSize;
    const int headerBtnGap = qiewer::editorshell::kInspectorHeaderBtnGap;
    const int headerBtnY = rightTop + (headerH - headerBtnSize) / 2;
    const int redoX = rightX + rightW - qiewer::editorshell::kInspectorHeaderPadRight - headerBtnSize;
    const int undoX = redoX - headerBtnGap - headerBtnSize;
    move(g_undoButton, undoX, headerBtnY, headerBtnSize, headerBtnSize, TRUE);
    move(g_redoButton, redoX, headerBtnY, headerBtnSize, headerBtnSize, TRUE);
    setVisible(g_undoButton, true);
    setVisible(g_redoButton, true);

    const int contentTop = rightTop + headerH;
    const int contentH = std::max(1, rightBottom - contentTop);
    const int rp = 12;
    const int filterBtnW = 36;
    const int filterGap = 6;
    if (!batch) {
        move(g_layerFilterButton, rightX + rp, contentTop + 10, filterBtnW, 30, TRUE);
        move(g_layerSearchEdit, rightX + rp + filterBtnW + filterGap, contentTop + 10, std::max(80, rightW - rp * 2 - filterBtnW - filterGap), 30, TRUE);
    }
    ApplyLayerSearchEditMargins(g_layerSearchEdit);
    // Keep ~3 compact layer rows (~126px) more vertical room for the Options
    // section cards below the layer list so expanded controls fit cleanly.
    const int optionsMinH = 380;
    int layersH = std::min(std::max(140, contentH * 44 / 100), std::max(140, contentH - optionsMinH));
    if (!batch && g_doc && ResolveInspectorState() == PsdInspectorState::NoSelection) {
        // Four summary rows should fit without needing a nested scroll area.
        const int overviewReserve = g_imagePreviewSourceNote.find(L"using PSD embedded JPEG thumbnail fallback") != std::wstring::npos
            ? 238 : 192;
        layersH = std::min(layersH, std::max(100, contentH - overviewReserve));
    }
    const int layerListTop = contentTop + 46;
    const int layerListH = std::max(36, layersH - 54);
    setVisible(g_layerFilterButton, !batch);
    setVisible(g_layerViewFilter, false);
    setVisible(g_layerTargetMenu, false);
    g_rightLayersRect = batch ? RECT{} : makeRect(rightX, contentTop, rightX + rightW, contentTop + layersH);
    const int metaTop = contentTop + layersH;
    const int metaH = 0;
    const int statusH = 24;
    const int statusTop = std::max(metaTop + metaH, rightBottom - statusH);
    const int cardOuterPadX = rp;
    const int cardOuterGapY = 6;
    const int cardLeft = rightX + cardOuterPadX;
    const int cardRight = std::max(cardLeft + 80, rightX + rightW - cardOuterPadX);
    const int cardTop = metaTop + metaH + cardOuterGapY;
    const int cardBottom = std::max(cardTop + 40, statusTop - cardOuterGapY);
    const int cardPadX = 0;
    const int cardPadY = 2;
    const int propertiesTop = cardTop + cardPadY;
    const int propertiesBottom = std::max(propertiesTop + 1, cardBottom - cardPadY);
    g_inspectorMetaRect = RECT{};
    g_propertyCardRect = batch ? RECT{} : makeRect(cardLeft, cardTop, cardRight, cardBottom);
    g_propertyCardInnerRect = batch ? RECT{} : makeRect(cardLeft, cardTop, cardRight, cardBottom);
    g_inspectorStatusRect = batch ? RECT{} : makeRect(rightX, statusTop, rightX + rightW, rightBottom);
    g_rightPropertiesRect = batch ? RECT{} : makeRect(rightX, metaTop, rightX + rightW, rightBottom);
    move(g_layerList, rightX + rp, layerListTop, rightW - rp * 2, layerListH, TRUE);
    setVisible(g_layerSearchEdit, !batch);
    setVisible(g_layerList, !batch);
    for (HWND control : {g_textContentLabel, g_textEdit, g_textCancelButton, g_textConfirmButton}) setVisible(control, false);

    // Batch mode lives inside the fixed right inspector dock so the center
    // canvas stays 100% unobstructed. Leave g_topPanelRect/g_batchPanelRect empty.
    constexpr int topH = qiewer::editorshell::kTopPanelHeight;
    (void)topH;
    const bool showTop = false;
    g_topPanelRect = RECT{};

    // Hide every option control first, then expose the active tool's compact set.
    for (HWND hnd : {g_textNameLabel, g_layerNameEdit, g_textFontLabel, g_fontCombo, g_fontSizeLabel,
                     g_fontSizeMinusButton, g_fontSizeEdit, g_fontSizeTrack, g_fontSizePlusButton, g_textColorButton,
                     g_textAlignCombo, g_textAlignLeftButton, g_textAlignCenterButton, g_textAlignRightButton,
                     g_textAutoFitCheck, g_textAutoFitMinLabel, g_textAutoFitMinEdit, g_textAutoFitMinUnitLabel,
                     g_imageNameLabel, g_imageNameEdit, g_imageReplaceLabel, g_imagePathEdit,
                     g_imageChooseButton, g_imageChooseFrameButton, g_imageExportBitmapButton,
                     g_imageBoundaryFreeButton, g_imageBoundaryFrameButton,
                     g_imageFitOpt0Button, g_imageFitOpt1Button, g_imageFitOpt2Button,
                     g_imageFitLabel, g_imageFitCombo, g_imageScaleTrack, g_imageScaleEdit,
                     g_imageTransformStatus, g_imageResetButton, g_imageOffsetXEdit, g_imageOffsetYEdit,
                     g_imageRotationEdit, g_imageRotationTrack, g_imageOffsetXLabel, g_imageOffsetYLabel, g_imageRotationLabel,
                     g_containerXEdit, g_containerYEdit, g_containerWEdit, g_containerHEdit, g_containerRotationEdit, g_containerRotationTrack,
                     g_containerXLabel, g_containerYLabel, g_containerWLabel, g_containerHLabel,
                     g_containerRotationLabel, g_layerAliasLabel, g_containerLockButton,
                     g_clippingIndependentButton, g_clippingLinkedButton, g_clippingCancelButton,
                     g_containerAdjustButton, g_containerRestoreButton, g_batchSearchEdit, g_batchFilterCombo}) {
        if (hnd) setVisible(hnd, false);
    }
    if (!g_propertyScrollBar || !IsWindow(g_propertyScrollBar)) {
        g_propertyScrollBar = CreateWindowExW(0, L"SCROLLBAR", L"", WS_CHILD | SBS_VERT,
            0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_PROPERTY_SCROLL)), GetModuleHandleW(nullptr), nullptr);
        SetWindowSubclass(g_propertyScrollBar, PropertyScrollBarSubclassProc, 1, 0);
        // Layout creates this after the preview's one-time HWND_BOTTOM pass.
        // Keep its painted track and its actual mouse target above that surface.
        SetWindowPos(g_propertyScrollBar, HWND_TOP, 0, 0, 0, 0,
            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOREDRAW);
    }
    const int propW = std::max(80, (cardRight - cardLeft) - cardPadX * 2);
    const int sectionPadX = 10;
    const int sectionInnerW = std::max(60, propW - sectionPadX * 2);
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
    setVisible(g_layerAliasLabel, false);
    setVisible(g_layerAliasEdit, false);
    g_inspectorCardItems.clear();
    g_inspectorUsesSectionCards = false;
    g_propertyCardFontSearchLinkRect = RECT{};

    const PsdInspectorState inspectorState = batch ? PsdInspectorState::NoSelection : ResolveInspectorState();
    g_inspectorState = inspectorState;
    UpdateInspectorMetaStrings(inspectorState);

    const int rowGap = 6;
    const auto addDecor = [&](PsdInspectorItemKind kind, int height, std::wstring text,
                              std::wstring rightText = {}, bool hasIcon = false,
                              qiewer::lucide::Icon icon = qiewer::lucide::Icon::Square,
                              PsdSemanticTone tone = PsdSemanticTone::Neutral,
                              bool hasInlineAction = false, std::wstring inlineActionText = {},
                              int xOffset = 0, int customWidth = -1) {
        const int defaultW = g_inspectorUsesSectionCards ? sectionInnerW : propW;
        const int itemW = customWidth > 0 ? customWidth : defaultW;
        PsdInspectorCardItem item{};
        item.kind = kind;
        item.rect = RECT{xOffset, 0, xOffset + itemW, height};
        item.text = std::move(text);
        item.rightText = std::move(rightText);
        item.icon = icon;
        item.tone = tone;
        item.hasIcon = hasIcon;
        item.hasInlineAction = hasInlineAction;
        item.inlineActionText = std::move(inlineActionText);
        const size_t decorIndex = g_inspectorCardItems.size();
        g_inspectorCardItems.push_back(std::move(item));
        layoutGroups.push_back(PropertyRowGroup{height, {}});
        layoutGroups.back().cells.push_back(PropertyCell{nullptr, static_cast<int>(decorIndex), itemW, 0, height});
    };

    const auto measureTextRowH = [&](const std::wstring& text, int minH, int maxH, int widthPx) -> int {
        if (text.empty()) return minH;
        HDC hdc = GetDC(hwnd);
        if (!hdc) return minH;
        HFONT f = g_uiSmallFont ? g_uiSmallFont : g_uiFont;
        HGDIOBJ oldFont = f ? SelectObject(hdc, f) : nullptr;
        RECT calc{0, 0, std::max(1, px(widthPx)), 0};
        DrawTextW(hdc, text.c_str(), -1, &calc, DT_LEFT | DT_WORDBREAK | DT_CALCRECT);
        if (oldFont) SelectObject(hdc, oldFont);
        ReleaseDC(hwnd, hdc);
        const int logicalH = MulDiv(calc.bottom - calc.top, 96, static_cast<int>(dpi)) + 12;
        return std::clamp(logicalH, minH, maxH);
    };

    const auto addCardHeader = [&](const std::wstring& title, const std::wstring& badge,
                                   qiewer::lucide::Icon icon, PsdSemanticTone tone = PsdSemanticTone::Neutral) {
        addDecor(PsdInspectorItemKind::CardHeader, 24, title, badge, true, icon, tone);
    };
    const auto addSummaryStrip = [&](const std::wstring& text, PsdSemanticTone tone = PsdSemanticTone::Neutral) {
        const int targetW = g_inspectorUsesSectionCards ? sectionInnerW : propW;
        const int h = measureTextRowH(text, 26, 76, targetW - 16);
        addDecor(PsdInspectorItemKind::SummaryStrip, h, text, {}, false, qiewer::lucide::Icon::Square, tone);
    };
    const auto localizePsdReason = [](const std::wstring& raw) -> std::wstring {
        if (raw.empty()) return raw;
        const struct Rule { const wchar_t* eng; const wchar_t* chs; } kRules[] = {
            {L"A dependent layer cannot move.", L"组内有受保护子图层，无法整体移动。"},
            {L"Vector shape layer (vmsk/vogk) geometry reshaping is not modeled", L"矢量形状图层暂不支持直接几何改写，请仅修改文字或普通图片图层。"},
            {L"Multiple Smart Object instances share the same embedded source", L"多个智能对象实例共享同一源图"},
            {L"Smart Object uses rotation, skew, perspective, or flip", L"含旋转、倾斜、透视或翻转变换"},
            {L"Smart Object has an active warp transform", L"含弯曲变形效果"},
            {L"Smart Object transform quad is unavailable", L"缺少置入变换数据"},
            {L"Not an embedded Smart Object", L"非内嵌智能对象"},
            {L"Replace the Smart Object source before transforming its content", L"请先替换智能对象源图，再调整内部构图。"},
            {L"Layer is fully locked", L"图层已完全锁定。"},
            {L"Group position is locked", L"图层组位置已锁定。"},
            {L"Layer position is locked", L"图层位置已锁定。"},
            {L"Layer content is locked", L"图层内容已锁定。"},
            {L"Layer transparency is locked", L"图层透明度已锁定。"},
            {L"Hidden layers cannot be visually edited", L"隐藏图层暂不支持编辑画面。"},
            {L"Non-RGB color mode", L"当前文档为非 RGB 色彩模式，仅支持改名。"},
            {L"16-bit RGB", L"16 位 RGB 仅支持预览和导出扁平图，保存 PSD 需 8 位 RGB。"},
            {L"Negative layer count", L"含合并透明通道，仅支持预览与导出 PNG/JPG。"},
            {L"unmodeled complex effects", L"含复杂图层效果（阴影/发光/斜面等），仅支持预览与导出。"},
            {L"unverified blend mode", L"使用未验证的混合模式或高级混合选项，请在 PS 中保存。"},
            {L"This layer requires native structure editing", L"该图层结构较复杂，请在 Photoshop 中编辑。"},
            {L"This text layout requires Photoshop", L"该文字排版（竖排/路径/变形等）请在 Photoshop 中编辑。"},
            {L"Import content before transforming this layer", L"请先导入图片后再调整位置或大小。"},
            {L"Import requires an unmasked normal layer outside groups", L"仅支持向组外无蒙版的普通空图层导入图片。"},
            {L"Import requires a visible, unlocked layer", L"仅支持向可见且未锁定的空图层导入图片。"},
            {L"Layer grouping or clipping relationships are malformed", L"图层分组或剪贴关系异常，暂不支持修改。"},
            {L"Text cannot be moved safely", L"该文字图层暂不支持安全移动。"},
            {L"Unsupported TySh version", L"不支持的文字元数据版本。"},
            {L"Text transform record is missing", L"缺少文字变换信息。"},
            {L"The layer has no dependent layers to move", L"该图层没有可联动的子图层。"},
            {L"Structural group marker cannot be edited", L"结构标记不可编辑。"},
            {L"Unsupported layer operation", L"当前图层不支持该操作。"},
            {L"A shared Smart Object instance cannot accept the source update", L"共享智能对象的某个实例无法接收此次替换。"},
        };
        std::wstring prefix;
        std::wstring body = raw;
        const std::wstring prefixes[] = {L"移动受限：", L"缩放受限：", L"仅限框内裁切："};
        for (const auto& pf : prefixes) {
            if (body.rfind(pf, 0) == 0) { prefix = pf; body = body.substr(pf.size()); break; }
        }
        std::wstring matched;
        for (const auto& r : kRules) {
            if (body.find(r.eng) != std::wstring::npos) {
                if (!matched.empty()) matched += L" ";
                matched += r.chs;
                if (std::wstring_view(r.eng) == L"A dependent layer cannot move.") continue;
                break;
            }
        }
        if (!matched.empty()) return prefix + matched;
        // Strip accidental trailing punctuation-only English hints if still pure ASCII.
        bool hasAsciiLetters = false, hasCjk = false;
        for (wchar_t ch : body) {
            if ((ch >= L'a' && ch <= L'z') || (ch >= L'A' && ch <= L'Z')) hasAsciiLetters = true;
            if (ch >= 0x4E00 && ch <= 0x9FFF) hasCjk = true;
        }
        if (hasAsciiLetters && !hasCjk) return prefix + L"该图层暂不支持此操作，请在 Photoshop 中编辑。";
        return raw;
    };
    const auto addSemanticPill = [&](const std::wstring& rawText, PsdSemanticTone tone,
                                     bool withSearchAction = false) {
        const std::wstring text = localizePsdReason(rawText);
        const int targetW = g_inspectorUsesSectionCards ? sectionInnerW : propW;
        const int extraW = withSearchAction ? 66 : 0;
        const int h = measureTextRowH(text, 26, 84, std::max(60, targetW - 20 - extraW));
        addDecor(PsdInspectorItemKind::SemanticPill, h, text, {}, false, qiewer::lucide::Icon::Square,
                 tone, withSearchAction, withSearchAction ? L"搜索字体" : L"");
    };
    const auto addHint = [&](const std::wstring& rawText) {
        const std::wstring text = localizePsdReason(rawText);
        const int targetW = g_inspectorUsesSectionCards ? sectionInnerW : propW;
        const int h = measureTextRowH(text, 18, 48, targetW);
        addDecor(PsdInspectorItemKind::HintText, h, text);
    };
    const auto addFieldCaption = [&](const std::wstring& leftText, const std::wstring& rightText = {}) {
        addDecor(PsdInspectorItemKind::FieldCaption, 16, leftText, rightText);
    };
    const auto addOverviewRow = [&](const std::wstring& label, const std::wstring& value) {
        addDecor(PsdInspectorItemKind::OverviewRow, 22, label, value);
    };
    const auto inlineParamRow = [&](const wchar_t* label, HWND trackbar, HWND valueEdit,
                                    int labelW = 42, int valueW = 54, int height = 28) {
        PropertyRowGroup grp{height, {}};
        const int gap = 6;
        const int lw = std::min(labelW, std::max(28, propW / 3));
        const int vw = std::min(valueW, std::max(38, propW / 3));
        const int trackX = lw + gap;
        const int trackW = std::max(32, propW - trackX - gap - vw);
        PsdInspectorCardItem lbl{};
        lbl.kind = PsdInspectorItemKind::ParamLabel;
        lbl.rect = RECT{0, 0, lw, height};
        lbl.text = label;
        const size_t lblIdx = g_inspectorCardItems.size();
        g_inspectorCardItems.push_back(std::move(lbl));
        grp.cells.push_back(PropertyCell{nullptr, static_cast<int>(lblIdx), lw, 0, height});
        const int ctrlH = 24;
        const int ctrlY = (height - ctrlH) / 2;
        if (trackbar) {
            propertyRows.emplace_back(trackbar, ctrlH);
            grp.cells.push_back(PropertyCell{trackbar, trackX, trackW, ctrlY, ctrlH});
        }
        if (valueEdit) {
            propertyRows.emplace_back(valueEdit, ctrlH);
            grp.cells.push_back(PropertyCell{valueEdit, trackX + trackW + gap,
                                             std::max(36, propW - trackX - trackW - gap), ctrlY, ctrlH});
        }
        layoutGroups.push_back(std::move(grp));
    };

    const auto addClippingSegmentRow = [&]() {
        if (!CurrentSelectionHasClippingChildren()) return;
        addFieldCaption(L"剪贴移动方式");
        const int targetW = g_inspectorUsesSectionCards ? sectionInnerW : propW;
        const int cancelW = 46;
        const int gap = 6;
        const int trayW = std::max(96, targetW - cancelW - gap);
        const int segW = std::max(40, (trayW - 6) / 2);
        PropertyRowGroup grp{28, {}};
        PsdInspectorCardItem tray{};
        tray.kind = PsdInspectorItemKind::SegmentTray;
        tray.rect = RECT{0, 0, trayW, 28};
        const size_t trayIdx = g_inspectorCardItems.size();
        g_inspectorCardItems.push_back(std::move(tray));
        grp.cells.push_back(PropertyCell{nullptr, static_cast<int>(trayIdx), trayW, 0, 28});
        if (g_clippingIndependentButton) {
            propertyRows.emplace_back(g_clippingIndependentButton, 24);
            grp.cells.push_back(PropertyCell{g_clippingIndependentButton, 2, segW, 2, 24});
        }
        if (g_clippingLinkedButton) {
            propertyRows.emplace_back(g_clippingLinkedButton, 24);
            grp.cells.push_back(PropertyCell{g_clippingLinkedButton, 2 + segW + 2, trayW - 4 - segW - 2, 2, 24});
        }
        if (g_clippingCancelButton) {
            propertyRows.emplace_back(g_clippingCancelButton, 28);
            grp.cells.push_back(PropertyCell{g_clippingCancelButton, trayW + gap, cancelW, 0, 28});
        }
        layoutGroups.push_back(std::move(grp));
    };

    // SectionCard tracking: each card collects its child row groups, and is
    // rendered as an independent white rounded card with clean spacing between
    // content and geometry panels.
    const auto beginSectionCard = [&](const std::wstring& title, const std::wstring& rightText,
                                      qiewer::lucide::Icon icon, PsdSemanticTone tone = PsdSemanticTone::Neutral) -> size_t {
        g_inspectorUsesSectionCards = true;
        PsdInspectorCardItem card{};
        card.kind = PsdInspectorItemKind::SectionCard;
        card.rect = RECT{0, 0, propW, 30};
        card.text = title;
        card.rightText = rightText;
        card.icon = icon;
        card.tone = tone;
        card.hasIcon = true;
        const size_t cardIdx = g_inspectorCardItems.size();
        g_inspectorCardItems.push_back(std::move(card));
        // Reserve top padding for card header title inside the card frame.
        layoutGroups.push_back(PropertyRowGroup{28, {}});
        layoutGroups.back().cells.push_back(PropertyCell{nullptr, static_cast<int>(cardIdx), propW, 0, 28});
        return layoutGroups.size();
    };
    const auto endSectionCard = [&](size_t startGroupIdx, size_t cardItemIdx) {
        int cardH = 28;
        for (size_t gi = startGroupIdx; gi < layoutGroups.size(); ++gi) {
            cardH += rowGap + layoutGroups[gi].height;
            // Indent cells inside the section card horizontally.
            for (auto& cell : layoutGroups[gi].cells) {
                if (!cell.control) {
                    const size_t idx = static_cast<size_t>(cell.xOffset);
                    if (idx < g_inspectorCardItems.size()) {
                        auto& it = g_inspectorCardItems[idx];
                        const int curW = static_cast<int>(it.rect.right - it.rect.left);
                        const int newW = std::min(curW, sectionInnerW);
                        it.rect.left += sectionPadX;
                        it.rect.right = it.rect.left + newW;
                    }
                } else {
                    const int maxRight = sectionPadX + sectionInnerW;
                    cell.xOffset += sectionPadX;
                    if (cell.xOffset + cell.width > maxRight) {
                        cell.width = std::max(22, maxRight - cell.xOffset);
                    }
                }
            }
        }
        cardH += 10; // bottom inner padding
        if (cardItemIdx < g_inspectorCardItems.size() && startGroupIdx > 0) {
            layoutGroups[startGroupIdx - 1].cells[0].height = cardH;
            g_inspectorCardItems[cardItemIdx].rect.bottom = cardH;
        }
        // Extra bottom breathing room before next section card.
        layoutGroups.push_back(PropertyRowGroup{10, {}});
    };
    const auto addGeometryXY = [&](int labelW = 16) {
        const int targetW = g_inspectorUsesSectionCards ? sectionInnerW : propW;
        PropertyRowGroup grp{26, {}};
        const int colGap = 8;
        const int innerGap = 4;
        const int colW = std::max(56, (targetW - colGap) / 2);
        const int lw = std::min(labelW, std::max(14, colW / 3));
        const int fw = std::max(28, colW - lw - innerGap);
        if (g_containerXLabel) { propertyRows.emplace_back(g_containerXLabel, 26); grp.cells.push_back({g_containerXLabel, 0, lw, 4, 20}); }
        if (g_containerXEdit) { propertyRows.emplace_back(g_containerXEdit, 26); grp.cells.push_back({g_containerXEdit, lw + innerGap, fw, 0, 26}); }
        const int x2 = colW + colGap;
        if (g_containerYLabel) { propertyRows.emplace_back(g_containerYLabel, 26); grp.cells.push_back({g_containerYLabel, x2, lw, 4, 20}); }
        if (g_containerYEdit) { propertyRows.emplace_back(g_containerYEdit, 26); grp.cells.push_back({g_containerYEdit, x2 + lw + innerGap, std::max(28, targetW - x2 - lw - innerGap), 0, 26}); }
        layoutGroups.push_back(std::move(grp));
    };
    const auto addGeometryWH = [&](int labelW = 16, bool withLockIcon = true) {
        const int targetW = g_inspectorUsesSectionCards ? sectionInnerW : propW;
        if (!withLockIcon || !g_containerLockButton) {
            PropertyRowGroup grp{26, {}};
            const int colGap = 8;
            const int innerGap = 4;
            const int colW = std::max(56, (targetW - colGap) / 2);
            const int lw = std::min(labelW, std::max(14, colW / 3));
            const int fw = std::max(28, colW - lw - innerGap);
            if (g_containerWLabel) { propertyRows.emplace_back(g_containerWLabel, 26); grp.cells.push_back({g_containerWLabel, 0, lw, 4, 20}); }
            if (g_containerWEdit) { propertyRows.emplace_back(g_containerWEdit, 26); grp.cells.push_back({g_containerWEdit, lw + innerGap, fw, 0, 26}); }
            const int x2 = colW + colGap;
            if (g_containerHLabel) { propertyRows.emplace_back(g_containerHLabel, 26); grp.cells.push_back({g_containerHLabel, x2, lw, 4, 20}); }
            if (g_containerHEdit) { propertyRows.emplace_back(g_containerHEdit, 26); grp.cells.push_back({g_containerHEdit, x2 + lw + innerGap, std::max(28, targetW - x2 - lw - innerGap), 0, 26}); }
            layoutGroups.push_back(std::move(grp));
            return;
        }
        PropertyRowGroup grp{26, {}};
        const int lockW = 24;
        const int gap = 4;
        const int colW = std::max(50, (targetW - lockW - gap * 2) / 2);
        const int lw = std::min(labelW, std::max(14, colW / 3));
        const int fw = std::max(24, colW - lw - gap);
        if (g_containerWLabel) { propertyRows.emplace_back(g_containerWLabel, 26); grp.cells.push_back({g_containerWLabel, 0, lw, 4, 20}); }
        if (g_containerWEdit) { propertyRows.emplace_back(g_containerWEdit, 26); grp.cells.push_back({g_containerWEdit, lw + gap, fw, 0, 26}); }
        const int lockX = colW + gap;
        propertyRows.emplace_back(g_containerLockButton, 24);
        grp.cells.push_back({g_containerLockButton, lockX, lockW, 1, 24});
        const int x2 = lockX + lockW + gap;
        if (g_containerHLabel) { propertyRows.emplace_back(g_containerHLabel, 26); grp.cells.push_back({g_containerHLabel, x2, lw, 4, 20}); }
        if (g_containerHEdit) { propertyRows.emplace_back(g_containerHEdit, 26); grp.cells.push_back({g_containerHEdit, x2 + lw + gap, std::max(24, targetW - x2 - lw - gap), 0, 26}); }
        layoutGroups.push_back(std::move(grp));
    };
    const auto addSectionInlineParamRow = [&](const wchar_t* label, HWND trackbar, HWND valueEdit,
                                              int labelW = 34, int valueW = 50, int height = 26) {
        const int targetW = g_inspectorUsesSectionCards ? sectionInnerW : propW;
        PropertyRowGroup grp{height, {}};
        const int gap = 6;
        const int lw = std::min(labelW, std::max(26, targetW / 3));
        const int vw = std::min(valueW, std::max(38, targetW / 3));
        const int trackX = lw + gap;
        const int trackW = std::max(30, targetW - trackX - gap - vw);
        PsdInspectorCardItem lbl{};
        lbl.kind = PsdInspectorItemKind::ParamLabel;
        lbl.rect = RECT{0, 0, lw, height};
        lbl.text = label;
        const size_t lblIdx = g_inspectorCardItems.size();
        g_inspectorCardItems.push_back(std::move(lbl));
        grp.cells.push_back(PropertyCell{nullptr, static_cast<int>(lblIdx), lw, 0, height});
        const int ctrlH = 24;
        const int ctrlY = (height - ctrlH) / 2;
        if (trackbar) {
            propertyRows.emplace_back(trackbar, ctrlH);
            grp.cells.push_back(PropertyCell{trackbar, trackX, trackW, ctrlY, ctrlH});
        }
        if (valueEdit) {
            propertyRows.emplace_back(valueEdit, ctrlH);
            grp.cells.push_back(PropertyCell{valueEdit, trackX + trackW + gap,
                                             std::max(36, targetW - trackX - trackW - gap), ctrlY, ctrlH});
        }
        layoutGroups.push_back(std::move(grp));
    };
    const auto addSectionRow = [&](HWND control, int height = 26) {
        if (!control) return;
        const int targetW = g_inspectorUsesSectionCards ? sectionInnerW : propW;
        propertyRows.emplace_back(control, height);
        layoutGroups.push_back(PropertyRowGroup{height, {PropertyCell{control, 0, targetW, 0, height}}});
    };
    const auto addReplaceButtonsRow = [&](bool showDirect, const wchar_t* frameLabel, bool showExportIcon) {
        const int targetW = g_inspectorUsesSectionCards ? sectionInnerW : propW;
        const int gap = 6;
        const int exportW = (showExportIcon && g_imageExportBitmapButton) ? 30 : 0;
        const int availW = std::max(80, targetW - (exportW > 0 ? exportW + gap : 0));
        PropertyRowGroup grp{30, {}};
        if (showDirect && g_imageChooseButton && g_imageChooseFrameButton) {
            if (GetWindowTextString(g_imageChooseButton) != L"直接替换")
                SetWindowTextW(g_imageChooseButton, L"直接替换");
            if (GetWindowTextString(g_imageChooseFrameButton) != frameLabel)
                SetWindowTextW(g_imageChooseFrameButton, frameLabel);
            const int halfW = std::max(44, (availW - gap) / 2);
            propertyRows.emplace_back(g_imageChooseButton, 30);
            grp.cells.push_back({g_imageChooseButton, 0, halfW, 0, 30});
            propertyRows.emplace_back(g_imageChooseFrameButton, 30);
            grp.cells.push_back({g_imageChooseFrameButton, halfW + gap, std::max(44, availW - halfW - gap), 0, 30});
        } else if (g_imageChooseFrameButton) {
            if (GetWindowTextString(g_imageChooseFrameButton) != frameLabel)
                SetWindowTextW(g_imageChooseFrameButton, frameLabel);
            propertyRows.emplace_back(g_imageChooseFrameButton, 30);
            grp.cells.push_back({g_imageChooseFrameButton, 0, availW, 0, 30});
        }
        if (exportW > 0 && g_imageExportBitmapButton) {
            propertyRows.emplace_back(g_imageExportBitmapButton, 30);
            grp.cells.push_back({g_imageExportBitmapButton, availW + gap, exportW, 0, 30});
        }
        layoutGroups.push_back(std::move(grp));
    };
    const auto addLabeledSegment2 = [&](const wchar_t* label, HWND b0, const wchar_t* t0, HWND b1, const wchar_t* t1) {
        if (!b0 || !b1) return;
        const int targetW = g_inspectorUsesSectionCards ? sectionInnerW : propW;
        if (GetWindowTextString(b0) != t0) SetWindowTextW(b0, t0);
        if (GetWindowTextString(b1) != t1) SetWindowTextW(b1, t1);
        const int lw = 32;
        const int gap = 6;
        const int trayX = lw + gap;
        const int trayW = std::max(84, targetW - trayX);
        const int segW = std::max(36, (trayW - 6) / 2);
        PropertyRowGroup grp{28, {}};
        PsdInspectorCardItem lbl{};
        lbl.kind = PsdInspectorItemKind::ParamLabel;
        lbl.rect = RECT{0, 0, lw, 28};
        lbl.text = label;
        const size_t lblIdx = g_inspectorCardItems.size();
        g_inspectorCardItems.push_back(std::move(lbl));
        grp.cells.push_back({nullptr, static_cast<int>(lblIdx), lw, 0, 28});
        PsdInspectorCardItem tray{};
        tray.kind = PsdInspectorItemKind::SegmentTray;
        tray.rect = RECT{trayX, 0, trayX + trayW, 28};
        const size_t trayIdx = g_inspectorCardItems.size();
        g_inspectorCardItems.push_back(std::move(tray));
        grp.cells.push_back({nullptr, static_cast<int>(trayIdx), trayW, 0, 28});
        propertyRows.emplace_back(b0, 24);
        grp.cells.push_back({b0, trayX + 2, segW, 2, 24});
        propertyRows.emplace_back(b1, 24);
        grp.cells.push_back({b1, trayX + 2 + segW + 2, std::max(36, trayW - 4 - segW - 2), 2, 24});
        layoutGroups.push_back(std::move(grp));
    };
    const auto addLabeledSegment3 = [&](const wchar_t* label, HWND b0, const wchar_t* t0,
                                        HWND b1, const wchar_t* t1, HWND b2, const wchar_t* t2) {
        if (!b0 || !b1 || !b2) return;
        const int targetW = g_inspectorUsesSectionCards ? sectionInnerW : propW;
        if (GetWindowTextString(b0) != t0) SetWindowTextW(b0, t0);
        if (GetWindowTextString(b1) != t1) SetWindowTextW(b1, t1);
        if (GetWindowTextString(b2) != t2) SetWindowTextW(b2, t2);
        const int lw = 32;
        const int gap = 6;
        const int trayX = lw + gap;
        const int trayW = std::max(96, targetW - trayX);
        const int segGap = 2;
        const int segW = std::max(28, (trayW - 4 - segGap * 2) / 3);
        PropertyRowGroup grp{28, {}};
        PsdInspectorCardItem lbl{};
        lbl.kind = PsdInspectorItemKind::ParamLabel;
        lbl.rect = RECT{0, 0, lw, 28};
        lbl.text = label;
        const size_t lblIdx = g_inspectorCardItems.size();
        g_inspectorCardItems.push_back(std::move(lbl));
        grp.cells.push_back({nullptr, static_cast<int>(lblIdx), lw, 0, 28});
        PsdInspectorCardItem tray{};
        tray.kind = PsdInspectorItemKind::SegmentTray;
        tray.rect = RECT{trayX, 0, trayX + trayW, 28};
        const size_t trayIdx = g_inspectorCardItems.size();
        g_inspectorCardItems.push_back(std::move(tray));
        grp.cells.push_back({nullptr, static_cast<int>(trayIdx), trayW, 0, 28});
        propertyRows.emplace_back(b0, 24);
        grp.cells.push_back({b0, trayX + 2, segW, 2, 24});
        propertyRows.emplace_back(b1, 24);
        grp.cells.push_back({b1, trayX + 2 + segW + segGap, segW, 2, 24});
        propertyRows.emplace_back(b2, 24);
        grp.cells.push_back({b2, trayX + 2 + (segW + segGap) * 2, std::max(28, trayW - 4 - (segW + segGap) * 2), 2, 24});
        layoutGroups.push_back(std::move(grp));
    };
    const bool showEmbeddedHint =
        !batch && g_imagePreviewSourceNote.find(L"using PSD embedded JPEG thumbnail fallback") != std::wstring::npos;

    if (!batch) {
        switch (inspectorState) {
            case PsdInspectorState::NoSelection: {
                const size_t c1Card = g_inspectorCardItems.size();
                const size_t c1Start = beginSectionCard(g_doc ? L"文档概览" : L"未打开文档",
                              g_doc ? L"只读摘要" : L"", qiewer::lucide::Icon::Image);
                if (showEmbeddedHint) addSectionRow(g_imagePreviewHint, 40);
                if (g_doc) {
                    const PsdHeader hdr{g_docHeaderVersion, g_docHeaderDepth, g_docHeaderColorMode};
                    const size_t editableCount = static_cast<size_t>(std::count_if(
                        g_allUnifiedLayers.begin(), g_allUnifiedLayers.end(),
                        [](const UnifiedLayerRef& r) { return r.kind != UnifiedLayerKind::Other; }));
                    addOverviewRow(L"格式 / 位深 / 色彩", g_hasDocHeader ? HeaderDescription(hdr) : L"PSD");
                    addOverviewRow(L"画布尺寸", std::to_wstring(g_doc->documentWidth()) +
                        L" × " + std::to_wstring(g_doc->documentHeight()) + L" px");
                    addOverviewRow(L"图层总数 / 可编辑", std::to_wstring(g_allUnifiedLayers.size()) +
                        L" / " + std::to_wstring(editableCount));
                    addOverviewRow(L"当前缩放", std::to_wstring(static_cast<int>(std::lround(g_canvasZoom * 100.0))) + L"%");
                } else {
                    addHint(L"把 PSD / PSB 文件拖入窗口即可开始编辑。");
                }
                endSectionCard(c1Start, c1Card);
                break;
            }
            case PsdInspectorState::TextLayer: {
                const bool overflow = g_doc && g_selectedLayer >= 0 &&
                    static_cast<size_t>(g_selectedLayer) < g_doc->layerCount() &&
                    CachedTextOverflowBounds(static_cast<size_t>(g_selectedLayer)).has_value();
                const bool dirtyText = g_doc && g_selectedLayer >= 0 &&
                    static_cast<size_t>(g_selectedLayer) < g_doc->layerCount() &&
                    g_doc->info(static_cast<size_t>(g_selectedLayer)).dirty;
                const size_t c1Card = g_inspectorCardItems.size();
                const size_t c1Start = beginSectionCard(L"文字内容", overflow ? L"超出原框" : L"",
                              qiewer::lucide::Icon::Type,
                              overflow ? PsdSemanticTone::Error : PsdSemanticTone::Neutral);
                if (showEmbeddedHint) addSectionRow(g_imagePreviewHint, 40);
                addClippingSegmentRow();
                {
                    int textEditH = 50;
                    bool showVScroll = false;
                    if (g_textEdit && IsWindow(g_textEdit)) {
                        const std::wstring rawText = GetWindowTextString(g_textEdit);
                        HDC hdc = GetDC(hwnd);
                        int lineHLogical = 18;
                        int wrappedLines = 1;
                        if (hdc) {
                            HFONT f = g_uiFont ? g_uiFont : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
                            HGDIOBJ oldF = SelectObject(hdc, f);
                            TEXTMETRICW tm{};
                            if (GetTextMetricsW(hdc, &tm) && tm.tmHeight > 0) {
                                lineHLogical = std::max(14, MulDiv(tm.tmHeight, 96, static_cast<int>(dpi)));
                            }
                            if (!rawText.empty()) {
                                const std::wstring measureStr = (rawText.back() == L'\n') ? (rawText + L" ") : rawText;
                                const int innerTextW = std::max(40, px(sectionInnerW - 18));
                                RECT calc{0, 0, innerTextW, 0};
                                DrawTextW(hdc, measureStr.c_str(), -1, &calc,
                                    DT_LEFT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX | DT_CALCRECT);
                                const int totalHLogical = MulDiv(std::max(1L, calc.bottom - calc.top), 96, static_cast<int>(dpi));
                                wrappedLines = std::max(1, (totalHLogical + lineHLogical - 2) / lineHLogical);
                            }
                            if (oldF) SelectObject(hdc, oldF);
                            ReleaseDC(hwnd, hdc);
                        }
                        showVScroll = wrappedLines > 5;
                        const int displayLines = std::clamp(wrappedLines, 2, 5);
                        textEditH = displayLines * lineHLogical + 16;
                        ShowScrollBar(g_textEdit, SB_VERT, showVScroll ? TRUE : FALSE);
                    }
                    addSectionRow(g_textEdit, textEditH);
                }
                addSectionRow(g_fontCombo, 26);
                addSectionInlineParamRow(L"字号", g_fontSizeTrack, g_fontSizeEdit, 34, 50, 26);
                if (g_doc && g_selectedLayer >= 0 &&
                    static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
                    const auto& tli = g_doc->info(static_cast<size_t>(g_selectedLayer));
                    if (tli.paragraphText && tli.hasTextBox && g_textAutoFitCheck) {
                        PropertyRowGroup afGrp{26, {}};
                        const int chkW = 104;
                        propertyRows.emplace_back(g_textAutoFitCheck, 24);
                        afGrp.cells.push_back({g_textAutoFitCheck, 0, chkW, 1, 24});
                        if (tli.autoFitEnabled) {
                            const int lblW = 28;
                            const int editW = 46;
                            const int unitW = 18;
                            const int lx = chkW + 4;
                            const int ex = lx + lblW + 2;
                            const int ux = ex + editW + 4;
                            if (g_textAutoFitMinLabel) { propertyRows.emplace_back(g_textAutoFitMinLabel, 22); afGrp.cells.push_back({g_textAutoFitMinLabel, lx, lblW, 4, 20}); }
                            if (g_textAutoFitMinEdit) { propertyRows.emplace_back(g_textAutoFitMinEdit, 24); afGrp.cells.push_back({g_textAutoFitMinEdit, ex, editW, 1, 24}); }
                            if (g_textAutoFitMinUnitLabel) { propertyRows.emplace_back(g_textAutoFitMinUnitLabel, 22); afGrp.cells.push_back({g_textAutoFitMinUnitLabel, ux, unitW, 4, 20}); }
                        }
                        layoutGroups.push_back(std::move(afGrp));
                    }
                }
                {
                    PropertyRowGroup grp{28, {}};
                    const int gap = 8;
                    const int colorW = std::max(72, (sectionInnerW - gap) * 44 / 100);
                    const int alignX = colorW + gap;
                    const int alignW = std::max(84, sectionInnerW - alignX);
                    if (g_textColorButton) {
                        propertyRows.emplace_back(g_textColorButton, 28);
                        grp.cells.push_back({g_textColorButton, 0, colorW, 0, 28});
                    }
                    PsdInspectorCardItem tray{};
                    tray.kind = PsdInspectorItemKind::SegmentTray;
                    tray.rect = RECT{alignX, 0, alignX + alignW, 28};
                    const size_t trayIdx = g_inspectorCardItems.size();
                    g_inspectorCardItems.push_back(std::move(tray));
                    grp.cells.push_back(PropertyCell{nullptr, static_cast<int>(trayIdx), alignW, 0, 28});
                    const int segGap = 2;
                    const int segW = std::max(22, (alignW - 4 - segGap * 2) / 3);
                    if (g_textAlignLeftButton) {
                        propertyRows.emplace_back(g_textAlignLeftButton, 24);
                        grp.cells.push_back({g_textAlignLeftButton, alignX + 2, segW, 2, 24});
                    }
                    if (g_textAlignCenterButton) {
                        propertyRows.emplace_back(g_textAlignCenterButton, 24);
                        grp.cells.push_back({g_textAlignCenterButton, alignX + 2 + segW + segGap, segW, 2, 24});
                    }
                    if (g_textAlignRightButton) {
                        propertyRows.emplace_back(g_textAlignRightButton, 24);
                        grp.cells.push_back({g_textAlignRightButton, alignX + 2 + (segW + segGap) * 2,
                                             std::max(22, alignW - 4 - (segW + segGap) * 2), 2, 24});
                    }
                    layoutGroups.push_back(std::move(grp));
                }
                {
                    const std::wstring fontMsg = GetWindowTextString(g_fontStatus);
                    const bool needsSearch = !g_fontSearchName.empty() &&
                        (fontMsg.find(L"未在 Windows 确认") != std::wstring::npos ||
                         fontMsg.find(L"缺 ") != std::wstring::npos ||
                         fontMsg.find(L"无法创建") != std::wstring::npos);
                    const PsdSemanticTone fontTone = ClassifyFontStatusTone(fontMsg, needsSearch);
                    if (!fontMsg.empty() && fontMsg != L"字体：—" && fontTone != PsdSemanticTone::Success)
                        addSemanticPill(fontMsg, fontTone, needsSearch);
                }
                endSectionCard(c1Start, c1Card);

                const size_t c2Card = g_inspectorCardItems.size();
                const size_t c2Start = beginSectionCard(L"位置与尺寸", L"px", qiewer::lucide::Icon::Maximize);
                addGeometryXY(16);
                addGeometryWH(16, true);
                addSectionInlineParamRow(L"旋转", g_containerRotationTrack, g_containerRotationEdit, 34, 50, 26);
                endSectionCard(c2Start, c2Card);

                if (dirtyText && g_imageResetButton) row(g_imageResetButton, 24);
                // Keep transaction actions last so scrolling to bottom always reveals Confirm/Cancel.
                pairControlsRow(g_textCancelButton, g_textConfirmButton, 30, 42);
                break;
            }
            case PsdInspectorState::PixelContainer: {
                const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                const bool replaced = ii.sourceImage != nullptr || ii.containerMode == ContainerMode::Removed;
                const bool freeMode = ii.containerMode == ContainerMode::Removed;
                const size_t c1Card = g_inspectorCardItems.size();
                const size_t c1Start = beginSectionCard(L"图片内容", ii.clipping != 0 ? L"剪贴层" : L"",
                              qiewer::lucide::Icon::Image);
                if (showEmbeddedHint) addSectionRow(g_imagePreviewHint, 40);
                addClippingSegmentRow();
                addReplaceButtonsRow(!ii.smartObject, L"框内替换", true);
                if (replaced) {
                    addLabeledSegment2(L"边界",
                        g_imageBoundaryFreeButton, L"整图显示",
                        g_imageBoundaryFrameButton, L"框内裁切");
                    if (freeMode) {
                        addLabeledSegment3(L"适配",
                            g_imageFitOpt0Button, L"贴合原大小",
                            g_imageFitOpt1Button, L"铺满",
                            g_imageFitOpt2Button, L"1:1");
                    } else {
                        addLabeledSegment3(L"适配",
                            g_imageFitOpt0Button, L"铺满框内",
                            g_imageFitOpt1Button, L"完整放入",
                            g_imageFitOpt2Button, L"拉伸");
                        addSectionInlineParamRow(L"缩放", g_imageScaleTrack, g_imageScaleEdit, 34, 50, 26);
                        if (g_containerAdjustButton) addSectionRow(g_containerAdjustButton, 26);
                    }
                    if (ii.hasVectorMask && freeMode) {
                        addSemanticPill(L"矢量蒙版范围保持不变，超出部分仍会被裁切", PsdSemanticTone::Warning);
                    }
                }
                {
                    UnifiedLayerRef capRef{UnifiedLayerKind::Image, static_cast<size_t>(g_selectedImageLayer), ii.stackIndex, 0, false};
                    const auto cap = DescribePsdLayerCapabilities(*g_doc, capRef);
                    if (!cap.canCommitEdit && !cap.reason.empty()) {
                        addSemanticPill(cap.reason, PsdSemanticTone::Warning);
                    }
                }
                endSectionCard(c1Start, c1Card);

                const size_t c2Card = g_inspectorCardItems.size();
                const size_t c2Start = beginSectionCard(L"位置与尺寸", L"px", qiewer::lucide::Icon::Maximize);
                addGeometryXY(16);
                addGeometryWH(16, true);
                addSectionInlineParamRow(L"旋转", g_containerRotationTrack, g_containerRotationEdit, 34, 50, 26);
                endSectionCard(c2Start, c2Card);

                if (ii.dirty && g_imageResetButton) row(g_imageResetButton, 24);
                break;
            }
            case PsdInspectorState::ImageContentAdjust: {
                addDecor(PsdInspectorItemKind::SubBanner, 28,
                         L"框内构图调整 · Esc / Enter 退出", {}, true,
                         qiewer::lucide::Icon::SlidersHorizontal, PsdSemanticTone::Warning);
                const size_t c1Card = g_inspectorCardItems.size();
                const size_t c1Start = beginSectionCard(L"框内构图", L"微调中", qiewer::lucide::Icon::Image);
                addLabeledSegment3(L"适配",
                    g_imageFitOpt0Button, L"铺满框内",
                    g_imageFitOpt1Button, L"完整放入",
                    g_imageFitOpt2Button, L"拉伸");
                addSectionInlineParamRow(L"缩放", g_imageScaleTrack, g_imageScaleEdit, 34, 50, 26);
                {
                    PropertyRowGroup grp{26, {}};
                    const int colGap = 8, innerGap = 4;
                    const int colW = std::max(56, (sectionInnerW - colGap) / 2);
                    const int lw = std::min(36, std::max(24, colW / 2));
                    const int fw = std::max(24, colW - lw - innerGap);
                    if (g_imageOffsetXLabel) { propertyRows.emplace_back(g_imageOffsetXLabel, 26); grp.cells.push_back({g_imageOffsetXLabel, 0, lw, 4, 20}); }
                    if (g_imageOffsetXEdit) { propertyRows.emplace_back(g_imageOffsetXEdit, 26); grp.cells.push_back({g_imageOffsetXEdit, lw + innerGap, fw, 0, 26}); }
                    const int x2 = colW + colGap;
                    if (g_imageOffsetYLabel) { propertyRows.emplace_back(g_imageOffsetYLabel, 26); grp.cells.push_back({g_imageOffsetYLabel, x2, lw, 4, 20}); }
                    if (g_imageOffsetYEdit) { propertyRows.emplace_back(g_imageOffsetYEdit, 26); grp.cells.push_back({g_imageOffsetYEdit, x2 + lw + innerGap, std::max(24, sectionInnerW - x2 - lw - innerGap), 0, 26}); }
                    layoutGroups.push_back(std::move(grp));
                }
                addSectionInlineParamRow(L"旋转", g_imageRotationTrack, g_imageRotationEdit, 34, 50, 26);
                addHint(L"拖动或方向键移动框内画面；滚轮仍只缩放画布。");
                if (g_containerAdjustButton) addSectionRow(g_containerAdjustButton, 28);
                endSectionCard(c1Start, c1Card);
                if (g_imageResetButton) row(g_imageResetButton, 24);
                break;
            }
            case PsdInspectorState::SmartObject: {
                const size_t smIdx = static_cast<size_t>(g_selectedImageLayer);
                const auto& ii = g_doc->imageInfo(smIdx);
                std::string freeBlockReason;
                const bool canFreeSmart = g_doc->canRewriteSmartObjectBounds(smIdx, &freeBlockReason);
                const bool replaced = ii.sourceImage != nullptr || ii.containerMode == ContainerMode::Removed;
                const bool freeMode = ii.containerMode == ContainerMode::Removed;
                const size_t c1Card = g_inspectorCardItems.size();
                const size_t c1Start = beginSectionCard(L"智能对象", ii.smartObjectExternal ? L"外链" : L"内嵌",
                              qiewer::lucide::Icon::Box);
                std::wstring info = ii.smartObjectExternal ? L"外部链接" : L"内嵌源";
                if (ii.smartObjectSourceWidth > 0 && ii.smartObjectSourceHeight > 0) {
                    info += L" · " + std::to_wstring(ii.smartObjectSourceWidth) +
                        L"×" + std::to_wstring(ii.smartObjectSourceHeight);
                }
                if (ii.hasPixelMask) info += L" · " + FormatMaskSummary(ii);
                addSummaryStrip(info);
                addReplaceButtonsRow(canFreeSmart, canFreeSmart ? L"框内替换" : L"替换源（框内）", true);
                if (replaced) {
                    addLabeledSegment2(L"边界",
                        g_imageBoundaryFreeButton, L"整图显示",
                        g_imageBoundaryFrameButton, L"框内裁切");
                    if (freeMode) {
                        addLabeledSegment3(L"适配",
                            g_imageFitOpt0Button, L"贴合原大小",
                            g_imageFitOpt1Button, L"铺满",
                            g_imageFitOpt2Button, L"1:1");
                    } else {
                        addLabeledSegment3(L"适配",
                            g_imageFitOpt0Button, L"铺满框内",
                            g_imageFitOpt1Button, L"完整放入",
                            g_imageFitOpt2Button, L"拉伸");
                        addSectionInlineParamRow(L"缩放", g_imageScaleTrack, g_imageScaleEdit, 34, 50, 26);
                        if (g_doc->imageContentTransformCapability(smIdx) && g_containerAdjustButton) {
                            addSectionRow(g_containerAdjustButton, 26);
                        }
                    }
                }
                if (!canFreeSmart && !ii.smartObjectExternal && !freeBlockReason.empty()) {
                    addHint(L"仅限框内裁切：" + Utf8ToWide(freeBlockReason));
                }
                const auto replCap = g_doc->imageSourceReplacementCapability(smIdx);
                if (!replCap && !replCap.reason.empty()) {
                    addSemanticPill(replCap.reason, PsdSemanticTone::Warning);
                }
                endSectionCard(c1Start, c1Card);

                const size_t c2Card = g_inspectorCardItems.size();
                const size_t c2Start = beginSectionCard(L"位置与尺寸", L"px", qiewer::lucide::Icon::Maximize);
                addGeometryXY(16);
                addGeometryWH(16, true);
                addSectionInlineParamRow(L"旋转", g_containerRotationTrack, g_containerRotationEdit, 34, 50, 26);
                endSectionCard(c2Start, c2Card);

                if (ii.dirty && g_imageResetButton) row(g_imageResetButton, 24);
                break;
            }
            case PsdInspectorState::GroupLayer: {
                const auto sel = CurrentUnifiedSelectionRef();
                if (sel && sel->group) {
                    const auto raw = g_doc->rawLayerInfo(sel->sourceIndex);
                    const bool passThrough = raw.blend_mode == "pass";
                    const size_t childCount = CountGroupChildren(sel->stackIndex);
                    const size_t c1Card = g_inspectorCardItems.size();
                    const size_t c1Start = beginSectionCard(UnifiedLayerPrimaryName(*sel), passThrough ? L"穿透" : L"隔离",
                                  qiewer::lucide::Icon::FolderOpen);
                    addSummaryStrip((passThrough ? L"穿透组" : L"隔离组") +
                        std::wstring(L" · ") + std::to_wstring(childCount) + L" 个子项");
                    endSectionCard(c1Start, c1Card);

                    const size_t c2Card = g_inspectorCardItems.size();
                    const size_t c2Start = beginSectionCard(L"位置与尺寸", L"px", qiewer::lucide::Icon::Maximize);
                    addGeometryXY(16);
                    addGeometryWH(16, false);
                    if (g_imageScaleEdit && GetWindowTextLengthW(g_imageScaleEdit) == 0)
                        SetWindowTextW(g_imageScaleEdit, L"100");
                    addSectionInlineParamRow(L"缩放", g_imageScaleTrack, g_imageScaleEdit, 34, 50, 26);
                    std::wstring moveReason, scaleReason;
                    const bool canMove = GroupMoveCapability(*sel, &moveReason);
                    const bool canScale = GroupScaleCapability(*sel, &scaleReason);
                    if (!canMove && !moveReason.empty()) addSemanticPill(L"移动受限：" + moveReason, PsdSemanticTone::Warning);
                    else if (!canScale && !scaleReason.empty()) addSemanticPill(L"缩放受限：" + scaleReason, PsdSemanticTone::Warning);
                    endSectionCard(c2Start, c2Card);
                }
                break;
            }
            case PsdInspectorState::AdjustmentLayer: {
                if (g_selectedImageLayer >= 0 &&
                    static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
                    const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                    const size_t c1Card = g_inspectorCardItems.size();
                    const size_t c1Start = beginSectionCard(ii.editedName.empty() ? L"曲线 / 调整层" : ii.editedName,
                                  L"调整层", qiewer::lucide::Icon::SlidersHorizontal);
                    addSummaryStrip(FormatImageClipBlendSummary(ii) + L"\n" + FormatMaskSummary(ii));
                    const auto contCap = g_doc->imageContainerTransformCapability(static_cast<size_t>(g_selectedImageLayer));
                    if (contCap) {
                        addFieldCaption(L"调整层蒙版位置", L"px");
                        addGeometryXY(16);
                    }
                    if (!contCap && !contCap.reason.empty()) {
                        addSemanticPill(contCap.reason, PsdSemanticTone::Warning);
                    }
                    endSectionCard(c1Start, c1Card);
                    if (ii.dirty && g_imageResetButton) row(g_imageResetButton, 24);
                } else if (const auto sel = CurrentUnifiedSelectionRef()) {
                    const auto raw = g_doc->rawLayerInfo(sel->sourceIndex);
                    const size_t c1Card = g_inspectorCardItems.size();
                    const size_t c1Start = beginSectionCard(UnifiedLayerPrimaryName(*sel), L"调整层",
                                  qiewer::lucide::Icon::SlidersHorizontal);
                    std::wstring info = L"混合模式：" + FriendlyBlendModeName(raw.blend_mode) +
                        L" · 不透明度 " + std::to_wstring(static_cast<int>(std::lround(raw.opacity * 100.0 / 255.0))) + L"%";
                    addSummaryStrip(info);
                    addSemanticPill(L"该调整/填充层当前原样保留，请在 Photoshop 中修改。", PsdSemanticTone::Warning);
                    endSectionCard(c1Start, c1Card);
                }
                break;
            }
            case PsdInspectorState::ProtectedLayer: {
                const auto sel = CurrentUnifiedSelectionRef();
                const std::wstring title = sel ? UnifiedLayerPrimaryName(*sel) : L"受保护图层";
                const size_t c1Card = g_inspectorCardItems.size();
                const size_t c1Start = beginSectionCard(title, L"只读", qiewer::lucide::Icon::LockKeyhole, PsdSemanticTone::Error);
                std::wstring lockText;
                std::wstring detailReason;
                if (sel && sel->kind == UnifiedLayerKind::Text && sel->sourceIndex < g_doc->layerCount()) {
                    const auto& li = g_doc->info(sel->sourceIndex);
                    lockText = FormatProtectionFlagsSummary(li.protectionFlags);
                    detailReason = DescribePsdLayerCapabilities(*g_doc, *sel).reason;
                } else if (sel && sel->kind == UnifiedLayerKind::Image && sel->sourceIndex < g_doc->imageLayerCount()) {
                    const auto& ii = g_doc->imageInfo(sel->sourceIndex);
                    lockText = FormatProtectionFlagsSummary(ii.protectionFlags);
                    detailReason = DescribePsdLayerCapabilities(*g_doc, *sel).reason;
                } else if (sel) {
                    const auto raw = g_doc->rawLayerInfo(sel->sourceIndex);
                    lockText = FormatProtectionFlagsSummary(raw.protection_flags);
                    detailReason = DescribePsdLayerCapabilities(*g_doc, *sel).reason;
                }
                const std::wstring localizedDetail = localizePsdReason(detailReason);
                if (lockText.empty()) lockText = L"当前暂不支持编辑";
                addSemanticPill(lockText + (localizedDetail.empty() ? L"" : (L" · " + localizedDetail)),
                                PsdSemanticTone::Error);
                addHint(L"已保留原始像素与元数据；如需修改请先在 Photoshop 中解除锁定或编辑。");
                endSectionCard(c1Start, c1Card);
                break;
            }
            case PsdInspectorState::EmptyLayer: {
                const auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                const size_t c1Card = g_inspectorCardItems.size();
                const size_t c1Start = beginSectionCard(ii.editedName.empty() ? L"空图层" : ii.editedName,
                              L"可导入", qiewer::lucide::Icon::Square);
                addSummaryStrip(L"无像素边界，导入图片后可转换为可编辑像素图层。");
                addReplaceButtonsRow(false, L"导入图片…", false);
                const auto replCap = g_doc->imageSourceReplacementCapability(static_cast<size_t>(g_selectedImageLayer));
                if (!replCap && !replCap.reason.empty()) {
                    addSemanticPill(replCap.reason, PsdSemanticTone::Warning);
                }
                endSectionCard(c1Start, c1Card);
                break;
            }
        }
    }

    int propertyContentHeight = 0;
    for (size_t gi = 0; gi < layoutGroups.size(); ++gi) {
        propertyContentHeight += layoutGroups[gi].height;
        if (gi + 1 < layoutGroups.size()) propertyContentHeight += rowGap;
    }
    const int propertyViewportHeight = std::max(1, propertiesBottom - propertiesTop);
    g_propertyScrollMaximum = std::max(0, propertyContentHeight - propertyViewportHeight);
    g_propertyScroll = std::clamp(g_propertyScroll, 0, g_propertyScrollMaximum);
    const int showPropScroll = (!batch && g_propertyScrollMaximum > 0) ? 1 : 0;
    const int cardContentLeft = cardLeft + cardPadX;
    int propertyY = propertiesTop - g_propertyScroll;
    for (const auto& grp : layoutGroups) {
        const bool fits = grp.height > propertyViewportHeight
            ? (propertyY + grp.height > propertiesTop && propertyY < propertiesBottom)
            : (propertyY >= propertiesTop - 1 && propertyY + grp.height <= propertiesBottom + 1);
        for (const auto& cell : grp.cells) {
            if (!cell.control) {
                const size_t idx = static_cast<size_t>(cell.xOffset);
                if (idx < g_inspectorCardItems.size()) {
                    auto& item = g_inspectorCardItems[idx];
                    const int itemX = cardContentLeft + static_cast<int>(item.rect.left);
                    const int itemW = static_cast<int>(item.rect.right - item.rect.left);
                    const int itemY = propertyY + cell.yOffset;
                    item.rect = makeRect(itemX, itemY, itemX + itemW, itemY + cell.height);
                    if (item.kind == PsdInspectorItemKind::SectionCard) {
                        continue;
                    }
                    if (item.kind == PsdInspectorItemKind::SegmentTray && !fits) {
                        item.rect = RECT{};
                        continue;
                    }
                    if (item.kind == PsdInspectorItemKind::SemanticPill && item.hasInlineAction && fits) {
                        const int actionW = 58;
                        g_propertyCardFontSearchLinkRect = makeRect(
                            itemX + itemW - actionW - 6, itemY + 4,
                            itemX + itemW - 6, itemY + std::min(cell.height - 4, 24));
                    }
                }
                continue;
            }
            const bool combo = cell.control == g_fontCombo || cell.control == g_imageFitCombo;
            move(cell.control, cardContentLeft + cell.xOffset, propertyY + cell.yOffset,
                 cell.width, combo ? 220 : cell.height, TRUE);
            setVisible(cell.control, fits);
        }
        propertyY += grp.height + rowGap;
    }
    move(g_propertyScrollBar, rightX + rightW - 10, propertiesTop, 9, propertyViewportHeight, TRUE);
    setVisible(g_propertyScrollBar, showPropScroll != 0);
    SCROLLINFO propertyScrollInfo{sizeof(SCROLLINFO), SIF_RANGE | SIF_PAGE | SIF_POS};
    propertyScrollInfo.nMin = 0; propertyScrollInfo.nMax = std::max(0, propertyContentHeight - 1);
    propertyScrollInfo.nPage = propertyViewportHeight; propertyScrollInfo.nPos = g_propertyScroll;
    SetScrollInfo(g_propertyScrollBar, SB_CTL, &propertyScrollInfo, TRUE);
    if (showTop) {
        (void)showTop;
    }

    // Right-docked Batch inspector layout (Section 3.2, 96 DPI logical pixels).
    g_batchPanelRect = RECT{};
    const auto hideAllBatch = [&]() {
        for (HWND hnd : {g_batchList, g_batchSearchEdit, g_batchSortButton, g_batchAutoClampCheck, g_batchFilterCombo,
                         g_batchChooseImageButton, g_batchStageButton, g_batchCancelButton,
                         g_batchConfirmButton, g_batchPackageButton, g_batchCancelImportButton,
                         g_batchCompareBeforeButton, g_batchCompareAfterButton,
                         g_batchTypeTextButton, g_batchTypeImageButton, g_batchTypeAllButton,
                         g_batchReviewFilterCombo, g_batchShowIssuesButton, g_batchNextIssueButton,
                         g_batchPropToggleButton, g_batchPropResetRowButton, g_batchLocateButton, g_batchFitCanvasButton,
                         g_batchFontSizeLabel, g_batchFontSizeEdit,
                         g_batchFontSizeUnitLabel, g_batchAutoFitCheck, g_batchMinFontSizeLabel,
                         g_batchMinFontSizeEdit, g_batchMinFontSizeUnitLabel, g_batchAutoFitHintLabel,
                         g_batchImgFitCombo, g_batchImgScaleTrack, g_batchImgScaleEdit,
                         g_batchImgOffsetXEdit, g_batchImgOffsetYEdit, g_batchImgRotationEdit,
                         g_batchImgBoundaryFreeButton, g_batchImgBoundaryFrameButton,
                         g_batchImgFitOpt0Button, g_batchImgFitOpt1Button, g_batchImgFitOpt2Button,
                         g_batchImgResetFrameButton, g_batchPropScrollBar}) {
            if (hnd) setVisible(hnd, false);
        }
    };
    hideAllBatch();
    g_batchSession.layout = BatchUiLayout{};
    if (batch) {
        const bool hasDraft = BatchHasDraft();
        const int padX = 12;
        const int padY = 10;
        const int groupGap = 8;
        const int ctrlGap = 6;
        const int contentX = rightX + padX;
        const int contentW = std::max(120, rightW - padX * 2);
        auto& L = g_batchSession.layout;
        L.panel = makeRect(rightX, contentTop, rightX + rightW, rightBottom);

        int y = contentTop + padY;
        // Row 1 below unified header: "待应用 N" badge + [批量修改 ▾] action menu
        L.header = makeRect(contentX, y, contentX + contentW, y + 28);
        const int batchBtnW = 96;
        const int batchBtnX = contentX + contentW - batchBtnW;
        if (g_batchPackageButton) {
            move(g_batchPackageButton, batchBtnX, y, batchBtnW, 28, TRUE);
            setVisible(g_batchPackageButton, true);
        }
        y += 28;

        y += groupGap;

        // Keep asynchronous feedback below the list, so typing never moves rows.
        const int footerSummaryH = 18;
        const int footerBtnH = 30;
        const int footerTotalH = padY + 20 + ctrlGap + 28 + ctrlGap + footerSummaryH + ctrlGap + footerBtnH;
        const int footerTop = std::max(y + 60, rightBottom - footerTotalH);
        L.footer = makeRect(contentX, footerTop, contentX + contentW, rightBottom);
        L.showHint = true;
        const int cancelImportW = g_batchSession.importBusy ? 46 : 0;
        L.hint = makeRect(contentX, footerTop, contentX + contentW - (cancelImportW ? cancelImportW + ctrlGap : 0), footerTop + 20);
        if (cancelImportW && g_batchCancelImportButton) {
            move(g_batchCancelImportButton, contentX + contentW - cancelImportW, footerTop, cancelImportW, 20, TRUE);
            setVisible(g_batchCancelImportButton, true);
        }
        const int compareY = footerTop + 20 + ctrlGap;
        const int reviewW = 78;
        const int compareTotalW = contentW - reviewW - ctrlGap;
        L.showCompare = hasDraft;
        L.compareRow = makeRect(contentX, compareY, contentX + compareTotalW, compareY + 28);
        const int segPad = 2;
        const int segGap = 2;
        const int compareBtnW = std::max(32, (compareTotalW - segPad * 2 - segGap) / 2);
        for (int i = 0; i < 2; ++i) {
            HWND button = i == 0 ? g_batchCompareBeforeButton : g_batchCompareAfterButton;
            if (button) {
                const int bx = contentX + segPad + i * (compareBtnW + segGap);
                const int bw = i == 0 ? compareBtnW : std::max(32, contentX + compareTotalW - segPad - bx);
                move(button, bx, compareY + segPad, bw, 28 - segPad * 2, TRUE);
                setVisible(button, hasDraft);
            }
        }
        if (g_batchReviewFilterCombo) {
            move(g_batchReviewFilterCombo, contentX + contentW - reviewW, compareY, reviewW, 180, TRUE);
            setVisible(g_batchReviewFilterCombo, hasDraft);
        }
        const int summaryY = compareY + 28 + ctrlGap;
        L.footerSummary = makeRect(contentX, summaryY, contentX + contentW, summaryY + footerSummaryH);
        L.showFooterActions = hasDraft;
        if (hasDraft) {
            const int btnY = summaryY + footerSummaryH + ctrlGap;
            const int confirmW = std::min(120, std::max(102, contentW * 40 / 100));
            const int cancelW = 88;
            const int confirmX = contentX + contentW - confirmW;
            const int cancelX = confirmX - ctrlGap - cancelW;
            if (g_batchConfirmButton) {
                move(g_batchConfirmButton, confirmX, btnY, confirmW, footerBtnH, TRUE);
                setVisible(g_batchConfirmButton, true);
            }
            if (g_batchCancelButton) {
                move(g_batchCancelButton, cancelX, btnY, cancelW, footerBtnH, TRUE);
                setVisible(g_batchCancelButton, true);
            }
            size_t eCnt = 0, wCnt = 0;
            BatchIssueCounts(eCnt, wCnt);
            if (eCnt + wCnt > 0 && g_batchNextIssueButton && cancelX - contentX >= 68 + ctrlGap) {
                move(g_batchNextIssueButton, contentX, btnY, std::min(76, cancelX - contentX - ctrlGap), footerBtnH, TRUE);
                setVisible(g_batchNextIssueButton, true);
            }
        }

        // Accordion list owns the entire height between search row and footer.
        // Only multi-select (>1 selected) shows a compact common-action bar above the footer.
        const size_t selCount = g_batchSession.selectedKeys.size();
        const bool multiSel = selCount > 1;
        L.propCollapsed = !multiSel;
        L.propExpandedView = false;

        int listBottom = footerTop - groupGap;
        if (multiSel) {
            bool allText = true, allImage = true;
            for (size_t k : g_batchSession.selectedKeys) {
                UnifiedLayerKind mk{}; size_t mi = 0;
                if (!DecodeBatchKey(k, mk, mi)) { allText = allImage = false; continue; }
                if (mk != UnifiedLayerKind::Text) allText = false;
                if (mk != UnifiedLayerKind::Image) allImage = false;
            }
            if (allText || allImage) {
                const int barH = allText ? 68 : 74;
                const int barTop = footerTop - groupGap - barH;
                L.propCard = makeRect(contentX, barTop, contentX + contentW, footerTop - groupGap);
                listBottom = barTop - groupGap;
                const int cx = contentX + 10;
                const int cw = std::max(80, contentW - 20);
                int cy = barTop + 8;
                if (allText) {
                    if (g_batchFontSizeLabel) { move(g_batchFontSizeLabel, cx, cy + 2, 30, 22, TRUE); setVisible(g_batchFontSizeLabel, true); }
                    if (g_batchFontSizeEdit) { move(g_batchFontSizeEdit, cx + 34, cy, 52, 24, TRUE); setVisible(g_batchFontSizeEdit, true); }
                    if (g_batchFontSizeUnitLabel) { move(g_batchFontSizeUnitLabel, cx + 90, cy + 2, 20, 22, TRUE); setVisible(g_batchFontSizeUnitLabel, true); }
                    cy += 30;
                    if (g_batchAutoFitCheck) { move(g_batchAutoFitCheck, cx, cy + 1, 94, 22, TRUE); setVisible(g_batchAutoFitCheck, true); }
                    if (g_batchMinFontSizeLabel) { move(g_batchMinFontSizeLabel, cx + 98, cy + 2, 30, 22, TRUE); setVisible(g_batchMinFontSizeLabel, true); }
                    if (g_batchMinFontSizeEdit) { move(g_batchMinFontSizeEdit, cx + 130, cy, 48, 24, TRUE); setVisible(g_batchMinFontSizeEdit, true); }
                    if (g_batchMinFontSizeUnitLabel) { move(g_batchMinFontSizeUnitLabel, cx + 182, cy + 2, 20, 22, TRUE); setVisible(g_batchMinFontSizeUnitLabel, true); }
                } else {
                    if (g_batchImgFitCombo) { move(g_batchImgFitCombo, cx, cy, cw, 160, TRUE); setVisible(g_batchImgFitCombo, true); }
                    cy += 32;
                    if (g_batchImgResetFrameButton) { move(g_batchImgResetFrameButton, cx, cy, cw, 26, TRUE); setVisible(g_batchImgResetFrameButton, true); }
                }
            }
        }

        // Type filter segment row (文本 / 图片) + full-width Search + Accordion List
        const int typeSegPad = 2;
        const int typeSegGap = 2;
        const int typeSegW = std::max(40, (contentW - typeSegPad * 2 - typeSegGap) / 2);
        L.typeRow = makeRect(contentX, y, contentX + contentW, y + 28);
        if (g_batchTypeTextButton) {
            move(g_batchTypeTextButton, contentX + typeSegPad, y + typeSegPad, typeSegW, 28 - typeSegPad * 2, TRUE);
            setVisible(g_batchTypeTextButton, true);
        }
        if (g_batchTypeImageButton) {
            const int imgX = contentX + typeSegPad + typeSegW + typeSegGap;
            move(g_batchTypeImageButton, imgX, y + typeSegPad, std::max(40, contentX + contentW - typeSegPad - imgX), 28 - typeSegPad * 2, TRUE);
            setVisible(g_batchTypeImageButton, true);
        }
        if (g_batchTypeAllButton) setVisible(g_batchTypeAllButton, false);
        y += 28 + ctrlGap;

        L.searchRow = makeRect(contentX, y, contentX + contentW, y + 28);
        if (g_batchSearchEdit) {
            move(g_batchSearchEdit, contentX, y, contentW, 28, TRUE);
            setVisible(g_batchSearchEdit, true);
        }
        if (g_batchSortButton) setVisible(g_batchSortButton, false);
        y += 28 + ctrlGap;

        // Per-layer auto-clamp checkbox lives inside each expanded text row drawer.
        if (g_batchAutoClampCheck) setVisible(g_batchAutoClampCheck, false);

        // Optional issue banner when active filters hide issues
        size_t eCnt = 0, wCnt = 0;
        BatchIssueCounts(eCnt, wCnt);
        size_t visibleIssues = 0;
        for (size_t k : g_batchSession.visibleKeys) {
            const auto pit = g_batchPending.find(k);
            if (pit != g_batchPending.end() && !pit->second.enabled) continue;
            bool eFlag = false, wFlag = false;
            BatchKeySeverity(k, eFlag, wFlag);
            if (eFlag || wFlag) ++visibleIssues;
        }
        if (eCnt + wCnt > visibleIssues && g_batchShowIssuesButton) {
            L.showIssueBanner = true;
            L.issueBanner = L.hint;
            L.showHint = false;
            move(g_batchShowIssuesButton, contentX, footerTop, contentW - (cancelImportW ? cancelImportW + ctrlGap : 0), 20, TRUE);
            setVisible(g_batchShowIssuesButton, true);
        }

        const int listH = std::max(40, listBottom - y);
        L.list = makeRect(contentX, y, contentX + contentW, y + listH);
        if (g_batchList) {
            move(g_batchList, contentX, y, contentW, listH, TRUE);
            setVisible(g_batchList, true);
            SyncBatchListItemHeights(hwnd);
        }
    }

    g_bottomPanelRect = RECT{};
    for (HWND control : {g_renderToImageButton,g_containerRemoveButton,
            g_moreCommandsButton}) setVisible(control,false);
    if (!g_fitViewButton || !IsWindow(g_fitViewButton)) {
        g_fitViewButton=CreateWindowExW(0,L"BUTTON",L"适应窗口",WS_CHILD|BS_OWNERDRAW,
            0,0,0,0,hwnd,reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FIT_VIEW_BUTTON)),GetModuleHandleW(nullptr),nullptr);
        TrackOwnerDrawButton(g_fitViewButton);
        SetWindowPos(g_fitViewButton,HWND_TOP,0,0,0,0,
            SWP_NOMOVE|SWP_NOSIZE|SWP_NOACTIVATE|SWP_NOREDRAW);
    }
    SendMessageW(g_fitViewButton,WM_SETFONT,reinterpret_cast<WPARAM>(g_uiFont),FALSE);
    // Mirror image edit mode bottom-left rail plus Export Image:
    // Save PSD, Save Copy, Export Image, Fit View, Exit.
    const HWND actions[]{g_moreCommandsButton,g_saveOriginalButton,g_saveButton,g_imageExportButton,g_fitViewButton,g_closeButton};
    int actionY=bottomY-8-static_cast<int>(std::size(actions))*(toolButtonH+toolGap)+toolGap;
    for (HWND control : actions) {
        move(control,6,actionY,toolW-12,toolButtonH,TRUE);
        setVisible(control,actionY >= ty);
        actionY+=toolButtonH+toolGap;
    }
    g_leftRailDividerY = 0;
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
    // The drawer owns the text editor's visibility. Keeping it visible across
    // layout preserves focus and selection while the same row remains expanded.
    PositionBatchInlineEditor();

    // Keep obsolete form controls absent from the unified surface.
    for (HWND obsolete : {g_pathLabel, g_replaceEdit, g_replaceCurrentButton, g_replaceAllButton,
                          g_fontSearchEdit, g_fontAdobeButton,
                          g_fontGoogleButton, g_fontWebButton,
                          g_imageReplaceLabel, g_imagePathEdit}) {
        if (obsolete && IsWindowVisible(obsolete)) ShowWindow(obsolete, SW_HIDE);
    }
    for (HWND hnd : {g_toolSelectMoveButton, g_toolBatchButton, g_layerFilterButton, g_layerSearchEdit, g_layerViewFilter, g_layerTargetMenu, g_layerAliasEdit, g_layerList, g_textContentLabel, g_textEdit, g_textCancelButton,
                     g_textConfirmButton, g_layerNameEdit, g_fontCombo, g_fontSizeEdit, g_textColorButton,
                     g_textAlignCombo, g_textAlignLeftButton, g_textAlignCenterButton, g_textAlignRightButton,
g_textAutoFitCheck, g_textAutoFitMinLabel, g_textAutoFitMinEdit, g_textAutoFitMinUnitLabel,
g_imageChooseButton, g_imageChooseFrameButton, g_imageExportBitmapButton,
g_imageBoundaryFreeButton, g_imageBoundaryFrameButton,
g_imageFitOpt0Button, g_imageFitOpt1Button, g_imageFitOpt2Button, g_imageFitCombo, g_imageScaleTrack, g_imageScaleEdit, g_fontSizeTrack, g_imageRotationTrack, g_containerRotationTrack, g_imageResetButton,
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
    if (g_imagePreview && (previewResized || chromeGeometryChanged)) {
        InvalidateRect(g_imagePreview, nullptr, FALSE);
    } else if (g_imagePreview && childVisibilityChanged) {
        if (PsdPanelRectVisible(g_rightPropertiesRect))
            InvalidateRect(g_imagePreview, &g_rightPropertiesRect, FALSE);
        if (PsdPanelRectVisible(g_canvasRect))
            InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
    } else if (g_imagePreview && !batch && PsdPanelRectVisible(g_rightPropertiesRect)) {
        InvalidateRect(g_imagePreview, &g_rightPropertiesRect, FALSE);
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

bool ConfirmDiscardOrSaveCurrentPsd(HWND hwnd, bool replacingDocument) {
    const wchar_t* caption = replacingDocument ? L"打开新 PSD" : L"退出 PSD 编辑";
    const wchar_t* unrecoverableText = replacingDocument
        ? L"当前 PSD 预览不可用，无法安全保存。\n\n确定 = 放弃未保存修改并打开新文件\n取消 = 保留当前工作区"
        : L"当前 PSD 预览不可用，无法安全保存。\n\n确定 = 放弃未保存修改并退出\n取消 = 保留当前工作区";
    const wchar_t* dirtyText = replacingDocument
        ? L"PSD 有未保存修改。\n\n是 = 保存并打开新文件\n否 = 放弃并打开新文件\n取消 = 继续编辑"
        : L"PSD 有未保存修改。\n\n是 = 保存并退出\n否 = 放弃并退出\n取消 = 继续编辑";
    if (!PsdCanMutate()) {
        // An exact-preview failure can leave a dirty, read-only
        // workspace. Never bypass the save gate and never trap the user.
        if (SessionDirty()) {
            const int answer = PsdSaveMessageBox(hwnd, unrecoverableText,
                caption, MB_OKCANCEL | MB_ICONWARNING | MB_DEFBUTTON2);
            if (answer != IDOK) return false;
        }
        return true;
    }
    if (!ConfirmLeaveBatchWithDraft(hwnd, caption)) return false;
    PreparePsdCloseInteraction(hwnd);
    StoreCurrentLayerEdits();
    StoreCurrentImageEdits();
    if (g_textEditPending) {
        SetFocus(g_textEdit);
        PsdSaveMessageBox(hwnd, L"当前文字修改还没有确定。请先点“确定”或“取消”。",
            L"PSD 编辑", MB_OK | MB_ICONINFORMATION);
        return false;
    }
    if (SessionDirty()) {
        const int answer = PsdSaveMessageBox(hwnd, dirtyText,
            caption, MB_YESNOCANCEL | MB_ICONWARNING | MB_DEFBUTTON3);
        if (answer != IDYES && answer != IDNO) return false;
        if (answer == IDYES) {
            SaveOriginalDocument();
            if (SessionDirty()) return false;
        }
    }
    return true;
}

void DiscardPsdAsyncMessage(UINT msg, LPARAM lParam) noexcept {
    switch (msg) {
        case WM_APP_PSD_OPEN_READY:
            delete reinterpret_cast<PsdOpenAsyncResult*>(lParam);
            break;
        case WM_APP_PSD_BATCH_IMPORT_READY: {
            std::unique_ptr<BatchImportAsyncResult> staleImport(
                reinterpret_cast<BatchImportAsyncResult*>(lParam));
            return;
        }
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
    StopBatchModeToast();
    if (g_imagePreview) KillTimer(g_imagePreview, IDT_EDITOR_ENTRY_ANIMATION);
    g_historyDividerDragging = false;
    g_previewDragging = false;
    g_previewResizeHandle = PsdResizeHandle::None;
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
            const bool isBatchDrawerCtrl =
                child == g_batchFontSizeLabel || child == g_batchFontSizeUnitLabel ||
                child == g_batchMinFontSizeLabel || child == g_batchMinFontSizeUnitLabel ||
                child == g_batchAutoFitHintLabel || child == g_batchAutoFitCheck ||
                child == g_batchAutoClampCheck;
            if (isBatchDrawerCtrl) {
                const bool isCheck = (child == g_batchAutoFitCheck || child == g_batchAutoClampCheck);
                const bool inPropCard = (g_batchSession.selectedKeys.size() > 1);
                SetTextColor(dc, isCheck ? qiewer::editorshell::kTextPrimary : qiewer::editorshell::kTextSecondary);
                SetBkMode(dc, OPAQUE);
                if (inPropCard) {
                    SetBkColor(dc, qiewer::editorshell::kSurfaceCard);
                    return reinterpret_cast<LRESULT>(g_editBrush);
                }
                SetBkColor(dc, qiewer::editorshell::kPanelColor);
                return reinterpret_cast<LRESULT>(g_panelBrush);
            }
            if (IsInspectorCardControl(child)) {
                wchar_t cls[32]{};
                GetClassNameW(child, cls, 32);
                if (_wcsicmp(cls, L"EDIT") == 0) {
                    SetTextColor(dc, qiewer::editorshell::kTextDisabled);
                    SetBkMode(dc, OPAQUE);
                    SetBkColor(dc, qiewer::editorshell::kPanelColor);
                    return reinterpret_cast<LRESULT>(g_panelBrush);
                }
                if (child != g_textContentLabel)
                    SetTextColor(dc, qiewer::editorshell::kTextSecondary);
                SetBkMode(dc, OPAQUE);
                SetBkColor(dc, qiewer::editorshell::kSurfaceCard);
                return reinterpret_cast<LRESULT>(g_editBrush);
            }
            return reinterpret_cast<LRESULT>(g_panelBrush);
        }
        case WM_CTLCOLOREDIT:
        case WM_CTLCOLORLISTBOX: {
            HDC dc = reinterpret_cast<HDC>(wParam);
            HWND child = reinterpret_cast<HWND>(lParam);
            SetTextColor(dc, qiewer::editorshell::kTextPrimary);
            if (child == g_batchNewContentEdit && g_batchSession.inlineEditKey && !g_batchSession.propertyViewExpanded) {
                SetBkColor(dc, qiewer::editorshell::kBrandLightFill);
                SetDCBrushColor(dc, qiewer::editorshell::kBrandLightFill);
                return reinterpret_cast<LRESULT>(GetStockObject(DC_BRUSH));
            }
            if (msg == WM_CTLCOLORLISTBOX && (child == g_layerList || child == g_batchList)) {
                SetBkColor(dc, qiewer::editorshell::kPanelColor);
                return reinterpret_cast<LRESULT>(g_panelBrush);
            }
            SetBkColor(dc, qiewer::editorshell::kSurfaceCard);
            return reinterpret_cast<LRESULT>(g_editBrush);
        }
        case WM_MEASUREITEM: {
            auto* mis = reinterpret_cast<MEASUREITEMSTRUCT*>(lParam);
            if (mis && mis->CtlType == ODT_COMBOBOX) {
                mis->itemHeight = static_cast<UINT>(std::max(20, PsdUiPx(hwnd, 24)));
                return TRUE;
            }
            if (mis && mis->CtlType == ODT_LISTBOX && mis->CtlID == IDC_LAYER_LIST) {
                const int selectedRow = g_layerList
                    ? static_cast<int>(SendMessageW(g_layerList, LB_GETCURSEL, 0, 0)) : -1;
                mis->itemHeight = static_cast<UINT>(DesiredLayerRowHeightPx(
                    hwnd, static_cast<int>(mis->itemID), selectedRow));
                return TRUE;
            }
            if (mis && mis->CtlType == ODT_LISTBOX && mis->CtlID == IDC_BATCH_LIST) {
                mis->itemHeight = static_cast<UINT>(DesiredBatchRowHeightPx(
                    hwnd, static_cast<int>(mis->itemID)));
                return TRUE;
            }
            break;
        }
        case WM_DRAWITEM: {
            auto* dis = reinterpret_cast<DRAWITEMSTRUCT*>(lParam);
            if (!dis) break;
            if (dis->CtlType == ODT_LISTBOX && dis->CtlID == IDC_BATCH_LIST &&
                dis->itemID != static_cast<UINT>(-1) && dis->itemID < g_batchSession.visibleKeys.size() && g_doc) {
                const int row = static_cast<int>(dis->itemID);
                const size_t key = g_batchSession.visibleKeys[static_cast<size_t>(row)];
                UnifiedLayerKind kind{}; size_t index = 0;
                if (!DecodeBatchKey(key, kind, index)) return TRUE;
                const int rowW = std::max(1, static_cast<int>(dis->rcItem.right - dis->rcItem.left));
                const int rowH = std::max(1, static_cast<int>(dis->rcItem.bottom - dis->rcItem.top));
                HDC memDc = CreateCompatibleDC(dis->hDC);
                HBITMAP memBmp = memDc ? CreateCompatibleBitmap(dis->hDC, rowW, rowH) : nullptr;
                HGDIOBJ oldMemBmp = (memDc && memBmp) ? SelectObject(memDc, memBmp) : nullptr;
                const bool buffered = oldMemBmp && oldMemBmp != HGDI_ERROR;
                HDC dc = buffered ? memDc : dis->hDC;
                RECT localRow = buffered ? RECT{0, 0, rowW, rowH} : dis->rcItem;

                const UINT dpi = PsdWorkspaceDpi(g_hwnd);
                const float scale = static_cast<float>(dpi) / 96.0f;
                const auto px = [dpi](int logical) { return MulDiv(logical, static_cast<int>(dpi), 96); };
                const int headerH = std::min(rowH, BatchRowHeaderHeightPx(g_hwnd));
                RECT header{localRow.left, localRow.top, localRow.right, localRow.top + headerH};
                const bool selected = (dis->itemState & ODS_SELECTED) != 0;
                const bool expanded = BatchListKeyExpanded(key);
                const bool dropTarget = g_batchSession.dropHoverKey == std::optional<size_t>(key);

                HBRUSH outerBrush = CreateSolidBrush(qiewer::editorshell::kPanelColor);
                FillRect(dc, &localRow, outerBrush);
                DeleteObject(outerBrush);

                const int cardGapY = std::max(2, px(2));
                RECT cardRc{localRow.left, localRow.top + cardGapY, localRow.right, localRow.bottom - cardGapY};
                const COLORREF cardFill = dropTarget ? qiewer::editorshell::kBrandLightFill
                    : (selected ? qiewer::editorshell::kBrandLightFill : qiewer::editorshell::kSurfaceCard);
                const COLORREF cardBorder = dropTarget ? qiewer::editorshell::kPrimarySubmit
                    : (selected ? qiewer::editorshell::kBrandLightBorder : qiewer::editorshell::kDividerColor);
                const float cardBorderW = dropTarget ? std::max(1.0f, 1.5f * scale) : std::max(1.0f, scale);
                qiewer::editorshell::PaintSmoothRoundRect(
                    dc, cardRc, 7.0f * scale, qiewer::editorshell::kPanelColor,
                    true, cardFill, true, cardBorder, cardBorderW);

                // Thumbnail for images (no checkbox column; export includes all layers by default)
                const int iconSz = px(30);
                const int iconX = header.left + px(10);
                const int iconY = header.top + (headerH - iconSz) / 2;
                if (kind == UnifiedLayerKind::Image) {
                    UnifiedLayerRef ref{}; ref.kind = kind; ref.sourceIndex = index;
                    ref.stackIndex = BatchLayerStackIndex(kind, index);
                    auto thumb = CachedLayerThumb(ref);
                    const auto draft = g_batchPending.find(key);
                    if (draft != g_batchPending.end() && draft->second.decodedThumbnail)
                        thumb = draft->second.decodedThumbnail;
                    if (!thumb) RequestLayerThumbAsync(ref);
                    if (thumb && thumb->width && thumb->height && !thumb->bgra.empty()) {
                        const int maxSide = std::max(16, std::min(headerH - 6, iconSz));
                        const double sc = std::min(static_cast<double>(maxSide) / thumb->width, static_cast<double>(maxSide) / thumb->height);
                        const int dw = std::max(1, static_cast<int>(std::lround(thumb->width * sc)));
                        const int dh = std::max(1, static_cast<int>(std::lround(thumb->height * sc)));
                        BITMAPINFO bmi{}; bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                        bmi.bmiHeader.biWidth = static_cast<LONG>(thumb->width);
                        bmi.bmiHeader.biHeight = -static_cast<LONG>(thumb->height);
                        bmi.bmiHeader.biPlanes = 1; bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;
                        SetStretchBltMode(dc, HALFTONE);
                        StretchDIBits(dc, iconX + (iconSz - dw) / 2, iconY + (iconSz - dh) / 2, dw, dh,
                            0, 0, thumb->width, thumb->height, thumb->bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
                    } else {
                        qiewer::lucide::Draw(dc, RECT{iconX, iconY, iconX + iconSz, iconY + iconSz},
                            qiewer::lucide::Icon::Image, qiewer::editorshell::kNeutralIcon, qiewer::lucide::kDefaultStrokeWidth);
                    }
                }

                const std::wstring statusTag = BatchShortStatusTag(key);
                const int tagW = statusTag.empty() ? 0 : px(46);
                const int textLeft = kind == UnifiedLayerKind::Text ? header.left + px(10) : iconX + iconSz + px(6);
                const bool canReplaceImage = kind == UnifiedLayerKind::Image &&
                    g_doc && index < g_doc->imageLayerCount() &&
                    g_doc->imageSourceReplacementCapability(index).supported;
                const RECT chevRc = BatchRowAdjustRect(header);
                const RECT chooseRc = BatchRowChooseRect(header);
                const int actionsLeft = canReplaceImage ? chooseRc.left : chevRc.left;
                const int textRight = std::max(textLeft + 20, actionsLeft - px(4) - tagW);

                std::wstring line1 = BatchRowPrimaryText(kind, index);
                if (dropTarget) line1 = L"替换：" + BatchLayerName(kind, index);
                const std::wstring line2 = kind == UnifiedLayerKind::Image ? BatchGroupPath(kind, index) : L"";
                SetBkMode(dc, TRANSPARENT);
                HFONT oldF = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dc, g_uiFont)) : nullptr;
                SetTextColor(dc, qiewer::editorshell::kTextPrimary);
                RECT r1{textLeft, line2.empty() ? header.top : header.top + px(4), textRight,
                    line2.empty() ? header.bottom : header.top + headerH / 2 + px(1)};
                DrawTextW(dc, line1.c_str(), -1, &r1, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                if (!line2.empty()) {
                    if (g_uiSmallFont) SelectObject(dc, g_uiSmallFont);
                    SetTextColor(dc, qiewer::editorshell::kTextSecondary);
                    RECT r2{textLeft, header.top + headerH / 2 + px(1), textRight, header.bottom - px(4)};
                    DrawTextW(dc, line2.c_str(), -1, &r2, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                }
                if (!statusTag.empty()) {
                    if (g_uiSmallFont) SelectObject(dc, g_uiSmallFont);
                    bool hasErr = false, hasWarn = false;
                    BatchKeySeverity(key, hasErr, hasWarn);
                    SetTextColor(dc, hasErr ? qiewer::editorshell::kFeedbackError
                        : (hasWarn ? qiewer::editorshell::kBrandLightText : qiewer::editorshell::kPrimarySubmit));
                    RECT tr{textRight + px(2), header.top, actionsLeft - px(4), header.bottom};
                    DrawTextW(dc, statusTag.c_str(), -1, &tr, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                }
                if (canReplaceImage) {
                    if (g_uiSmallFont) SelectObject(dc, g_uiSmallFont);
                    SetTextColor(dc, qiewer::editorshell::kPrimarySubmit);
                    RECT cr = chooseRc;
                    DrawTextW(dc, L"选择图片", -1, &cr, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                }
                const int iconExt = std::min(px(14), static_cast<int>(chevRc.bottom - chevRc.top));
                RECT drawChev{(chevRc.left + chevRc.right - iconExt) / 2, (chevRc.top + chevRc.bottom - iconExt) / 2,
                              (chevRc.left + chevRc.right + iconExt) / 2, (chevRc.top + chevRc.bottom + iconExt) / 2};
                qiewer::lucide::Draw(dc, drawChev,
                    expanded ? qiewer::lucide::Icon::ChevronDown : qiewer::lucide::Icon::ChevronRight,
                    qiewer::editorshell::kNeutralIcon, qiewer::lucide::kDefaultStrokeWidth);
                if (oldF) SelectObject(dc, oldF);

                // Subtle inline drawer surface beneath header when expanded.
                if (expanded && rowH > headerH) {
                    RECT drawer{cardRc.left + px(4), header.bottom, cardRc.right - px(4), cardRc.bottom - px(4)};
                    qiewer::editorshell::PaintSmoothRoundRect(dc, drawer, 6.0f * scale,
                        cardFill, true, qiewer::editorshell::kPanelColor,
                        true, qiewer::editorshell::kDividerColor, std::max(1.0f, scale));
                }
                if (buffered) {
                    BitBlt(dis->hDC, dis->rcItem.left, dis->rcItem.top, rowW, rowH, memDc, 0, 0, SRCCOPY);
                    SelectObject(memDc, oldMemBmp);
                }
                if (memBmp) DeleteObject(memBmp);
                if (memDc) DeleteDC(memDc);
                return TRUE;
            }
            if (dis->CtlType == ODT_LISTBOX && dis->CtlID == IDC_LAYER_LIST &&
                dis->itemID != static_cast<UINT>(-1) && dis->itemID < g_unifiedLayers.size()) {
                const auto& ref = g_unifiedLayers[dis->itemID];
                const int rowW = std::max(1, static_cast<int>(dis->rcItem.right - dis->rcItem.left));
                const int rowH = std::max(1, static_cast<int>(dis->rcItem.bottom - dis->rcItem.top));
                HDC memDc = CreateCompatibleDC(dis->hDC);
                HBITMAP memBmp = memDc ? CreateCompatibleBitmap(dis->hDC, rowW, rowH) : nullptr;
                HGDIOBJ oldMemBmp = (memDc && memBmp) ? SelectObject(memDc, memBmp) : nullptr;
                const bool buffered = oldMemBmp && oldMemBmp != HGDI_ERROR;
                HDC dc = buffered ? memDc : dis->hDC;
                RECT localRow = buffered ? RECT{0, 0, rowW, rowH} : dis->rcItem;
                const int ox = buffered ? -static_cast<int>(dis->rcItem.left) : 0;
                const int oy = buffered ? -static_cast<int>(dis->rcItem.top) : 0;
                const auto toRowRect = [&](const RECT& r) -> RECT {
                    return RECT{r.left + ox, r.top + oy, r.right + ox, r.bottom + oy};
                };

                const UINT dpi = PsdWorkspaceDpi(g_hwnd);
                const float scale = static_cast<float>(dpi) / 96.0f;
                const auto px = [dpi](int logical) { return MulDiv(logical, static_cast<int>(dpi), 96); };
                const bool selected = (dis->itemState & ODS_SELECTED) != 0;
                const bool related = !selected && UnifiedLayerRowRelatedToSelection(ref);
                const bool hovered = !selected && !related && static_cast<int>(dis->itemID) == g_layerHoverRow;
                const bool listDisabled = (dis->itemState & ODS_DISABLED) != 0;

                const bool readOnlyRow = IsUnifiedLayerReadOnly(ref);
                const COLORREF readOnlyCardBg = RGB(0xED, 0xED, 0xF0);
                const COLORREF readOnlyHoverBg = RGB(0xE6, 0xE6, 0xEA);
                const COLORREF readOnlySelectedBg = RGB(0xEC, 0xE7, 0xE2);
                const COLORREF readOnlyNameColor = RGB(0x8C, 0x8C, 0x94);
                if (g_panelBrush) FillRect(dc, &localRow, g_panelBrush);
                COLORREF cardFill = qiewer::editorshell::kPanelColor;
                RECT cardRc{localRow.left + px(1), localRow.top + px(1),
                    localRow.right - px(1), localRow.bottom - px(1)};
                if (selected) {
                    cardFill = readOnlyRow ? readOnlySelectedBg : qiewer::editorshell::kToolbarSelectedFill;
                    qiewer::editorshell::PaintSmoothRoundRect(
                        dc, cardRc, 7.0f * scale, qiewer::editorshell::kPanelColor,
                        true, cardFill, true,
                        readOnlyRow ? qiewer::editorshell::kDividerColor : qiewer::editorshell::kToolbarSelectedBorder,
                        std::max(1.0f, scale));
                } else if (related) {
                    cardFill = readOnlyRow ? readOnlyHoverBg : qiewer::editorshell::kToolbarHoverFill;
                    qiewer::editorshell::PaintSmoothRoundRect(
                        dc, cardRc, 6.0f * scale, qiewer::editorshell::kPanelColor,
                        true, cardFill, true,
                        readOnlyRow ? qiewer::editorshell::kDividerColor : qiewer::editorshell::kBrandPressedFill,
                        std::max(1.0f, scale));
                } else if (hovered) {
                    cardFill = readOnlyRow ? readOnlyHoverBg : qiewer::editorshell::kToolbarHoverFill;
                    qiewer::editorshell::PaintSmoothRoundRect(
                        dc, cardRc, 6.0f * scale, qiewer::editorshell::kPanelColor,
                        true, cardFill, false, cardFill, 1.0f);
                } else if (readOnlyRow) {
                    cardFill = readOnlyCardBg;
                    qiewer::editorshell::PaintSmoothRoundRect(
                        dc, cardRc, 6.0f * scale, qiewer::editorshell::kPanelColor,
                        true, cardFill, false, cardFill, 1.0f);
                }

                const bool rowVisible = UnifiedLayerRowVisible(ref);
                const bool ancestorHidden = UnifiedLayerHasHiddenAncestor(ref);
                const bool effectiveVisible = rowVisible && !ancestorHidden;
                const bool eyeHovered = !listDisabled && PsdCanMutate() && !g_textEditPending &&
                    static_cast<int>(dis->itemID) == g_layerHoverEyeRow;

                const bool isClipping = UnifiedLayerIsClippingChild(ref);
                const int baseIndent = static_cast<int>(ref.depth) * px(12);
                const int thumbSize = px(28);
                const int headerH = px(kLayerRowHeightLogical);
                const int thumbTop = localRow.top + std::max(px(4), (headerH - thumbSize) / 2);
                const int contentStart = px(kLayerRowContentLeftLogical);
                const int thumbLeft = localRow.left + contentStart + baseIndent + (isClipping ? px(10) : 0);
                RECT thumbRc{thumbLeft, thumbTop, thumbLeft + thumbSize, thumbTop + thumbSize};
                const int thumbCenterY = (thumbRc.top + thumbRc.bottom) / 2;

                // Photoshop-style fixed left eye visibility toggle column (never indented).
                {
                    const RECT eyeHitRc = toRowRect(BuildPsdLayerRowEyeHitRect(g_hwnd, dis->rcItem));
                    const int eyeCx = (eyeHitRc.left + eyeHitRc.right) / 2;
                    const int eyeCy = thumbCenterY;
                    if (eyeHovered) {
                        const int pillHalf = std::max(9, px(10));
                        const RECT pillRc{eyeCx - pillHalf, eyeCy - pillHalf, eyeCx + pillHalf, eyeCy + pillHalf};
                        const COLORREF pillFill = selected
                            ? qiewer::editorshell::kBrandHoverFill
                            : qiewer::editorshell::kToolbarPressFill;
                        const COLORREF pillBorder = selected
                            ? qiewer::editorshell::kBrandLightBorder
                            : qiewer::editorshell::kDividerColor;
                        qiewer::editorshell::PaintSmoothRoundRect(
                            dc, pillRc, 4.0f * scale, cardFill,
                            true, pillFill, selected, pillBorder, std::max(1.0f, scale));
                    }
                    const int eyeSize = std::max(12, px(14));
                    const RECT eyeIconRc{eyeCx - eyeSize / 2, eyeCy - eyeSize / 2,
                        eyeCx - eyeSize / 2 + eyeSize, eyeCy - eyeSize / 2 + eyeSize};
                    const COLORREF eyeColor = listDisabled
                        ? qiewer::editorshell::kTextDisabled
                        : (rowVisible
                            ? (eyeHovered
                                ? (selected ? qiewer::editorshell::kPrimarySubmit : qiewer::editorshell::kTextPrimary)
                                : (ancestorHidden
                                    ? qiewer::editorshell::kTextDisabled
                                    : (selected ? qiewer::editorshell::kToolSelectedText
                                        : (readOnlyRow ? qiewer::editorshell::kTextMuted : qiewer::editorshell::kNeutralIcon))))
                            : (eyeHovered
                                ? qiewer::editorshell::kTextSecondary
                                : qiewer::editorshell::kTextDisabled));
                    qiewer::lucide::Draw(dc, eyeIconRc,
                        rowVisible ? qiewer::lucide::Icon::Eye : qiewer::lucide::Icon::EyeOff,
                        eyeColor, qiewer::lucide::kToolbarStrokeWidth);

                    // Subtle Photoshop-style gutter separator between eye toggle and layer stack.
                    HPEN sepPen = CreatePen(PS_SOLID, std::max(1, static_cast<int>(std::lround(scale))),
                        selected ? qiewer::editorshell::kBrandPressedFill : qiewer::editorshell::kDividerColor);
                    if (sepPen) {
                        const HGDIOBJ oldSep = SelectObject(dc, sepPen);
                        MoveToEx(dc, eyeHitRc.right, localRow.top + px(7), nullptr);
                        LineTo(dc, eyeHitRc.right, localRow.bottom - px(7));
                        SelectObject(dc, oldSep);
                        DeleteObject(sepPen);
                    }
                }

                // Amber L-shaped clipping connector pointing downward toward its base layer.
                if (isClipping) {
                    const int connX = localRow.left + contentStart + baseIndent + px(3);
                    const bool prevClipping = dis->itemID > 0 &&
                        UnifiedLayerIsClippingChild(g_unifiedLayers[dis->itemID - 1]);
                    LOGBRUSH lb{BS_SOLID, qiewer::editorshell::kBrandAccent, 0};
                    const DWORD penW = static_cast<DWORD>(std::max(1, static_cast<int>(std::lround(1.5f * scale))));
                    HPEN connPen = ExtCreatePen(PS_GEOMETRIC | PS_SOLID | PS_ENDCAP_ROUND | PS_JOIN_ROUND,
                        penW, &lb, 0, nullptr);
                    if (!connPen) connPen = CreatePen(PS_SOLID, static_cast<int>(penW), qiewer::editorshell::kBrandAccent);
                    if (connPen) {
                        const HGDIOBJ oldPen = SelectObject(dc, connPen);
                        MoveToEx(dc, connX, prevClipping ? localRow.top : thumbCenterY, nullptr);
                        LineTo(dc, connX, localRow.bottom);
                        MoveToEx(dc, connX, thumbCenterY, nullptr);
                        LineTo(dc, thumbRc.left - px(3), thumbCenterY);
                        SelectObject(dc, oldPen);
                        DeleteObject(connPen);
                    }
                }

                // Expand/collapse chevron for groups (placed to the left of the folder thumbnail).
                if (ref.group) {
                    const int chevSize = std::max(10, px(11));
                    const int chevLeft = std::max(localRow.left + px(kLayerRowEyeGutterRightLogical) + px(1),
                        thumbRc.left - chevSize - px(1));
                    const RECT chevRc{chevLeft, thumbCenterY - chevSize / 2,
                        chevLeft + chevSize, thumbCenterY - chevSize / 2 + chevSize};
                    const bool collapsed = g_collapsedGroupStackIndices.count(ref.stackIndex) != 0;
                    qiewer::lucide::Draw(dc, chevRc,
                        collapsed ? qiewer::lucide::Icon::ChevronRight : qiewer::lucide::Icon::ChevronDown,
                        effectiveVisible ? qiewer::editorshell::kTextSecondary : qiewer::editorshell::kTextDisabled,
                        qiewer::lucide::kDefaultStrokeWidth);
                }

                // Rounded layer thumbnail per kind.
                const float thumbRadius = 4.0f * scale;
                const int thumbRadiusPx = std::max(2, px(4));
                bool isEmptyLayer = false;
                bool isCurvesLayer = false;
                bool isShapeLayer = false;
                bool isAdjustmentLayer = false;
                bool isSmartLayer = false;
                if (g_doc && ref.kind == UnifiedLayerKind::Image && ref.sourceIndex < g_doc->imageLayerCount()) {
                    const auto& ii = g_doc->imageInfo(ref.sourceIndex);
                    isEmptyLayer = ii.emptyLayer && !ii.sourceImage;
                    isCurvesLayer = ii.curvesAdjustment;
                    isShapeLayer = ii.shapeLayer;
                    isAdjustmentLayer = ii.adjustmentOrFill;
                    isSmartLayer = ii.smartObject;
                } else if (g_doc && ref.kind == UnifiedLayerKind::Other && !ref.group) {
                    const auto rawInfo = g_doc->rawLayerInfo(ref.sourceIndex);
                    isAdjustmentLayer = rawInfo.adjustment_or_fill;
                    isSmartLayer = rawInfo.smart_object;
                    if (rawInfo.image_index && *rawInfo.image_index < g_doc->imageLayerCount()) {
                        isShapeLayer = g_doc->imageInfo(*rawInfo.image_index).shapeLayer;
                        isCurvesLayer = g_doc->imageInfo(*rawInfo.image_index).curvesAdjustment;
                    }
                }

                const COLORREF thumbBg = readOnlyRow ? qiewer::editorshell::kPanelColor : qiewer::editorshell::kSurfaceCard;
                const COLORREF iconTint = (listDisabled || readOnlyRow || !effectiveVisible)
                    ? qiewer::editorshell::kTextDisabled : qiewer::editorshell::kNeutralIcon;
                std::optional<UnifiedLayerRef> pixelThumbRef;
                if (!isEmptyLayer && !ref.group && !isCurvesLayer) {
                    if (ref.kind == UnifiedLayerKind::Image && g_doc && ref.sourceIndex < g_doc->imageLayerCount()) {
                        pixelThumbRef = ref;
                    } else if (ref.kind == UnifiedLayerKind::Other && g_doc && ref.sourceIndex < g_doc->rawLayerCount()) {
                        const auto rawInfo = g_doc->rawLayerInfo(ref.sourceIndex);
                        if (rawInfo.image_index && *rawInfo.image_index < g_doc->imageLayerCount()) {
                            const auto& rii = g_doc->imageInfo(*rawInfo.image_index);
                            if (!rii.emptyLayer && !rii.adjustmentOrFill) {
                                pixelThumbRef = UnifiedLayerRef{UnifiedLayerKind::Image, *rawInfo.image_index, ref.stackIndex, ref.depth, false};
                            }
                        }
                    }
                }

                if (ref.kind == UnifiedLayerKind::Text) {
                    qiewer::editorshell::PaintSmoothRoundRect(
                        dc, thumbRc, thumbRadius, cardFill,
                        true, thumbBg,
                        true, qiewer::editorshell::kDividerColor, std::max(1.0f, scale));
                    SetBkMode(dc, TRANSPARENT);
                    SetTextColor(dc, (listDisabled || readOnlyRow || !effectiveVisible) ? qiewer::editorshell::kTextDisabled : qiewer::editorshell::kTextPrimary);
                    HFONT oldTFont = g_uiBoldFont ? reinterpret_cast<HFONT>(SelectObject(dc, g_uiBoldFont)) : nullptr;
                    DrawTextW(dc, L"T", -1, &thumbRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
                    if (oldTFont) SelectObject(dc, oldTFont);
                } else if (isEmptyLayer) {
                    DrawLayerRowDashedBox(dc, thumbRc, thumbRadiusPx);
                } else if (ref.group) {
                    qiewer::editorshell::PaintSmoothRoundRect(
                        dc, thumbRc, thumbRadius, cardFill,
                        true, qiewer::editorshell::kGroupBg,
                        true, qiewer::editorshell::kDividerColor, std::max(1.0f, scale));
                    const int iconSize = std::max(12, px(15));
                    const RECT iconRc{(thumbRc.left + thumbRc.right - iconSize) / 2,
                        (thumbRc.top + thumbRc.bottom - iconSize) / 2,
                        (thumbRc.left + thumbRc.right + iconSize) / 2,
                        (thumbRc.top + thumbRc.bottom + iconSize) / 2};
                    qiewer::lucide::Draw(dc, iconRc, qiewer::lucide::Icon::FolderOpen,
                        iconTint, qiewer::lucide::kDefaultStrokeWidth);
                } else if (isCurvesLayer) {
                    qiewer::editorshell::PaintSmoothRoundRect(
                        dc, thumbRc, thumbRadius, cardFill,
                        true, thumbBg,
                        true, qiewer::editorshell::kDividerColor, std::max(1.0f, scale));
                    DrawLayerRowSCurve(dc, thumbRc, scale);
                } else if (pixelThumbRef) {
                    qiewer::editorshell::PaintSmoothRoundRect(
                        dc, thumbRc, thumbRadius, cardFill,
                        true, qiewer::editorshell::kGroupBg,
                        true, qiewer::editorshell::kDividerColor, std::max(1.0f, scale));
                    auto thumb = CachedLayerThumb(*pixelThumbRef);
                    if (!thumb) RequestLayerThumbAsync(*pixelThumbRef);
                    if (thumb && thumb->width > 0 && thumb->height > 0 && !thumb->bgra.empty()) {
                        const int inset = std::max(1, static_cast<int>(std::lround(scale)));
                        RECT innerRc{thumbRc.left + inset, thumbRc.top + inset,
                            thumbRc.right - inset, thumbRc.bottom - inset};
                        const int tw = std::max(1, static_cast<int>(innerRc.right - innerRc.left));
                        const int th = std::max(1, static_cast<int>(innerRc.bottom - innerRc.top));
                        const int innerRadius = std::max(1, thumbRadiusPx - inset);
                        const int savedClip = SaveDC(dc);
                        HRGN clipRgn = CreateRoundRectRgn(innerRc.left, innerRc.top, innerRc.right + 1, innerRc.bottom + 1,
                            innerRadius * 2, innerRadius * 2);
                        if (clipRgn) SelectClipRgn(dc, clipRgn);
                        const double fit = std::min(static_cast<double>(tw) / thumb->width,
                            static_cast<double>(th) / thumb->height);
                        const int dw = std::max(1, static_cast<int>(std::lround(thumb->width * fit)));
                        const int dh = std::max(1, static_cast<int>(std::lround(thumb->height * fit)));
                        const int dx = static_cast<int>(innerRc.left) + (tw - dw) / 2;
                        const int dy = static_cast<int>(innerRc.top) + (th - dh) / 2;
                        BITMAPINFO bmi{};
                        bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                        bmi.bmiHeader.biWidth = static_cast<LONG>(thumb->width);
                        bmi.bmiHeader.biHeight = -static_cast<LONG>(thumb->height);
                        bmi.bmiHeader.biPlanes = 1;
                        bmi.bmiHeader.biBitCount = 32;
                        bmi.bmiHeader.biCompression = BI_RGB;
                        SetStretchBltMode(dc, HALFTONE);
                        SetBrushOrgEx(dc, 0, 0, nullptr);
                        if (!effectiveVisible) {
                            std::vector<uint8_t> dimmed = thumb->bgra;
                            const uint32_t bgB = GetBValue(cardFill);
                            const uint32_t bgG = GetGValue(cardFill);
                            const uint32_t bgR = GetRValue(cardFill);
                            for (size_t pi = 0; pi + 3 < dimmed.size(); pi += 4) {
                                dimmed[pi + 0] = static_cast<uint8_t>((dimmed[pi + 0] * 45u + bgB * 55u + 50u) / 100u);
                                dimmed[pi + 1] = static_cast<uint8_t>((dimmed[pi + 1] * 45u + bgG * 55u + 50u) / 100u);
                                dimmed[pi + 2] = static_cast<uint8_t>((dimmed[pi + 2] * 45u + bgR * 55u + 50u) / 100u);
                            }
                            StretchDIBits(dc, dx, dy, dw, dh, 0, 0, thumb->width, thumb->height,
                                dimmed.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
                        } else {
                            StretchDIBits(dc, dx, dy, dw, dh, 0, 0, thumb->width, thumb->height,
                                thumb->bgra.data(), &bmi, DIB_RGB_COLORS, SRCCOPY);
                        }
                        if (savedClip > 0) RestoreDC(dc, savedClip);
                        if (clipRgn) DeleteObject(clipRgn);
                    } else {
                        const int iconSize = std::max(12, px(14));
                        const RECT iconRc{(thumbRc.left + thumbRc.right - iconSize) / 2,
                            (thumbRc.top + thumbRc.bottom - iconSize) / 2,
                            (thumbRc.left + thumbRc.right + iconSize) / 2,
                            (thumbRc.top + thumbRc.bottom + iconSize) / 2};
                        qiewer::lucide::Draw(dc, iconRc,
                            isSmartLayer ? qiewer::lucide::Icon::Box :
                            (isAdjustmentLayer ? qiewer::lucide::Icon::SlidersHorizontal : qiewer::lucide::Icon::Image),
                            iconTint, qiewer::lucide::kDefaultStrokeWidth);
                    }
                } else {
                    qiewer::editorshell::PaintSmoothRoundRect(
                        dc, thumbRc, thumbRadius, cardFill,
                        true, thumbBg,
                        true, qiewer::editorshell::kDividerColor, std::max(1.0f, scale));
                    const int iconSize = std::max(12, px(14));
                    const RECT iconRc{(thumbRc.left + thumbRc.right - iconSize) / 2,
                        (thumbRc.top + thumbRc.bottom - iconSize) / 2,
                        (thumbRc.left + thumbRc.right + iconSize) / 2,
                        (thumbRc.top + thumbRc.bottom + iconSize) / 2};
                    const auto fallbackIcon = isShapeLayer ? qiewer::lucide::Icon::Shapes :
                        (isAdjustmentLayer ? qiewer::lucide::Icon::SlidersHorizontal :
                        (isSmartLayer ? qiewer::lucide::Icon::Box : qiewer::lucide::Icon::Square));
                    qiewer::lucide::Draw(dc, iconRc, fallbackIcon,
                        iconTint, qiewer::lucide::kDefaultStrokeWidth);
                }

                // 11x11 DIP mask dot badge on thumbnail bottom-right corner.
                if (UnifiedLayerHasMask(ref)) {
                    const int badgeSize = std::max(9, px(11));
                    const RECT badgeRc{thumbRc.right - badgeSize + px(2), thumbRc.bottom - badgeSize + px(2),
                        thumbRc.right + px(2), thumbRc.bottom + px(2)};
                    DrawLayerRowMaskBadge(dc, badgeRc, scale, cardFill);
                }

                // Right-aligned status badges (lock + short label, italic amber fx) with gap 4 DIP.
                const bool hasProtection = UnifiedLayerHasProtection(ref);
                const bool hasEffects = UnifiedLayerHasEffects(ref);
                int badgeRight = localRow.right - px(8);
                const int badgeGap = px(4);
                const int primaryTop = localRow.top + px(4);
                const int primaryBottom = localRow.top + px(22);
                const int detailTop = localRow.top + px(21);
                const int detailBottom = localRow.top + px(39);

                if (hasProtection) {
                    const std::wstring lockLabel = L"锁定";
                    int textW = px(24);
                    HFONT oldBadgeFont = g_uiSmallFont ? reinterpret_cast<HFONT>(SelectObject(dc, g_uiSmallFont)) : nullptr;
                    SIZE sz{};
                    if (GetTextExtentPoint32W(dc, lockLabel.c_str(), static_cast<int>(lockLabel.size()), &sz))
                        textW = sz.cx;
                    RECT lockTextRc{badgeRight - textW, primaryTop, badgeRight, primaryBottom};
                    SetBkMode(dc, TRANSPARENT);
                    SetTextColor(dc, (listDisabled || readOnlyRow) ? qiewer::editorshell::kTextDisabled : qiewer::editorshell::kTextSecondary);
                    DrawTextW(dc, lockLabel.c_str(), -1, &lockTextRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                    if (oldBadgeFont) SelectObject(dc, oldBadgeFont);
                    badgeRight -= textW + px(2);
                    const int lockIconSize = std::max(10, px(12));
                    const int lockIconTop = (primaryTop + primaryBottom - lockIconSize) / 2;
                    RECT lockIconRc{badgeRight - lockIconSize, lockIconTop, badgeRight, lockIconTop + lockIconSize};
                    qiewer::lucide::Draw(dc, lockIconRc, qiewer::lucide::Icon::LockKeyhole,
                        (listDisabled || readOnlyRow) ? qiewer::editorshell::kTextDisabled : qiewer::editorshell::kNeutralIcon,
                        qiewer::lucide::kDefaultStrokeWidth);
                    badgeRight -= lockIconSize + badgeGap;
                }
                if (hasEffects) {
                    const std::wstring fxLabel = L"fx";
                    int fxW = px(14);
                    HFONT fxFont = g_uiItalicFont ? g_uiItalicFont : g_uiSmallBoldFont;
                    HFONT oldFxFont = fxFont ? reinterpret_cast<HFONT>(SelectObject(dc, fxFont)) : nullptr;
                    SIZE sz{};
                    if (GetTextExtentPoint32W(dc, fxLabel.c_str(), static_cast<int>(fxLabel.size()), &sz))
                        fxW = sz.cx + px(2);
                    RECT fxRc{badgeRight - fxW, primaryTop, badgeRight, primaryBottom};
                    SetBkMode(dc, TRANSPARENT);
                    SetTextColor(dc, (listDisabled || readOnlyRow) ? qiewer::editorshell::kTextDisabled : qiewer::editorshell::kBrandAccent);
                    DrawTextW(dc, fxLabel.c_str(), -1, &fxRc, DT_RIGHT | DT_VCENTER | DT_SINGLELINE);
                    if (oldFxFont) SelectObject(dc, oldFxFont);
                    badgeRight -= fxW + badgeGap;
                }

                const std::wstring primary = UnifiedLayerPrimaryName(ref);
                const std::wstring detail = UnifiedLayerDetailLine(ref);
                const int textLeft = thumbRc.right + px(8);
                RECT primaryRc{textLeft, primaryTop, std::max(textLeft, badgeRight - px(2)), primaryBottom};
                RECT detailRc{textLeft, detailTop, localRow.right - px(8), detailBottom};
                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, (listDisabled || !effectiveVisible) ? qiewer::editorshell::kTextDisabled :
                    (readOnlyRow ? readOnlyNameColor :
                     (selected ? qiewer::editorshell::kToolSelectedText : qiewer::editorshell::kTextPrimary)));
                HFONT primaryFont = (selected && g_uiBoldFont) ? g_uiBoldFont : g_uiFont;
                HFONT oldPrimaryFont = primaryFont ? reinterpret_cast<HFONT>(SelectObject(dc, primaryFont)) : nullptr;
                DrawTextW(dc, primary.c_str(), -1, &primaryRc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                if (oldPrimaryFont) SelectObject(dc, oldPrimaryFont);

                SetTextColor(dc, (listDisabled || readOnlyRow || !effectiveVisible) ? qiewer::editorshell::kTextDisabled :
                    qiewer::editorshell::kTextSecondary);
                HFONT detailFont = g_uiSmallFont ? g_uiSmallFont : g_uiFont;
                HFONT oldDetailFont = detailFont ? reinterpret_cast<HFONT>(SelectObject(dc, detailFont)) : nullptr;
                DrawTextW(dc, detail.c_str(), -1, &detailRc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                if (oldDetailFont) SelectObject(dc, oldDetailFont);

                // Inline pill action buttons inside selected row (anti-aliased against #FBF4EC).
                if (selected && g_doc) {
                    const auto hits = BuildPsdLayerRowActionHits(ref, dis->rcItem);
                    for (size_t i = 0; i < hits.size(); ++i) {
                        const auto& button = hits[i];
                        const RECT btnRc = toRowRect(button.rect);
                        const bool primaryRowAction = IsPrimaryPsdLayerRowAction(button.action);
                        const bool pillHovered = button.enabled &&
                            static_cast<int>(dis->itemID) == g_layerHoverRow &&
                            static_cast<int>(i) == g_layerHoverActionIndex;
                        const COLORREF fillColor = !button.enabled ? qiewer::editorshell::kGroupBg
                            : (pillHovered ? qiewer::editorshell::kBrandHoverFill : qiewer::editorshell::kSurfaceCard);
                        const COLORREF borderColor = !button.enabled ? qiewer::editorshell::kDividerColor
                            : qiewer::editorshell::kBrandLightBorder;
                        const COLORREF textColor = !button.enabled ? qiewer::editorshell::kTextDisabled
                            : (primaryRowAction ? qiewer::editorshell::kPrimarySubmit : qiewer::editorshell::kTextPrimary);
                        qiewer::editorshell::PaintSmoothRoundRect(
                            dc, btnRc, 5.0f * scale, cardFill,
                            true, fillColor, true, borderColor, std::max(1.0f, scale));
                        RECT labelRect = btnRc;
                        SetBkMode(dc, TRANSPARENT);
                        SetTextColor(dc, textColor);
                        HFONT btnFont = (primaryRowAction && g_uiSmallBoldFont)
                            ? g_uiSmallBoldFont : (g_uiSmallFont ? g_uiSmallFont : g_uiFont);
                        HFONT oldBtnFont = btnFont ? reinterpret_cast<HFONT>(SelectObject(dc, btnFont)) : nullptr;
                        DrawTextW(dc, button.label.c_str(), -1, &labelRect,
                            DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS | DT_NOPREFIX);
                        if (oldBtnFont) SelectObject(dc, oldBtnFont);
                    }
                }

                if (buffered) {
                    BitBlt(dis->hDC, dis->rcItem.left, dis->rcItem.top, rowW, rowH, memDc, 0, 0, SRCCOPY);
                    SelectObject(memDc, oldMemBmp);
                }
                if (memBmp) DeleteObject(memBmp);
                if (memDc) DeleteDC(memDc);
                return TRUE;
            }
            if (dis->CtlType == ODT_COMBOBOX) {
                const bool selected = (dis->itemState & ODS_SELECTED) != 0;
                const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
                HBRUSH bg = CreateSolidBrush(selected
                    ? qiewer::editorshell::kBrandLightFill : qiewer::editorshell::kSurfaceCard);
                FillRect(dis->hDC, &dis->rcItem, bg);
                DeleteObject(bg);
                if (dis->itemID != static_cast<UINT>(-1)) {
                    const LRESULT len = SendMessageW(dis->hwndItem, CB_GETLBTEXTLEN, dis->itemID, 0);
                    if (len > 0 && len < 512) {
                        std::wstring text(static_cast<size_t>(len) + 1u, L'\0');
                        SendMessageW(dis->hwndItem, CB_GETLBTEXT, dis->itemID,
                            reinterpret_cast<LPARAM>(text.data()));
                        text.resize(static_cast<size_t>(len));
                        RECT textRc = dis->rcItem;
                        textRc.left += PsdUiPx(hwnd, 9);
                        textRc.right -= PsdUiPx(hwnd, 8);
                        SetBkMode(dis->hDC, TRANSPARENT);
                        SetTextColor(dis->hDC, disabled ? qiewer::editorshell::kTextDisabled
                            : (selected ? qiewer::editorshell::kBrandLightText : qiewer::editorshell::kTextPrimary));
                        HFONT oldComboFont = g_uiFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiFont)) : nullptr;
                        DrawTextW(dis->hDC, text.c_str(), -1, &textRc,
                            DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                        if (oldComboFont) SelectObject(dis->hDC, oldComboFont);
                    }
                }
                return TRUE;
            }
            if (dis->CtlType != ODT_BUTTON) break;
            TrackOwnerDrawButton(dis->hwndItem);
            const int id = static_cast<int>(dis->CtlID);
            bool active = false;
            if (id == IDC_TOOL_SELECT_MOVE) active = g_workspaceTool == PsdWorkspaceTool::SelectMove;
            else if (id == IDC_TOOL_BATCH) active = g_workspaceTool == PsdWorkspaceTool::Batch;
            else if (id == IDC_CLIPPING_MOVE_INDEPENDENT) active = g_clippingMoveMode == PsdClippingMoveMode::Independent;
            else if (id == IDC_CLIPPING_MOVE_LINKED) active = g_clippingMoveMode == PsdClippingMoveMode::Linked;
            else if (id == IDC_TEXT_ALIGN_LEFT) active = CurrentSelectedTextJustification() == 0;
            else if (id == IDC_TEXT_ALIGN_CENTER) active = CurrentSelectedTextJustification() == 2;
            else if (id == IDC_TEXT_ALIGN_RIGHT) active = CurrentSelectedTextJustification() == 1;
            else if (id == IDC_BATCH_COMPARE_BEFORE) active = g_batchSession.compareBefore;
            else if (id == IDC_BATCH_COMPARE_AFTER) active = !g_batchSession.compareBefore;
            else if (id == IDC_BATCH_TYPE_TEXT) active = g_batchSession.typeFilter == 0;
            else if (id == IDC_BATCH_TYPE_IMAGE) active = g_batchSession.typeFilter == 1;
            else if (id == IDC_BATCH_TYPE_ALL) active = g_batchSession.typeFilter == 2;
            const bool pressed = (dis->itemState & ODS_SELECTED) != 0;
            const bool disabled = (dis->itemState & ODS_DISABLED) != 0;
            const bool hovered = !disabled &&
                (g_hoveredOwnerDrawButton == dis->hwndItem ||
                 (dis->itemState & ODS_HOTLIGHT) != 0 || GetCapture() == dis->hwndItem);
            const bool focused = !disabled && (dis->itemState & ODS_FOCUS) != 0;
            wchar_t text[128]{};
            GetWindowTextW(dis->hwndItem, text, static_cast<int>(std::size(text)));
            qiewer::editorshell::ToolGlyph glyph = qiewer::editorshell::ToolGlyph::Select;
            bool drawGlyph = true;
            if (id == IDC_TOOL_SELECT_MOVE) glyph = qiewer::editorshell::ToolGlyph::Select;
            else if (id == IDC_TOOL_BATCH) glyph = qiewer::editorshell::ToolGlyph::Batch;
            else if (id == IDC_UNDO) glyph = qiewer::editorshell::ToolGlyph::Undo;
            else if (id == IDC_REDO) glyph = qiewer::editorshell::ToolGlyph::Redo;
            else if (id == IDC_SAVE_ORIGINAL_BUTTON) glyph = qiewer::editorshell::ToolGlyph::Save;
            else if (id == IDC_SAVE_BUTTON) glyph = qiewer::editorshell::ToolGlyph::SaveCopy;
            else if (id == IDC_IMAGE_EXPORT_BUTTON) glyph = qiewer::editorshell::ToolGlyph::Export;
            else if (id == IDC_FIT_VIEW_BUTTON) glyph = qiewer::editorshell::ToolGlyph::Fit;
            else if (id == IDC_MORE_COMMANDS) glyph = qiewer::editorshell::ToolGlyph::Menu;
            else if (id == IDC_CLOSE_BUTTON) glyph = qiewer::editorshell::ToolGlyph::Exit;
            else drawGlyph = false;

            const UINT dpi = PsdWorkspaceDpi(hwnd);
            const float scale = static_cast<float>(dpi) / 96.0f;
            if (drawGlyph) {
                const bool isHeaderAction = (id == IDC_UNDO || id == IDC_REDO);
                const bool exitAction = wcsncmp(text, L"退出", 2) == 0;
                const auto visual = qiewer::editorshell::ResolveButtonVisual(
                    !disabled, pressed, active, hovered, exitAction);
                const int buttonRadius = std::max(4, PsdUiPx(hwnd, 12));
                qiewer::editorshell::DrawButtonFrame(
                    dis->hDC, dis->rcItem, buttonRadius, visual,
                    isHeaderAction ? qiewer::editorshell::kSurfaceCard : qiewer::editorshell::kPanelColor);
                const int glyphSize = PsdUiPx(hwnd, isHeaderAction ? 16 : qiewer::editorshell::kToolGlyphExtent);
                RECT tr = dis->rcItem;
                RECT glyphRect{(tr.left + tr.right - glyphSize) / 2, (tr.top + tr.bottom - glyphSize) / 2,
                    (tr.left + tr.right + glyphSize) / 2, (tr.top + tr.bottom + glyphSize) / 2};
                qiewer::editorshell::DrawToolGlyph(dis->hDC, glyphRect, visual.text, glyph);
                return TRUE;
            }

            const bool isBatchBoundarySeg = (id == IDC_BATCH_IMG_BOUNDARY_FREE || id == IDC_BATCH_IMG_BOUNDARY_FRAME);
            const bool isBatchFitSeg = (id == IDC_BATCH_IMG_FIT_OPT_0 || id == IDC_BATCH_IMG_FIT_OPT_1 || id == IDC_BATCH_IMG_FIT_OPT_2);
            const bool isImageBoundarySeg = (id == IDC_IMAGE_BOUNDARY_FREE || id == IDC_IMAGE_BOUNDARY_FRAME || isBatchBoundarySeg);
            const bool isImageFitSeg = (id == IDC_IMAGE_FIT_OPT_0 || id == IDC_IMAGE_FIT_OPT_1 || id == IDC_IMAGE_FIT_OPT_2 || isBatchFitSeg);
            bool segActive = active;
            if ((isBatchBoundarySeg || isBatchFitSeg) && g_doc && g_batchSession.activeKey) {
                UnifiedLayerKind bk{}; size_t bi = 0;
                if (DecodeBatchKey(*g_batchSession.activeKey, bk, bi) && bk == UnifiedLayerKind::Image && bi < g_doc->imageLayerCount()) {
                    const auto pitB = g_batchPending.find(*g_batchSession.activeKey);
                    const auto& bImg = g_doc->imageInfo(bi);
                    const bool isFree = (pitB != g_batchPending.end() && pitB->second.freeBoundsOverridden)
                        ? pitB->second.freeBounds : (bImg.containerMode == ContainerMode::Removed);
                    const ImageFitMode curFit = (pitB != g_batchPending.end() && pitB->second.fitModeOverridden)
                        ? pitB->second.fitMode : (isFree ? ImageFitMode::Contain : ImageFitMode::Cover);
                    if (id == IDC_BATCH_IMG_BOUNDARY_FREE) segActive = isFree;
                    else if (id == IDC_BATCH_IMG_BOUNDARY_FRAME) segActive = !isFree;
                    else if (isFree) {
                        segActive = (id == IDC_BATCH_IMG_FIT_OPT_0 && curFit == ImageFitMode::Contain) ||
                                    (id == IDC_BATCH_IMG_FIT_OPT_1 && curFit == ImageFitMode::Cover) ||
                                    (id == IDC_BATCH_IMG_FIT_OPT_2 && curFit == ImageFitMode::Center);
                    } else {
                        segActive = (id == IDC_BATCH_IMG_FIT_OPT_0 && curFit == ImageFitMode::Cover) ||
                                    (id == IDC_BATCH_IMG_FIT_OPT_1 && curFit == ImageFitMode::Contain) ||
                                    (id == IDC_BATCH_IMG_FIT_OPT_2 && curFit == ImageFitMode::Stretch);
                    }
                }
            } else if (g_doc && g_selectedImageLayer >= 0 && static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
                const auto& curImg = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                const bool isFree = curImg.containerMode == ContainerMode::Removed;
                if (id == IDC_IMAGE_BOUNDARY_FREE) segActive = isFree;
                else if (id == IDC_IMAGE_BOUNDARY_FRAME) segActive = !isFree;
                else if (isImageFitSeg) {
                    if (isFree) {
                        segActive = (id == IDC_IMAGE_FIT_OPT_0 && curImg.fitMode == ImageFitMode::Contain) ||
                                    (id == IDC_IMAGE_FIT_OPT_1 && curImg.fitMode == ImageFitMode::Cover) ||
                                    (id == IDC_IMAGE_FIT_OPT_2 && curImg.fitMode == ImageFitMode::Center);
                    } else {
                        segActive = (id == IDC_IMAGE_FIT_OPT_0 && curImg.fitMode == ImageFitMode::Cover) ||
                                    (id == IDC_IMAGE_FIT_OPT_1 && curImg.fitMode == ImageFitMode::Contain) ||
                                    (id == IDC_IMAGE_FIT_OPT_2 && curImg.fitMode == ImageFitMode::Stretch);
                    }
                }
            }
            const bool isSegment = (id == IDC_CLIPPING_MOVE_INDEPENDENT || id == IDC_CLIPPING_MOVE_LINKED || IsTextAlignSegmentId(id) ||
                isImageBoundarySeg || isImageFitSeg ||
                id == IDC_BATCH_COMPARE_BEFORE || id == IDC_BATCH_COMPARE_AFTER ||
                id == IDC_BATCH_TYPE_TEXT || id == IDC_BATCH_TYPE_IMAGE || id == IDC_BATCH_TYPE_ALL);
            const bool isPrimaryCta = (id == IDC_TEXT_CONFIRM || id == IDC_BATCH_CONFIRM ||
                id == IDC_IMAGE_CHOOSE_BUTTON ||
                (id == IDC_CONTAINER_ADJUST && g_imageContentAdjustMode));
            const bool isSoftEmphasis = (id == IDC_IMAGE_CHOOSE_FRAME_BUTTON);
            const bool isColorPicker = (id == IDC_TEXT_COLOR);
            const bool isFilterBtn = (id == IDC_LAYER_FILTER_BUTTON);
            const bool isLockToggleBtn = (id == IDC_CONTAINER_LOCK);
            const bool isExportIconBtn = (id == IDC_IMAGE_EXPORT_BITMAP_BUTTON);
            const bool isSubtleResetBtn = (id == IDC_IMAGE_RESET_BUTTON);
            if (isLockToggleBtn) {
                bool locked = true;
                if (g_editorMode == 1 && g_doc && g_selectedImageLayer >= 0 &&
                    static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
                    locked = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer)).containerAspectLocked;
                } else if (g_editorMode == 0 && g_doc && g_selectedLayer >= 0 &&
                           static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
                    locked = g_doc->info(static_cast<size_t>(g_selectedLayer)).aspectLocked;
                }
                const COLORREF lFill = disabled ? qiewer::editorshell::kGroupBg
                    : pressed ? qiewer::editorshell::kBrandPressedFill
                    : hovered ? qiewer::editorshell::kBrandHoverFill
                    : (locked ? qiewer::editorshell::kBrandLightFill : qiewer::editorshell::kSurfaceCard);
                const COLORREF lBorder = disabled ? qiewer::editorshell::kDividerColor
                    : (locked ? qiewer::editorshell::kBrandLightBorder : qiewer::editorshell::kControlBorder);
                const COLORREF lInk = disabled ? qiewer::editorshell::kTextDisabled
                    : (locked ? qiewer::editorshell::kBrandLightText : qiewer::editorshell::kNeutralIcon);
                qiewer::editorshell::PaintSmoothRoundRect(
                    dis->hDC, dis->rcItem, 5.0f * scale, qiewer::editorshell::kSurfaceCard,
                    true, lFill, true, lBorder, std::max(1.0f, scale));
                const int iconSz = std::max(11, PsdUiPx(hwnd, 13));
                const int cx = (dis->rcItem.left + dis->rcItem.right) / 2;
                const int cy = (dis->rcItem.top + dis->rcItem.bottom) / 2;
                qiewer::lucide::Draw(dis->hDC,
                    RECT{cx - iconSz / 2, cy - iconSz / 2, cx - iconSz / 2 + iconSz, cy - iconSz / 2 + iconSz},
                    locked ? qiewer::lucide::Icon::LockKeyhole : qiewer::lucide::Icon::LockKeyholeOpen,
                    lInk, qiewer::lucide::kDefaultStrokeWidth);
                return TRUE;
            }
            if (isExportIconBtn) {
                const COLORREF eFill = disabled ? qiewer::editorshell::kGroupBg
                    : pressed ? qiewer::editorshell::kBrandPressedFill
                    : hovered ? qiewer::editorshell::kBrandHoverFill
                    : qiewer::editorshell::kSurfaceCard;
                const COLORREF eBorder = disabled ? qiewer::editorshell::kDividerColor
                    : (hovered || pressed) ? qiewer::editorshell::kBrandLightBorder
                    : qiewer::editorshell::kControlBorder;
                const COLORREF eInk = disabled ? qiewer::editorshell::kTextDisabled
                    : (hovered || pressed) ? qiewer::editorshell::kBrandLightText
                    : qiewer::editorshell::kNeutralIcon;
                qiewer::editorshell::PaintSmoothRoundRect(
                    dis->hDC, dis->rcItem, 6.0f * scale, qiewer::editorshell::kSurfaceCard,
                    true, eFill, true, eBorder, std::max(1.0f, scale));
                const int iconSz = std::max(12, PsdUiPx(hwnd, 15));
                const int cx = (dis->rcItem.left + dis->rcItem.right) / 2;
                const int cy = (dis->rcItem.top + dis->rcItem.bottom) / 2;
                qiewer::lucide::Draw(dis->hDC,
                    RECT{cx - iconSz / 2, cy - iconSz / 2, cx - iconSz / 2 + iconSz, cy - iconSz / 2 + iconSz},
                    qiewer::lucide::Icon::Download, eInk, qiewer::lucide::kDefaultStrokeWidth);
                return TRUE;
            }
            if (isSubtleResetBtn) {
                const COLORREF bg = g_inspectorUsesSectionCards
                    ? qiewer::editorshell::kPanelColor : qiewer::editorshell::kSurfaceCard;
                const COLORREF rFill = pressed ? qiewer::editorshell::kGroupBg
                    : hovered ? qiewer::editorshell::kGroupBg : bg;
                const COLORREF rInk = disabled ? qiewer::editorshell::kTextDisabled
                    : (hovered || pressed) ? qiewer::editorshell::kTextPrimary
                    : qiewer::editorshell::kTextSecondary;
                qiewer::editorshell::PaintSmoothRoundRect(
                    dis->hDC, dis->rcItem, 5.0f * scale, bg,
                    true, rFill, false, bg, 1.0f);
                const int iconSz = std::max(11, PsdUiPx(hwnd, 12));
                const int gap = PsdUiPx(hwnd, 5);
                SetBkMode(dis->hDC, TRANSPARENT);
                SetTextColor(dis->hDC, rInk);
                HFONT oldFont = g_uiSmallFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, g_uiSmallFont)) : nullptr;
                RECT mrc{};
                DrawTextW(dis->hDC, text, -1, &mrc, DT_CALCRECT | DT_SINGLELINE | DT_NOPREFIX);
                const int tw = mrc.right - mrc.left;
                const int totalW = iconSz + gap + tw;
                const int sx = (dis->rcItem.left + dis->rcItem.right - totalW) / 2;
                const int cy = (dis->rcItem.top + dis->rcItem.bottom) / 2;
                qiewer::lucide::Draw(dis->hDC,
                    RECT{sx, cy - iconSz / 2, sx + iconSz, cy - iconSz / 2 + iconSz},
                    qiewer::lucide::Icon::RotateCcw, rInk, qiewer::lucide::kDefaultStrokeWidth);
                RECT tr{sx + iconSz + gap, dis->rcItem.top, sx + totalW + 2, dis->rcItem.bottom};
                DrawTextW(dis->hDC, text, -1, &tr, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                if (oldFont) SelectObject(dis->hDC, oldFont);
                return TRUE;
            }
            if (isFilterBtn) {
                const bool filterActive = g_layerView != LayerViewFilter::All;
                const COLORREF fFill = disabled ? qiewer::editorshell::kGroupBg
                    : pressed ? qiewer::editorshell::kBrandPressedFill
                    : hovered ? qiewer::editorshell::kBrandHoverFill
                    : (filterActive ? qiewer::editorshell::kBrandLightFill : qiewer::editorshell::kSurfaceCard);
                const COLORREF fBorder = disabled ? qiewer::editorshell::kDividerColor
                    : (focused ? qiewer::editorshell::kPrimarySubmit
                    : ((pressed || hovered || filterActive) ? qiewer::editorshell::kBrandLightBorder
                    : qiewer::editorshell::kControlBorder));
                const COLORREF fInk = disabled ? qiewer::editorshell::kTextDisabled
                    : ((filterActive || hovered || pressed) ? qiewer::editorshell::kBrandLightText
                    : qiewer::editorshell::kNeutralIcon);
                qiewer::editorshell::PaintSmoothRoundRect(
                    dis->hDC, dis->rcItem, 6.0f * scale, qiewer::editorshell::kPanelColor,
                    true, fFill, true, fBorder, std::max(1.0f, scale));
                const auto fIcon = g_layerView == LayerViewFilter::Text ? qiewer::lucide::Icon::Type
                    : (g_layerView == LayerViewFilter::Image ? qiewer::lucide::Icon::Image
                    : (g_layerView == LayerViewFilter::Smart ? qiewer::lucide::Icon::Box
                    : qiewer::lucide::Icon::TableOfContents));
                const int iconSz = std::max(12, PsdUiPx(hwnd, 14));
                const int chevSz = std::max(8, PsdUiPx(hwnd, 10));
                const int cy = (dis->rcItem.top + dis->rcItem.bottom) / 2;
                const int totalW = iconSz + PsdUiPx(hwnd, 2) + chevSz;
                const int startX = (dis->rcItem.left + dis->rcItem.right - totalW) / 2;
                qiewer::lucide::Draw(dis->hDC,
                    RECT{startX, cy - iconSz / 2, startX + iconSz, cy - iconSz / 2 + iconSz},
                    fIcon, fInk, qiewer::lucide::kDefaultStrokeWidth);
                qiewer::lucide::Draw(dis->hDC,
                    RECT{startX + iconSz + PsdUiPx(hwnd, 2), cy - chevSz / 2,
                         startX + totalW, cy - chevSz / 2 + chevSz},
                    qiewer::lucide::Icon::ChevronDown, fInk, qiewer::lucide::kDefaultStrokeWidth);
                return TRUE;
            }

            COLORREF fillColor = qiewer::editorshell::kSurfaceCard;
            COLORREF borderColor = qiewer::editorshell::kControlBorder;
            COLORREF textColor = qiewer::editorshell::kTextPrimary;
            bool drawBorder = true;
            bool boldText = false;
            float radiusPx = 5.0f * scale;
            if (isSegment) {
                const bool effectiveSegActive = (isImageBoundarySeg || isImageFitSeg) ? segActive : active;
                const auto seg = fasticc::ResolveSegmentVisual(!disabled, effectiveSegActive, hovered, pressed);
                fillColor = seg.drawSurface ? qiewer::editorshell::ToColorRef(seg.background)
                    : qiewer::editorshell::kGroupBg;
                borderColor = seg.drawBorder ? qiewer::editorshell::ToColorRef(seg.border)
                    : qiewer::editorshell::kDividerColor;
                textColor = qiewer::editorshell::ToColorRef(seg.text);
                drawBorder = seg.drawBorder;
                boldText = effectiveSegActive;
                radiusPx = 5.0f * scale;
            } else if (isPrimaryCta) {
                fillColor = disabled
                    ? qiewer::editorshell::ToColorRef(fasticc::UiPalette::kPrimarySubmitDisabled)
                    : pressed ? qiewer::editorshell::kPrimarySubmitPress
                    : hovered ? qiewer::editorshell::kPrimarySubmitHover
                    : qiewer::editorshell::kPrimarySubmit;
                borderColor = fillColor;
                textColor = qiewer::editorshell::kSurfaceCard;
                drawBorder = false;
                boldText = true;
                radiusPx = 6.0f * scale;
            } else if (isSoftEmphasis) {
                fillColor = disabled ? qiewer::editorshell::kGroupBg
                    : pressed ? qiewer::editorshell::kBrandPressedFill
                    : hovered ? qiewer::editorshell::kBrandHoverFill
                    : qiewer::editorshell::kBrandLightFill;
                borderColor = disabled ? qiewer::editorshell::kDividerColor
                    : focused ? qiewer::editorshell::kPrimarySubmit
                    : qiewer::editorshell::kBrandLightBorder;
                textColor = disabled ? qiewer::editorshell::kTextDisabled
                    : qiewer::editorshell::kBrandLightText;
                radiusPx = 6.0f * scale;
            } else {
                fillColor = disabled ? qiewer::editorshell::kGroupBg
                    : pressed ? qiewer::editorshell::kBrandPressedFill
                    : hovered ? qiewer::editorshell::kBrandHoverFill
                    : qiewer::editorshell::kSurfaceCard;
                borderColor = disabled ? qiewer::editorshell::kDividerColor
                    : focused ? qiewer::editorshell::kPrimarySubmit
                    : (pressed || hovered) ? qiewer::editorshell::kBrandLightBorder
                    : qiewer::editorshell::kControlBorder;
                textColor = disabled ? qiewer::editorshell::kTextDisabled
                    : (pressed || hovered) ? qiewer::editorshell::kBrandLightText
                    : qiewer::editorshell::kTextPrimary;
            }
            const COLORREF btnOuterBg = isSegment
                ? qiewer::editorshell::kGroupBg
                : ((IsInspectorCardControl(dis->hwndItem) ||
                    (dis->hwndItem == g_batchImgResetFrameButton && g_batchSession.selectedKeys.size() > 1))
                    ? qiewer::editorshell::kSurfaceCard
                    : qiewer::editorshell::kPanelColor);
            qiewer::editorshell::PaintSmoothRoundRect(
                dis->hDC, dis->rcItem, radiusPx, btnOuterBg,
                true, fillColor, drawBorder, borderColor, std::max(1.0f, scale));

            if (id == IDC_BATCH_PACKAGE_MENU) {
                SetBkMode(dis->hDC, TRANSPARENT);
                SetTextColor(dis->hDC, textColor);
                HFONT drawFont = g_uiFont;
                HFONT oldFont = drawFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, drawFont)) : nullptr;
                const int chevSz = std::max(10, PsdUiPx(hwnd, 12));
                const int padR = PsdUiPx(hwnd, 7);
                RECT textRc{dis->rcItem.left + PsdUiPx(hwnd, 8), dis->rcItem.top,
                    dis->rcItem.right - padR - chevSz - PsdUiPx(hwnd, 2), dis->rcItem.bottom};
                DrawTextW(dis->hDC, text, -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
                if (oldFont) SelectObject(dis->hDC, oldFont);
                const int cy = (dis->rcItem.top + dis->rcItem.bottom) / 2;
                RECT chevRc{dis->rcItem.right - padR - chevSz, cy - chevSz / 2,
                    dis->rcItem.right - padR, cy - chevSz / 2 + chevSz};
                qiewer::lucide::Draw(dis->hDC, chevRc, qiewer::lucide::Icon::ChevronDown,
                    disabled ? qiewer::editorshell::kTextDisabled : textColor,
                    qiewer::lucide::kDefaultStrokeWidth);
                return TRUE;
            }

            SetBkMode(dis->hDC, TRANSPARENT);
            if (isColorPicker) {
                const auto rgbOpt = CurrentSelectedTextLayerRgb();
                const int swatchSize = std::max(10, PsdUiPx(hwnd, 13));
                const int swatchX = dis->rcItem.left + PsdUiPx(hwnd, 8);
                const int swatchY = (dis->rcItem.top + dis->rcItem.bottom - swatchSize) / 2;
                const RECT swatchRc{swatchX, swatchY, swatchX + swatchSize, swatchY + swatchSize};
                const COLORREF swatchColor = rgbOpt
                    ? RGB((*rgbOpt >> 16) & 0xFFu, (*rgbOpt >> 8) & 0xFFu, *rgbOpt & 0xFFu)
                    : qiewer::editorshell::kGroupBg;
                qiewer::editorshell::PaintSmoothRoundRect(
                    dis->hDC, swatchRc, 3.0f * scale, fillColor,
                    true, swatchColor, true,
                    disabled ? qiewer::editorshell::kDividerColor : qiewer::editorshell::kControlBorder,
                    std::max(1.0f, scale));
                const std::wstring hexLabel = rgbOpt ? fasticc::FormatHexRgb(*rgbOpt) : L"—";
                RECT hexRc{swatchRc.right + PsdUiPx(hwnd, 7), dis->rcItem.top,
                    dis->rcItem.right - PsdUiPx(hwnd, 6), dis->rcItem.bottom};
                SetTextColor(dis->hDC, textColor);
                HFONT mono = g_monoFont ? g_monoFont : g_uiFont;
                HFONT oldFont = mono ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, mono)) : nullptr;
                DrawTextW(dis->hDC, hexLabel.c_str(), -1, &hexRc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                if (oldFont) SelectObject(dis->hDC, oldFont);
                return TRUE;
            }

            SetTextColor(dis->hDC, textColor);
            HFONT drawFont = (boldText && g_uiBoldFont) ? g_uiBoldFont : g_uiFont;
            HFONT oldFont = drawFont ? reinterpret_cast<HFONT>(SelectObject(dis->hDC, drawFont)) : nullptr;
            RECT tr = dis->rcItem;
            DrawTextW(dis->hDC, text, -1, &tr,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            if (oldFont) SelectObject(dis->hDC, oldFont);
            return TRUE;
        }

        case WM_CREATE: {
            g_hwnd = hwnd;
            g_propertyScrollBar = nullptr; g_moreCommandsButton = nullptr; g_fitViewButton = nullptr; g_propertyScroll = 0;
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
            g_layerSearchEdit = CreateWindowExW(0, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_SEARCH_EDIT)), nullptr, nullptr);
            SendMessageW(g_layerSearchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索图层名 / 文字内容"));
            fasticc::EnableCenteredEditRoundedBorder(g_layerSearchEdit, qiewer::editorshell::kPanelColor);
            SetWindowSubclass(g_layerSearchEdit, LayerSearchEditSubclassProc, 1, 0);
            ApplyLayerSearchEditMargins(g_layerSearchEdit);
            g_layerViewFilter = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_VIEW_FILTER)), nullptr, nullptr);
            TrackOwnerDrawCombo(g_layerViewFilter);
            for (const wchar_t* name : {L"快速编辑", L"完整图层", L"文字", L"图片", L"智能对象", L"高级/受限", L"受保护"})
                SendMessageW(g_layerViewFilter, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(name));
            SendMessageW(g_layerViewFilter, CB_SETCURSEL, 1, 0);
            g_layerTargetMenu = CreateWindowExW(0, L"BUTTON", L"目标…", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_TARGET_MENU)), nullptr, nullptr);
            TrackOwnerDrawButton(g_layerTargetMenu);
            g_layerFilterButton = CreateWindowExW(0, L"BUTTON", L"", WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_FILTER_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_layerFilterButton);
            g_layerAliasEdit = CreateWindowExW(0, L"EDIT", nullptr,
                WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_ALIAS_EDIT)), nullptr, nullptr);
            SendMessageW(g_layerAliasEdit, EM_SETLIMITTEXT, 128, 0);
            SendMessageW(g_layerAliasEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"快速编辑别名（不改 PSD）"));
            fasticc::EnableCenteredEditRoundedBorder(g_layerAliasEdit, qiewer::editorshell::kPanelColor);
            g_replaceEdit = CreateWindowExW(0, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REPLACE_EDIT)), nullptr, nullptr);
            SendMessageW(g_replaceEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"替换为…"));
            fasticc::EnableCenteredEditRoundedBorder(g_replaceEdit, qiewer::editorshell::kPanelColor);
            g_replaceCurrentButton = CreateWindowExW(0, L"BUTTON", L"替换当前", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REPLACE_CURRENT_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_replaceCurrentButton);
            g_replaceAllButton = CreateWindowExW(0, L"BUTTON", L"全部替换", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_REPLACE_ALL_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_replaceAllButton);

            // v36: one unified layer panel; the right-side editor follows selection type.

            g_layerList = CreateWindowExW(0, L"LISTBOX", nullptr,
                WS_CHILD | WS_VISIBLE | LBS_NOTIFY | LBS_OWNERDRAWVARIABLE | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | WS_VSCROLL,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_LIST)), nullptr, nullptr);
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

            g_layerNameEdit = CreateWindowExW(0, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_NAME_EDIT)), nullptr, nullptr);
            fasticc::EnableCenteredEditRoundedBorder(g_layerNameEdit, qiewer::editorshell::kSurfaceCard);

            g_textContentLabel = CreateWindowExW(0, L"STATIC", L"文字内容",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(2001)), nullptr, nullptr);

            g_textEdit = CreateWindowExW(0, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | WS_VSCROLL | ES_MULTILINE |
                ES_AUTOVSCROLL | ES_WANTRETURN,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TEXT_EDIT)), nullptr, nullptr);
            EnableMultilineEditRoundedBorder(g_textEdit);

            g_textFontLabel = CreateWindowExW(0, L"STATIC", L"字体（仅当前文字层）",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(2002)), nullptr, nullptr);

            g_fontSearchEdit = CreateWindowExW(0, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_SEARCH_EDIT)), nullptr, nullptr);
            SendMessageW(g_fontSearchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索本机字体"));
            fasticc::EnableCenteredEditRoundedBorder(g_fontSearchEdit, qiewer::editorshell::kPanelColor);

            g_fontCombo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS | WS_VSCROLL,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_COMBO)), nullptr, nullptr);
            TrackOwnerDrawCombo(g_fontCombo);

            g_fontSizeLabel = CreateWindowExW(0, L"STATIC", L"字号", WS_CHILD | WS_VISIBLE,
                0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            g_fontSizeMinusButton = CreateWindowExW(0, L"BUTTON", L"−", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_SIZE_MINUS)), nullptr, nullptr);
            TrackOwnerDrawButton(g_fontSizeMinusButton);
            g_fontSizeEdit = CreateWindowExW(0, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_RIGHT, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_SIZE_EDIT)), nullptr, nullptr);
            fasticc::EnableCenteredEditRoundedBorder(g_fontSizeEdit, qiewer::editorshell::kSurfaceCard);
            g_fontSizeTrack = CreateWindowExW(0, TRACKBAR_CLASSW, nullptr,
                WS_CHILD | TBS_HORZ | TBS_NOTICKS, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_SIZE_TRACK)), nullptr, nullptr);
            if (g_fontSizeTrack) {
                SetWindowSubclass(g_fontSizeTrack, ImageScaleTrackSubclassProc, 1, 0);
                SendMessageW(g_fontSizeTrack, TBM_SETRANGE, TRUE, MAKELPARAM(6, 200));
                SendMessageW(g_fontSizeTrack, TBM_SETPOS, TRUE, 16);
            }
            g_fontSizePlusButton = CreateWindowExW(0, L"BUTTON", L"+", WS_CHILD | WS_VISIBLE | BS_OWNERDRAW,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_SIZE_PLUS)), nullptr, nullptr);
            TrackOwnerDrawButton(g_fontSizePlusButton);

            g_fontStatus = CreateWindowExW(0, L"STATIC", L"字体：—",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_STATUS)), nullptr, nullptr);

            g_layerFeatureStatus = CreateWindowExW(0, L"STATIC", L"图层特性：—",
                WS_CHILD | WS_VISIBLE | SS_LEFT,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_LAYER_FEATURE_STATUS)), nullptr, nullptr);

            g_fontAdobeButton = CreateWindowExW(0, L"BUTTON", L"Adobe Fonts",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_ADOBE_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_fontAdobeButton);
            g_fontGoogleButton = CreateWindowExW(0, L"BUTTON", L"Google Fonts",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_GOOGLE_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_fontGoogleButton);
            g_fontWebButton = CreateWindowExW(0, L"BUTTON", L"搜索字体下载",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_FONT_WEB_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_fontWebButton);

            g_imageNameLabel = CreateWindowExW(0, L"STATIC", L"图层名",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            g_imageNameEdit = CreateWindowExW(0, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_NAME_EDIT)), nullptr, nullptr);
            fasticc::EnableCenteredEditRoundedBorder(g_imageNameEdit, qiewer::editorshell::kPanelColor);
            g_imageReplaceLabel = CreateWindowExW(0, L"STATIC", L"替换图片",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            g_imagePathEdit = CreateWindowExW(0, L"EDIT", nullptr,
                WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL | ES_READONLY, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_PATH_EDIT)), nullptr, nullptr);
            fasticc::EnableCenteredEditRoundedBorder(g_imagePathEdit, qiewer::editorshell::kPanelColor);
            g_imageChooseButton = CreateWindowExW(0, L"BUTTON", L"选择图片…",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_CHOOSE_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_imageChooseButton);
            g_imageChooseFrameButton = CreateWindowExW(0, L"BUTTON", L"框内替换",
                WS_CHILD | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_CHOOSE_FRAME_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_imageChooseFrameButton);
            g_imageBoundaryFreeButton = CreateWindowExW(0, L"BUTTON", L"整图显示",
                WS_CHILD | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_BOUNDARY_FREE)), nullptr, nullptr);
            TrackOwnerDrawButton(g_imageBoundaryFreeButton);
            g_imageBoundaryFrameButton = CreateWindowExW(0, L"BUTTON", L"框内裁切",
                WS_CHILD | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_BOUNDARY_FRAME)), nullptr, nullptr);
            TrackOwnerDrawButton(g_imageBoundaryFrameButton);
            g_imageFitOpt0Button = CreateWindowExW(0, L"BUTTON", L"贴合原大小",
                WS_CHILD | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_FIT_OPT_0)), nullptr, nullptr);
            TrackOwnerDrawButton(g_imageFitOpt0Button);
            g_imageFitOpt1Button = CreateWindowExW(0, L"BUTTON", L"铺满",
                WS_CHILD | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_FIT_OPT_1)), nullptr, nullptr);
            TrackOwnerDrawButton(g_imageFitOpt1Button);
            g_imageFitOpt2Button = CreateWindowExW(0, L"BUTTON", L"1:1",
                WS_CHILD | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_FIT_OPT_2)), nullptr, nullptr);
            TrackOwnerDrawButton(g_imageFitOpt2Button);
            g_imageExportBitmapButton = CreateWindowExW(0, L"BUTTON", L"导出原图",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_EXPORT_BITMAP_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_imageExportBitmapButton);
            g_imageFitLabel = CreateWindowExW(0, L"STATIC", L"适配",
                WS_CHILD | WS_VISIBLE, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            g_imageFitCombo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | WS_VISIBLE | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_FIT_COMBO)), nullptr, nullptr);
            TrackOwnerDrawCombo(g_imageFitCombo);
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
                WS_CHILD | WS_VISIBLE | TBS_HORZ | TBS_NOTICKS,
                0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_SCALE_TRACK)), nullptr, nullptr);
            if (g_imageScaleTrack)
                SetWindowSubclass(g_imageScaleTrack, ImageScaleTrackSubclassProc, 1, 0);
            SendMessageW(g_imageScaleTrack, TBM_SETRANGE, TRUE, MAKELPARAM(25, 400));
            SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE, 100);
            g_imageScaleEdit = CreateWindowExW(0, L"EDIT", L"100",
                WS_CHILD | ES_AUTOHSCROLL | ES_RIGHT, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_SCALE_EDIT)), nullptr, nullptr);
            fasticc::EnableCenteredEditRoundedBorder(g_imageScaleEdit, qiewer::editorshell::kSurfaceCard);
            g_imageRotationTrack = CreateWindowExW(0, TRACKBAR_CLASSW, nullptr,
                WS_CHILD | TBS_HORZ | TBS_NOTICKS, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_ROTATION_TRACK)), nullptr, nullptr);
            if (g_imageRotationTrack) {
                SetWindowSubclass(g_imageRotationTrack, ImageScaleTrackSubclassProc, 1, 0);
                SendMessageW(g_imageRotationTrack, TBM_SETRANGE, TRUE, MAKELPARAM(-180, 180));
                SendMessageW(g_imageRotationTrack, TBM_SETPOS, TRUE, 0);
            }
            g_containerRotationTrack = CreateWindowExW(0, TRACKBAR_CLASSW, nullptr,
                WS_CHILD | TBS_HORZ | TBS_NOTICKS, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_CONTAINER_ROTATION_TRACK)), nullptr, nullptr);
            if (g_containerRotationTrack) {
                SetWindowSubclass(g_containerRotationTrack, ImageScaleTrackSubclassProc, 1, 0);
                SendMessageW(g_containerRotationTrack, TBM_SETRANGE, TRUE, MAKELPARAM(-180, 180));
                SendMessageW(g_containerRotationTrack, TBM_SETPOS, TRUE, 0);
            }
            g_imageTransformStatus = CreateWindowExW(0, L"STATIC", L"缩放/位置：—",
                WS_CHILD | WS_VISIBLE | SS_LEFT, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_TRANSFORM_STATUS)), nullptr, nullptr);
            g_imageResetButton = CreateWindowExW(0, L"BUTTON", L"还原此图层",
                WS_CHILD | WS_VISIBLE | BS_OWNERDRAW, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_IMAGE_RESET_BUTTON)), nullptr, nullptr);
            TrackOwnerDrawButton(g_imageResetButton);
            g_imageExportButton = CreateWindowExW(0, L"BUTTON", L"导出图片",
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
            createToolButton(g_toolSelectMoveButton, IDC_TOOL_SELECT_MOVE, L"选择");
            createToolButton(g_toolBatchButton, IDC_TOOL_BATCH, L"批量");
            createToolButton(g_moreCommandsButton, IDC_MORE_COMMANDS, L"更多操作");
            createToolButton(g_textCancelButton, IDC_TEXT_CANCEL, L"取消");
            createToolButton(g_textConfirmButton, IDC_TEXT_CONFIRM, L"应用修改");
            createToolButton(g_undoButton, IDC_UNDO, L"撤回");
            createToolButton(g_redoButton, IDC_REDO, L"重做");
            createToolButton(g_renderToImageButton, IDC_RENDER_TO_IMAGE, L"渲染为图片并编辑");
            createToolButton(g_containerAdjustButton, IDC_CONTAINER_ADJUST, L"调整容器内图片");
            createToolButton(g_containerRemoveButton, IDC_CONTAINER_REMOVE, L"移除容器");
            createToolButton(g_containerRestoreButton, IDC_CONTAINER_RESTORE, L"恢复原容器");
            createToolButton(g_containerLockButton, IDC_CONTAINER_LOCK, L"锁定比例");
            createToolButton(g_clippingIndependentButton, IDC_CLIPPING_MOVE_INDEPENDENT, L"独立移动");
            createToolButton(g_clippingLinkedButton, IDC_CLIPPING_MOVE_LINKED, L"关联移动");
            createToolButton(g_clippingCancelButton, IDC_CLIPPING_MOVE_CANCEL, L"取消");
            createToolButton(g_textColorButton, IDC_TEXT_COLOR, L"颜色");

            auto createCompactEdit = [&](HWND& out, int id, const wchar_t* cue, bool numeric = true) {
                const DWORD alignStyle = numeric ? ES_RIGHT : ES_LEFT;
                out = CreateWindowExW(0, L"EDIT", nullptr,
                    WS_CHILD | ES_AUTOHSCROLL | alignStyle, 0, 0, 0, 0, hwnd,
                    reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)), nullptr, nullptr);
                if (out && cue) SendMessageW(out, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(cue));
                fasticc::EnableCenteredEditRoundedBorder(out, qiewer::editorshell::kSurfaceCard);
            };
            auto createFieldLabel = [&](HWND& out, const wchar_t* text) {
                out = CreateWindowExW(0, L"STATIC", text,
                    WS_CHILD | SS_LEFT | SS_NOPREFIX, 0, 0, 0, 0, hwnd, nullptr, nullptr, nullptr);
            };
            createFieldLabel(g_layerAliasLabel, L"快速别名");
            createFieldLabel(g_imageOffsetXLabel, L"X 偏移");
            createFieldLabel(g_imageOffsetYLabel, L"Y 偏移");
            createFieldLabel(g_imageRotationLabel, L"旋转 (°)");
            createFieldLabel(g_containerXLabel, L"X");
            createFieldLabel(g_containerYLabel, L"Y");
            createFieldLabel(g_containerWLabel, L"W");
            createFieldLabel(g_containerHLabel, L"H");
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

            g_textAutoFitCheck = CreateWindowExW(0, L"BUTTON", L"超框自动缩小",
                WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TEXT_AUTOFIT_CHECK)), nullptr, nullptr);
            createFieldLabel(g_textAutoFitMinLabel, L"最小");
            createCompactEdit(g_textAutoFitMinEdit, IDC_TEXT_AUTOFIT_MIN_EDIT, L"最小", false);
            createFieldLabel(g_textAutoFitMinUnitLabel, L"pt");

            g_textAlignCombo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_TEXT_ALIGN)), nullptr, nullptr);
            TrackOwnerDrawCombo(g_textAlignCombo);
            for (const wchar_t* item : {L"左对齐", L"居中", L"右对齐"})
                SendMessageW(g_textAlignCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
            createToolButton(g_textAlignLeftButton, IDC_TEXT_ALIGN_LEFT, L"左");
            createToolButton(g_textAlignCenterButton, IDC_TEXT_ALIGN_CENTER, L"中");
            createToolButton(g_textAlignRightButton, IDC_TEXT_ALIGN_RIGHT, L"右");

            g_batchSearchEdit = CreateWindowExW(0, L"EDIT", nullptr,
                WS_CHILD | ES_AUTOHSCROLL, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_SEARCH)), nullptr, nullptr);
            SendMessageW(g_batchSearchEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索画面中的文字"));
            fasticc::EnableCenteredEditRoundedBorder(g_batchSearchEdit, qiewer::editorshell::kPanelColor);
            g_batchFilterCombo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_FILTER)), nullptr, nullptr);
            TrackOwnerDrawCombo(g_batchFilterCombo);
            for (const wchar_t* item : {L"全部", L"T文字", L"图片"})
                SendMessageW(g_batchFilterCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
            SendMessageW(g_batchFilterCombo, CB_SETCURSEL, 0, 0);
            g_batchList = CreateWindowExW(0, L"LISTBOX", nullptr,
                WS_CHILD | WS_CLIPSIBLINGS | LBS_NOTIFY | LBS_OWNERDRAWVARIABLE | LBS_HASSTRINGS | LBS_NOINTEGRALHEIGHT | LBS_EXTENDEDSEL | WS_VSCROLL,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_LIST)), nullptr, nullptr);
            SetWindowSubclass(g_batchList, BatchListSubclassProc, 1, 0);
            g_batchOleInitialized = SUCCEEDED(OleInitialize(nullptr));
            if (g_batchOleInitialized) {
                g_batchDropTarget = new BatchRowDropTarget(hwnd);
                if (FAILED(RegisterDragDrop(g_batchList, g_batchDropTarget))) {
                    g_batchDropTarget->Release();
                    g_batchDropTarget = nullptr;
                }
            }
            g_batchTooltip = CreateWindowExW(WS_EX_TOPMOST, TOOLTIPS_CLASSW, nullptr,
                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, CW_USEDEFAULT, CW_USEDEFAULT,
                CW_USEDEFAULT, CW_USEDEFAULT, hwnd, nullptr, nullptr, nullptr);
            if (g_batchTooltip) {
                TOOLINFOW tool{}; tool.cbSize = sizeof(tool);
                tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
                tool.hwnd = hwnd; tool.uId = reinterpret_cast<UINT_PTR>(g_batchList);
                tool.lpszText = LPSTR_TEXTCALLBACKW;
                SendMessageW(g_batchTooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
            }

            g_batchNewContentEdit = CreateWindowExW(0, L"EDIT", L"",
                WS_CHILD | WS_CLIPSIBLINGS | WS_TABSTOP | ES_MULTILINE | ES_AUTOVSCROLL | ES_WANTRETURN,
                0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_NEW_CONTENT)), nullptr, nullptr);
            SendMessageW(g_batchNewContentEdit, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"输入新文案（实时试排）"));
            EnableMultilineEditRoundedBorder(g_batchNewContentEdit, qiewer::editorshell::kPanelColor);
            SetWindowSubclass(g_batchNewContentEdit, BatchNewContentEditSubclassProc, 1, 0);

            createToolButton(g_batchChooseImageButton, IDC_BATCH_CHOOSE_IMAGE, L"选择图片");
            createToolButton(g_batchStageButton, IDC_BATCH_STAGE, L"写入当前行");
            createToolButton(g_batchCancelButton, IDC_BATCH_CANCEL, L"取消批量");
            createToolButton(g_batchConfirmButton, IDC_BATCH_CONFIRM, L"应用");
            createToolButton(g_batchPackageButton, IDC_BATCH_PACKAGE_MENU, L"批量修改");
            createToolButton(g_batchCancelImportButton, IDC_BATCH_CANCEL_IMPORT, L"取消");
            createToolButton(g_batchCompareBeforeButton, IDC_BATCH_COMPARE_BEFORE, L"改前");
            createToolButton(g_batchCompareAfterButton, IDC_BATCH_COMPARE_AFTER, L"改后");
            createToolButton(g_batchTypeTextButton, IDC_BATCH_TYPE_TEXT, L"文本");
            createToolButton(g_batchTypeImageButton, IDC_BATCH_TYPE_IMAGE, L"图片");
            createToolButton(g_batchTypeAllButton, IDC_BATCH_TYPE_ALL, L"全部");
            createToolButton(g_batchShowIssuesButton, IDC_BATCH_SHOW_ISSUES, L"查看问题");
            createToolButton(g_batchNextIssueButton, IDC_BATCH_NEXT_ISSUE, L"下一问题");
            createToolButton(g_batchPropToggleButton, IDC_BATCH_PROP_TOGGLE, L"调整");
            createToolButton(g_batchPropResetRowButton, IDC_BATCH_PROP_RESET_ROW, L"恢复本行");
            createToolButton(g_batchLocateButton, IDC_BATCH_LOCATE_LAYER, L"定位图层");
            createToolButton(g_batchFitCanvasButton, IDC_BATCH_FIT_CANVAS, L"拉回画布");
            createToolButton(g_batchSortButton, IDC_BATCH_SORT_MODE, L"视觉序");
            g_batchAutoClampCheck = CreateWindowExW(0, L"BUTTON", L"自动避免超出画布",
                WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_AUTO_CLAMP_CANVAS)), nullptr, nullptr);
            createToolButton(g_batchImgResetFrameButton, IDC_BATCH_IMG_RESET_FRAME, L"重置构图");

            g_batchReviewFilterCombo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_REVIEW_FILTER)), nullptr, nullptr);
            TrackOwnerDrawCombo(g_batchReviewFilterCombo);
            for (const wchar_t* item : {L"全部条目", L"已修改", L"仅问题"})
                SendMessageW(g_batchReviewFilterCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
            SendMessageW(g_batchReviewFilterCombo, CB_SETCURSEL, 0, 0);

            createFieldLabel(g_batchFontSizeLabel, L"字号");
            createCompactEdit(g_batchFontSizeEdit, IDC_BATCH_FONT_SIZE, L"字号", false);
            createFieldLabel(g_batchFontSizeUnitLabel, L"pt");
            g_batchAutoFitCheck = CreateWindowExW(0, L"BUTTON", L"超框自动缩小",
                WS_CHILD | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_AUTOFIT)), nullptr, nullptr);
            createToolButton(g_batchImgBoundaryFreeButton, IDC_BATCH_IMG_BOUNDARY_FREE, L"整图显示");
            createToolButton(g_batchImgBoundaryFrameButton, IDC_BATCH_IMG_BOUNDARY_FRAME, L"框内裁切");
            createToolButton(g_batchImgFitOpt0Button, IDC_BATCH_IMG_FIT_OPT_0, L"铺满框内");
            createToolButton(g_batchImgFitOpt1Button, IDC_BATCH_IMG_FIT_OPT_1, L"完整放入");
            createToolButton(g_batchImgFitOpt2Button, IDC_BATCH_IMG_FIT_OPT_2, L"拉伸");
            createFieldLabel(g_batchMinFontSizeLabel, L"最小");
            createCompactEdit(g_batchMinFontSizeEdit, IDC_BATCH_MIN_FONT_SIZE, L"最小", false);
            createFieldLabel(g_batchMinFontSizeUnitLabel, L"pt");
            createFieldLabel(g_batchAutoFitHintLabel, L"仅段落框支持");

            g_batchImgFitCombo = CreateWindowExW(0, L"COMBOBOX", nullptr,
                WS_CHILD | CBS_DROPDOWNLIST | CBS_OWNERDRAWFIXED | CBS_HASSTRINGS, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_IMG_FIT)), nullptr, nullptr);
            TrackOwnerDrawCombo(g_batchImgFitCombo);
            for (const wchar_t* item : {L"沿用", L"填满", L"完整显示"})
                SendMessageW(g_batchImgFitCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(item));
            SendMessageW(g_batchImgFitCombo, CB_SETCURSEL, 0, 0);

            g_batchImgScaleTrack = CreateWindowExW(0, TRACKBAR_CLASSW, nullptr,
                WS_CHILD | TBS_HORZ | TBS_NOTICKS, 0, 0, 0, 0, hwnd,
                reinterpret_cast<HMENU>(static_cast<INT_PTR>(IDC_BATCH_IMG_SCALE_TRACK)), nullptr, nullptr);
            SendMessageW(g_batchImgScaleTrack, TBM_SETRANGE, TRUE, MAKELONG(25, 400));
            SendMessageW(g_batchImgScaleTrack, TBM_SETPOS, TRUE, 100);
            createCompactEdit(g_batchImgScaleEdit, IDC_BATCH_IMG_SCALE_EDIT, L"100%", false);
            createCompactEdit(g_batchImgOffsetXEdit, IDC_BATCH_IMG_OFFSET_X, L"X", false);
            createCompactEdit(g_batchImgOffsetYEdit, IDC_BATCH_IMG_OFFSET_Y, L"Y", false);
            createCompactEdit(g_batchImgRotationEdit, IDC_BATCH_IMG_ROTATION, L"旋转°", false);

            // Old form-only helpers are retained internally for parser/backend
            // compatibility but are not part of the unified workspace surface.
            for (HWND obsolete : {g_pathLabel, g_replaceEdit, g_replaceCurrentButton,
                                  g_replaceAllButton, g_fontSearchEdit, g_fontAdobeButton,
                                  g_fontGoogleButton, g_fontWebButton, g_imagePreviewHint}) {
                if (obsolete) ShowWindow(obsolete, SW_HIDE);
            }

            for (HWND c : {g_pathLabel, g_infoLabel, g_closeButton, g_layerFilterButton, g_layerSearchEdit, g_layerViewFilter, g_layerTargetMenu, g_layerAliasEdit, g_replaceEdit,
                           g_replaceCurrentButton, g_replaceAllButton, g_layerList, g_textNameLabel, g_layerNameEdit,
                           g_textContentLabel, g_textEdit, g_textFontLabel, g_fontSearchEdit, g_fontCombo,
                           g_fontSizeLabel, g_fontSizeMinusButton, g_fontSizeEdit, g_fontSizePlusButton, g_fontStatus,
                           g_layerFeatureStatus, g_fontAdobeButton, g_fontGoogleButton, g_fontWebButton,
                           g_imageNameLabel, g_imageNameEdit, g_imageReplaceLabel,
                           g_imagePathEdit, g_imageChooseButton, g_imageExportBitmapButton, g_imageFitLabel, g_imageFitCombo,
                           g_imageStatus, g_imagePreviewHint, g_imageScaleTrack, g_imageScaleEdit, g_fontSizeTrack, g_imageRotationTrack, g_containerRotationTrack, g_imageTransformStatus,
                           g_imageResetButton, g_imageExportButton, g_dirtyStatus, g_saveOriginalButton, g_saveButton,
                           g_toolSelectMoveButton, g_toolBatchButton, g_textCancelButton, g_textConfirmButton, g_undoButton, g_redoButton,
                           g_renderToImageButton, g_containerAdjustButton, g_containerRemoveButton, g_containerRestoreButton,
                           g_containerXEdit, g_containerYEdit, g_containerWEdit, g_containerHEdit, g_containerRotationEdit,
                           g_imageOffsetXEdit, g_imageOffsetYEdit, g_imageRotationEdit,
                           g_imageOffsetXLabel, g_imageOffsetYLabel, g_imageRotationLabel,
                           g_containerXLabel, g_containerYLabel, g_containerWLabel, g_containerHLabel,
                           g_containerRotationLabel, g_layerAliasLabel,
                           g_containerLockButton, g_textColorButton, g_textAlignCombo, g_textAlignLeftButton, g_textAlignCenterButton, g_textAlignRightButton, g_batchSearchEdit, g_batchFilterCombo,
                           g_clippingIndependentButton, g_clippingLinkedButton, g_clippingCancelButton,
                           g_batchList, g_batchNewContentEdit, g_batchChooseImageButton, g_batchStageButton,
                           g_batchCancelButton, g_batchConfirmButton, g_batchPackageButton, g_batchCancelImportButton,
                           g_batchCompareBeforeButton, g_batchCompareAfterButton, g_batchTypeTextButton,
                           g_batchTypeImageButton, g_batchTypeAllButton, g_batchReviewFilterCombo,
                           g_batchShowIssuesButton, g_batchNextIssueButton, g_batchPropToggleButton,
                           g_batchPropResetRowButton, g_batchLocateButton, g_batchFitCanvasButton, g_batchSortButton, g_batchAutoClampCheck,
                           g_batchFontSizeLabel, g_batchFontSizeEdit, g_batchFontSizeUnitLabel,
                           g_batchAutoFitCheck, g_batchMinFontSizeLabel, g_batchMinFontSizeEdit,
                           g_batchMinFontSizeUnitLabel, g_batchAutoFitHintLabel, g_batchImgFitCombo,
                           g_batchImgScaleEdit, g_batchImgOffsetXEdit, g_batchImgOffsetYEdit,
                           g_batchImgRotationEdit, g_batchImgResetFrameButton}) {
                SetUiFont(c);
            }

            for (HWND drawerCtrl : {g_batchNewContentEdit, g_batchFontSizeLabel, g_batchFontSizeEdit,
                                    g_batchFontSizeUnitLabel, g_batchAutoFitCheck, g_batchMinFontSizeLabel,
                                    g_batchMinFontSizeEdit, g_batchMinFontSizeUnitLabel, g_batchAutoFitHintLabel,
                                    g_batchChooseImageButton, g_batchImgFitCombo, g_batchImgScaleTrack,
                                    g_batchImgScaleEdit, g_batchImgOffsetXEdit, g_batchImgOffsetYEdit,
                                    g_batchImgRotationEdit, g_batchImgResetFrameButton, g_batchLocateButton,
                                    g_batchFitCanvasButton, g_batchPropResetRowButton}) {
                if (drawerCtrl) {
                    const LONG_PTR st = GetWindowLongPtrW(drawerCtrl, GWL_STYLE);
                    SetWindowLongPtrW(drawerCtrl, GWL_STYLE, st | WS_CLIPSIBLINGS);
                }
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
            UpdateOwnerDrawComboItemHeights(hwnd);
            UpdateBatchRowHeight(hwnd);
            // Layout() repositions/redraws visible controls and invalidates the
            // backing preview when DPI changes its panel geometry. Avoid a second
            // full workspace erase/repaint here.
            Layout(hwnd);
            QueueViewportRefinement();
            return 0;
#endif

        case WM_APP_PSD_BATCH_EDITOR_BLUR:
            if (static_cast<uint64_t>(wParam) == g_documentGeneration &&
                static_cast<uint64_t>(lParam) == g_sessionGeneration &&
                g_workspaceTool == PsdWorkspaceTool::Batch) {
                if (GetFocus() == g_batchNewContentEdit) return 0;
                EndBatchInlineEdit(true);
                if (g_batchList) InvalidateRect(g_batchList, nullptr, FALSE);
                UpdateBatchFooterAndHeaderUi();
            }
            return 0;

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
            g_batchSession.lastPackageDir.clear();
            g_batchSession.lastSyncedImageSignatures.clear();
            g_pendingTextBaseline.reset();
            g_textEditPending = false;
            g_imageInteractionBaseline.reset();
            g_imageInteractionLayer = -1;
            g_workspaceTool = PsdWorkspaceTool::SelectMove;
            g_imageContentAdjustMode = false;
            if (g_containerAdjustButton) SetWindowTextW(g_containerAdjustButton, L"调整容器内图片");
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
            g_hasDocHeader = true;
            g_docHeaderVersion = result->version;
            g_docHeaderDepth = result->depth;
            g_docHeaderColorMode = result->colorMode;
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
            } else {
                g_imageContentAdjustMode = false;
                if (g_containerAdjustButton) SetWindowTextW(g_containerAdjustButton, L"调整容器内图片");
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

            // Original image thumbnails and text-move proxies are derived from
            // immutable source pixels for this document generation, so other
            // revisions (e.g. eye toggles, renames, transforms) do not stale
            // them. Text thumbnails and image interaction previews remain
            // revision-bound so stale edited pixels cannot appear.
            const bool stale =
                ready->sessionGeneration != g_sessionGeneration ||
                ready->documentGeneration != g_documentGeneration ||
                (ready->revisionBound && ready->revision != g_currentRevision);
            {
                std::lock_guard lock(g_layerThumbMutex);
                g_layerThumbPending.erase(ready->key);
                // An empty thumbnail is a completed attempt for this key too.
                // Otherwise repaint immediately requests it again and can starve
                // the batch debounce timer on documents with empty layers.
                if (!stale && !ready->interactionSourceOnly)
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
                            // Never call LoadImageLayerIntoUi while a drag/interaction
                            // transaction is active: it terminates the baseline mid-drag.
                            if (!g_previewDragging && !g_imageInteractionBaseline) {
                                LoadImageLayerIntoUi(g_selectedImageLayer);
                            }
                            SetPsdOperationStatus(L"图层交互预览已准备完成。");
                        }
                    }
                } else if (g_selectedImageLayer == static_cast<int>(ready->sourceIndex)) {
                    SetPsdOperationStatus(L"无法准备图层交互预览；该图层的变换操作暂时不可用。");
                }
                return 0;
            }

            if (g_layerList) {
                bool invalidatedRow = false;
                for (size_t ri = 0; ri < g_unifiedLayers.size(); ++ri) {
                    const auto& ur = g_unifiedLayers[ri];
                    bool match = (ur.kind == UnifiedLayerKind::Image && ur.sourceIndex == ready->sourceIndex);
                    if (!match && ur.kind == UnifiedLayerKind::Other && !ur.group && g_doc && ur.sourceIndex < g_doc->rawLayerCount()) {
                        const auto raw = g_doc->rawLayerInfo(ur.sourceIndex);
                        match = raw.image_index && *raw.image_index == ready->sourceIndex;
                    }
                    if (match) {
                        InvalidateLayerListRow(g_layerList, static_cast<int>(ri));
                        invalidatedRow = true;
                    }
                }
                if (!invalidatedRow) InvalidateRect(g_layerList, nullptr, FALSE);
            }
            if (g_batchList && IsWindowVisible(g_batchList)) InvalidateRect(g_batchList, nullptr, FALSE);
            return 0;
        }

        case WM_APP_PSD_BATCH_IMPORT_READY: {
            std::unique_ptr<BatchImportAsyncResult> res(reinterpret_cast<BatchImportAsyncResult*>(lParam));
            if (!res) return 0;
            if (g_closing || hwnd != g_hwnd || !IsWindow(hwnd) ||
                res->sessionGeneration != g_sessionGeneration ||
                res->documentGeneration != g_documentGeneration ||
                res->importGeneration != g_batchSession.importGeneration.load(std::memory_order_relaxed)) {
                return 0;
            }
            g_batchSession.importBusy = false;
            if (!res->ok) {
                g_batchSession.statusHint = res->error;
                MessageBoxW(hwnd, res->error.c_str(), res->syncConfirmMode ? L"同步修改" : L"导入替换包", MB_OK | MB_ICONWARNING);
                UpdateBatchFooterAndHeaderUi();
                Layout(hwnd);
                return 0;
            }
            if (res->syncConfirmMode) {
                g_batchSession.lastPackageDir = res->packageDir;
                if (res->stagedEdits.empty()) {
                    std::wstring alertMsg = L"未检测到任何变化。\n\n请先修改并保存「替换清单.xlsx」或更新「图片」文件夹中的图片后再同步。";
                    if (!res->globalWarnings.empty()) {
                        alertMsg += L"\n\n提示：\n";
                        for (size_t i = 0; i < res->globalWarnings.size() && i < 8; ++i) {
                            alertMsg += L"• " + res->globalWarnings[i] + L"\n";
                        }
                    }
                    g_batchSession.statusHint = L"未检测到任何变化";
                    UpdateBatchFooterAndHeaderUi();
                    Layout(hwnd);
                    MessageBoxW(hwnd, alertMsg.c_str(), L"同步修改", MB_OK | MB_ICONWARNING);
                    return 0;
                }
                bool hasErrorItem = false;
                for (const auto& item : res->changeItems) {
                    if (item.isError) { hasErrorItem = true; break; }
                }
                if (hasErrorItem) {
                    std::wstring alertMsg = L"检测到以下问题，暂时无法执行同步替换：\n\n";
                    for (size_t i = 0; i < res->changeItems.size() && i < 12; ++i) {
                        if (res->changeItems[i].isError) {
                            alertMsg += L"• " + res->changeItems[i].summaryLine + L"\n";
                        }
                    }
                    g_batchSession.statusHint = L"同步修改存在错误，未应用";
                    UpdateBatchFooterAndHeaderUi();
                    Layout(hwnd);
                    MessageBoxW(hwnd, alertMsg.c_str(), L"同步修改", MB_OK | MB_ICONWARNING);
                    return 0;
                }
                if (!ShowBatchSyncConfirmDialog(hwnd, res->changeItems, res->layoutChanged, res->layoutMessage, res->globalWarnings)) {
                    g_batchSession.statusHint = L"已取消同步修改";
                    UpdateBatchFooterAndHeaderUi();
                    Layout(hwnd);
                    return 0;
                }
                ApplyBatchEditsDirectly(std::move(res->stagedEdits), std::move(res->imageSignatures), L"批量修改");
                return 0;
            }
            ClearBatchDraftState(true);
            g_batchSession.lastPackageDir = res->packageDir;
            g_batchSession.layoutChangedWarning = res->layoutChanged;
            g_batchPending = std::move(res->stagedEdits);
            if (g_batchPending.empty()) {
                g_batchSession.statusHint = res->globalWarnings.empty()
                    ? L"替换包中没有需要应用的新内容。"
                    : res->globalWarnings.front();
                PopulateBatchList(false);
                Layout(hwnd);
                return 0;
            }
            g_batchSession.compareBefore = false;
            bool hasTextEdit = false, hasImageEdit = false;
            for (const auto& [k, e] : g_batchPending) {
                (void)k;
                if (e.kind == UnifiedLayerKind::Text) hasTextEdit = true;
                else if (e.kind == UnifiedLayerKind::Image) hasImageEdit = true;
            }
            g_batchSession.typeFilter = (!hasTextEdit && hasImageEdit) ? 1 : 0; // 0=文本, 1=图片
            g_batchSession.reviewFilter = 1; // 已修改
            if (g_batchReviewFilterCombo) SendMessageW(g_batchReviewFilterCombo, CB_SETCURSEL, 1, 0);
            if (g_batchSearchEdit) {
                g_loadingUi = true;
                SetWindowTextW(g_batchSearchEdit, L"");
                g_loadingUi = false;
            }
            g_batchSession.activeKey.reset();
            g_batchSession.selectedKeys.clear();
            BuildAndQueueBatchTrial(false);
            PopulateBatchList(false);
            Layout(hwnd);
            if (res->layoutChanged && !res->layoutMessage.empty()) {
                g_batchSession.statusHint = res->layoutMessage;
            }
            SetPsdOperationStatus(L"已导入 " + std::to_wstring(g_batchPending.size()) + L" 项修改，正在生成试排预览…");
            return 0;
        }

        case WM_APP_IMAGE_PREVIEW_READY: {
            std::unique_ptr<PreviewAsyncResult> result(
                reinterpret_cast<PreviewAsyncResult*>(lParam));
            if (!result) return 0;
            if (result->isBatchTrial) {
                const auto previewGeneration = g_previewGeneration.load(std::memory_order_relaxed);
                const bool staleTrial = g_closing || hwnd != g_hwnd || !IsWindow(hwnd) ||
                    result->sessionGeneration != g_sessionGeneration ||
                    result->documentGeneration != g_documentGeneration ||
                    result->revision != g_currentRevision ||
                    result->generation != previewGeneration ||
                    g_workspaceTool != PsdWorkspaceTool::Batch ||
                    result->batchDraftSequence != g_batchSession.draftSequence;
                if (staleTrial) return 0;
                g_previewAsyncPending = false;
                if (!result->batchImageDecodes.empty()) {
                    for (auto& asset : result->batchImageDecodes) {
                        const auto found = g_batchPending.find(asset.key);
                        if (found == g_batchPending.end() || found->second.newContent != asset.path ||
                            found->second.kind != UnifiedLayerKind::Image) continue;
                        found->second.decodedImage = std::move(asset.image);
                        found->second.decodedThumbnail = std::move(asset.thumbnail);
                        found->second.importError = std::move(asset.error);
                    }
                    BuildAndQueueBatchTrial(true);
                    return 0;
                }
                if (!g_readyNotificationPending && !g_psdOpenBusy && !PsdPreviewPending())
                    KillTimer(hwnd, IDT_PSD_ASYNC_RECOVERY);
                if (result->exactReady) {
                    g_batchSession.trialBgra = std::move(result->exactBgra);
                    g_batchSession.trialWidth = result->exactPreview.width;
                    g_batchSession.trialHeight = result->exactPreview.height;
                    g_batchSession.trialOverflowWarnings = std::move(result->overflowWarnings);
                    g_batchSession.trialViewportScene = std::move(result->viewportScene);
                    g_batchSession.trialReadySequence = result->batchDraftSequence;
                    g_batchSession.trialPreviewReady = true;
                    g_batchSession.trialBusy = false;
                    g_batchSession.statusHint.clear();
                    EvaluateBatchOverflowWarningsAgainstBaseline();
                    if (g_batchList) InvalidateRect(g_batchList, nullptr, FALSE);
                    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
                    UpdateBatchFooterAndHeaderUi();
                } else if (result->viewportScene) {
                    g_batchSession.trialViewportScene = std::move(result->viewportScene);
                    if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
                }
                return 0;
            }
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
                const bool sameViewportAlreadyActive = !viewportChanged && result->viewportScene &&
                    g_viewportScene == result->viewportScene &&
                    g_viewportSceneGeneration == result->generation &&
                    !g_imageInteractionBaseline;
                g_viewportScene = viewportChanged ? nullptr : std::move(result->viewportScene);
                g_viewportSceneGeneration = result->generation;
                if (!g_viewportScene) {
                    if (!g_imageInteractionBaseline) g_viewportDragPreview = {};
                    g_viewportCompositor.Reset();
                }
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
                if (g_imagePreview) {
                    if (!sameViewportAlreadyActive || provisional || g_previewDeviceRecovering) {
                        InvalidateRect(g_imagePreview, nullptr, FALSE);
                    } else if (PsdPanelRectVisible(g_inspectorStatusRect)) {
                        InvalidateRect(g_imagePreview, &g_inspectorStatusRect, FALSE);
                    }
                }
                EmitPsdMetricsOutcome(
                    fasticc::PerformanceStage::PsdExactPreview,
                    metricsContext,
                    provisional ? L"provisional" : L"received");
                return 0;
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
            if (wParam == IDT_BATCH_TRIAL_DEBOUNCE) {
                KillTimer(hwnd, IDT_BATCH_TRIAL_DEBOUNCE);
                if (g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft()) {
                    BuildAndQueueBatchTrial(true);
                }
                return 0;
            }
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
            const auto paths = BatchDropPaths(drop);
            const auto firstExt = paths.size() == 1u
                ? Lower(std::filesystem::path(paths.front()).extension().wstring()) : std::wstring{};
            if (g_workspaceTool == PsdWorkspaceTool::Batch && firstExt != L".psd" && firstExt != L".psb") {
                POINT point{};
                const bool clientPoint = DragQueryPoint(drop, &point) != FALSE;
                DragFinish(drop);
                if (!clientPoint) point = POINT{-1, -1};
                HandleBatchFileDrop(paths, point);
                return 0;
            }
            wchar_t path[32768]{};
            if (DragQueryFileW(drop, 0, path, static_cast<UINT>(std::size(path))) > 0) {
                std::filesystem::path p(path);
                auto ext = Lower(p.extension().wstring());
                if (ext == L".psd" || ext == L".psb") {
                    const std::wstring droppedPath(path);
                    DragFinish(drop);
                    if (!ConfirmDiscardOrSaveCurrentPsd(hwnd, true)) return 0;
                    if (!IsWindow(hwnd) || g_closing) return 0;
                    OpenPsd(droppedPath);
                    return 0;
                } else if (PsdCanMutate() && g_editorMode == 1 && g_doc && g_selectedImageLayer >= 0 &&
                           BatchImagePathSupported(p)) {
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
            const HWND trackHwnd = reinterpret_cast<HWND>(lParam);
            if (trackHwnd == g_batchImgScaleTrack && !g_loadingUi && g_doc && g_batchSession.activeKey) {
                const int pct = std::clamp(static_cast<int>(SendMessageW(g_batchImgScaleTrack, TBM_GETPOS, 0, 0)), 25, 400);
                UnifiedLayerKind k{}; size_t idx = 0;
                if (DecodeBatchKey(*g_batchSession.activeKey, k, idx) && k == UnifiedLayerKind::Image && idx < g_doc->imageLayerCount()) {
                    EnsureBatchBaseline();
                    auto& edit = g_batchPending[*g_batchSession.activeKey];
                    edit.kind = UnifiedLayerKind::Image;
                    edit.sourceIndex = idx;
                    edit.enabled = true;
                    edit.transformOverridden = true;
                    if (!edit.fitModeOverridden) edit.fitMode = g_doc->imageInfo(idx).fitMode;
                    edit.userScale = static_cast<double>(pct) / 100.0;
                    if (g_batchImgScaleEdit) {
                        g_loadingUi = true;
                        SetWindowTextW(g_batchImgScaleEdit, (std::to_wstring(pct) + L"%").c_str());
                        g_loadingUi = false;
                    }
                    ScheduleBatchTrialPreview();
                }
                return 0;
            }
            if (trackHwnd == g_fontSizeTrack && !g_loadingUi && g_doc && g_selectedLayer >= 0) {
                const int pt = static_cast<int>(SendMessageW(g_fontSizeTrack, TBM_GETPOS, 0, 0));
                ApplySelectedFontSize(static_cast<double>(pt), true);
                return 0;
            }
            if (trackHwnd == g_imageRotationTrack && !g_loadingUi && g_doc && g_selectedImageLayer >= 0) {
                const int deg = static_cast<int>(SendMessageW(g_imageRotationTrack, TBM_GETPOS, 0, 0));
                const int scrollCode = LOWORD(wParam);
                if (g_imageRotationEdit) {
                    g_loadingUi = true;
                    SetDoubleControl(g_imageRotationEdit, static_cast<double>(deg));
                    g_loadingUi = false;
                }
                if (scrollCode == TB_ENDTRACK || (scrollCode != TB_THUMBTRACK && scrollCode != TB_THUMBPOSITION)) {
                    SendMessageW(hwnd, WM_COMMAND, MAKEWPARAM(IDC_IMAGE_ROTATION, EN_KILLFOCUS),
                        reinterpret_cast<LPARAM>(g_imageRotationEdit));
                }
                return 0;
            }
            if (trackHwnd == g_containerRotationTrack && !g_loadingUi && g_doc &&
                ((g_editorMode == 1 && g_selectedImageLayer >= 0) ||
                 (g_editorMode == 0 && g_selectedLayer >= 0))) {
                const int deg = static_cast<int>(SendMessageW(g_containerRotationTrack, TBM_GETPOS, 0, 0));
                const int scrollCode = LOWORD(wParam);
                if (g_containerRotationEdit) {
                    g_loadingUi = true;
                    SetDoubleControl(g_containerRotationEdit, static_cast<double>(deg));
                    g_loadingUi = false;
                }
                if (scrollCode == TB_ENDTRACK || (scrollCode != TB_THUMBTRACK && scrollCode != TB_THUMBPOSITION)) {
                    ApplyContainerControlsAsOperation();
                }
                return 0;
            }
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
                id == IDC_LAYER_VIEW_FILTER || id == IDC_LAYER_FILTER_BUTTON || id == IDC_LAYER_TARGET_MENU || id == IDC_LAYER_ALIAS_EDIT ||
                id == IDC_TOOL_SELECT_MOVE || id == IDC_TOOL_BATCH || id == IDC_FONT_WEB_BUTTON ||
                id == IDC_FIT_VIEW_BUTTON || id == IDC_BATCH_TYPE_TEXT || id == IDC_BATCH_TYPE_IMAGE ||
                id == IDC_BATCH_TYPE_ALL || id == IDC_BATCH_SEARCH || id == IDC_BATCH_REVIEW_FILTER ||
                id == IDC_BATCH_PROP_TOGGLE || id == IDC_BATCH_LOCATE_LAYER || id == IDC_BATCH_CANCEL_IMPORT ||
                id == IDC_BATCH_COMPARE_BEFORE || id == IDC_BATCH_COMPARE_AFTER ||
                id == IDC_BATCH_SHOW_ISSUES || id == IDC_BATCH_NEXT_ISSUE;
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
                if (id == IDC_UNDO) {
                    if (g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft()) {
                        SetPsdOperationStatus(L"请先应用或取消批量修改");
                        return 0;
                    }
                    UndoPsdOperation();
                    return 0;
                }
                if (id == IDC_REDO) {
                    if (g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft()) {
                        SetPsdOperationStatus(L"请先应用或取消批量修改");
                        return 0;
                    }
                    RedoPsdOperation();
                    return 0;
                }
                if (id == IDC_RENDER_TO_IMAGE) { RenderAsImageAndEdit(); return 0; }
                if (id == IDC_CONTAINER_ADJUST) { SetImageContentAdjustMode(!g_imageContentAdjustMode); return 0; }
                if (id == IDC_CONTAINER_REMOVE) { RemoveCurrentContainer(); Layout(hwnd); return 0; }
                if (id == IDC_CONTAINER_RESTORE) { RestoreCurrentContainer(); Layout(hwnd); return 0; }
                if (id == IDC_CONTAINER_LOCK && g_doc) {
                    if (g_editorMode == 0 && g_selectedLayer >= 0 &&
                        static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
                        auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
                        li.aspectLocked = !li.aspectLocked;
                        InvalidateRect(g_containerLockButton, nullptr, TRUE);
                    } else if (g_selectedImageLayer >= 0 &&
                               static_cast<size_t>(g_selectedImageLayer) < g_doc->imageLayerCount()) {
                        auto& ii = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                        ii.containerAspectLocked = !ii.containerAspectLocked;
                        InvalidateRect(g_containerLockButton, nullptr, TRUE);
                    }
                    return 0;
                }
                if (id == IDC_TEXT_COLOR && g_doc && g_selectedLayer >= 0) {
                    if (g_popupToggleGuard.ConsumePendingSuppress(g_textColorButton)) return 0;
                    const int layerIndex = g_selectedLayer;
                    const auto docGeneration = g_documentGeneration;
                    const auto sessionGeneration = g_sessionGeneration;
                    const auto& li = g_doc->info(static_cast<size_t>(layerIndex));
                    const double origR = li.editedFillR;
                    const double origG = li.editedFillG;
                    const double origB = li.editedFillB;
                    const bool origColorChanged = li.colorChanged;
                    const bool origDirty = li.dirty;
                    const auto toByte = [](double v) noexcept -> std::uint32_t {
                        return static_cast<std::uint32_t>(std::lround(std::clamp(v, 0.0, 1.0) * 255.0));
                    };
                    const std::uint32_t initialRgb =
                        (toByte(origR) << 16) | (toByte(origG) << 8) | toByte(origB);
                    RECT btnRect{};
                    GetWindowRect(g_textColorButton, &btnRect);
                    const POINT anchor{btnRect.left, btnRect.bottom};
                    std::uint32_t chosenRgb = initialRgb;
                    bool previewed = false;
                    const bool applied = fasticc::ShowHslColorPicker(
                        hwnd, GetModuleHandleW(nullptr), anchor, initialRgb, &chosenRgb,
                        [&](std::uint32_t previewRgb) {
                            if (!g_doc || g_closing ||
                                docGeneration != g_documentGeneration ||
                                sessionGeneration != g_sessionGeneration ||
                                layerIndex < 0 ||
                                static_cast<size_t>(layerIndex) >= g_doc->layerCount()) return;
                            auto& editable = g_doc->info(static_cast<size_t>(layerIndex));
                            editable.editedFillR = static_cast<double>((previewRgb >> 16) & 0xFFu) / 255.0;
                            editable.editedFillG = static_cast<double>((previewRgb >> 8) & 0xFFu) / 255.0;
                            editable.editedFillB = static_cast<double>(previewRgb & 0xFFu) / 255.0;
                            RecomputeTextLayerDirty(editable);
                            previewed = true;
                            InvalidateOwnerDrawButton(g_textColorButton);
                            ScheduleExactPreviewAsync();
                        },
                        g_textColorButton);
                    g_popupToggleGuard.OnModalPopupDismissed(g_textColorButton, applied);
                    if (!g_doc || g_closing ||
                        docGeneration != g_documentGeneration ||
                        sessionGeneration != g_sessionGeneration ||
                        layerIndex < 0 ||
                        static_cast<size_t>(layerIndex) >= g_doc->layerCount()) {
                        return 0;
                    }
                    // Restore baseline before BeginPendingTextEdit snapshots undo state
                    // or when the user cancels/presses Esc.
                    {
                        auto& editable = g_doc->info(static_cast<size_t>(layerIndex));
                        editable.editedFillR = origR;
                        editable.editedFillG = origG;
                        editable.editedFillB = origB;
                        editable.colorChanged = origColorChanged;
                        editable.dirty = origDirty;
                    }
                    if (applied) {
                        if (!BeginPendingTextEdit()) {
                            InvalidateOwnerDrawButton(g_textColorButton);
                            if (previewed) ScheduleExactPreviewAsync();
                            return 0;
                        }
                        auto& editable = g_doc->info(static_cast<size_t>(layerIndex));
                        editable.editedFillR = static_cast<double>((chosenRgb >> 16) & 0xFFu) / 255.0;
                        editable.editedFillG = static_cast<double>((chosenRgb >> 8) & 0xFFu) / 255.0;
                        editable.editedFillB = static_cast<double>(chosenRgb & 0xFFu) / 255.0;
                        RecomputeTextLayerDirty(editable);
                        RefreshTextOverflowWarningUi();
                        ScheduleExactPreviewAsync();
                        UpdateDirtyStatus();
                        InvalidateOwnerDrawButton(g_textColorButton);
                    } else if (previewed) {
                        RefreshTextOverflowWarningUi();
                        ScheduleExactPreviewAsync();
                        UpdateDirtyStatus();
                        InvalidateOwnerDrawButton(g_textColorButton);
                    }
                    return 0;
                }
            }

            if (id == IDC_BATCH_SEARCH && code == EN_CHANGE && !g_loadingUi) { EndBatchInlineEdit(true); PopulateBatchList(true); return 0; }
            if (id == IDC_BATCH_FILTER && code == CBN_SELCHANGE && !g_loadingUi) { PopulateBatchList(false); return 0; }
            if (id == IDC_BATCH_REVIEW_FILTER && code == CBN_SELCHANGE && !g_loadingUi) {
                g_batchSession.reviewFilter = std::clamp(static_cast<int>(SendMessageW(g_batchReviewFilterCombo, CB_GETCURSEL, 0, 0)), 0, 2);
                PopulateBatchList(false);
                return 0;
            }
            if (id == IDC_BATCH_NEW_CONTENT && code == EN_CHANGE && !g_loadingUi && !g_batchSession.imeComposing) {
                CommitBatchInlineText();
                return 0;
            }
            if (id == IDC_BATCH_FONT_SIZE && (code == EN_KILLFOCUS || code == EN_CHANGE) && !g_loadingUi && code == EN_KILLFOCUS) {
                const std::wstring s = GetWindowTextString(g_batchFontSizeEdit);
                const double pt = _wtof(s.c_str());
                if (pt >= 6.0 && pt <= 200.0 && g_doc) {
                    EnsureBatchBaseline();
                    const auto targets = g_batchSession.selectedKeys.empty() && g_batchSession.activeKey
                        ? std::unordered_set<size_t>{*g_batchSession.activeKey} : g_batchSession.selectedKeys;
                    for (size_t k : targets) {
                        UnifiedLayerKind kind{}; size_t idx = 0;
                        if (!DecodeBatchKey(k, kind, idx) || kind != UnifiedLayerKind::Text) continue;
                        auto& edit = g_batchPending[k];
                        edit.kind = UnifiedLayerKind::Text;
                        edit.sourceIndex = idx;
                        edit.enabled = true;
                        edit.fontSizeOverridden = true;
                        edit.fontSize = std::clamp(pt, 6.0, 200.0);
                    }
                    BuildAndQueueBatchTrial(true);
                }
                return 0;
            }
            if (id == IDC_BATCH_AUTOFIT && code == BN_CLICKED && g_doc) {
                const bool on = (SendMessageW(g_batchAutoFitCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
                const double minPt = g_batchMinFontSizeEdit ? _wtof(GetWindowTextString(g_batchMinFontSizeEdit).c_str()) : 0.0;
                EnsureBatchBaseline();
                const auto targets = g_batchSession.selectedKeys.empty() && g_batchSession.activeKey
                    ? std::unordered_set<size_t>{*g_batchSession.activeKey} : g_batchSession.selectedKeys;
                for (size_t k : targets) {
                    UnifiedLayerKind kind{}; size_t idx = 0;
                    if (!DecodeBatchKey(k, kind, idx) || kind != UnifiedLayerKind::Text) continue;
                    const auto& li = g_doc->info(idx);
                    if (!li.paragraphText || !li.hasTextBox || !TextVisualEditCapability(*g_doc, idx).supported) continue;
                    auto& edit = g_batchPending[k];
                    edit.kind = UnifiedLayerKind::Text;
                    edit.sourceIndex = idx;
                    edit.enabled = true;
                    edit.autoFitOverridden = true;
                    edit.autoFitEnabled = on;
                    edit.autoFitMinFontSize = minPt >= 6.0 ? minPt : std::max(6.0, std::floor(li.editedFontSize * 0.85));
                }
                BuildAndQueueBatchTrial(true);
                UpdateBatchPropertyControls();
                PositionBatchExpandedControls();
                return 0;
            }
            if (id == IDC_BATCH_MIN_FONT_SIZE && code == EN_KILLFOCUS && !g_loadingUi && g_doc) {
                const double minPt = _wtof(GetWindowTextString(g_batchMinFontSizeEdit).c_str());
                if (minPt >= 6.0 && minPt <= 200.0) {
                    const auto targets = g_batchSession.selectedKeys.empty() && g_batchSession.activeKey
                        ? std::unordered_set<size_t>{*g_batchSession.activeKey} : g_batchSession.selectedKeys;
                    bool any = false;
                    for (size_t k : targets) {
                        auto it = g_batchPending.find(k);
                        if (it != g_batchPending.end() && it->second.autoFitEnabled) {
                            it->second.autoFitMinFontSize = minPt;
                            any = true;
                        }
                    }
                    if (any) BuildAndQueueBatchTrial(true);
                }
                return 0;
            }
            if ((id == IDC_BATCH_IMG_BOUNDARY_FREE || id == IDC_BATCH_IMG_BOUNDARY_FRAME) &&
                code == BN_CLICKED && g_doc && g_batchSession.activeKey) {
                const bool wantFree = (id == IDC_BATCH_IMG_BOUNDARY_FREE);
                EnsureBatchBaseline();
                UnifiedLayerKind bk{}; size_t bi = 0;
                if (DecodeBatchKey(*g_batchSession.activeKey, bk, bi) && bk == UnifiedLayerKind::Image && bi < g_doc->imageLayerCount()) {
                    const auto& img = g_doc->imageInfo(bi);
                    if (wantFree && img.smartObject && !g_doc->canRewriteSmartObjectBounds(bi)) {
                        g_batchSession.statusHint = L"该智能对象暂仅支持框内裁切";
                        UpdateBatchFooterAndHeaderUi();
                        return 0;
                    }
                    auto& edit = g_batchPending[*g_batchSession.activeKey];
                    edit.kind = UnifiedLayerKind::Image;
                    edit.sourceIndex = bi;
                    edit.enabled = true;
                    edit.freeBoundsOverridden = true;
                    edit.freeBounds = wantFree;
                    if (!edit.fitModeOverridden) {
                        edit.fitMode = wantFree ? ImageFitMode::Contain : ImageFitMode::Cover;
                        edit.fitModeOverridden = true;
                    } else if (wantFree && edit.fitMode == ImageFitMode::Stretch) {
                        edit.fitMode = ImageFitMode::Contain;
                    } else if (!wantFree && edit.fitMode == ImageFitMode::Center) {
                        edit.fitMode = ImageFitMode::Contain;
                    }
                }
                BuildAndQueueBatchTrial(true);
                UpdateBatchPropertyControls();
                PositionBatchExpandedControls();
                return 0;
            }
            if ((id == IDC_BATCH_IMG_FIT_OPT_0 || id == IDC_BATCH_IMG_FIT_OPT_1 || id == IDC_BATCH_IMG_FIT_OPT_2) &&
                code == BN_CLICKED && g_doc && g_batchSession.activeKey) {
                EnsureBatchBaseline();
                UnifiedLayerKind bk{}; size_t bi = 0;
                if (DecodeBatchKey(*g_batchSession.activeKey, bk, bi) && bk == UnifiedLayerKind::Image && bi < g_doc->imageLayerCount()) {
                    auto& edit = g_batchPending[*g_batchSession.activeKey];
                    const bool isFree = edit.freeBoundsOverridden
                        ? edit.freeBounds : (g_doc->imageInfo(bi).containerMode == ContainerMode::Removed);
                    edit.kind = UnifiedLayerKind::Image;
                    edit.sourceIndex = bi;
                    edit.enabled = true;
                    edit.fitModeOverridden = true;
                    if (isFree) {
                        edit.fitMode = (id == IDC_BATCH_IMG_FIT_OPT_0) ? ImageFitMode::Contain
                            : (id == IDC_BATCH_IMG_FIT_OPT_1 ? ImageFitMode::Cover : ImageFitMode::Center);
                    } else {
                        edit.fitMode = (id == IDC_BATCH_IMG_FIT_OPT_0) ? ImageFitMode::Cover
                            : (id == IDC_BATCH_IMG_FIT_OPT_1 ? ImageFitMode::Contain : ImageFitMode::Stretch);
                    }
                }
                BuildAndQueueBatchTrial(true);
                UpdateBatchPropertyControls();
                return 0;
            }
            if (id == IDC_BATCH_IMG_FIT && code == CBN_SELCHANGE && !g_loadingUi && g_doc) {
                const int sel = static_cast<int>(SendMessageW(g_batchImgFitCombo, CB_GETCURSEL, 0, 0));
                EnsureBatchBaseline();
                const auto targets = g_batchSession.selectedKeys.empty() && g_batchSession.activeKey
                    ? std::unordered_set<size_t>{*g_batchSession.activeKey} : g_batchSession.selectedKeys;
                for (size_t k : targets) {
                    UnifiedLayerKind kind{}; size_t idx = 0;
                    if (!DecodeBatchKey(k, kind, idx) || kind != UnifiedLayerKind::Image) continue;
                    auto& edit = g_batchPending[k];
                    edit.kind = UnifiedLayerKind::Image;
                    edit.sourceIndex = idx;
                    edit.enabled = true;
                    if (sel == 0) {
                        edit.fitModeOverridden = false;
                    } else {
                        edit.fitModeOverridden = true;
                        edit.fitMode = (sel == 1) ? ImageFitMode::Cover : ImageFitMode::Contain;
                    }
                }
                BuildAndQueueBatchTrial(true);
                return 0;
            }
            if ((id == IDC_BATCH_IMG_SCALE_EDIT || id == IDC_BATCH_IMG_OFFSET_X ||
                 id == IDC_BATCH_IMG_OFFSET_Y || id == IDC_BATCH_IMG_ROTATION) &&
                code == EN_KILLFOCUS && !g_loadingUi && g_batchSession.activeKey && g_doc) {
                UnifiedLayerKind kind{}; size_t idx = 0;
                if (DecodeBatchKey(*g_batchSession.activeKey, kind, idx) && kind == UnifiedLayerKind::Image && idx < g_doc->imageLayerCount()) {
                    EnsureBatchBaseline();
                    auto& edit = g_batchPending[*g_batchSession.activeKey];
                    edit.kind = UnifiedLayerKind::Image;
                    edit.sourceIndex = idx;
                    edit.enabled = true;
                    edit.transformOverridden = true;
                    if (!edit.fitModeOverridden) edit.fitMode = g_doc->imageInfo(idx).fitMode;
                    if (g_batchImgScaleEdit) {
                        std::wstring ss = GetWindowTextString(g_batchImgScaleEdit);
                        const double pct = _wtof(ss.c_str());
                        if (pct >= 25.0 && pct <= 400.0) edit.userScale = pct / 100.0;
                    }
                    if (g_batchImgOffsetXEdit) edit.offsetX = _wtof(GetWindowTextString(g_batchImgOffsetXEdit).c_str());
                    if (g_batchImgOffsetYEdit) edit.offsetY = _wtof(GetWindowTextString(g_batchImgOffsetYEdit).c_str());
                    if (g_batchImgRotationEdit) edit.imageRotation = _wtof(GetWindowTextString(g_batchImgRotationEdit).c_str());
                    BuildAndQueueBatchTrial(true);
                }
                return 0;
            }
            if (id == IDC_BATCH_IMG_RESET_FRAME && code == BN_CLICKED && g_doc) {
                EnsureBatchBaseline();
                const auto targets = g_batchSession.selectedKeys.empty() && g_batchSession.activeKey
                    ? std::unordered_set<size_t>{*g_batchSession.activeKey} : g_batchSession.selectedKeys;
                for (size_t k : targets) {
                    UnifiedLayerKind kind{}; size_t idx = 0;
                    if (!DecodeBatchKey(k, kind, idx) || kind != UnifiedLayerKind::Image) continue;
                    auto& edit = g_batchPending[k];
                    edit.kind = UnifiedLayerKind::Image;
                    edit.sourceIndex = idx;
                    edit.enabled = true;
                    edit.transformOverridden = true;
                    edit.userScale = 1.0;
                    edit.offsetX = 0.0;
                    edit.offsetY = 0.0;
                    edit.imageRotation = 0.0;
                }
                BuildAndQueueBatchTrial(true);
                UpdateBatchPropertyControls();
                return 0;
            }
            if (id == IDC_BATCH_PACKAGE_MENU && code == BN_CLICKED) {
                HMENU menu = CreatePopupMenu();
                if (!menu) return 0;
                AppendMenuW(menu, MF_STRING, 1, L"创建");
                AppendMenuW(menu, MF_STRING, 2, L"同步修改");
                const auto existingDir = ResolveExistingBatchPackageDir();
                if (!existingDir.empty()) {
                    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                    AppendMenuW(menu, MF_STRING, 3, L"打开文件夹");
                }
                RECT r{}; GetWindowRect(g_batchPackageButton, &r);
                const UINT cmd = fasticc::TrackTogglePopupMenuEx(
                    menu, TPM_RIGHTALIGN | TPM_TOPALIGN,
                    r.right, r.bottom, hwnd, g_batchPackageButton, g_popupToggleGuard);
                DestroyMenu(menu);
                if (cmd == 1) CreateBatchPackageAuto(hwnd);
                else if (cmd == 2) SyncBatchPackageAuto(hwnd);
                else if (cmd == 3 && !existingDir.empty()) {
                    ShellExecuteW(hwnd, L"open", existingDir.c_str(), nullptr, nullptr, SW_SHOW);
                }
                return 0;
            }
            if (id == IDC_BATCH_CANCEL_IMPORT && code == BN_CLICKED) {
                g_batchSession.importGeneration.fetch_add(1, std::memory_order_relaxed);
                g_batchSession.importBusy = false;
                g_batchSession.statusHint = L"已取消导入";
                UpdateBatchFooterAndHeaderUi();
                Layout(hwnd);
                return 0;
            }
            if (id == IDC_BATCH_COMPARE_BEFORE && code == BN_CLICKED) {
                g_batchSession.compareBefore = true;
                UpdateBatchFooterAndHeaderUi();
                if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
                return 0;
            }
            if (id == IDC_BATCH_COMPARE_AFTER && code == BN_CLICKED) {
                g_batchSession.compareBefore = false;
                if (BatchHasDraft() && !g_batchSession.trialPreviewReady) BuildAndQueueBatchTrial(true);
                UpdateBatchFooterAndHeaderUi();
                if (g_imagePreview) InvalidateRect(g_imagePreview, nullptr, FALSE);
                return 0;
            }
            if ((id == IDC_BATCH_TYPE_TEXT || id == IDC_BATCH_TYPE_IMAGE) && code == BN_CLICKED) {
                EndBatchInlineEdit(true);
                ClearBatchDropHover();
                g_batchSession.typeFilter = (id == IDC_BATCH_TYPE_IMAGE) ? 1 : 0;
                PopulateBatchList(false);
                Layout(hwnd);
                return 0;
            }
            if (id == IDC_BATCH_SHOW_ISSUES && code == BN_CLICKED) { ShowAllBatchIssues(); return 0; }
            if (id == IDC_BATCH_NEXT_ISSUE && code == BN_CLICKED) { JumpToNextBatchIssue(); return 0; }
            if (id == IDC_BATCH_SORT_MODE && code == BN_CLICKED) {
                EndBatchInlineEdit(true);
                g_batchSession.sortByVisualOrder = !g_batchSession.sortByVisualOrder;
                PopulateBatchList(true);
                UpdateBatchPropertyControls();
                return 0;
            }
            if (id == IDC_BATCH_LIST && code == LBN_SELCHANGE && !g_batchSession.applyingListSelection) {
                const int selCount = static_cast<int>(SendMessageW(g_batchList, LB_GETSELCOUNT, 0, 0));
                g_batchSession.selectedKeys.clear();
                if (selCount > 0) {
                    std::vector<int> selIdx(static_cast<size_t>(selCount));
                    SendMessageW(g_batchList, LB_GETSELITEMS, selCount, reinterpret_cast<LPARAM>(selIdx.data()));
                    for (int r : selIdx) {
                        if (const auto k = BatchRowKey(r)) g_batchSession.selectedKeys.insert(*k);
                    }
                }
                const int caret = static_cast<int>(SendMessageW(g_batchList, LB_GETCARETINDEX, 0, 0));
                if (const auto k = BatchRowKey(caret)) {
                    g_batchSession.activeKey = *k;
                    if (g_batchSession.selectedKeys.size() <= 1) g_batchSession.expandedKey = *k;
                    else g_batchSession.expandedKey.reset();
                } else {
                    g_batchSession.expandedKey.reset();
                }
                if (g_hwnd) SyncBatchListItemHeights(g_hwnd);
                Layout(hwnd);
                UpdateBatchPropertyControls();
                PositionBatchExpandedControls();
                return 0;
            }
            if (id == IDC_BATCH_PROP_TOGGLE && code == BN_CLICKED) {
                if (g_batchSession.activeKey) {
                    const int r = BatchRowForKey(*g_batchSession.activeKey);
                    if (r >= 0) SelectBatchRow(r, true, true);
                }
                return 0;
            }
            if (id == IDC_BATCH_PROP_RESET_ROW && code == BN_CLICKED && g_batchSession.activeKey) {
                ResetBatchRow(*g_batchSession.activeKey);
                return 0;
            }
            if (id == IDC_BATCH_LOCATE_LAYER && code == BN_CLICKED && g_batchSession.activeKey && g_doc) {
                UnifiedLayerKind k{}; size_t idx = 0;
                if (DecodeBatchKey(*g_batchSession.activeKey, k, idx)) {
                    if (auto rect = BatchLayerDocRect(*g_doc, k, idx)) PanCanvasToShowDocRect(*rect, true);
                }
                return 0;
            }
            if (id == IDC_BATCH_FIT_CANVAS && code == BN_CLICKED && g_batchSession.activeKey) {
                PullBatchRowIntoCanvas(*g_batchSession.activeKey);
                return 0;
            }
            if (id == IDC_BATCH_AUTO_CLAMP_CANVAS && code == BN_CLICKED && g_batchAutoClampCheck && g_batchSession.activeKey) {
                const bool on = (SendMessageW(g_batchAutoClampCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
                g_batchSession.autoClampByKey[*g_batchSession.activeKey] = on;
                if (g_batchPending.count(*g_batchSession.activeKey)) BuildAndQueueBatchTrial(true);
                UpdateBatchPropertyControls();
                return 0;
            }
            if (id == IDC_BATCH_CHOOSE_IMAGE && code == BN_CLICKED) { ChooseBatchImage(); return 0; }
            if (id == IDC_BATCH_STAGE && code == BN_CLICKED) { StageBatchCurrentRow(); return 0; }
            if (id == IDC_BATCH_CANCEL && code == BN_CLICKED) {
                EndBatchInlineEdit(false);
                ClearBatchDraftState(true);
                g_batchSession.reviewFilter = 0;
                if (g_batchReviewFilterCombo) SendMessageW(g_batchReviewFilterCombo, CB_SETCURSEL, 0, 0);
                PopulateBatchList(true);
                Layout(hwnd);
                SetPsdOperationStatus(L"已取消批量草稿");
                return 0;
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
                    if (g_layerFilterButton) InvalidateRect(g_layerFilterButton, nullptr, FALSE);
                    ApplyLayerFilterPreserveSelection(true);
                }
                return 0;
            }
            if (id == IDC_LAYER_FILTER_BUTTON && code == BN_CLICKED && PsdCanBrowse()) {
                HMENU menu = CreatePopupMenu();
                if (!menu) return 0;
                const auto addItem = [&](UINT cmdId, const wchar_t* label, LayerViewFilter view) {
                    const UINT flags = MF_STRING | (g_layerView == view ? MF_CHECKED : 0u);
                    AppendMenuW(menu, flags, cmdId, label);
                };
                addItem(1, L"全部图层", LayerViewFilter::All);
                addItem(2, L"文字", LayerViewFilter::Text);
                addItem(3, L"图像", LayerViewFilter::Image);
                addItem(4, L"智能对象", LayerViewFilter::Smart);
                RECT r{};
                GetWindowRect(g_layerFilterButton, &r);
                const UINT cmd = fasticc::TrackTogglePopupMenuEx(
                    menu, 0u, r.left, r.bottom, hwnd, g_layerFilterButton, g_popupToggleGuard);
                DestroyMenu(menu);
                if (cmd >= 1 && cmd <= 4 && PsdCanBrowse()) {
                    const LayerViewFilter next = cmd == 1 ? LayerViewFilter::All
                        : (cmd == 2 ? LayerViewFilter::Text
                        : (cmd == 3 ? LayerViewFilter::Image : LayerViewFilter::Smart));
                    g_layerView = next;
                    if (g_layerViewFilter) {
                        g_loadingUi = true;
                        SendMessageW(g_layerViewFilter, CB_SETCURSEL, static_cast<WPARAM>(next), 0);
                        g_loadingUi = false;
                    }
                    g_revealedLayerStack.reset();
                    InvalidateRect(g_layerFilterButton, nullptr, FALSE);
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
                AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
                AppendMenuW(menu, MF_STRING, 4, L"编辑快速别名…");
                RECT r{}; GetWindowRect(g_layerTargetMenu, &r);
                const UINT cmd = fasticc::TrackTogglePopupMenuEx(
                    menu, 0u, r.left, r.bottom, hwnd, g_layerTargetMenu, g_popupToggleGuard);
                DestroyMenu(menu);
                if (cmd && PsdCanBrowse() && !g_textEditPending &&
                    documentGeneration == g_documentGeneration && sessionGeneration == g_sessionGeneration) {
                    if (cmd == 4) {
                        const auto existing = g_layerAliases.find(ref->stackIndex);
                        const std::wstring currentAlias = existing == g_layerAliases.end() ? L"" : existing->second;
                        std::wstring updatedAlias;
                        if (PromptLayerAliasDialog(hwnd, UnifiedLayerPrimaryName(*ref), currentAlias, updatedAlias)) {
                            if (updatedAlias.empty()) g_layerAliases.erase(ref->stackIndex);
                            else g_layerAliases[ref->stackIndex] = updatedAlias;
                            if (g_layerAliasEdit) {
                                const bool wasLoading = g_loadingUi;
                                g_loadingUi = true;
                                SetWindowTextW(g_layerAliasEdit, updatedAlias.c_str());
                                g_loadingUi = wasLoading;
                            }
                            g_layerViewPreferencesDirty = true;
                            SaveLayerViewPreferences();
                            RefreshUnifiedLayerRow(ref->kind, ref->sourceIndex);
                        }
                    } else {
                        SetQuickLayerTarget(*ref, cmd == 3 ? std::nullopt : std::optional<bool>(cmd == 1));
                    }
                }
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

            if (id == IDC_TEXT_AUTOFIT_CHECK && code == BN_CLICKED && !g_loadingUi &&
                g_doc && g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
                const bool on = (SendMessageW(g_textAutoFitCheck, BM_GETCHECK, 0, 0) == BST_CHECKED);
                const size_t idx = static_cast<size_t>(g_selectedLayer);
                auto& li = g_doc->info(idx);
                li.autoFitEnabled = on;
                if (li.autoFitMinFontSize < 6.0) {
                    li.autoFitMinFontSize = std::max(6.0, std::floor(li.originalFontSize * 0.85));
                }
                if (g_textAutoFitMinEdit) {
                    EnableWindow(g_textAutoFitMinEdit, on ? TRUE : FALSE);
                    SetWindowTextW(g_textAutoFitMinEdit, qiewer::psdbatch::FormatBatchFontSize(li.autoFitMinFontSize).c_str());
                }
                if (on && li.paragraphText && li.hasTextBox && TextVisualEditCapability(*g_doc, idx).supported) {
                    double fitted = 0.0;
                    std::wstring fitErr;
                    if (TryAutoFitTextInDoc(*g_doc, idx, li.autoFitMinFontSize, fitted, fitErr) &&
                        std::fabs(fitted - li.editedFontSize) > 0.05) {
                        if (BeginPendingTextEdit()) {
                            auto& cur = g_doc->info(idx);
                            cur.editedFontSize = fitted;
                            RecomputeTextLayerDirty(cur);
                            g_loadingUi = true;
                            if (g_fontSizeEdit) SetWindowTextW(g_fontSizeEdit, FormatFontSize(fitted).c_str());
                            if (g_fontSizeTrack) SendMessageW(g_fontSizeTrack, TBM_SETPOS, TRUE, std::clamp(static_cast<int>(std::lround(fitted)), 1, 200));
                            g_loadingUi = false;
                            ScheduleExactPreviewAsync();
                            UpdateDirtyStatus();
                        }
                    }
                }
                Layout(hwnd);
                return 0;
            }
            if (id == IDC_TEXT_AUTOFIT_MIN_EDIT && code == EN_KILLFOCUS && !g_loadingUi &&
                g_doc && g_selectedLayer >= 0 && static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
                const size_t idx = static_cast<size_t>(g_selectedLayer);
                auto& li = g_doc->info(idx);
                const double minPt = _wtof(GetWindowTextString(g_textAutoFitMinEdit).c_str());
                if (minPt >= 6.0 && minPt <= 200.0) {
                    li.autoFitMinFontSize = minPt;
                    if (li.autoFitEnabled && li.paragraphText && li.hasTextBox &&
                        TextVisualEditCapability(*g_doc, idx).supported) {
                        double fitted = 0.0;
                        std::wstring fitErr;
                        if (TryAutoFitTextInDoc(*g_doc, idx, minPt, fitted, fitErr) &&
                            std::fabs(fitted - li.editedFontSize) > 0.05) {
                            if (BeginPendingTextEdit()) {
                                auto& cur = g_doc->info(idx);
                                cur.editedFontSize = fitted;
                                RecomputeTextLayerDirty(cur);
                                g_loadingUi = true;
                                if (g_fontSizeEdit) SetWindowTextW(g_fontSizeEdit, FormatFontSize(fitted).c_str());
                                if (g_fontSizeTrack) SendMessageW(g_fontSizeTrack, TBM_SETPOS, TRUE, std::clamp(static_cast<int>(std::lround(fitted)), 1, 200));
                                g_loadingUi = false;
                                ScheduleExactPreviewAsync();
                                UpdateDirtyStatus();
                            }
                        }
                    }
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
                    {
                        // Auto-resize g_textEdit between 2 and 5 visible lines as text wraps/grows.
                        static int s_lastTextLines = -1;
                        static bool s_lastTextScroll = false;
                        RECT curRc{};
                        const int editW = (g_textEdit && GetClientRect(g_textEdit, &curRc) && curRc.right > 20)
                            ? std::max<int>(40, static_cast<int>(curRc.right) - 12) : 200;
                        int wrappedLines = 1;
                        if (HDC hdc = GetDC(g_textEdit)) {
                            HFONT f = g_uiFont ? g_uiFont : static_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));
                            HGDIOBJ oldF = SelectObject(hdc, f);
                            TEXTMETRICW tm{};
                            int lineH = 18;
                            if (GetTextMetricsW(hdc, &tm) && tm.tmHeight > 0) lineH = tm.tmHeight;
                            const std::wstring raw = GetWindowTextString(g_textEdit);
                            if (!raw.empty()) {
                                const std::wstring m = (raw.back() == L'\n') ? (raw + L" ") : raw;
                                RECT calc{0, 0, editW, 0};
                                DrawTextW(hdc, m.c_str(), -1, &calc,
                                    DT_LEFT | DT_WORDBREAK | DT_EDITCONTROL | DT_NOPREFIX | DT_CALCRECT);
                                wrappedLines = std::max(1, (static_cast<int>(calc.bottom - calc.top) + lineH - 2) / lineH);
                            }
                            if (oldF) SelectObject(hdc, oldF);
                            ReleaseDC(g_textEdit, hdc);
                        }
                        const int clampedLines = std::clamp(wrappedLines, 2, 5);
                        const bool needScroll = wrappedLines > 5;
                        if (clampedLines != s_lastTextLines || needScroll != s_lastTextScroll) {
                            s_lastTextLines = clampedLines;
                            s_lastTextScroll = needScroll;
                            Layout(hwnd);
                            if (g_textEdit) SendMessageW(g_textEdit, EM_SCROLLCARET, 0, 0);
                        }
                    }
                    if (li.autoFitEnabled && li.paragraphText && li.hasTextBox &&
                        TextVisualEditCapability(*g_doc, static_cast<size_t>(g_selectedLayer)).supported) {
                        const double minPt = li.autoFitMinFontSize >= 6.0
                            ? li.autoFitMinFontSize
                            : std::max(6.0, std::floor(li.originalFontSize * 0.85));
                        double fitted = 0.0;
                        std::wstring fitErr;
                        if (TryAutoFitTextInDoc(*g_doc, static_cast<size_t>(g_selectedLayer), minPt, fitted, fitErr) &&
                            std::fabs(fitted - li.editedFontSize) > 0.05) {
                            li.editedFontSize = fitted;
                            RecomputeTextLayerDirty(li);
                            g_loadingUi = true;
                            if (g_fontSizeEdit) SetWindowTextW(g_fontSizeEdit, FormatFontSize(fitted).c_str());
                            if (g_fontSizeTrack) SendMessageW(g_fontSizeTrack, TBM_SETPOS, TRUE, std::clamp(static_cast<int>(std::lround(fitted)), 1, 200));
                            g_loadingUi = false;
                        }
                    }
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

            if (id == IDC_FONT_SIZE_EDIT && code == EN_KILLFOCUS && !g_loadingUi &&
                g_doc && g_selectedLayer >= 0) {
                double value = 0.0;
                if (ParseFontSizeText(GetWindowTextString(g_fontSizeEdit), value))
                    ApplySelectedFontSize(value, true);
                if (g_textEditPending) ConfirmPendingTextEdit();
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
            if (IsTextAlignSegmentId(id) && code == BN_CLICKED && !g_loadingUi && g_doc && g_selectedLayer >= 0) {
                fasticc::ScopedPerformanceStage timing(
                    fasticc::PerformanceStage::PsdTextInput,
                    CurrentPsdMetricsContext(
                        g_previewGeneration.load(std::memory_order_relaxed), g_selectedLayer));
                if (!BeginPendingTextEdit()) return 0;
                const int justification = id == IDC_TEXT_ALIGN_RIGHT ? 1 : (id == IDC_TEXT_ALIGN_CENTER ? 2 : 0);
                auto& li = g_doc->info(static_cast<size_t>(g_selectedLayer));
                li.editedJustification = justification;
                if (g_textAlignCombo) {
                    const int comboSel = justification == 1 ? 2 : (justification == 2 ? 1 : 0);
                    SendMessageW(g_textAlignCombo, CB_SETCURSEL, comboSel, 0);
                }
                RecomputeTextLayerDirty(li);
                RefreshTextOverflowWarningUi();
                ScheduleExactPreviewAsync();
                UpdateDirtyStatus();
                InvalidateOwnerDrawButton(g_textAlignLeftButton);
                InvalidateOwnerDrawButton(g_textAlignCenterButton);
                InvalidateOwnerDrawButton(g_textAlignRightButton);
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

            if (id == IDC_IMAGE_SCALE_EDIT && code == EN_KILLFOCUS && !g_loadingUi && g_doc && g_imageScaleTrack) {
                double pct = 0.0;
                if (ParseDoubleControl(g_imageScaleEdit, pct)) {
                    const int clamped = std::clamp(static_cast<int>(std::lround(pct)), 25, 400);
                    SendMessageW(g_imageScaleTrack, TBM_SETPOS, TRUE, clamped);
                    SendMessageW(hwnd, WM_HSCROLL, MAKEWPARAM(TB_ENDTRACK, 0),
                        reinterpret_cast<LPARAM>(g_imageScaleTrack));
                }
                return 0;
            }
            if ((id == IDC_CONTAINER_X || id == IDC_CONTAINER_Y || id == IDC_CONTAINER_W ||
                 id == IDC_CONTAINER_H || id == IDC_CONTAINER_ROTATION) && code == EN_KILLFOCUS && !g_loadingUi) {
                ApplyContainerControlsAsOperation();
                return 0;
            }

            if (id == IDC_IMAGE_CHOOSE_BUTTON && code == BN_CLICKED) {
                ChooseReplacementImage(true);
                return 0;
            }
            if (id == IDC_IMAGE_CHOOSE_FRAME_BUTTON && code == BN_CLICKED) {
                ChooseReplacementImage(false);
                return 0;
            }
            if (id == IDC_IMAGE_BOUNDARY_FREE && code == BN_CLICKED) {
                SwitchCurrentImageBoundaryMode(true);
                return 0;
            }
            if (id == IDC_IMAGE_BOUNDARY_FRAME && code == BN_CLICKED) {
                SwitchCurrentImageBoundaryMode(false);
                return 0;
            }
            if ((id == IDC_IMAGE_FIT_OPT_0 || id == IDC_IMAGE_FIT_OPT_1 || id == IDC_IMAGE_FIT_OPT_2) &&
                code == BN_CLICKED && g_doc && g_selectedImageLayer >= 0) {
                const auto& curImg = g_doc->imageInfo(static_cast<size_t>(g_selectedImageLayer));
                const bool isFree = curImg.containerMode == ContainerMode::Removed;
                ImageFitMode mode = ImageFitMode::Contain;
                if (isFree) {
                    if (id == IDC_IMAGE_FIT_OPT_0) mode = ImageFitMode::Contain;
                    else if (id == IDC_IMAGE_FIT_OPT_1) mode = ImageFitMode::Cover;
                    else mode = ImageFitMode::Center;
                } else {
                    if (id == IDC_IMAGE_FIT_OPT_0) mode = ImageFitMode::Cover;
                    else if (id == IDC_IMAGE_FIT_OPT_1) mode = ImageFitMode::Contain;
                    else mode = ImageFitMode::Stretch;
                }
                ApplyCurrentImageFitMode(mode);
                return 0;
            }
            if (id == IDC_IMAGE_EXPORT_BITMAP_BUTTON && code == BN_CLICKED) {
                if (g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft()) {
                    SetPsdOperationStatus(L"请先应用或取消批量修改");
                    return 0;
                }
                ExportSelectedImageLayerBitmap();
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
                if (g_editorMode == 0 && g_doc && g_selectedLayer >= 0 &&
                    static_cast<size_t>(g_selectedLayer) < g_doc->layerCount()) {
                    const size_t textIdx = static_cast<size_t>(g_selectedLayer);
                    UnifiedLayerRef textRef{UnifiedLayerKind::Text, textIdx, g_doc->info(textIdx).stackIndex, 0, false};
                    RunPsdLayerRowAction(textRef, PsdLayerRowAction::Reset);
                } else {
                    ResetCurrentImageTransform();
                }
                return 0;
            }

            if (id == IDC_FIT_VIEW_BUTTON && code == BN_CLICKED) {
                if (std::fabs(g_canvasZoom - 1.0) > 1e-9 || std::fabs(g_canvasPanX) > 0.01 || std::fabs(g_canvasPanY) > 0.01) {
                    g_canvasZoom = 1.0;
                    g_canvasPanX = 0.0;
                    g_canvasPanY = 0.0;
                    QueueViewportRefinement();
                    if (g_imagePreview) InvalidateRect(g_imagePreview, &g_canvasRect, FALSE);
                }
                return 0;
            }

            if (id == IDC_IMAGE_EXPORT_BUTTON && code == BN_CLICKED) {
                if (g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft()) {
                    SetPsdOperationStatus(L"请先应用或取消批量修改");
                    return 0;
                }
                ExportImageModulePreview();
                return 0;
            }

            if (id == IDC_SAVE_ORIGINAL_BUTTON && code == BN_CLICKED) {
                if (g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft()) {
                    SetPsdOperationStatus(L"请先应用或取消批量修改");
                    return 0;
                }
                SaveOriginalDocument();
                return 0;
            }
            if ((code == CBN_DROPDOWN || code == CBN_CLOSEUP) && lParam) {
                InvalidateRect(reinterpret_cast<HWND>(lParam), nullptr, FALSE);
            }
            if (id == IDC_SAVE_BUTTON && code == BN_CLICKED) {
                if (g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft()) {
                    SetPsdOperationStatus(L"请先应用或取消批量修改");
                    return 0;
                }
                SaveDocument();
                return 0;
            }
            break;
        }

        case WM_NOTIFY: {
            auto* hdr = reinterpret_cast<NMHDR*>(lParam);
            if (hdr && hdr->hwndFrom == g_batchTooltip && hdr->code == TTN_NEEDTEXTW) {
                auto* display = reinterpret_cast<NMTTDISPINFOW*>(lParam);
                display->lpszText = const_cast<LPWSTR>(L"单击展开参数；选中后 Ctrl+V 直接替换文字；点输入框或 F2 手动编辑；双击定位画布。");
                return 0;
            }
            if (hdr && hdr->code == NM_CUSTOMDRAW &&
                (hdr->hwndFrom == g_imageScaleTrack || hdr->hwndFrom == g_fontSizeTrack ||
                 hdr->hwndFrom == g_imageRotationTrack || hdr->hwndFrom == g_containerRotationTrack)) {
                return qiewer::editorshell::DrawPropertyTrackbar(
                    reinterpret_cast<const NMCUSTOMDRAW*>(lParam),
                    static_cast<int>(PsdWorkspaceDpi(hwnd)),
                    qiewer::editorshell::kSurfaceCard);
            }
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
            if (wParam == VK_RETURN && PsdImageContentAdjustActive()) {
                SetImageContentAdjustMode(false, true);
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                if (g_previewDragging || g_imageInteractionBaseline) {
                    CancelPsdImageInteraction();
                    return 0;
                }
                if (CanCancelFailedTextEdit()) { CancelPendingTextEdit(); return 0; }
                if (g_textEditPending) { CancelPendingTextEdit(); return 0; }
                if (PsdImageContentAdjustActive()) {
                    SetImageContentAdjustMode(false);
                    return 0;
                }
                if (g_workspaceTool == PsdWorkspaceTool::Batch) {
                    if (BatchHasDraft()) {
                        ClearBatchDraftState(true);
                        PopulateBatchList(true);
                        Layout(hwnd);
                    } else {
                        SetWorkspaceTool(PsdWorkspaceTool::SelectMove);
                    }
                    return 0;
                }
                SendMessageW(hwnd, WM_CLOSE, 0, 0);
                return 0;
            }
            if (ctrl && wParam == 'F' && g_workspaceTool == PsdWorkspaceTool::Batch && g_batchSearchEdit) {
                SetFocus(g_batchSearchEdit);
                SendMessageW(g_batchSearchEdit, EM_SETSEL, 0, -1);
                return 0;
            }
            if (ctrl && wParam == 'V' && g_workspaceTool == PsdWorkspaceTool::Batch && g_batchSession.activeKey) {
                HWND focused = GetFocus();
                wchar_t cls[32]{};
                if (focused) GetClassNameW(focused, cls, 32);
                if (_wcsicmp(cls, L"EDIT") != 0 &&
                    TryPasteClipboardIntoBatchRow(*g_batchSession.activeKey)) {
                    return 0;
                }
            }
            if (ctrl && ((shift && wParam == 'Z') || wParam == 'Y')) {
                if (g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft()) {
                    SetPsdOperationStatus(L"请先应用或取消批量修改");
                    return 0;
                }
                RedoPsdOperation();
                return 0;
            }
            if (ctrl && wParam == 'Z') {
                if (g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft()) {
                    SetPsdOperationStatus(L"请先应用或取消批量修改");
                    return 0;
                }
                UndoPsdOperation();
                return 0;
            }
            if (ctrl && wParam == 'S') {
                if (g_workspaceTool == PsdWorkspaceTool::Batch && BatchHasDraft()) {
                    SetPsdOperationStatus(L"请先应用或取消批量修改");
                    return 0;
                }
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
            if (!ConfirmDiscardOrSaveCurrentPsd(hwnd, false)) return 0;
            BeginPsdExitAnimation(hwnd);
            return 0;

        case WM_DESTROY: {
            EndBatchInlineEdit(false);
            ClearBatchDropHover();
            if (g_batchDropTarget) {
                RevokeDragDrop(g_batchList);
                g_batchDropTarget->Release();
                g_batchDropTarget = nullptr;
            }
            if (g_batchOleInitialized) { OleUninitialize(); g_batchOleInitialized = false; }
            g_batchTooltip = nullptr;
            SaveLayerViewPreferences();
            KillTimer(hwnd, IDT_PSD_FONT_CATALOG);
            KillTimer(hwnd, IDT_PSD_TEXT_FONT_STATUS);
            KillTimer(hwnd, IDT_BATCH_TRIAL_DEBOUNCE);
            g_batchSession.importGeneration.fetch_add(1, std::memory_order_relaxed);
            if (g_batchSession.importWorker.joinable()) g_batchSession.importWorker.detach();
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
            if (g_imagePreview) KillTimer(g_imagePreview, IDT_BATCH_MODE_TOAST);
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
            if (g_uiBoldFont) {
                DeleteObject(g_uiBoldFont);
                g_uiBoldFont = nullptr;
            }
            if (g_uiSmallFont) {
                DeleteObject(g_uiSmallFont);
                g_uiSmallFont = nullptr;
            }
            if (g_uiSmallBoldFont) {
                DeleteObject(g_uiSmallBoldFont);
                g_uiSmallBoldFont = nullptr;
            }
            if (g_uiItalicFont) {
                DeleteObject(g_uiItalicFont);
                g_uiItalicFont = nullptr;
            }
            if (g_monoFont) {
                DeleteObject(g_monoFont);
                g_monoFont = nullptr;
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
            g_hoveredOwnerDrawCombo = nullptr;
            g_layerHoverRow = -1;
            g_layerHoverActionIndex = -1;
            g_layerHoverEyeRow = -1;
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
