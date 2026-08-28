// PR01 ViewerApp physical split: private implementation fragment.
// Included inside class ViewerApp; this file is not an independent translation unit.

// PR01_MOVED: UpdateRedactControlText
    void UpdateRedactControlText() {
        // Fill and brush size are visual controls: a swatch and a real slider.
        // Keep captions empty so owner-draw never fights those compact visuals.
        if (redactFillButton_) SetControlTextIfChanged(redactFillButton_, L"");
        if (redactBrushSizeButton_) SetControlTextIfChanged(redactBrushSizeButton_, L"");
        if (redactFillButton_) InvalidateRect(redactFillButton_, nullptr, FALSE);
        if (redactBrushSizeButton_) InvalidateRect(redactBrushSizeButton_, nullptr, FALSE);
    }

// PR01_MOVED: ShowRedactFillMenu
    void ShowRedactFillMenu() {
        if (!IsRedactMode() || !redactFillButton_) return;

        // Redact fill is a compact choice control, not a canvas-covering command
        // palette. Use the native popup-menu layout so DPI scaling stays compact
        // and Windows automatically keeps the list inside the current monitor.
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        const auto append = [this, menu](UINT command, fasticc::RedactEffectKind kind, const wchar_t* label) {
            UINT flags = MF_STRING;
            if (redactEffect_ == kind) flags |= MF_CHECKED;
            AppendMenuW(menu, flags, command, label);
        };
        append(kRedactFillRed, fasticc::RedactEffectKind::SolidRed, L"红色");
        append(kRedactFillGreen, fasticc::RedactEffectKind::SolidGreen, L"绿色");
        append(kRedactFillBlack, fasticc::RedactEffectKind::SolidBlack, L"黑色");
        append(kRedactFillWhite, fasticc::RedactEffectKind::SolidWhite, L"白色");
        append(kRedactFillMosaic, fasticc::RedactEffectKind::Mosaic, L"马赛克");
        append(kRedactFillBlur, fasticc::RedactEffectKind::Blur, L"模糊");

        RECT button{};
        GetWindowRect(redactFillButton_, &button);
        SetForegroundWindow(hwnd_);
        const UINT selected = TrackPopupMenuEx(
            menu,
            TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_RIGHTBUTTON | TPM_RETURNCMD | TPM_NONOTIFY,
            button.left, button.top, hwnd_, nullptr);
        DestroyMenu(menu);
        if (selected != 0u) {
            SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(selected, 0), 0);
        }
    }

// PR01_MOVED: RedactBrushRadiusFromSlider
    float RedactBrushRadiusFromSlider(int value) const noexcept {
        const float t = static_cast<float>(std::clamp(value, kRedactBrushSliderMinimum, kRedactBrushSliderMaximum)) /
            static_cast<float>(kRedactBrushSliderMaximum - kRedactBrushSliderMinimum);
        // Exponential radius mapping gives the small-size end much finer control.
        // Radius is expressed as a fraction of the shorter displayed image edge.
        constexpr float kMinimumRadius = 0.0025f;
        constexpr float kMaximumRadius = 0.1200f;
        return kMinimumRadius * std::pow(kMaximumRadius / kMinimumRadius, t);
    }

// PR01_MOVED: SetRedactBrushDiameterPercent
    void SetRedactBrushDiameterPercent(int value) {
        const int clamped = std::clamp(value, kRedactBrushSliderMinimum, kRedactBrushSliderMaximum);
        if (redactBrushDiameterPercent_ == clamped && redactBrushRadius_ > 0.0f) return;
        redactBrushDiameterPercent_ = clamped;
        redactBrushRadius_ = RedactBrushRadiusFromSlider(clamped);
        EnsureRedactBrushPreviewPoint();
        if (redactBrushSizeButton_) InvalidateRect(redactBrushSizeButton_, nullptr, FALSE);
        if (IsRedactMode() && redactTool_ == fasticc::RedactToolKind::Brush) InvalidateImageViewport();
    }

