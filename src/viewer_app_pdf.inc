// PR01 ViewerApp physical split: private implementation fragment.
// Included inside class ViewerApp; this file is not an independent translation unit.

// PR01_MOVED: CommitPdfPageEdit
    void CommitPdfPageEdit() {
        if (pdfPageEditReverting_) return;
        if (!pdfPageEdit_ || !pdfRuntime_.DocumentActive() || pdfRuntime_.Document().PageCount() == 0u) return;
        wchar_t buffer[32]{};
        GetWindowTextW(pdfPageEdit_, buffer, static_cast<int>(std::size(buffer)));
        wchar_t* end = nullptr;
        const unsigned long long parsed = wcstoull(buffer, &end, 10);
        if (end != buffer && parsed > 0) {
            const std::uint32_t targetPage = static_cast<std::uint32_t>(
                std::clamp<unsigned long long>(parsed, 1ull, static_cast<unsigned long long>(pdfRuntime_.Document().PageCount()))) - 1u;
            if (targetPage != pdfRuntime_.PageIndex()) {
                RequestPdfPage(targetPage);
            }
        }
        SetControlTextIfChanged(pdfPageEdit_, std::to_wstring(pdfRuntime_.PageIndex() + 1u));
        if (GetFocus() == pdfPageEdit_) {
            SetFocus(hwnd_);
        }
    }

// PR01_MOVED: RevertPdfPageEdit
    void RevertPdfPageEdit() {
        if (pdfPageEdit_ && pdfRuntime_.DocumentActive()) {
            pdfPageEditReverting_ = true;
            SetControlTextIfChanged(pdfPageEdit_, std::to_wstring(pdfRuntime_.PageIndex() + 1u));
            if (GetFocus() == pdfPageEdit_) {
                SetFocus(hwnd_);
            }
            pdfPageEditReverting_ = false;
        }
    }

