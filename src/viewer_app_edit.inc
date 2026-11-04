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

    bool FullEditorVisible() const noexcept {
        return editWorkspaceRuntime_.Active() && editorPresentation_ == EditorPresentation::FullEditor;
    }

    void EnsureEditorExitControl() {
        if (!editorExitButton_) editorExitButton_ = CreateOwnerButton(L"退出", kEditorExit, 54);
    }

    void EnsureEditorRecoveryControl() {
        if (!editorRecoveryButton_) editorRecoveryButton_ = CreateOwnerButton(L"完整编辑", kEditorRecovery, 70);
    }

    bool PromoteQuickEditor() {
        if (!editWorkspaceRuntime_.Active() || editWorkspaceRuntime_.SaveBusy() ||
            editCommitCoordinator_.Active() || !CurrentOperationGate().CanMutateImage().allowed) return false;
        // Presentation only: the same source, Session/history and revision survive.
        const auto enterRect = CurrentNormalRectVisual(DestinationRect());
        quickEditAction_ = QuickEditAction::None;
        editorPresentation_ = EditorPresentation::FullEditor;
        if (editActiveTool_ == fasticc::EditTool::None) editActiveTool_ = fasticc::EditTool::ColorAdjustment;
        editorInspectorVisible_ = true;
        editorInspectorScrollOffset_ = 0.0f;
        EnsureEditorWorkspaceControls();
        fitMode_ = true; panX_ = 0.0f; panY_ = 0.0f;
        StartNormalRectVisualAnimation(enterRect, 280u);
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    void ShowQuickEditorMenu() {
        if (!editWorkspaceRuntime_.Active()) return;
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        const bool mutate = CurrentOperationGate().CanMutateImage().allowed && !editCommitCoordinator_.Active();
        const bool commit = CurrentOperationGate().CanCommit().allowed;
        HMENU file = CreatePopupMenu(), edit = CreatePopupMenu(), view = CreatePopupMenu();
        if (!file || !edit || !view) {
            if (file) DestroyMenu(file); if (edit) DestroyMenu(edit); if (view) DestroyMenu(view);
            DestroyMenu(menu); return;
        }
        AppendMenuW(file, MF_STRING | (commit && editWorkspaceRuntime_.Session().HasUnsavedChanges() ? 0 : MF_GRAYED), kEditorSave, L"保存	Ctrl+S");
        AppendMenuW(file, MF_STRING | (commit ? 0 : MF_GRAYED), kEditorSaveCopy, L"保存副本…");
        AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(file, MF_STRING | (mutate ? 0 : MF_GRAYED), kEditorExit, L"退出编辑	Esc");
        AppendMenuW(edit, MF_STRING | (mutate && editWorkspaceRuntime_.Session().CanUndo() ? 0 : MF_GRAYED), kEditorUndo, L"撤回	Ctrl+Z");
        AppendMenuW(edit, MF_STRING | (mutate && editWorkspaceRuntime_.Session().CanRedo() ? 0 : MF_GRAYED), kEditorRedo, L"重做	Ctrl+Shift+Z");
        if (!FullEditorVisible()) AppendMenuW(edit, MF_STRING | (mutate ? 0 : MF_GRAYED), kButtonAutoOptimize, L"打开完整编辑");
        AppendMenuW(view, MF_STRING, kEditorFit, L"适应窗口");
        AppendMenuW(view, MF_STRING, kEditorActual, L"100%");
        if (FullEditorVisible()) {
            AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
            AppendMenuW(view, MF_STRING, kEditorInspector, L"显示/收起参数");
            AppendMenuW(view, MF_STRING | (editorHistoryVisible_ ? MF_CHECKED : 0), kEditorHistory, L"历史记录");
        }
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(file), L"文件");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(edit), L"编辑");
        AppendMenuW(menu, MF_POPUP, reinterpret_cast<UINT_PTR>(view), L"视图");
        RECT button{}; GetWindowRect(editorRecoveryButton_, &button);
        const UINT command = TrackPopupMenuEx(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
            button.left, button.bottom, hwnd_, nullptr);
        DestroyMenu(menu);
        if (command) SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(command, BN_CLICKED), 0);
    }

    fasticc::EditorShellLayout CurrentEditorShellLayout() const {
        RECT client{}; GetClientRect(hwnd_, &client);
        fasticc::EditorShellLayoutInput input{};
        input.client = {static_cast<float>(client.left), static_cast<float>(client.top),
            static_cast<float>(client.right), static_cast<float>(client.bottom)};
        input.uiScale = UiF(1.0f);
        input.railWidthDip = qiewer::editorshell::kRailWidth;
        input.inspectorWidthDip = qiewer::editorshell::kInspectorWidth;
        input.minimumInspectorWidthDip = qiewer::editorshell::kRightPanelMinimumWidth;
        input.bottomHeightDip = qiewer::editorshell::kBottomPanelHeight;
        input.marginDip = qiewer::editorshell::kMargin;
        // Full Editor reserves the right side even before a tool is selected.
        // Toggling parameter content never changes the central opening.
        input.inspectorVisible = true;
        input.historyVisible = true;
        input.historyCollapsed = !editorHistoryVisible_;
        input.historyHeightDip = editorHistoryHeightDip_;
        input.inspectorScrollOffset = editorInspectorScrollOffset_;
        input.inspectorContentHeightDip = EditorInspectorContentHeightDip();
        auto layout = fasticc::BuildEditorShellLayout(input);
        if (EditorInspectorMaximumScroll(layout) > 0.0f)
            layout.inspectorContent.right = std::max(layout.inspectorContent.left,
                layout.inspectorContent.right - UiF(kEditorScrollbarReserveDip));
        return layout;
    }

    float EditorInspectorContentHeightDip() const noexcept {
        const auto cardHeight = [](int rows) {
            return 8.0f * 2.0f + 20.0f + 6.0f + rows * static_cast<float>(kButtonSize) +
                (rows - 1) * 6.0f + 12.0f;
        };
        switch (editActiveTool_) {
            case fasticc::EditTool::ColorAdjustment: {
                // Match the card padding/header, actual parameter rows, gaps,
                // and final action row; an estimated row count can overscroll it.
                return 44.0f + cardHeight(4) + cardHeight(2) + cardHeight(2) +
                    cardHeight(3) + cardHeight(6) + static_cast<float>(kButtonSize) +
                    EditorParameterCardExtraDip(0) + EditorParameterCardExtraDip(1) +
                    EditorParameterCardExtraDip(2) + EditorParameterCardExtraDip(3) + EditorParameterCardExtraDip(4);
            }
            case fasticc::EditTool::AutoOptimize:
                return 44.0f + cardHeight(1) + cardHeight(4) + EditorParameterCardExtraDip(1);
            case fasticc::EditTool::CropTransform:
                return 44.0f + cardHeight(1) * 2.0f + 2.0f * kButtonSize + 6.0f;
            case fasticc::EditTool::Mask:
                return 44.0f + cardHeight(2) + cardHeight(3) + kButtonSize;
            case fasticc::EditTool::Annotation:
                return 44.0f + cardHeight(1) * (redactTool_ == fasticc::RedactToolKind::Brush &&
                    !editorAnnotationMoveMode_ ? 3.0f : 2.0f) + kButtonSize;
            default: return 44.0f;
        }
    }

    bool editorLayoutRedrawBarrierActive_ = false;
    struct ScopedEditorLayoutRedraw {
        explicit ScopedEditorLayoutRedraw(ViewerApp* = nullptr) noexcept {}
        ~ScopedEditorLayoutRedraw() = default;
    };

    void ScrollEditorInspector(float delta) {
        if (!FullEditorVisible()) return;
        const float maximum = EditorInspectorMaximumScroll(CurrentEditorShellLayout());
        const float next = std::clamp(editorInspectorScrollOffset_ + delta, 0.0f, maximum);
        if (std::fabs(next - editorInspectorScrollOffset_) < 0.01f) return;
        ScopedEditorLayoutRedraw redraw(this);
        editorInspectorScrollOffset_ = next;
        LayoutToolbarButtons();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    bool HandleEditorInspectorWheel(int x, int y, short delta) {
        if (!FullEditorVisible() || !IsPointInsideRect(EditorOptionPanelRect(), static_cast<float>(x), static_cast<float>(y))) return false;
        ScrollEditorInspector(delta > 0 ? -UiF(80.0f) : UiF(80.0f));
        return true;
    }

    static D2D1_RECT_F EditorRect(const fasticc::ToolbarRectF& r) noexcept {
        return D2D1::RectF(r.left, r.top, r.right, r.bottom);
    }

// PR01_MOVED: EditorToolRailRect
    D2D1_RECT_F EditorToolRailRect() const {
        return FullEditorVisible() ? EditorRect(CurrentEditorShellLayout().rail) : D2D1::RectF();
    }

// PR01_MOVED: EditorToolRailAnimatedRect
    D2D1_RECT_F EditorToolRailAnimatedRect() const noexcept {
        // The rail contains live child HWNDs. Sliding those controls frame-by-frame
        // exposes their white host slots before every button repaints, which reads as
        // an asynchronous/unfinished animation. Keep the rail atomic instead: geometry
        // is final before the first visible frame, and Esc hides it immediately while
        // the canvas/bottom-bar exit transition can continue independently.
        if (editWorkspaceExitVisualActive_) return D2D1::RectF();
        return EditorToolRailRect();
    }

// PR01_MOVED: EditorOptionDesiredWidthDip
    float EditorOptionDesiredWidthDip() const noexcept {
        switch (editActiveTool_) {
            case fasticc::EditTool::AutoOptimize: return 330.0f;
            case fasticc::EditTool::ColorAdjustment: return 760.0f;
            case fasticc::EditTool::CropTransform: return 540.0f;
            case fasticc::EditTool::Mask: return 660.0f;
            case fasticc::EditTool::Annotation: return 520.0f;
            case fasticc::EditTool::None:
            default: return 0.0f;
        }
    }

// PR01_MOVED: EditorOptionPanelRect
    D2D1_RECT_F EditorOptionPanelRect() const {
        return FullEditorVisible() ? EditorRect(CurrentEditorShellLayout().inspectorViewport) : D2D1::RectF();
    }

// PR01_MOVED: EditorHistoryPanelRect
    D2D1_RECT_F EditorHistoryPanelRect() const {
        if (!FullEditorVisible()) return D2D1::RectF();
        return EditorRect(CurrentEditorShellLayout().history);
    }

// PR01_MOVED: EditHistoryMaximumScroll
    float EditHistoryMaximumScroll(const D2D1_RECT_F& panel, std::size_t count) const noexcept {
        const float contentHeight = UiF(12.0f) + static_cast<float>(count) * UiF(30.0f);
        return std::max(0.0f, contentHeight - (panel.bottom - panel.top));
    }

    void FollowEditorHistoryTailIfAdded(std::uint64_t tailNodeId, std::size_t count,
        const D2D1_RECT_F& panel) {
        if (!FullEditorVisible() || !editWorkspaceRuntime_.Active() || !editorHistoryVisible_) {
            lastObservedEditorHistoryTailNodeId_ = 0u;
            return;
        }
        if (tailNodeId == lastObservedEditorHistoryTailNodeId_) return;
        lastObservedEditorHistoryTailNodeId_ = tailNodeId;
        editHistoryScrollOffset_ = EditHistoryMaximumScroll(panel, count);
        LayoutToolbarButtons();
    }

// PR01_MOVED: HandleEditHistoryClick
    bool HandleEditHistoryClick(int x, int y) {
        if (!FullEditorVisible()) return false;
        const auto shell = CurrentEditorShellLayout();
        if (IsPointInsideRect(EditorRect(shell.historyHeader),static_cast<float>(x),static_cast<float>(y))) {
            ScopedEditorLayoutRedraw redraw(this);
            editorHistoryVisible_=!editorHistoryVisible_;
            LayoutToolbarButtons();InvalidateRect(hwnd_,nullptr,FALSE);return true;
        }
        if (IsPointInsideRect(EditorRect(shell.historyDivider),static_cast<float>(x),static_cast<float>(y))) {
            editorHistoryVisible_=true;
            BeginPointerInteraction(fasticc::PointerInteractionOwner::EditorHistoryDivider);
            SetCursor(LoadCursorW(nullptr,IDC_SIZENS));return true;
        }
        const D2D1_RECT_F panel = EditorHistoryPanelRect();
        if (!IsPointInsideRect(panel, static_cast<float>(x), static_cast<float>(y))) return false;
        const auto history = editWorkspaceRuntime_.Session().History();
        const float localY = static_cast<float>(y) - panel.top - UiF(6.0f) + editHistoryScrollOffset_;
        const int index = static_cast<int>(std::floor(localY / UiF(30.0f)));
        if (index >= 0 && static_cast<std::size_t>(index) < history.size() &&
            PrepareEditorHistoryNavigation() && editWorkspaceRuntime_.Session().JumpToHistory(static_cast<std::size_t>(index))) {
            RefreshEditSessionAfterHistoryNavigation();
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
        const float next = std::clamp(editHistoryScrollOffset_ - (delta > 0 ? step : -step),
            0.0f, EditHistoryMaximumScroll(panel, history.size()));
        if (std::fabs(next - editHistoryScrollOffset_) < 0.01f) return true;
        ScopedEditorLayoutRedraw redraw(this);
        editHistoryScrollOffset_ = next;
        LayoutToolbarButtons();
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

    struct EditorCardHeaderHit {
        std::wstring title;
        int cardIndex = -1;
    };

    EditorCardHeaderHit HitTestEditorCardHeader(float x, float y) const {
        if (!FullEditorVisible() || !editorInspectorVisible_ || editActiveTool_ == fasticc::EditTool::None) {
            return {};
        }
        const D2D1_RECT_F optionPanel = EditorOptionPanelRect();
        if (optionPanel.right <= optionPanel.left || optionPanel.bottom <= optionPanel.top) return {};
        if (y < optionPanel.top + UiF(40.0f) || y > optionPanel.bottom) return {};

        const auto content = CurrentEditorShellLayout().inspectorContent;
        const float ox = content.left;
        const float width = std::max(1.0f, content.right - content.left);
        if (x < ox || x > ox + width) return {};

        float oy = content.top + UiF(44.0f);
        const float cardPadY = UiF(8.0f);
        const float headerH = UiF(20.0f);
        const float headerGap = UiF(6.0f);
        const float rowH = UiF(kButtonSize);
        const float rowGap = UiF(6.0f);
        const float cardGap = UiF(12.0f);

        struct CardSpec { const wchar_t* title; int rows; };
        std::vector<CardSpec> cards;
        if (editActiveTool_ == fasticc::EditTool::ColorAdjustment) {
            cards = {{L"基础光影", 4}, {L"白平衡", 2}, {L"饱和度", 2}, {L"高级色彩 (HSL)", 3}, {L"效果 (Effects)", 6}};
        } else if (editActiveTool_ == fasticc::EditTool::AutoOptimize) {
            cards = {{L"功能开关", 1}, {L"优化参数", 4}};
        } else if (editActiveTool_ == fasticc::EditTool::CropTransform) {
            cards = {{L"裁剪比例", 1}, {L"目标尺寸 (像素)", 1}};
        } else if (editActiveTool_ == fasticc::EditTool::Mask) {
            cards = {{L"取样设置", 2}, {L"微调参数", 3}};
        } else if (editActiveTool_ == fasticc::EditTool::Annotation) {
            cards = {{L"标注工具", 1}, {L"遮盖样式与颜色", 1}};
            if (redactTool_ == fasticc::RedactToolKind::Brush && !editorAnnotationMoveMode_) {
                cards.push_back({L"画笔大小", 1});
            }
        }

        for (int i = 0; i < static_cast<int>(cards.size()); ++i) {
            const float cardHeight = cardPadY * 2.0f + headerH + headerGap +
                static_cast<float>(cards[i].rows) * rowH +
                static_cast<float>(std::max(0, cards[i].rows - 1)) * rowGap + UiF(EditorParameterCardExtraDip(i));
            const D2D1_RECT_F tR = D2D1::RectF(ox, oy, ox + width, oy + cardPadY + headerH + headerGap);
            if (x >= tR.left && x <= tR.right && y >= tR.top && y <= tR.bottom) {
                return {cards[i].title, i};
            }
            oy += cardHeight + cardGap;
        }
        return {};
    }

    bool ResetEditorCardParameters(const std::wstring& title) {
        if (!editWorkspaceRuntime_.Active() || !CurrentOperationGate().CanMutateImage().allowed) return false;
        auto& session = editWorkspaceRuntime_.Session();
        auto& state = session.State();

        if (title == L"基础光影") {
            state.color.exposureEv = 0.0f;
            state.color.contrast = 0.0f;
            state.color.highlights = 0.0f;
            state.color.shadows = 0.0f;
            session.Checkpoint(L"重置基础光影");
        } else if (title == L"白平衡") {
            state.color.temperature = 0.0f;
            state.color.tint = 0.0f;
            session.Checkpoint(L"重置白平衡");
        } else if (title == L"饱和度") {
            state.color.vibrance = 0.0f;
            state.color.saturation = 0.0f;
            session.Checkpoint(L"重置饱和度");
        } else if (title == L"高级色彩 (HSL)") {
            state.color.hslHueDegrees = 0.0f;
            state.color.hslSaturation = 0.0f;
            state.color.hslLightness = 0.0f;
            session.Checkpoint(L"重置高级色彩");
        } else if (title == L"效果 (Effects)") {
            state.color.texture = 0.0f;
            state.color.clarity = 0.0f;
            state.color.dehaze = 0.0f;
            state.color.vignette = 0.0f;
            state.color.grain = 0.0f;
            state.color.grainSize = fasticc::kGrainSizeDefault;
            session.Checkpoint(L"重置效果");
        } else if (title == L"优化参数") {
            state.autoOptimize.strength = 0.80f;
            state.autoOptimize.luminanceStrength = 1.0f;
            state.autoOptimize.colorStrength = 1.0f;
            state.autoOptimize.intent = fasticc::AutoOptimizeIntent{state.autoOptimize.enabled, 0.80f, 1.0f, 1.0f};
            state.autoOptimize.intentValid = true;
            session.Checkpoint(L"重置优化参数");
        } else if (title == L"裁剪比例") {
            cropAspectPreset_ = CropAspectPreset::Free;
            cropAspectLock_ = false;
            SetControlTextIfChanged(cropAspectButton_, L"比例: 自由");
            if (currentImage_) {
                cropRectImage_ = D2D1::RectF(0.0f, 0.0f, static_cast<float>(currentImage_->width), static_cast<float>(currentImage_->height));
                cropHasSelection_ = true; cropRotationDegrees_ = 0.0f;
                UpdateCropDimensionsDisplay();
                InvalidateImageViewport();
            }
        } else if (title == L"目标尺寸 (像素)") {
            if (currentImage_) {
                cropRectImage_ = D2D1::RectF(0.0f, 0.0f, static_cast<float>(currentImage_->width), static_cast<float>(currentImage_->height));
                cropHasSelection_ = true; cropRotationDegrees_ = 0.0f;
                UpdateCropDimensionsDisplay();
                InvalidateImageViewport();
            }
        } else if (title == L"取样设置" || title == L"微调参数") {
            fasticc::ClearSessionMasks(session.State());
            session.Checkpoint(L"恢复全部抠像");
            InitializeEditorMaskTool();
        } else if (title == L"画笔大小") {
            SetRedactBrushDiameterPercent(60);
        } else {
            return false;
        }

        dirty_ = session.HasUnsavedChanges();
        RefreshEditSessionPreview();
        UpdateEditorControlTexts();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

// ViewerApp presentation only. Values, preview requests and history remain in
// the existing DocumentSession/EditWorkspaceRuntime parameter path.
    void CancelPendingEditorParameterClick() {
        KillTimer(hwnd_, kEditorParameterClickTimerId);
        pendingEditorParameterClickKind_ = EditorParameterKind::None;
        pendingEditorParameterClickDeadline_ = 0u;
    }

    void CommitPendingEditorParameterClick() {
        const auto kind = pendingEditorParameterClickKind_;
        if (kind == EditorParameterKind::None) return;
        const auto now = GetTickCount64();
        if (now < pendingEditorParameterClickDeadline_) {
            SetTimer(hwnd_, kEditorParameterClickTimerId,
                static_cast<UINT>(pendingEditorParameterClickDeadline_ - now), nullptr);
            return;
        }
        CancelPendingEditorParameterClick();
        const auto control = EditorControlForParameter(kind);
        if (!EditorParameterInputAllowed() || !control || !IsWindowVisible(control)) return;
        ScopedEditorLayoutRedraw redraw(this);
        auto& widget = editorParameterWidgets_[static_cast<std::size_t>(kind)];
        widget.expanded = !widget.expanded;
        LayoutToolbarButtons();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    static float EditorParameterSliderScale(EditorParameterKind kind) noexcept {
        return kind == EditorParameterKind::Exposure ? 100.0f : 1.0f;
    }

    bool EditorParameterInputAllowed() const {
        return !shuttingDown_.load(std::memory_order_acquire) && FullEditorVisible() && editWorkspaceRuntime_.Active() &&
            !editWorkspaceRuntime_.PrepareBusy() && !editWorkspaceRuntime_.SaveBusy() &&
            !editWorkspaceExitVisualActive_ && CurrentOperationGate().CanMutateImage().allowed;
    }

    static LRESULT CALLBACK EditorParameterValueSubclassProc(HWND control, UINT message,
        WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data) {
        auto* app = reinterpret_cast<ViewerApp*>(data);
        TrackEditImeComposition(control, message);
        const auto kind = static_cast<EditorParameterKind>(id);
        if (message == WM_GETDLGCODE) return DefSubclassProc(control, message, wParam, lParam) | DLGC_WANTALLKEYS;
        if (message == WM_KEYDOWN && !EditImeComposing(control)) {
            if (wParam == VK_RETURN || wParam == VK_ESCAPE) {
                if (wParam == VK_RETURN) app->CommitEditorParameterInput(kind);
                else {
                    app->editorParameterWidgets_[static_cast<std::size_t>(kind)].valueDraftDirty = false;
                    app->SyncEditorParameterWidgets(kind, true);
                }
                SetFocus(app->hwnd_);
                return 0;
            }
            if (wParam == VK_TAB) {
                app->CommitEditorParameterInput(kind);
                HWND next = GetNextDlgTabItem(app->hwnd_, control, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
                SetFocus(next ? next : app->hwnd_);
                return 0;
            }
        }
        if (message == WM_SETFOCUS) {
            app->CancelPendingEditorParameterClick();
            app->editorParameterWidgets_[static_cast<std::size_t>(kind)].valueDraftDirty = false;
            return DefSubclassProc(control, message, wParam, lParam);
        }
        if (message == WM_KILLFOCUS) {
            app->CommitEditorParameterInput(kind);
            return DefSubclassProc(control, message, wParam, lParam);
        }
        if (message == WM_CHAR && (wParam == VK_RETURN || wParam == VK_ESCAPE || wParam == VK_TAB)) return 0;
        if (message == WM_NCDESTROY) RemoveWindowSubclass(control, EditorParameterValueSubclassProc, id);
        return DefSubclassProc(control, message, wParam, lParam);
    }

    void EnsureEditorParameterWidgets() {
        for (std::size_t i = 1; i < kEditorParameterCount; ++i) {
            auto& widget = editorParameterWidgets_[i];
            if (widget.value) continue;
            const auto kind = static_cast<EditorParameterKind>(i);
            widget.value = CreateWindowExW(0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | WS_BORDER |
                ES_CENTER | ES_AUTOHSCROLL, 0, 0, 1, 1, hwnd_,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditorParameterValueBase + i)), instance_, nullptr);
            SendMessageW(widget.value, WM_SETFONT, reinterpret_cast<WPARAM>(controlFont_), FALSE);
            SendMessageW(widget.value, EM_SETLIMITTEXT, 32, 0);
            SetWindowSubclass(widget.value, EditorParameterValueSubclassProc, i, reinterpret_cast<DWORD_PTR>(this));
            widget.slider = CreateWindowExW(0, TRACKBAR_CLASSW, L"", WS_CHILD | WS_TABSTOP |
                TBS_HORZ | TBS_NOTICKS, 0, 0, 1, 1, hwnd_,
                reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditorParameterSliderBase + i)), instance_, nullptr);
            const float scale = EditorParameterSliderScale(kind);
            SendMessageW(widget.slider, TBM_SETRANGEMIN, FALSE,
                static_cast<LPARAM>(std::lround(EditorClampParameter(kind, -10000.0f) * scale)));
            SendMessageW(widget.slider, TBM_SETRANGEMAX, FALSE,
                static_cast<LPARAM>(std::lround(EditorClampParameter(kind, 10000.0f) * scale)));
            SendMessageW(widget.slider, TBM_SETLINESIZE, 0, 1);
            SendMessageW(widget.slider, TBM_SETPAGESIZE, 0, 10);
            SetWindowSubclass(widget.slider, EditorParameterSliderSubclassProc, i, reinterpret_cast<DWORD_PTR>(this));
            widget.collapse = CreateOwnerButton(L"", kEditorParameterCollapseBase + static_cast<UINT>(i), 20);
            AddToolbarTooltip(widget.collapse, L"收起滑轨；再次点击参数标题也可收起");
            const auto boundText = [](float value) {
                return std::to_wstring(static_cast<int>(value));
            };
            widget.minimum = CreateWindowExW(0, L"STATIC", boundText(EditorClampParameter(kind, -10000.0f)).c_str(),
                WS_CHILD | SS_LEFT, 0, 0, 1, 1, hwnd_, nullptr, instance_, nullptr);
            widget.maximum = CreateWindowExW(0, L"STATIC", boundText(EditorClampParameter(kind, 10000.0f)).c_str(),
                WS_CHILD | SS_RIGHT, 0, 0, 1, 1, hwnd_, nullptr, instance_, nullptr);
            for (HWND label : {widget.minimum, widget.maximum})
                SendMessageW(label, WM_SETFONT, reinterpret_cast<WPARAM>(controlFont_), FALSE);
            SyncEditorParameterWidgets(kind);
        }
    }

    static LRESULT CALLBACK EditorParameterSliderSubclassProc(HWND control, UINT message,
        WPARAM wParam, LPARAM lParam, UINT_PTR id, DWORD_PTR data) {
        auto* app = reinterpret_cast<ViewerApp*>(data);
        if (message == WM_ERASEBKGND) return 1;
        if (message == WM_PAINT) {
            PAINTSTRUCT paint{};
            HDC dc = BeginPaint(control, &paint);
            RECT client{}, channel{}, thumb{};
            GetClientRect(control, &client);
            FillRect(dc, &client, reinterpret_cast<HBRUSH>(GetStockObject(WHITE_BRUSH)));
            SendMessageW(control, TBM_GETCHANNELRECT, 0, reinterpret_cast<LPARAM>(&channel));
            SendMessageW(control, TBM_GETTHUMBRECT, 0, reinterpret_cast<LPARAM>(&thumb));
            const int cy = (thumb.top + thumb.bottom) / 2;
            const int cx = (thumb.left + thumb.right) / 2;
            const int radius = std::max(4, app->Ui(5));
            const bool enabled = IsWindowEnabled(control) != FALSE;
            const int trackHalf = std::max(1, app->Ui(1));
            const RECT trackRect{
                channel.left,
                cy - trackHalf,
                channel.right,
                cy + trackHalf + 1};
            qiewer::editorshell::PaintSmoothRoundRect(
                dc, trackRect, static_cast<float>(trackHalf),
                RGB(255, 255, 255), true, RGB(218, 222, 228), false, 0);
            const int rangeMin = static_cast<int>(SendMessageW(control, TBM_GETRANGEMIN, 0, 0));
            const int rangeMax = static_cast<int>(SendMessageW(control, TBM_GETRANGEMAX, 0, 0));
            int originX = channel.left;
            if (rangeMin < 0 && rangeMax > 0 && channel.right > channel.left) {
                originX = channel.left + static_cast<int>(std::llround(
                    static_cast<double>(channel.right - channel.left) *
                    static_cast<double>(-rangeMin) /
                    static_cast<double>(rangeMax - rangeMin)));
            }
            const int activeLeft = std::clamp<int>(std::min(originX, cx), channel.left, channel.right);
            const int activeRight = std::clamp<int>(std::max(originX, cx), channel.left, channel.right);
            if (activeRight > activeLeft) {
                const RECT activeTrack{activeLeft, cy - trackHalf, activeRight, cy + trackHalf + 1};
                qiewer::editorshell::PaintSmoothRoundRect(
                    dc, activeTrack, static_cast<float>(trackHalf),
                    RGB(255, 255, 255), true,
                    enabled ? RGB(212, 162, 114) : RGB(202, 205, 210), false, 0);
            }
            qiewer::editorshell::PaintSmoothCircle(
                dc,
                static_cast<float>(cx),
                static_cast<float>(cy),
                static_cast<float>(radius),
                enabled ? RGB(181, 115, 53) : RGB(190, 190, 190),
                true,
                enabled ? RGB(154, 92, 38) : RGB(172, 172, 172),
                1.0f);
            EndPaint(control, &paint);
            return 0;
        }
        if ((message == WM_CAPTURECHANGED || message == WM_KILLFOCUS) &&
            app->editorParameterScrubKind_ == static_cast<EditorParameterKind>(id))
            app->EndEditorParameterScrub(false);
        if (message == WM_NCDESTROY) RemoveWindowSubclass(control, EditorParameterSliderSubclassProc, id);
        return DefSubclassProc(control, message, wParam, lParam);
    }

    bool IsEditorParameterRangeLabel(HWND control) const noexcept {
        if (!control) return false;
        for (const auto& widget : editorParameterWidgets_)
            if (control == widget.minimum || control == widget.maximum) return true;
        return false;
    }

    void SyncEditorParameterWidgets(EditorParameterKind kind, bool forceText = false) {
        auto& widget = editorParameterWidgets_[static_cast<std::size_t>(kind)];
        if (!widget.value || !editWorkspaceRuntime_.Active()) return;
        const float value = EditorParameterValue(kind);
        const bool scrubbing = editorParameterScrubKind_ == kind;
        const bool preserveDraft = GetFocus() == widget.value && widget.valueDraftDirty && !forceText && !scrubbing;
        if (!preserveDraft) {
            if (forceText) widget.valueDraftDirty = false;
            widget.syncingValueText = true;
            SetControlTextIfChanged(widget.value, std::to_wstring(static_cast<long long>(std::llround(value))));
            widget.syncingValueText = false;
            if (scrubbing) {
                widget.valueDraftDirty = false;
                RedrawWindow(widget.value, nullptr, nullptr,
                    RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
            }
        }
        const LPARAM position = static_cast<LPARAM>(std::lround(value * EditorParameterSliderScale(kind)));
        if (SendMessageW(widget.slider, TBM_GETPOS, 0, 0) != position)
            SendMessageW(widget.slider, TBM_SETPOS, TRUE, position);
    }

    void CommitEditorParameterInput(EditorParameterKind kind) {
        auto& widget = editorParameterWidgets_[static_cast<std::size_t>(kind)];
        if (editorParameterInputCommitting_) return;
        if (!widget.valueDraftDirty) { SyncEditorParameterWidgets(kind, true); return; }
        if (!EditorParameterInputAllowed() || !IsWindowEnabled(widget.value)) {
            widget.valueDraftDirty = false;
            SyncEditorParameterWidgets(kind, true);
            return;
        }
        wchar_t text[64]{};
        GetWindowTextW(widget.value, text, static_cast<int>(std::size(text)));
        wchar_t* end = nullptr;
        const float value = std::wcstof(text, &end);
        while (end && iswspace(*end)) ++end;
        if (end == text || !end || *end != L'\0' || !std::isfinite(value)) {
            widget.valueDraftDirty = false;
            SyncEditorParameterWidgets(kind, true);
            return;
        }
        editorParameterInputCommitting_ = true;
        ExpandEditorParameterSlider(kind);
        editorParameterScrubChanged_ = false;
        SetEditorParameterValue(kind, value, false);
        if (editorParameterScrubChanged_) {
            editWorkspaceRuntime_.Session().Checkpoint(EditorParameterHistoryLabel(kind));
            RefreshEditSessionPreview();
            dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
            editorParameterScrubChanged_ = false;
            ExpandEditorParameterSlider(kind);
            UpdateToolbarState();
            UpdateTitle();
        }
        widget.valueDraftDirty = false;
        SyncEditorParameterWidgets(kind, true);
        editorParameterInputCommitting_ = false;
    }

    void ExpandEditorParameterSlider(EditorParameterKind kind) {
        CancelPendingEditorParameterClick();
        auto& widget = editorParameterWidgets_[static_cast<std::size_t>(kind)];
        if (widget.expanded) return;
        ScopedEditorLayoutRedraw redraw(this);
        widget.expanded = true;
        LayoutToolbarButtons();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    float EditorParameterCardExtraDip(int card) const noexcept {
        EditorParameterKind first = EditorParameterKind::None, last = first;
        if (editActiveTool_ == fasticc::EditTool::ColorAdjustment) {
            constexpr std::array<std::pair<EditorParameterKind, EditorParameterKind>, 5> ranges{{
                {EditorParameterKind::Exposure, EditorParameterKind::Shadows},
                {EditorParameterKind::Temperature, EditorParameterKind::Tint},
                {EditorParameterKind::Vibrance, EditorParameterKind::Saturation},
                {EditorParameterKind::Hue, EditorParameterKind::Lightness},
                {EditorParameterKind::Texture, EditorParameterKind::GrainSize}}};
            if (card >= 0 && card < static_cast<int>(ranges.size())) {
                first = ranges[card].first; last = ranges[card].second;
            }
        } else if (editActiveTool_ == fasticc::EditTool::AutoOptimize && card == 1) {
            first = EditorParameterKind::AutoStrength; last = EditorParameterKind::AutoColor;
        }
        float height = 0.0f;
        if (first != EditorParameterKind::None)
            for (int i = static_cast<int>(first); i <= static_cast<int>(last); ++i)
                if (editorParameterWidgets_[i].expanded) height += kEditorParameterSliderRowDip;
        return height;
    }

    bool HandleEditorParameterWidgetCommand(UINT id, UINT notification) {
        // Native EDIT notifications must not fall through the toolbar's focus
        // restoration, otherwise EN_SETFOCUS immediately steals the caret.
        if (id > kEditorParameterValueBase && id < kEditorParameterValueBase + kEditorParameterCount) {
            const auto index = id - kEditorParameterValueBase;
            auto& widget = editorParameterWidgets_[index];
            if (notification == EN_CHANGE && GetFocus() == widget.value && !widget.syncingValueText)
                widget.valueDraftDirty = true;
            return true;
        }
        if (id <= kEditorParameterCollapseBase || id >= kEditorParameterCollapseBase + kEditorParameterCount)
            return false;
        if (notification == BN_CLICKED && EditorParameterInputAllowed()) {
            CancelPendingEditorParameterClick();
            ScopedEditorLayoutRedraw redraw(this);
            const auto index = id - kEditorParameterCollapseBase;
            editorParameterWidgets_[index].expanded = false;
            LayoutToolbarButtons();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return true;
    }

    bool HandleEditorParameterSlider(HWND slider, UINT code) {
        for (std::size_t i = 1; i < kEditorParameterCount; ++i) {
            if (!slider || slider != editorParameterWidgets_[i].slider) continue;
            if (!EditorParameterInputAllowed() || !IsWindowEnabled(slider)) return true;
            if (code == TB_ENDTRACK) { EndEditorParameterScrub(false); return true; }
            const auto kind = static_cast<EditorParameterKind>(i);
            if (editorParameterScrubKind_ != EditorParameterKind::None && editorParameterScrubKind_ != kind)
                EndEditorParameterScrub(false);
            if (editorParameterScrubKind_ == EditorParameterKind::None)
                BeginEditorParameterScrub(EditorControlForParameter(kind), 0, false);
            SetEditorParameterValue(kind, static_cast<float>(SendMessageW(slider, TBM_GETPOS, 0, 0)) /
                EditorParameterSliderScale(kind), false);
            QueueEditorParameterPreview();
            if (code != TB_THUMBTRACK && code != TB_THUMBPOSITION) EndEditorParameterScrub(false);
            return true;
        }
        return false;
    }

    void QueueEditorParameterPreview() {
        editorParameterPreviewDirty_ = true;
        if (!editorParameterPreviewTimerArmed_) {
            editorParameterPreviewTimerArmed_ = SetTimer(hwnd_, kEditorParameterPreviewTimerId, 32u, nullptr) != 0;
            if (!editorParameterPreviewTimerArmed_) RefreshEditSessionPreview();
        }
    }

    float EditorInspectorMaximumScroll(const fasticc::EditorShellLayout& layout) const noexcept {
        const auto& panel = layout.inspectorViewport;
        // Match BuildEditorShellLayout's content clamp exactly. The history
        // split has already reduced this viewport; it is not the full dock.
        const float viewport = std::max(0.0f, panel.bottom - panel.top -
            2.0f * UiF(qiewer::editorshell::kMargin));
        return std::max(0.0f, UiF(EditorInspectorContentHeightDip()) - viewport);
    }

    void EnsureEditorPaneScrollBars() {
        if (!editorInspectorScrollBar_)
            editorInspectorScrollBar_ = CreateWindowExW(0, L"SCROLLBAR", L"", WS_CHILD | SBS_VERT,
                0, 0, 1, 1, hwnd_, nullptr, instance_, nullptr);
        if (!editorHistoryScrollBar_)
            editorHistoryScrollBar_ = CreateWindowExW(0, L"SCROLLBAR", L"", WS_CHILD | SBS_VERT,
                0, 0, 1, 1, hwnd_, nullptr, instance_, nullptr);
    }

    void ClampEditorPaneScrollOffsets() {
        const auto layout = CurrentEditorShellLayout();
        editorInspectorScrollOffset_ = std::clamp(editorInspectorScrollOffset_, 0.0f, EditorInspectorMaximumScroll(layout));
        editHistoryScrollOffset_ = std::clamp(editHistoryScrollOffset_, 0.0f,
            EditHistoryMaximumScroll(EditorRect(layout.history), editWorkspaceRuntime_.Session().History().size()));
    }

    void UpdateEditorPaneScrollInfo(HWND control, float maximum, float position, float visibleHeight) {
        if (!control) return;
        SCROLLINFO info{sizeof(SCROLLINFO)};
        info.fMask = SIF_RANGE | SIF_PAGE | SIF_POS;
        info.nMin = 0;
        info.nPage = static_cast<UINT>(std::max(1.0f, std::ceil(visibleHeight)));
        info.nMax = static_cast<int>(std::ceil(maximum)) + static_cast<int>(info.nPage) - 1;
        info.nPos = static_cast<int>(std::lround(position));
        SCROLLINFO previous{sizeof(SCROLLINFO)};
        previous.fMask = info.fMask;
        if (!GetScrollInfo(control, SB_CTL, &previous) || previous.nMax != info.nMax ||
            previous.nPage != info.nPage || previous.nPos != info.nPos)
            SetScrollInfo(control, SB_CTL, &info, TRUE);
    }

    bool HandleEditorPaneScroll(HWND control, UINT code) {
        const bool inspector = control && control == editorInspectorScrollBar_;
        if (!inspector && (!control || control != editorHistoryScrollBar_)) return false;
        if (!FullEditorVisible()) return true;
        const auto layout = CurrentEditorShellLayout();
        const auto panel = inspector ? layout.inspectorViewport : layout.history;
        const float maximum = inspector ? EditorInspectorMaximumScroll(layout) :
            EditHistoryMaximumScroll(EditorRect(panel), editWorkspaceRuntime_.Session().History().size());
        float& position = inspector ? editorInspectorScrollOffset_ : editHistoryScrollOffset_;
        float next = position;
        const float page = std::max(UiF(30.0f), panel.bottom - panel.top - UiF(inspector ? 46.0f : 8.0f));
        switch (code) {
            case SB_TOP: next = 0.0f; break;
            case SB_BOTTOM: next = maximum; break;
            case SB_LINEUP: next -= UiF(30.0f); break;
            case SB_LINEDOWN: next += UiF(30.0f); break;
            case SB_PAGEUP: next -= page; break;
            case SB_PAGEDOWN: next += page; break;
            case SB_THUMBTRACK:
            case SB_THUMBPOSITION: {
                SCROLLINFO info{sizeof(SCROLLINFO)}; info.fMask = SIF_TRACKPOS;
                if (GetScrollInfo(control, SB_CTL, &info)) next = static_cast<float>(info.nTrackPos);
                break;
            }
            default: return true;
        }
        const float clamped = std::clamp(next, 0.0f, maximum);
        if (std::fabs(clamped - position) < 0.01f) return true;
        ScopedEditorLayoutRedraw redraw(this);
        position = clamped;
        LayoutToolbarButtons();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }
