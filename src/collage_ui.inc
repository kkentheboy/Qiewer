    bool IsCollageMode() const noexcept {
        return workspaceMode_ == WorkspaceMode::Collage;
    }

    static std::optional<int> ReadCollageGridDimension(HWND edit) {
        if (!edit || !IsWindow(edit)) return std::nullopt;
        wchar_t buffer[16]{};
        const int length = GetWindowTextW(edit, buffer, static_cast<int>(std::size(buffer)));
        if (length <= 0) return std::nullopt;
        int value = 0;
        for (int i = 0; i < length; ++i) {
            if (buffer[i] < L'0' || buffer[i] > L'9') return std::nullopt;
            value = value * 10 + (buffer[i] - L'0');
            if (value > fasticc::kCollageMaxGridAxis) {
                value = fasticc::kCollageMaxGridAxis;
                break;
            }
        }
        return value > 0 ? std::optional<int>(value) : std::nullopt;
    }

    static std::optional<int> ReadCollageOutputDimension(HWND edit) {
        if (!edit || !IsWindow(edit)) return std::nullopt;
        wchar_t buffer[16]{};
        const int length = GetWindowTextW(edit, buffer, static_cast<int>(std::size(buffer)));
        if (length <= 0) return std::nullopt;
        int value = 0;
        for (int i = 0; i < length; ++i) {
            if (buffer[i] < L'0' || buffer[i] > L'9') return std::nullopt;
            if (value > 100000) return 100000;
            value = value * 10 + (buffer[i] - L'0');
        }
        return value > 0 ? std::optional<int>(value) : std::nullopt;
    }

    bool CollageDimensionFocused() const noexcept {
        const HWND focused = GetFocus();
        return IsCollageMode() && focused && (
            focused == collageRowsEdit_ || focused == collageColsEdit_ ||
            focused == collageOutputWidthEdit_ || focused == collageOutputHeightEdit_);
    }

    static LRESULT CALLBACK CollageOutputSizeEditSubclassProc(HWND edit, UINT message,
        WPARAM wParam, LPARAM lParam, UINT_PTR subclass, DWORD_PTR owner) {
        auto* app = reinterpret_cast<ViewerApp*>(owner);
        TrackEditImeComposition(edit, message);
        const bool isWidth = (edit == app->collageOutputWidthEdit_);
        const HWND tabTarget = isWidth ? app->collageOutputHeightEdit_ : app->collageOutputWidthEdit_;
        const bool canSwitch = tabTarget && IsWindowVisible(tabTarget) &&
            IsWindowEnabled(tabTarget) && !EditImeComposing(edit);
        if (message == WM_KEYDOWN && !EditImeComposing(edit)) {
            if (wParam == VK_RETURN) {
                app->CommitCollageOutputDimension(isWidth);
                SetFocus(app->hwnd_);
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                if (app->IsCollageMode()) {
                    app->SyncCollageControlsAfterSessionChange(true);
                    SetFocus(app->hwnd_);
                }
                return 0;
            }
            if (wParam == VK_TAB &&
                (GetKeyState(VK_CONTROL) & 0x8000) == 0 &&
                (GetKeyState(VK_MENU) & 0x8000) == 0 && canSwitch) {
                app->CommitCollageOutputDimension(isWidth);
                SetFocus(tabTarget);
                SendMessageW(tabTarget, EM_SETSEL, 0, -1);
                return 0;
            }
        }
        if (message == WM_CHAR && !EditImeComposing(edit) &&
            (wParam == VK_RETURN || wParam == VK_ESCAPE || (wParam == VK_TAB && canSwitch))) {
            return 0;
        }
        if (message == WM_GETDLGCODE &&
            (wParam == VK_RETURN || wParam == VK_ESCAPE || (wParam == VK_TAB && canSwitch))) {
            return DefSubclassProc(edit, message, wParam, lParam) | DLGC_WANTALLKEYS;
        }
        if (message == WM_NCDESTROY) {
            RemoveWindowSubclass(edit, CollageOutputSizeEditSubclassProc, subclass);
        }
        return DefSubclassProc(edit, message, wParam, lParam);
    }

    static LRESULT CALLBACK CollageDimensionEditSubclassProc(HWND edit, UINT message,
        WPARAM wParam, LPARAM lParam, UINT_PTR subclass, DWORD_PTR owner) {
        auto* app = reinterpret_cast<ViewerApp*>(owner);
        TrackEditImeComposition(edit, message);
        const HWND tabTarget = edit == app->collageRowsEdit_ ? app->collageColsEdit_ : app->collageRowsEdit_;
        const bool canSwitch = tabTarget && IsWindowVisible(tabTarget) &&
            IsWindowEnabled(tabTarget) && !EditImeComposing(edit);
        if (message == WM_KEYDOWN && !EditImeComposing(edit)) {
            if (wParam == VK_RETURN) {
                app->ApplyCollageGridDimensionInputs();
                SetFocus(app->hwnd_);
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                if (app->IsCollageMode()) {
                    app->SyncCollageControlsAfterSessionChange(true);
                    SetFocus(app->hwnd_);
                }
                return 0;
            }
            if (wParam == VK_TAB &&
                (GetKeyState(VK_CONTROL) & 0x8000) == 0 &&
                (GetKeyState(VK_MENU) & 0x8000) == 0 && canSwitch) {
                SetFocus(tabTarget);
                SendMessageW(tabTarget, EM_SETSEL, 0, -1);
                return 0;
            }
        }
        if (message == WM_CHAR && !EditImeComposing(edit) &&
            (wParam == VK_RETURN || wParam == VK_ESCAPE || (wParam == VK_TAB && canSwitch))) {
            return 0;
        }
        if (message == WM_GETDLGCODE &&
            (wParam == VK_RETURN || wParam == VK_ESCAPE || (wParam == VK_TAB && canSwitch))) {
            return DefSubclassProc(edit, message, wParam, lParam) | DLGC_WANTALLKEYS;
        }
        if (message == WM_NCDESTROY) {
            RemoveWindowSubclass(edit, CollageDimensionEditSubclassProc, subclass);
        }
        return DefSubclassProc(edit, message, wParam, lParam);
    }

    void EnsureCollageControls() {
        if (collageExportButton_) return;
        collageSmartButton_ = CreateOwnerButton(L"智能", kButtonCollageSmart, 48);
        collageGridButton_ = CreateOwnerButton(L"宫格", kButtonCollageGrid, 48);
        collageLongButton_ = CreateOwnerButton(L"长图", kButtonCollageLong, 48);
        collageWideButton_ = CreateOwnerButton(L"横图", kButtonCollageWide, 48);
        collageRowsEdit_ = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_TABSTOP | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
            0, 0, Ui(38), Ui(qiewer::editorshell::kInputHeight - 2), hwnd_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditCollageRows)), instance_, nullptr);
        collageColsEdit_ = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_TABSTOP | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
            0, 0, Ui(38), Ui(qiewer::editorshell::kInputHeight - 2), hwnd_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditCollageCols)), instance_, nullptr);
        collageMultiplyLabel_ = CreateWindowExW(0, L"STATIC", L"×", WS_CHILD | SS_CENTER | SS_CENTERIMAGE,
            0, 0, Ui(16), Ui(24), hwnd_, nullptr, instance_, nullptr);
        collageGridRatioButton_ = CreateOwnerButton(L"1:1", kButtonCollageGridRatio, 54);
        collageVariantButton_ = CreateOwnerButton(L"换方案", kButtonCollageVariant, 84);
        collageReorderButton_ = CreateOwnerButton(L"重排", kButtonCollageReorder, 74);
        collageOutputWidthEdit_ = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_TABSTOP | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
            0, 0, Ui(58), Ui(qiewer::editorshell::kInputHeight - 2), hwnd_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditCollageOutputWidth)), instance_, nullptr);
        collageOutputMultiplyLabel_ = CreateWindowExW(0, L"STATIC", L"×", WS_CHILD | SS_CENTER | SS_CENTERIMAGE,
            0, 0, Ui(14), Ui(24), hwnd_, nullptr, instance_, nullptr);
        collageOutputHeightEdit_ = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_TABSTOP | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
            0, 0, Ui(58), Ui(qiewer::editorshell::kInputHeight - 2), hwnd_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditCollageOutputHeight)), instance_, nullptr);
        collageSizeAutoButton_ = CreateOwnerButton(L"自动", kButtonCollageSizeAuto, 46);
        collageAddButton_ = CreateOwnerButton(L"+ 添加", kButtonCollageAdd, 64);
        collageGapButton_ = CreateOwnerButton(L"间距 12", kButtonCollageGap, 66);
        collageBackgroundButton_ = CreateOwnerButton(L"白底", kButtonCollageBackground, 58);
        collageUndoButton_ = CreateOwnerButton(L"撤销", kButtonCollageUndo, 50);
        collageCancelButton_ = CreateOwnerButton(L"取消", kButtonCollageCancel, 50);
        collageExportButton_ = CreateOwnerButton(L"导出拼图", kButtonCollageExport, 78);

        for (HWND edit : {collageRowsEdit_, collageColsEdit_}) {
            if (!edit) continue;
            SendMessageW(edit, EM_SETLIMITTEXT, 2, 0);
            SetWindowSubclass(edit, CollageDimensionEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
            fasticc::MakeEditControlVerticallyCentered(edit, true, 2);
            fasticc::SetCenteredEditCombinedBoxMember(edit, true);
        }
        for (HWND edit : {collageOutputWidthEdit_, collageOutputHeightEdit_}) {
            if (!edit) continue;
            SendMessageW(edit, EM_SETLIMITTEXT, 5, 0);
            SetWindowSubclass(edit, CollageOutputSizeEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
            fasticc::MakeEditControlVerticallyCentered(edit, true, 2);
            fasticc::SetCenteredEditCombinedBoxMember(edit, true);
        }
        if (collageRowsEdit_) SendMessageW(collageRowsEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"行"));
        if (collageColsEdit_) SendMessageW(collageColsEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"列"));
        if (collageOutputWidthEdit_) SendMessageW(collageOutputWidthEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"宽"));
        if (collageOutputHeightEdit_) SendMessageW(collageOutputHeightEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"高"));

        ApplyToolbarFonts();
        AddToolbarTooltip(collageSmartButton_, L"智能拼图：分析所有图片比例，自动匹配多列/跨栏布局并尽量减少裁切");
        AddToolbarTooltip(collageGridButton_, L"规整宫格：按图片数量自动推荐 2×2 / 3×3 / 4×4 等精准宫格，空位纯色填充");
        AddToolbarTooltip(collageLongButton_, L"长图模式：按最宽原图自适应画布宽，单列纵向无裁切拼合");
        AddToolbarTooltip(collageWideButton_, L"横图模式：按最高原图自适应画布高，单行横向无裁切拼合");
        AddToolbarTooltip(collageRowsEdit_, L"宫格行数（1-8）");
        AddToolbarTooltip(collageColsEdit_, L"宫格列数（1-8）");
        AddToolbarTooltip(collageOutputWidthEdit_, L"输出画布宽度（px）：填写宽将自动按比例计算高，总像素限制在 30MP 以内");
        AddToolbarTooltip(collageOutputHeightEdit_, L"输出画布高度（px）：填写高将自动按比例计算宽，总像素限制在 30MP 以内");
        AddToolbarTooltip(collageSizeAutoButton_, L"恢复自动画布尺寸（竖图按最宽图、横图按最高图自适应，上限 30MP）");
        AddToolbarTooltip(collageGridRatioButton_, L"切换宫格单元格比例：1:1 方格 / 随图集原比例");
        AddToolbarTooltip(collageVariantButton_, L"切换智能拼图推荐方案（多列、多行、横图跨栏等）");
        AddToolbarTooltip(collageReorderButton_, L"开启时允许智能算法按比例重排图片；关闭时严格保持选图顺序");
        AddToolbarTooltip(collageAddButton_, L"添加更多图片（也可直接拖入文件或按 Ctrl+V 粘贴剪贴板图片）");
        AddToolbarTooltip(collageGapButton_, L"切换图片间距与边距（0 / 8 / 12 / 24 px）");
        AddToolbarTooltip(collageBackgroundButton_, L"切换背景填充色（白底 / 黑底 / 透明；按住 Shift 点击可自选颜色）");
        AddToolbarTooltip(collageUndoButton_, L"撤销上一步拼图调整（Ctrl+Z）");
        AddToolbarTooltip(collageCancelButton_, L"退出拼合图片模式（Esc）");
        AddToolbarTooltip(collageExportButton_, L"全分辨率合成并保存拼合图片（Enter）");
    }

    void SyncCollageControlsAfterSessionChange(bool forceEdits = false) {
        if (!IsCollageMode()) return;
        EnsureCollageControls();
        const auto& style = collageSession_.Style();
        const auto& layout = collageSession_.CurrentLayout();
        collageUpdatingControls_ = true;
        const HWND focused = GetFocus();
        if (forceEdits || (focused != collageRowsEdit_ && focused != collageColsEdit_)) {
            const int rows = layout.effectiveRows > 0 ? layout.effectiveRows
                : fasticc::RecommendCollageGridDimensions(collageSession_.ItemCount()).first;
            const int cols = layout.effectiveCols > 0 ? layout.effectiveCols
                : fasticc::RecommendCollageGridDimensions(collageSession_.ItemCount()).second;
            SetControlTextIfChanged(collageRowsEdit_, std::to_wstring(rows));
            SetControlTextIfChanged(collageColsEdit_, std::to_wstring(cols));
        }
        if (forceEdits || focused != collageOutputWidthEdit_) {
            SetControlTextIfChanged(collageOutputWidthEdit_,
                layout.Valid() ? std::to_wstring(layout.canvasWidth) : L"");
        }
        if (forceEdits || focused != collageOutputHeightEdit_) {
            SetControlTextIfChanged(collageOutputHeightEdit_,
                layout.Valid() ? std::to_wstring(layout.canvasHeight) : L"");
        }
        SetControlTextIfChanged(collageGridRatioButton_, style.gridSquareCells ? L"1:1" : L"原比例");
        if (collageSession_.SmartVariantCount() > 1u) {
            SetControlTextIfChanged(collageVariantButton_,
                L"方案 " + std::to_wstring(collageSession_.ActiveSmartVariantIndex() + 1u) +
                L"/" + std::to_wstring(collageSession_.SmartVariantCount()));
        } else {
            SetControlTextIfChanged(collageVariantButton_, L"换方案");
        }
        SetControlTextIfChanged(collageReorderButton_, L"重排");
        if (collageReorderButton_) InvalidateRect(collageReorderButton_, nullptr, FALSE);
        SetControlTextIfChanged(collageGapButton_, L"间距 " + std::to_wstring(style.gapPx));
        const wchar_t* bgLabel = L"白底";
        switch (style.backgroundKind) {
            case fasticc::CollageBackgroundKind::White: bgLabel = L"白底"; break;
            case fasticc::CollageBackgroundKind::Black: bgLabel = L"黑底"; break;
            case fasticc::CollageBackgroundKind::Transparent: bgLabel = L"透明"; break;
            case fasticc::CollageBackgroundKind::Custom: bgLabel = L"自选底"; break;
        }
        SetControlTextIfChanged(collageBackgroundButton_, bgLabel);
        if (collageBackgroundButton_) InvalidateRect(collageBackgroundButton_, nullptr, FALSE);
        collageUpdatingControls_ = false;
        UpdateToolbarState();
        LayoutToolbarButtons();
        UpdateTitle();
        InvalidateImageViewport();
    }

    void ApplyCollageGridDimensionInputs() {
        if (!IsCollageMode() || collageExporting_) return;
        const auto rows = ReadCollageGridDimension(collageRowsEdit_);
        const auto cols = ReadCollageGridDimension(collageColsEdit_);
        if (!rows || !cols) return;
        if (collageSession_.SetGridDimensions(*rows, *cols)) {
            SyncCollageControlsAfterSessionChange(false);
        }
    }

    void PreviewCollageOutputDimension(bool isWidth) {
        if (!IsCollageMode() || collageExporting_ || collageSession_.ItemCount() == 0u) return;
        const HWND srcEdit = isWidth ? collageOutputWidthEdit_ : collageOutputHeightEdit_;
        const auto val = ReadCollageOutputDimension(srcEdit);
        if (!val || *val < 64) return;
        const bool changed = isWidth
            ? collageSession_.SetTargetOutputWidth(*val, false)
            : collageSession_.SetTargetOutputHeight(*val, false);
        if (changed) {
            SyncCollageControlsAfterSessionChange(false);
        }
    }

    void CommitCollageOutputDimension(bool isWidth) {
        if (!IsCollageMode() || collageExporting_ || collageSession_.ItemCount() == 0u) return;
        const HWND srcEdit = isWidth ? collageOutputWidthEdit_ : collageOutputHeightEdit_;
        const auto val = ReadCollageOutputDimension(srcEdit);
        if (!val) {
            SyncCollageControlsAfterSessionChange(true);
            return;
        }
        const int requested = *val;
        if (isWidth) collageSession_.SetTargetOutputWidth(requested, true);
        else collageSession_.SetTargetOutputHeight(requested, true);
        const auto& layout = collageSession_.CurrentLayout();
        SyncCollageControlsAfterSessionChange(true);
        if (layout.Valid()) {
            const int actual = isWidth ? layout.canvasWidth : layout.canvasHeight;
            if (requested > actual + 1) {
                ShowToast(L"输出尺寸已按 30MP（3000万像素）上限自动等比约束", fasticc::UiToastKind::Status);
            }
        }
    }

    void DiscardCollageGraphicsResources() {
        for (auto& entry : collagePreviewBitmaps_) {
            SafeRelease(entry.second);
        }
        collagePreviewBitmaps_.clear();
    }

    void ClearCollageSessionResources() {
        DiscardCollageGraphicsResources();
        collagePreviewImages_.clear();
        collageSession_.Clear();
        collageHoverCell_.reset();
        collageHoverDivider_.reset();
        collageDragMode_ = CollageDragMode::None;
        collageDragSourceCell_.reset();
        collageDragSwapTargetCell_.reset();
        collageDragDividerIndex_.reset();
        collageZoom_ = 1.0f;
        collagePanX_ = 0.0f;
        collagePanY_ = 0.0f;
    }

    bool HasCollageEligibleCompareItems() const {
        if (workspaceMode_ != WorkspaceMode::Compare) return false;
        std::size_t count = 0u;
        std::unordered_set<LogicalPathKey> seen;
        for (std::size_t idx = 0u; idx < fasticc::CompareSessionRuntime::kPaneCount; ++idx) {
            if (compareSession_.PaneSourceKind()[idx] == ImageLoadSourceKind::Clipboard) {
                if (compareSession_.PaneImage()[idx] || compareSession_.PaneClipboardBytes()[idx]) ++count;
            } else if (!compareSession_.PanePath()[idx].empty() && IsCompareRasterPath(compareSession_.PanePath()[idx])) {
                if (seen.insert(LogicalCacheKey(compareSession_.PanePath()[idx])).second) ++count;
            }
        }
        for (const auto& candidate : compareSession_.CandidatePool()) {
            if (candidate.empty() || compareSession_.CandidateExcluded(candidate) || !IsCompareRasterPath(candidate)) continue;
            if (seen.insert(LogicalCacheKey(candidate)).second) ++count;
        }
        return count >= 1u;
    }

    void EnterCollageModeWithItems(
        std::vector<fasticc::CollageSourceItem> items,
        std::unordered_map<std::uint64_t, std::shared_ptr<DecodedImage>> initialPreviews = {},
        fasticc::CollageLayoutKind initialKind = fasticc::CollageLayoutKind::Smart) {
        if (shuttingDown_.load()) return;
        EnsureCollageControls();
        ++collageGeneration_;
        collageExporting_ = false;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::CollageExport);
        ClearCollageSessionResources();

        for (auto& entry : initialPreviews) {
            if (entry.second) collagePreviewImages_[entry.first] = std::move(entry.second);
        }
        collageSession_.Reset(std::move(items), initialKind);
        SetWorkspaceMode(WorkspaceMode::Collage);
        SyncCollageControlsAfterSessionChange(true);
        QueueMissingCollagePreviews();
    }

    void EnterCollageModeWithPaths(const std::vector<std::wstring>& paths) {
        std::vector<fasticc::CollageSourceItem> items;
        items.reserve(paths.size());
        std::unordered_set<LogicalPathKey> seen;
        for (const auto& rawPath : paths) {
            if (rawPath.empty() || !IsCompareRasterPath(rawPath)) continue;
            const auto key = LogicalCacheKey(rawPath);
            if (!seen.insert(key).second) continue;
            fasticc::CollageSourceItem item;
            item.id = collageSession_.AllocateItemId();
            item.path = rawPath;
            try { item.displayName = std::filesystem::path(rawPath).filename().wstring(); } catch (...) {}
            if (item.displayName.empty()) item.displayName = rawPath;
            items.push_back(std::move(item));
        }
        if (items.empty()) {
            ShowToast(L"没有可用于拼合的 2D 图片");
            return;
        }
        EnterCollageModeWithItems(std::move(items));
    }

    void EnterCollageModeFromNormal() {
        std::wstring reason;
        if (!OperationAvailable(kOperationCollage, &reason)) {
            if (!reason.empty()) ShowToast(reason);
            return;
        }
        std::vector<fasticc::CollageSourceItem> items;
        std::unordered_map<std::uint64_t, std::shared_ptr<DecodedImage>> previews;
        if (folderBrowse_.HasExplicitInputSource() && files_.size() >= 2u) {
            std::unordered_set<LogicalPathKey> seen;
            for (const auto& path : files_) {
                if (path.empty() || !IsCompareRasterPath(path)) continue;
                if (!seen.insert(LogicalCacheKey(path)).second) continue;
                fasticc::CollageSourceItem item;
                item.id = collageSession_.AllocateItemId();
                item.path = path;
                try { item.displayName = std::filesystem::path(path).filename().wstring(); } catch (...) {}
                items.push_back(std::move(item));
            }
        }
        if (items.empty()) {
            const std::wstring current = CurrentSourcePath();
            if (!current.empty() && IsCompareRasterPath(current)) {
                fasticc::CollageSourceItem item;
                item.id = collageSession_.AllocateItemId();
                item.path = current;
                try { item.displayName = std::filesystem::path(current).filename().wstring(); } catch (...) {}
                if (currentImage_ && currentImage_->width > 0u && currentImage_->height > 0u) {
                    item.width = currentImage_->sourceWidth > 0u ? currentImage_->sourceWidth : currentImage_->width;
                    item.height = currentImage_->sourceHeight > 0u ? currentImage_->sourceHeight : currentImage_->height;
                    item.dimensionsReady = true;
                    previews[item.id] = currentImage_;
                }
                items.push_back(std::move(item));
            } else if (current.empty() && currentImage_ && currentClipboardEncodedBytes_ && !currentClipboardEncodedBytes_->empty()) {
                fasticc::CollageSourceItem item;
                item.id = collageSession_.AllocateItemId();
                item.isClipboard = true;
                item.displayName = L"剪贴板图片";
                item.clipboardEncodedBytes = currentClipboardEncodedBytes_;
                item.width = currentImage_->width;
                item.height = currentImage_->height;
                item.dimensionsReady = true;
                previews[item.id] = currentImage_;
                items.push_back(std::move(item));
            }
        }
        EnterCollageModeWithItems(std::move(items), std::move(previews));
        if (collageSession_.ItemCount() < 2u) {
            ShowToast(L"已进入拼合图片：点击“+ 添加”、拖入文件或按 Ctrl+V 粘贴更多图片");
        }
    }

    void EnterCollageModeFromCompare() {
        if (workspaceMode_ != WorkspaceMode::Compare || autoCompareTransferActive_) return;

        // Snapshot ALL loaded visible panes + ALL non-excluded candidate pool items
        // BEFORE exiting Compare mode (ExitCompareWorkspace clears Compare state).
        std::vector<fasticc::CollageSourceItem> items;
        std::unordered_map<std::uint64_t, std::shared_ptr<DecodedImage>> previews;
        std::unordered_set<LogicalPathKey> seen;

        const auto roleOrder = compareSession_.RoleOrder();
        for (CompareRole role : roleOrder) {
            const std::size_t idx = CompareRoleIndex(role);
            const auto kind = compareSession_.PaneSourceKind()[idx];
            if (kind == ImageLoadSourceKind::Clipboard) {
                const auto img = compareSession_.PaneImage()[idx];
                const auto bytes = compareSession_.PaneClipboardBytes()[idx];
                if (!img && (!bytes || bytes->empty())) continue;
                fasticc::CollageSourceItem item;
                item.id = collageSession_.AllocateItemId();
                item.isClipboard = true;
                item.displayName = compareSession_.PaneDisplayName()[idx].empty()
                    ? L"剪贴板图片" : compareSession_.PaneDisplayName()[idx];
                item.clipboardEncodedBytes = bytes;
                if (img && img->width > 0u && img->height > 0u) {
                    item.width = img->sourceWidth > 0u ? img->sourceWidth : img->width;
                    item.height = img->sourceHeight > 0u ? img->sourceHeight : img->height;
                    item.dimensionsReady = true;
                    previews[item.id] = img;
                }
                items.push_back(std::move(item));
                continue;
            }
            const std::wstring path = compareSession_.PanePath()[idx];
            if (path.empty() || !IsCompareRasterPath(path)) continue;
            if (!seen.insert(LogicalCacheKey(path)).second) continue;
            fasticc::CollageSourceItem item;
            item.id = collageSession_.AllocateItemId();
            item.path = path;
            try { item.displayName = std::filesystem::path(path).filename().wstring(); } catch (...) {}
            if (const auto img = compareSession_.PaneImage()[idx]; img && img->width > 0u && img->height > 0u) {
                item.width = img->sourceWidth > 0u ? img->sourceWidth : img->width;
                item.height = img->sourceHeight > 0u ? img->sourceHeight : img->height;
                item.dimensionsReady = true;
                previews[item.id] = img;
            }
            items.push_back(std::move(item));
        }

        for (const auto& candidate : compareSession_.CandidatePool()) {
            if (candidate.empty() || compareSession_.CandidateExcluded(candidate) || !IsCompareRasterPath(candidate)) {
                continue;
            }
            if (!seen.insert(LogicalCacheKey(candidate)).second) continue;
            fasticc::CollageSourceItem item;
            item.id = collageSession_.AllocateItemId();
            item.path = candidate;
            try { item.displayName = std::filesystem::path(candidate).filename().wstring(); } catch (...) {}
            items.push_back(std::move(item));
        }

        if (items.empty()) {
            ShowToast(L"当前对比会话中没有可拼合的图片");
            return;
        }

        ExitCompareWorkspace();
        if (workspaceMode_ != WorkspaceMode::Normal) return;
        EnterCollageModeWithItems(std::move(items), std::move(previews));
    }

    void OpenNormalThumbnailSelectionInCollage() {
        if (normalThumbnailSelection_.size() < 2u) {
            ShowToast(L"请选择至少 2 张图片进行拼合", fasticc::UiToastKind::Status);
            return;
        }
        std::vector<std::wstring> paths = normalThumbnailSelection_;
        normalThumbnailBrowserState_.visible = false;
        normalThumbnailBrowserState_.closing = false;
        CloseThumbnailPopupPanels(false);
        HideThumbnailSearchEdit();
        normalThumbnailSelection_.clear();
        normalThumbnailSelectionAnchor_.reset();
        if (workspaceMode_ == WorkspaceMode::Compare) {
            ExitCompareWorkspace();
            if (workspaceMode_ != WorkspaceMode::Normal) return;
        }
        EnterCollageModeWithPaths(paths);
    }

    void EnterCollageModeFromTemporaryGroup() {
        std::vector<std::wstring> paths;
        for (const auto& path : temporaryGroupRuntime_.State().paths) {
            if (path.empty() || TemporaryGroupPathMissing(path) || !IsCompareRasterPath(path)) continue;
            paths.push_back(path);
        }
        if (paths.size() < 2u) {
            ShowToast(L"选片篮中至少需要 2 张可用图片才能拼合");
            return;
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            ExitCompareWorkspace();
            if (workspaceMode_ != WorkspaceMode::Normal) return;
        }
        if (workspaceMode_ != WorkspaceMode::Normal && workspaceMode_ != WorkspaceMode::Collage) {
            ShowToast(L"请先退出当前模式，再从选片篮拼合图片");
            return;
        }
        EnterCollageModeWithPaths(paths);
    }

    void CancelCollageMode() {
        if (!IsCollageMode()) return;
        ++collageGeneration_;
        collageExporting_ = false;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::CollageExport);
        ClearCollageSessionResources();
        SetWorkspaceMode(WorkspaceMode::Normal);
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    void AddCollageFiles(const std::vector<std::wstring>& paths) {
        if (!IsCollageMode() || collageExporting_ || paths.empty()) return;
        std::vector<fasticc::CollageSourceItem> added;
        added.reserve(paths.size());
        for (const auto& path : paths) {
            if (path.empty() || !IsCompareRasterPath(path)) continue;
            fasticc::CollageSourceItem item;
            item.id = collageSession_.AllocateItemId();
            item.path = path;
            try { item.displayName = std::filesystem::path(path).filename().wstring(); } catch (...) {}
            if (item.displayName.empty()) item.displayName = path;
            added.push_back(std::move(item));
        }
        if (added.empty()) {
            ShowToast(L"未添加文件：请选择支持的 2D 图片格式");
            return;
        }
        const std::size_t addedCount = added.size();
        collageSession_.AddItems(std::move(added), true);
        SyncCollageControlsAfterSessionChange(true);
        QueueMissingCollagePreviews();
        ShowToast(L"已添加 " + std::to_wstring(addedCount) + L" 张图片");
    }

    void PickAndAddCollageFiles() {
        if (!IsCollageMode() || collageExporting_) return;
        IFileOpenDialog* dialog = nullptr;
        if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))) || !dialog) {
            return;
        }
        DWORD options = 0u;
        dialog->GetOptions(&options);
        dialog->SetOptions(options | FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM);
        dialog->SetTitle(L"添加图片到拼合画布");
        static const COMDLG_FILTERSPEC kFilters[] = {
            {L"支持的图片", L"*.jpg;*.jpeg;*.png;*.webp;*.bmp;*.tif;*.tiff;*.gif;*.heic;*.heif;*.avif;*.psd;*.psb;*.cr2;*.cr3;*.nef;*.arw;*.dng;*.raf;*.orf;*.rw2"},
            {L"所有文件", L"*.*"}
        };
        dialog->SetFileTypes(static_cast<UINT>(std::size(kFilters)), kFilters);
        dialog->SetFileTypeIndex(1);

        std::wstring initialDir;
        for (const auto& item : collageSession_.Items()) {
            if (!item.path.empty()) {
                try { initialDir = std::filesystem::path(item.path).parent_path().wstring(); } catch (...) {}
                if (!initialDir.empty()) break;
            }
        }
        if (initialDir.empty() && !CurrentSourcePath().empty()) {
            try { initialDir = std::filesystem::path(CurrentSourcePath()).parent_path().wstring(); } catch (...) {}
        }
        if (!initialDir.empty()) {
            IShellItem* folderItem = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(initialDir.c_str(), nullptr, IID_PPV_ARGS(&folderItem))) && folderItem) {
                dialog->SetFolder(folderItem);
                SafeRelease(folderItem);
            }
        }

        std::vector<std::wstring> selectedPaths;
        if (SUCCEEDED(dialog->Show(hwnd_))) {
            IShellItemArray* results = nullptr;
            if (SUCCEEDED(dialog->GetResults(&results)) && results) {
                DWORD count = 0u;
                results->GetCount(&count);
                selectedPaths.reserve(count);
                for (DWORD i = 0u; i < count; ++i) {
                    IShellItem* item = nullptr;
                    if (SUCCEEDED(results->GetItemAt(i, &item)) && item) {
                        PWSTR filePath = nullptr;
                        if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &filePath)) && filePath) {
                            selectedPaths.emplace_back(filePath);
                            CoTaskMemFree(filePath);
                        }
                        SafeRelease(item);
                    }
                }
                SafeRelease(results);
            }
        }
        SafeRelease(dialog);
        if (!selectedPaths.empty()) {
            AddCollageFiles(selectedPaths);
        }
    }

    void PasteClipboardIntoCollage() {
        if (!IsCollageMode() || collageExporting_) return;
        if (!ClipboardImageAvailable()) {
            ShowToast(L"剪贴板中没有可粘贴的图片");
            return;
        }
        ImageLoadSource source;
        std::wstring error;
        if (!ReadClipboardImageSource(source, error) || !source.encodedBytes || source.encodedBytes->empty()) {
            ShowToast(error.empty() ? L"无法读取剪贴板图片" : error, fasticc::UiToastKind::WarningOrError);
            return;
        }
        fasticc::CollageSourceItem item;
        item.id = collageSession_.AllocateItemId();
        item.isClipboard = true;
        item.displayName = source.displayName.empty() ? L"剪贴板图片" : source.displayName;
        item.clipboardEncodedBytes = source.encodedBytes;
        collageSession_.AddItems({std::move(item)}, true);
        SyncCollageControlsAfterSessionChange(true);
        QueueMissingCollagePreviews();
        ShowToast(L"已粘贴剪贴板图片到拼合画布");
    }

    void QueueMissingCollagePreviews() {
        if (!IsCollageMode() || shuttingDown_.load()) return;
        struct PendingItem {
            std::uint64_t id = 0u;
            std::wstring path;
            bool isClipboard = false;
            std::shared_ptr<const std::vector<BYTE>> clipboardBytes;
        };
        std::vector<PendingItem> todo;
        for (const auto& item : collageSession_.Items()) {
            if (collagePreviewImages_.find(item.id) != collagePreviewImages_.end() && item.dimensionsReady) {
                continue;
            }
            if (item.loadFailed) continue;
            todo.push_back(PendingItem{item.id, item.path, item.isClipboard, item.clipboardEncodedBytes});
        }
        if (todo.empty()) return;
        if (!ArmOwnerCompletionTimer()) return;

        const std::uint64_t generation = collageGeneration_.load(std::memory_order_acquire);
        const std::wstring profile = monitorProfilePath_;
        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back([this, generation, profile, todo = std::move(todo)]() mutable {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                const auto cancelled = [this, generation]() {
                    return shuttingDown_.load(std::memory_order_acquire) ||
                        generation != collageGeneration_.load(std::memory_order_acquire);
                };
                const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                IWICImagingFactory* factory = nullptr;
                const HRESULT factoryHr = CoCreateInstance(
                    CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
                if (SUCCEEDED(factoryHr) && factory) {
                    for (const auto& job : todo) {
                        if (cancelled()) break;
                        auto result = std::make_unique<CollagePreviewAsyncResult>();
                        result->generation = generation;
                        result->itemId = job.id;
                        std::shared_ptr<DecodedImage> decoded;
                        HRESULT hr = E_FAIL;
                        try {
                            if (job.isClipboard && job.clipboardBytes && !job.clipboardBytes->empty()) {
                                hr = DecodeWithWicMemory(
                                    factory, *job.clipboardBytes, profile, false, decoded,
                                    1024u, false, cancelled);
                            } else if (!job.path.empty()) {
                                hr = DecodeImageFile(
                                    factory, job.path, profile, decoded,
                                    1024u, false, false, cancelled);
                            }
                        } catch (...) {
                            hr = E_FAIL;
                            decoded.reset();
                        }
                        if (cancelled()) break;
                        if (SUCCEEDED(hr) && decoded && decoded->width > 0u && decoded->height > 0u) {
                            result->success = true;
                            result->sourceWidth = decoded->sourceWidth > 0u ? decoded->sourceWidth : decoded->width;
                            result->sourceHeight = decoded->sourceHeight > 0u ? decoded->sourceHeight : decoded->height;
                            result->previewImage = std::move(decoded);
                        } else {
                            result->success = false;
                        }
                        collagePreviewMailbox_.PublishRetained(std::move(result), [this](std::uintptr_t id) {
                            return hwnd_ && IsWindow(hwnd_) &&
                                PostMessageW(hwnd_, kMessageCollagePreviewReady, 0, static_cast<LPARAM>(id));
                        });
                    }
                }
                ClearWorkerColorContextCache();
                SafeRelease(factory);
                if (SUCCEEDED(com)) CoUninitialize();
            });
        } catch (...) {
        }
    }

    void HandleCollagePreviewReady(CollagePreviewAsyncResult* rawResult) {
        std::unique_ptr<CollagePreviewAsyncResult> result(rawResult);
        if (!result || !IsCollageMode() || result->generation != collageGeneration_.load(std::memory_order_acquire)) {
            return;
        }
        if (result->success && result->previewImage) {
            collagePreviewImages_[result->itemId] = result->previewImage;
            if (auto it = collagePreviewBitmaps_.find(result->itemId); it != collagePreviewBitmaps_.end()) {
                SafeRelease(it->second);
                collagePreviewBitmaps_.erase(it);
            }
            collageSession_.UpdateItemDimensions(result->itemId, result->sourceWidth, result->sourceHeight, false);
        } else {
            collageSession_.UpdateItemDimensions(result->itemId, 1000u, 1000u, true);
        }
        SyncCollageControlsAfterSessionChange(false);
        if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
    }

    void DrainCollageCompletions(bool closing) {
        if (collageDrainingCompletions_) return;
        collageDrainingCompletions_ = true;
        struct DrainGuard { bool& active; ~DrainGuard() { active = false; } } guard{collageDrainingCompletions_};
        if (closing) {
            collageExporting_ = false;
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::CollageExport);
        }
        while (auto preview = collagePreviewMailbox_.TakeOldest()) {
            if (!closing) HandleCollagePreviewReady(preview.release());
        }
        while (auto exp = collageExportMailbox_.TakeOldest()) {
            if (!closing) HandleCollageExportReady(exp.release());
        }
    }

    D2D1_RECT_F CollageCanvasScreenRect() const {
        const auto& layout = collageSession_.CurrentLayout();
        const RECT safe = OverlaySafeViewportRect();
        const float pad = UiF(24.0f);
        const float availW = std::max(UiF(64.0f), static_cast<float>(safe.right - safe.left) - pad * 2.0f);
        const float availH = std::max(UiF(64.0f), static_cast<float>(safe.bottom - safe.top) - pad * 2.0f);
        if (!layout.Valid()) {
            const float w = std::min(availW, UiF(520.0f));
            const float h = std::min(availH, UiF(340.0f));
            const float cx = static_cast<float>(safe.left + safe.right) * 0.5f;
            const float cy = static_cast<float>(safe.top + safe.bottom) * 0.5f;
            return D2D1::RectF(cx - w * 0.5f, cy - h * 0.5f, cx + w * 0.5f, cy + h * 0.5f);
        }
        const float fitScale = std::min(
            availW / static_cast<float>(layout.canvasWidth),
            availH / static_cast<float>(layout.canvasHeight));
        const float scale = fitScale * std::clamp(collageZoom_, 0.35f, 4.0f);
        const float drawW = static_cast<float>(layout.canvasWidth) * scale;
        const float drawH = static_cast<float>(layout.canvasHeight) * scale;
        const float cx = static_cast<float>(safe.left + safe.right) * 0.5f + collagePanX_;
        const float cy = static_cast<float>(safe.top + safe.bottom) * 0.5f + collagePanY_;
        return D2D1::RectF(cx - drawW * 0.5f, cy - drawH * 0.5f, cx + drawW * 0.5f, cy + drawH * 0.5f);
    }

    D2D1_RECT_F CollageRectToScreen(const fasticc::CollageRect& rect, const D2D1_RECT_F& canvasScreen) const noexcept {
        const auto& layout = collageSession_.CurrentLayout();
        if (!layout.Valid()) return D2D1::RectF();
        const float sx = (canvasScreen.right - canvasScreen.left) / static_cast<float>(layout.canvasWidth);
        const float sy = (canvasScreen.bottom - canvasScreen.top) / static_cast<float>(layout.canvasHeight);
        return D2D1::RectF(
            canvasScreen.left + static_cast<float>(rect.left) * sx,
            canvasScreen.top + static_cast<float>(rect.top) * sy,
            canvasScreen.left + static_cast<float>(rect.right) * sx,
            canvasScreen.top + static_cast<float>(rect.bottom) * sy);
    }

    ID2D1Bitmap* EnsureCollagePreviewBitmap(std::uint64_t itemId) {
        if (!renderTarget_) return nullptr;
        if (auto it = collagePreviewBitmaps_.find(itemId); it != collagePreviewBitmaps_.end() && it->second) {
            return it->second;
        }
        auto imgIt = collagePreviewImages_.find(itemId);
        if (imgIt == collagePreviewImages_.end() || !imgIt->second) return nullptr;
        const auto& img = *imgIt->second;
        const auto& pixels = img.displayPixels.empty() ? img.srgbPixels : img.displayPixels;
        if (img.width == 0u || img.height == 0u ||
            pixels.size() < static_cast<std::size_t>(img.width) * static_cast<std::size_t>(img.height) * 4u) {
            return nullptr;
        }
        const D2D1_BITMAP_PROPERTIES props = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        ID2D1Bitmap* bmp = nullptr;
        if (SUCCEEDED(renderTarget_->CreateBitmap(
                D2D1::SizeU(img.width, img.height), pixels.data(), img.width * 4u, props, &bmp)) && bmp) {
            collagePreviewBitmaps_[itemId] = bmp;
            return bmp;
        }
        return nullptr;
    }

    void DrawCollageWorkspace() {
        if (!renderTarget_ || !IsCollageMode()) return;
        const auto& layout = collageSession_.CurrentLayout();
        const auto& style = collageSession_.Style();
        const D2D1_RECT_F canvasRect = CollageCanvasScreenRect();

        if (!layout.Valid() || collageSession_.ItemCount() == 0u) {
            ID2D1SolidColorBrush* bg = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kSurfaceCard.Rf(), fasticc::UiPalette::kSurfaceCard.Gf(), fasticc::UiPalette::kSurfaceCard.Bf(), 0.98f));
            ID2D1SolidColorBrush* border = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kControlBorder.Rf(), fasticc::UiPalette::kControlBorder.Gf(), fasticc::UiPalette::kControlBorder.Bf(), 1.0f));
            ID2D1SolidColorBrush* txt = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kTextSecondary.Rf(), fasticc::UiPalette::kTextSecondary.Gf(), fasticc::UiPalette::kTextSecondary.Bf(), 1.0f));
            if (bg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(canvasRect, UiF(10.0f), UiF(10.0f)), bg);
            if (border) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(canvasRect, UiF(10.0f), UiF(10.0f)), border, UiF(1.5f));
            if (timelineTextFormat_ && txt) {
                const auto oldAlignment = timelineTextFormat_->GetTextAlignment();
                const auto oldParagraph = timelineTextFormat_->GetParagraphAlignment();
                const auto oldWrapping = timelineTextFormat_->GetWordWrapping();
                timelineTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                timelineTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                timelineTextFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                const std::wstring hint = L"拖入图片、按 Ctrl+V 粘贴，或点击下方「+ 添加」开始拼合图片";
                renderTarget_->DrawTextW(hint.c_str(), static_cast<UINT32>(hint.size()), timelineTextFormat_, canvasRect, txt, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                timelineTextFormat_->SetTextAlignment(oldAlignment);
                timelineTextFormat_->SetParagraphAlignment(oldParagraph);
                timelineTextFormat_->SetWordWrapping(oldWrapping);
            }
            SafeRelease(txt); SafeRelease(border); SafeRelease(bg);
            return;
        }

        if (style.backgroundKind == fasticc::CollageBackgroundKind::Transparent) {
            DrawTransparencyCheckerboard(canvasRect);
        } else {
            const auto bgColor = fasticc::ResolveCollageBackgroundColor(style);
            ID2D1SolidColorBrush* bgBrush = GetCachedSolidColorBrush(D2D1::ColorF(
                static_cast<float>(bgColor.r) / 255.0f,
                static_cast<float>(bgColor.g) / 255.0f,
                static_cast<float>(bgColor.b) / 255.0f,
                1.0f));
            if (bgBrush) {
                renderTarget_->FillRectangle(canvasRect, bgBrush);
                SafeRelease(bgBrush);
            }
        }

        ID2D1SolidColorBrush* placeholderFill = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kGroupBg.Rf(), fasticc::UiPalette::kGroupBg.Gf(), fasticc::UiPalette::kGroupBg.Bf(), 1.0f));
        ID2D1SolidColorBrush* emptySlotBorder = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kControlBorder.Rf(), fasticc::UiPalette::kControlBorder.Gf(), fasticc::UiPalette::kControlBorder.Bf(), 1.0f));
        ID2D1SolidColorBrush* selectStroke = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kPrimarySubmit.Rf(), fasticc::UiPalette::kPrimarySubmit.Gf(), fasticc::UiPalette::kPrimarySubmit.Bf(), 0.96f));
        ID2D1SolidColorBrush* hoverStroke = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kBrandAccent.Rf(), fasticc::UiPalette::kBrandAccent.Gf(), fasticc::UiPalette::kBrandAccent.Bf(), 1.0f));
        ID2D1SolidColorBrush* labelText = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kTextSecondary.Rf(), fasticc::UiPalette::kTextSecondary.Gf(), fasticc::UiPalette::kTextSecondary.Bf(), 1.0f));

        const auto selectedItem = collageSession_.SelectedItem();
        for (std::size_t ci = 0u; ci < layout.cells.size(); ++ci) {
            const auto& cell = layout.cells[ci];
            const D2D1_RECT_F dst = CollageRectToScreen(cell.destRect, canvasRect);
            if (dst.right <= dst.left || dst.bottom <= dst.top) continue;

            if (cell.itemIndex < 0 || static_cast<std::size_t>(cell.itemIndex) >= collageSession_.ItemCount()) {
                if (emptySlotBorder) {
                    renderTarget_->DrawRectangle(dst, emptySlotBorder, UiF(1.0f));
                }
                continue;
            }

            const auto& item = collageSession_.Items()[static_cast<std::size_t>(cell.itemIndex)];
            ID2D1Bitmap* bmp = EnsureCollagePreviewBitmap(item.id);
            if (bmp) {
                const D2D1_SIZE_F bmpSize = bmp->GetSize();
                const D2D1_RECT_F srcRect = D2D1::RectF(
                    cell.srcCropNorm.left * bmpSize.width,
                    cell.srcCropNorm.top * bmpSize.height,
                    cell.srcCropNorm.right * bmpSize.width,
                    cell.srcCropNorm.bottom * bmpSize.height);
                DrawBitmapScaled(bmp, dst, 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, &srcRect);
            } else {
                if (placeholderFill) renderTarget_->FillRectangle(dst, placeholderFill);
                if (timelineTextFormat_ && labelText && (dst.right - dst.left) > UiF(40.0f)) {
                    const std::wstring msg = item.loadFailed ? L"读取失败" : L"加载中…";
                    DrawThumbnailText(msg, dst, labelText, DWRITE_TEXT_ALIGNMENT_CENTER);
                }
            }

            const bool isSelected = selectedItem && *selectedItem == static_cast<std::size_t>(cell.itemIndex);
            const bool isSwapTarget = collageDragMode_ == CollageDragMode::CellDrag &&
                collageDragSwapTargetCell_ && *collageDragSwapTargetCell_ == ci;
            const bool isHovered = collageHoverCell_ && *collageHoverCell_ == ci && collageDragMode_ == CollageDragMode::None;

            if (isSwapTarget && selectStroke) {
                // The drop target is an outline, never a tint over image pixels.
                renderTarget_->DrawRectangle(dst, selectStroke, UiF(3.0f));
            } else if (isSelected && selectStroke) {
                renderTarget_->DrawRectangle(dst, selectStroke, UiF(2.5f));
            } else if (isHovered && hoverStroke) {
                renderTarget_->DrawRectangle(dst, hoverStroke, UiF(1.6f));
            }
        }

        const std::optional<std::size_t> activeDivider =
            (collageDragMode_ == CollageDragMode::DividerDrag && collageDragDividerIndex_)
                ? collageDragDividerIndex_ : collageHoverDivider_;
        if (activeDivider && *activeDivider < layout.dividers.size() && selectStroke) {
            const auto& div = layout.dividers[*activeDivider];
            const D2D1_RECT_F divScreen = CollageRectToScreen(div.bounds, canvasRect);
            if (div.verticalLine) {
                const float midX = (divScreen.left + divScreen.right) * 0.5f;
                renderTarget_->DrawLine(D2D1::Point2F(midX, divScreen.top), D2D1::Point2F(midX, divScreen.bottom), selectStroke, UiF(3.0f));
            } else {
                const float midY = (divScreen.top + divScreen.bottom) * 0.5f;
                renderTarget_->DrawLine(D2D1::Point2F(divScreen.left, midY), D2D1::Point2F(divScreen.right, midY), selectStroke, UiF(3.0f));
            }
        }

        const RECT safe = OverlaySafeViewportRect();
        const double mp = (static_cast<double>(layout.canvasWidth) * static_cast<double>(layout.canvasHeight)) / 1000000.0;
        wchar_t mpBuf[32]{};
        swprintf_s(mpBuf, L"%.1f MP", mp);
        const std::wstring pillText = std::to_wstring(collageSession_.ItemCount()) + L" 张 · " +
            layout.variantLabel + L" · " +
            std::to_wstring(layout.canvasWidth) + L"×" + std::to_wstring(layout.canvasHeight) +
            L" (" + mpBuf + L")";
        if (timelineTextFormat_ && safe.right - safe.left >= Ui(52) && safe.bottom - safe.top >= Ui(52)) {
            const float textW = std::ceil(MeasureSingleLineTextWidth(pillText));
            const float width = std::min(textW + UiF(24.0f), static_cast<float>(safe.right - safe.left) - UiF(28.0f));
            const auto bounds = D2D1::RectF(static_cast<float>(safe.left), static_cast<float>(safe.top),
                static_cast<float>(safe.right), static_cast<float>(safe.bottom));
            const auto pill = KeepMetadataHudClearOfPersistentOverlays(D2D1::RectF(
                bounds.left + UiF(14.0f), bounds.top + UiF(12.0f),
                bounds.left + UiF(14.0f) + width, bounds.top + UiF(40.0f)), bounds);
            ID2D1SolidColorBrush* pillBg = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kSurfaceCard.Rf(), fasticc::UiPalette::kSurfaceCard.Gf(), fasticc::UiPalette::kSurfaceCard.Bf(), 0.98f));
            ID2D1SolidColorBrush* pillFg = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kTextPrimary.Rf(), fasticc::UiPalette::kTextPrimary.Gf(), fasticc::UiPalette::kTextPrimary.Bf(), 1.0f));
            const auto rounded = D2D1::RoundedRect(pill, UiF(7.0f), UiF(7.0f));
            auto* pillBorder = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kControlBorder.Rf(), fasticc::UiPalette::kControlBorder.Gf(), fasticc::UiPalette::kControlBorder.Bf()));
            if (pillBg) renderTarget_->FillRoundedRectangle(rounded, pillBg);
            if (pillBorder) renderTarget_->DrawRoundedRectangle(rounded, pillBorder, UiF(1.0f));
            DrawThumbnailText(pillText, D2D1::RectF(pill.left + UiF(8.0f), pill.top,
                pill.right - UiF(8.0f), pill.bottom), pillFg, DWRITE_TEXT_ALIGNMENT_CENTER);
            SafeRelease(pillBorder);
            SafeRelease(pillFg);
            SafeRelease(pillBg);
        }

        SafeRelease(labelText);
        SafeRelease(hoverStroke);
        SafeRelease(selectStroke);
        SafeRelease(emptySlotBorder);
        SafeRelease(placeholderFill);
    }

    std::optional<std::size_t> HitTestCollageDivider(int x, int y) const {
        if (!IsCollageMode() || ToolbarPanelContainsPoint(x, y)) return std::nullopt;
        const auto& layout = collageSession_.CurrentLayout();
        if (!layout.Valid() || layout.dividers.empty()) return std::nullopt;
        const D2D1_RECT_F canvasRect = CollageCanvasScreenRect();
        const float fx = static_cast<float>(x);
        const float fy = static_cast<float>(y);
        const float extraHit = UiF(5.0f);
        for (std::size_t i = 0u; i < layout.dividers.size(); ++i) {
            D2D1_RECT_F r = CollageRectToScreen(layout.dividers[i].bounds, canvasRect);
            r.left -= extraHit; r.right += extraHit;
            r.top -= extraHit; r.bottom += extraHit;
            if (IsPointInsideRect(r, fx, fy)) return i;
        }
        return std::nullopt;
    }

    std::optional<std::size_t> HitTestCollageCell(int x, int y) const {
        if (!IsCollageMode() || ToolbarPanelContainsPoint(x, y)) return std::nullopt;
        const auto& layout = collageSession_.CurrentLayout();
        if (!layout.Valid()) return std::nullopt;
        const D2D1_RECT_F canvasRect = CollageCanvasScreenRect();
        const float fx = static_cast<float>(x);
        const float fy = static_cast<float>(y);
        for (std::size_t i = 0u; i < layout.cells.size(); ++i) {
            if (layout.cells[i].itemIndex < 0) continue;
            const D2D1_RECT_F r = CollageRectToScreen(layout.cells[i].destRect, canvasRect);
            if (IsPointInsideRect(r, fx, fy)) return i;
        }
        return std::nullopt;
    }

    bool HandleCollageSetCursor() {
        if (!IsCollageMode()) return false;
        POINT point{};
        GetCursorPos(&point);
        ScreenToClient(hwnd_, &point);
        if (ToolbarPanelContainsPoint(point.x, point.y)) return false;
        const auto divIdx = (collageDragMode_ == CollageDragMode::DividerDrag && collageDragDividerIndex_)
            ? collageDragDividerIndex_ : HitTestCollageDivider(point.x, point.y);
        if (divIdx && *divIdx < collageSession_.CurrentLayout().dividers.size()) {
            const bool vertical = collageSession_.CurrentLayout().dividers[*divIdx].verticalLine;
            SetCursor(LoadCursorW(nullptr, vertical ? IDC_SIZEWE : IDC_SIZENS));
            return true;
        }
        if (collageDragMode_ == CollageDragMode::CellDrag) {
            SetCursor(LoadCursorW(nullptr, collageDragSwapTargetCell_.has_value() ? IDC_HAND : IDC_SIZEALL));
            return true;
        }
        if (HitTestCollageCell(point.x, point.y)) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return true;
        }
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        return true;
    }

    void HandleCollageLeftButtonDown(int x, int y) {
        if (!IsCollageMode() || collageExporting_) return;
        SetFocus(hwnd_);
        if (const auto divIdx = HitTestCollageDivider(x, y)) {
            const auto& layout = collageSession_.CurrentLayout();
            const auto& div = layout.dividers[*divIdx];
            const fasticc::CollageSliceNode* node = &layout.root;
            for (std::size_t step : div.nodePath) {
                if (step >= node->children.size()) { node = nullptr; break; }
                node = &node->children[step];
            }
            if (node && div.splitIndex + 1u < node->weights.size()) {
                collageDragMode_ = CollageDragMode::DividerDrag;
                collageDragDividerIndex_ = *divIdx;
                collageDragDividerPath_ = div.nodePath;
                collageDragDividerSplitIndex_ = div.splitIndex;
                collageDragDividerVertical_ = div.verticalLine;
                collageDragDividerBeforeFirst_ = node->weights[div.splitIndex];
                collageDragDividerBeforeSecond_ = node->weights[div.splitIndex + 1u];
                collageDragDividerCurrentFirst_ = collageDragDividerBeforeFirst_;
                collageDragDividerCurrentSecond_ = collageDragDividerBeforeSecond_;
                collageDragDividerParentBounds_ = div.parentBounds;
                collageDragStartMouse_ = POINT{x, y};
                BeginPointerInteraction(fasticc::PointerInteractionOwner::CollageDrag);
                InvalidateImageViewport();
                return;
            }
        }
        if (const auto cellIdx = HitTestCollageCell(x, y)) {
            const auto& cell = collageSession_.CurrentLayout().cells[*cellIdx];
            if (cell.itemIndex >= 0 && static_cast<std::size_t>(cell.itemIndex) < collageSession_.ItemCount()) {
                const std::size_t itemIdx = static_cast<std::size_t>(cell.itemIndex);
                collageSession_.SelectItem(itemIdx);
                collageDragMode_ = CollageDragMode::CellDrag;
                collageDragSourceCell_ = *cellIdx;
                collageDragSourceItem_ = itemIdx;
                collageDragSwapTargetCell_.reset();
                collageDragStartMouse_ = POINT{x, y};
                collageDragStartPanU_ = collageSession_.Items()[itemIdx].panU;
                collageDragStartPanV_ = collageSession_.Items()[itemIdx].panV;
                collageDragLastPanU_ = collageDragStartPanU_;
                collageDragLastPanV_ = collageDragStartPanV_;
                BeginPointerInteraction(fasticc::PointerInteractionOwner::CollageDrag);
                InvalidateImageViewport();
                return;
            }
        }
        collageSession_.SelectItem(std::nullopt);
        InvalidateImageViewport();
    }

    void HandleCollageMouseMove(int x, int y) {
        if (!IsCollageMode()) return;
        const D2D1_RECT_F canvasRect = CollageCanvasScreenRect();
        if (collageDragMode_ == CollageDragMode::DividerDrag) {
            const D2D1_RECT_F parentScreen = CollageRectToScreen(collageDragDividerParentBounds_, canvasRect);
            const float span = std::max(16.0f, collageDragDividerVertical_
                ? (parentScreen.right - parentScreen.left)
                : (parentScreen.bottom - parentScreen.top));
            const float deltaPx = collageDragDividerVertical_
                ? static_cast<float>(x - collageDragStartMouse_.x)
                : static_cast<float>(y - collageDragStartMouse_.y);
            const float totalPair = collageDragDividerBeforeFirst_ + collageDragDividerBeforeSecond_;
            const float deltaWeight = (deltaPx / span) * std::max(0.2f, totalPair);
            const float minW = std::min(0.08f, totalPair * 0.25f);
            const float nextFirst = std::clamp(collageDragDividerBeforeFirst_ + deltaWeight, minW, totalPair - minW);
            const float nextSecond = std::max(minW, totalPair - nextFirst);
            collageDragDividerCurrentFirst_ = nextFirst;
            collageDragDividerCurrentSecond_ = nextSecond;
            collageSession_.SetDividerWeights(
                collageDragDividerPath_, collageDragDividerSplitIndex_, nextFirst, nextSecond, false);
            InvalidateImageViewport();
            return;
        }
        if (collageDragMode_ == CollageDragMode::CellDrag && collageDragSourceCell_) {
            const auto targetCell = HitTestCollageCell(x, y);
            if (targetCell && *targetCell != *collageDragSourceCell_) {
                collageDragSwapTargetCell_ = targetCell;
                collageSession_.SetItemPan(collageDragSourceItem_, collageDragStartPanU_, collageDragStartPanV_, false);
                collageDragLastPanU_ = collageDragStartPanU_;
                collageDragLastPanV_ = collageDragStartPanV_;
                InvalidateImageViewport();
                return;
            }
            collageDragSwapTargetCell_.reset();
            const auto& layout = collageSession_.CurrentLayout();
            if (*collageDragSourceCell_ < layout.cells.size()) {
                const auto& cell = layout.cells[*collageDragSourceCell_];
                const D2D1_RECT_F cellScreen = CollageRectToScreen(cell.destRect, canvasRect);
                const float cellW = std::max(16.0f, cellScreen.right - cellScreen.left);
                const float cellH = std::max(16.0f, cellScreen.bottom - cellScreen.top);
                float nextU = collageDragStartPanU_;
                float nextV = collageDragStartPanV_;
                if (cell.srcCropNorm.Width() < 0.995f) {
                    nextU = std::clamp(collageDragStartPanU_ - static_cast<float>(x - collageDragStartMouse_.x) / cellW, 0.0f, 1.0f);
                }
                if (cell.srcCropNorm.Height() < 0.995f) {
                    nextV = std::clamp(collageDragStartPanV_ - static_cast<float>(y - collageDragStartMouse_.y) / cellH, 0.0f, 1.0f);
                }
                collageDragLastPanU_ = nextU;
                collageDragLastPanV_ = nextV;
                if (collageSession_.SetItemPan(collageDragSourceItem_, nextU, nextV, false)) {
                    InvalidateImageViewport();
                }
            }
            return;
        }

        const auto nextDiv = HitTestCollageDivider(x, y);
        const auto nextCell = nextDiv ? std::nullopt : HitTestCollageCell(x, y);
        if (nextDiv != collageHoverDivider_ || nextCell != collageHoverCell_) {
            collageHoverDivider_ = nextDiv;
            collageHoverCell_ = nextCell;
            InvalidateImageViewport();
        }
    }

    void HandleCollageLeftButtonUp(int x, int y) {
        if (GetCapture() == hwnd_) ReleaseCapture();
        if (collageDragMode_ == CollageDragMode::DividerDrag) {
            collageSession_.CommitDividerDrag(
                collageDragDividerPath_, collageDragDividerSplitIndex_,
                collageDragDividerBeforeFirst_, collageDragDividerBeforeSecond_,
                collageDragDividerCurrentFirst_, collageDragDividerCurrentSecond_);
            collageDragMode_ = CollageDragMode::None;
            collageDragDividerIndex_.reset();
            SyncCollageControlsAfterSessionChange(false);
            return;
        }
        if (collageDragMode_ == CollageDragMode::CellDrag) {
            const auto dropCell = HitTestCollageCell(x, y);
            const auto& layout = collageSession_.CurrentLayout();
            if (dropCell && collageDragSourceCell_ && *dropCell != *collageDragSourceCell_ &&
                *dropCell < layout.cells.size() && layout.cells[*dropCell].itemIndex >= 0) {
                collageSession_.SetItemPan(collageDragSourceItem_, collageDragStartPanU_, collageDragStartPanV_, false);
                collageSession_.SwapItems(collageDragSourceItem_, static_cast<std::size_t>(layout.cells[*dropCell].itemIndex));
            } else {
                collageSession_.CommitItemPan(
                    collageDragSourceItem_, collageDragStartPanU_, collageDragStartPanV_,
                    collageDragLastPanU_, collageDragLastPanV_);
            }
            collageDragMode_ = CollageDragMode::None;
            collageDragSourceCell_.reset();
            collageDragSwapTargetCell_.reset();
            SyncCollageControlsAfterSessionChange(false);
        }
    }

    void HandleCollageCaptureChanged() {
        if (collageDragMode_ == CollageDragMode::DividerDrag) {
            collageSession_.SetDividerWeights(
                collageDragDividerPath_, collageDragDividerSplitIndex_,
                collageDragDividerBeforeFirst_, collageDragDividerBeforeSecond_, false);
        } else if (collageDragMode_ == CollageDragMode::CellDrag) {
            collageSession_.SetItemPan(collageDragSourceItem_, collageDragStartPanU_, collageDragStartPanV_, false);
        }
        collageDragMode_ = CollageDragMode::None;
        collageDragSourceCell_.reset();
        collageDragSwapTargetCell_.reset();
        collageDragDividerIndex_.reset();
        InvalidateImageViewport();
    }

    void HandleCollageWheel(int delta) {
        if (!IsCollageMode()) return;
        const float factor = delta > 0 ? 1.12f : (1.0f / 1.12f);
        collageZoom_ = std::clamp(collageZoom_ * factor, 0.4f, 4.0f);
        if (std::abs(collageZoom_ - 1.0f) < 0.05f) {
            collageZoom_ = 1.0f;
            collagePanX_ = 0.0f;
            collagePanY_ = 0.0f;
        }
        InvalidateImageViewport();
    }

    void DeleteSelectedCollageItem() {
        if (!IsCollageMode() || collageExporting_) return;
        if (const auto sel = collageSession_.SelectedItem()) {
            if (collageSession_.RemoveItem(*sel)) {
                SyncCollageControlsAfterSessionChange(true);
            }
        }
    }

    void ShowCollageContextMenu(int screenX, int screenY) {
        if (!IsCollageMode() || collageExporting_) return;
        POINT screen{screenX, screenY};
        if (screen.x == -1 && screen.y == -1) GetCursorPos(&screen);
        POINT client = screen;
        ScreenToClient(hwnd_, &client);
        if (const auto hitCell = HitTestCollageCell(client.x, client.y)) {
            const auto& cell = collageSession_.CurrentLayout().cells[*hitCell];
            if (cell.itemIndex >= 0 && static_cast<std::size_t>(cell.itemIndex) < collageSession_.ItemCount()) {
                collageSession_.SelectItem(static_cast<std::size_t>(cell.itemIndex));
                InvalidateImageViewport();
            }
        }
        const auto sel = collageSession_.SelectedItem();
        const bool hasSel = sel.has_value();
        std::vector<ContextPopupItem> items;
        if (hasSel) {
            items.push_back({kContextCollageMovePrev, L"前移一位", *sel > 0u, false});
            items.push_back({kContextCollageMoveNext, L"后移一位", *sel + 1u < collageSession_.ItemCount(), false});
            items.push_back({kContextCollageResetPan, L"重置构图位置", true, false});
            items.push_back({kContextCollageRemove, L"移除此图", true, false});
            items.push_back({0u, L"", false, true});
        }
        items.push_back({kContextCollageAddFiles, L"添加图片…", true, false});
        items.push_back({kContextCollagePaste, L"粘贴剪贴板图片", ClipboardImageAvailable(), false});
        ShowRoundedContextPopup(std::move(items), screen.x, screen.y);
    }

    void HandleCollageKeyRoute(WPARAM key, bool control) {
        if (!IsCollageMode() || collageExporting_) return;
        if (control && key == 'Z') {
            if (collageSession_.Undo()) SyncCollageControlsAfterSessionChange(true);
            return;
        }
        if (control && key == 'V') {
            PasteClipboardIntoCollage();
            return;
        }
        if (key == '0' || ShortcutMatches(settings_.shortcutFit, key)) {
            collageZoom_ = 1.0f;
            collagePanX_ = 0.0f;
            collagePanY_ = 0.0f;
            InvalidateImageViewport();
            return;
        }
        if (key == VK_LEFT) {
            if (const auto sel = collageSession_.SelectedItem(); sel && collageSession_.MoveItem(*sel, -1)) {
                SyncCollageControlsAfterSessionChange(false);
            }
            return;
        }
        if (key == VK_RIGHT) {
            if (const auto sel = collageSession_.SelectedItem(); sel && collageSession_.MoveItem(*sel, 1)) {
                SyncCollageControlsAfterSessionChange(false);
            }
            return;
        }
    }

    void ChooseCollageCustomBackground() {
        if (!IsCollageMode() || collageExporting_) return;
        const auto current = fasticc::ResolveCollageBackgroundColor(collageSession_.Style());
        static COLORREF custom[16]{};
        CHOOSECOLORW choose{};
        choose.lStructSize = sizeof(choose);
        choose.hwndOwner = hwnd_;
        choose.rgbResult = RGB(current.r, current.g, current.b);
        choose.lpCustColors = custom;
        choose.Flags = CC_FULLOPEN | CC_RGBINIT;
        if (!ChooseColorW(&choose)) return;
        collageSession_.SetCustomBackground(fasticc::CollageColor{
            GetRValue(choose.rgbResult), GetGValue(choose.rgbResult), GetBValue(choose.rgbResult), 255u});
        SyncCollageControlsAfterSessionChange(false);
    }

    bool HandleCollageCommand(UINT id, UINT notification) {
        switch (id) {
            case kButtonCollageSmart:
                if (IsCollageMode() && !collageExporting_ && collageSession_.SetLayoutKind(fasticc::CollageLayoutKind::Smart))
                    SyncCollageControlsAfterSessionChange(true);
                return true;
            case kButtonCollageGrid:
                if (IsCollageMode() && !collageExporting_ && collageSession_.SetLayoutKind(fasticc::CollageLayoutKind::Grid))
                    SyncCollageControlsAfterSessionChange(true);
                return true;
            case kButtonCollageLong:
                if (IsCollageMode() && !collageExporting_ && collageSession_.SetLayoutKind(fasticc::CollageLayoutKind::LongImage))
                    SyncCollageControlsAfterSessionChange(true);
                return true;
            case kButtonCollageWide:
                if (IsCollageMode() && !collageExporting_ && collageSession_.SetLayoutKind(fasticc::CollageLayoutKind::WideImage))
                    SyncCollageControlsAfterSessionChange(true);
                return true;
            case kEditCollageRows:
            case kEditCollageCols:
                if (notification == EN_CHANGE && IsCollageMode() && !collageUpdatingControls_) {
                    ApplyCollageGridDimensionInputs();
                }
                return true;
            case kEditCollageOutputWidth:
                if (IsCollageMode() && !collageUpdatingControls_) {
                    if (notification == EN_CHANGE) PreviewCollageOutputDimension(true);
                    else if (notification == EN_KILLFOCUS) CommitCollageOutputDimension(true);
                }
                return true;
            case kEditCollageOutputHeight:
                if (IsCollageMode() && !collageUpdatingControls_) {
                    if (notification == EN_CHANGE) PreviewCollageOutputDimension(false);
                    else if (notification == EN_KILLFOCUS) CommitCollageOutputDimension(false);
                }
                return true;
            case kButtonCollageSizeAuto:
                if (IsCollageMode() && !collageExporting_ && collageSession_.ResetOutputSizeAuto()) {
                    SyncCollageControlsAfterSessionChange(true);
                }
                return true;
            case kButtonCollageGridRatio:
                if (IsCollageMode() && !collageExporting_ && collageSession_.ToggleGridSquareCells())
                    SyncCollageControlsAfterSessionChange(false);
                return true;
            case kButtonCollageVariant:
                if (IsCollageMode() && !collageExporting_ && collageSession_.CycleSmartVariant())
                    SyncCollageControlsAfterSessionChange(false);
                return true;
            case kButtonCollageReorder:
                if (IsCollageMode() && !collageExporting_ && collageSession_.ToggleSmartAllowReorder())
                    SyncCollageControlsAfterSessionChange(false);
                return true;
            case kButtonCollageAdd:
            case kContextCollageAddFiles:
                PickAndAddCollageFiles();
                return true;
            case kButtonCollageGap:
                if (IsCollageMode() && !collageExporting_ && collageSession_.CycleGap())
                    SyncCollageControlsAfterSessionChange(false);
                return true;
            case kButtonCollageBackground:
                if (IsCollageMode() && !collageExporting_) {
                    if ((GetKeyState(VK_SHIFT) & 0x8000) != 0) ChooseCollageCustomBackground();
                    else if (collageSession_.CycleBackground()) SyncCollageControlsAfterSessionChange(false);
                }
                return true;
            case kButtonCollageUndo:
                if (IsCollageMode() && !collageExporting_ && collageSession_.Undo())
                    SyncCollageControlsAfterSessionChange(true);
                return true;
            case kButtonCollageCancel:
                CancelCollageMode();
                return true;
            case kButtonCollageExport:
                ConfirmCollageExport();
                return true;
            case kContextCollageRemove:
                DeleteSelectedCollageItem();
                return true;
            case kContextCollageMovePrev:
                if (const auto sel = collageSession_.SelectedItem(); sel && collageSession_.MoveItem(*sel, -1))
                    SyncCollageControlsAfterSessionChange(false);
                return true;
            case kContextCollageMoveNext:
                if (const auto sel = collageSession_.SelectedItem(); sel && collageSession_.MoveItem(*sel, 1))
                    SyncCollageControlsAfterSessionChange(false);
                return true;
            case kContextCollageResetPan:
                if (const auto sel = collageSession_.SelectedItem(); sel && collageSession_.ResetItemPan(*sel))
                    SyncCollageControlsAfterSessionChange(false);
                return true;
            case kContextCollagePaste:
                PasteClipboardIntoCollage();
                return true;
            default:
                return false;
        }
    }

    static bool CollageHasFullResolutionSrgbPixels(const DecodedImage& image) noexcept {
        if (image.width == 0u || image.height == 0u || image.maximumDecodedEdge != 0u ||
            image.displayProxy || image.sequenceProxy || image.progressiveDraft ||
            image.fromRawPreview || image.fromPsdPreview) {
            return false;
        }
        const std::uint64_t pixelCount =
            static_cast<std::uint64_t>(image.width) * image.height;
        if (pixelCount > static_cast<std::uint64_t>(std::numeric_limits<std::size_t>::max() / 4u)) {
            return false;
        }
        return image.srgbPixels.size() >= static_cast<std::size_t>(pixelCount * 4u);
    }

    struct CollageExportAuthorization {
        std::wstring targetPath;
        fasticc::FileIdentityRecord targetIdentity{};
        bool targetExists = false;
    };

    bool CaptureCollageExportAuthorization(
        const std::wstring& selectedTargetPath,
        const std::vector<fasticc::CollageSourceItem>& items,
        CollageExportAuthorization& authorization,
        std::wstring& error) {
        authorization = {};
        error.clear();
        if (selectedTargetPath.empty()) {
            error = L"拼合导出目标为空，未导出。";
            return false;
        }

        std::error_code pathError;
        const auto absoluteTarget = std::filesystem::absolute(
            std::filesystem::path(selectedTargetPath), pathError).lexically_normal();
        if (pathError || absoluteTarget.filename().empty()) {
            error = L"无法确认拼合导出目标，未导出。";
            return false;
        }
        authorization.targetPath = absoluteTarget.wstring();

        const DWORD attributes = GetFileAttributesW(authorization.targetPath.c_str());
        if (attributes != INVALID_FILE_ATTRIBUTES) {
            if ((attributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
                error = L"拼合导出目标不能是目录。";
                return false;
            }
            authorization.targetIdentity = fasticc::QueryFileIdentity(
                authorization.targetPath, fasticc::FileIdentityQuerySite::Ui, false);
            if (!authorization.targetIdentity.valid ||
                !authorization.targetIdentity.hasStableFileId) {
                error = L"无法确认拼合导出目标身份，未导出。";
                return false;
            }
            authorization.targetExists = true;
        } else {
            const DWORD attributesError = GetLastError();
            if (attributesError != ERROR_FILE_NOT_FOUND &&
                attributesError != ERROR_PATH_NOT_FOUND) {
                error = L"无法确认拼合导出目标状态，未导出。";
                return false;
            }
        }

        if (authorization.targetExists) {
            for (const auto& item : items) {
                if (item.isClipboard) {
                    if (!item.clipboardEncodedBytes || item.clipboardEncodedBytes->empty()) {
                        error = L"拼合图片中的剪贴板源数据不可用，未导出。";
                        return false;
                    }
                    continue;
                }
                if (item.path.empty()) {
                    error = L"拼合图片中的文件源路径为空，未导出。";
                    return false;
                }
                const fasticc::FileIdentityRecord sourceIdentity = fasticc::QueryFileIdentity(
                    item.path, fasticc::FileIdentityQuerySite::Ui, false);
                if (!sourceIdentity.valid || !sourceIdentity.hasStableFileId) {
                    error = L"无法确认拼合图片源身份，未导出：" + item.displayName;
                    return false;
                }
                if (fasticc::SameStableFileObject(sourceIdentity, authorization.targetIdentity)) {
                    error = L"不能将拼合图片导出到任一输入源文件或其物理别名：" + item.displayName;
                    return false;
                }
            }
        }
        return true;
    }

    void ConfirmCollageExport() {
        if (!IsCollageMode() || collageExporting_) return;
        const auto layout = collageSession_.CurrentLayout();
        if (!layout.Valid() || collageSession_.ItemCount() == 0u) {
            ShowToast(L"请先添加图片后再导出");
            return;
        }
        const auto style = collageSession_.Style();
        const bool preferPng = style.backgroundKind == fasticc::CollageBackgroundKind::Transparent;

        SYSTEMTIME st{};
        GetLocalTime(&st);
        wchar_t nameBuf[128]{};
        swprintf_s(nameBuf, L"Collage_%04u%02u%02u_%02u%02u%02u.%s",
            st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond,
            preferPng ? L"png" : L"jpg");

        std::wstring initialDir;
        for (const auto& item : collageSession_.Items()) {
            if (!item.path.empty()) {
                try { initialDir = std::filesystem::path(item.path).parent_path().wstring(); } catch (...) {}
                if (!initialDir.empty()) break;
            }
        }

        wchar_t fileBuffer[32768]{};
        wcsncpy_s(fileBuffer, std::size(fileBuffer), nameBuf, _TRUNCATE);
        OPENFILENAMEW ofn{};
        ofn.lStructSize = sizeof(ofn);
        ofn.hwndOwner = hwnd_;
        ofn.lpstrTitle = L"导出拼合图片";
        ofn.lpstrFile = fileBuffer;
        ofn.nMaxFile = static_cast<DWORD>(std::size(fileBuffer));
        ofn.lpstrInitialDir = initialDir.empty() ? nullptr : initialDir.c_str();
        ofn.lpstrFilter = preferPng
            ? L"PNG 图片 (*.png)\0*.png\0JPEG 图片 (*.jpg)\0*.jpg;*.jpeg\0BMP 图片 (*.bmp)\0*.bmp\0\0"
            : L"JPEG 图片 (*.jpg)\0*.jpg;*.jpeg\0PNG 图片 (*.png)\0*.png\0BMP 图片 (*.bmp)\0*.bmp\0\0";
        ofn.nFilterIndex = 1;
        ofn.lpstrDefExt = preferPng ? L"png" : L"jpg";
        ofn.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetSaveFileNameW(&ofn)) return;

        const std::wstring selectedOutputPath = fileBuffer;
        if (selectedOutputPath.empty() || !IsCollageMode() || shuttingDown_.load()) return;
        const auto itemsSnapshot = collageSession_.Items();
        CollageExportAuthorization authorization;
        std::wstring authorizationError;
        if (!CaptureCollageExportAuthorization(
                selectedOutputPath, itemsSnapshot, authorization, authorizationError)) {
            ShowToast(authorizationError.empty() ? L"拼合导出授权失败，未导出。" : authorizationError,
                fasticc::UiToastKind::WarningOrError);
            return;
        }
        const std::wstring outputPath = authorization.targetPath;
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动拼合导出任务：界面结果通道不可用。", fasticc::UiToastKind::WarningOrError);
            return;
        }

        std::wstring ext;
        try { ext = std::filesystem::path(outputPath).extension().wstring(); } catch (...) {}
        std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t ch) { return static_cast<wchar_t>(towlower(ch)); });
        GUID container = GUID_ContainerFormatJpeg;
        if (ext == L".png") container = GUID_ContainerFormatPng;
        else if (ext == L".bmp") container = GUID_ContainerFormatBmp;
        else if (ext == L".tif" || ext == L".tiff") container = GUID_ContainerFormatTiff;

        const std::wstring profile = monitorProfilePath_;
        const std::uint64_t generation = ++collageGeneration_;
        collageExporting_ = true;
        BeginOverlayLease(fasticc::OverlayLeaseKind::CollageExport, generation, L"正在生成拼合图片…");
        UpdateToolbarState();
        InvalidateImageViewport();
        ReapAuxiliaryThreads();

        try {
            auto pending = std::make_unique<CollageExportAsyncResult>();
            pending->generation = generation;
            pending->outputPath = outputPath;
            auxiliaryThreads_.emplace_back([this, generation, layout, style, itemsSnapshot,
                    outputPath, authorization = std::move(authorization), container, profile,
                    result = std::move(pending)]() mutable {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                const auto cancelled = [this, generation]() {
                    return shuttingDown_.load(std::memory_order_acquire) ||
                        generation != collageGeneration_.load(std::memory_order_acquire);
                };
                const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                IWICImagingFactory* factory = nullptr;
                try {
                    result->hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
                    if (SUCCEEDED(result->hr) && factory && !cancelled()) {
                        auto canvas = std::make_shared<DecodedImage>();
                        canvas->width = static_cast<UINT>(layout.canvasWidth);
                        canvas->height = static_cast<UINT>(layout.canvasHeight);
                        canvas->sourceWidth = canvas->width;
                        canvas->sourceHeight = canvas->height;
                        const std::uint64_t bytes = static_cast<std::uint64_t>(canvas->width) * canvas->height * 4ull;
                        canvas->srgbPixels.resize(static_cast<std::size_t>(bytes));

                        const auto bg = fasticc::ResolveCollageBackgroundColor(style);
                        const BYTE bgA = bg.a;
                        const BYTE bgB = static_cast<BYTE>((static_cast<unsigned>(bg.b) * bgA + 127u) / 255u);
                        const BYTE bgG = static_cast<BYTE>((static_cast<unsigned>(bg.g) * bgA + 127u) / 255u);
                        const BYTE bgR = static_cast<BYTE>((static_cast<unsigned>(bg.r) * bgA + 127u) / 255u);
                        for (std::size_t off = 0u; off < canvas->srgbPixels.size(); off += 4u) {
                            canvas->srgbPixels[off + 0u] = bgB;
                            canvas->srgbPixels[off + 1u] = bgG;
                            canvas->srgbPixels[off + 2u] = bgR;
                            canvas->srgbPixels[off + 3u] = bgA;
                        }

                        std::vector<bool> renderedItems(itemsSnapshot.size(), false);
                        bool renderFailed = false;
                        for (const auto& cell : layout.cells) {
                            if (cancelled()) break;
                            if (cell.itemIndex < 0) continue;
                            if (static_cast<std::size_t>(cell.itemIndex) >= itemsSnapshot.size()) {
                                result->hr = E_INVALIDARG;
                                result->error = L"拼合布局引用了无效图片，未导出。";
                                renderFailed = true;
                                break;
                            }
                            const std::size_t itemIndex = static_cast<std::size_t>(cell.itemIndex);
                            if (renderedItems[itemIndex]) {
                                result->hr = E_INVALIDARG;
                                result->error = L"拼合布局重复引用图片，未导出。";
                                renderFailed = true;
                                break;
                            }
                            const int dstW = cell.destRect.Width();
                            const int dstH = cell.destRect.Height();
                            if (dstW <= 0 || dstH <= 0 || cell.destRect.left < 0 ||
                                cell.destRect.top < 0 || cell.destRect.right > layout.canvasWidth ||
                                cell.destRect.bottom > layout.canvasHeight) {
                                result->hr = E_INVALIDARG;
                                result->error = L"拼合布局包含无效或越界图片区域，未导出。";
                                renderFailed = true;
                                break;
                            }
                            const auto& crop = cell.srcCropNorm;
                            if (!std::isfinite(crop.left) || !std::isfinite(crop.top) ||
                                !std::isfinite(crop.right) || !std::isfinite(crop.bottom) ||
                                crop.left < 0.0f || crop.top < 0.0f ||
                                crop.right > 1.0f || crop.bottom > 1.0f ||
                                crop.right <= crop.left || crop.bottom <= crop.top) {
                                result->hr = E_INVALIDARG;
                                result->error = L"拼合布局包含无效图片裁剪区域，未导出。";
                                renderFailed = true;
                                break;
                            }

                            const auto& item = itemsSnapshot[itemIndex];
                            std::shared_ptr<DecodedImage> fullImg;
                            HRESULT decHr = E_FAIL;
                            if (item.isClipboard && item.clipboardEncodedBytes && !item.clipboardEncodedBytes->empty()) {
                                decHr = DecodeWithWicMemory(factory, *item.clipboardEncodedBytes, profile, false, fullImg, 0u, false, cancelled);
                            } else if (!item.path.empty()) {
                                decHr = DecodeImageFile(factory, item.path, profile, fullImg, 0u, false, false, cancelled);
                            }
                            if (FAILED(decHr) || !fullImg || !CollageHasFullResolutionSrgbPixels(*fullImg)) {
                                result->hr = FAILED(decHr) ? decHr : E_FAIL;
                                result->error = L"拼合图片源无法完整解码，未导出：" + item.displayName;
                                renderFailed = true;
                                break;
                            }
                            if (fullImg->width > static_cast<UINT>(std::numeric_limits<int>::max()) ||
                                fullImg->height > static_cast<UINT>(std::numeric_limits<int>::max())) {
                                result->hr = E_INVALIDARG;
                                result->error = L"拼合图片源尺寸无效，未导出：" + item.displayName;
                                renderFailed = true;
                                break;
                            }
                            const auto& srcPixels = fullImg->srgbPixels;

                            const int sx0 = std::clamp(static_cast<int>(std::floor(crop.left * static_cast<float>(fullImg->width))), 0, static_cast<int>(fullImg->width) - 1);
                            const int sy0 = std::clamp(static_cast<int>(std::floor(crop.top * static_cast<float>(fullImg->height))), 0, static_cast<int>(fullImg->height) - 1);
                            const int sx1 = std::clamp(static_cast<int>(std::ceil(crop.right * static_cast<float>(fullImg->width))), sx0 + 1, static_cast<int>(fullImg->width));
                            const int sy1 = std::clamp(static_cast<int>(std::ceil(crop.bottom * static_cast<float>(fullImg->height))), sy0 + 1, static_cast<int>(fullImg->height));
                            const UINT cropW = static_cast<UINT>(sx1 - sx0);
                            const UINT cropH = static_cast<UINT>(sy1 - sy0);

                            DecodedImage cropped;
                            cropped.width = cropW;
                            cropped.height = cropH;
                            cropped.sourceWidth = cropW;
                            cropped.sourceHeight = cropH;
                            cropped.srgbPixels.resize(static_cast<std::size_t>(cropW) * cropH * 4u);
                            for (UINT r = 0u; r < cropH; ++r) {
                                const BYTE* sRow = srcPixels.data() +
                                    (static_cast<std::size_t>(sy0 + static_cast<int>(r)) * fullImg->width + static_cast<std::size_t>(sx0)) * 4u;
                                BYTE* dRow = cropped.srgbPixels.data() + static_cast<std::size_t>(r) * cropW * 4u;
                                std::memcpy(dRow, sRow, static_cast<std::size_t>(cropW) * 4u);
                            }

                            fasticc::ImageScaleOptions scaleOpts{};
                            scaleOpts.produceDisplayPixels = false;
                            scaleOpts.sharpenAmount = 0.0f;
                            std::shared_ptr<DecodedImage> resized;
                            if (cropW == static_cast<UINT>(dstW) && cropH == static_cast<UINT>(dstH)) {
                                resized = std::make_shared<DecodedImage>(std::move(cropped));
                            } else {
                                resized = fasticc::ScaleImageToDimensions(
                                    cropped, static_cast<unsigned int>(dstW), static_cast<unsigned int>(dstH),
                                    scaleOpts, nullptr, cancelled);
                            }
                            if (!resized || resized->width != static_cast<UINT>(dstW) || resized->height != static_cast<UINT>(dstH)) {
                                result->hr = E_FAIL;
                                result->error = L"拼合图片缩放失败，未导出：" + item.displayName;
                                renderFailed = true;
                                break;
                            }
                            const std::uint64_t resizedPixelCount =
                                static_cast<std::uint64_t>(dstW) * static_cast<std::uint64_t>(dstH);
                            if (resizedPixelCount > static_cast<std::uint64_t>(
                                    std::numeric_limits<std::size_t>::max() / 4u) ||
                                resized->srgbPixels.size() < static_cast<std::size_t>(resizedPixelCount * 4u)) {
                                result->hr = E_FAIL;
                                result->error = L"拼合图片缩放结果缺少完整的 sRGB 像素，未导出：" + item.displayName;
                                renderFailed = true;
                                break;
                            }
                            const int dx0 = std::clamp(cell.destRect.left, 0, layout.canvasWidth);
                            const int dy0 = std::clamp(cell.destRect.top, 0, layout.canvasHeight);
                            const int copyW = std::min(dstW, layout.canvasWidth - dx0);
                            const int copyH = std::min(dstH, layout.canvasHeight - dy0);
                            for (int r = 0; r < copyH; ++r) {
                                const BYTE* sRow = resized->srgbPixels.data() + static_cast<std::size_t>(r) * static_cast<std::size_t>(dstW) * 4u;
                                BYTE* dRow = canvas->srgbPixels.data() +
                                    (static_cast<std::size_t>(dy0 + r) * static_cast<std::size_t>(layout.canvasWidth) + static_cast<std::size_t>(dx0)) * 4u;
                                for (int c = 0; c < copyW; ++c) {
                                    const BYTE* s = sRow + static_cast<std::size_t>(c) * 4u;
                                    BYTE* d = dRow + static_cast<std::size_t>(c) * 4u;
                                    const unsigned sA = s[3];
                                    if (sA == 255u) {
                                        d[0] = s[0]; d[1] = s[1]; d[2] = s[2]; d[3] = 255u;
                                    } else if (sA > 0u) {
                                        const unsigned invA = 255u - sA;
                                        for (int ch = 0; ch < 4; ++ch) {
                                            const unsigned v = static_cast<unsigned>(s[ch]) +
                                                (static_cast<unsigned>(d[ch]) * invA + 127u) / 255u;
                                            d[ch] = static_cast<BYTE>(std::min(255u, v));
                                        }
                                    }
                                }
                            }
                            renderedItems[itemIndex] = true;
                        }

                        if (cancelled()) {
                            result->hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        } else if (!renderFailed) {
                            if (std::find(renderedItems.begin(), renderedItems.end(), false) != renderedItems.end()) {
                                result->hr = E_FAIL;
                                result->error = L"拼合布局未能完整呈现全部图片，未导出。";
                                renderFailed = true;
                            }
                        }

                        if (!cancelled() && !renderFailed) {
                            std::wstring saveErr;
                            FileIdentityRecord publishedId{};
                            const bool saved = SaveImageToChosenPath(
                                *canvas, outputPath, container, {}, &saveErr, factory,
                                nullptr, cancelled,
                                authorization.targetExists ? &authorization.targetIdentity : nullptr,
                                95, false, 0u, {}, &publishedId);
                            if (saved) {
                                result->hr = S_OK;
                                result->publishedIdentity = publishedId;
                            } else {
                                result->hr = E_FAIL;
                                result->error = saveErr.empty() ? L"保存拼合图片失败。" : saveErr;
                            }
                        } else if (cancelled()) {
                            result->hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        }
                    } else if (cancelled()) {
                        result->hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                    } else if (SUCCEEDED(result->hr)) {
                        result->hr = E_FAIL;
                        result->error = L"无法启动拼合图片解码，未导出。";
                    }
                } catch (...) {
                    result->hr = E_FAIL;
                    result->error = L"生成拼合图片时发生内部错误。";
                }
                ClearWorkerColorContextCache();
                SafeRelease(factory);
                if (SUCCEEDED(com)) CoUninitialize();
                collageExportMailbox_.PublishRetained(std::move(result), [this](std::uintptr_t id) {
                    return hwnd_ && IsWindow(hwnd_) &&
                        PostMessageW(hwnd_, kMessageCollageExportReady, 0, static_cast<LPARAM>(id));
                });
            });
        } catch (...) {
            collageExporting_ = false;
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::CollageExport);
            UpdateToolbarState();
            ShowToast(L"无法启动拼合导出任务", fasticc::UiToastKind::WarningOrError);
        }
    }

    void HandleCollageExportReady(CollageExportAsyncResult* rawResult) {
        std::unique_ptr<CollageExportAsyncResult> result(rawResult);
        if (!result || result->generation != collageGeneration_.load(std::memory_order_acquire)) return;
        collageExporting_ = false;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::CollageExport);
        if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();

        if (FAILED(result->hr)) {
            UpdateToolbarState();
            InvalidateImageViewport();
            if (result->hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                ShowToast(result->error.empty() ? L"拼合图片导出失败" : result->error, fasticc::UiToastKind::WarningOrError);
            }
            return;
        }

        const std::wstring outputPath = result->outputPath;
        ClearCollageSessionResources();
        SetWorkspaceMode(WorkspaceMode::Normal);
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();

        ShowToast(L"拼合图片已保存：" + std::filesystem::path(outputPath).filename().wstring(),
            fasticc::UiToastKind::ActionSuccess);
        OpenPath(outputPath);
    }