// PR01_MOVED: EnsurePdfControls
    void EnsurePdfControls() {
        if (pdfPreviousButton_) return;
        pdfPreviousButton_ = CreateOwnerButton(L"上一页", kPdfPreviousPage);
        pdfPageEdit_ = CreateWindowExW(
            0, L"EDIT", L"1",
            WS_CHILD | WS_TABSTOP | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
            0, 0, Ui(36), Ui(qiewer::editorshell::kInputHeight), hwnd_,
            reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kPdfEditPage)), instance_, nullptr);
        if (pdfPageEdit_) {
            SetPropW(pdfPageEdit_, L"QiewerOwner", reinterpret_cast<HANDLE>(this));
            SendMessageW(pdfPageEdit_, EM_SETLIMITTEXT, 6, 0);
            oldPdfPageEditWndProc_ = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(pdfPageEdit_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(PdfPageEditSubclassProc)));
            fasticc::MakeEditControlVerticallyCentered(pdfPageEdit_);
            fasticc::EnableCenteredEditRoundedBorder(pdfPageEdit_, qiewer::editorshell::kPanelColor);
            fasticc::numeric_scrub::NumericScrubCallbacks cb;
            cb.unfocusTarget = hwnd_;
            cb.forwardWheelToParent = false;
            cb.canInteract = [this] {
                return pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive() &&
                    pdfRuntime_.Document().PageCount() > 0u && IsWindowEnabled(pdfPageEdit_) != FALSE;
            };
            cb.getSpec = [this] {
                fasticc::numeric_scrub::NumericScrubStepSpec spec{};
                spec.minValue = 1.0;
                spec.maxValue = static_cast<double>(std::max<std::uint32_t>(1u, pdfRuntime_.Document().PageCount()));
                spec.defaultValue = 1.0;
                spec.normalStep = 1.0;
                spec.normalPixelsPerStepDip = 6.0;
                spec.shiftStep = 10.0;
                spec.shiftPixelsPerStepDip = 14.0;
                spec.ctrlStep = 1.0;
                spec.ctrlPixelsPerStepDip = 16.0;
                return spec;
            };
            cb.getValue = [this] {
                return static_cast<double>(pdfRuntime_.PageIndex() + 1u);
            };
            cb.onScrubValue = [this](double val, fasticc::numeric_scrub::ScrubModifier) {
                const std::uint32_t pageCount = std::max<std::uint32_t>(1u, pdfRuntime_.Document().PageCount());
                const std::uint32_t target = static_cast<std::uint32_t>(
                    std::clamp<long long>(std::llround(val), 1ll, static_cast<long long>(pageCount)));
                SetControlTextIfChanged(pdfPageEdit_, std::to_wstring(target));
                RedrawWindow(pdfPageEdit_, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
            };
            cb.onEndScrub = [this](bool commit, bool changed, double) {
                if (!pdfRuntime_.DocumentActive() || pdfRuntime_.Document().PageCount() == 0u) return;
                if (!commit && changed) {
                    SetControlTextIfChanged(pdfPageEdit_, std::to_wstring(pdfRuntime_.PageIndex() + 1u));
                    return;
                }
                if (commit && changed) {
                    CommitPdfPageEdit();
                }
            };
            cb.onReset = [this] {
                if (!pdfRuntime_.DocumentActive() || pdfRuntime_.Document().PageCount() == 0u) return;
                if (pdfRuntime_.PageIndex() != 0u) RequestPdfPage(0u);
                SetControlTextIfChanged(pdfPageEdit_, L"1");
            };
            fasticc::numeric_scrub::AttachNumericScrubEdit(pdfPageEdit_, std::move(cb));
        }
        pdfPageTotalLabel_ = CreateWindowExW(
            0, L"STATIC", L"/ 1",
            WS_CHILD | SS_LEFT | SS_CENTERIMAGE,
            0, 0, Ui(34), Ui(24), hwnd_, nullptr, instance_, nullptr);
        pdfNextButton_ = CreateOwnerButton(L"下一页", kPdfNextPage);
        pdfSpreadButton_ = CreateOwnerButton(L"双页浏览", kPdfSpread);
        pdfZoomRatioButton_ = CreateOwnerButton(L"100%", kPdfZoomRatio, kPdfZoomControlWidth);
        pdfSearchButton_ = CreateOwnerButton(L"文本处理", kPdfSearch);
        pdfOcrButton_ = CreateOwnerButton(L"内容识别", kPdfOcr);
        pdfExportButton_ = CreateOwnerButton(L"导出", kPdfExport);
        pdfSendPhotoshopButton_ = CreateOwnerButton(L"全部发送到 Photoshop", kPdfSendPhotoshop);
        pdfSelectAllButton_ = CreateOwnerButton(L"全选", kPdfSelectAll);
        pdfSelectNoneButton_ = CreateOwnerButton(L"全不选", kPdfSelectNone);
        pdfSelectInvertButton_ = CreateOwnerButton(L"反选", kPdfSelectInvert);
        pdfSelectionStatusButton_ = CreateOwnerButton(L"已选 1 / 1", kPdfSelectionStatus, 90);
        pdfSelectionCancelButton_ = CreateOwnerButton(L"退出页面导出", kPdfSelectionCancel);
        pdfSelectionExportAllButton_ = CreateOwnerButton(L"导出全部页面", kPdfExportAll);
        pdfSelectionExportSelectedButton_ = CreateOwnerButton(L"导出选中页面", kPdfExportCustom);
        pdfSelectionSendButton_ = CreateOwnerButton(L"发送选中页面到 Photoshop", kPdfSelectionSend);
        pdfSearchEdit_ = CreateWindowExW(
            0, L"EDIT", L"", WS_CHILD | WS_TABSTOP | ES_AUTOHSCROLL,
            0, 0, Ui(240), Ui(28), hwnd_,
            reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kPdfSearchEdit)), instance_, nullptr);
        if (pdfSearchEdit_) {
            SetPropW(pdfSearchEdit_, L"QiewerOwner", reinterpret_cast<HANDLE>(this));
            SendMessageW(pdfSearchEdit_, EM_SETLIMITTEXT, 160, 0);
            SendMessageW(pdfSearchEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"搜索 PDF 文字"));
            oldPdfSearchEditWndProc_ = reinterpret_cast<WNDPROC>(
                SetWindowLongPtrW(pdfSearchEdit_, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(PdfSearchEditSubclassProc)));
            fasticc::EnableCenteredEditRoundedBorder(pdfSearchEdit_, qiewer::editorshell::kPanelColor);
        }
        pdfSearchGoButton_ = CreateOwnerButton(L"查找", kPdfSearchGo);
        pdfSearchCloseButton_ = CreateOwnerButton(L"关闭搜索", kPdfSearchClose);
        ApplyToolbarFonts();
        if (tooltipWindow_) AddPdfToolbarTooltips();
    }

    void AddPdfToolbarTooltips() {
        AddToolbarTooltip(pdfPreviousButton_, L"上一页");
        AddToolbarTooltip(pdfNextButton_, L"下一页");
        AddToolbarTooltip(pdfSpreadButton_, L"切换单页 / 双页浏览");
        AddToolbarTooltip(pdfZoomRatioButton_, L"缩放比例：左右拖动可平滑缩放，双击适应窗口");
        const auto& searchTooltip = pdfRuntime_.TextTooltipText();
        AddToolbarTooltip(pdfSearchButton_,
            searchTooltip.empty() ? L"正在检查文档文字内容…" : searchTooltip.c_str());
        AddToolbarTooltip(pdfOcrButton_, L"内容识别：可选择整个文档识别、单页内容识别或框选范围识别");
        AddToolbarTooltip(pdfExportButton_, L"进入 PDF 缩略图导出视图，可导出或发送全部/当前选中页面");
        AddToolbarTooltip(pdfSelectAllButton_, L"选择全部页面");
        AddToolbarTooltip(pdfSelectNoneButton_, L"清除页面选择");
        AddToolbarTooltip(pdfSelectInvertButton_, L"反选页面");
        AddToolbarTooltip(pdfSelectionCancelButton_, L"退出页面导出，返回 PDF 阅读");
        AddToolbarTooltip(pdfSelectionExportAllButton_, L"高质量导出 PDF 全部页面为图片");
        AddToolbarTooltip(pdfSelectionExportSelectedButton_, L"只导出当前勾选的 PDF 页面");
        AddToolbarTooltip(pdfSendPhotoshopButton_, L"高质量渲染全部 PDF 页面并发送到 Photoshop");
        AddToolbarTooltip(pdfSelectionSendButton_, L"高质量渲染当前勾选的 PDF 页面并发送到 Photoshop");
        AddToolbarTooltip(pdfSearchGoButton_, L"查找 PDF 文字");
        AddToolbarTooltip(pdfSearchCloseButton_, L"关闭搜索");
    }

