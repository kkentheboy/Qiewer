// PR01 ViewerApp physical split: private implementation fragment.
// Included inside class ViewerApp; this file is not an independent translation unit.

// PR01_MOVED: ContextPopupItemRect
    RECT ContextPopupItemRect(int wantedIndex) const {
        RECT empty{};
        if (!contextPopupWindow_ || wantedIndex < 0 ||
            static_cast<std::size_t>(wantedIndex) >= contextPopupItems_.size()) return empty;
        RECT client{};
        GetClientRect(contextPopupWindow_, &client);
        const UINT dpi = std::max<UINT>(96u, GetDpiForWindow(contextPopupWindow_));
        std::vector<bool> separators;
        separators.reserve(contextPopupItems_.size());
        for (const auto& item : contextPopupItems_) separators.push_back(item.separator);
        const auto layout = fasticc::BuildContextPopupLayout(
            client.right - client.left, dpi, contextPopupSpacious_, separators);
        const auto& rect = layout.itemRects[static_cast<std::size_t>(wantedIndex)];
        return RECT{rect.left, rect.top - contextPopupScroll_, rect.right, rect.bottom - contextPopupScroll_};
    }

// PR01_MOVED: ContextPopupContentHeight
    int ContextPopupContentHeight(UINT dpi) const {
        std::vector<bool> separators;
        separators.reserve(contextPopupItems_.size());
        for (const auto& item : contextPopupItems_) separators.push_back(item.separator);
        return fasticc::BuildContextPopupLayout(
            1, dpi, contextPopupSpacious_, separators).contentHeight;
    }

// PR01_MOVED: CloseContextPopup
    void CloseContextPopup(
        bool preserveGestureSelection = false,
        bool preservePendingContextExport = false,
        bool preservePendingCompareContext = false) {
        if (!preservePendingContextExport) {
            pendingContextExport_ = {};
        }
        if (!preservePendingCompareContext) {
            pendingCompareContextTarget_ = {};
            compareContextPane_ = -1;
            contextMenuTargetRole_.reset();
        }
        HWND popup = contextPopupWindow_;
        const bool wasGestureLoopPopup = contextPopupGestureLoopMode_;
        if (contextPopupOperationMode_) {
            HideOperationReasonTooltip();
            if (tooltipWindow_ && operationReasonToolAdded_ && operationReasonToolControl_) {
                TOOLINFOW tool{};
                tool.cbSize = sizeof(tool);
                tool.uFlags = TTF_SUBCLASS;
                tool.hwnd = operationReasonToolControl_;
                tool.uId = 1u;
                GetClientRect(operationReasonToolControl_, &tool.rect);
                SendMessageW(tooltipWindow_, TTM_DELTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
                operationReasonToolAdded_ = false;
                operationReasonToolControl_ = nullptr;
            }
        }
        HWND previousOwner = contextPopupOwnerButton_;
        contextPopupWindow_ = nullptr;
        contextPopupOwnerButton_ = nullptr;
        if (previousOwner && previousOwner == previewMaterialButton_ && IsWindow(previousOwner)) {
            InvalidateRect(previousOwner, nullptr, FALSE);
        }
        if (popup && GetCapture() == popup) {
            ReleaseCapture();
        }
        if (popup && IsWindow(popup)) {
            DestroyWindow(popup);
        }
        contextPopupHover_ = -1;
        contextPopupScroll_ = 0;
        contextPopupOperationMode_ = false;
        contextPopupSpacious_ = false;
        contextPopupGestureLoopMode_ = false;
        if (wasGestureLoopPopup) {
            if (!preserveGestureSelection) pendingRightLoopPoints_.clear();
            FadeOutRightLoopSelectionVeil();
        }
    }

// PR01_MOVED: RecreateTimelineTextFormat
    void RecreateTimelineTextFormat() {
        if (!dwriteFactory_) {
            return;
        }
        ReleaseToastTextLayoutCache();
        ReleaseModeGuidanceLayoutCache();
        SafeRelease(imageInfoEllipsisSign_);
        SafeRelease(imageInfoTextFormat_);
        SafeRelease(timelineEllipsisSign_);
        SafeRelease(timelineTextFormat_);
        SafeRelease(editorInspectorTitleFormat_);
        SafeRelease(editorInspectorHintFormat_);
        const FLOAT dpiScale = static_cast<FLOAT>(currentDpi_ == 0 ? 96u : currentDpi_) / 96.0f;
        const FLOAT size = fasticc::UiToastStyle::fontSize * dpiScale;
        if (SUCCEEDED(dwriteFactory_->CreateTextFormat(
                fasticc::UiToastStyle::fontFamily,
                nullptr,
                DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,
                size,
                L"zh-CN",
                &timelineTextFormat_)) && timelineTextFormat_) {
            timelineTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            timelineTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            timelineTextFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            dwriteFactory_->CreateEllipsisTrimmingSign(timelineTextFormat_, &timelineEllipsisSign_);
        }
        if (SUCCEEDED(dwriteFactory_->CreateTextFormat(
                fasticc::UiTypography::family,
                nullptr,
                DWRITE_FONT_WEIGHT_NORMAL,
                DWRITE_FONT_STYLE_NORMAL,
                DWRITE_FONT_STRETCH_NORMAL,
                fasticc::UiTypography::auxiliary * dpiScale,
                L"zh-CN",
                &imageInfoTextFormat_)) && imageInfoTextFormat_) {
            imageInfoTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_TRAILING);
            imageInfoTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
            imageInfoTextFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            dwriteFactory_->CreateEllipsisTrimmingSign(imageInfoTextFormat_, &imageInfoEllipsisSign_);
        }
        const auto createInspectorFormat = [&](FLOAT sizeDip, IDWriteTextFormat** format) {
            if (SUCCEEDED(dwriteFactory_->CreateTextFormat(
                    fasticc::UiToastStyle::fontFamily, nullptr, DWRITE_FONT_WEIGHT_NORMAL,
                    DWRITE_FONT_STYLE_NORMAL, DWRITE_FONT_STRETCH_NORMAL, sizeDip * dpiScale, L"zh-CN", format)) &&
                *format) {
                (*format)->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
                (*format)->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                (*format)->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                IDWriteInlineObject* ellipsis = nullptr;
                if (SUCCEEDED(dwriteFactory_->CreateEllipsisTrimmingSign(*format, &ellipsis)) && ellipsis) {
                    const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u};
                    (*format)->SetTrimming(&trimming, ellipsis);
                    SafeRelease(ellipsis);
                }
            }
        };
        createInspectorFormat(fasticc::UiTypography::section, &editorInspectorTitleFormat_);
        createInspectorFormat(fasticc::UiTypography::auxiliary, &editorInspectorHintFormat_);
    }