// PR01_MOVED: RedactBrushPercentFromSliderX
    int RedactBrushPercentFromSliderX(int x) const {
        if (!redactBrushSizeButton_) return redactBrushDiameterPercent_;
        RECT client{};
        GetClientRect(redactBrushSizeButton_, &client);
        const int left = Ui(10);
        const int right = std::max(left + 1, static_cast<int>(client.right) - Ui(10));
        const float t = std::clamp(
            static_cast<float>(x - left) / static_cast<float>(right - left), 0.0f, 1.0f);
        return kRedactBrushSliderMinimum + static_cast<int>(std::lround(
            t * static_cast<float>(kRedactBrushSliderMaximum - kRedactBrushSliderMinimum)));
    }

// PR01_MOVED: SetRedactTool
    void SetRedactTool(fasticc::RedactToolKind tool) {
        if (!IsRedactMode() || redactTool_ == tool) return;
        redactTool_ = tool;
        EndRedactBrushSizeScrub();
        if (tool == fasticc::RedactToolKind::Brush) EnsureRedactBrushPreviewPoint();
        for (HWND control : {redactRectButton_, redactLassoButton_, redactBrushButton_, redactBrushSizeButton_}) {
            if (!control) continue;
            SendMessageW(control, BM_SETSTATE, FALSE, 0);
            RedrawWindow(control, nullptr, nullptr,
                RDW_INVALIDATE | RDW_ERASE | RDW_UPDATENOW);
        }
        LayoutToolbarButtons();
        UpdateToolbarState();
        InvalidateToolbarPanel();
        InvalidateImageViewport();
    }

// PR01_MOVED: EnsureRedactBrushPreviewPoint
    void EnsureRedactBrushPreviewPoint() {
        const D2D1_RECT_F destination = DestinationRect();
        if (destination.right <= destination.left || destination.bottom <= destination.top) return;
        redactBrushPreviewPoint_ = D2D1::Point2F(
            (destination.left + destination.right) * 0.5f,
            (destination.top + destination.bottom) * 0.5f);
        redactBrushPreviewValid_ = true;
    }

// PR01_MOVED: BeginRedactBrushSizeScrub
    void BeginRedactBrushSizeScrub(int x) {
        if (!IsRedactMode() || redactTool_ != fasticc::RedactToolKind::Brush) return;
        redactBrushSizeScrubbing_ = true;
        EnsureRedactBrushPreviewPoint();
        SetRedactBrushDiameterPercent(RedactBrushPercentFromSliderX(x));
        SetCapture(redactBrushSizeButton_);
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        InvalidateImageViewport();
    }

// PR01_MOVED: UpdateRedactBrushSizeScrub
    void UpdateRedactBrushSizeScrub(int x) {
        if (!redactBrushSizeScrubbing_) return;
        SetRedactBrushDiameterPercent(RedactBrushPercentFromSliderX(x));
    }

// PR01_MOVED: EndRedactBrushSizeScrub
    void EndRedactBrushSizeScrub(bool releaseCapture = true) {
        if (!redactBrushSizeScrubbing_) return;
        redactBrushSizeScrubbing_ = false;
        if (releaseCapture && GetCapture() == redactBrushSizeButton_) ReleaseCapture();
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        InvalidateImageViewport();
    }

// PR01_MOVED: EnsureRedactControls
    void EnsureRedactControls() {
        if (redactExitButton_) return;
        redactExitButton_ = CreateOwnerButton(L"退出", kButtonRedactExit, 50);
        redactConfirmButton_ = CreateOwnerButton(L"确认", kButtonRedactConfirm, 54);
        redactFillButton_ = CreateOwnerButton(L"", kButtonRedactFill, 48);
        redactRectButton_ = CreateOwnerButton(L"选框", kButtonRedactRect, 52);
        redactLassoButton_ = CreateOwnerButton(L"套索", kButtonRedactLasso, 52);
        redactBrushButton_ = CreateOwnerButton(L"画笔", kButtonRedactBrush, 52);
        redactBrushSizeButton_ = CreateOwnerButton(L"", kButtonRedactBrushSize, 118);
        ApplyToolbarFonts();
        AddToolbarTooltip(redactExitButton_, L"退出批注打码；有本次修改时会先确认，并丢弃本次修改");
        AddToolbarTooltip(redactConfirmButton_, L"确认本次批注打码并返回浏览");
        AddToolbarTooltip(redactFillButton_, L"颜色/填充类型：红、绿、黑、白、马赛克或模糊");
        AddToolbarTooltip(redactRectButton_, L"选框：拖出矩形批注区域");
        AddToolbarTooltip(redactLassoButton_, L"套索：拖动圈出任意批注区域");
        AddToolbarTooltip(redactBrushButton_, L"画笔：拖动涂抹批注区域");
        AddToolbarTooltip(redactBrushSizeButton_, L"画笔大小：拖动滑块或滚轮细调；虚影圆固定显示在画面中心");
        UpdateRedactControlText();
    }