// PR01_MOVED: PdfSelectionOptionPanelRect
    D2D1_RECT_F PdfSelectionOptionPanelRect() const {
        RECT client{}; GetClientRect(hwnd_, &client);
        const float clientWidth = static_cast<float>(std::max<LONG>(1, client.right-client.left));
        const float available = std::max(1.0f, clientWidth-UiF(16.0f));
        const float width = std::min(UiF(310.0f), available);
        const float left = std::max(0.0f,(clientWidth-width)*0.5f);
        const float topOffset = static_cast<float>(std::min<LONG>(client.bottom, CustomTitleBarHeightPx()));
        return D2D1::RectF(left,topOffset+UiF(14.0f),left+width,topOffset+UiF(58.0f));
    }

// PR01_MOVED: PdfSearchPanelRect
    D2D1_RECT_F PdfSearchPanelRect() const {
        RECT client{}; GetClientRect(hwnd_, &client);
        const float clientWidth=static_cast<float>(std::max<LONG>(1,client.right-client.left));
        const float available=std::max(1.0f,clientWidth-UiF(16.0f));
        const float width=std::min(UiF(430.0f),available);
        const float left=std::max(0.0f,(clientWidth-width)*0.5f);
        const float topOffset = static_cast<float>(std::min<LONG>(client.bottom, CustomTitleBarHeightPx()));
        return D2D1::RectF(left,topOffset+UiF(14.0f),left+width,topOffset+UiF(58.0f));
    }