// PR01_MOVED: UpdateTooltipText
    void UpdateTooltipText(HWND control, std::wstring& storage, const std::wstring& text) {
        if (storage == text) return;
        storage = text;
        if (!tooltipWindow_ || !control) return;
        TOOLINFOW tool{};
        tool.cbSize = sizeof(tool);
        tool.uFlags = TTF_IDISHWND | TTF_SUBCLASS;
        tool.hwnd = GetParent(control);
        tool.uId = reinterpret_cast<UINT_PTR>(control);
        tool.lpszText = const_cast<LPWSTR>(storage.c_str());
        SendMessageW(tooltipWindow_, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
    }

// PR01_MOVED: ToolbarAutoHideEasedProgress
    float ToolbarAutoHideEasedProgress() const noexcept {
        return std::clamp(toolbarAutoHideProgress_, 0.0f, 1.0f);
    }

// PR01_MOVED: ToolbarVisuallyRevealed
    bool ToolbarVisuallyRevealed() const noexcept {
        return ToolbarAutoHideEasedProgress() < 0.95f;
    }

// PR01_MOVED: ToolbarPanelRect
    D2D1_RECT_F ToolbarPanelRect() const {
        D2D1_RECT_F panel = ToolbarPanelBaseRect();
        const float distance = (panel.bottom - panel.top) + UiF(static_cast<float>(kToolbarPanelMargin)) + UiF(6.0f);
        const float offset = distance * ToolbarAutoHideEasedProgress();
        panel.top += offset;
        panel.bottom += offset;
        return panel;
    }

// PR01_MOVED: ToolbarAutoHideEligible
    bool ToolbarAutoHideEligible() const noexcept {
        return startupControlsVisible_ && (currentImage_ || IsCompareVisualMode() ||
            pdfRuntime_.DocumentActive() ||
            advancedPreviewHost_.Browse2DActive() ||
            advancedPreviewHost_.AdvancedActive() || advancedPreviewActivationPending_ ||
            modelStaticPreviewActive_ || modelRealtimeActivationPending_ ||
            CurrentBrowseContentIsModel() || startupDirectModelEntryPending_ ||
            (startupToolbarPreferencePending_ && startupHasInitialPath_));
    }

    ULONGLONG resourceBudgetLastRefreshAt_ = 0u;
    // Controlled GUI validation may provide a synthetic available-memory
    // snapshot so quota propagation can be exercised without changing the
    // host machine's memory pressure.  Ordinary runs never set these values.
    std::uint64_t controlledTotalPhysBytes_ = 0u;
    std::uint64_t controlledAvailablePhysBytes_ = 0u;
    bool controlledCacheClearBranchEntered_ = false;

    void ObserveResourceBudgetsIfDue(ULONGLONG now) {
        if (now - resourceBudgetLastRefreshAt_ < 2000u) return;
        resourceBudgetLastRefreshAt_ = now;
        UpdateResourceBudgetQuotas();
        const auto snapshots = resourceBudgetCoordinator_.RefreshUsage();
        bool pressure = false;
        for (const auto& snapshot : snapshots) {
            if (snapshot.OverSoftQuota()) { pressure = true; break; }
        }
        const std::size_t reclaimedOwners = pressure ? resourceBudgetCoordinator_.RequestSoftReclaim() : 0u;
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(L"RESOURCE_BUDGET",
                L"owners=" + std::to_wstring(snapshots.size()) +
                L" pressure=" + std::to_wstring(pressure ? 1 : 0) +
                L" reclaimCallbacks=" + std::to_wstring(reclaimedOwners));
        }
    }

    void ServiceResourceBudgetObservation(ULONGLONG now) {
        ObserveResourceBudgetsIfDue(now);
    }