// PR01_MOVED: EditorToolRailRect
    D2D1_RECT_F EditorToolRailRect() const {
        RECT client{};
        GetClientRect(hwnd_, &client);
        const float width = UiF(94.0f);
        const float height = UiF(5.0f + 5.0f * static_cast<float>(kButtonSize) + 4.0f * static_cast<float>(kButtonGap) + 5.0f);
        const float left = static_cast<float>(client.left) + UiF(14.0f);
        const float viewportTop = static_cast<float>(client.top) + UiF(70.0f);
        const float viewportBottom = std::max(viewportTop + height,
            ToolbarPanelBaseRect().top - UiF(12.0f));
        const float top = std::max(viewportTop, (viewportTop + viewportBottom - height) * 0.5f);
        return D2D1::RectF(left, top, left + width, top + height);
    }

// PR01_MOVED: EditorToolRailAnimatedRect
    D2D1_RECT_F EditorToolRailAnimatedRect() const noexcept {
        const D2D1_RECT_F finalRect = EditorToolRailRect();
        const float travel = finalRect.right - finalRect.left + UiF(18.0f);
        if (editWorkspaceExitVisualActive_ && editWorkspaceExitVisualStartedAt_ != 0u) {
            const ULONGLONG elapsed = GetTickCount64() - editWorkspaceExitVisualStartedAt_;
            const float p = EaseInOutCubic(static_cast<float>(elapsed) /
                static_cast<float>(std::max<UINT>(1u, kEditWorkspaceExitVisualDurationMs)));
            const float offset = travel * p;
            return D2D1::RectF(
                finalRect.left - offset, finalRect.top,
                finalRect.right - offset, finalRect.bottom);
        }
        if (!editWorkspaceEnterVisualActive_ || editWorkspaceEnterVisualStartedAt_ == 0u) return finalRect;
        const ULONGLONG elapsed = GetTickCount64() - editWorkspaceEnterVisualStartedAt_;
        const float p = EaseOutCubic(static_cast<float>(elapsed) /
            static_cast<float>(std::max<UINT>(1u, kEditWorkspaceEnterVisualDurationMs)));
        const float offset = travel * (1.0f - p);
        return D2D1::RectF(
            finalRect.left - offset, finalRect.top,
            finalRect.right - offset, finalRect.bottom);
    }

// PR01_MOVED: EditorOptionDesiredWidthDip
    float EditorOptionDesiredWidthDip() const noexcept {
        switch (editActiveTool_) {
            case fasticc::EditTool::AutoOptimize: return 330.0f;
            case fasticc::EditTool::ColorAdjustment: return 760.0f;
            case fasticc::EditTool::CropTransform: return 700.0f;
            case fasticc::EditTool::Mask: return 660.0f;
            case fasticc::EditTool::Annotation: return 520.0f;
            case fasticc::EditTool::None:
            default: return 0.0f;
        }
    }

// PR01_MOVED: EditorOptionPanelRect
    D2D1_RECT_F EditorOptionPanelRect() const {
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ == fasticc::EditTool::None) return D2D1::RectF();
        RECT client{};
        GetClientRect(hwnd_, &client);
        const float available = std::max(UiF(120.0f), static_cast<float>(client.right - client.left) - UiF(28.0f));
        const float width = std::min(UiF(EditorOptionDesiredWidthDip()), available);
        const float left = std::floor((static_cast<float>(client.left + client.right) - width) * 0.5f);
        const float top = static_cast<float>(client.top) + UiF(14.0f);
        return D2D1::RectF(left, top, left + width, top + UiF(44.0f));
    }