// PR01_MOVED: DrawPdfWorkspaceChrome
    void DrawPdfWorkspaceChrome() {
        if (!renderTarget_ || !pdfRuntime_.DocumentActive() || (!pdfRuntime_.PageSelectionActive() && !pdfRuntime_.SearchPanelActive())) return;
        const auto panelRect = pdfRuntime_.PageSelectionActive() ? PdfSelectionOptionPanelRect() : PdfSearchPanelRect();
        DrawSharedPanelChrome(panelRect, fasticc::UiPanelChromeVariant::Workspace);
    }

    bool PdfContinuousView() const noexcept {
        return pdfRuntime_.DocumentActive() && !pdfRuntime_.Fit() &&
            !pdfRuntime_.PageSelectionActive() && !ocrOverlay_.UsesSplitWorkspace() &&
            !ocrBoxSelectionActive_;
    }

    bool PdfSpreadVisible() const noexcept {
        return pdfRuntime_.Spread() && pdfRuntime_.PageIndex() + 1u < pdfRuntime_.Document().PageCount() &&
            !ocrOverlay_.UsesSplitWorkspace() && !ocrBoxSelectionActive_;
    }

    void ClampPdfViewAfterResize() {
        if (pdfRuntime_.DocumentActive() && !pdfRuntime_.Fit() && currentImage_ && bitmap_ &&
            zoomTarget_ <= FitScale()) ResetPdfZoomToFit();
    }

    D2D1_SIZE_F PdfReadingPageSize(std::uint32_t page) {
        const auto& descriptor = pdfRuntime_.Document().pages[page];
        if (descriptor.Valid()) return D2D1::SizeF(descriptor.widthDip, descriptor.heightDip);
        const auto image = page == pdfRuntime_.PageIndex() ? currentImage_ : FindPdfPageCache(page);
        const auto& fallback = image ? image : currentImage_;
        return D2D1::SizeF(static_cast<float>(fallback->width), static_cast<float>(fallback->height));
    }

    std::array<D2D1_RECT_F, 2> PdfSpreadRects() {
        const auto page = pdfRuntime_.PageIndex();
        const auto left = PdfReadingPageSize(page);
        const auto right = PdfReadingPageSize(page + 1u);
        const RECT viewport = ImageFitViewportRect();
        const float gap = UiF(12.0f);
        // Each page keeps its aspect ratio and is aligned to the top of the spread.
        const float height = std::min(static_cast<float>(std::max(1L, viewport.bottom - viewport.top)),
            std::max(1.0f, viewport.right - viewport.left - gap) /
                (left.width / left.height + right.width / right.height));
        const float leftWidth = height * left.width / left.height;
        const float rightWidth = height * right.width / right.height;
        const float x = (viewport.left + viewport.right - leftWidth - gap - rightWidth) * 0.5f;
        const float y = (viewport.top + viewport.bottom - height) * 0.5f;
        return {D2D1::RectF(x, y, x + leftWidth, y + height),
            D2D1::RectF(x + leftWidth + gap, y, x + leftWidth + gap + rightWidth, y + height)};
    }

    D2D1_RECT_F PdfNeighborRect(std::uint32_t page, D2D1_RECT_F current, bool below) {
        const RECT fit = ImageFitViewportRect();
        const auto size = PdfReadingPageSize(page);
        const float scale = std::min(std::max(1L, fit.right - fit.left) / size.width,
            std::max(1L, fit.bottom - fit.top) / size.height) * (CurrentScale() / FitScale());
        const float width = size.width * scale;
        const float height = size.height * scale;
        const float left = (current.left + current.right - width) * 0.5f;
        const float top = below ? current.bottom + UiF(12.0f) : current.top - UiF(12.0f) - height;
        return D2D1::RectF(left, top, left + width, top + height);
    }

    void DrawPdfNeighbor(std::uint32_t page, D2D1_RECT_F destination, std::size_t slot) {
        const RECT canvas = ActiveImageViewportRect();
        if (destination.bottom <= canvas.top || destination.top >= canvas.bottom) return;
        const auto image = FindPdfPageCache(page);
        auto& texture = pdfNeighborTextures_[slot];
        if (texture.image.lock() != image) {
            texture.bitmap.Reset();
            texture.image.reset();
            if (image && SUCCEEDED(CreateBitmapForImage(*image, texture.bitmap.GetAddressOf())))
                texture.image = image;
        }
        if (image && texture.bitmap) {
            const D2D1_SIZE_U texSize = texture.bitmap->GetPixelSize(); D2D1_RECT_F aligned = destination; const D2D1_INTERPOLATION_MODE interp = ResolveD2dInterpolation(texSize.width, texSize.height, aligned, image->displayProxy, IsInteractivePresentation() || pdfRuntime_.ZoomScrubbing()); DrawBitmapScaled(texture.bitmap.Get(), aligned, 1.0f, interp);
        } else if (auto* paper = GetCachedSolidColorBrush(D2D1::ColorF(0.95f, 0.95f, 0.95f))) {
            renderTarget_->FillRectangle(destination, paper);
            SafeRelease(paper);
        }
    }

    void DrawPdfReadingPages() {
        const auto page = pdfRuntime_.PageIndex();
        if (PdfSpreadVisible()) {
            const auto rects = PdfSpreadRects();
            D2D1_RECT_F leftRect = rects[0]; const D2D1_SIZE_U srcSize = bitmap_->GetPixelSize(); const D2D1_INTERPOLATION_MODE interp = ResolveD2dInterpolation(srcSize.width, srcSize.height, leftRect, currentImage_->displayProxy, IsInteractivePresentation() || pdfRuntime_.ZoomScrubbing()); DrawBitmapScaled(bitmap_, leftRect, 1.0f, interp);
            DrawPdfNeighbor(page + 1u, rects[1], 1u);
            return;
        }
        const auto current = DestinationRect();
        D2D1_RECT_F currentRect = current; const D2D1_SIZE_U srcSize = bitmap_->GetPixelSize(); const D2D1_INTERPOLATION_MODE interp = ResolveD2dInterpolation(srcSize.width, srcSize.height, currentRect, currentImage_->displayProxy, IsInteractivePresentation() || pdfRuntime_.ZoomScrubbing()); DrawBitmapScaled(bitmap_, currentRect, 1.0f, interp);
        DrawPdfRegionOverlay(currentRect);
        if (!PdfContinuousView()) return;
        if (page > 0u) DrawPdfNeighbor(page - 1u, PdfNeighborRect(page - 1u, current, false), 0u);
        if (page < pdfRuntime_.ReadingLastPage())
            DrawPdfNeighbor(page + 1u, PdfNeighborRect(page + 1u, current, true), 1u);
    }

    void ScrollZoomedPdf(int wheelDelta) {
        if (!currentImage_ || !bitmap_ || PdfNavigationBasePage() != pdfRuntime_.PageIndex()) return;
        if (zoomAnimating_) FinishSmoothZoomImmediately();
        const auto page = pdfRuntime_.PageIndex();
        const bool forward = wheelDelta < 0;
        const bool hasNeighbor = forward ? page < pdfRuntime_.ReadingLastPage() : page > 0u;
        const RECT canvas = ActiveImageViewportRect();
        const float centerY = (canvas.top + canvas.bottom) * 0.5f;
        const float height = static_cast<float>(canvas.bottom - canvas.top);
        if (height <= 0.0f) return;
        const float multiplier = CurrentScale() / FitScale();
        const float step = std::min(UiF(52.0f) * multiplier, height * 0.40f);
        const float movement = std::clamp(step * static_cast<float>(wheelDelta) / WHEEL_DELTA,
            -height * 0.45f, height * 0.45f);
        auto current = DestinationRect();
        if (!hasNeighbor) {
            const float limit = forward ? std::min(0.0f, canvas.bottom - current.bottom)
                : std::max(0.0f, canvas.top - current.top);
            panY_ += forward ? std::max(movement, limit) : std::min(movement, limit);
        } else {
            const auto nextPage = forward ? page + 1u : page - 1u;
            const float seam = (forward ? current.bottom : current.top) + UiF(forward ? 6.0f : -6.0f);
            const bool crossesSeam = forward ? seam + movement < centerY : seam + movement > centerY;
            if (crossesSeam) {
                const auto next = PdfNeighborRect(nextPage, current, forward);
                const float newEdge = (forward ? next.top : next.bottom) + movement;
                const float x = (next.left + next.right) * 0.5f;
                RequestPdfPage(nextPage, PdfNavigationPreviewEdge(), false, fasticc::PdfPagePlacement{
                    fasticc::PdfPagePlacement::Kind::Scroll, multiplier, x, newEdge, 0.5f, forward ? 0.0f : 1.0f});
                return;
            }
            panY_ += movement;
        }
        SchedulePdfRegionSettleCheck();
        InvalidateImageViewport();
    }

    POINT PdfZoomCursor() {
        POINT cursor{};
        if (GetCursorPos(&cursor) && ScreenToClient(hwnd_, &cursor)) return cursor;
        return ViewportCenterPoint();
    }

    void ApplyPdfPagePlacement(const fasticc::PdfPagePlacement& placement) {
        if (placement.kind == fasticc::PdfPagePlacement::Kind::Zoom) {
            pdfRuntime_.SetSpread(false);
            if (pdfSpreadButton_) InvalidateRect(pdfSpreadButton_, nullptr, FALSE);
            StartPdfScrollIndicator(pdfRuntime_.PageIndex());
        }
        const float fit = FitScale();
        if (placement.fitMultiplier <= 1.0f) {
            SetPdfFitTransform();
            return;
        }
        const float scale = std::min(fit * placement.fitMultiplier, std::max(fit, 64.0f));
        const RECT canvas = ActiveImageViewportRect();
        fitMode_ = false;
        pdfRuntime_.SetFit(false);
        actualZoom_ = zoomTarget_ = scale;
        pdfRuntime_.SetZoom(scale);
        panX_ = placement.screenX - (canvas.left + canvas.right) * 0.5f -
            (placement.pageX - 0.5f) * currentImage_->width * scale;
        panY_ = placement.screenY - (canvas.top + canvas.bottom) * 0.5f -
            (placement.pageY - 0.5f) * currentImage_->height * scale;
    }

    void ZoomFromPdfSpread(float multiplier, POINT cursor) {
        const auto rects = PdfSpreadRects();
        const bool right = cursor.x >= (rects[0].right + rects[1].left) * 0.5f;
        const auto& rect = rects[right ? 1u : 0u];
        const fasticc::PdfPagePlacement placement{fasticc::PdfPagePlacement::Kind::Zoom, multiplier,
            static_cast<float>(cursor.x), static_cast<float>(cursor.y),
            std::clamp((cursor.x - rect.left) / (rect.right - rect.left), 0.0f, 1.0f),
            std::clamp((cursor.y - rect.top) / (rect.bottom - rect.top), 0.0f, 1.0f)};
        const auto page = pdfRuntime_.PageIndex() + (right ? 1u : 0u);
        if (pdfRuntime_.ZoomScrubbing()) pdfZoomScrubSpreadAnchor_ = std::pair{page, placement};
        if (right || pdfRuntime_.PageBusy()) {
            RequestPdfPage(page, PdfNavigationPreviewEdge(), false, placement);
            return;
        }
        ApplyPdfPagePlacement(placement);
        UpdateToolbarState();
        InvalidateImageViewport();
        if (!pdfRuntime_.ZoomScrubbing()) MaybeUpgradePdfPreviewForZoom();
    }

    void ZoomPdfByWheel(short delta, POINT cursor) {
        if (!delta || !currentImage_ || !bitmap_) return;
        if (PdfSpreadVisible()) {
            ZoomFromPdfSpread(WheelZoomFactor(delta), cursor);
            return;
        }
        pdfRuntime_.SetSpread(false);
        const float base = pdfRuntime_.Fit() ? FitScale() : (zoomAnimating_ ? zoomTarget_ : CurrentScale());
        if (base * WheelZoomFactor(delta) <= FitScale() * 1.0001f) {
            ResetPdfZoomToFit();
            return;
        }
        pdfRuntime_.ClearPagePlacement();
        pdfRuntime_.SetWheelRemainder(0);
        StartSmoothZoom(delta, cursor);
        pdfRuntime_.SetFit(false);
        pdfRuntime_.SetZoom(zoomTarget_);
        UpdateToolbarState();
    }

    void ZoomPdfToActual(POINT cursor) {
        if (!currentImage_ || !bitmap_) return;
        const float fit = FitScale();
        if (PdfSpreadVisible()) {
            ZoomFromPdfSpread(1.0f / fit, cursor);
        } else if (fit >= 1.0f) {
            ResetPdfZoomToFit();
        } else {
            pdfRuntime_.SetSpread(false);
            pdfRuntime_.ClearPagePlacement();
            pdfRuntime_.SetWheelRemainder(0);
            const auto imagePoint = ScreenToImagePointForZoom(static_cast<float>(cursor.x), static_cast<float>(cursor.y));
            const RECT canvas = ActiveImageViewportRect();
            const float x = cursor.x - (canvas.left + canvas.right) * 0.5f -
                (imagePoint.x - currentImage_->width * 0.5f);
            const float y = cursor.y - (canvas.top + canvas.bottom) * 0.5f -
                (imagePoint.y - currentImage_->height * 0.5f);
            pdfRuntime_.SetFit(false);
            pdfRuntime_.SetZoom(1.0f);
            StartViewTransformAnimation(1.0f, false, x, y, 135.0f);
            UpdateToolbarState();
            MaybeUpgradePdfPreviewForZoom();
        }
    }

    void TogglePdfSpread() {
        if (pdfRuntime_.Document().PageCount() < 2u || !currentImage_ || !bitmap_ ||
            ocrOverlay_.UsesSplitWorkspace() || ocrBoxSelectionActive_ || pdfRuntime_.SearchPanelActive()) return;
        const bool enable = !pdfRuntime_.Spread();
        ResetPdfZoomToFit();
        pdfRuntime_.SetSpread(enable);
        if (enable) {
            const auto page = pdfRuntime_.PageIndex();
            if (PdfNavigationBasePage() > pdfRuntime_.ReadingLastPage())
                RequestPdfPage(pdfRuntime_.ReadingLastPage());
            else QueuePdfPagePrefetch(page + 1u, PdfNavigationPreviewEdge());
        }
        StartPdfScrollIndicator(PdfNavigationBasePage());
        if (pdfSpreadButton_) InvalidateRect(pdfSpreadButton_, nullptr, FALSE);
        UpdateToolbarState();
        InvalidateImageViewport();
    }