// PR01_MOVED: EditorHistoryPanelRect
    D2D1_RECT_F EditorHistoryPanelRect() const {
        // Do not reserve a second, empty rail when the editor has not changed
        // anything yet.  Once a real checkpoint exists the first item is always
        // the original state, followed by the operations that produced it.
        if (!editWorkspaceRuntime_.Active() || (!editWorkspaceRuntime_.Session().CanUndo() && !editWorkspaceRuntime_.Session().CanRedo())) {
            return D2D1::RectF();
        }
        RECT client{};
        GetClientRect(hwnd_, &client);
        const float right = static_cast<float>(client.right) - UiF(14.0f);
        const float width = std::min(UiF(220.0f), std::max(UiF(156.0f),
            static_cast<float>(client.right - client.left) * 0.28f));
        const auto history = editWorkspaceRuntime_.Session().History();
        constexpr std::size_t kVisibleRows = 5u;
        const float height = UiF(12.0f + 30.0f * static_cast<float>(
            std::min(kVisibleRows, std::max<std::size_t>(1u, history.size()))));
        const float viewportTop = static_cast<float>(client.top) + UiF(70.0f);
        const float viewportBottom = std::max(viewportTop + height,
            ToolbarPanelBaseRect().top - UiF(12.0f));
        const float top = std::max(viewportTop, (viewportTop + viewportBottom - height) * 0.5f);
        const float bottom = top + height;
        return D2D1::RectF(std::max(static_cast<float>(client.left) + UiF(8.0f), right - width), top, right, bottom);
    }

// PR01_MOVED: EditHistoryMaximumScroll
    float EditHistoryMaximumScroll(const D2D1_RECT_F& panel, std::size_t count) const noexcept {
        const float contentHeight = UiF(12.0f) + static_cast<float>(count) * UiF(30.0f);
        return std::max(0.0f, contentHeight - (panel.bottom - panel.top));
    }

// PR01_MOVED: HandleEditHistoryClick
    bool HandleEditHistoryClick(int x, int y) {
        const D2D1_RECT_F panel = EditorHistoryPanelRect();
        if (!IsPointInsideRect(panel, static_cast<float>(x), static_cast<float>(y))) return false;
        const auto history = editWorkspaceRuntime_.Session().History();
        const float localY = static_cast<float>(y) - panel.top - UiF(6.0f) + editHistoryScrollOffset_;
        const int index = static_cast<int>(std::floor(localY / UiF(30.0f)));
        if (index >= 0 && static_cast<std::size_t>(index) < history.size() && editWorkspaceRuntime_.Session().JumpToHistory(static_cast<std::size_t>(index))) {
            dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
            RefreshEditSessionPreview();
            UpdateEditorControlTexts();
            UpdateToolbarState();
            UpdateTitle();
        }
        const RECT dirty{static_cast<LONG>(std::floor(panel.left)), static_cast<LONG>(std::floor(panel.top)),
            static_cast<LONG>(std::ceil(panel.right)), static_cast<LONG>(std::ceil(panel.bottom))};
        InvalidateRect(hwnd_, &dirty, FALSE);
        return true;
    }

// PR01_MOVED: HandleEditHistoryWheel
    bool HandleEditHistoryWheel(int x, int y, short delta) {
        const D2D1_RECT_F panel = EditorHistoryPanelRect();
        if (!IsPointInsideRect(panel, static_cast<float>(x), static_cast<float>(y)) || delta == 0) return false;
        const auto history = editWorkspaceRuntime_.Session().History();
        const float step = UiF(60.0f);
        editHistoryScrollOffset_ = std::clamp(editHistoryScrollOffset_ - (delta > 0 ? step : -step),
            0.0f, EditHistoryMaximumScroll(panel, history.size()));
        const RECT dirty{static_cast<LONG>(std::floor(panel.left)), static_cast<LONG>(std::floor(panel.top)),
            static_cast<LONG>(std::ceil(panel.right)), static_cast<LONG>(std::ceil(panel.bottom))};
        InvalidateRect(hwnd_, &dirty, FALSE);
        return true;
    }

// PR01_MOVED: EditorChromeContainsPoint
    bool EditorChromeContainsPoint(int x, int y) const noexcept {
        if (!editWorkspaceRuntime_.Active()) return false;
        const float fx = static_cast<float>(x);
        const float fy = static_cast<float>(y);
        const auto in = [fx, fy](const D2D1_RECT_F& r) {
            return r.right > r.left && r.bottom > r.top && fx >= r.left && fx <= r.right && fy >= r.top && fy <= r.bottom;
        };
        return in(EditorToolRailAnimatedRect()) || in(EditorOptionPanelRect()) || in(EditorHistoryPanelRect()) || in(ToolbarPanelRect());
    }