// R3: search geometry highlight uses the existing PDF session and page transform.
    void DrawPdfSearchHighlights() {
        if (!renderTarget_ || !pdfRuntime_.DocumentActive() || !pdfRuntime_.SearchPanelActive() ||
            pdfRuntime_.SearchReport().matches.empty() || !bitmap_) return;
        const D2D1_RECT_F destination = DestinationRect();
        if (!(destination.right > destination.left && destination.bottom > destination.top)) return;
        ID2D1SolidColorBrush* weak = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 0.78f, 0.05f, 0.24f));
        ID2D1SolidColorBrush* strong = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 0.48f, 0.0f, 0.42f));
        ID2D1SolidColorBrush* outline = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 0.42f, 0.0f, 0.95f));
        const auto current = pdfRuntime_.CurrentSearchMatchIndex();
        for (std::size_t matchIndex = 0u; matchIndex < pdfRuntime_.SearchReport().matches.size(); ++matchIndex) {
            const auto& match = pdfRuntime_.SearchReport().matches[matchIndex];
            if (match.pageIndex != pdfRuntime_.PageIndex()) continue;
            for (const auto& rect : match.rects) {
                const D2D1_RECT_F screen = D2D1::RectF(
                    destination.left + (destination.right - destination.left) * rect.left,
                    destination.top + (destination.bottom - destination.top) * rect.top,
                    destination.left + (destination.right - destination.left) * rect.right,
                    destination.top + (destination.bottom - destination.top) * rect.bottom);
                if (!(screen.right > screen.left && screen.bottom > screen.top)) continue;
                const bool selected = current && *current == matchIndex;
                if (selected && strong) renderTarget_->FillRectangle(screen, strong);
                else if (weak) renderTarget_->FillRectangle(screen, weak);
                if (selected && outline) renderTarget_->DrawRectangle(screen, outline, UiF(1.5f));
            }
        }
        SafeRelease(weak); SafeRelease(strong); SafeRelease(outline);
    }

// PR01_MOVED: PdfToolbarUsesTwoRows
    bool PdfToolbarUsesTwoRows() const noexcept {
        if (!hwnd_ || !pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive()) return false;
        RECT client{};
        GetClientRect(hwnd_, &client);
        // Use client pixels here because Ui() already converts the DIP threshold.
        return (client.right - client.left) < Ui(640);
    }
