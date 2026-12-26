    void StartCompareDropFeedback(int pane) {
        if (!IsCompareVisualMode() || pane < 0 || pane >= ComparePaneCount()) return;
        compareDropFeedbackPane_ = pane;
        compareDropFeedbackStartedAt_ = UiMotionNowMs();
        RefreshUiFeedbackTicker();
        const auto rects = ComparePaneRects();
        InvalidateTemporaryGroupAnimationRect(
            rects[static_cast<std::size_t>(pane)], rects[static_cast<std::size_t>(pane)]);
    }

    bool TemporaryGroupWorkspaceVisible() const noexcept {
        if (CurrentFileUsesStandaloneViewer()) return false;
        return workspaceMode_ == WorkspaceMode::Normal || workspaceMode_ == WorkspaceMode::Compare;
    }

    TemporaryGroupLayout BuildTemporaryGroupLayout() const {
        TemporaryGroupLayout layout;
        if (!TemporaryGroupWorkspaceVisible() || !temporaryGroupRuntime_.State().open || !hwnd_) return layout;
        const RECT viewport = OverlaySafeViewportRect();
        const float availableWidth = static_cast<float>(std::max<LONG>(1, viewport.right - viewport.left));
        const float centerX = static_cast<float>(viewport.left + viewport.right) * 0.5f;
        if (temporaryGroupRuntime_.State().collapsed) {
            const float handleWidth = UiF(44.0f);
            const float handleHeight = UiF(22.0f);
            const float top = static_cast<float>(viewport.top) + UiF(6.0f);
            layout.expandDot = D2D1::RectF(
                centerX - handleWidth * 0.5f, top,
                centerX + handleWidth * 0.5f, top + handleHeight);
            return layout;
        }

        const std::size_t itemCount = temporaryGroupRuntime_.State().paths.size();
        const float preferredCell = UiF(82.0f);
        const float gap = UiF(7.0f);
        const float baseLeftPadding = UiF(10.0f);
        const float railGap = UiF(8.0f);
        const float railWidth = UiF(42.0f);
        const float baseRightPadding = UiF(4.0f);
        const float preferredCellsWidth = itemCount == 0u
            ? 0.0f
            : preferredCell * static_cast<float>(itemCount) +
                gap * static_cast<float>(itemCount - 1u);
        const float baseDesiredWidth = baseLeftPadding + preferredCellsWidth + railGap + railWidth + baseRightPadding;
        // Keep the thumbnail cells exactly the same size. The requested +10%
        // default width is pure breathing room, split evenly across both sides.
        const float extraOuterPadding = baseDesiredWidth * 0.05f;
        const float leftPadding = baseLeftPadding + extraOuterPadding;
        const float desiredWidth = baseDesiredWidth * 1.10f;
        const float maximumWidth = std::max(UiF(96.0f), availableWidth - UiF(28.0f));
        const float width = std::min(desiredWidth, maximumWidth);
        const float height = UiF(104.0f);
        const float top = static_cast<float>(viewport.top) + UiF(10.0f);
        layout.panel = D2D1::RectF(
            centerX - width * 0.5f, top,
            centerX + width * 0.5f, top + height);

        const float railLeft = layout.panel.right - baseRightPadding - railWidth;
        const float buttonSize = UiF(26.0f);
        const float buttonLeft = railLeft + (railWidth - buttonSize) * 0.5f;
        layout.closeButton = D2D1::RectF(
            buttonLeft, layout.panel.top + UiF(5.0f),
            buttonLeft + buttonSize, layout.panel.top + UiF(5.0f) + buttonSize);
        layout.exportButton = D2D1::RectF(
            buttonLeft, layout.panel.top + (height - buttonSize) * 0.5f,
            buttonLeft + buttonSize, layout.panel.top + (height + buttonSize) * 0.5f);
        layout.collapseButton = D2D1::RectF(
            buttonLeft, layout.panel.bottom - UiF(5.0f) - buttonSize,
            buttonLeft + buttonSize, layout.panel.bottom - UiF(5.0f));

        const float contentLeft = layout.panel.left + leftPadding;
        const float contentRight = railLeft - railGap;
        if (itemCount == 0u || contentRight <= contentLeft) return layout;

        // Do not squeeze twelve thumbnails into unreadable postage stamps on a
        // narrow window. Keep a useful minimum cell size and expose the rest as a
        // horizontal wheel window, matching the browsing language of the other
        // thumbnail browser surfaces.
        const float minimumCell = UiF(58.0f);
        const float contentWidth = std::max(1.0f, contentRight - contentLeft);
        const int maximumVisibleSlots = std::max(
            1, static_cast<int>(std::floor((contentWidth + gap) / (minimumCell + gap))));
        const std::size_t visibleCount = std::min<std::size_t>(
            itemCount, static_cast<std::size_t>(maximumVisibleSlots));
        const std::size_t maximumStart = itemCount > visibleCount ? itemCount - visibleCount : 0u;
        layout.firstIndex = std::min(temporaryGroupWindowStart_, maximumStart);

        const float availableCells = std::max(
            1.0f, contentWidth - gap * static_cast<float>(visibleCount - 1u));
        const float cell = std::min(
            preferredCell, availableCells / static_cast<float>(visibleCount));
        const float totalWidth = cell * static_cast<float>(visibleCount) +
            gap * static_cast<float>(visibleCount - 1u);
        // When the preferred cells fit, keep their original coordinates exactly.
        // The panel's +10% width is breathing room only; the extra space belongs
        // between the last thumbnail and the right control rail, not inside the grid.
        const bool preferredGridFits = visibleCount == itemCount &&
            preferredCellsWidth <= contentWidth + 0.5f;
        const float firstX = preferredGridFits
            ? contentLeft
            : contentLeft + std::max(0.0f, (contentWidth - totalWidth) * 0.5f);
        const float cellTop = layout.panel.top + (height - cell) * 0.5f;
        layout.cells.reserve(visibleCount);
        for (std::size_t slot = 0; slot < visibleCount; ++slot) {
            const float left = firstX + static_cast<float>(slot) * (cell + gap);
            layout.cells.push_back(D2D1::RectF(left, cellTop, left + cell, cellTop + cell));
        }
        return layout;
    }

    D2D1_RECT_F TemporaryGroupVisualArea() const {
        if (!hwnd_ || !TemporaryGroupWorkspaceVisible() || !temporaryGroupRuntime_.State().open) return D2D1::RectF();
        const TemporaryGroupLayout layout = BuildTemporaryGroupLayout();
        return temporaryGroupRuntime_.State().collapsed ? layout.expandDot : layout.panel;
    }

    void InvalidateTemporaryGroupArea(const D2D1_RECT_F& area) {
        if (!hwnd_ || area.right <= area.left || area.bottom <= area.top) return;
        RECT dirty{
            static_cast<LONG>(std::floor(area.left - UiF(5.0f))),
            static_cast<LONG>(std::floor(area.top - UiF(5.0f))),
            static_cast<LONG>(std::ceil(area.right + UiF(5.0f))),
            static_cast<LONG>(std::ceil(area.bottom + UiF(5.0f)))};
        RECT client{};
        GetClientRect(hwnd_, &client);
        RECT clipped{};
        if (IntersectRect(&clipped, &dirty, &client) && !IsRectEmpty(&clipped)) {
            InvalidateRect(hwnd_, &clipped, FALSE);
        }
    }

    void InvalidateTemporaryGroupVisuals() {
        InvalidateTemporaryGroupArea(TemporaryGroupVisualArea());
    }

    void InvalidateTemporaryGroupGapVisuals() {
        if (!temporaryGroupGapAnimationActive_) return;
        bool haveArea = false;
        D2D1_RECT_F area{};
        auto include = [&](const D2D1_RECT_F& rect) {
            if (rect.right <= rect.left || rect.bottom <= rect.top) return;
            if (!haveArea) {
                area = rect;
                haveArea = true;
            } else {
                area.left = std::min(area.left, rect.left);
                area.top = std::min(area.top, rect.top);
                area.right = std::max(area.right, rect.right);
                area.bottom = std::max(area.bottom, rect.bottom);
            }
        };
        for (const auto& entry : temporaryGroupGapAnimationFrom_) include(entry.from);
        include(temporaryGroupGapDeletedRect_);
        include(temporaryGroupGapOldPanel_);
        const TemporaryGroupLayout layout = BuildTemporaryGroupLayout();
        include(layout.panel);
        for (std::size_t slot = 0; slot < layout.cells.size(); ++slot) {
            const std::size_t index = layout.firstIndex + slot;
            if (index >= temporaryGroupRuntime_.State().paths.size()) break;
            const std::wstring& path = temporaryGroupRuntime_.State().paths[index];
            const auto old = std::find_if(temporaryGroupGapAnimationFrom_.begin(),
                temporaryGroupGapAnimationFrom_.end(), [&](const LayoutMotionEntry& entry) {
                    return SamePath(entry.path, path);
                });
            if (old != temporaryGroupGapAnimationFrom_.end()) include(layout.cells[slot]);
        }
        if (haveArea) InvalidateTemporaryGroupArea(area);
    }

    std::optional<std::size_t> TemporaryGroupIndexAtPoint(int x, int y) const {
        if (!TemporaryGroupWorkspaceVisible() || !temporaryGroupRuntime_.State().open || temporaryGroupRuntime_.State().collapsed) {
            return std::nullopt;
        }
        const TemporaryGroupLayout layout = BuildTemporaryGroupLayout();
        for (std::size_t slot = 0; slot < layout.cells.size(); ++slot) {
            if (IsPointInsideRect(layout.cells[slot], static_cast<float>(x), static_cast<float>(y))) {
                return layout.firstIndex + slot;
            }
        }
        return std::nullopt;
    }

    TemporaryGroupControl TemporaryGroupControlAtPoint(int x, int y) const {
        if (!TemporaryGroupWorkspaceVisible() || !temporaryGroupRuntime_.State().open) return TemporaryGroupControl::None;
        const TemporaryGroupLayout layout = BuildTemporaryGroupLayout();
        if (temporaryGroupRuntime_.State().collapsed) {
            return IsPointInsideRect(layout.expandDot, static_cast<float>(x), static_cast<float>(y))
                ? TemporaryGroupControl::Expand : TemporaryGroupControl::None;
        }
        if (IsPointInsideRect(layout.closeButton, static_cast<float>(x), static_cast<float>(y))) {
            return TemporaryGroupControl::Close;
        }
        if (IsPointInsideRect(layout.exportButton, static_cast<float>(x), static_cast<float>(y))) {
            return TemporaryGroupControl::Export;
        }
        if (IsPointInsideRect(layout.collapseButton, static_cast<float>(x), static_cast<float>(y))) {
            return TemporaryGroupControl::Collapse;
        }
        return TemporaryGroupControl::None;
    }

    bool TemporaryGroupPanelContainsPoint(int x, int y) const {
        if (!TemporaryGroupWorkspaceVisible() || !temporaryGroupRuntime_.State().open) return false;
        const TemporaryGroupLayout layout = BuildTemporaryGroupLayout();
        const D2D1_RECT_F area = temporaryGroupRuntime_.State().collapsed ? layout.expandDot : layout.panel;
        return IsPointInsideRect(area, static_cast<float>(x), static_cast<float>(y));
    }

    bool HandleTemporaryGroupWheel(int x, int y, short delta) {
        if (!TemporaryGroupPanelContainsPoint(x, y)) return false;
        if (temporaryGroupGapAnimationActive_) StopTemporaryGroupGapAnimation();
        if (temporaryGroupRuntime_.State().collapsed || temporaryGroupRuntime_.State().paths.empty()) return true;
        const TemporaryGroupLayout layout = BuildTemporaryGroupLayout();
        const std::size_t visibleCount = layout.cells.size();
        if (visibleCount == 0u || temporaryGroupRuntime_.State().paths.size() <= visibleCount) return true;
        const std::size_t maximumStart = temporaryGroupRuntime_.State().paths.size() - visibleCount;
        int steps = delta / WHEEL_DELTA;
        if (steps == 0) steps = delta > 0 ? 1 : -1;
        const long long next = static_cast<long long>(layout.firstIndex) - static_cast<long long>(steps);
        temporaryGroupWindowStart_ = static_cast<std::size_t>(std::clamp<long long>(
            next, 0ll, static_cast<long long>(maximumStart)));
        temporaryGroupHoverIndex_.reset();
        InvalidateTemporaryGroupVisuals();
        QueueTemporaryGroupPrefetch();
        return true;
    }

    void ReleaseTemporaryGroupFallbackMemory(const std::wstring& path) {
        temporaryGroupRuntime_.EraseFallbackImage(path);
        auto bitmap = temporaryGroupFallbackBitmaps_.find(path);
        if (bitmap != temporaryGroupFallbackBitmaps_.end()) {
            SafeRelease(bitmap->second);
            temporaryGroupFallbackBitmaps_.erase(bitmap);
        }
    }

    ID2D1Bitmap* TemporaryGroupReadyBitmapForPath(const std::wstring& path) const {
        if (path.empty()) return nullptr;
        if (workspaceMode_ == WorkspaceMode::Normal && currentImageMatchesSource_ && bitmap_ &&
            LogicalCacheKey(path) == LogicalCacheKey(CurrentSourcePath()) &&
            SameFileIdentity(CachedFolderIdentity(path), displayedSourceIdentity_)) {
            return bitmap_;
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                const std::size_t index = CompareStorageIndexForPane(pane);
                if (compareSession_.PaneBitmap()[index] && LogicalCacheKey(path) == LogicalCacheKey(compareSession_.PanePath()[index]) &&
                    SameFileIdentity(CachedFolderIdentity(path), compareSession_.PaneIdentity()[index])) {
                    return compareSession_.PaneBitmap()[index];
                }
            }
        }
        const auto bitmapFound = thumbnailBitmaps_.find(LogicalCacheKey(path));
        if (bitmapFound != thumbnailBitmaps_.end() && bitmapFound->second.bitmap &&
            SameFileIdentity(CachedFolderIdentity(path), bitmapFound->second.identity)) return bitmapFound->second.bitmap;
        const auto fallback = temporaryGroupFallbackBitmaps_.find(path);
        return fallback != temporaryGroupFallbackBitmaps_.end() ? fallback->second : nullptr;
    }

    ID2D1Bitmap* TemporaryGroupBitmapForPath(const std::wstring& path) {
        if (path.empty()) return nullptr;
        if (workspaceMode_ == WorkspaceMode::Normal && currentImageMatchesSource_ && bitmap_ &&
            LogicalCacheKey(path) == LogicalCacheKey(CurrentSourcePath()) &&
            SameFileIdentity(CachedFolderIdentity(path), displayedSourceIdentity_)) {
            return bitmap_;
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                const std::size_t index = CompareStorageIndexForPane(pane);
                if (compareSession_.PaneBitmap()[index] && LogicalCacheKey(path) == LogicalCacheKey(compareSession_.PanePath()[index]) &&
                    SameFileIdentity(CachedFolderIdentity(path), compareSession_.PaneIdentity()[index])) {
                    return compareSession_.PaneBitmap()[index];
                }
            }
        }
        auto bitmapFound = thumbnailBitmaps_.find(LogicalCacheKey(path));
        if (bitmapFound != thumbnailBitmaps_.end() && bitmapFound->second.bitmap &&
            SameFileIdentity(CachedFolderIdentity(path), bitmapFound->second.identity)) {
            bitmapFound->second.lastUse = ++thumbnailUseCounter_;
            return bitmapFound->second.bitmap;
        }
        const auto thumbnail = LookupThumbnailImage(LogicalCacheKey(path), CachedFolderIdentity(path), true);
        const auto& image = thumbnail.image;
        const FileIdentityRecord imageIdentity = thumbnail.identity;
        const bool imageAlreadyBadged = thumbnail.alreadyBadged;
        if (image) {
            if (windowMinimized_ || imageCache_.IsViewportPrefetchPaused() || zoomAnimating_ || panning_) {
                return nullptr;
            }
            constexpr std::size_t kThumbnailGpuUploadsPerPaint = 2u;
            if (thumbnailBitmapUploadPaintActive_ &&
                thumbnailBitmapCreatesThisPaint_ >= kThumbnailGpuUploadsPerPaint) {
                RequestThumbnailGpuPromotionContinuation();
                return nullptr;
            }
            if (thumbnailBitmapUploadPaintActive_) ++thumbnailBitmapCreatesThisPaint_;
            ID2D1Bitmap* created = nullptr;
            if (SUCCEEDED(CreateBitmapForImage(*image, &created)) && created) {
                thumbnailBitmaps_[LogicalCacheKey(path)] = ThumbnailBitmapCacheEntry{
                    created, imageIdentity, ++thumbnailUseCounter_, imageAlreadyBadged};
                TrimThumbnailBitmaps();
                ReleaseTemporaryGroupFallbackMemory(path);
                return created;
            }
            RequestThumbnailGpuPromotionContinuation();
        }

        // Persistent startup fallback. Keep this separate from thumbnailImageCache_:
        // otherwise the 192px asynchronous request would see a cache hit and never
        // replace the small first-frame package thumbnail.
        auto fallbackBitmap = temporaryGroupFallbackBitmaps_.find(path);
        if (fallbackBitmap != temporaryGroupFallbackBitmaps_.end() && fallbackBitmap->second) {
            return fallbackBitmap->second;
        }
        const std::shared_ptr<DecodedImage> fallbackImage = temporaryGroupRuntime_.FindFallbackImage(path);
        if (!fallbackImage) return nullptr;
        if (windowMinimized_ || imageCache_.IsViewportPrefetchPaused() || zoomAnimating_ || panning_) {
            return nullptr;
        }
        constexpr std::size_t kThumbnailGpuUploadsPerPaint = 2u;
        if (thumbnailBitmapUploadPaintActive_ &&
            thumbnailBitmapCreatesThisPaint_ >= kThumbnailGpuUploadsPerPaint) {
            RequestThumbnailGpuPromotionContinuation();
            return nullptr;
        }
        if (thumbnailBitmapUploadPaintActive_) ++thumbnailBitmapCreatesThisPaint_;
        ID2D1Bitmap* created = nullptr;
        if (FAILED(CreateBitmapForImage(*fallbackImage, &created)) || !created) {
            RequestThumbnailGpuPromotionContinuation();
            return nullptr;
        }
        temporaryGroupFallbackBitmaps_[path] = created;
        return created;
    }

    bool TemporaryGroupBitmapAlreadyReady(const std::wstring& path) const {
        return TemporaryGroupReadyBitmapForPath(path) != nullptr;
    }

    void QueueTemporaryGroupPrefetch() {
        if (imageCache_.IsViewportPrefetchPaused() || temporaryGroupRuntime_.State().paths.empty() ||
            !TemporaryGroupWorkspaceVisible()) return;
        std::vector<std::wstring> candidates;
        candidates.reserve(temporaryGroupRuntime_.State().paths.size());
        for (const std::wstring& path : temporaryGroupRuntime_.State().paths) {
            if (BrowseContentKindForPath(path) == BrowseContentKind::Image2D) candidates.push_back(path);
        }
        if (candidates.empty()) return;
        SetThumbnailCacheTarget(std::max<std::size_t>(128u, candidates.size() + 48u));
        EnqueuePrefetchCandidates(candidates, false, kThumbnailPreviewEdge, false);
    }

    bool TemporaryGroupContainsPath(const std::wstring& path) const {
        return std::any_of(
            temporaryGroupRuntime_.State().paths.begin(), temporaryGroupRuntime_.State().paths.end(),
            [&](const std::wstring& candidate) { return SamePath(candidate, path); });
    }

    void DropTemporaryGroupFallback(const std::wstring& path) {
        for (auto it = temporaryGroupFallbackBitmaps_.begin(); it != temporaryGroupFallbackBitmaps_.end();) {
            if (SamePath(it->first, path)) {
                SafeRelease(it->second);
                it = temporaryGroupFallbackBitmaps_.erase(it);
            } else {
                ++it;
            }
        }
        temporaryGroupRuntime_.EraseFallbackImagesIf(
            [&](const std::wstring& candidate) { return SamePath(candidate, path); });
    }

    void MarkTemporaryGroupThumbnailCacheDirty(const std::wstring& path) {
        temporaryGroupRuntime_.MarkThumbnailCacheDirty(
            path, [](const std::wstring& left, const std::wstring& right) { return SamePath(left, right); });
    }

    void RemoveTemporaryGroupThumbnailCacheDirty(const std::wstring& path) {
        temporaryGroupRuntime_.RemoveThumbnailCacheDirty(
            path, [](const std::wstring& left, const std::wstring& right) { return SamePath(left, right); });
    }

    void PruneTemporaryGroupFallbackMemory() {
        for (auto it = temporaryGroupFallbackBitmaps_.begin(); it != temporaryGroupFallbackBitmaps_.end();) {
            if (!TemporaryGroupContainsPath(it->first)) {
                SafeRelease(it->second);
                it = temporaryGroupFallbackBitmaps_.erase(it);
            } else {
                ++it;
            }
        }
        temporaryGroupRuntime_.EraseFallbackImagesIf(
            [&](const std::wstring& path) { return !TemporaryGroupContainsPath(path); });
        temporaryGroupRuntime_.EraseThumbnailCacheDirtyIf(
            [&](const std::wstring& path) { return !TemporaryGroupContainsPath(path); });
        temporaryGroupRuntime_.EraseSourceFingerprintsIf(
            [&](const std::wstring& path) { return !TemporaryGroupContainsPath(path); });
    }

    std::shared_ptr<DecodedImage> TemporaryGroupThumbnailSourceImage(const std::wstring& path) {
        if (path.empty()) return {};
        if (workspaceMode_ == WorkspaceMode::Normal && currentImageMatchesSource_ && currentImage_ &&
            !currentImage_->srgbPixels.empty() && LogicalCacheKey(path) == LogicalCacheKey(CurrentSourcePath()) &&
            SameFileIdentity(CachedFolderIdentity(path), displayedSourceIdentity_)) {
            return currentImage_;
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                const std::size_t index = CompareStorageIndexForPane(pane);
                if (compareSession_.PaneImage()[index] && !compareSession_.PaneImage()[index]->srgbPixels.empty() &&
                    LogicalCacheKey(path) == LogicalCacheKey(compareSession_.PanePath()[index]) &&
                    SameFileIdentity(CachedFolderIdentity(path), compareSession_.PaneIdentity()[index])) {
                    return compareSession_.PaneImage()[index];
                }
            }
        }
        const auto thumb = LookupThumbnailImage(LogicalCacheKey(path), CachedFolderIdentity(path));
        if (thumb.image && !thumb.image->srgbPixels.empty()) return thumb.image;
        const auto decoded = imageCache_.LookupCpuImage(LogicalCacheKey(path), CachedFolderIdentity(path)).image;
        return decoded && !decoded->srgbPixels.empty() ? decoded : std::shared_ptr<DecodedImage>{};
    }

    void HandleTemporaryGroupThumbnailCacheWriteReady(
        TemporaryGroupThumbnailCacheWriteAsyncResult* rawResult) {
        std::unique_ptr<TemporaryGroupThumbnailCacheWriteAsyncResult> result(rawResult);
        if (!result) return;
        const bool gateCurrent = temporaryGroupRuntime_.CanCommitThumbnailCacheWrite(
            result->gateIndex, result->ticket);
        temporaryGroupRuntime_.CompleteThumbnailCacheWrite(
            result->gateIndex, result->path,
            [](const std::wstring& left, const std::wstring& right) { return SamePath(left, right); });
        if (!gateCurrent) return;
        const std::wstring key = ToLower(FullPath(result->path));
        const std::optional<std::string> latest = temporaryGroupRuntime_.FindSourceFingerprint(key);
        const bool stillCurrent = latest && *latest == result->sourceFingerprint &&
            TemporaryGroupContainsPath(result->path);
        if (result->success && stillCurrent) {
            RemoveTemporaryGroupThumbnailCacheDirty(result->path);
        } else if (stillCurrent) {
            MarkTemporaryGroupThumbnailCacheDirty(result->path);
        }
        QueueDirtyTemporaryGroupThumbnailCacheWrites();
    }

    bool QueueTemporaryGroupThumbnailCacheWrite(const std::wstring& requestedPath) {
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        const std::wstring path = FullPath(requestedPath);
        if (path.empty() || !TemporaryGroupContainsPath(path)) return false;
        const std::wstring key = ToLower(path);
        const std::optional<std::string> fingerprintValue = temporaryGroupRuntime_.FindSourceFingerprint(key);
        if (!fingerprintValue || fingerprintValue->empty()) return false;
        const std::string fingerprint = *fingerprintValue;
        const std::shared_ptr<DecodedImage> source = TemporaryGroupThumbnailSourceImage(path);
        if (!source) return false;

        const auto lane = temporaryGroupRuntime_.BeginThumbnailCacheWrite(
            path, ToLower(path),
            [](const std::wstring& left, const std::wstring& right) { return SamePath(left, right); });
        if (!lane) return false;
        if (temporaryGroupRuntime_.ThumbnailCacheWriteAlreadyQueued(*lane)) return true;
        const std::size_t gateIndex = lane->gateIndex;
        const fasticc::UiAsyncTicket ticket = lane->ticket;
        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back([this, path, fingerprint, source, gateIndex, ticket]() {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Background);
                bool encoded = false;
                try {
                    const auto cancelled = [this, ticket]() {
                        return shuttingDown_.load(std::memory_order_acquire) ||
                            ticket.cancellation.IsCancelled();
                    };
                    std::shared_ptr<DecodedImage> proxy = fasticc::BuildPreviewProxy(
                        *source, kThumbnailPreviewEdge, cancelled, false);
                    std::wstring temporary;
                    if (proxy && !cancelled()) {
                        temporary = fasticc::TemporaryGroupThumbnailCacheTemporaryPath(path);
                        if (!temporary.empty()) {
                            fasticc::FastJpegEncodeOptions options;
                            options.quality = 88;
                            options.progressive = false;
                            options.optimizeHuffman = true;
                            options.chroma444 = false;
                            if (!HasMeaningfulAlpha(*proxy)) {
                                encoded = fasticc::EncodeJpegFast(temporary, *proxy, options, cancelled);
                            }
                            if (!encoded && !cancelled()) {
                                const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                                const bool uninitializeCom = SUCCEEDED(comHr);
                                IWICImagingFactory* factory = nullptr;
                                const HRESULT factoryHr = CoCreateInstance(
                                    CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory));
                                if (SUCCEEDED(factoryHr) && factory) {
                                    encoded = SUCCEEDED(EncodeImageToFile(
                                        temporary, GUID_ContainerFormatJpeg, *proxy, 88, {}, factory));
                                    factory->Release();
                                }
                                if (uninitializeCom) CoUninitialize();
                            }
                        }
                    }
                    if (encoded && !cancelled()) {
                        const auto latest = fasticc::LoadTemporaryGroupStateResult();
                        const bool stillPinned = latest.status == fasticc::TemporaryGroupLoadStatus::Loaded && std::any_of(
                            latest.state.paths.begin(), latest.state.paths.end(),
                            [&](const std::wstring& candidate) { return SamePath(candidate, path); });
                        if (stillPinned) {
                            encoded = fasticc::CommitTemporaryGroupThumbnailCache(path, fingerprint, temporary);
                        } else {
                            encoded = false;
                            if (!temporary.empty()) DeleteFileW(temporary.c_str());
                        }
                    } else if (!temporary.empty()) {
                        DeleteFileW(temporary.c_str());
                    }
                } catch (...) {
                    encoded = false;
                }
                auto result = std::make_unique<TemporaryGroupThumbnailCacheWriteAsyncResult>();
                result->path = path;
                result->sourceFingerprint = fingerprint;
                result->success = encoded;
                result->gateIndex = gateIndex;
                result->ticket = ticket;
                const HWND owner = hwnd_;
                if (temporaryGroupRuntime_.DeliverThumbnailCacheWriteIfCurrent(
                        gateIndex, ticket, [owner, &result]() {
                            return owner && IsWindow(owner) && PostMessageW(
                                owner, kMessageTemporaryGroupThumbnailCacheWriteReady, 0,
                                reinterpret_cast<LPARAM>(result.get()));
                        })) {
                    result.release();
                    return;
                }
                temporaryGroupRuntime_.CompleteThumbnailCacheWrite(
                    gateIndex, path,
                    [](const std::wstring& left, const std::wstring& right) { return SamePath(left, right); });
            });
        } catch (...) {
            temporaryGroupRuntime_.CancelThumbnailCacheWrite(
                gateIndex, path,
                [](const std::wstring& left, const std::wstring& right) { return SamePath(left, right); });
            MarkTemporaryGroupThumbnailCacheDirty(path);
            return false;
        }
        return true;
    }

    void QueueDirtyTemporaryGroupThumbnailCacheWrites() {
        const std::vector<std::wstring> pending = temporaryGroupRuntime_.ThumbnailCacheDirtySnapshot();
        if (pending.empty()) return;
        for (const std::wstring& path : pending) {
            if (!QueueTemporaryGroupThumbnailCacheWrite(path) &&
                temporaryGroupRuntime_.ThumbnailCacheWritesInFlightCount() >= 2u) {
                break;
            }
        }
    }

    bool OtherQiewerWindowExists() const {
        struct SearchState { HWND self = nullptr; bool found = false; } state{hwnd_, false};
        EnumWindows([](HWND candidate, LPARAM parameter) -> BOOL {
            auto* state = reinterpret_cast<SearchState*>(parameter);
            if (!state || candidate == state->self) return TRUE;
            wchar_t className[64]{};
            if (GetClassNameW(candidate, className, static_cast<int>(std::size(className))) > 0 &&
                _wcsicmp(className, L"QiewerWindow") == 0) {
                state->found = true;
                return FALSE;
            }
            return TRUE;
        }, reinterpret_cast<LPARAM>(&state));
        return state.found;
    }

    void ClearTemporaryGroupOnFinalCloseIfNeeded() {
        if (settings_.preserveTemporaryGroup || OtherQiewerWindowExists()) return;
        fasticc::TemporaryGroupState updated;
        if (fasticc::UpdateTemporaryGroupState([](fasticc::TemporaryGroupState& group) {
                group.paths.clear();
                group.open = false;
                group.collapsed = false;
            }, updated)) {
            temporaryGroupRuntime_.CommitState(std::move(updated));
            BroadcastTemporaryGroupChanged();
        }
    }

    void BroadcastTemporaryGroupChanged() const {
        const UINT message = TemporaryGroupChangedMessage();
        if (message != 0u) PostMessageW(HWND_BROADCAST, message, 0, 0);
    }

    void ReloadTemporaryGroupState(bool force) {
        auto load = fasticc::LoadTemporaryGroupStateResult();
        if (!load.canMutate()) return;
        fasticc::TemporaryGroupState loaded = std::move(load.state);
        const bool hasRetiredStandaloneEntries = std::any_of(
            loaded.paths.begin(), loaded.paths.end(),
            [this](const std::wstring& path) {
                return BrowseContentKindForPath(path) != BrowseContentKind::Image2D;
            });
        if (hasRetiredStandaloneEntries) {
            fasticc::TemporaryGroupState cleaned;
            if (fasticc::UpdateTemporaryGroupState([this](fasticc::TemporaryGroupState& state) {
                    state.paths.erase(std::remove_if(
                        state.paths.begin(), state.paths.end(),
                        [this](const std::wstring& path) {
                            return BrowseContentKindForPath(path) != BrowseContentKind::Image2D;
                        }), state.paths.end());
                    if (state.paths.empty()) {
                        state.open = false;
                        state.collapsed = false;
                    }
                }, cleaned)) {
                loaded = std::move(cleaned);
            }
        }
        if (!force && loaded.revision == temporaryGroupRuntime_.State().revision) {
            RefreshTemporaryGroupFileAvailability(true);
            QueueTemporaryGroupPrefetch();
            return;
        }
        const D2D1_RECT_F oldArea = TemporaryGroupVisualArea();
        if (temporaryGroupRightTracking_ || temporaryGroupRightPressedIndex_ || temporaryGroupPressedIndex_ ||
            temporaryGroupPressedControl_ != TemporaryGroupControl::None) {
            ResetTemporaryGroupPointerState(true);
        }
        if (temporaryGroupAnimationActive_ && (!loaded.open || loaded.collapsed)) StopTemporaryGroupAnimation();
        if (temporaryGroupGapAnimationActive_) StopTemporaryGroupGapAnimation();
        temporaryGroupRuntime_.CommitState(loaded);
        temporaryGroupWindowStart_ = temporaryGroupRuntime_.State().paths.empty()
            ? 0u : std::min(temporaryGroupWindowStart_, temporaryGroupRuntime_.State().paths.size() - 1u);
        PruneTemporaryGroupFallbackMemory();
        RefreshTemporaryGroupFileAvailability(false);
        if (temporaryGroupHoverIndex_ && *temporaryGroupHoverIndex_ >= temporaryGroupRuntime_.State().paths.size()) {
            temporaryGroupHoverIndex_.reset();
        }
        if (temporaryGroupPressedIndex_ && *temporaryGroupPressedIndex_ >= temporaryGroupRuntime_.State().paths.size()) {
            temporaryGroupPressedIndex_.reset();
        }
        QueueTemporaryGroupPrefetch();
        InvalidateTemporaryGroupArea(oldArea);
        InvalidateTemporaryGroupVisuals();
    }

    bool MutateTemporaryGroup(const std::function<void(fasticc::TemporaryGroupState&)>& mutation) {
        const D2D1_RECT_F oldArea = TemporaryGroupVisualArea();
        fasticc::TemporaryGroupState updated;
        if (!fasticc::UpdateTemporaryGroupState(mutation, updated)) {
            ShowToast(L"选片篮记录保存失败", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        temporaryGroupRuntime_.CommitState(std::move(updated));
        temporaryGroupWindowStart_ = temporaryGroupRuntime_.State().paths.empty()
            ? 0u : std::min(temporaryGroupWindowStart_, temporaryGroupRuntime_.State().paths.size() - 1u);
        PruneTemporaryGroupFallbackMemory();
        RefreshTemporaryGroupFileAvailability(false);
        QueueTemporaryGroupPrefetch();
        InvalidateTemporaryGroupArea(oldArea);
        InvalidateTemporaryGroupVisuals();
        BroadcastTemporaryGroupChanged();
        return true;
    }

    void InvalidateTemporaryGroupAnimationRect(const D2D1_RECT_F& first, const D2D1_RECT_F& second) {
        if (!hwnd_) return;
        D2D1_RECT_F area = D2D1::RectF(
            std::min(first.left, second.left), std::min(first.top, second.top),
            std::max(first.right, second.right), std::max(first.bottom, second.bottom));
        if (area.right <= area.left || area.bottom <= area.top) return;
        RECT dirty{
            static_cast<LONG>(std::floor(area.left - UiF(6.0f))),
            static_cast<LONG>(std::floor(area.top - UiF(6.0f))),
            static_cast<LONG>(std::ceil(area.right + UiF(6.0f))),
            static_cast<LONG>(std::ceil(area.bottom + UiF(6.0f)))};
        RECT client{};
        GetClientRect(hwnd_, &client);
        RECT clipped{};
        if (IntersectRect(&clipped, &dirty, &client) && !IsRectEmpty(&clipped)) {
            InvalidateRect(hwnd_, &clipped, FALSE);
        }
    }

    float TemporaryGroupAnimationProgress() const {
        if (!temporaryGroupAnimationActive_) return 1.0f;
        const ULONGLONG elapsed = UiMotionNowMs() - temporaryGroupAnimationStartedAt_;
        const float t = std::clamp(
            static_cast<float>(elapsed) / static_cast<float>(temporaryGroupAnimationDurationMs_),
            0.0f, 1.0f);
        const float inv = 1.0f - t;
        return 1.0f - inv * inv * inv;
    }

    D2D1_RECT_F CurrentTemporaryGroupAnimationRect() const {
        if (!temporaryGroupAnimationActive_) return D2D1::RectF();
        const D2D1_RECT_F target = temporaryGroupAnimationTo_;
        if (target.right <= target.left || target.bottom <= target.top) return D2D1::RectF();
        const float progress = TemporaryGroupAnimationProgress();
        const float inv = 1.0f - progress;
        const float targetCenterX = (target.left + target.right) * 0.5f;
        const float targetCenterY = (target.top + target.bottom) * 0.5f;
        const float targetWidth = target.right - target.left;
        const float targetHeight = target.bottom - target.top;

        // Keep the feedback spatially connected to the drag gesture: start a
        // target-sized card at the source image centre, then fly/shrink it into
        // the temporary-group cell. If the source rectangle is unavailable, use
        // the old short upward pop as a safe fallback.
        const bool hasSource = temporaryGroupAnimationFrom_.right > temporaryGroupAnimationFrom_.left &&
            temporaryGroupAnimationFrom_.bottom > temporaryGroupAnimationFrom_.top;
        const float sourceCenterX = hasSource
            ? (temporaryGroupAnimationFrom_.left + temporaryGroupAnimationFrom_.right) * 0.5f
            : targetCenterX;
        const float sourceCenterY = hasSource
            ? (temporaryGroupAnimationFrom_.top + temporaryGroupAnimationFrom_.bottom) * 0.5f
            : targetCenterY + UiF(46.0f);
        const float curCenterX = sourceCenterX + (targetCenterX - sourceCenterX) * progress;
        const float curCenterY = sourceCenterY + (targetCenterY - sourceCenterY) * progress;
        const float scalePop = 1.0f + 0.16f * inv;
        const float curHalfW = targetWidth * scalePop * 0.5f + UiF(8.0f);
        const float curHalfH = targetHeight * scalePop * 0.5f + UiF(8.0f);
        return D2D1::RectF(
            curCenterX - curHalfW, curCenterY - curHalfH,
            curCenterX + curHalfW, curCenterY + curHalfH);
    }

    void StopTemporaryGroupAnimation() {
        if (temporaryGroupAnimationBitmap_) SafeRelease(temporaryGroupAnimationBitmap_);
        temporaryGroupAnimationActive_ = false;
        temporaryGroupAnimationStartedAt_ = 0u;
        temporaryGroupAnimationFrom_ = D2D1::RectF();
        temporaryGroupAnimationTo_ = D2D1::RectF();
        temporaryGroupAnimationLastRect_ = D2D1::RectF();
        temporaryGroupAnimationPath_.clear();
        RefreshUiFeedbackTicker();
    }

    void StartTemporaryGroupAnimation(
        const D2D1_RECT_F& from,
        const D2D1_RECT_F& to,
        ID2D1Bitmap* bitmap,
        const std::wstring& path) {
        StopTemporaryGroupAnimation();
        if (!settings_.uiAnimations) {
            InvalidateTemporaryGroupVisuals();
            return;
        }
        if (!bitmap || to.right <= to.left || to.bottom <= to.top || path.empty()) {
            InvalidateTemporaryGroupVisuals();
            return;
        }
        bitmap->AddRef();
        temporaryGroupAnimationBitmap_ = bitmap;
        temporaryGroupAnimationPath_ = path;
        temporaryGroupAnimationFrom_ = from;
        temporaryGroupAnimationTo_ = to;
        temporaryGroupAnimationStartedAt_ = UiMotionNowMs();
        temporaryGroupAnimationActive_ = true;
        const D2D1_RECT_F initialRect = CurrentTemporaryGroupAnimationRect();
        temporaryGroupAnimationLastRect_ = initialRect;
        RefreshUiFeedbackTicker();
        InvalidateTemporaryGroupAnimationRect(initialRect, to);
    }

    void AdvanceTemporaryGroupAnimation() {
        if (!temporaryGroupAnimationActive_) return;
        const D2D1_RECT_F currentRect = CurrentTemporaryGroupAnimationRect();
        InvalidateTemporaryGroupAnimationRect(temporaryGroupAnimationLastRect_, currentRect);
        temporaryGroupAnimationLastRect_ = currentRect;
        if (UiMotionNowMs() - temporaryGroupAnimationStartedAt_ >= temporaryGroupAnimationDurationMs_) {
            const D2D1_RECT_F target = temporaryGroupAnimationTo_;
            StopTemporaryGroupAnimation();
            InvalidateTemporaryGroupAnimationRect(currentRect, target);
            InvalidateTemporaryGroupVisuals();
        }
    }

    void DrawTemporaryGroupAnimation() {
        if (!temporaryGroupAnimationActive_ || !temporaryGroupAnimationBitmap_ || !renderTarget_) return;
        const D2D1_RECT_F target = temporaryGroupAnimationTo_;
        if (target.right <= target.left || target.bottom <= target.top) return;

        const float progress = TemporaryGroupAnimationProgress();
        const float opacity = std::clamp(0.45f + progress * 0.55f, 0.0f, 1.0f);
        const float inv = 1.0f - progress;
        const float scalePop = 1.0f + 0.16f * inv;
        const D2D1_RECT_F animationRect = CurrentTemporaryGroupAnimationRect();
        if (animationRect.right <= animationRect.left || animationRect.bottom <= animationRect.top) return;
        const float curCenterX = (animationRect.left + animationRect.right) * 0.5f;
        const float curCenterY = (animationRect.top + animationRect.bottom) * 0.5f;

        const D2D1_SIZE_F bitmapSize = temporaryGroupAnimationBitmap_->GetSize();
        const float inner = std::max(UiF(16.0f), (target.right - target.left - UiF(8.0f)) * scalePop);
        const float scale = std::min(
            inner / std::max(1.0f, bitmapSize.width),
            inner / std::max(1.0f, bitmapSize.height));
        const float drawWidth = bitmapSize.width * scale;
        const float drawHeight = bitmapSize.height * scale;
        const D2D1_RECT_F drawRect = D2D1::RectF(
            curCenterX - drawWidth * 0.5f, curCenterY - drawHeight * 0.5f,
            curCenterX + drawWidth * 0.5f, curCenterY + drawHeight * 0.5f);

        const float cardPad = UiF(3.5f) * scalePop;
        const D2D1_RECT_F cardRect = D2D1::RectF(
            drawRect.left - cardPad, drawRect.top - cardPad,
            drawRect.right + cardPad, drawRect.bottom + cardPad);

        ID2D1SolidColorBrush* shadowBrush = GetCachedSolidColorBrushWithOpacity(
            D2D1::ColorF(0.0f, 0.0f, 0.0f, 1.0f), 0.18f * opacity);
        if (shadowBrush) {
            const D2D1_RECT_F shadowRect = D2D1::RectF(
                cardRect.left - UiF(1.0f), cardRect.top + UiF(2.0f),
                cardRect.right + UiF(1.0f), cardRect.bottom + UiF(4.0f));
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(shadowRect, UiF(6.0f) * scalePop, UiF(6.0f) * scalePop), shadowBrush);
            SafeRelease(shadowBrush);
        }

        ID2D1SolidColorBrush* cardBg = GetCachedSolidColorBrushWithOpacity(
            D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), 0.96f * opacity);
        if (cardBg) {
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(cardRect, UiF(5.0f) * scalePop, UiF(5.0f) * scalePop), cardBg);
            SafeRelease(cardBg);
        }

        ID2D1SolidColorBrush* cardBorder = GetCachedSolidColorBrushWithOpacity(
            D2D1::ColorF(0.82f, 0.83f, 0.86f, 1.0f), 0.85f * opacity);
        if (cardBorder) {
            renderTarget_->DrawRoundedRectangle(
                D2D1::RoundedRect(cardRect, UiF(5.0f) * scalePop, UiF(5.0f) * scalePop), cardBorder, UiF(1.0f));
            SafeRelease(cardBorder);
        }

        DrawBitmapScaled(
            temporaryGroupAnimationBitmap_,
            drawRect,
            opacity, D2D1_INTERPOLATION_MODE_LINEAR);
    }

    bool TemporaryGroupPathIsDisplayed(const std::wstring& path) const {
        if (path.empty()) return false;
        if (workspaceMode_ == WorkspaceMode::Normal) {
            return SamePath(path, FullPath(CurrentSourcePath()));
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                const std::size_t index = CompareStorageIndexForPane(pane);
                if (!compareSession_.PanePath()[index].empty() && SamePath(path, FullPath(compareSession_.PanePath()[index]))) {
                    return true;
                }
            }
        }
        return false;
    }

    bool TemporaryGroupPathMissing(const std::wstring& path) const {
        return std::any_of(
            temporaryGroupMissingPaths_.begin(), temporaryGroupMissingPaths_.end(),
            [&](const std::wstring& candidate) { return SamePath(candidate, path); });
    }

    void ApplyTemporaryGroupFileAvailability(
        std::vector<TemporaryGroupAvailabilityEntry> entries,
        bool invalidate) {
        std::vector<std::wstring> missing;
        std::vector<std::pair<std::wstring, FileIdentityRecord>> identities;
        missing.reserve(entries.size());
        identities.reserve(entries.size());
        bool identityChanged = false;
        for (auto& item : entries) {
            const std::wstring& path = item.path;
            const FileIdentityRecord& identity = item.identity;
            const std::wstring key = ToLower(FullPath(path));
            const bool hadFallback = item.fallbackImage != nullptr;
            if (!item.sourceFingerprint.empty()) {
                temporaryGroupRuntime_.SetSourceFingerprint(key, item.sourceFingerprint);
            } else {
                temporaryGroupRuntime_.EraseSourceFingerprint(key);
            }
            if (item.fallbackImage) {
                item.fallbackImage->displayProxy = true;
                item.fallbackImage->maximumDecodedEdge =
                    std::max(item.fallbackImage->width, item.fallbackImage->height);
                temporaryGroupRuntime_.SetFallbackImage(path, std::move(item.fallbackImage));
            } else if (!item.sourceFingerprint.empty()) {
                MarkTemporaryGroupThumbnailCacheDirty(path);
            }
            const auto previous = std::find_if(
                temporaryGroupRuntime_.FileIdentities().begin(), temporaryGroupRuntime_.FileIdentities().end(),
                [&](const auto& existing) { return SamePath(existing.first, path); });
            if (previous != temporaryGroupRuntime_.FileIdentities().end()) {
                const bool changed =
                    previous->second.valid != identity.valid ||
                    (previous->second.valid && identity.valid &&
                     !SameFileIdentity(previous->second, identity));
                if (changed) {
                    InvalidateThumbnailPath(path);
                    imageCache_.ClearPrefetchFailureForPath(LogicalCacheKey(path));
                    if (identity.valid && !hadFallback) {
                        DropTemporaryGroupFallback(path);
                        if (!item.sourceFingerprint.empty()) MarkTemporaryGroupThumbnailCacheDirty(path);
                    }
                    identityChanged = true;
                }
            }
            if (!identity.valid) missing.push_back(path);
            identities.emplace_back(path, identity);
        }
        const auto sameMissingSet = [&]() {
            if (missing.size() != temporaryGroupMissingPaths_.size()) return false;
            return std::all_of(
                missing.begin(), missing.end(),
                [&](const std::wstring& path) {
                    return std::any_of(
                        temporaryGroupMissingPaths_.begin(), temporaryGroupMissingPaths_.end(),
                        [&](const std::wstring& existing) { return SamePath(existing, path); });
                });
        };
        const bool missingChanged = !sameMissingSet();
        temporaryGroupRuntime_.ReplaceFileIdentities(std::move(identities));
        if (missingChanged) temporaryGroupMissingPaths_ = std::move(missing);
        PruneTemporaryGroupFallbackMemory();
        if (invalidate && (missingChanged || identityChanged)) InvalidateTemporaryGroupVisuals();
        QueueDirtyTemporaryGroupThumbnailCacheWrites();
    }

    void HandleTemporaryGroupAvailabilityReady(TemporaryGroupAvailabilityAsyncResult* rawResult) {
        std::unique_ptr<TemporaryGroupAvailabilityAsyncResult> result(rawResult);
        if (!result ||
            !temporaryGroupRuntime_.CanCommitAvailability(result->ticket) ||
            result->generation != temporaryGroupRuntime_.CurrentAvailabilityGeneration() ||
            result->revision != temporaryGroupRuntime_.State().revision) {
            return;
        }
        ApplyTemporaryGroupFileAvailability(std::move(result->entries), result->invalidate);
        QueueTemporaryGroupPrefetch();
    }

    void StartTemporaryGroupAvailabilityWorker() {
        temporaryGroupRuntime_.StartAvailabilityWorker([this]() {
            fasticc::PrepareCurrentThreadCrashDiagnostics();
            fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Background);
            const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            IWICImagingFactory* factory = nullptr;
            CoCreateInstance(
                CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(&factory));
            for (;;) {
                const std::optional<TemporaryGroupAvailabilityRequest> pending =
                    temporaryGroupRuntime_.WaitTakeAvailabilityRequest();
                if (!pending) break;
                TemporaryGroupAvailabilityRequest request = std::move(*pending);
                try {
                    auto result = std::make_unique<TemporaryGroupAvailabilityAsyncResult>();
                    result->generation = request.generation;
                    result->revision = request.revision;
                    result->invalidate = request.invalidate;
                    result->ticket = request.ticket;
                    result->entries.reserve(request.paths.size());
                    const auto cancelled = [this, generation = request.generation,
                                            ticket = request.ticket]() {
                        return shuttingDown_.load(std::memory_order_acquire) ||
                            temporaryGroupRuntime_.CurrentAvailabilityGeneration() != generation ||
                            ticket.cancellation.IsCancelled();
                    };
                    for (const std::wstring& path : request.paths) {
                        if (cancelled()) break;
                        TemporaryGroupAvailabilityEntry entry;
                        entry.path = path;
                        entry.identity = QueryFileIdentity(
                            path, fasticc::FileIdentityQuerySite::Background);
                        std::wstring fallbackPath;
                        if (fasticc::ResolveTemporaryGroupThumbnailCache(
                                path, fallbackPath, &entry.sourceFingerprint) &&
                            !fallbackPath.empty() && factory && !cancelled()) {
                            std::shared_ptr<DecodedImage> image;
                            const HRESULT hr = DecodeImageFile(
                                factory, fallbackPath, request.monitorProfilePath, image,
                                kThumbnailPreviewEdge, false, true, cancelled);
                            if (SUCCEEDED(hr) && image && !cancelled()) {
                                entry.fallbackImage = std::move(image);
                            }
                        }
                        result->entries.push_back(std::move(entry));
                    }
                    if (cancelled()) continue;
                    const HWND owner = hwnd_;
                    if (temporaryGroupRuntime_.DeliverAvailabilityIfCurrent(
                            request.ticket, [owner, &result]() {
                                return owner && IsWindow(owner) && PostMessageW(
                                    owner, kMessageTemporaryGroupAvailabilityReady, 0,
                                    reinterpret_cast<LPARAM>(result.get()));
                            })) {
                        result.release();
                    }
                } catch (...) {
                    // Keep this lane alive. A single sleeping/broken file must not
                    // permanently kill future temporary-group availability probes.
                }
            }
            ClearWorkerColorContextCache();
            SafeRelease(factory);
            if (SUCCEEDED(comHr)) CoUninitialize();
        });
    }

    bool EnsureTemporaryGroupAvailabilityWorkerStarted() {
        std::lock_guard<std::mutex> startLock(workerStartMutex_);
        if (temporaryGroupRuntime_.AvailabilityWorkerJoinable() &&
            WaitForSingleObject(temporaryGroupRuntime_.AvailabilityWorkerNativeHandle(), 0u) == WAIT_OBJECT_0) {
            temporaryGroupRuntime_.JoinAvailabilityWorker();
        }
        if (temporaryGroupRuntime_.AvailabilityWorkerJoinable()) return true;
        try {
            StartTemporaryGroupAvailabilityWorker();
            return temporaryGroupRuntime_.AvailabilityWorkerJoinable();
        } catch (...) {
            return false;
        }
    }

    void RequestTemporaryGroupAvailabilityWorkerStop() {
        temporaryGroupRuntime_.RequestAvailabilityWorkerStop();
        if (temporaryGroupRuntime_.AvailabilityWorkerJoinable()) {
            CancelSynchronousIo(temporaryGroupRuntime_.AvailabilityWorkerNativeHandle());
        }
    }

    void StopTemporaryGroupAvailabilityWorker() {
        RequestTemporaryGroupAvailabilityWorkerStop();
        temporaryGroupRuntime_.JoinAvailabilityWorker();
    }

    void RefreshTemporaryGroupFileAvailability(bool invalidate) {
        TemporaryGroupAvailabilityRequest request;
        request.paths = temporaryGroupRuntime_.State().paths;
        request.revision = temporaryGroupRuntime_.State().revision;
        request.generation = temporaryGroupRuntime_.NextAvailabilityGeneration();
        request.invalidate = invalidate;
        request.monitorProfilePath = monitorProfilePath_;
        request.ticket = temporaryGroupRuntime_.BeginAvailabilityAuthority(
            std::to_wstring(request.revision) + L"|" + ToLower(request.monitorProfilePath));
        if (request.paths.empty()) {
            temporaryGroupRuntime_.ClearPendingAvailabilityRequest();
            temporaryGroupRuntime_.CancelAvailabilityAuthority();
            ApplyTemporaryGroupFileAvailability({}, invalidate);
            return;
        }
        if (!EnsureTemporaryGroupAvailabilityWorkerStarted()) return;
        // Cancel old synchronous filesystem I/O before publishing the new request;
        // doing this in the opposite order can accidentally cancel the new probe.
        if (temporaryGroupRuntime_.AvailabilityWorkerJoinable()) {
            CancelSynchronousIo(temporaryGroupRuntime_.AvailabilityWorkerNativeHandle());
        }
        temporaryGroupRuntime_.QueueAvailabilityRequest(std::move(request));
    }

    void DrawTemporaryGroup() {
        if (!TemporaryGroupWorkspaceVisible() || !temporaryGroupRuntime_.State().open || !renderTarget_) return;
        TemporaryGroupLayout layout = BuildTemporaryGroupLayout();
        if (temporaryGroupGapAnimationActive_ &&
            temporaryGroupGapOldPanel_.right > temporaryGroupGapOldPanel_.left &&
            layout.panel.right > layout.panel.left) {
            const float p = TemporaryGroupGapAnimationProgress();
            layout.panel = LerpRect(temporaryGroupGapOldPanel_, layout.panel, p);
            layout.closeButton = LerpRect(temporaryGroupGapOldCloseButton_, layout.closeButton, p);
            layout.exportButton = LerpRect(temporaryGroupGapOldExportButton_, layout.exportButton, p);
            layout.collapseButton = LerpRect(temporaryGroupGapOldCollapseButton_, layout.collapseButton, p);
        }
        if (temporaryGroupDragging_ && workspaceMode_ == WorkspaceMode::Compare &&
            temporaryGroupDropPane_ >= 0 && temporaryGroupDropPane_ < ComparePaneCount()) {
            const auto rects = ComparePaneRects();
            ID2D1SolidColorBrush* drop = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandAccent, 0.20f));
            ID2D1SolidColorBrush* dropOutline = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandAccent, 0.92f));
            if (drop) renderTarget_->FillRectangle(rects[static_cast<std::size_t>(temporaryGroupDropPane_)], drop);
            if (dropOutline) renderTarget_->DrawRectangle(
                rects[static_cast<std::size_t>(temporaryGroupDropPane_)], dropOutline, UiF(2.5f));
            SafeRelease(drop);
            SafeRelease(dropOutline);
        }
        if (temporaryGroupRuntime_.State().collapsed) {
            if (layout.expandDot.right <= layout.expandDot.left) return;
            const bool hovered = temporaryGroupHoverControl_ == TemporaryGroupControl::Expand;
            const bool pressed = temporaryGroupPressedControl_ == TemporaryGroupControl::Expand && hovered;
            ID2D1SolidColorBrush* handle = GetCachedSolidColorBrush(
                PaletteColor(pressed ? fasticc::UiPalette::kBrandPressedFill
                    : (hovered ? fasticc::UiPalette::kBrandHoverFill : fasticc::UiPalette::kSurfaceCard), 0.98f));
            ID2D1SolidColorBrush* outline = GetCachedSolidColorBrush(
                PaletteColor(hovered ? fasticc::UiPalette::kBrandLightBorder : fasticc::UiPalette::kDivider, 0.90f));
            ID2D1SolidColorBrush* icon = GetCachedSolidColorBrush(
                PaletteColor(fasticc::UiPalette::kNeutralIcon, 0.96f));
            const D2D1_ROUNDED_RECT rounded = D2D1::RoundedRect(layout.expandDot, UiF(8.0f), UiF(8.0f));
            if (handle) renderTarget_->FillRoundedRectangle(rounded, handle);
            if (outline) renderTarget_->DrawRoundedRectangle(rounded, outline, UiF(1.0f));
            if (icon) {
                const float centerX = (layout.expandDot.left + layout.expandDot.right) * 0.5f;
                const float centerY = (layout.expandDot.top + layout.expandDot.bottom) * 0.5f;
                const D2D1_RECT_F iconRect = D2D1::RectF(
                    centerX - UiF(8.0f), centerY - UiF(8.0f),
                    centerX + UiF(8.0f), centerY + UiF(8.0f));
                DrawD2dLucideIcon(iconRect, qiewer::lucide::Icon::ChevronDown,
                    icon, qiewer::lucide::kToolbarStrokeWidth);
            }
            SafeRelease(handle);
            SafeRelease(outline);
            SafeRelease(icon);
            return;
        }
        if (layout.panel.right <= layout.panel.left) return;

        DrawWarmThumbnailPanelChrome(layout.panel);
        ID2D1SolidColorBrush* cellBrush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kSurfacePanel, 0.96f));
        ID2D1SolidColorBrush* missingCellBrush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kFeedbackError, 0.08f));
        ID2D1SolidColorBrush* missingIconBrush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kFeedbackError, 0.92f));
        ID2D1SolidColorBrush* missingOverlayBrush = GetCachedSolidColorBrush(
            D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.40f));
        ID2D1SolidColorBrush* borderBrush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kDivider, 0.82f));
        ID2D1SolidColorBrush* activeBrush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kBrandAccent, 0.96f));
        ID2D1SolidColorBrush* hoverBrush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kBrandAccent, 0.82f));
        ID2D1SolidColorBrush* pressedBrush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kPrimarySubmit, 0.96f));
        ID2D1SolidColorBrush* hoverFillBrush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kBrandHoverFill, 0.14f));
        ID2D1SolidColorBrush* pressedFillBrush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kBrandPressedFill, 0.24f));
        for (std::size_t slot = 0; slot < layout.cells.size(); ++slot) {
            const std::size_t index = layout.firstIndex + slot;
            if (index >= temporaryGroupRuntime_.State().paths.size()) break;
            const D2D1_RECT_F finalCell = layout.cells[slot];
            const D2D1_RECT_F cell = TemporaryGroupGapAnimatedRect(
                temporaryGroupRuntime_.State().paths[index], finalCell);
            const bool missing = TemporaryGroupPathMissing(temporaryGroupRuntime_.State().paths[index]);
            ID2D1SolidColorBrush* background = missing ? missingCellBrush : cellBrush;
            if (background) renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(cell, UiF(8.0f), UiF(8.0f)), background);
            ID2D1Bitmap* thumbnail = TemporaryGroupBitmapForPath(temporaryGroupRuntime_.State().paths[index]);
            const bool animationTarget = temporaryGroupAnimationActive_ &&
                SamePath(temporaryGroupAnimationPath_, temporaryGroupRuntime_.State().paths[index]);
            if (thumbnail && !animationTarget) {
                const D2D1_SIZE_F size = thumbnail->GetSize();
                const float inner = std::max(UiF(16.0f), cell.right - cell.left - UiF(8.0f));
                const float scale = std::min(
                    inner / std::max(1.0f, size.width), inner / std::max(1.0f, size.height));
                const float drawWidth = size.width * scale;
                const float drawHeight = size.height * scale;
                const float centerX = (cell.left + cell.right) * 0.5f;
                const float centerY = (cell.top + cell.bottom) * 0.5f;
                DrawBitmapScaled(
                    thumbnail,
                    D2D1::RectF(
                        centerX - drawWidth * 0.5f, centerY - drawHeight * 0.5f,
                        centerX + drawWidth * 0.5f, centerY + drawHeight * 0.5f),
                    missing ? 0.58f : 1.0f, D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            }
            if (missing) {
                if (missingOverlayBrush && thumbnail) {
                    renderTarget_->FillRoundedRectangle(
                        D2D1::RoundedRect(cell, UiF(8.0f), UiF(8.0f)), missingOverlayBrush);
                }
                if (missingIconBrush) {
                    const float inset = UiF(17.0f);
                    renderTarget_->DrawLine(
                        D2D1::Point2F(cell.left + inset, cell.top + inset),
                        D2D1::Point2F(cell.right - inset, cell.bottom - inset),
                        missingIconBrush, UiF(1.7f));
                    renderTarget_->DrawLine(
                        D2D1::Point2F(cell.right - inset, cell.top + inset),
                        D2D1::Point2F(cell.left + inset, cell.bottom - inset),
                        missingIconBrush, UiF(1.7f));
                }
            }
            const bool active = TemporaryGroupPathIsDisplayed(temporaryGroupRuntime_.State().paths[index]);
            const bool hovered = temporaryGroupHoverIndex_ && *temporaryGroupHoverIndex_ == index;
            const bool pressed = temporaryGroupPressedIndex_ && *temporaryGroupPressedIndex_ == index &&
                !temporaryGroupDragging_;
            ID2D1SolidColorBrush* interactionFill = pressed ? pressedFillBrush
                : (hovered ? hoverFillBrush : nullptr);
            if (interactionFill) renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(cell, UiF(8.0f), UiF(8.0f)), interactionFill);
            ID2D1SolidColorBrush* outline = pressed ? pressedBrush
                : (active ? activeBrush : (hovered ? hoverBrush : borderBrush));
            const float outlineWidth = pressed ? UiF(2.0f)
                : (active ? UiF(2.0f) : (hovered ? UiF(1.5f) : UiF(1.0f)));
            if (outline) renderTarget_->DrawRoundedRectangle(
                D2D1::RoundedRect(cell, UiF(8.0f), UiF(8.0f)), outline, outlineWidth);
            if (animationTarget && activeBrush) {
                const float flashOpacity = 1.0f - TemporaryGroupAnimationProgress();
                activeBrush->SetOpacity(std::clamp(flashOpacity * 0.8f, 0.0f, 1.0f));
                const D2D1_RECT_F flashRect = D2D1::RectF(
                    cell.left - UiF(1.5f), cell.top - UiF(1.5f),
                    cell.right + UiF(1.5f), cell.bottom + UiF(1.5f));
                renderTarget_->DrawRoundedRectangle(
                    D2D1::RoundedRect(flashRect, UiF(7.5f), UiF(7.5f)), activeBrush, UiF(2.5f));
                activeBrush->SetOpacity(1.0f);
            }
        }
        DrawTemporaryGroupGapDeletedGhost();

        ID2D1SolidColorBrush* separator = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kDivider, 0.86f));
        if (separator) renderTarget_->DrawLine(
            D2D1::Point2F(layout.closeButton.left - UiF(8.0f), layout.panel.top + UiF(10.0f)),
            D2D1::Point2F(layout.closeButton.left - UiF(8.0f), layout.panel.bottom - UiF(10.0f)),
            separator, UiF(1.0f));

        const auto controlBackground = [&](TemporaryGroupControl control, const D2D1_RECT_F& rect) {
            const bool hovered = temporaryGroupHoverControl_ == control;
            const bool pressed = temporaryGroupPressedControl_ == control && hovered;
            if (!hovered && !pressed) return;
            const bool close = control == TemporaryGroupControl::Close;
            const D2D1_COLOR_F color = close
                ? PaletteColor(fasticc::UiPalette::kFeedbackError, pressed ? 0.18f : 0.10f)
                : PaletteColor(pressed ? fasticc::UiPalette::kBrandPressedFill
                    : fasticc::UiPalette::kBrandHoverFill, 0.96f);
            ID2D1SolidColorBrush* brush = GetCachedSolidColorBrush(color);
            if (brush) renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(rect, UiF(8.0f), UiF(8.0f)), brush);
            SafeRelease(brush);
        };
        controlBackground(TemporaryGroupControl::Close, layout.closeButton);
        controlBackground(TemporaryGroupControl::Export, layout.exportButton);
        controlBackground(TemporaryGroupControl::Collapse, layout.collapseButton);

        ID2D1SolidColorBrush* closeBrush = GetCachedSolidColorBrush(
            temporaryGroupHoverControl_ == TemporaryGroupControl::Close
                ? PaletteColor(fasticc::UiPalette::kFeedbackError, 0.98f)
                : PaletteColor(fasticc::UiPalette::kNeutralIcon, 0.94f));
        ID2D1SolidColorBrush* iconBrush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kNeutralIcon, 0.94f));
        ID2D1SolidColorBrush* exportBusyBrush = temporaryGroupExportBusy_
            ? GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandAccent, 1.0f))
            : nullptr;
        const auto iconRectFor = [&](const D2D1_RECT_F& rect) {
            const float centerX = (rect.left + rect.right) * 0.5f;
            const float centerY = (rect.top + rect.bottom) * 0.5f;
            const float extent = UiF(16.0f);
            return D2D1::RectF(
                centerX - extent * 0.5f, centerY - extent * 0.5f,
                centerX + extent * 0.5f, centerY + extent * 0.5f);
        };
        if (closeBrush) {
            DrawD2dLucideIcon(iconRectFor(layout.closeButton), qiewer::lucide::Icon::X,
                closeBrush, qiewer::lucide::kToolbarStrokeWidth);
        }
        if (iconBrush) {
            ID2D1SolidColorBrush* exportBrush = exportBusyBrush ? exportBusyBrush : iconBrush;
            if (exportBusyBrush) exportBusyBrush->SetOpacity(UiFeedbackPulseOpacity());
            DrawD2dLucideIcon(iconRectFor(layout.exportButton), qiewer::lucide::Icon::Download,
                exportBrush, qiewer::lucide::kToolbarStrokeWidth);
            if (exportBusyBrush) exportBusyBrush->SetOpacity(1.0f);
            DrawD2dLucideIcon(iconRectFor(layout.collapseButton), qiewer::lucide::Icon::ChevronUp,
                iconBrush, qiewer::lucide::kToolbarStrokeWidth);
        }

        SafeRelease(cellBrush);
        SafeRelease(missingCellBrush);
        SafeRelease(missingIconBrush);
        SafeRelease(missingOverlayBrush);
        SafeRelease(borderBrush);
        SafeRelease(activeBrush);
        SafeRelease(hoverBrush);
        SafeRelease(pressedBrush);
        SafeRelease(hoverFillBrush);
        SafeRelease(pressedFillBrush);
        SafeRelease(separator);
        SafeRelease(closeBrush);
        SafeRelease(iconBrush);
        SafeRelease(exportBusyBrush);

        if (temporaryGroupDragging_ &&
            (workspaceMode_ == WorkspaceMode::Compare || workspaceMode_ == WorkspaceMode::Normal)) {
            if (temporaryGroupPressedIndex_ && *temporaryGroupPressedIndex_ < temporaryGroupRuntime_.State().paths.size()) {
                ID2D1Bitmap* dragBitmap = TemporaryGroupBitmapForPath(
                    temporaryGroupRuntime_.State().paths[*temporaryGroupPressedIndex_]);
                if (dragBitmap) {
                    const float size = UiF(66.0f);
                    const D2D1_RECT_F ghost = D2D1::RectF(
                        static_cast<float>(temporaryGroupPointer_.x) - size * 0.5f,
                        static_cast<float>(temporaryGroupPointer_.y) - size * 0.5f,
                        static_cast<float>(temporaryGroupPointer_.x) + size * 0.5f,
                        static_cast<float>(temporaryGroupPointer_.y) + size * 0.5f);
                    const auto pixels = dragBitmap->GetPixelSize();
                    DrawBitmapScaled(dragBitmap, fasticc::FitCenteredOverlay(ghost,
                        static_cast<float>(pixels.width), static_cast<float>(pixels.height)),
                        0.82f, D2D1_INTERPOLATION_MODE_LINEAR);
                }
            }
        }
    }

    ID2D1SolidColorBrush* GestureVisualBrush(
        ID2D1RenderTarget* target, D2D1_COLOR_F color, float opacity = 1.0f) {
        if (target == renderTarget_) return GetCachedSolidColorBrushWithOpacity(color, opacity);
        color.a = std::clamp(color.a * opacity, 0.0f, 1.0f);
        ID2D1SolidColorBrush* brush = nullptr;
        target->CreateSolidColorBrush(color, &brush);
        return brush;
    }

    void DrawGestureTrail(ID2D1RenderTarget* paintTarget) {
        fasticc::ScopedPerformanceStage timing(fasticc::PerformanceStage::GestureTrailPaint);
        const std::vector<D2D1_POINT_2F>* trail = nullptr;
        ID2D1PathGeometry** cachedGeometry = nullptr;
        std::uint64_t* cachedRevision = nullptr;
        std::uint64_t revision = 0u;
        if (temporaryGroupRightTracking_) {
            trail = &temporaryGroupGestureTrail_;
            cachedGeometry = &temporaryGestureTrailGeometry_;
            cachedRevision = &temporaryGestureTrailGeometryRevision_;
            revision = temporaryGestureTrailRevision_;
        } else if (redactRightLoopTracking_) {
            trail = &redactRightLoopTrail_;
            cachedGeometry = &redactGestureTrailGeometry_;
            cachedRevision = &redactGestureTrailGeometryRevision_;
            revision = redactGestureTrailRevision_;
        }
        if (!trail || trail->size() < 2 || !paintTarget || !d2dFactory_ ||
            !cachedGeometry || !cachedRevision) return;

        if (!*cachedGeometry || *cachedRevision != revision) {
            SafeRelease(*cachedGeometry);
            ID2D1PathGeometry* geometry = nullptr;
            HRESULT hr = d2dFactory_->CreatePathGeometry(&geometry);
            if (FAILED(hr) || !geometry) return;
            ID2D1GeometrySink* sink = nullptr;
            hr = geometry->Open(&sink);
            if (FAILED(hr) || !sink) {
                SafeRelease(sink);
                SafeRelease(geometry);
                return;
            }
            sink->BeginFigure((*trail)[0], D2D1_FIGURE_BEGIN_HOLLOW);
            for (std::size_t i = 1; i < trail->size(); ++i) sink->AddLine((*trail)[i]);
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            SafeRelease(sink);
            *cachedGeometry = geometry;
            *cachedRevision = revision;
        }
        ID2D1PathGeometry* pathGeometry = *cachedGeometry;
        if (!pathGeometry) return;

        if (!gestureRoundStroke_) {
            const D2D1_STROKE_STYLE_PROPERTIES strokeProps = D2D1::StrokeStyleProperties(
                D2D1_CAP_STYLE_ROUND,
                D2D1_CAP_STYLE_ROUND,
                D2D1_CAP_STYLE_ROUND,
                D2D1_LINE_JOIN_ROUND);
            d2dFactory_->CreateStrokeStyle(strokeProps, nullptr, 0, &gestureRoundStroke_);
        }
        ID2D1StrokeStyle* roundStroke = gestureRoundStroke_;

        ID2D1SolidColorBrush* glowBrush = GestureVisualBrush(paintTarget, PaletteColor(fasticc::UiPalette::kBrandAccent, 0.28f));
        ID2D1SolidColorBrush* mainBrush = GestureVisualBrush(paintTarget, PaletteColor(fasticc::UiPalette::kPrimarySubmit, 0.94f));
        ID2D1SolidColorBrush* coreBrush = GestureVisualBrush(paintTarget, PaletteColor(fasticc::UiPalette::kBrandLightBorder, 0.80f));

        if (glowBrush) paintTarget->DrawGeometry(pathGeometry, glowBrush, UiF(7.0f), roundStroke);
        if (mainBrush) paintTarget->DrawGeometry(pathGeometry, mainBrush, UiF(3.8f), roundStroke);
        if (coreBrush) paintTarget->DrawGeometry(pathGeometry, coreBrush, UiF(1.4f), roundStroke);

        const D2D1_POINT_2F tip = trail->back();
        ID2D1SolidColorBrush* tipOuterBrush = GestureVisualBrush(paintTarget, PaletteColor(fasticc::UiPalette::kBrandAccent, 0.46f));
        ID2D1SolidColorBrush* tipCoreBrush = GestureVisualBrush(paintTarget, PaletteColor(fasticc::UiPalette::kBrandLightFill, 0.94f));
        if (tipOuterBrush) paintTarget->FillEllipse(D2D1::Ellipse(tip, UiF(5.0f), UiF(5.0f)), tipOuterBrush);
        if (tipCoreBrush) paintTarget->FillEllipse(D2D1::Ellipse(tip, UiF(2.5f), UiF(2.5f)), tipCoreBrush);

        SafeRelease(glowBrush);
        SafeRelease(mainBrush);
        SafeRelease(coreBrush);
        SafeRelease(tipOuterBrush);
        SafeRelease(tipCoreBrush);
    }

    D2D1_RECT_F DrawGestureStatusCard(ID2D1RenderTarget* target, const std::wstring& label,
                               const D2D1_RECT_F& preferred, const D2D1_RECT_F& bounds,
                               float opacity = 1.0f, const D2D1_RECT_F& extraObstacle = {},
                               const std::array<D2D1_RECT_F, 8>& localObstacles = {}) {
        if (!target || !timelineTextFormat_ || !dwriteFactory_ || label.empty()) return {};
        const float availableW = bounds.right - bounds.left - UiF(8.0f);
        const float availableH = bounds.bottom - bounds.top - UiF(8.0f);
        if (availableW < UiF(20.0f) || availableH < UiF(16.0f)) return {};
        const float width = std::min(availableW, std::max(preferred.right - preferred.left,
            std::ceil(MeasureSingleLineTextWidth(label)) + UiF(18.0f)));
        const float height = std::min(availableH, preferred.bottom - preferred.top);
        if (height <= 0.0f) return {};
        const float cx = (preferred.left + preferred.right) * 0.5f;
        const float cy = (preferred.top + preferred.bottom) * 0.5f;
        const auto box = KeepMetadataHudClearOfPersistentOverlays(
            D2D1::RectF(cx - width * 0.5f, cy - height * 0.5f,
                cx + width * 0.5f, cy + height * 0.5f), bounds, true, extraObstacle, localObstacles);
        const float inset = UiF(7.0f);
        IDWriteTextLayout* layout = nullptr;
        if (FAILED(dwriteFactory_->CreateTextLayout(label.c_str(), static_cast<UINT32>(label.size()),
                timelineTextFormat_, std::max(1.0f, width - 2.0f * inset), height, &layout)) || !layout) return {};
        layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        if (timelineEllipsisSign_) {
            const DWRITE_TRIMMING trimming{DWRITE_TRIMMING_GRANULARITY_CHARACTER, 0u, 0u};
            layout->SetTrimming(&trimming, timelineEllipsisSign_);
        }
        auto* bg = GestureVisualBrush(target, PaletteColor(fasticc::UiPalette::kSurfaceCard), 0.98f * opacity);
        auto* text = GestureVisualBrush(target, PaletteColor(fasticc::UiPalette::kTextPrimary), opacity);
        auto* outline = GestureVisualBrush(target, PaletteColor(fasticc::UiPalette::kPrimarySubmit), opacity);
        const auto rounded = D2D1::RoundedRect(box, UiF(7.0f), UiF(7.0f));
        target->PushAxisAlignedClip(bounds, D2D1_ANTIALIAS_MODE_ALIASED);
        if (bg) target->FillRoundedRectangle(rounded, bg);
        if (outline) target->DrawRoundedRectangle(rounded, outline, UiF(1.0f));
        if (text) target->DrawTextLayout(D2D1::Point2F(box.left + inset, box.top),
            layout, text, D2D1_DRAW_TEXT_OPTIONS_CLIP);
        target->PopAxisAlignedClip();
        SafeRelease(outline); SafeRelease(text); SafeRelease(bg); SafeRelease(layout);
        return box;
    }

    D2D1_RECT_F RightMouseGestureHintRect() const {
        RECT client{};
        GetClientRect(hwnd_, &client);
        const float halfWidth = UiF(98.0f);
        const float halfHeight = UiF(16.0f);
        const float cx = (static_cast<float>(client.left) + static_cast<float>(client.right)) * 0.5f;
        const float cy = static_cast<float>(client.top) +
            static_cast<float>(client.bottom - client.top) * 0.70f;
        return D2D1::RectF(cx - halfWidth, cy - halfHeight, cx + halfWidth, cy + halfHeight);
    }

    D2D1_RECT_F DrawRightMouseGestureHint(ID2D1RenderTarget* paintTarget) {
        if (!settings_.showGestureResultHint || (!temporaryGroupRightTracking_ && !redactRightLoopTracking_) ||
            !paintTarget || !timelineTextFormat_) return {};
        const wchar_t* label = redactRightLoopTracking_ ? L"松开：打码区域" : L"松开：右键菜单";
        if (!redactRightLoopTracking_) {
            switch (temporaryGroupGestureCandidate_) {
                case RightMouseGestureCandidate::AddTemporaryGroup: label = L"松开：加入选片篮"; break;
                case RightMouseGestureCandidate::RegionAction: label = L"松开：区域操作"; break;
                case RightMouseGestureCandidate::EnterCompare:
                    label = RightCompareGestureCommitReady(temporaryGroupPointer_.x, temporaryGroupPointer_.y)
                        ? L"松开：进入对比" : L"继续右拖：进入对比";
                    break;
                case RightMouseGestureCandidate::CompareFill: label = L"松开：填入对比分栏"; break;
                case RightMouseGestureCandidate::Cancel: label = L"松开：取消"; break;
                case RightMouseGestureCandidate::ContextMenu: break;
            }
        }
        const RECT viewport = OverlaySafeViewportRect();
        return DrawGestureStatusCard(paintTarget, label, RightMouseGestureHintRect(), D2D1::RectF(
            static_cast<float>(viewport.left), static_cast<float>(viewport.top),
            static_cast<float>(viewport.right), static_cast<float>(viewport.bottom)));
    }

    bool QuickCropModeHintVisible() const {
        return editWorkspaceRuntime_.Active() &&
            editorPresentation_ == EditorPresentation::QuickOverlay &&
            quickEditAction_ == QuickEditAction::Crop &&
            editActiveTool_ == fasticc::EditTool::CropTransform;
    }

    D2D1_RECT_F DrawQuickCropModeHint() {
        if (!renderTarget_ || !timelineTextFormat_ || !QuickCropModeHintVisible()) return {};

        std::wstring label = std::wstring(L"快速裁切中 · ") + CropAspectSelectionName();
        if (currentImage_) {
            const auto dimensions = CropSelectionLogicalDimensions();
            if (dimensions.width && dimensions.height) {
                label += L" · " + std::to_wstring(dimensions.width) + L" × " +
                    std::to_wstring(dimensions.height);
            }
        }
        const RECT viewport = OverlaySafeViewportRect();
        const float maxW = std::max(UiF(1.0f), static_cast<float>(viewport.right - viewport.left) - UiF(24.0f));
        const float width = std::clamp(MeasureSingleLineTextWidth(label) + UiF(28.0f), std::min(UiF(220.0f), maxW), maxW);
        const float height = UiF(30.0f);
        const float centerX = (static_cast<float>(viewport.left) +
            static_cast<float>(viewport.right)) * 0.5f;
        const float top = static_cast<float>(viewport.top) + UiF(12.0f);
        const D2D1_RECT_F box = D2D1::RectF(
            centerX - width * 0.5f, top,
            centerX + width * 0.5f, top + height);
        return DrawGestureStatusCard(renderTarget_, label, box, D2D1::RectF(
            static_cast<float>(viewport.left), static_cast<float>(viewport.top),
            static_cast<float>(viewport.right), static_cast<float>(viewport.bottom)));
    }

    std::vector<D2D1_POINT_2F> ExtractClosedGestureLoop(
        const std::vector<D2D1_POINT_2F>& rawTrail) const {
        // A region gesture must be visibly closed: endpoints are near each other,
        // or the stroke genuinely self-crosses. A tiny natural endpoint gap is still
        // tolerated, but an open C/U-shaped sweep must never be auto-sealed into a
        // region because that makes ordinary mouse movement trigger destructive tools.
        const auto& config = kRightLoopRecognition;
        std::vector<D2D1_POINT_2F> trail;
        trail.reserve(std::min<std::size_t>(rawTrail.size(), config.maximumSampledPoints));
        const float minimumSpacing = std::max(2.0f, UiF(config.samplingSpacingDip));
        const float minimumSpacingSquared = minimumSpacing * minimumSpacing;
        for (const auto& point : rawTrail) {
            if (!trail.empty()) {
                const float dx = point.x - trail.back().x;
                const float dy = point.y - trail.back().y;
                if (dx * dx + dy * dy < minimumSpacingSquared) continue;
            }
            trail.push_back(point);
        }
        if (trail.size() > config.maximumSampledPoints) {
            std::vector<D2D1_POINT_2F> compact;
            compact.reserve(config.maximumSampledPoints);
            compact.push_back(trail.front());
            const double scale = static_cast<double>(trail.size() - 1u) /
                static_cast<double>(config.maximumSampledPoints - 1u);
            for (std::size_t index = 1u; index + 1u < config.maximumSampledPoints; ++index) {
                const std::size_t source = std::min(
                    trail.size() - 2u,
                    static_cast<std::size_t>(std::llround(static_cast<double>(index) * scale)));
                compact.push_back(trail[source]);
            }
            compact.push_back(trail.back());
            trail = std::move(compact);
        }
        if (trail.size() < 4u) return {};

        float totalLength = 0.0f;
        float minX = trail.front().x, maxX = trail.front().x;
        float minY = trail.front().y, maxY = trail.front().y;
        for (std::size_t i = 1u; i < trail.size(); ++i) {
            const float dx = trail[i].x - trail[i - 1u].x;
            const float dy = trail[i].y - trail[i - 1u].y;
            totalLength += std::sqrt(dx * dx + dy * dy);
            minX = std::min(minX, trail[i].x); maxX = std::max(maxX, trail[i].x);
            minY = std::min(minY, trail[i].y); maxY = std::max(maxY, trail[i].y);
        }
        if (totalLength < UiF(config.minimumTrailLengthDip) ||
            std::max(maxX - minX, maxY - minY) < UiF(config.minimumTrailSpanDip)) return {};

        const float closeDx = trail.back().x - trail.front().x;
        const float closeDy = trail.back().y - trail.front().y;
        const float closeDistance = std::sqrt(closeDx * closeDx + closeDy * closeDy);
        const float closureThreshold = std::max(UiF(config.closureMinimumDip),
            std::min(UiF(config.closureMaximumDip), totalLength * config.closureLengthRatio));
        if (closeDistance <= closureThreshold) {
            if (closeDistance > 0.5f) trail.push_back(trail.front());
            return trail;
        }

        // A natural loop often overshoots the start: the outgoing tail crosses the
        // incoming stroke, creating a real enclosed region even though the two loose
        // endpoints are far apart. In that case the crossing itself seals the region.
        // A plain upward swipe has no self-intersection, so it remains unambiguously
        // available to the temporary-group gesture.
        const auto cross = [](float ax, float ay, float bx, float by) noexcept {
            return ax * by - ay * bx;
        };
        const auto segmentIntersection = [&](std::size_t first, std::size_t second,
                                             D2D1_POINT_2F& point) noexcept -> bool {
            const D2D1_POINT_2F p = trail[first];
            const D2D1_POINT_2F p2 = trail[first + 1u];
            const D2D1_POINT_2F q = trail[second];
            const D2D1_POINT_2F q2 = trail[second + 1u];
            const float rx = p2.x - p.x;
            const float ry = p2.y - p.y;
            const float sx = q2.x - q.x;
            const float sy = q2.y - q.y;
            const float denominator = cross(rx, ry, sx, sy);
            if (std::fabs(denominator) < 1.0e-4f) return false;
            const float qpx = q.x - p.x;
            const float qpy = q.y - p.y;
            const float t = cross(qpx, qpy, sx, sy) / denominator;
            const float u = cross(qpx, qpy, rx, ry) / denominator;
            constexpr float kEndpointEpsilon = 0.015f;
            if (t <= kEndpointEpsilon || t >= 1.0f - kEndpointEpsilon ||
                u <= kEndpointEpsilon || u >= 1.0f - kEndpointEpsilon) return false;
            point = D2D1::Point2F(p.x + rx * t, p.y + ry * t);
            return true;
        };
        const auto areaOf = [](const std::vector<D2D1_POINT_2F>& polygon) noexcept {
            if (polygon.size() < 4u) return 0.0f;
            double area = 0.0;
            for (std::size_t i = 0u; i + 1u < polygon.size(); ++i) {
                area += static_cast<double>(polygon[i].x) * polygon[i + 1u].y -
                    static_cast<double>(polygon[i + 1u].x) * polygon[i].y;
            }
            return static_cast<float>(std::fabs(area) * 0.5);
        };

        // Allow only a small hand-drawn closure gap. The missing segment must be
        // short both absolutely and relative to the path, and the trail must turn
        // around a real interior. Large open lassos are deliberately rejected.
        const float spanX = maxX - minX;
        const float spanY = maxY - minY;
        const float minSpan = std::min(spanX, spanY);
        const float maxSpan = std::max(spanX, spanY);
        if (minSpan >= UiF(config.openMinimumSpanDip) &&
            maxSpan >= UiF(config.openMaximumSpanDip)) {
            float accumulatedTurn = 0.0f;
            for (std::size_t i = 1u; i + 1u < trail.size(); ++i) {
                const float ax = trail[i].x - trail[i - 1u].x;
                const float ay = trail[i].y - trail[i - 1u].y;
                const float bx = trail[i + 1u].x - trail[i].x;
                const float by = trail[i + 1u].y - trail[i].y;
                const float aLength = std::sqrt(ax * ax + ay * ay);
                const float bLength = std::sqrt(bx * bx + by * by);
                if (aLength < 0.5f || bLength < 0.5f) continue;
                const float cosine = std::clamp(
                    (ax * bx + ay * by) / (aLength * bLength), -1.0f, 1.0f);
                accumulatedTurn += std::acos(cosine);
            }

            std::vector<D2D1_POINT_2F> openRegion = trail;
            openRegion.push_back(trail.front());
            const float regionArea = areaOf(openRegion);
            const float boundingArea = std::max(1.0f, spanX * spanY);
            const float areaFill = regionArea / boundingArea;
            const float gapToTrail = closeDistance / std::max(1.0f, totalLength);
            const float minimumOpenArea = UiF(config.openMinimumAreaDip) *
                UiF(config.openMinimumAreaDip);
            const bool hasInterior = regionArea >= minimumOpenArea &&
                areaFill >= config.openMinimumAreaFill;
            const bool bendsAroundInterior =
                accumulatedTurn >= config.openMinimumAccumulatedTurnRadians;
            const bool gapIsPartOfShape =
                closeDistance <= UiF(config.openMaximumClosureDip) &&
                gapToTrail <= config.openMaximumGapToTrailRatio;
            if (hasInterior && bendsAroundInterior && gapIsPartOfShape) {
                return openRegion;
            }
        }

        std::vector<D2D1_POINT_2F> bestLoop;
        float bestArea = 0.0f;
        const float minimumLoopArea = UiF(config.selfIntersectionMinimumAreaDip) *
            UiF(config.selfIntersectionMinimumAreaDip);
        for (std::size_t first = 0u; first + 3u < trail.size(); ++first) {
            for (std::size_t second = first + 2u; second + 1u < trail.size(); ++second) {
                D2D1_POINT_2F hit{};
                if (!segmentIntersection(first, second, hit)) continue;
                std::vector<D2D1_POINT_2F> candidate;
                candidate.reserve(second - first + 3u);
                candidate.push_back(hit);
                for (std::size_t index = first + 1u; index <= second; ++index) {
                    candidate.push_back(trail[index]);
                }
                candidate.push_back(hit);
                const float area = areaOf(candidate);
                if (area >= minimumLoopArea && area > bestArea) {
                    bestArea = area;
                    bestLoop = std::move(candidate);
                }
            }
        }
        return bestLoop;
    }

    std::vector<fasticc::RedactPoint> GestureLoopToImagePoints(
        const std::vector<D2D1_POINT_2F>& loop) const {
        std::vector<fasticc::RedactPoint> points;
        if (!HasViewportImage() || loop.size() < 3u) return points;
        const D2D1_RECT_F destination = DestinationRect();
        const float width = std::max(1.0f, destination.right - destination.left);
        const float height = std::max(1.0f, destination.bottom - destination.top);
        points.reserve(loop.size());
        for (const auto& point : loop) {
            points.push_back(fasticc::RedactPoint{
                std::clamp((point.x - destination.left) / width, 0.0f, 1.0f),
                std::clamp((point.y - destination.top) / height, 0.0f, 1.0f)});
        }
        return points;
    }

    float RightLoopSelectionVeilOpacity() const noexcept {
        if (!rightLoopSelectionVeilActive_) return 0.0f;
        if (!rightLoopSelectionVeilFading_) return 0.50f;
        const ULONGLONG elapsed = UiMotionNowMs() - rightLoopSelectionVeilFadeStartedAt_;
        const float t = std::clamp(static_cast<float>(elapsed) /
            static_cast<float>(kRightLoopSelectionVeilFadeDurationMs), 0.0f, 1.0f);
        const float remain = 1.0f - t;
        return 0.50f * remain * remain;
    }

    void BeginRightLoopSelectionVeil(const std::vector<fasticc::RedactPoint>& points) {
        rightLoopSelectionVeilPoints_ = points;
        rightLoopSelectionVeilActive_ = points.size() >= 3u;
        rightLoopSelectionVeilFading_ = false;
        rightLoopSelectionVeilFadeStartedAt_ = 0u;
        if (rightLoopSelectionVeilActive_) InvalidateImageViewport();
    }

    void ClearRightLoopSelectionVeil(bool invalidate = true) {
        const bool hadVeil = rightLoopSelectionVeilActive_;
        rightLoopSelectionVeilActive_ = false;
        rightLoopSelectionVeilFading_ = false;
        rightLoopSelectionVeilFadeStartedAt_ = 0u;
        rightLoopSelectionVeilPoints_.clear();
        if (invalidate && hadVeil && hwnd_) InvalidateImageViewport();
        RefreshUiFeedbackTicker();
    }

    void FadeOutRightLoopSelectionVeil() {
        if (!rightLoopSelectionVeilActive_) return;
        if (shuttingDown_.load(std::memory_order_acquire)) {
            ClearRightLoopSelectionVeil(false);
            return;
        }
        if (!settings_.uiAnimations || !WindowCanAnimateUiFeedback()) {
            ClearRightLoopSelectionVeil(true);
            return;
        }
        if (!rightLoopSelectionVeilFading_) {
            rightLoopSelectionVeilFading_ = true;
            rightLoopSelectionVeilFadeStartedAt_ = UiMotionNowMs();
        }
        RefreshUiFeedbackTicker();
        InvalidateImageViewport();
    }

    void AdvanceRightLoopSelectionVeil() {
        if (!rightLoopSelectionVeilActive_ || !rightLoopSelectionVeilFading_) return;
        if (UiMotionNowMs() - rightLoopSelectionVeilFadeStartedAt_ >=
            kRightLoopSelectionVeilFadeDurationMs) {
            ClearRightLoopSelectionVeil(true);
            return;
        }
        InvalidateImageViewport();
    }

    void DrawRightLoopSelectionVeil(ID2D1RenderTarget* paintTarget) {
        if (!rightLoopSelectionVeilActive_ || rightLoopSelectionVeilPoints_.size() < 3u ||
            !paintTarget || !d2dFactory_ || !HasViewportImage()) return;
        const float opacity = RightLoopSelectionVeilOpacity();
        if (opacity <= 0.001f) return;
        const D2D1_RECT_F destination = DestinationRect();
        const float width = destination.right - destination.left;
        const float height = destination.bottom - destination.top;
        if (width <= 1.0f || height <= 1.0f) return;

        ID2D1PathGeometry* geometry = nullptr;
        if (FAILED(d2dFactory_->CreatePathGeometry(&geometry)) || !geometry) return;
        ID2D1GeometrySink* sink = nullptr;
        if (FAILED(geometry->Open(&sink)) || !sink) {
            SafeRelease(geometry);
            return;
        }
        sink->SetFillMode(D2D1_FILL_MODE_ALTERNATE);
        sink->BeginFigure(D2D1::Point2F(destination.left, destination.top), D2D1_FIGURE_BEGIN_FILLED);
        sink->AddLine(D2D1::Point2F(destination.right, destination.top));
        sink->AddLine(D2D1::Point2F(destination.right, destination.bottom));
        sink->AddLine(D2D1::Point2F(destination.left, destination.bottom));
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);

        const auto toClientPoint = [&](const fasticc::RedactPoint& p) {
            return D2D1::Point2F(
                destination.left + std::clamp(p.u, 0.0f, 1.0f) * width,
                destination.top + std::clamp(p.v, 0.0f, 1.0f) * height);
        };
        sink->BeginFigure(toClientPoint(rightLoopSelectionVeilPoints_.front()), D2D1_FIGURE_BEGIN_FILLED);
        for (std::size_t index = 1u; index < rightLoopSelectionVeilPoints_.size(); ++index) {
            sink->AddLine(toClientPoint(rightLoopSelectionVeilPoints_[index]));
        }
        sink->EndFigure(D2D1_FIGURE_END_CLOSED);
        sink->Close();
        SafeRelease(sink);

        ID2D1SolidColorBrush* veil = GestureVisualBrush(paintTarget,
            D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f), opacity);
        if (veil) paintTarget->FillGeometry(geometry, veil);
        SafeRelease(veil);
        SafeRelease(geometry);
    }

    void ShowClosedGestureActionPopup(int clientX, int clientY,
        std::vector<fasticc::RedactPoint> points) {
        if (points.size() < 3u) return;
        POINT screen{clientX, clientY};
        ClientToScreen(hwnd_, &screen);
        std::vector<ContextPopupItem> items;
        items.reserve(2u);
        const bool hdrBrowse = CurrentHdrBrowse2D();
        items.push_back(ContextPopupItem{kGestureLoopOcr, L"文字识别",
            !hdrBrowse || OperationAvailable(kOperationOcr), false});
        items.push_back(ContextPopupItem{kGestureLoopQuickRedact, L"快速打码", !hdrBrowse, false});
        // ShowRoundedContextPopup first closes any previous popup. Only after that
        // succeeds do we arm this gesture's points and outside-region veil.
        ShowRoundedContextPopup(std::move(items), screen.x, screen.y);
        if (!contextPopupWindow_) return;
        pendingRightLoopPoints_ = points;
        pendingRightLoopGeneration_ = imageLoad_.CurrentGeneration();
        contextPopupGestureLoopMode_ = true;
        BeginRightLoopSelectionVeil(points);
    }

    bool RightCompareGestureDirectionMatches(int x, int y) const {
        if (!CanStartBrowseCompare()) return false;
        const int dx = x - temporaryGroupRightStart_.x;
        const int dy = y - temporaryGroupRightStart_.y;
        const int deadZone = Ui(kRightLoopRecognition.contextMenuSlopDip);
        if (dx <= deadZone) return false;
        return dx >= static_cast<int>(std::lround(std::abs(dy) * 1.35));
    }

    bool RightCompareGestureCommitReady(int x, int y) const {
        if (!RightCompareGestureDirectionMatches(x, y)) return false;
        const RECT viewport = ImageViewportRect();
        const int width = std::max<LONG>(1, viewport.right - viewport.left);
        const int threshold = std::max(Ui(77), static_cast<int>(std::lround(width * 0.32)));
        return x - temporaryGroupRightStart_.x >= threshold;
    }

    void CancelRightCompareCandidatePreparation() {
        ++rightCompareCandidateGeneration_;
        rightCompareCandidatePending_ = false;
        rightCompareCandidateReady_ = false;
        rightCompareCandidateSource_.clear();
        rightComparePreparedCandidate_.reset();
    }

    void PrepareRightCompareCandidateAsync(const std::wstring& requestedSource = {}) {
        const std::wstring source = requestedSource.empty() ? CurrentSourcePath() : requestedSource;
        if (source.empty()) {
            CancelRightCompareCandidatePreparation();
            return;
        }
        if (SamePath(rightCompareCandidateSource_, source) &&
            (rightCompareCandidatePending_ || rightCompareCandidateReady_)) {
            return;
        }

        if (!ArmOwnerCompletionTimer()) return;
        const std::uint64_t generation = ++rightCompareCandidateGeneration_;
        rightCompareCandidateSource_ = source;
        rightCompareCandidatePending_ = true;
        rightCompareCandidateReady_ = false;
        rightComparePreparedCandidate_.reset();
        const bool folderScanWasPending = folderBrowse_.FolderScanPending();
        try {
            (void)fasticc::GlobalThreadPool().Submit(
                [this, generation, source, files = files_, folderScanWasPending]() {
                    try {
                        auto result = std::make_unique<RightCompareCandidateAsyncResult>();
                        result->generation = generation;
                        result->sourcePath = source;
                        result->folderScanWasPending = folderScanWasPending;
                        result->candidate = FindPrefixCompareCandidateInSnapshot(source, files);
                        if (shuttingDown_.load() || generation != rightCompareCandidateGeneration_.load()) return;
                        const auto publication = rightCompareCandidateMailbox_.PublishRetained(std::move(result),
                            [this](std::uintptr_t id) {
                                return !(ControlledGuiValidationMode() &&
                                    GetEnvironmentVariableW(L"QIEWER_TEST_FAIL_COMPARE_LOAD_POST", nullptr, 0u)) &&
                                    hwnd_ && PostMessageW(
                                    hwnd_, kMessageRightCompareCandidateReady, 0, static_cast<LPARAM>(id));
                            });
                        if (publication.id != 0u) return;
                    } catch (...) {}
                    auto recorded = rightCompareCandidateTerminal_.load(std::memory_order_acquire);
                    while (recorded < generation && !rightCompareCandidateTerminal_.compare_exchange_weak(
                            recorded, generation, std::memory_order_acq_rel)) {}
                },
                fasticc::TaskPriority::Normal);
        } catch (...) {
            if (rightCompareCandidateGeneration_ == generation) {
                rightCompareCandidatePending_ = false;
            }
        }
    }

    void ApplyPreparedRightCompareCandidateIfPossible(const std::wstring& originalPath) {
        if (originalPath.empty() || !rightCompareCandidateReady_ ||
            !SamePath(rightCompareCandidateSource_, originalPath)) {
            return;
        }
        const CompareRole role = CompareRole::Compare1;
        const std::size_t roleIndex = CompareRoleIndex(role);
        const bool roleOccupied = compareSession_.PaneBitmap()[roleIndex] != nullptr ||
            compareSession_.PaneImage()[roleIndex] != nullptr || !compareSession_.PanePath()[roleIndex].empty() ||
            compareSession_.PendingSourceByRole()[roleIndex].has_value();
        if (roleOccupied) return;
        if (rightComparePreparedCandidate_) {
            ActivatePrefixCompareRule(originalPath);
            StartCompareLoadForRole(
                FileImageLoadSource(*rightComparePreparedCandidate_), role,
                CompareLoadReason::ManualOpen);
            compareSession_.SetActivePane(std::max(0, ComparePaneForRole(role)));
        } else if (folderBrowse_.FolderScanPending() && SamePath(folderBrowse_.PendingFolderPath(), originalPath)) {
            compareSession_.MarkPendingPrefixAfterFolderScan();
        }
    }

    void HandleRightCompareCandidateReady(RightCompareCandidateAsyncResult* rawResult) {
        std::unique_ptr<RightCompareCandidateAsyncResult> result(rawResult);
        if (!result || result->generation != rightCompareCandidateGeneration_ ||
            !SamePath(result->sourcePath, rightCompareCandidateSource_)) {
            return;
        }
        rightCompareCandidatePending_ = false;
        rightCompareCandidateReady_ = true;
        rightComparePreparedCandidate_ = result->candidate;

        if (workspaceMode_ != WorkspaceMode::Compare) return;
        const std::wstring originalPath =
            compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)];
        if (originalPath.empty() || !SamePath(originalPath, result->sourcePath)) return;

        // If the gesture started while the initial folder scan was still running
        // but that scan finished before this worker, rescan the now-complete
        // in-memory file list off-thread. This preserves family auto-pairing
        // without ever blocking the release/animation path.
        if (!result->candidate && result->folderScanWasPending && !folderBrowse_.FolderScanPending()) {
            rightCompareCandidateReady_ = false;
            PrepareRightCompareCandidateAsync(originalPath);
            return;
        }
        ApplyPreparedRightCompareCandidateIfPossible(originalPath);
    }

    void HandleRightCompareCandidateTerminal(std::uint64_t generation) {
        if (generation != rightCompareCandidateGeneration_) return;
        rightCompareCandidatePending_ = false;
        rightCompareCandidateReady_ = false;
        rightComparePreparedCandidate_.reset();
    }

    void SetRightCompareGesturePreview(bool active) {
        if (active == edgeCompareGestureTracking_) return;
        edgeCompareGestureTracking_ = active;
        if (active) PrepareRightCompareCandidateAsync();
        else CancelRightCompareCandidatePreparation();
        // EdgeCompareOriginalTargetRect() asks EdgeCompareSideRect() for the
        // non-incoming half.  For a right-edge preview that is the left half,
        // which matches CompareRole::Original's final pane.  Using Left here
        // first pushed the original right, then Compare entry pulled it left.
        SetEdgeComparePreviewZone(active ? EdgeCompareDropZone::Right : EdgeCompareDropZone::None);
    }

    void UpdateRightMouseGestureDecision(int x, int y) {
        if (!temporaryGroupRightTracking_) return;
        const int dx = x - temporaryGroupRightStart_.x;
        const int dy = y - temporaryGroupRightStart_.y;
        const int distance = std::max(std::abs(dx), std::abs(dy));
        const bool normal = workspaceMode_ == WorkspaceMode::Normal;
        const bool crossedDragThreshold = normal
            ? distance > Ui(kRightLoopRecognition.contextMenuSlopDip)
            : distance >= Ui(kRightLoopRecognition.swipeDeadZoneDip);
        // Once a drag starts, returning to the starting point must not open a menu.
        temporaryGroupRightDragStarted_ |= crossedDragThreshold;

        RightMouseGestureCandidate candidate = RightMouseGestureCandidate::ContextMenu;
        if (workspaceMode_ == WorkspaceMode::Normal && temporaryGroupGestureTrail_.size() >= 4u &&
            !ExtractClosedGestureLoop(temporaryGroupGestureTrail_).empty()) {
            // Region intent always wins over a directional swipe.
            candidate = (temporaryGroupGestureBitmap_ || CurrentHdrBrowse2D())
                ? RightMouseGestureCandidate::RegionAction : RightMouseGestureCandidate::Cancel;
        } else if (workspaceMode_ == WorkspaceMode::Normal && RightCompareGestureDirectionMatches(x, y)) {
            // Single-image right-drag to the right previews the exact same split
            // motion used by edge file-drop. Commit remains release-gated at 32%.
            candidate = RightMouseGestureCandidate::EnterCompare;
        } else if (workspaceMode_ == WorkspaceMode::Compare) {
            const int startPane = ComparePaneAtPoint(temporaryGroupRightStart_.x, temporaryGroupRightStart_.y);
            const int hoverPane = ComparePaneAtPoint(x, y);
            bool emptyTarget = false;
            if (startPane >= 0 && hoverPane >= 0 && hoverPane != startPane) {
                const CompareRole hoverRole = CompareRoleAtPane(hoverPane);
                const std::size_t hoverIndex = CompareRoleIndex(hoverRole);
                emptyTarget = compareSession_.PaneBitmap()[hoverIndex] == nullptr &&
                    compareSession_.PaneImage()[hoverIndex] == nullptr &&
                    compareSession_.PanePath()[hoverIndex].empty() &&
                    !compareSession_.PendingSourceByRole()[hoverIndex].has_value();
            }
            if (emptyTarget) {
                candidate = RightMouseGestureCandidate::CompareFill;
            }
        }
        if (candidate == RightMouseGestureCandidate::ContextMenu) {
            if (dy <= -Ui(kRightLoopRecognition.swipeActivationDip) &&
                -dy >= static_cast<int>(std::lround(std::abs(dx) * 0.75)) &&
                !CurrentFileUsesStandaloneViewer()) {
                candidate = RightMouseGestureCandidate::AddTemporaryGroup;
            } else if (temporaryGroupRightDragStarted_) {
                candidate = RightMouseGestureCandidate::Cancel;
            }
        }

        temporaryGroupPointer_ = POINT{x, y};
        const bool compareGesture = candidate == RightMouseGestureCandidate::EnterCompare;
        if (compareGesture != edgeCompareGestureTracking_) {
            SetRightCompareGesturePreview(compareGesture);
        }
        if (candidate != temporaryGroupGestureCandidate_) {
            temporaryGroupGestureCandidate_ = candidate;
            if (settings_.showGestureResultHint) InvalidateImageViewport();
        } else if (compareGesture && settings_.showGestureResultHint) {
            // The label changes from “continue dragging” to “release” at the commit threshold.
            InvalidateImageViewport();
        }
    }

    bool TemporaryGroupGestureSourceAtPoint(
        int x,
        int y,
        std::wstring& path,
        D2D1_RECT_F& sourceRect,
        ID2D1Bitmap*& sourceBitmap) const {
        path.clear();
        sourceRect = D2D1::RectF();
        sourceBitmap = nullptr;
        if (!TemporaryGroupWorkspaceVisible() || shuttingDown_.load() || ocrBusy_ || ocrOverlay_.IsVisible() ||
            compression_.busy || imageLoad_.IsForegroundActive() ||
            panning_ || compareSession_.Panning() ||
            IsCropMode() || IsChromaMode() || IsSequenceWorkspace() || SequenceActive()) return false;
        if (TemporaryGroupPanelContainsPoint(x, y)) return false;
        if (workspaceMode_ == WorkspaceMode::Normal) {
            if (advancedPreviewHost_.Browse2DActive()) {
                const RECT viewport = ImageCanvasRect();
                const POINT point{x, y};
                RECT image{};
                if (!CurrentStaticPreview2D() || ToolbarPanelContainsPoint(x, y) || !PtInRect(&viewport, point) ||
                    !advancedPreviewHost_.Browse2DImageBounds(image) || !PtInRect(&image, point)) return false;
                path = FullPath(CurrentSourcePath());
                sourceRect = D2D1::RectF(static_cast<float>(image.left), static_cast<float>(image.top),
                    static_cast<float>(image.right), static_cast<float>(image.bottom));
                return !path.empty();
            }
            if (!currentImage_ || !bitmap_) return false;
            const D2D1_RECT_F destination = DestinationRect();
            if (!IsPointInsideRect(destination, static_cast<float>(x), static_cast<float>(y))) return false;
            path = FullPath(CurrentSourcePath());
            // A clipboard-only image has no path, but it is still a valid source
            // for the closed-loop OCR/quick-redact gesture. Up-swipe pinning stays
            // file-only and is rejected later when no path exists.
            sourceRect = destination;
            sourceBitmap = bitmap_;
            return true;
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            const int pane = ComparePaneAtPoint(x, y);
            if (pane < 0 || pane >= ComparePaneCount()) return false;
            const std::size_t index = CompareStorageIndexForPane(pane);
            const auto& image = compareSession_.PaneImage()[index];
            if (!image || !compareSession_.PaneBitmap()[index]) return false;
            const auto rects = ComparePaneRects();
            const D2D1_RECT_F paneRect = rects[static_cast<std::size_t>(pane)];
            const D2D1_RECT_F destination = ComparePaneDestination(*image, paneRect, pane);
            sourceRect = destination;
            if (!IsPointInsideRect(sourceRect, static_cast<float>(x), static_cast<float>(y))) return false;
            path = FullPath(compareSession_.PanePath()[index]);
            if (path.empty()) return false;
            sourceBitmap = compareSession_.PaneBitmap()[index];
            return true;
        }
        return false;
    }

    void ResetTemporaryGroupPointerState(bool releaseCapture) {
        previewGestureOverlay_.reset();
        const bool invalidatePreviewHint = temporaryGroupRightTracking_ &&
            advancedPreviewHost_.Browse2DActive() && settings_.showGestureResultHint;
        if (edgeCompareGestureTracking_) SetRightCompareGesturePreview(false);
        temporaryGroupRightTracking_ = false;
        temporaryGroupRightDragStarted_ = false;
        temporaryGroupGestureCandidate_ = RightMouseGestureCandidate::ContextMenu;
        InvalidateOverlayRect(gestureHintPaintRect_);
        temporaryGroupRightStart_ = POINT{};
        temporaryGroupPointer_ = POINT{};
        temporaryGroupGesturePath_.clear();
        temporaryGroupGestureSourceRect_ = D2D1::RectF();
        if (temporaryGroupGestureBitmap_) SafeRelease(temporaryGroupGestureBitmap_);
        if (!temporaryGroupGestureTrail_.empty()) {
            InvalidateGestureTrailBounds(temporaryGroupGestureTrail_);
            temporaryGroupGestureTrail_.clear();
        }
        if (compareDropFeedbackPane_ >= 0) compareDropFeedbackPane_ = -1;
        temporaryGroupRightPressedIndex_.reset();
        temporaryGroupRightPanelConsumed_ = false;
        temporaryGroupPressedIndex_.reset();
        temporaryGroupPressedControl_ = TemporaryGroupControl::None;
        temporaryGroupDragging_ = false;
        temporaryGroupPressMoved_ = false;
        temporaryGroupDropPane_ = -1;
        if (releaseCapture && GetCapture() == hwnd_) ReleaseCapture();
        if (invalidatePreviewHint) InvalidateImageViewport();
    }

    bool AddPathToTemporaryGroup(
        const std::wstring& requestedPath,
        const D2D1_RECT_F& sourceRect,
        ID2D1Bitmap* sourceBitmap) {
        const std::wstring path = FullPath(requestedPath);
        if (path.empty() || BrowseContentKindForPath(path) != BrowseContentKind::Image2D) return false;
        enum class AddResult { Added, Existing, Full };
        AddResult result = AddResult::Added;
        if (!MutateTemporaryGroup([&](fasticc::TemporaryGroupState& state) {
                const auto found = std::find_if(
                    state.paths.begin(), state.paths.end(),
                    [&](const std::wstring& candidate) { return SamePath(candidate, path); });
                if (found != state.paths.end()) {
                    result = AddResult::Existing;
                } else if (state.paths.size() >= fasticc::kTemporaryGroupMaximumItems) {
                    result = AddResult::Full;
                } else {
                    state.paths.push_back(path);
                    result = AddResult::Added;
                }
                state.open = true;
                state.collapsed = false;
            })) return false;

        if (result == AddResult::Full) {
            ShowToast(L"选片篮已满（最多 12 张）");
            return true;
        }
        const auto found = std::find_if(
            temporaryGroupRuntime_.State().paths.begin(), temporaryGroupRuntime_.State().paths.end(),
            [&](const std::wstring& candidate) { return SamePath(candidate, path); });
        if (result == AddResult::Added && found != temporaryGroupRuntime_.State().paths.end()) {
            MarkTemporaryGroupThumbnailCacheDirty(path);
            QueueTemporaryGroupThumbnailCacheWrite(path);
            const std::size_t index = static_cast<std::size_t>(
                std::distance(temporaryGroupRuntime_.State().paths.begin(), found));
            // Newly pinned content must remain visible when the strip is narrower
            // than the full 12-item group.
            temporaryGroupWindowStart_ = index;
            const TemporaryGroupLayout layout = BuildTemporaryGroupLayout();
            if (index >= layout.firstIndex &&
                index < layout.firstIndex + layout.cells.size()) {
                StartTemporaryGroupAnimation(
                    sourceRect, layout.cells[index - layout.firstIndex], sourceBitmap, path);
            }
        }
        if (result == AddResult::Existing) ShowToast(L"图片已在选片篮");
        return true;
    }

    void StopTemporaryGroupGapAnimation() {
        temporaryGroupGapAnimationActive_ = false;
        temporaryGroupGapAnimationStartedAt_ = 0u;
        temporaryGroupGapLastInvalidateAt_ = 0u;
        temporaryGroupGapAnimationFrom_.clear();
        temporaryGroupGapDeletedPath_.clear();
        temporaryGroupGapDeletedRect_ = D2D1::RectF();
        temporaryGroupGapOldPanel_ = D2D1::RectF();
        temporaryGroupGapOldCloseButton_ = D2D1::RectF();
        temporaryGroupGapOldExportButton_ = D2D1::RectF();
        temporaryGroupGapOldCollapseButton_ = D2D1::RectF();
        SafeRelease(temporaryGroupGapDeletedBitmap_);
        RefreshUiFeedbackTicker();
    }

    float TemporaryGroupGapRawProgress() const noexcept {
        if (!temporaryGroupGapAnimationActive_ || temporaryGroupGapAnimationStartedAt_ == 0u) return 1.0f;
        const ULONGLONG elapsed = UiMotionNowMs() - temporaryGroupGapAnimationStartedAt_;
        return std::clamp(static_cast<float>(elapsed) /
            static_cast<float>(kTemporaryGroupGapAnimationDurationMs), 0.0f, 1.0f);
    }

    float TemporaryGroupGapAnimationProgress() const noexcept {
        // Two-stage unpin: first let the removed thumbnail disappear, then close
        // the gap. Moving the layout while the old image was still opaque made it
        // look as if the left thumbnail was being chopped off by the panel.
        const float raw = TemporaryGroupGapRawProgress();
        constexpr float kFadePhase = 0.42f;
        if (raw <= kFadePhase) return 0.0f;
        return EaseOutCubic((raw - kFadePhase) / (1.0f - kFadePhase));
    }

    float TemporaryGroupGapDeletedOpacity() const noexcept {
        const float raw = TemporaryGroupGapRawProgress();
        constexpr float kFadePhase = 0.42f;
        const float fade = EaseOutCubic(std::clamp(raw / kFadePhase, 0.0f, 1.0f));
        return 1.0f - fade;
    }

    void CaptureTemporaryGroupGapAnimationBeforeRemove(const std::wstring& deletingPath) {
        StopTemporaryGroupGapAnimation();
        if (deletingPath.empty() || temporaryGroupRuntime_.State().collapsed || temporaryGroupRuntime_.State().paths.empty()) return;
        const TemporaryGroupLayout layout = BuildTemporaryGroupLayout();
        temporaryGroupGapOldPanel_ = layout.panel;
        temporaryGroupGapOldCloseButton_ = layout.closeButton;
        temporaryGroupGapOldExportButton_ = layout.exportButton;
        temporaryGroupGapOldCollapseButton_ = layout.collapseButton;
        temporaryGroupGapAnimationFrom_.reserve(layout.cells.size());
        for (std::size_t slot = 0; slot < layout.cells.size(); ++slot) {
            const std::size_t index = layout.firstIndex + slot;
            if (index >= temporaryGroupRuntime_.State().paths.size()) break;
            const std::wstring& path = temporaryGroupRuntime_.State().paths[index];
            temporaryGroupGapAnimationFrom_.push_back(LayoutMotionEntry{path, layout.cells[slot]});
            if (SamePath(path, deletingPath)) {
                temporaryGroupGapDeletedPath_ = path;
                temporaryGroupGapDeletedRect_ = layout.cells[slot];
                if (ID2D1Bitmap* thumb = TemporaryGroupReadyBitmapForPath(path)) {
                    thumb->AddRef();
                    temporaryGroupGapDeletedBitmap_ = thumb;
                }
            }
        }
    }

    void StartTemporaryGroupGapAnimationAfterRemove() {
        if (!settings_.uiAnimations) {
            StopTemporaryGroupGapAnimation();
            InvalidateTemporaryGroupVisuals();
            return;
        }
        if (temporaryGroupGapAnimationFrom_.empty()) return;
        const TemporaryGroupLayout layout = BuildTemporaryGroupLayout();
        std::vector<LayoutMotionEntry> moving;
        moving.reserve(temporaryGroupGapAnimationFrom_.size());
        bool resourcesReady = true;
        for (std::size_t slot = 0; slot < layout.cells.size(); ++slot) {
            const std::size_t index = layout.firstIndex + slot;
            if (index >= temporaryGroupRuntime_.State().paths.size()) break;
            const std::wstring& path = temporaryGroupRuntime_.State().paths[index];
            const auto old = std::find_if(temporaryGroupGapAnimationFrom_.begin(),
                temporaryGroupGapAnimationFrom_.end(), [&](const LayoutMotionEntry& entry) {
                    return SamePath(entry.path, path);
                });
            if (old == temporaryGroupGapAnimationFrom_.end()) continue;
            const D2D1_RECT_F& to = layout.cells[slot];
            const float delta = std::fabs(old->from.left - to.left) + std::fabs(old->from.top - to.top);
            if (delta <= UiF(0.5f)) continue;
            if (!TemporaryGroupBitmapAlreadyReady(path)) {
                resourcesReady = false;
                break;
            }
            moving.push_back(*old);
        }
        const bool deletedWasVisible = temporaryGroupGapDeletedRect_.right > temporaryGroupGapDeletedRect_.left;
        if (!resourcesReady || moving.empty() || (deletedWasVisible && !temporaryGroupGapDeletedBitmap_)) {
            StopTemporaryGroupGapAnimation();
            InvalidateTemporaryGroupVisuals();
            return;
        }
        temporaryGroupGapAnimationFrom_ = std::move(moving);
        temporaryGroupGapAnimationStartedAt_ = UiMotionNowMs();
        temporaryGroupGapLastInvalidateAt_ = 0u;
        temporaryGroupGapAnimationActive_ = true;
        RefreshUiFeedbackTicker();
        InvalidateTemporaryGroupGapVisuals();
    }

    D2D1_RECT_F TemporaryGroupGapAnimatedRect(
        const std::wstring& path, const D2D1_RECT_F& finalRect) const {
        if (!temporaryGroupGapAnimationActive_) return finalRect;
        const auto found = std::find_if(
            temporaryGroupGapAnimationFrom_.begin(), temporaryGroupGapAnimationFrom_.end(),
            [&](const LayoutMotionEntry& entry) { return SamePath(entry.path, path); });
        if (found == temporaryGroupGapAnimationFrom_.end()) return finalRect;
        return LerpRect(found->from, finalRect, TemporaryGroupGapAnimationProgress());
    }

    void DrawTemporaryGroupGapDeletedGhost() {
        if (!renderTarget_ || !temporaryGroupGapAnimationActive_ || !temporaryGroupGapDeletedBitmap_ ||
            temporaryGroupGapDeletedRect_.right <= temporaryGroupGapDeletedRect_.left) return;
        const float opacity = TemporaryGroupGapDeletedOpacity();
        if (opacity <= 0.001f) return;
        const float fadeProgress = 1.0f - opacity;
        const float scale = 1.0f - 0.035f * fadeProgress;
        const float cx = (temporaryGroupGapDeletedRect_.left + temporaryGroupGapDeletedRect_.right) * 0.5f;
        const float cy = (temporaryGroupGapDeletedRect_.top + temporaryGroupGapDeletedRect_.bottom) * 0.5f;
        const float halfW = (temporaryGroupGapDeletedRect_.right - temporaryGroupGapDeletedRect_.left) * 0.5f * scale;
        const float halfH = (temporaryGroupGapDeletedRect_.bottom - temporaryGroupGapDeletedRect_.top) * 0.5f * scale;
        DrawBitmapScaled(
            temporaryGroupGapDeletedBitmap_,
            D2D1::RectF(cx - halfW, cy - halfH, cx + halfW, cy + halfH),
            opacity, D2D1_INTERPOLATION_MODE_LINEAR);
    }

    void RemoveTemporaryGroupItem(std::size_t index) {
        if (index >= temporaryGroupRuntime_.State().paths.size()) return;
        const std::wstring path = temporaryGroupRuntime_.State().paths[index];
        CaptureTemporaryGroupGapAnimationBeforeRemove(path);
        if (MutateTemporaryGroup([&](fasticc::TemporaryGroupState& state) {
                const auto found = std::find_if(
                    state.paths.begin(), state.paths.end(),
                    [&](const std::wstring& candidate) { return SamePath(candidate, path); });
                if (found != state.paths.end()) state.paths.erase(found);
                if (state.paths.empty()) {
                    state.open = false;
                    state.collapsed = false;
                }
            })) {
            DropTemporaryGroupFallback(path);
            RemoveTemporaryGroupThumbnailCacheDirty(path);
            fasticc::RemoveTemporaryGroupThumbnailCache(path);
            if (temporaryGroupRuntime_.State().paths.empty()) {
                StopTemporaryGroupGapAnimation();
                InvalidateTemporaryGroupVisuals();
            } else {
                StartTemporaryGroupGapAnimationAfterRemove();
            }
            ShowToast(L"已取消固定");
        } else {
            StopTemporaryGroupGapAnimation();
        }
    }

    void ShowTemporaryGroupItemContextMenu(std::size_t index, int clientX, int clientY) {
        if (index >= temporaryGroupRuntime_.State().paths.size()) return;
        temporaryGroupContextPath_ = temporaryGroupRuntime_.State().paths[index];
        POINT screen{clientX, clientY};
        ClientToScreen(hwnd_, &screen);
        std::vector<ContextPopupItem> items;
        items.push_back({kContextTemporaryGroupUnpin, L"取消固定", true, false});
        items.push_back({kContextTemporaryGroupCollage, L"拼合选片篮图片",
            temporaryGroupRuntime_.State().paths.size() >= 2u, false});
        ShowRoundedContextPopup(std::move(items), screen.x, screen.y);
    }

    void RemoveTemporaryGroupContextItem() {
        if (temporaryGroupContextPath_.empty()) return;
        const std::wstring path = temporaryGroupContextPath_;
        temporaryGroupContextPath_.clear();
        const auto found = std::find_if(
            temporaryGroupRuntime_.State().paths.begin(), temporaryGroupRuntime_.State().paths.end(),
            [&](const std::wstring& candidate) { return SamePath(candidate, path); });
        if (found == temporaryGroupRuntime_.State().paths.end()) return;
        RemoveTemporaryGroupItem(static_cast<std::size_t>(
            std::distance(temporaryGroupRuntime_.State().paths.begin(), found)));
    }

    void CloseTemporaryGroup() {
        if (!temporaryGroupRuntime_.State().open) return;
        if (!temporaryGroupRuntime_.State().paths.empty()) {
            const std::wstring message =
                L"清空选片篮不会删除任何原文件。\n\n是否继续？";
            if (ShowCenteredMessageBox(
                    hwnd_, message.c_str(), L"Qiewer", MB_YESNO | MB_ICONWARNING) != IDYES) return;
        }
        StopTemporaryGroupAnimation();
        StopTemporaryGroupGapAnimation();
        if (MutateTemporaryGroup([](fasticc::TemporaryGroupState& state) {
                state.paths.clear();
                state.open = false;
                state.collapsed = false;
            })) {
            temporaryGroupRuntime_.ClearThumbnailCacheDirty();
            for (auto& item : temporaryGroupFallbackBitmaps_) SafeRelease(item.second);
            temporaryGroupFallbackBitmaps_.clear();
            temporaryGroupRuntime_.ClearFallbackImages();
            temporaryGroupRuntime_.ClearSourceFingerprints();
            fasticc::ClearTemporaryGroupThumbnailCache();
        }
    }

    void SetTemporaryGroupCollapsed(bool collapsed) {
        MutateTemporaryGroup([collapsed](fasticc::TemporaryGroupState& state) {
            state.open = true;
            state.collapsed = collapsed;
        });
    }

    bool PickTemporaryGroupExportFolder(std::wstring& folder) {
        folder.clear();
        IFileOpenDialog* dialog = nullptr;
        HRESULT hr = CoCreateInstance(
            CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
        if (FAILED(hr) || !dialog) return false;
        DWORD options = 0u;
        if (SUCCEEDED(dialog->GetOptions(&options))) {
            dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        }
        dialog->SetTitle(L"导出选片篮");
        hr = dialog->Show(hwnd_);
        if (SUCCEEDED(hr)) {
            IShellItem* item = nullptr;
            if (SUCCEEDED(dialog->GetResult(&item)) && item) {
                PWSTR path = nullptr;
                if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                    folder = path;
                    CoTaskMemFree(path);
                }
                item->Release();
            }
        }
        dialog->Release();
        return !folder.empty();
    }

    static std::wstring UniqueTemporaryGroupExportPath(
        const std::wstring& destinationFolder,
        const std::wstring& sourcePath) {
        const std::filesystem::path source(sourcePath);
        const std::filesystem::path folder(destinationFolder);
        std::filesystem::path candidate = folder / source.filename();
        if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) return candidate.wstring();
        const std::wstring stem = source.stem().wstring();
        const std::wstring extension = source.extension().wstring();
        for (unsigned int suffix = 1u; suffix < 100000u; ++suffix) {
            candidate = folder / (stem + L"_" + std::to_wstring(suffix) + extension);
            if (GetFileAttributesW(candidate.c_str()) == INVALID_FILE_ATTRIBUTES) return candidate.wstring();
        }
        return {};
    }

    void StartTemporaryGroupExport() {
        if (temporaryGroupExportBusy_) {
            ShowToast(L"选片篮正在导出");
            return;
        }
        if (temporaryGroupRuntime_.State().paths.empty()) {
            ShowToast(L"选片篮暂无图片");
            return;
        }
        std::wstring destination;
        if (!PickTemporaryGroupExportFolder(destination)) return;
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动选片篮导出结果通知", fasticc::UiToastKind::WarningOrError);
            return;
        }
        const std::vector<std::wstring> paths = temporaryGroupRuntime_.State().paths;
        ReapAuxiliaryThreads();
        temporaryGroupExportBusy_ = true;
        ShowToast(L"正在导出 " + std::to_wstring(paths.size()) + L" 张…");
        try {
            auxiliaryThreads_.emplace_back([this, destination, paths]() {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Background);
                auto result = std::make_unique<TemporaryGroupExportAsyncResult>();
                result->requested = paths.size();
                result->destination = destination;
                for (const std::wstring& source : paths) {
                    if (shuttingDown_.load()) break;
                    const DWORD attributes = GetFileAttributesW(source.c_str());
                    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
                        ++result->failed;
                        continue;
                    }
                    const std::wstring target = UniqueTemporaryGroupExportPath(destination, source);
                    if (target.empty()) {
                        ++result->failed;
                        continue;
                    }
                    if (!fasticc::CopyTemporaryGroupFileCancelable(source, target, shuttingDown_)) {
                        if (shuttingDown_.load(std::memory_order_acquire)) break;
                        ++result->failed;
                    } else {
                        ++result->exported;
                    }
                }
                result->cancelled = result->requested - result->exported - result->failed;
                const auto publication = temporaryGroupExportMailbox_.PublishRetained(std::move(result),
                    [this](std::uintptr_t id) {
                        return PostMessageW(hwnd_, kMessageTemporaryGroupExportReady, 0,
                            static_cast<LPARAM>(id)) != FALSE;
                    });
                if (publication.id == 0u)
                    temporaryGroupExportTerminalFailure_.store(true, std::memory_order_release);
            });
        } catch (...) {
            temporaryGroupExportBusy_ = false;
            ShowToast(L"无法启动选片篮导出", fasticc::UiToastKind::WarningOrError);
        }
    }

    void HandleTemporaryGroupExportReady(TemporaryGroupExportAsyncResult* rawResult) {
        std::unique_ptr<TemporaryGroupExportAsyncResult> result(rawResult);
        temporaryGroupExportBusy_ = false;
        if (!result) return;
        if (result->cancelled != 0u) {
            ShowToast(L"已导出 " + std::to_wstring(result->exported) + L" 张，" +
                std::to_wstring(result->failed) + L" 张失败，" +
                std::to_wstring(result->cancelled) + L" 张取消", fasticc::UiToastKind::WarningOrError);
        } else if (result->failed == 0u) {
            ShowActionToast(L"已导出 " + std::to_wstring(result->exported) + L" 张");
        } else {
            ShowToast(
                L"已导出 " + std::to_wstring(result->exported) + L" 张，" +
                std::to_wstring(result->failed) + L" 张失败", fasticc::UiToastKind::WarningOrError);
        }
    }

    void ActivateTemporaryGroupItem(std::size_t index) {
        if (index >= temporaryGroupRuntime_.State().paths.size()) return;
        const std::wstring path = temporaryGroupRuntime_.State().paths[index];
        if (BrowseContentKindForPath(path) != BrowseContentKind::Image2D) {
            RemoveTemporaryGroupItem(index);
            return;
        }
        if (TemporaryGroupPathMissing(path)) {
            RefreshTemporaryGroupFileAvailability(true);
            ShowToast(L"文件不存在，右键可取消固定");
            return;
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            ShowToast(L"拖到目标分栏可替换图片");
            return;
        }
        if (workspaceMode_ != WorkspaceMode::Normal) return;
        for (std::size_t fileIndex = 0; fileIndex < files_.size(); ++fileIndex) {
            if (SamePath(files_[fileIndex], path)) {
                if (fileIndex != currentIndex_) NavigateTo(fileIndex);
                return;
            }
        }
        OpenPath(path);
    }

    bool ReorderTemporaryGroupItem(std::size_t from, std::size_t to) {
        if (from == to || from >= temporaryGroupRuntime_.State().paths.size() ||
            to >= temporaryGroupRuntime_.State().paths.size()) return false;
        const bool changed = MutateTemporaryGroup([=](fasticc::TemporaryGroupState& state) {
            if (from >= state.paths.size() || to >= state.paths.size() || from == to) return;
            std::wstring moving = state.paths[from];
            state.paths.erase(state.paths.begin() + static_cast<std::ptrdiff_t>(from));
            const std::size_t insertIndex = std::min(to, state.paths.size());
            state.paths.insert(
                state.paths.begin() + static_cast<std::ptrdiff_t>(insertIndex),
                std::move(moving));
        });
        if (changed) {
            QueueTemporaryGroupPrefetch();
            InvalidateTemporaryGroupVisuals();
        }
        return changed;
    }

    bool HandleTemporaryGroupLeftButtonDown(int x, int y) {
        if (!TemporaryGroupWorkspaceVisible() || !temporaryGroupRuntime_.State().open) return false;
        if (temporaryGroupGapAnimationActive_) StopTemporaryGroupGapAnimation();
        const TemporaryGroupControl control = TemporaryGroupControlAtPoint(x, y);
        if (control != TemporaryGroupControl::None) {
            temporaryGroupPressedControl_ = control;
            temporaryGroupHoverControl_ = control;
            temporaryGroupHoverIndex_.reset();
            ClearThumbnailFilenameTooltip();
            temporaryGroupPointer_ = POINT{x, y};
            InvalidateTemporaryGroupVisuals();
            BeginPointerInteraction(fasticc::PointerInteractionOwner::TemporaryGroupLeft);
            return true;
        }
        const auto index = TemporaryGroupIndexAtPoint(x, y);
        if (index) {
            temporaryGroupPressedIndex_ = index;
            temporaryGroupHoverIndex_ = index;
            temporaryGroupHoverControl_ = TemporaryGroupControl::None;
            ClearThumbnailFilenameTooltip();
            temporaryGroupPressStart_ = POINT{x, y};
            temporaryGroupPointer_ = POINT{x, y};
            temporaryGroupPressMoved_ = false;
            temporaryGroupDragging_ = false;
            temporaryGroupDropPane_ = -1;
            BeginPointerInteraction(fasticc::PointerInteractionOwner::TemporaryGroupLeft);
            return true;
        }
        return TemporaryGroupPanelContainsPoint(x, y);
    }

    bool HandleTemporaryGroupLeftButtonUp(int x, int y) {
        if (temporaryGroupPressedControl_ == TemporaryGroupControl::None && !temporaryGroupPressedIndex_) return false;
        const TemporaryGroupControl pressedControl = temporaryGroupPressedControl_;
        const std::optional<std::size_t> pressedIndex = temporaryGroupPressedIndex_;
        const bool wasDragging = temporaryGroupDragging_;
        const bool wasMoved = temporaryGroupPressMoved_;
        const int dropPane = temporaryGroupDropPane_;
        temporaryGroupPointer_ = POINT{x, y};
        const TemporaryGroupControl releasedControl = TemporaryGroupControlAtPoint(x, y);
        const auto releasedIndex = TemporaryGroupIndexAtPoint(x, y);
        ResetTemporaryGroupPointerState(true);
        if (wasDragging) InvalidateMouseDrivenViewport();

        if (pressedControl != TemporaryGroupControl::None && pressedControl == releasedControl) {
            if (pressedControl == TemporaryGroupControl::Close) CloseTemporaryGroup();
            else if (pressedControl == TemporaryGroupControl::Export) StartTemporaryGroupExport();
            else if (pressedControl == TemporaryGroupControl::Collapse) SetTemporaryGroupCollapsed(true);
            else if (pressedControl == TemporaryGroupControl::Expand) SetTemporaryGroupCollapsed(false);
            RefreshTemporaryGroupHoverAtPoint(x, y);
            return true;
        }
        if (!pressedIndex || *pressedIndex >= temporaryGroupRuntime_.State().paths.size()) {
            RefreshTemporaryGroupHoverAtPoint(x, y);
            return true;
        }
        if (wasDragging && workspaceMode_ == WorkspaceMode::Normal && releasedIndex &&
            *releasedIndex < temporaryGroupRuntime_.State().paths.size()) {
            ReorderTemporaryGroupItem(*pressedIndex, *releasedIndex);
            RefreshTemporaryGroupHoverAtPoint(x, y);
            return true;
        }
        if (wasDragging && workspaceMode_ == WorkspaceMode::Compare && dropPane >= 0 && dropPane < ComparePaneCount()) {
            StartCompareLoad(
                temporaryGroupRuntime_.State().paths[*pressedIndex], dropPane, CompareLoadReason::Drop);
            RefreshTemporaryGroupHoverAtPoint(x, y);
            return true;
        }
        if (!wasMoved && releasedIndex && *releasedIndex == *pressedIndex) {
            ActivateTemporaryGroupItem(*pressedIndex);
        }
        RefreshTemporaryGroupHoverAtPoint(x, y);
        return true;
    }

    bool HandleTemporaryGroupRightButtonDown(int x, int y) {
        if (!TemporaryGroupWorkspaceVisible()) return false;
        if (temporaryGroupGapAnimationActive_) StopTemporaryGroupGapAnimation();
        if (temporaryGroupRuntime_.State().open) {
            const auto index = TemporaryGroupIndexAtPoint(x, y);
            if (index) {
                temporaryGroupRightPressedIndex_ = index;
                ClearThumbnailFilenameTooltip();
                temporaryGroupPointer_ = POINT{x, y};
                BeginPointerInteraction(fasticc::PointerInteractionOwner::TemporaryGroupRight);
                return true;
            }
            if (TemporaryGroupPanelContainsPoint(x, y)) {
                temporaryGroupRightPanelConsumed_ = true;
                ClearThumbnailFilenameTooltip();
                temporaryGroupPointer_ = POINT{x, y};
                BeginPointerInteraction(fasticc::PointerInteractionOwner::TemporaryGroupRight);
                return true;
            }
        }
        if (!settings_.rightMouseGestures) return false;
        std::wstring path;
        D2D1_RECT_F sourceRect{};
        ID2D1Bitmap* sourceBitmap = nullptr;
        if (!TemporaryGroupGestureSourceAtPoint(x, y, path, sourceRect, sourceBitmap)) return false;
        temporaryGroupRightTracking_ = true;
        temporaryGroupRightDragStarted_ = false;
        temporaryGroupGestureCandidate_ = RightMouseGestureCandidate::ContextMenu;
        temporaryGroupRightStart_ = POINT{x, y};
        temporaryGroupPointer_ = temporaryGroupRightStart_;
        temporaryGroupGesturePath_ = std::move(path);
        temporaryGroupGestureSourceRect_ = sourceRect;
        temporaryGroupGestureTrail_.clear();
        temporaryGroupGestureTrail_.push_back(D2D1::Point2F(static_cast<float>(x), static_cast<float>(y)));
        if (sourceBitmap) {
            sourceBitmap->AddRef();
            temporaryGroupGestureBitmap_ = sourceBitmap;
        }
        BeginPointerInteraction(fasticc::PointerInteractionOwner::TemporaryGroupRight);
        if (!sourceBitmap && settings_.showGestureResultHint) InvalidateImageViewport();
        return true;
    }

    bool HandleTemporaryGroupRightButtonUp(int x, int y) {
        if (temporaryGroupRightPanelConsumed_) {
            ResetTemporaryGroupPointerState(true);
            return true;
        }
        if (temporaryGroupRightPressedIndex_) {
            const std::optional<std::size_t> pressed = temporaryGroupRightPressedIndex_;
            const auto released = TemporaryGroupIndexAtPoint(x, y);
            ResetTemporaryGroupPointerState(true);
            if (pressed && released && *pressed == *released) {
                ShowTemporaryGroupItemContextMenu(*pressed, x, y);
            }
            return true;
        }
        if (!temporaryGroupRightTracking_) return false;

        // The pointer-move path only classifies intent. Add the exact release point
        // once, refresh the candidate, and commit exactly that candidate here.
        const D2D1_POINT_2F releasePoint = D2D1::Point2F(static_cast<float>(x), static_cast<float>(y));
        if (temporaryGroupGestureTrail_.empty() ||
            std::fabs(temporaryGroupGestureTrail_.back().x - releasePoint.x) > 0.5f ||
            std::fabs(temporaryGroupGestureTrail_.back().y - releasePoint.y) > 0.5f) {
            AppendGestureTrailPoint(temporaryGroupGestureTrail_, releasePoint);
        }
        UpdateRightMouseGestureDecision(x, y);
        const RightMouseGestureCandidate candidate = temporaryGroupGestureCandidate_;

        if (candidate == RightMouseGestureCandidate::RegionAction &&
            workspaceMode_ == WorkspaceMode::Normal) {
            const auto loop = ExtractClosedGestureLoop(temporaryGroupGestureTrail_);
            if (!loop.empty()) {
                auto points = GestureLoopToImagePoints(loop);
                suppressNextContextMenu_ = true;
                ResetTemporaryGroupPointerState(true);
                ShowClosedGestureActionPopup(x, y, std::move(points));
                return true;
            }
            // Recognition changed between the last move and release. Never fall
            // through to an unrelated upward-swipe action.
            suppressNextContextMenu_ = true;
            ResetTemporaryGroupPointerState(true);
            return true;
        }

        if (candidate == RightMouseGestureCandidate::EnterCompare &&
            workspaceMode_ == WorkspaceMode::Normal) {
            const bool commit = RightCompareGestureCommitReady(x, y);
            suppressNextContextMenu_ = true;
            if (commit) {
                // Capture the current split-preview rectangle before clearing the
                // normal-mode preview, so compare mode continues from exactly the
                // position the photo reached under the pointer.
                const D2D1_RECT_F sourceRect = EdgeComparePreviewDestination();
                edgeCompareGestureTracking_ = false;
                StopEdgeComparePreviewAnimation();
                edgeComparePreviewZone_ = EdgeCompareDropZone::None;
                ResetTemporaryGroupPointerState(true);
                EnterEmptyCompareFromGesture(sourceRect);
                return true;
            }
            SetRightCompareGesturePreview(false);
            ResetTemporaryGroupPointerState(true);
            return true;
        }

        if (candidate == RightMouseGestureCandidate::CompareFill &&
            workspaceMode_ == WorkspaceMode::Compare) {
            const int startPane = ComparePaneAtPoint(
                temporaryGroupRightStart_.x, temporaryGroupRightStart_.y);
            int endPane = ComparePaneAtPoint(x, y);
            if (endPane < 0) {
                const auto rects = ComparePaneRects();
                for (int i = 0; i < ComparePaneCount(); ++i) {
                    if (IsPointInsideRect(rects[static_cast<std::size_t>(i)],
                            static_cast<float>(x), static_cast<float>(y))) {
                        endPane = i;
                        break;
                    }
                }
            }
            if (startPane >= 0 && endPane >= 0 && startPane != endPane) {
                const CompareRole startRole = CompareRoleAtPane(startPane);
                const CompareRole endRole = CompareRoleAtPane(endPane);
                const std::size_t startIndex = CompareRoleIndex(startRole);
                const std::size_t endIndex = CompareRoleIndex(endRole);
                const bool startHasImage = compareSession_.PaneBitmap()[startIndex] != nullptr ||
                    compareSession_.PaneImage()[startIndex] != nullptr || !compareSession_.PanePath()[startIndex].empty() ||
                    compareSession_.PendingSourceByRole()[startIndex].has_value();
                const bool endIsEmpty = compareSession_.PaneBitmap()[endIndex] == nullptr &&
                    compareSession_.PaneImage()[endIndex] == nullptr && compareSession_.PanePath()[endIndex].empty() &&
                    !compareSession_.PendingSourceByRole()[endIndex].has_value();
                if (startHasImage && endIsEmpty) {
                    const std::wstring path = temporaryGroupGesturePath_;
                    suppressNextContextMenu_ = true;
                    ResetTemporaryGroupPointerState(true);
                    if (compareSession_.PendingSourceByRole()[startIndex].has_value()) {
                        StartCompareLoadForRole(
                            *compareSession_.PendingSourceByRole()[startIndex], endRole,
                            CompareLoadReason::ManualOpen);
                    } else if (compareSession_.PaneSourceKind()[startIndex] == ImageLoadSourceKind::File &&
                        !compareSession_.PanePath()[startIndex].empty()) {
                        StartCompareLoadForRole(
                            FileImageLoadSource(compareSession_.PanePath()[startIndex]), endRole,
                            CompareLoadReason::ManualOpen);
                    } else if (compareSession_.PaneSourceKind()[startIndex] == ImageLoadSourceKind::Clipboard &&
                        compareSession_.PaneClipboardBytes()[startIndex]) {
                        ImageLoadSource source;
                        source.kind = ImageLoadSourceKind::Clipboard;
                        source.displayName = compareSession_.PaneDisplayName()[startIndex];
                        source.displayFormat = L"BMP";
                        source.encodedBytes = compareSession_.PaneClipboardBytes()[startIndex];
                        StartCompareLoadForRole(source, endRole, CompareLoadReason::Paste);
                    } else if (!path.empty()) {
                        StartCompareLoadForRole(
                            FileImageLoadSource(path), endRole, CompareLoadReason::ManualOpen);
                    }
                    compareSession_.SetActivePane(endPane);
                    InvalidateVisibleComparePanes();
                    return true;
                }
            }
            suppressNextContextMenu_ = true;
            ResetTemporaryGroupPointerState(true);
            return true;
        }

        if (candidate == RightMouseGestureCandidate::AddTemporaryGroup && !CurrentFileUsesStandaloneViewer()) {
            suppressNextContextMenu_ = true;
            const std::wstring path = temporaryGroupGesturePath_;
            const D2D1_RECT_F sourceRect = temporaryGroupGestureSourceRect_;
            ID2D1Bitmap* sourceBitmap = temporaryGroupGestureBitmap_;
            if (sourceBitmap) sourceBitmap->AddRef();
            ResetTemporaryGroupPointerState(true);
            if (!path.empty()) {
                AddPathToTemporaryGroup(path, sourceRect, sourceBitmap);
            } else {
                ShowToast(L"剪贴板图片没有可固定的源文件");
            }
            if (sourceBitmap) sourceBitmap->Release();
            return true;
        }

        if (candidate == RightMouseGestureCandidate::Cancel) {
            suppressNextContextMenu_ = true;
            ResetTemporaryGroupPointerState(true);
            return true;
        }

        // No gesture candidate: preserve the ordinary right-click context menu.
        suppressNextContextMenu_ = false;
        ResetTemporaryGroupPointerState(true);
        return false;
    }

    void UpdateTemporaryGroupHoverTooltip(
        std::optional<std::size_t> index, TemporaryGroupControl control) {
        if (control != TemporaryGroupControl::None) {
            switch (control) {
                case TemporaryGroupControl::Close:
                    ArmTrackedTooltip(L"关闭并清空选片篮；不会删除原文件");
                    return;
                case TemporaryGroupControl::Export:
                    ArmTrackedTooltip(L"将选片篮中的图片复制到所选文件夹");
                    return;
                case TemporaryGroupControl::Collapse:
                    ArmTrackedTooltip(L"折叠选片篮");
                    return;
                case TemporaryGroupControl::Expand:
                    ArmTrackedTooltip(L"展开选片篮");
                    return;
                case TemporaryGroupControl::None:
                    break;
            }
        }
        if (index && *index < temporaryGroupRuntime_.State().paths.size()) {
            const TemporaryGroupLayout layout = BuildTemporaryGroupLayout();
            if (*index >= layout.firstIndex) {
                const std::size_t slot = *index - layout.firstIndex;
                if (slot < layout.cells.size()) {
                    SetThumbnailFilenameTooltip(temporaryGroupRuntime_.State().paths[*index], layout.cells[slot]);
                    return;
                }
            }
        }
        ClearThumbnailFilenameTooltip();
    }

    void RefreshTemporaryGroupHoverAtPoint(int x, int y) {
        const auto hoverIndex = TemporaryGroupIndexAtPoint(x, y);
        const TemporaryGroupControl hoverControl = TemporaryGroupControlAtPoint(x, y);
        temporaryGroupHoverIndex_ = hoverIndex;
        temporaryGroupHoverControl_ = hoverControl;
        UpdateTemporaryGroupHoverTooltip(hoverIndex, hoverControl);
        InvalidateTemporaryGroupVisuals();
    }

    bool UpdateTemporaryGroupMouseMove(int x, int y, WPARAM) {
        temporaryGroupPointer_ = POINT{x, y};
        if (temporaryGroupRightTracking_) {
            UpdateRightMouseGestureDecision(x, y);
            if (IsSingleImageCompareSession()) {
                const int startPane = ComparePaneAtPoint(temporaryGroupRightStart_.x, temporaryGroupRightStart_.y);
                const int hoverPane = ComparePaneAtPoint(x, y);
                if (startPane >= 0 && hoverPane >= 0 && hoverPane != startPane) {
                    const CompareRole hoverRole = CompareRoleAtPane(hoverPane);
                    const std::size_t hoverIndex = CompareRoleIndex(hoverRole);
                    const bool hoverIsEmpty = (compareSession_.PaneBitmap()[hoverIndex] == nullptr &&
                        compareSession_.PaneImage()[hoverIndex] == nullptr &&
                        compareSession_.PanePath()[hoverIndex].empty() &&
                        !compareSession_.PendingSourceByRole()[hoverIndex].has_value());
                    if (hoverIsEmpty) {
                        StartCompareDropFeedback(hoverPane);
                    } else if (compareDropFeedbackPane_ >= 0) {
                        compareDropFeedbackPane_ = -1;
                    }
                } else if (compareDropFeedbackPane_ >= 0) {
                    compareDropFeedbackPane_ = -1;
                }
            }
            const D2D1_POINT_2F newPt = D2D1::Point2F(static_cast<float>(x), static_cast<float>(y));
            const D2D1_POINT_2F previous = temporaryGroupGestureTrail_.empty()
                ? newPt : temporaryGroupGestureTrail_.back();
            if (AppendGestureTrailPoint(temporaryGroupGestureTrail_, newPt)) {
                InvalidateGestureTrailSegment(previous, newPt);
                UpdateRightMouseGestureDecision(x, y);
            }
            return true;
        }
        if (temporaryGroupRightPressedIndex_ || temporaryGroupRightPanelConsumed_) return true;
        if (temporaryGroupPressedControl_ != TemporaryGroupControl::None) {
            const TemporaryGroupControl hover = TemporaryGroupControlAtPoint(x, y);
            if (hover != temporaryGroupHoverControl_) {
                temporaryGroupHoverControl_ = hover;
                temporaryGroupHoverIndex_.reset();
                UpdateTemporaryGroupHoverTooltip(std::nullopt, hover);
                InvalidateTemporaryGroupVisuals();
            }
            return true;
        }
        if (temporaryGroupPressedIndex_) {
            ClearThumbnailFilenameTooltip();
            const int dx = x - temporaryGroupPressStart_.x;
            const int dy = y - temporaryGroupPressStart_.y;
            if (!temporaryGroupPressMoved_ && std::max(std::abs(dx), std::abs(dy)) >= Ui(7)) {
                temporaryGroupPressMoved_ = true;
                if (workspaceMode_ == WorkspaceMode::Compare || workspaceMode_ == WorkspaceMode::Normal) {
                    temporaryGroupDragging_ = true;
                }
            }
            const int previousDropPane = temporaryGroupDropPane_;
            temporaryGroupDropPane_ = temporaryGroupDragging_ && workspaceMode_ == WorkspaceMode::Compare
                ? ComparePaneAtPoint(x, y) : -1;
            if (temporaryGroupDragging_ || previousDropPane != temporaryGroupDropPane_) {
                InvalidateMouseDrivenViewport();
                InvalidateTemporaryGroupVisuals();
            }
            return true;
        }

        const auto hoverIndex = TemporaryGroupIndexAtPoint(x, y);
        const TemporaryGroupControl hoverControl = TemporaryGroupControlAtPoint(x, y);
        if (hoverIndex != temporaryGroupHoverIndex_ || hoverControl != temporaryGroupHoverControl_) {
            temporaryGroupHoverIndex_ = hoverIndex;
            temporaryGroupHoverControl_ = hoverControl;
            UpdateTemporaryGroupHoverTooltip(hoverIndex, hoverControl);
            InvalidateTemporaryGroupVisuals();
        }
        return TemporaryGroupPanelContainsPoint(x, y);
    }

    std::size_t ThumbnailCacheTarget() const noexcept {
        return std::clamp<std::size_t>(thumbnailCacheItemTarget_.load(), 96u, 512u);
    }

    void SetThumbnailCacheTarget(std::size_t desired) noexcept {
        thumbnailCacheItemTarget_.store(std::clamp<std::size_t>(desired, 96u, 512u));
    }

    // ViewerApp remains the thumbnail owner. These typed operations retain the
    // opaque synchronization lease: protection publication and trim stay atomic.
    ThumbnailImageCacheEntry LookupThumbnailImage(
        const LogicalPathKey& key, const FileIdentityRecord& identity,
        bool touch = false, bool discardMismatch = false) {
        std::shared_ptr<DecodedImage> retired;
        ThumbnailImageCacheEntry snapshot;
        {
            const auto sync = imageCache_.AcquireThumbnailSyncLease();
            const auto found = thumbnailImageCache_.find(key);
            if (found != thumbnailImageCache_.end()) {
                if (SameFileIdentity(identity, found->second.identity)) {
                    if (touch && found->second.image) found->second.lastUse = ++thumbnailUseCounter_;
                    snapshot = found->second;
                } else if (discardMismatch) {
                    retired = std::move(found->second.image);
                    thumbnailImageCache_.erase(found);
                }
            }
        }
        return snapshot;
    }

    std::pair<std::size_t, std::size_t> ThumbnailImageUsageSnapshot() {
        const auto sync = imageCache_.AcquireThumbnailSyncLease();
        std::size_t bytes = 0u;
        for (const auto& item : thumbnailImageCache_) bytes += DecodedImageByteSize(item.second.image);
        return {thumbnailImageCache_.size(), bytes};
    }

    std::vector<std::pair<LogicalPathKey, FileIdentityRecord>> ThumbnailIdentitySnapshot() {
        std::vector<std::pair<LogicalPathKey, FileIdentityRecord>> snapshot;
        const auto sync = imageCache_.AcquireThumbnailSyncLease();
        snapshot.reserve(thumbnailImageCache_.size());
        for (const auto& item : thumbnailImageCache_) snapshot.emplace_back(item.first, item.second.identity);
        return snapshot;
    }

    std::wstring ThumbnailMonitorProfileSnapshot() {
        const auto sync = imageCache_.AcquireThumbnailSyncLease();
        return monitorProfilePath_;
    }

    void SetThumbnailMonitorProfile(const std::wstring& profile) {
        const auto sync = imageCache_.AcquireThumbnailSyncLease();
        monitorProfilePath_ = profile;
    }

    bool SnapshotThumbnailPrefetchContext(
        const LogicalPathKey& key, const FileIdentityRecord& identity, std::wstring& profile) {
        const auto sync = imageCache_.AcquireThumbnailSyncLease();
        profile = monitorProfilePath_;
        const auto found = thumbnailImageCache_.find(key);
        return found != thumbnailImageCache_.end() && found->second.image &&
            SameFileIdentity(identity, found->second.identity);
    }

    bool StoreThumbnailImageIfCurrent(
        const LogicalPathKey& key, ThumbnailImageCacheEntry entry,
        std::uint64_t epoch, const fasticc::UiAsyncTicket& ticket, const std::wstring& profile,
        std::uint64_t expectedPathRevision = (std::numeric_limits<std::uint64_t>::max)()) {
        std::vector<std::shared_ptr<DecodedImage>> retired;
        {
            const auto sync = imageCache_.AcquireThumbnailSyncLease();
            // No API that reacquires the cache mutex or reentrant callback is called here.
            // The original ticket/epoch and path invalidation revision remain the currentness authority.
            if (shuttingDown_.load() || ticket.cancellation.IsCancelled() ||
                !sync.IsPrefetchEpochCurrent(epoch) ||
                (expectedPathRevision != (std::numeric_limits<std::uint64_t>::max)() &&
                 !sync.IsPathRevisionCurrent(key, expectedPathRevision)) ||
                profile != monitorProfilePath_) return false;
            if (entry.identity.valid && !entry.identity.logicalPathKey.empty()) {
                fasticc::FolderFileFingerprint fingerprint;
                fingerprint.path = key.DisplayPath();
                fingerprint.logicalPathKey = entry.identity.logicalPathKey;
                fingerprint.identity = entry.identity;
                fingerprint.fileSize = entry.identity.fileSize;
                fingerprint.modified = (static_cast<std::uint64_t>(entry.identity.lastWrite.dwHighDateTime) << 32u) |
                    entry.identity.lastWrite.dwLowDateTime;
                // Existing lock order is cache -> folder; folder methods never
                // call back into this cache. Invalidation retires epoch first.
                folderBrowse_.UpsertFolderFingerprint(entry.identity.logicalPathKey, std::move(fingerprint));
            }
            entry.lastUse = ++thumbnailUseCounter_;
            auto& slot = thumbnailImageCache_[key];
            retired.push_back(std::move(slot.image));
            slot = std::move(entry);
            TrimThumbnailImageCacheUnderSync(sync, retired);
        }
        return true;
    }

    void TrimThumbnailImageCache() {
        std::vector<std::shared_ptr<DecodedImage>> retired;
        {
            const auto sync = imageCache_.AcquireThumbnailSyncLease();
            TrimThumbnailImageCacheUnderSync(sync, retired);
        }
    }

    void InvalidateThumbnailImages(
        const std::unordered_set<LogicalPathKey>& pathKeys,
        const std::unordered_set<LogicalPathKey>& assetKeys) {
        std::vector<std::shared_ptr<DecodedImage>> retired;
        {
            const auto sync = imageCache_.AcquireThumbnailSyncLease();
            for (auto it = thumbnailImageCache_.begin(); it != thumbnailImageCache_.end();) {
                if (pathKeys.find(it->first) != pathKeys.end() ||
                    assetKeys.find(ThumbnailAssetKey(it->first.DisplayPath())) != assetKeys.end()) {
                    retired.push_back(std::move(it->second.image));
                    it = thumbnailImageCache_.erase(it);
                } else ++it;
            }
        }
    }

    void TrimThumbnailImageCacheUnderSync(
        const fasticc::ImageCacheRuntime::ThumbnailSyncLease& sync,
        std::vector<std::shared_ptr<DecodedImage>>& retired) {
        const std::size_t target = ThumbnailCacheTarget();
        const std::size_t totalBudget = MaximumCacheBytes();
        const std::size_t byteLimit = std::clamp<std::size_t>(
            totalBudget / 8u, 16u * 1024u * 1024u, 128u * 1024u * 1024u);
        std::size_t bytes = 0u;
        for (const auto& item : thumbnailImageCache_) bytes += DecodedImageByteSize(item.second.image);
        while (thumbnailImageCache_.size() > target || bytes > byteLimit) {
            auto victim = thumbnailImageCache_.end();
            std::uint64_t oldest = std::numeric_limits<std::uint64_t>::max();
            for (auto it = thumbnailImageCache_.begin(); it != thumbnailImageCache_.end(); ++it) {
                if (sync.IsPresentationProtected(it->first)) continue;
                const std::uint64_t use = it->second.lastUse;
                if (victim == thumbnailImageCache_.end() || use < oldest) {
                    victim = it;
                    oldest = use;
                }
            }
            if (victim == thumbnailImageCache_.end()) break;
            const std::size_t victimBytes = DecodedImageByteSize(victim->second.image);
            bytes = bytes > victimBytes ? bytes - victimBytes : 0u;
            retired.push_back(std::move(victim->second.image));
            thumbnailImageCache_.erase(victim);
        }
    }

    static std::size_t DirectBitmapBytes(ID2D1Bitmap* bitmap) noexcept {
        if (!bitmap) return 0u;
        const D2D1_SIZE_U size = bitmap->GetPixelSize();
        const std::uint64_t bytes = static_cast<std::uint64_t>(size.width) * size.height * 4ull;
        return static_cast<std::size_t>(std::min<std::uint64_t>(
            bytes, std::numeric_limits<std::size_t>::max()));
    }

    void UpdateThumbnailBitmapBytesFromList() noexcept {
        std::size_t bytes = 0u;
        for (const auto& item : thumbnailBitmaps_) {
            bytes += DirectBitmapBytes(item.second.bitmap);
        }
        thumbnailBitmapBytes_.store(bytes, std::memory_order_relaxed);
    }

    std::size_t ThumbnailCacheBytesSnapshot() {
        return ThumbnailImageUsageSnapshot().second +
            thumbnailBitmapBytes_.load(std::memory_order_relaxed);
    }

    void TrimThumbnailBitmaps() {
        const std::size_t target = ThumbnailCacheTarget();
        const std::size_t totalBudget = MaximumCacheBytes();
        const std::size_t byteLimit = std::clamp<std::size_t>(
            totalBudget / 8u, 16u * 1024u * 1024u, 128u * 1024u * 1024u);
        const auto bitmapBytes = [](ID2D1Bitmap* bitmap) -> std::size_t {
            return DirectBitmapBytes(bitmap);
        };
        std::size_t bytes = 0u;
        for (const auto& item : thumbnailBitmaps_) bytes += bitmapBytes(item.second.bitmap);
        const LogicalPathKey protectedCurrentKey = LogicalCacheKey(displayedSourceIdentityPath_);
        while (thumbnailBitmaps_.size() > target || bytes > byteLimit) {
            auto victim = thumbnailBitmaps_.end();
            std::uint64_t oldest = std::numeric_limits<std::uint64_t>::max();
            for (auto it = thumbnailBitmaps_.begin(); it != thumbnailBitmaps_.end(); ++it) {
                if (!displayedSourceIdentityPath_.empty() && it->first == protectedCurrentKey) continue;
                const std::uint64_t use = it->second.lastUse;
                if (victim == thumbnailBitmaps_.end() || use < oldest) {
                    victim = it;
                    oldest = use;
                }
            }
            if (victim == thumbnailBitmaps_.end()) break;
            const std::size_t victimBytes = bitmapBytes(victim->second.bitmap);
            bytes = bytes > victimBytes ? bytes - victimBytes : 0u;
            SafeRelease(victim->second.bitmap);
            thumbnailBitmaps_.erase(victim);
        }
        thumbnailBitmapBytes_.store(bytes, std::memory_order_relaxed);
    }

    void ClearThumbnailBitmaps() {
        for (auto& item : thumbnailBitmaps_) SafeRelease(item.second.bitmap);
        thumbnailBitmaps_.clear();
        for (auto& item : temporaryGroupFallbackBitmaps_) SafeRelease(item.second);
        temporaryGroupFallbackBitmaps_.clear();
        thumbnailBitmapBytes_.store(0u, std::memory_order_relaxed);
    }

    void ClearThumbnailImageCache() {
        std::unordered_map<LogicalPathKey, ThumbnailImageCacheEntry> retired;
        {
            const auto sync = imageCache_.AcquireThumbnailSyncLease();
            retired.swap(thumbnailImageCache_);
        }
    }

    std::wstring RawViewportJpegCompanionPath(const std::wstring& rawPath) const {
        if (workspaceMode_ == WorkspaceMode::Normal &&
            (settings_.rawJpegGroupBrowse || !settings_.openPreferredRawJpegMember)) return {};
        if (!IsRawExtension(rawPath)) return {};
        const std::filesystem::path value(rawPath);
        const auto stem = LogicalCacheKey((value.parent_path() / value.stem()).wstring());
        const auto companion = folderBrowse_.FindRasterCompanionByStem(stem);
        if (!companion || !HasExtension(*companion, {L".jpg", L".jpeg"})) return {};
        return *companion;
    }

    LogicalPathKey LogicalCacheKey(const std::wstring& path) const {
        if (fasticc::EditWorkspaceRuntime::IsGpuPreviewKey(path))
            return LogicalPathKey::PresentationToken(path);
        return folderBrowse_.KeyForPath(path);
    }
    std::vector<LogicalPathKey> LogicalCacheKeys(const std::vector<std::wstring>& paths) const {
        std::vector<LogicalPathKey> keys;
        keys.reserve(paths.size());
        for (const auto& path : paths) keys.push_back(LogicalCacheKey(path));
        return keys;
    }
    FileIdentityRecord CachedFolderIdentity(const std::wstring& path) const {
        const auto fingerprint = folderBrowse_.FindFolderFingerprint(LogicalCacheKey(path));
        return fingerprint ? fingerprint->identity : FileIdentityRecord{};
    }

    void RequestThumbnailGpuPromotionContinuation() {
        if (thumbnailBitmapPromotionPending_) return;
        if (hwnd_ && IsWindow(hwnd_) &&
            PostMessageW(hwnd_, kMessageContinueThumbnailGpuPromotion, 0, 0) != FALSE) {
            thumbnailBitmapPromotionPending_ = true;
            thumbnailGpuPromotionRetryNeeded_ = false;
            return;
        }
        // PostMessage failure must not permanently strand decoded thumbnails as
        // white cells. Keep one UI-tick-owned retry bit so the next animation tick
        // invalidates visible thumbnail consumers and lets GPU upload retry.
        thumbnailGpuPromotionRetryNeeded_ = true;
        RefreshUiFeedbackTicker();
    }

    ID2D1Bitmap* ThumbnailBitmapForPath(const std::wstring& path) {
        const auto validBitmap = [](ID2D1Bitmap* candidate) {
            if (!candidate) return false;
            const D2D1_SIZE_U size = candidate->GetPixelSize();
            return size.width > 0u && size.height > 0u;
        };
        // The current image already has a D2D bitmap. Reuse it directly so opening
        // the strip can never synchronously downscale an 8K current image on the UI
        // thread.
        if (!files_.empty() && currentIndex_ < files_.size() && currentImageMatchesSource_ &&
            LogicalCacheKey(path) == LogicalCacheKey(files_[currentIndex_]) && validBitmap(bitmap_) &&
            SameFileIdentity(CachedFolderIdentity(path), displayedSourceIdentity_)) {
            return bitmap_;
        }

        const std::wstring sourcePath = path;
        // Painting/hovering thumbnail UI must never open files. Folder scan
        // metadata is the cache-generation authority; explicit refresh/file changes
        // invalidate affected paths before the next paint.
        const FileIdentityRecord currentIdentity = CachedFolderIdentity(sourcePath);
        auto found = thumbnailBitmaps_.find(LogicalCacheKey(path));
        if (found != thumbnailBitmaps_.end()) {
            if (validBitmap(found->second.bitmap) &&
                SameFileIdentity(found->second.identity, currentIdentity)) {
                found->second.lastUse = ++thumbnailUseCounter_;
                return found->second.bitmap;
            }
            SafeRelease(found->second.bitmap);
            thumbnailBitmaps_.erase(found);
            UpdateThumbnailBitmapBytesFromList();
        }

        const auto thumbnail = LookupThumbnailImage(LogicalCacheKey(sourcePath), currentIdentity, true, true);
        const auto& thumb = thumbnail.image;
        const bool thumbAlreadyBadged = thumbnail.alreadyBadged;
        if (!thumb || thumb->width == 0u || thumb->height == 0u) return nullptr;
        if (windowMinimized_ || imageCache_.IsViewportPrefetchPaused() || zoomAnimating_ || panning_) {
            if (!windowMinimized_) {
                thumbnailGpuPromotionRetryNeeded_ = true;
                RefreshUiFeedbackTicker();
            }
            return nullptr;
        }

        // D2D bitmap creation is a GPU upload and this function is normally called
        // from WM_PAINT. Cap uploads per paint so opening/scrolling a strip cannot
        // queue a dozen texture uploads into one visible frame. Remaining items are
        // promoted over subsequent paints.
        constexpr std::size_t kThumbnailGpuUploadsPerPaint = 8u;
        if (thumbnailBitmapUploadPaintActive_ &&
            thumbnailBitmapCreatesThisPaint_ >= kThumbnailGpuUploadsPerPaint) {
            RequestThumbnailGpuPromotionContinuation();
            return nullptr;
        }
        if (thumbnailBitmapUploadPaintActive_) ++thumbnailBitmapCreatesThisPaint_;
        ID2D1Bitmap* created = nullptr;
        if (FAILED(CreateBitmapForImage(*thumb, &created)) || !created) {
            RequestThumbnailGpuPromotionContinuation();
            return nullptr;
        }
        thumbnailBitmaps_[LogicalCacheKey(path)] = ThumbnailBitmapCacheEntry{
            created, currentIdentity, ++thumbnailUseCounter_, thumbAlreadyBadged};
        TrimThumbnailBitmaps();
        return created;
    }












    std::optional<CompareRole> CompareAnyRoleForPath(const std::wstring& path) const {
        if (path.empty()) return std::nullopt;
        for (CompareRole role : {CompareRole::Original, CompareRole::Compare1,
                CompareRole::Compare2, CompareRole::Compare3}) {
            const std::size_t index = CompareRoleIndex(role);
            if (!compareSession_.PanePath()[index].empty() && SamePath(compareSession_.PanePath()[index], path)) return role;
        }
        return std::nullopt;
    }


    std::optional<CompareRole> ComparePendingRoleForPath(const std::wstring& path) const {
        if (path.empty()) return std::nullopt;
        for (CompareRole role : {CompareRole::Original, CompareRole::Compare1,
                CompareRole::Compare2, CompareRole::Compare3}) {
            const auto& pending = compareSession_.PendingSourceByRole()[CompareRoleIndex(role)];
            if (pending && pending->kind == ImageLoadSourceKind::File &&
                !pending->path.empty() && SamePath(pending->path, path)) return role;
        }
        return std::nullopt;
    }


    const wchar_t* ComparePaneRoleBadge(CompareRole role) const noexcept {
        switch (role) {
            case CompareRole::Original: return L"A";
            case CompareRole::Compare1: return L"B";
            case CompareRole::Compare2: return L"C";
            case CompareRole::Compare3: return L"D";
        }
        return L"";
    }






    bool ComparePaneReplacementPending() const noexcept {
        return std::any_of(compareSession_.PendingSourceByRole().begin(), compareSession_.PendingSourceByRole().end(),
            [](const std::optional<ImageLoadSource>& pending) { return pending.has_value(); });
    }



    bool AppendExternalPathToCompareSession(const std::wstring& rawPath) {
        if (shuttingDown_.load()) return false;
        const std::wstring path = FullPath(rawPath);
        if (path.empty()) return false;
        if (BrowseContentKindForPath(path) != BrowseContentKind::Image2D) return false;
        if (IsPreviewCoreTexturePath(path)) {
            ShowToast(kPreviewCoreTextureCompareReason);
            return false;
        }
        // The compare load worker owns existence/identity/decode validation. Doing
        // GetFileAttributes/CreateFile here made a drag/IPC append visibly freeze on
        // sleeping removable drives and network paths before the UI could react.

        if (workspaceMode_ == WorkspaceMode::Normal) {
            if (!CanBecomeExternalCompareSession() || !CanStartBrowseCompare()) return false;
            const std::wstring currentPath = FullPath(CurrentSourcePath());
            if (!currentPath.empty() && SamePath(currentPath, path)) return true;
            CompareEntryRequest request;
            request.autoFill = CompareEntryAutoFillPolicy::None;
            request.directRecallSession = false;
            request.initialLayout = CompareLayout::TwoVertical;
            request.roleMru = {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
            request.roleOrder = BuildCompareLayoutRoles(CompareLayout::TwoVertical);
            if (!EnterCompareWorkspace(request) || workspaceMode_ != WorkspaceMode::Compare) return false;
        }
        if (workspaceMode_ != WorkspaceMode::Compare || autoCompareTransferActive_) {
            ShowToast(L"当前对比会话正在处理图片，请稍候再加入");
            return false;
        }
        if (CompareAnyRoleForPath(path) || ComparePendingRoleForPath(path)) return true;
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            const std::size_t index = CompareStorageIndexForPane(pane);
            if (compareSession_.PaneSourceKind()[index] == ImageLoadSourceKind::File &&
                !compareSession_.PanePath()[index].empty()) {
                compareSession_.RestoreOrAppendCandidate(compareSession_.PanePath()[index]);
            }
        }
        compareSession_.RestoreOrAppendCandidate(path);

        std::optional<CompareRole> targetRole;
        for (CompareRole role : {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3}) {
            const std::size_t index = CompareRoleIndex(role);
            if (!compareSession_.PaneImage()[index] && !compareSession_.PendingSourceByRole()[index]) {
                targetRole = role;
                break;
            }
        }
        if (!targetRole) {
            compareCandidateStripOpen_ = true;
            compareCandidateStripCollapsed_ = false;
            QueueCompareCandidateStripPrefetch();
            LayoutToolbarButtons();
            UpdateToolbarState();
            InvalidateImageViewport();
            ShowToast(L"已加入对比临时区", fasticc::UiToastKind::ActionSuccess);
            return true;
        }

        StartCompareLoadForRole(FileImageLoadSource(path), *targetRole, CompareLoadReason::ManualOpen);
        TouchCompareRoleMru(*targetRole);

        std::size_t comparisonCount = 0u;
        for (CompareRole role : {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3}) {
            const std::size_t index = CompareRoleIndex(role);
            if (compareSession_.PaneImage()[index] || compareSession_.PendingSourceByRole()[index]) ++comparisonCount;
        }
        if (comparisonCount >= 3u) SetCompareLayout(CompareLayout::FourGrid);
        else if (comparisonCount == 2u) SetCompareLayout(CompareLayout::ThreeColumns);
        else SetCompareLayout(CompareLayout::TwoVertical);

        const std::wstring original = CompareRoleNewestFilePath(CompareRole::Original);
        if (!original.empty() && fasticc::SameCompareFamily(
                fasticc::DescribeCompareFamilyPath(original), fasticc::DescribeCompareFamilyPath(path))) {
            ActivatePrefixCompareRule(original);
        }
        compareSession_.SetSyncOperations(settings_.compareDefaultSync);
        AutoSyncCompareCandidateStripOnEntry();
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateVisibleComparePanes();
        return true;
    }


    void ClearCompareRoleContent(CompareRole role) {
        if (role == CompareRole::Original) return;
        const bool roleWasVisible = ComparePaneForRole(role) >= 0;
        if (roleWasVisible && compareDifferencePreviewActive_) ClearCompareDifferencePreview(false);
        const std::size_t index = CompareRoleIndex(role);
        if (compareSession_.FamilyNavigationPlan().active) {
            CancelCompareFamilyNavigationPlan(false);
        }
        compareCmykProof_[index] = {};
        compareSession_.InvalidateLoadAndUpgrade(index);
        CancelCompareLoadIo(index);
        CancelCompareDetailUpgradeIo(index);
        ReleaseComparePanePresentation(index);
        SafeRelease(compareSession_.InteractiveProxyBitmap()[index]);
        compareSession_.ClearInteractiveProxyImage(index);
        compareSession_.ClearPaneBusinessState(index);
        CancelCompareShootingInfoRead(index);
        compareInfoExpanded_[index] = false;
        compareInfoExpansionAnimating_[index] = false;
        compareInfoExpansionStartedAt_[index] = 0u;
        compareInfoExpansionFrom_[index] = 0.0f;
        compareInfoExpandedPath_[index].clear();
        compareInfoHitRects_[index] = {};
        compareThumbnailBrowserStates_[index].scrollRow = 0;
        compareThumbnailBrowserStates_[index].suppressAutomaticEmptyPicker = false;
        compareThumbnailBrowserStates_[index].prefetchPending = true;
        if (roleWasVisible) {
            RefreshCompareInspectionStateAfterMutation();
            if (ViewportThumbnailBrowserActive()) EnsureThumbnailSearchEdit();
            LayoutThumbnailSearchEdit();
            const int rolePane = ComparePaneForRole(role);
            if (rolePane >= 0) InvalidateSiblingCompareThumbnailBrowsers(rolePane);
        }
    }








    bool IsCropMode() const noexcept {
        return workspaceMode_ == WorkspaceMode::Crop ||
            (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform);
    }

    // Preserve the last complete crop presentation until its committed frame is drawable.
    bool ConfirmedCropAwaitingPreview() const noexcept {
        return pendingConfirmedCropVersion_ != 0u && editWorkspaceRuntime_.Active() &&
            pendingConfirmedCropContext_ == editWorkspaceRuntime_.ContextEpoch() &&
            pendingConfirmedCropVersion_ == editWorkspaceRuntime_.Session().StateVersion();
    }

    bool CropOverlayInteractive() const noexcept {
        return IsCropMode() && !editorTransformPreviewActive_;
    }

    bool IsChromaMode() const noexcept {
        return workspaceMode_ == WorkspaceMode::Chroma ||
            (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::Mask);
    }

    bool IsRedactMode() const noexcept {
        return workspaceMode_ == WorkspaceMode::Redact ||
            (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::Annotation);
    }

    bool IsCompareVisualMode() const noexcept {
        return workspaceMode_ == WorkspaceMode::Compare ||
            workspaceMode_ == WorkspaceMode::CompressionCompare;
    }

    bool IsSingleImageCompareSession() const noexcept {
        return workspaceMode_ == WorkspaceMode::Compare;
    }

    bool IsSequenceWorkspace() const noexcept {
        return workspaceMode_ == WorkspaceMode::Sequence;
    }

    WorkspaceMode EffectiveWorkspaceMode() const noexcept {
        return workspaceMode_;
    }

    void ClearCrossWorkspaceHoverState() {
        bool changed = false;
        if (thumbnailChromePointerValid_) {
            thumbnailChromePointerValid_ = false;
            changed = true;
        }
        if (normalThumbnailBrowserState_.hoverItem) {
            normalThumbnailBrowserState_.hoverItem.reset();
            changed = true;
        }
        for (auto& state : compareThumbnailBrowserStates_) {
            if (state.hoverItem) {
                state.hoverItem.reset();
                changed = true;
            }
        }
        if (temporaryGroupHoverIndex_ || temporaryGroupHoverControl_ != TemporaryGroupControl::None) {
            temporaryGroupHoverIndex_.reset();
            temporaryGroupHoverControl_ = TemporaryGroupControl::None;
            changed = true;
        }
        if (runningImagePanelHoverIndex_) {
            runningImagePanelHoverIndex_.reset();
            changed = true;
        }
        if (ClearSplitHoverFeedback(false)) {
            changed = true;
        }
        if (editHistoryHeaderHovered_ || editHistoryDividerHovered_ || editHistoryHoverIndex_ >= 0) {
            editHistoryHeaderHovered_ = false;
            editHistoryDividerHovered_ = false;
            editHistoryHoverIndex_ = -1;
            changed = true;
        }
        if (compareCandidateStripHoverIndex_ || compareCandidateStripCollapseHovered_ ||
            compareCandidateStripClearHovered_ || compareCandidateStripCollageHovered_) {
            compareCandidateStripHoverIndex_.reset();
            compareCandidateStripCollapseHovered_ = false;
            compareCandidateStripClearHovered_ = false;
            compareCandidateStripCollageHovered_ = false;
            changed = true;
        }
        ClearThumbnailFilenameTooltip();
        if (changed) InvalidateImageViewport();
    }

    void SetWorkspaceMode(WorkspaceMode nextMode) {
        if (workspaceMode_ == nextMode) return;
        ClearColorSamplerCopyFeedback();
        fileDetailsToggleKeyDown_ = false;
        // A workspace boundary is also a pointer-state boundary. Cancel the
        // authoritative owner while the old workspace is still active, then release
        // native capture. WM_CAPTURECHANGED may follow, but owner cleanup is already
        // complete and cannot depend on message ordering.
        if (fasticc::IsPointerInteractionActive(pointerInteractionOwner_)) {
            CancelPointerInteraction();
        }
        if (GetCapture() == hwnd_) ReleaseCapture();
        ResetOverscrollRuntime(false);
        ResetBrowseWheelZoomGroup();
        ClearCrossWorkspaceHoverState();
        KillTimer(hwnd_, kModeGuidanceExpiryTimerId);
        modeGuidanceStartedAt_ = 0u;
        modeGuidancePopupOpen_ = false;
        modeGuidancePopupAnimating_ = false;
        SyncModeGuidanceTooltipActivation();
        modeGuidancePopupAnimationStartedAt_ = 0u;
        modeGuidanceRect_ = D2D1::RectF();
        modeGuidanceTriggerRect_ = D2D1::RectF();
        modeGuidancePopupRect_ = D2D1::RectF();
        if (nextMode != WorkspaceMode::Normal) CancelEditWorkspacePreparation();
        if (workspaceMode_ == WorkspaceMode::Normal && nextMode != WorkspaceMode::Normal) {
            normalThumbnailBrowserState_.Reset(true);
        }
        if (workspaceMode_ == WorkspaceMode::Compare && nextMode != WorkspaceMode::Compare) {
            StopGifAnimation(false);
            for (auto& state : compareThumbnailBrowserStates_) state.Reset(true);
        }
        // Capture the old toolbar before committing the new workspace state.
        // LayoutToolbarButtons is held until the 150 ms collapse completes, so
        // the next mode cannot flash its controls into the old presentation.
        BeginToolbarContentTransition();
        workspaceMode_ = nextMode;
    }

    WorkspaceSurface ActiveWorkspaceSurface() const noexcept {
        if (PsdQuickEditActive() || AiElementEditActive()) return WorkspaceSurface::ExternalEdit;
        if (editWorkspaceRuntime_.Active()) return WorkspaceSurface::Edit;
        if (pdfRuntime_.DocumentActive()) {
            return pdfRuntime_.PageSelectionActive() ? WorkspaceSurface::PdfPageSelection : WorkspaceSurface::PdfReading;
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            const bool browserVisible = std::any_of(
                compareThumbnailBrowserStates_.begin(), compareThumbnailBrowserStates_.end(),
                [](const ThumbnailBrowserState& state) { return state.visible || state.transitionStartedAt != 0u; });
            return browserVisible ? WorkspaceSurface::CompareThumbnailBrowser : WorkspaceSurface::Compare;
        }
        if (workspaceMode_ == WorkspaceMode::Sequence) return WorkspaceSurface::Sequence;
        if (workspaceMode_ == WorkspaceMode::Normal) {
            if (normalThumbnailBrowserState_.visible || normalThumbnailBrowserState_.transitionStartedAt != 0u) {
                return WorkspaceSurface::ThumbnailBrowser;
            }
            if (advancedPreviewHost_.AdvancedActive() || advancedPreviewActivationPending_ ||
                modelStaticPreviewActive_ || modelRealtimeActivationPending_ ||
                CurrentBrowseContentIsModel() || startupDirectModelEntryPending_) {
                return WorkspaceSurface::AdvancedPreview;
            }
            return WorkspaceSurface::Image;
        }
        return WorkspaceSurface::Operation;
    }

    static bool SetControlVisibleIfChanged(HWND control, bool visible) {
        if (!control || !IsWindow(control)) return false;
        // IsWindowVisible includes every ancestor. When the host is hidden,
        // it cannot tell us whether this child will become visible on restore.
        // Compare the child's own style before changing its visibility.
        const bool current = (GetWindowLongPtrW(control, GWL_STYLE) & WS_VISIBLE) != 0;
        if (current == visible) return false;
        HWND parent = GetParent(control);
        RECT previousRect{};
        if (parent && GetWindowRect(control, &previousRect)) {
            MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&previousRect), 2);
        }
        ShowWindow(control, visible ? SW_SHOWNA : SW_HIDE);
        if (parent) {
            if (!visible) {
                InvalidateRect(parent, &previousRect, FALSE);
            } else {
                InvalidateRect(control, nullptr, FALSE);
            }
        }
        return true;
    }

    static bool MoveControlIfChanged(HWND control, int x, int y, int width, int height) {
        if (!control || !IsWindow(control)) return false;
        RECT current{};
        HWND parent = GetParent(control);
        if (GetWindowRect(control, &current)) {
            MapWindowPoints(nullptr, parent, reinterpret_cast<POINT*>(&current), 2);
            if (current.left == x && current.top == y &&
                current.right - current.left == width &&
                current.bottom - current.top == height) {
                return false;
            }
        }
        const bool wasVisible = IsWindowVisible(control) != FALSE;
        SetWindowPos(control, nullptr, x, y, width, height,
            SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
        if (parent && wasVisible) {
            InvalidateRect(parent, &current, FALSE);
        }
        InvalidateRect(control, nullptr, FALSE);
        return true;
    }

    RECT ToolbarPanelInvalidationRect() const {
        if (!hwnd_) return RECT{};
        RECT client{};
        GetClientRect(hwnd_, &client);
        LONG panelTop = client.bottom - Ui(104);
        for (const D2D1_RECT_F& rect : {ToolbarPanelBaseRect(), ToolbarPanelRect()}) {
            if (rect.bottom > rect.top) {
                panelTop = std::min(panelTop, static_cast<LONG>(std::floor(rect.top)) - Ui(16));
            }
        }
        if (RunningImagePanelEligible() && runningImagePanelWindows_.size() >= 2u) {
            // The process strip follows the same toolbar chrome animation but is
            // drawn above it. Repaint their combined travel envelope so an
            // auto-hide frame can never retain a stale strip edge.
            panelTop = std::min(panelTop, client.bottom - Ui(230));
        }
        const LONG top = std::max<LONG>(client.top, panelTop);
        return RECT{client.left, top, client.right, client.bottom};
    }

    void InvalidateToolbarPanel() {
        if (!hwnd_) return;
        const RECT dirty = ToolbarPanelInvalidationRect();
        InvalidateRect(hwnd_, &dirty, FALSE);
    }

    void LayoutToolbarButtons() {
        if (toolbarContentTransitionPhase_ != ToolbarContentTransitionPhase::None) {
            // Keep the captured old/new toolbar contents stable while the
            // presentation is moving. The collapse completion path explicitly
            // clears this phase before laying out the committed new mode.
            return;
        }
        const auto toolbarSpec = BuildToolbarPresentationSpec();
        auto* const snapshotControls = toolbarSnapshotControls_;
        const auto toolbarMode = toolbarSpec.mode;
        const bool sequenceActive = toolbarMode == fasticc::ToolbarLayoutMode::Sequence;
        const D2D1_RECT_F panel = ToolbarPanelRect();
        const int buttonSize = Ui(kButtonSize);
        const int gap = Ui(static_cast<int>(kButtonGap));
        const int baseGroupGap = gap;
        const auto adaptiveGroupGap = [&](int width, int groupCount, bool reserveHelp = true) {
            const int available = static_cast<int>(panel.right - panel.left) - Ui(12) -
                (reserveHelp ? buttonSize + gap : 0);
            return baseGroupGap + (groupCount > 0 ? std::clamp((available - width) / groupCount, 0, Ui(7)) : 0);
        };
        const bool chromaExpanded = toolbarMode == fasticc::ToolbarLayoutMode::Chroma && chromaParametersVisible_;
        const bool pdfExpanded = toolbarMode == fasticc::ToolbarLayoutMode::PdfReading && PdfToolbarUsesTwoRows();
        const bool collageExpanded = toolbarMode == fasticc::ToolbarLayoutMode::Collage;
        const int rowY = static_cast<int>(std::lround(
            collageExpanded
                ? (panel.bottom - UiF(39.0f))
                : ((sequenceActive || chromaExpanded || pdfExpanded)
                    ? (panel.bottom - UiF(37.0f))
                    : (panel.top + UiF(5.0f)))));
        bool layoutChanged = false;
        // Do not Hide -> Show every visible child merely to recompute layout.
        // Collect the final visibility first and apply each HWND exactly once at
        // the end of this pass. This is the main anti-flicker rule for the toolbar.
        std::vector<std::pair<HWND, bool>> desiredVisibility;
        desiredVisibility.reserve(80u);
        auto show = [&desiredVisibility](HWND control, bool visible) {
            if (!control) return;
            const auto found = std::find_if(desiredVisibility.begin(), desiredVisibility.end(),
                [control](const auto& item) { return item.first == control; });
            if (found == desiredVisibility.end()) desiredVisibility.emplace_back(control, visible);
            else found->second = visible;
        };
        const bool isAdvancedSurface = toolbarMode == fasticc::ToolbarLayoutMode::AdvancedPreview;
        const bool toolbarRow = toolbarSpec.mode != fasticc::ToolbarLayoutMode::Edit &&
            toolbarSpec.mode != fasticc::ToolbarLayoutMode::QuickOverlay &&
            toolbarSpec.mode != fasticc::ToolbarLayoutMode::QuickEdit &&
            toolbarSpec.mode != fasticc::ToolbarLayoutMode::Ocr && !isAdvancedSurface;
        const bool hideBeforeSnapshotMove = toolbarSnapshotHideBeforeMove_;
        std::vector<std::pair<HWND, RECT>> rowPlacements;
        std::vector<std::pair<HWND, RECT>> deferredPlacements;
        auto place = [&layoutChanged, &rowPlacements, &deferredPlacements, rowY, buttonSize, hideBeforeSnapshotMove, toolbarRow](
                HWND control, int x, int y, int width, int height) {
            if (toolbarRow && control && y >= rowY && y + height <= rowY + buttonSize) {
                // Defer the HWND move until finishLayout() computes the final
                // centered shift so visible toolbar buttons never jump twice.
                rowPlacements.emplace_back(control, RECT{x, y, x + width, y + height});
                return;
            }
            if (toolbarRow && control) {
                // Defer upper floating-toolbar rows too so retiring controls are
                // hidden before incoming controls move into shared coordinates.
                deferredPlacements.emplace_back(control, RECT{x, y, x + width, y + height});
                return;
            }
            if (hideBeforeSnapshotMove) SetControlVisibleIfChanged(control, false);
            layoutChanged = MoveControlIfChanged(control, x, y, width, height) || layoutChanged;
        };
        auto finishLayout = [this, &layoutChanged, &desiredVisibility, &rowPlacements, &deferredPlacements,
                &toolbarSpec, toolbarMode, isAdvancedSurface, toolbarRow, panel, rowY, buttonSize, gap, &show,
                snapshotControls, hideBeforeSnapshotMove]() {
            // Center the actual visible row, including its help utility. Do not
            // count retired/inert slots or an independently anchored help icon.
            const bool helpVisible = toolbarRow && ModeGuidancePopupAvailable() &&
                !BuildModeGuidanceText().empty();
            int rowLeft = INT_MAX, rowRight = INT_MIN;
            int rowCenteredLeft = 0;
            int rowShift = 0;
            if (toolbarRow) {
                int left = INT_MAX, right = INT_MIN;
                for (const auto& [control, rect] : rowPlacements) {
                    const auto desired = std::find_if(desiredVisibility.begin(), desiredVisibility.end(),
                        [control](const auto& item) { return item.first == control; });
                    const auto projected = std::find_if(toolbarSpec.buttons.begin(), toolbarSpec.buttons.end(),
                        [control](const auto& item) { return item.id == static_cast<unsigned int>(GetDlgCtrlID(control)); });
                    if (desired == desiredVisibility.end() || !desired->second ||
                        (projected != toolbarSpec.buttons.end() && !projected->visible)) continue;
                    left = std::min(left, static_cast<int>(rect.left));
                    right = std::max(right, static_cast<int>(rect.right));
                }
                const int contentLeft = left <= right ? (left - (helpVisible ? buttonSize + gap : 0)) : 0;
                const int centeredLeft = left <= right
                    ? static_cast<int>(std::lround((panel.left + panel.right - (right - contentLeft)) * 0.5f))
                    : 0;
                const int shift = left <= right ? (centeredLeft - contentLeft) : 0;
                rowLeft = left;
                rowRight = right;
                rowCenteredLeft = centeredLeft;
                rowShift = shift;
                show(modeHelpButton_, helpVisible && left <= right);
            } else if (toolbarSpec.mode != fasticc::ToolbarLayoutMode::Edit &&
                       !(isAdvancedSurface &&
                         (advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D ||
                          CurrentBrowseContentIsModel() || startupDirectModelEntryPending_) &&
                         ModeGuidancePopupAvailable() && !BuildModeGuidanceText().empty())) {
                show(modeHelpButton_, false);
            }
            auto applyToolbarRowMoves = [&](std::vector<HWND>* movedControls) {
                if (!toolbarRow) return;
                struct PendingMove {
                    HWND hwnd = nullptr;
                    RECT target{};
                    RECT previous{};
                    bool hadPrevious = false;
                    bool wasVisible = false;
                };
                std::vector<PendingMove> moves;
                moves.reserve(deferredPlacements.size() + rowPlacements.size() + 1u);
                auto enqueueMove = [&](HWND control, const RECT& target) {
                    if (!control || !IsWindow(control)) return;
                    if (hideBeforeSnapshotMove) SetControlVisibleIfChanged(control, false);
                    RECT current{};
                    bool hadCurrent = false;
                    if (GetWindowRect(control, &current)) {
                        MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&current), 2);
                        hadCurrent = true;
                        if (current.left == target.left && current.top == target.top &&
                            current.right == target.right && current.bottom == target.bottom) {
                            return;
                        }
                    }
                    moves.push_back(PendingMove{
                        control, target, current, hadCurrent, IsWindowVisible(control) != FALSE});
                };
                for (const auto& [control, rect] : deferredPlacements) {
                    enqueueMove(control, rect);
                }
                for (const auto& [control, rect] : rowPlacements) {
                    enqueueMove(control, RECT{
                        rect.left + rowShift, rect.top,
                        rect.right + rowShift, rect.bottom});
                }
                if (rowLeft <= rowRight && helpVisible && modeHelpButton_) {
                    enqueueMove(modeHelpButton_, RECT{
                        rowCenteredLeft, rowY,
                        rowCenteredLeft + buttonSize, rowY + buttonSize});
                }
                if (moves.empty()) return;
                layoutChanged = true;
                HDWP batch = BeginDeferWindowPos(static_cast<int>(moves.size()));
                bool batchFailed = batch == nullptr;
                if (batch) {
                    for (const auto& m : moves) {
                        HDWP next = DeferWindowPos(batch, m.hwnd, nullptr,
                            m.target.left, m.target.top,
                            m.target.right - m.target.left, m.target.bottom - m.target.top,
                            SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
                        if (!next) {
                            batchFailed = true;
                            batch = nullptr;
                            break;
                        }
                        batch = next;
                    }
                    if (batch && EndDeferWindowPos(batch) == FALSE) {
                        batchFailed = true;
                    }
                }
                if (batchFailed) {
                    for (const auto& m : moves) {
                        SetWindowPos(m.hwnd, nullptr,
                            m.target.left, m.target.top,
                            m.target.right - m.target.left, m.target.bottom - m.target.top,
                            SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOREDRAW);
                    }
                }
                for (const auto& m : moves) {
                    if (m.hadPrevious && m.wasVisible) {
                        InvalidateRect(hwnd_, &m.previous, FALSE);
                    }
                    InvalidateRect(m.hwnd, nullptr, FALSE);
                    if (movedControls) movedControls->push_back(m.hwnd);
                }
            };
            const bool floating = toolbarRow || isAdvancedSurface;
            const bool snapshotAnimating = toolbarAutoHideAnimating_ && toolbarAnimationBitmap_ != nullptr;
            const bool hiddenByFloatingAutoHide = !snapshotControls && floating && toolbarSpec.hidden && !snapshotAnimating;
            const bool hideForWindowMoveSize = toolbarSuppressedForLiveWindowResize_;
            auto computeFinalVisible = [&](HWND control, bool layoutVisible) {
                if (hiddenByFloatingAutoHide) return false;
                bool specVisible = true;
                const int controlId = GetDlgCtrlID(control);
                if (controlId > 0) {
                    const auto projected = std::find_if(
                        toolbarSpec.buttons.begin(), toolbarSpec.buttons.end(),
                        [controlId](const fasticc::ToolbarButtonSpec& button) {
                            return button.id == static_cast<unsigned int>(controlId);
                        });
                    if (projected != toolbarSpec.buttons.end()) {
                        specVisible = projected->visible;
                    }
                }
                const bool ownedByToolbarSnapshot = !snapshotControls && snapshotAnimating && std::any_of(
                    toolbarAnimationControls_.begin(), toolbarAnimationControls_.end(),
                    [control](const ToolbarAnimationControl& item) { return item.hwnd == control; });
                return !ownedByToolbarSnapshot && !hideForWindowMoveSize &&
                    startupControlsVisible_ && layoutVisible && specVisible;
            };
            if (snapshotControls) {
                applyToolbarRowMoves(nullptr);
                for (const auto& [control, layoutVisible] : desiredVisibility) {
                    if (computeFinalVisible(control, layoutVisible)) snapshotControls->push_back(control);
                }
                return;
            }
            if (toolbarNativeHandoffActive_) return;
            // Hide retiring controls before moving/revealing incoming ones so sibling
            // HWNDs at shared coordinates never overlap while both are visible.
            bool anyHidden = false;
            for (const auto& [control, layoutVisible] : desiredVisibility) {
                if (computeFinalVisible(control, layoutVisible)) continue;
                if ((FullEditorVisible() || control == modeHelpButton_) && GetFocus() == control) SetFocus(hwnd_);
                else if (toolbarRow && !layoutVisible && IsWindowVisible(control) && GetFocus() == control) SetFocus(hwnd_);
                const bool changed = SetControlVisibleIfChanged(control, false);
                anyHidden = anyHidden || changed;
                layoutChanged = changed || layoutChanged;
            }
            std::vector<HWND> movedControls;
            applyToolbarRowMoves(&movedControls);
            std::vector<HWND> incoming;
            std::vector<HWND> newlyShown;
            incoming.reserve(desiredVisibility.size());
            for (const auto& [control, layoutVisible] : desiredVisibility) {
                if (computeFinalVisible(control, layoutVisible)) {
                    incoming.push_back(control);
                    if (!IsWindowVisible(control)) newlyShown.push_back(control);
                }
            }
            const bool wantsFloatingToolbar = floating && !toolbarSpec.hidden &&
                !snapshotAnimating && !hideForWindowMoveSize && !incoming.empty();
            const RECT currentPanelRect{
                static_cast<LONG>(std::lround(panel.left)),
                static_cast<LONG>(std::lround(panel.top)),
                static_cast<LONG>(std::lround(panel.right)),
                static_cast<LONG>(std::lround(panel.bottom))};
            const bool inPlaceFloatingUpdate = wantsFloatingToolbar && toolbarNativeRevealed_ &&
                lastFloatingToolbarValid_ && lastFloatingToolbarMode_ == toolbarMode &&
                EqualRect(&lastFloatingToolbarPanelRect_, &currentPanelRect);
            const bool revealing = (wantsFloatingToolbar && !toolbarNativeRevealed_) ||
                !newlyShown.empty();
            const bool immediateFrame = revealing && wantsFloatingToolbar && !inPlaceFloatingUpdate &&
                !thumbnailBitmapUploadPaintActive_ && IsWindowVisible(hwnd_) &&
                !windowMinimized_;
            toolbarNativeHandoffActive_ = immediateFrame;
            const HWND handoff = immediateFrame ? ShowToolbarHandoffFrame(panel, incoming) : nullptr;
            toolbarLastLayoutUsedHandoff_ = handoff != nullptr;
            for (HWND control : incoming) {
                layoutChanged = SetControlVisibleIfChanged(control, true) || layoutChanged;
            }
            toolbarNativeRevealed_ = wantsFloatingToolbar && IsWindowVisible(hwnd_);
            if (toolbarNativeRevealed_) {
                lastFloatingToolbarValid_ = true;
                lastFloatingToolbarMode_ = toolbarMode;
                lastFloatingToolbarPanelRect_ = currentPanelRect;
            } else {
                lastFloatingToolbarValid_ = false;
            }
            if (handoff || inPlaceFloatingUpdate) {
                SyncAdvancedPreviewToolbarOcclusion();
                if (usingFlipModelPipeline_) SyncD2dCanvasRegion();
            }
            if (handoff) {
                if (!snapshotAnimating && !thumbnailBitmapUploadPaintActive_ &&
                    !editorLayoutRedrawBarrierActive_ && IsWindowVisible(hwnd_)) {
                    for (HWND control : incoming) {
                        RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
                    }
                }
                InvalidateToolbarPanel();
                RedrawWindow(hwnd_, nullptr, nullptr, RDW_UPDATENOW | RDW_ALLCHILDREN);
                // Keep the complete visual above the child HWNDs until their
                // first paint and the parent Flip-Model swapchain presentation
                // (up to 2 queued frames) have both settled in DWM.
                if (usingFlipModelPipeline_) DwmFlush();
                DwmFlush();
                DestroyWindow(handoff);
            } else if (inPlaceFloatingUpdate && (anyHidden || !movedControls.empty() || !newlyShown.empty()) &&
                !snapshotAnimating && !thumbnailBitmapUploadPaintActive_ &&
                !editorLayoutRedrawBarrierActive_ && IsWindowVisible(hwnd_)) {
                const RECT dirtyToolbar = ToolbarPanelInvalidationRect();
                InvalidateRect(hwnd_, &dirtyToolbar, FALSE);
                RedrawWindow(hwnd_, &dirtyToolbar, nullptr, RDW_UPDATENOW | RDW_NOCHILDREN);
                std::vector<HWND> toPaint;
                toPaint.reserve(movedControls.size() + newlyShown.size());
                for (HWND c : movedControls) {
                    if (IsWindowVisible(c)) toPaint.push_back(c);
                }
                for (HWND c : newlyShown) {
                    if (IsWindowVisible(c) &&
                        std::find(toPaint.begin(), toPaint.end(), c) == toPaint.end()) {
                        toPaint.push_back(c);
                    }
                }
                for (HWND control : toPaint) {
                    RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
                }
            } else if (revealing && !snapshotAnimating && !thumbnailBitmapUploadPaintActive_ &&
                !editorLayoutRedrawBarrierActive_ && IsWindowVisible(hwnd_)) {
                for (HWND control : incoming) {
                    RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_FRAME | RDW_UPDATENOW);
                }
            }
            toolbarNativeHandoffActive_ = false;
            // Never resize the top-level window to satisfy toolbar minimum width
            // from inside the OS move/size loop. Besides adding hitching, that can
            // re-enter WM_SIZE and make a hidden toolbar flash back on screen.
            if (!hideForWindowMoveSize) UpdateToolbarMinimumWidth();
            SyncAdvancedPreviewToolbarOcclusion();
            if (usingFlipModelPipeline_) SyncD2dCanvasRegion();
            if (layoutChanged) InvalidateToolbarPanel();
        };

        const bool chroma = toolbarMode == fasticc::ToolbarLayoutMode::Chroma;
        const bool compression = toolbarMode == fasticc::ToolbarLayoutMode::Compression;
        const bool compareWorkspace = toolbarMode == fasticc::ToolbarLayoutMode::Compare;
        const bool split = toolbarMode == fasticc::ToolbarLayoutMode::Split;
        const bool collage = toolbarMode == fasticc::ToolbarLayoutMode::Collage;
        const bool redact = toolbarMode == fasticc::ToolbarLayoutMode::Redact;
        const bool advancedPreview = toolbarMode == fasticc::ToolbarLayoutMode::AdvancedPreview;
        const bool normal = toolbarMode == fasticc::ToolbarLayoutMode::Normal ||
            toolbarMode == fasticc::ToolbarLayoutMode::Crop;

        for (HWND control : {settingsButton_, sequenceButton_, advancedPreviewButton_, openButton_, thumbnailListButton_, saveButton_,
                previewExitButton_, previewOpenButton_, previewFitButton_, previewResetButton_,
                previewEnvironmentButton_, previewWireframeButton_, previewXRayButton_, previewMaterialButton_, previewToggle360Button_,
                previewSphereButton_, previewPlaneButton_, previewCubeButton_, previewCylinderButton_, previewPbrControlsButton_,
                operationsButton_, autoOptimizeButton_,
                compareExitButton_, compareSyncButton_, compareFollowButton_, compareCandidateStripButton_,
                compareLayoutSingleFlipButton_, compareLayoutTwoVerticalButton_, compareLayoutTwoHorizontalButton_, compareLayoutThreeColumnsButton_,
                compareLayoutFourGridButton_,
                compressionSaveButton_, compressionCopyButton_, compressionCancelButton_, customCropConfirmButton_, customCropCancelButton_,
                cropAspectButton_, cropPixelWidthEdit_, cropAspectLockButton_, cropPixelHeightEdit_,
                transformTabCropButton_, transformTabFixedSizeButton_, transformTabExpandButton_,
                transformUnitButton_, transformDpiEdit_, transformPresetButton_, transformSwapOrientationButton_,
                transformResizeWidthEdit_, transformResizeLockButton_, transformResizeHeightEdit_,
                transformFitContainButton_, transformFitCoverButton_,
                transformExpandWidthEdit_, transformExpandHeightEdit_,
                transformExpandTopEdit_, transformExpandBottomEdit_, transformExpandLeftEdit_, transformExpandRightEdit_,
                transformExpandBgTransparentButton_, transformExpandBgWhiteButton_, transformExpandBgColorButton_,
                transformApplyButton_,
                cropAspectFreeButton_, cropAspectSquareButton_, cropAspectFourThreeButton_, cropAspectThreeTwoButton_, cropAspectSixteenNineButton_, cropAspectThreeFourButton_, cropAspectTwoThreeButton_, cropAspectNineSixteenButton_, buttons_[0], buttons_[1], buttons_[2], buttons_[3],
                sequencePlayButton_, sequenceLoopButton_, frameEdit_, frameTotalLabel_, fpsEdit_, fpsLabel_,
                splitLongButton_, splitWideButton_, splitGridButton_, splitUndoButton_, splitRedetectButton_, splitCancelButton_, splitConfirmButton_,
                splitRowsEdit_, splitColsEdit_, splitMultiplyLabel_, splitModeLabel_,
                collageSmartButton_, collageGridButton_, collageLongButton_, collageWideButton_,
                collageRowsEdit_, collageColsEdit_, collageMultiplyLabel_, collageGridRatioButton_,
                collageVariantButton_, collageReorderButton_, collageAddButton_, collageGapButton_,
                collageBackgroundButton_, collageUndoButton_, collageCancelButton_, collageExportButton_,
                collageOutputWidthEdit_, collageOutputMultiplyLabel_, collageOutputHeightEdit_, collageSizeAutoButton_,
                redactExitButton_, redactConfirmButton_, redactFillButton_, redactRectButton_, redactLassoButton_, redactBrushButton_, redactEraserButton_, redactBrushSizeButton_, redactEraserSizeEdit_,
                editorToolAutoButton_, editorToolColorButton_, editorToolCropButton_, editorToolMaskButton_, editorToolAnnotationButton_,
                editorExitButton_, editorSaveButton_, editorSaveCopyButton_, editorUndoButton_, editorRedoButton_,
                editorInspectorButton_, editorHistoryButton_, editorFitButton_,
                editorRecoveryButton_,
                editorAutoToggleButton_, editorAutoStrengthButton_, editorAutoLuminanceButton_, editorAutoColorButton_, editorAutoResetButton_,
                editorColorExposureButton_, editorColorContrastButton_, editorColorHighlightsButton_, editorColorShadowsButton_,
                editorColorTemperatureButton_, editorColorTintButton_, editorColorVibranceButton_, editorColorSaturationButton_, editorColorHueButton_,
                editorColorHslSaturationButton_, editorColorLightnessButton_,
                editorEffectsTextureButton_, editorEffectsClarityButton_, editorEffectsDehazeButton_, editorEffectsVignetteButton_, editorEffectsGrainButton_, editorEffectsGrainSizeButton_,
                editorColorInvertButton_, editorColorResetButton_,
                editorCropFlipHorizontalButton_, editorCropFlipVerticalButton_,
                editorCropResetButton_, editorCropClearAppliedButton_, editorCropConfirmButton_, editorCropCancelButton_, editorMaskResetButton_, editorAnnotationMoveButton_, editorAnnotationDeleteLastButton_,
                pdfPreviousButton_, pdfPageStatusButton_, pdfPageEdit_, pdfPageTotalLabel_, pdfNextButton_, pdfZoomRatioButton_, pdfSpreadButton_,
                pdfSearchButton_, pdfOcrButton_, pdfExportButton_, pdfSendPhotoshopButton_, pdfSelectAllButton_, pdfSelectNoneButton_,
                pdfSelectInvertButton_, pdfSelectionStatusButton_, pdfSelectionCancelButton_, pdfSelectionExportAllButton_,
                pdfSelectionExportSelectedButton_, pdfSelectionSendButton_,
                pdfSearchEdit_, pdfSearchGoButton_, pdfSearchCloseButton_}) {
            show(control, false);
        }
        for (HWND control : {chromaExitButton_, chromaFinishButton_, chromaCancelSampleButton_, chromaApplySampleButton_,
                chromaGlobalButton_, chromaLocalButton_, chromaAddButton_, chromaSubtractButton_, chromaParametersButton_,
                chromaToleranceScrubButton_, chromaToleranceEdit_, chromaConnectivityScrubButton_, chromaConnectivityEdit_,
                chromaSwatchButton_, chromaBackgroundTransparentButton_, chromaBackgroundColorButton_}) {
            show(control, false);
        }

        for (auto& widget : editorParameterWidgets_) {
            show(widget.value, false);
            show(widget.slider, false);
            show(widget.collapse, false);
            show(widget.minimum, false);
            show(widget.maximum, false);
        }

        show(editorInspectorScrollBar_, false);
        show(editorHistoryScrollBar_, false);

        // AI/PSD workspaces and PDF text processing are full-client/split workspaces with their own
        // command strips. Their HWNDs are siblings of the main toolbar controls,
        // so z-order alone cannot prevent the browsing buttons from painting on
        // top of the editor. Apply the collected hidden state and stop before the
        // normal-image branch can make those controls visible again.
        if (toolbarMode == fasticc::ToolbarLayoutMode::QuickOverlay) {
            // Quick Crop is intentionally a focused, one-shot surface. Keep
            // the editor session and its save/exit transaction alive, but do
            // not project the Full Editor promotion affordance over the image.
            finishLayout();
            return;
        }
        if (toolbarMode == fasticc::ToolbarLayoutMode::QuickEdit) {
            const bool hostExitVisible = !ExternalEditorOwnsFooter();
            if (hostExitVisible) EnsureEditorExitControl();
            const int exitWidth = Ui(54);
            const int edgeInset = Ui(8);
            show(editorExitButton_, hostExitVisible);
            if (hostExitVisible) {
                place(editorExitButton_, static_cast<int>(std::lround(panel.left)) + edgeInset,
                    rowY, exitWidth, buttonSize);
            }
            finishLayout();
            if (!snapshotControls && hostExitVisible && editorExitButton_ && IsWindow(editorExitButton_)) {
                SetWindowPos(editorExitButton_, HWND_TOP, 0, 0, 0, 0,
                    SWP_NOMOVE | SWP_NOSIZE | SWP_SHOWWINDOW | SWP_NOACTIVATE);
            }
            return;
        }
        if (toolbarMode == fasticc::ToolbarLayoutMode::Ocr) {
            finishLayout();
            return;
        }

        if (toolbarMode == fasticc::ToolbarLayoutMode::Edit) {
            EnsureEditorWorkspaceControls();
            const auto shellLayout = CurrentEditorShellLayout();
            const auto inspector = CurrentEditorInspectorLayout(shellLayout);
            if (editActiveTool_ == fasticc::EditTool::CropTransform) {
                editorTransformLastLayoutNeedsFitChoice_ = CurrentTransformResizeNeedsFitChoice();
            }
            const float historyMaximum = EditHistoryMaximumScroll(EditorRect(shellLayout.history),
                editWorkspaceRuntime_.Session().History().size());
            editorInspectorScrollOffset_ = inspector.scrollOffsetPx;
            editHistoryScrollOffset_ = std::clamp(editHistoryScrollOffset_, 0.0f, historyMaximum);
            const bool presentationReady = editWorkspacePresentationReady_;
            const D2D1_RECT_F rail = EditorToolRailAnimatedRect();
            const bool railVisible = presentationReady && !editWorkspaceExitVisualActive_ &&
                rail.right > rail.left && rail.bottom > rail.top;
            const D2D1_RECT_F help = EditorModeGuidanceControlRect(rail);
            const bool helpVisible = railVisible && ModeGuidancePopupAvailable() && help.bottom > help.top;
            if (helpVisible) {
                place(modeHelpButton_, static_cast<int>(std::lround(help.left)),
                    static_cast<int>(std::lround(help.top)),
                    static_cast<int>(std::lround(help.right - help.left)),
                    static_cast<int>(std::lround(help.bottom - help.top)));
            }
            show(modeHelpButton_, helpVisible);
            const int railX = static_cast<int>(std::lround(rail.left + UiF(6.0f)));
            int railY = static_cast<int>(std::lround(rail.top + UiF(5.0f)));
            const int railWidth = std::max(Ui(24), static_cast<int>(std::lround((rail.right - rail.left) - UiF(12.0f))));
            const int toolButtonSize = EditorRailButtonSize(rail);
            const std::array<HWND, 5> railControls = {editorToolAutoButton_, editorToolColorButton_,
                editorToolCropButton_, editorToolMaskButton_, editorToolAnnotationButton_};
            // LayoutToolbarButtons can run during the exit visual.  Do not turn the
            // rail back on when EditorToolRailAnimatedRect intentionally returns an
            // empty rect; otherwise the children are laid out at (6,5) and flash.
            for (HWND control : railControls) show(control, false);
            if (railVisible) {
                for (HWND control : railControls) {
                    const bool fits = railY + toolButtonSize <= static_cast<int>(rail.bottom);
                    if (fits) place(control, railX, railY, railWidth, toolButtonSize);
                    show(control, fits);
                    railY += toolButtonSize + gap;
                }
            }

            // Session actions are anchored to the bottom of the same icon rail.
            show(editorRecoveryButton_, false);
            const std::array<HWND, 4> actions{editorSaveButton_, editorSaveCopyButton_, editorFitButton_, editorExitButton_};
            int actionY = static_cast<int>(rail.bottom) - Ui(8) -
                static_cast<int>(actions.size()) * (toolButtonSize + gap) + gap;
            for (HWND control : actions) {
                const bool fits = railVisible && actionY >= railY - gap;
                place(control, railX, actionY, railWidth, toolButtonSize);
                show(control, fits);
                actionY += toolButtonSize + gap;
            }

            // Undo and Redo buttons placed in the top-right of the inspector header
            const auto inspectorHeader = shellLayout.inspector;
            if (FullEditorVisible() && editorInspectorVisible_ && inspectorHeader.right > inspectorHeader.left && presentationReady) {
                const int headerBtnSize = Ui(28);
                const int headerBtnY = static_cast<int>(std::lround(inspectorHeader.top + UiF(6.0f)));
                const int redoX = static_cast<int>(std::lround(inspectorHeader.right - UiF(10.0f))) - headerBtnSize;
                const int undoX = redoX - headerBtnSize - Ui(4);
                place(editorRedoButton_, redoX, headerBtnY, headerBtnSize, headerBtnSize);
                place(editorUndoButton_, undoX, headerBtnY, headerBtnSize, headerBtnSize);
                show(editorRedoButton_, true);
                show(editorUndoButton_, true);
            } else {
                show(editorRedoButton_, false);
                show(editorUndoButton_, false);
            }

            const auto placeInspectorControl = [&](HWND control, const fasticc::ToolbarRectF& bounds, bool visible) {
                if (!control) return;
                const int left = static_cast<int>(std::lround(bounds.left));
                const int top = static_cast<int>(std::lround(bounds.top));
                const int right = static_cast<int>(std::lround(bounds.right));
                const int bottom = static_cast<int>(std::lround(bounds.bottom));
                place(control, left, top, right - left, bottom - top);
                show(control, presentationReady && visible);
            };
            if (editorInspectorVisible_ && inspector.viewport.right > inspector.viewport.left &&
                inspector.viewport.bottom > inspector.viewport.top) {
                switch (editActiveTool_) {
                    case fasticc::EditTool::CropTransform: EnsureCustomCropControls(); break;
                    case fasticc::EditTool::Mask: EnsureChromaControls(); break;
                    case fasticc::EditTool::Annotation: EnsureRedactControls(); break;
                    default: break;
                }
                for (const auto& row : inspector.parameters) {
                    const auto& widgets = editorParameterWidgets_[static_cast<std::size_t>(row.kind)];
                    placeInspectorControl(EditorControlForParameter(row.kind), row.label, row.visible);
                    placeInspectorControl(widgets.value, row.value, row.visible);
                    // A narrow Color Adjustment row can wrap its resident
                    // slider without entering the legacy expanded-detail state.
                    if (row.sliderInline || row.expanded || row.sliderVisible) {
                        placeInspectorControl(widgets.slider, row.slider, row.sliderVisible);
                    }
                    if (row.expandedDetailsVisible) {
                        placeInspectorControl(widgets.collapse, row.collapse, true);
                        placeInspectorControl(widgets.minimum, row.minimum, true);
                        placeInspectorControl(widgets.maximum, row.maximum, true);
                    }
                }
                for (const auto& action : inspector.actions)
                    placeInspectorControl(EditorControlForInspectorAction(action.id), action.bounds, action.visible);

                if (inspector.scrollbarVisible) {
                    placeInspectorControl(editorInspectorScrollBar_, inspector.scrollbar, true);
                    UpdateEditorPaneScrollInfo(editorInspectorScrollBar_, inspector.maximumScrollOffsetPx,
                        inspector.scrollOffsetPx, inspector.scrollbar.bottom - inspector.scrollbar.top);
                }
            }

            const auto& historyPanel = shellLayout.history;
            const float historyTop = historyPanel.top + UiF(4.0f);
            const float historyBottom = historyPanel.bottom - UiF(4.0f);
            const bool historyScrollbarVisible = FullEditorVisible() && presentationReady && editorInspectorVisible_ &&
                historyMaximum > 0.0f && historyBottom - historyTop >= UiF(24.0f);
            if (historyScrollbarVisible) {
                place(editorHistoryScrollBar_, static_cast<int>(std::lround(historyPanel.right - UiF(16.0f))),
                    static_cast<int>(std::lround(historyTop)), Ui(12),
                    static_cast<int>(std::lround(historyBottom - historyTop)));
                UpdateEditorPaneScrollInfo(editorHistoryScrollBar_, historyMaximum, editHistoryScrollOffset_,
                    historyBottom - historyTop);
            }
            show(editorHistoryScrollBar_, historyScrollbarVisible);
            finishLayout();
            if (presentationReady && editorInspectorVisible_ && editActiveTool_ == fasticc::EditTool::CropTransform) {
                // Direct-C creates these child HWNDs before frame zero. Keep the
                // entire crop row in one z-order cohort after final placement so
                // a stale sibling HWND cannot cover Confirm/Cancel or an edit box.
                for (HWND edit : {cropPixelWidthEdit_, cropPixelHeightEdit_, transformDpiEdit_,
                        transformResizeWidthEdit_, transformResizeHeightEdit_,
                        transformExpandWidthEdit_, transformExpandHeightEdit_,
                        transformExpandTopEdit_, transformExpandBottomEdit_,
                        transformExpandLeftEdit_, transformExpandRightEdit_}) {
                    if (edit && IsWindow(edit)) {
                        fasticc::SetCenteredEditRoundedBorderBaseColor(edit, qiewer::editorshell::kSurfaceCard);
                    }
                }
                for (HWND control : {cropAspectButton_, cropPixelWidthEdit_, cropAspectLockButton_,
                        cropPixelHeightEdit_, editorCropFlipHorizontalButton_, editorCropFlipVerticalButton_,
                        editorCropResetButton_, editorCropClearAppliedButton_, editorCropCancelButton_, editorCropConfirmButton_,
                        transformTabCropButton_, transformTabFixedSizeButton_, transformTabExpandButton_,
                        transformUnitButton_, transformDpiEdit_, transformPresetButton_, transformSwapOrientationButton_,
                        transformResizeWidthEdit_, transformResizeLockButton_, transformResizeHeightEdit_,
                        transformFitContainButton_, transformFitCoverButton_,
                        transformExpandWidthEdit_, transformExpandHeightEdit_,
                        transformExpandTopEdit_, transformExpandBottomEdit_, transformExpandLeftEdit_, transformExpandRightEdit_,
                        transformExpandBgTransparentButton_, transformExpandBgWhiteButton_, transformExpandBgColorButton_,
                        transformApplyButton_}) {
                    if (!control || !IsWindow(control) || !IsWindowVisible(control)) continue;
                    SetWindowPos(control, HWND_TOP, 0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                    InvalidateRect(control, nullptr, FALSE);
                }
            }
            if (presentationReady && editorInspectorVisible_ && editActiveTool_ == fasticc::EditTool::Mask) {
                for (HWND edit : {chromaToleranceEdit_, chromaConnectivityEdit_}) {
                    if (edit && IsWindow(edit)) {
                        fasticc::SetCenteredEditRoundedBorderBaseColor(edit, qiewer::editorshell::kSurfaceCard);
                        SetWindowPos(edit, HWND_TOP, 0, 0, 0, 0,
                            SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                        InvalidateRect(edit, nullptr, FALSE);
                    }
                }
            }
            if (presentationReady && editorInspectorVisible_) {
                for (HWND control : {editorUndoButton_, editorRedoButton_}) {
                    if (!control || !IsWindow(control)) continue;
                    SetWindowPos(control, HWND_TOP, 0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
                }
            }
            return;
        }

        if (toolbarMode == fasticc::ToolbarLayoutMode::PdfReading ||
            toolbarMode == fasticc::ToolbarLayoutMode::PdfPageSelection) {
            EnsurePdfControls();
            const int panelWidth = std::max(1, static_cast<int>(std::lround(panel.right - panel.left)));
            auto compressedWidths = [&](std::initializer_list<int> dips, int minimumDip = 26) {
                std::vector<int> widths;
                widths.reserve(dips.size());
                int desired = 0;
                for (const int dip : dips) { widths.push_back(Ui(dip)); desired += Ui(dip); }
                desired += gap * std::max(0, static_cast<int>(dips.size()) - 1);
                const int available = std::max(Ui(80), panelWidth - Ui(10));
                if (desired > available) {
                    const float scale = static_cast<float>(available - gap * std::max(0, static_cast<int>(dips.size()) - 1)) /
                        static_cast<float>(std::max(1, desired - gap * std::max(0, static_cast<int>(dips.size()) - 1)));
                    for (auto& width : widths) width = std::max(Ui(minimumDip), static_cast<int>(std::floor(width * scale)));
                }
                return widths;
            };
            auto placeCentered = [&](const std::vector<HWND>& controls, const std::vector<int>& widths, int y) {
                int total = gap * std::max(0, static_cast<int>(controls.size()) - 1);
                for (const int width : widths) total += width;
                const auto groupBoundary = [&](std::size_t n) {
                    if (n + 1 >= controls.size()) return false;
                    const HWND next = controls[n + 1];
                    return next == pdfSpreadButton_ || next == pdfOcrButton_ ||
                        next == pdfSelectionExportAllButton_ || next == pdfSendPhotoshopButton_;
                };
                int groups = 0;
                for (std::size_t n = 0; n < controls.size(); ++n) groups += groupBoundary(n) ? 1 : 0;
                const bool reserveHelp = ModeGuidancePopupAvailable() && !BuildModeGuidanceText().empty();
                const int groupedGap = adaptiveGroupGap(total, groups, reserveHelp);
                total += (groupedGap - gap) * groups;
                int x = static_cast<int>(std::lround((panel.left + panel.right - total) * 0.5f));
                for (std::size_t n = 0; n < controls.size(); ++n) {
                    show(controls[n], true);
                    if (controls[n] == pdfPageEdit_) {
                        const int editH = Ui(qiewer::editorshell::kInputHeight);
                        const int ey = y + (buttonSize - editH) / 2;
                        place(controls[n], x, ey, widths[n], editH);
                    } else if (controls[n] == pdfPageTotalLabel_) {
                        const int labelH = Ui(24);
                        const int ly = y + (buttonSize - labelH) / 2;
                        place(controls[n], x, ly, widths[n], labelH);
                    } else {
                        place(controls[n], x, y, widths[n], buttonSize);
                    }
                    x += widths[n] + (groupBoundary(n) ? groupedGap : gap);
                }
            };
            if (pdfRuntime_.PageSelectionActive()) {
                const std::vector<HWND> topControls{pdfSelectAllButton_, pdfSelectNoneButton_, pdfSelectInvertButton_, pdfSelectionStatusButton_};
                const D2D1_RECT_F top = PdfSelectionOptionPanelRect();
                const int topY = static_cast<int>(std::lround(top.top + UiF(5.0f)));
                const int topAvailable = std::max(1, static_cast<int>(std::lround(top.right - top.left - UiF(10.0f))));
                std::vector<int> topWidths{buttonSize, buttonSize, buttonSize, Ui(90)};
                int topDesired = topWidths[0] + topWidths[1] + topWidths[2] + topWidths[3] + gap * 3;
                if (topDesired > topAvailable) {
                    const float scale = static_cast<float>(topAvailable - gap * 3) / static_cast<float>(std::max(1, topDesired - gap * 3));
                    for (auto& w : topWidths) w = std::max(Ui(24), static_cast<int>(std::floor(w * scale)));
                }
                int totalTop = gap * 3; for (int w : topWidths) totalTop += w;
                int tx = static_cast<int>(std::lround((top.left + top.right - totalTop) * 0.5f));
                for (std::size_t n = 0; n < topControls.size(); ++n) {
                    show(topControls[n], true);
                    place(topControls[n], tx, topY, topWidths[n], buttonSize);
                    tx += topWidths[n] + gap;
                }
                const std::vector<HWND> bottomControls{
                    pdfSelectionCancelButton_, pdfSelectionExportAllButton_, pdfSelectionExportSelectedButton_,
                    pdfSendPhotoshopButton_, pdfSelectionSendButton_};
                const auto bottomWidths = compressedWidths({kButtonSize, kButtonSize, kButtonSize, kButtonSize, kButtonSize});
                placeCentered(bottomControls, bottomWidths, rowY);
            } else {
                if (pdfExpanded) {
                    const int upperY = static_cast<int>(std::lround(panel.top + UiF(5.0f)));
                    const std::vector<HWND> upper{pdfPreviousButton_, pdfPageEdit_, pdfPageTotalLabel_, pdfNextButton_, pdfZoomRatioButton_};
                    const auto upperW = compressedWidths({kButtonSize, 34, 30, kButtonSize, kPdfZoomControlWidth}, 24);
                    placeCentered(upper, upperW, upperY);
                    const std::vector<HWND> lower{pdfSpreadButton_, pdfSearchButton_, pdfOcrButton_, pdfExportButton_};
                    const auto lowerW = compressedWidths({kButtonSize, kButtonSize, kButtonSize, kButtonSize});
                    placeCentered(lower, lowerW, rowY);
                } else {
                    const std::vector<HWND> controls{pdfPreviousButton_, pdfPageEdit_, pdfPageTotalLabel_, pdfNextButton_, pdfZoomRatioButton_, pdfSpreadButton_, pdfSearchButton_, pdfOcrButton_, pdfExportButton_};
                    const auto widths = compressedWidths({kButtonSize, 36, 32, kButtonSize, kPdfZoomControlWidth, kButtonSize, kButtonSize, kButtonSize, kButtonSize});
                    placeCentered(controls, widths, rowY);
                }
                if (pdfRuntime_.SearchPanelActive()) {
                    for (HWND control : {pdfSearchEdit_, pdfSearchGoButton_, pdfSearchCloseButton_}) show(control, true);
                    const D2D1_RECT_F searchPanel = PdfSearchPanelRect();
                    const int sy = static_cast<int>(std::lround(searchPanel.top + UiF(7.0f)));
                    const int panelPixels = std::max(Ui(100), static_cast<int>(std::lround(searchPanel.right - searchPanel.left - UiF(14.0f))));
                    const int searchButtonSize = Ui(30);
                    const int editW = panelPixels - 2 * (searchButtonSize + gap);
                    int sx = static_cast<int>(std::lround(searchPanel.left + UiF(7.0f)));
                    place(pdfSearchEdit_, sx, sy, editW, searchButtonSize); sx += editW + gap;
                    place(pdfSearchGoButton_, sx, sy, searchButtonSize, searchButtonSize); sx += searchButtonSize + gap;
                    place(pdfSearchCloseButton_, sx, sy, searchButtonSize, searchButtonSize);
                }
            }
            finishLayout();
            return;
        }

        if (advancedPreview) {
            const auto profile = advancedPreviewHost_.AdvancedActive()
                ? advancedPreviewHost_.ToolbarProfile()
                : (advancedPreviewPendingMode_ == qiewer::preview::AdvancedPreviewMode::Hdr360
                    ? qiewer::preview::PreviewToolbarProfile::Hdr360
                    : (advancedPreviewPendingMode_ == qiewer::preview::AdvancedPreviewMode::PbrMaterial
                        ? qiewer::preview::PreviewToolbarProfile::Pbr
                        : qiewer::preview::PreviewToolbarProfile::Model));
            std::vector<HWND> row;
            row.reserve(10u);
            // A 3D model is a standalone file viewer, like PDF: there is no
            // "exit back to image viewer" state and no in-viewer file switch.
            // HDR/PBR remain explicit advanced modes and keep their existing
            // Exit/Open controls.
            if (profile != qiewer::preview::PreviewToolbarProfile::Model) {
                row.insert(row.end(), {previewExitButton_, previewOpenButton_});
            }
            if (profile == qiewer::preview::PreviewToolbarProfile::Pbr) {
                row.insert(row.end(), {previewSphereButton_, previewPlaneButton_, previewCubeButton_,
                    previewCylinderButton_, previewPbrControlsButton_, previewFitButton_, previewResetButton_,
                    previewEnvironmentButton_});
            } else if (profile == qiewer::preview::PreviewToolbarProfile::Hdr360) {
                row.insert(row.end(), {previewToggle360Button_, previewResetButton_});
            } else {
                if (modeHelpButton_ && settings_.showModeHelpButton &&
                    ModeGuidancePopupAvailable() && !BuildModeGuidanceText().empty()) {
                    row.push_back(modeHelpButton_);
                }
                row.insert(row.end(), {previewFitButton_, previewResetButton_, previewEnvironmentButton_,
                    previewWireframeButton_, previewXRayButton_, previewMaterialButton_});
            }
            const auto startsGroup = [&](HWND control) {
                return control == previewSphereButton_ || control == previewToggle360Button_ ||
                    control == previewPbrControlsButton_ || control == previewFitButton_ ||
                    control == previewEnvironmentButton_ || control == previewWireframeButton_;
            };
            int groups = 0;
            for (std::size_t i = 1; i < row.size(); ++i) if (startsGroup(row[i])) ++groups;
            const int baseWidth = static_cast<int>(row.size()) * (buttonSize + gap) - gap;
            const int extra = groups ? std::clamp((static_cast<int>(panel.right - panel.left) -
                baseWidth - buttonSize - gap - Ui(12)) / groups, 0, Ui(7)) : 0;
            const int rowWidth = baseWidth + groups * extra;
            int x = static_cast<int>(std::lround((panel.left + panel.right - rowWidth) * 0.5f));
            for (std::size_t i = 0; i < row.size(); ++i) {
                HWND control = row[i];
                if (i != 0 && startsGroup(control)) x += extra;
                show(control, true);
                place(control, x, rowY, buttonSize, buttonSize);
                x += buttonSize + gap;
            }
            finishLayout();
            return;
        }

        if (chroma) {
            // Stable primary row: the controls do not jump when a sample becomes pending.
            for (HWND control : {chromaExitButton_, chromaGlobalButton_, chromaLocalButton_, chromaAddButton_, chromaSubtractButton_,
                    chromaCancelSampleButton_, chromaApplySampleButton_, chromaParametersButton_, chromaFinishButton_}) show(control, true);
            const int globalW = std::max(Ui(74), MeasureControlButtonTextWidth(L"全图同色") + Ui(14));
            const int localW = std::max(Ui(74), MeasureControlButtonTextWidth(L"相连区域") + Ui(14));
            const int widths[] = {Ui(50), globalW, localW, Ui(48), Ui(48), Ui(56), Ui(56), Ui(52), Ui(52)};
            int rowWidth = 0;
            for (int width : widths) rowWidth += width;
            const int groupGap = adaptiveGroupGap(rowWidth + gap * 8, 3);
            rowWidth += gap * 5 + groupGap * 3;
            int x = static_cast<int>(std::lround((panel.left + panel.right - rowWidth) * 0.5f));
            place(chromaExitButton_, x, rowY, widths[0], buttonSize); x += widths[0] + groupGap;
            place(chromaGlobalButton_, x, rowY, widths[1], buttonSize); x += widths[1] + gap;
            place(chromaLocalButton_, x, rowY, widths[2], buttonSize); x += widths[2] + groupGap;
            place(chromaAddButton_, x, rowY, widths[3], buttonSize); x += widths[3] + gap;
            place(chromaSubtractButton_, x, rowY, widths[4], buttonSize); x += widths[4] + groupGap;
            place(chromaCancelSampleButton_, x, rowY, widths[5], buttonSize); x += widths[5] + gap;
            place(chromaApplySampleButton_, x, rowY, widths[6], buttonSize); x += widths[6] + gap;
            place(chromaParametersButton_, x, rowY, widths[7], buttonSize); x += widths[7] + gap;
            place(chromaFinishButton_, x, rowY, widths[8], buttonSize);

            if (chromaParametersVisible_) {
                for (HWND control : {chromaToleranceScrubButton_, chromaToleranceEdit_, chromaConnectivityScrubButton_,
                        chromaConnectivityEdit_, chromaSwatchButton_, chromaBackgroundTransparentButton_, chromaBackgroundColorButton_}) show(control, true);
                for (HWND edit : {chromaToleranceEdit_, chromaConnectivityEdit_}) {
                    if (edit && IsWindow(edit)) {
                        fasticc::SetCenteredEditRoundedBorderBaseColor(edit, RGB(246, 246, 246));
                    }
                }
                SetControlTextIfChanged(chromaToleranceScrubButton_, L"容差");
                SetControlTextIfChanged(chromaConnectivityScrubButton_, L"连通限制");
                const int parameterY = static_cast<int>(std::lround(panel.top + UiF(5.0f)));
                const int tolLabelW = std::max(Ui(46), MeasureControlButtonTextWidth(L"容差") + Ui(14));
                const int connLabelW = std::max(Ui(70), MeasureControlButtonTextWidth(L"连通限制") + Ui(14));
                const int bgTransW = std::max(Ui(58), MeasureControlButtonTextWidth(L"透明") + Ui(28));
                const int bgColorW = std::max(Ui(60), MeasureControlButtonTextWidth(L"颜色") + Ui(30));
                const int baseWidth = tolLabelW + connLabelW + Ui(42) * 2 + Ui(30) + bgTransW + bgColorW + gap * 3 + groupGap * 3;
                const int extra = std::clamp((static_cast<int>(panel.right - panel.left) - baseWidth - Ui(16)) / 2, 0, Ui(90));
                const int pWidths[] = {tolLabelW + extra, Ui(42), connLabelW + extra, Ui(42), Ui(30), bgTransW, bgColorW};
                const int parameterWidth = pWidths[0] + pWidths[1] + pWidths[2] + pWidths[3] + pWidths[4] + pWidths[5] + pWidths[6] + gap * 3 + groupGap * 3;
                int px = static_cast<int>(std::lround((panel.left + panel.right - parameterWidth) * 0.5f));
                place(chromaToleranceScrubButton_, px, parameterY, pWidths[0], buttonSize); px += pWidths[0] + gap;
                place(chromaToleranceEdit_, px, parameterY + (buttonSize - Ui(qiewer::editorshell::kInputHeight)) / 2, pWidths[1], Ui(qiewer::editorshell::kInputHeight)); px += pWidths[1] + groupGap;
                place(chromaConnectivityScrubButton_, px, parameterY, pWidths[2], buttonSize); px += pWidths[2] + gap;
                place(chromaConnectivityEdit_, px, parameterY + (buttonSize - Ui(qiewer::editorshell::kInputHeight)) / 2, pWidths[3], Ui(qiewer::editorshell::kInputHeight)); px += pWidths[3] + groupGap;
                place(chromaSwatchButton_, px, parameterY + Ui(2), pWidths[4], Ui(30)); px += pWidths[4] + groupGap;
                place(chromaBackgroundTransparentButton_, px, parameterY, pWidths[5], buttonSize); px += pWidths[5] + gap;
                place(chromaBackgroundColorButton_, px, parameterY, pWidths[6], buttonSize);
            }
            finishLayout();
            return;
        }

        if (sequenceActive) {
            for (HWND control : {settingsButton_, sequenceButton_, openButton_, buttons_[0], sequencePlayButton_, buttons_[1],
                    frameEdit_, frameTotalLabel_, fpsEdit_, fpsLabel_, sequenceLoopButton_}) show(control, true);
            const int baseWidth = buttonSize * 7 + gap * 8 + Ui(48) + Ui(48) + Ui(42) + Ui(30);
            const int groupGap = adaptiveGroupGap(baseWidth, 2);
            const int rowWidth = baseWidth + (groupGap - gap) * 2;
            int x = static_cast<int>(std::lround((panel.left + panel.right - rowWidth) * 0.5f));
            // Same left-side utility language as normal browsing: Settings | Sequence | Open | player...
            place(settingsButton_, x, rowY, buttonSize, buttonSize); x += buttonSize + gap;
            place(sequenceButton_, x, rowY, buttonSize, buttonSize); x += buttonSize + gap;
            place(openButton_, x, rowY, buttonSize, buttonSize); x += buttonSize + groupGap;
            place(buttons_[0], x, rowY, buttonSize, buttonSize); x += buttonSize + gap;
            place(sequencePlayButton_, x, rowY, buttonSize, buttonSize); x += buttonSize + gap;
            place(buttons_[1], x, rowY, buttonSize, buttonSize); x += buttonSize + groupGap;
            place(frameEdit_, x, rowY + (buttonSize - Ui(qiewer::editorshell::kInputHeight)) / 2, Ui(48), Ui(qiewer::editorshell::kInputHeight)); x += Ui(48);
            place(frameTotalLabel_, x, rowY + (buttonSize - Ui(24)) / 2, Ui(48), Ui(24)); x += Ui(48) + gap;
            place(fpsEdit_, x, rowY + (buttonSize - Ui(qiewer::editorshell::kInputHeight)) / 2, Ui(42), Ui(qiewer::editorshell::kInputHeight)); x += Ui(42);
            place(fpsLabel_, x, rowY + (buttonSize - Ui(24)) / 2, Ui(30), Ui(24)); x += Ui(30) + gap;
            place(sequenceLoopButton_, x, rowY, buttonSize, buttonSize);
            finishLayout();
            return;
        }

        if (redact) {
            EnsureRedactControls();
            const bool brushSelected = redactTool_ == fasticc::RedactToolKind::Brush;
            for (HWND control : {redactExitButton_, redactConfirmButton_, redactFillButton_, redactRectButton_, redactLassoButton_, redactBrushButton_}) show(control, true);
            show(redactBrushSizeButton_,brushSelected);
            show(redactEraserSizeEdit_,brushSelected);
            if (brushSelected && GetFocus()!=redactEraserSizeEdit_) SyncAnnotationEraserSizeText();
            const int exitWidth = Ui(50);
            const int fillWidth = Ui(48);
            const int toolWidth = Ui(52);
            const int sizeWidth = Ui(118);
            const int confirmWidth = Ui(54);
            const int groups = brushSelected ? 4 : 3;
            int baseWidth = exitWidth + fillWidth + toolWidth * 3 + confirmWidth + gap * 5;
            if (brushSelected) baseWidth += sizeWidth + Ui(56) + gap * 2;
            const int groupGap = adaptiveGroupGap(baseWidth, groups);
            const int rowWidth = baseWidth + (groupGap - gap) * groups;
            int x = static_cast<int>(std::lround((panel.left + panel.right - rowWidth) * 0.5f));
            place(redactExitButton_, x, rowY, exitWidth, buttonSize); x += exitWidth + groupGap;
            place(redactFillButton_, x, rowY, fillWidth, buttonSize); x += fillWidth + groupGap;
            place(redactRectButton_, x, rowY, toolWidth, buttonSize); x += toolWidth + gap;
            place(redactLassoButton_, x, rowY, toolWidth, buttonSize); x += toolWidth + gap;
            place(redactBrushButton_, x, rowY, toolWidth, buttonSize); x += toolWidth + groupGap;
            if (brushSelected) {
                place(redactBrushSizeButton_,x,rowY,sizeWidth,buttonSize);
                x+=sizeWidth+gap;
                place(redactEraserSizeEdit_,x,rowY+(buttonSize-Ui(qiewer::editorshell::kInputHeight))/2,Ui(56),Ui(qiewer::editorshell::kInputHeight));
                x+=Ui(56)+groupGap;
            }
            place(redactConfirmButton_, x, rowY, confirmWidth, buttonSize);
            finishLayout();
            return;
        }

        if (toolbarMode == fasticc::ToolbarLayoutMode::Crop) {
            EnsureCustomCropControls();
            show(customCropConfirmButton_, true);
            show(customCropCancelButton_, true);
            // Open belongs to the same centered row as the crop actions.
            show(openButton_, true);
            for (HWND control : {cropAspectButton_, cropPixelWidthEdit_, cropAspectLockButton_,
                    cropPixelHeightEdit_}) show(control, true);
            for (HWND edit : {cropPixelWidthEdit_, cropPixelHeightEdit_}) {
                if (edit && IsWindow(edit)) {
                    fasticc::SetCenteredEditRoundedBorderBaseColor(edit, RGB(246, 246, 246));
                }
            }
            SetControlTextIfChanged(customCropConfirmButton_, L"确认");
            std::vector<int> widths{
                Ui(58), Ui(88), Ui(58), Ui(28), Ui(58), Ui(88)};
            const int fixedWidth = gap * 6 + buttonSize;
            int desiredWidth = fixedWidth;
            for (const int width : widths) desiredWidth += width;
            // Account for the Open control and the help utility that
            // finishLayout() adds before centering the actual visible row.
            const int availableWidth = std::max(0,
                static_cast<int>(std::floor(panel.right - panel.left)) - Ui(12) - buttonSize - gap);
            if (desiredWidth > availableWidth) {
                const int availableForControls = std::max(0, availableWidth - fixedWidth);
                const float scale = static_cast<float>(availableForControls) /
                    static_cast<float>(std::max(1, desiredWidth - fixedWidth));
                for (auto& width : widths) {
                    const int minimum = std::min(width, std::max(Ui(34), 1));
                    width = std::max(minimum, static_cast<int>(std::floor(width * scale)));
                }
            }
            int baseWidth = fixedWidth;
            for (const int width : widths) baseWidth += width;
            const int groupGap = adaptiveGroupGap(baseWidth, 2);
            const int rowWidth = baseWidth + (groupGap - gap) * 2;
            int x = static_cast<int>(std::lround((panel.left + panel.right - rowWidth) * 0.5f));
            place(openButton_, x, rowY, buttonSize, buttonSize); x += buttonSize + gap;
            std::size_t wi = 0u;
            place(customCropCancelButton_, x, rowY, widths[wi], buttonSize); x += widths[wi++] + groupGap;
            place(cropAspectButton_, x, rowY, widths[wi], buttonSize); x += widths[wi++] + gap;
            place(cropPixelWidthEdit_, x, rowY, widths[wi], buttonSize); x += widths[wi++] + gap;
            place(cropAspectLockButton_, x, rowY, widths[wi], buttonSize); x += widths[wi++] + gap;
            place(cropPixelHeightEdit_, x, rowY, widths[wi], buttonSize); x += widths[wi++] + groupGap;
            place(customCropConfirmButton_, x, rowY, widths[wi], buttonSize);
            finishLayout();
            return;
        }

        if (compareWorkspace) {
            for (HWND control : {compareExitButton_, compareLayoutSingleFlipButton_, compareLayoutTwoVerticalButton_,
                    compareLayoutTwoHorizontalButton_, compareLayoutThreeColumnsButton_, compareLayoutFourGridButton_,
                    compareSyncButton_, compareFollowButton_, thumbnailListButton_, compareCandidateStripButton_}) show(control, true);
            SetControlTextIfChanged(compareSyncButton_, L"同步");
            SetControlTextIfChanged(compareFollowButton_, L"跟随");
            SetControlTextIfChanged(compareCandidateStripButton_, L"");
            const int exitWidth = Ui(44);
            const int singleWidth = Ui(32);
            const int segInnerW = Ui(36);
            const int segInnerH = Ui(24);
            const int segInnerGap = Ui(2);
            const int segPad = Ui(3);
            const int actionH = Ui(26);
            const int actionY = rowY + std::max(0, (buttonSize - actionH) / 2);
            const int segY = rowY + std::max(0, (buttonSize - segInnerH) / 2);
            const int syncWidth = std::max(Ui(64), MeasureControlButtonTextWidth(L"同步") + Ui(16));
            const int followWidth = std::max(Ui(72), MeasureControlButtonTextWidth(L"跟随") + Ui(16));
            const int stripWidth = Ui(33);
            const int segGroupW = segInnerW * 4 + segInnerGap * 3;
            const int baseWidth = exitWidth + singleWidth + segGroupW + segPad * 2 +
                syncWidth + followWidth + stripWidth * 2 + gap * 6;
            const int extra = std::clamp((static_cast<int>(panel.right - panel.left) -
                baseWidth - buttonSize - gap - Ui(12)) / 3, 0, Ui(7));
            const int rowWidth = baseWidth + extra * 3;
            int x = static_cast<int>(std::lround((panel.left + panel.right - rowWidth) * 0.5f));
            place(compareExitButton_, x, actionY, exitWidth, actionH); x += exitWidth + gap + extra;
            place(compareLayoutSingleFlipButton_, x, actionY, singleWidth, actionH); x += singleWidth + gap + segPad;
            for (HWND control : {compareLayoutTwoVerticalButton_, compareLayoutTwoHorizontalButton_,
                    compareLayoutThreeColumnsButton_, compareLayoutFourGridButton_}) {
                place(control, x, segY, segInnerW, segInnerH); x += segInnerW + segInnerGap;
            }
            x += (gap - segInnerGap) + segPad + extra;
            place(compareSyncButton_, x, actionY, syncWidth, actionH); x += syncWidth + gap;
            place(compareFollowButton_, x, actionY, followWidth, actionH); x += followWidth + gap + extra;
            place(thumbnailListButton_, x, actionY, stripWidth, actionH); x += stripWidth + gap;
            place(compareCandidateStripButton_, x, actionY, stripWidth, actionH);
            RefreshCompareLayoutButtonVisuals();
            finishLayout();
            return;
        }

        if (compression) {
            show(compressionSaveButton_, true);
            show(compressionCopyButton_, true);
            show(compressionCancelButton_, true);
            const auto* saveLabel = CurrentCompressionSavePresentation().button;
            constexpr auto copyLabel = L"创建副本";
            SetControlTextIfChanged(compressionSaveButton_, saveLabel);
            SetControlTextIfChanged(compressionCopyButton_, copyLabel);
            SetControlTextIfChanged(compressionCancelButton_, L"取消");
            const int actionWidth = std::max(Ui(88),
                std::max(MeasureControlButtonTextWidth(saveLabel),
                    MeasureControlButtonTextWidth(copyLabel)) + Ui(20));
            const int cancelWidth = Ui(62);
            const int baseWidth = actionWidth * 2 + cancelWidth + gap * 2;
            const int groupGap = adaptiveGroupGap(baseWidth, 1);
            const int rowWidth = baseWidth + groupGap - gap;
            int x = static_cast<int>(std::lround((panel.left + panel.right - rowWidth) * 0.5f));
            // Keep the primary Save action first, Create Copy secondary, and
            // Cancel visually separated at the end of the action group.
            place(compressionSaveButton_, x, rowY, actionWidth, buttonSize); x += actionWidth + gap;
            place(compressionCopyButton_, x, rowY, actionWidth, buttonSize); x += actionWidth + groupGap;
            place(compressionCancelButton_, x, rowY, cancelWidth, buttonSize);
            finishLayout();
            return;
        }

        if (split) {
            for (HWND control : {splitLongButton_, splitWideButton_, splitGridButton_, splitRowsEdit_, splitMultiplyLabel_, splitColsEdit_,
                    splitUndoButton_, splitCancelButton_, splitConfirmButton_}) show(control, true);
            const bool showRedetect = SplitRedetectNeeded();
            show(splitRedetectButton_, showRedetect);
            const int modeWidth = Ui(46);
            const int segInnerGap = Ui(2);
            const int segPad = Ui(3);
            const int segH = Ui(24);
            const int segY = rowY + std::max(0, (buttonSize - segH) / 2);
            const int editWidth = Ui(42);
            const int multiplyWidth = Ui(14);
            const int editH = Ui(qiewer::editorshell::kInputHeight - 2);
            const int editY = rowY + std::max(0, (buttonSize - editH) / 2);
            const int actionH = Ui(30);
            const int actionY = rowY + std::max(0, (buttonSize - actionH) / 2);
            const int redetectWidth = Ui(72);
            const int undoWidth = Ui(46);
            const int cancelWidth = Ui(46);
            const int confirmWidth = Ui(96);
            const int confirmH = Ui(32);
            const int confirmY = rowY + std::max(0, (buttonSize - confirmH) / 2);
            int baseWidth = modeWidth * 3 + segInnerGap * 2 + segPad * 2 +
                editWidth + multiplyWidth + editWidth + Ui(2) * 2 + gap * 4 +
                undoWidth + cancelWidth + confirmWidth;
            if (showRedetect) baseWidth += redetectWidth + gap;
            const int groupGap = adaptiveGroupGap(baseWidth, 2);
            const int rowWidth = baseWidth + (groupGap - gap) * 2;
            int x = static_cast<int>(std::lround((panel.left + panel.right - rowWidth) * 0.5f));
            x += segPad;
            place(splitLongButton_, x, segY, modeWidth, segH); x += modeWidth + segInnerGap;
            place(splitWideButton_, x, segY, modeWidth, segH); x += modeWidth + segInnerGap;
            place(splitGridButton_, x, segY, modeWidth, segH); x += modeWidth + segPad + groupGap;
            x += Ui(2);
            place(splitRowsEdit_, x, editY, editWidth, editH); x += editWidth;
            place(splitMultiplyLabel_, x, editY, multiplyWidth, editH); x += multiplyWidth;
            place(splitColsEdit_, x, editY, editWidth, editH); x += editWidth + Ui(2) + groupGap;
            if (showRedetect) {
                place(splitRedetectButton_, x, actionY, redetectWidth, actionH); x += redetectWidth + gap;
            }
            place(splitUndoButton_, x, actionY, undoWidth, actionH); x += undoWidth + gap;
            place(splitCancelButton_, x, actionY, cancelWidth, actionH); x += cancelWidth + gap;
            place(splitConfirmButton_, x, confirmY, confirmWidth, confirmH);
            finishLayout();
            return;
        }

        if (collage) {
            EnsureCollageControls();
            const auto kind = collageSession_.Style().kind;
            const bool isGrid = kind == fasticc::CollageLayoutKind::Grid;
            const bool isSmart = kind == fasticc::CollageLayoutKind::Smart;
            for (HWND control : {collageSmartButton_, collageGridButton_, collageLongButton_, collageWideButton_,
                    collageOutputWidthEdit_, collageOutputMultiplyLabel_, collageOutputHeightEdit_, collageSizeAutoButton_,
                    collageAddButton_, collageGapButton_, collageBackgroundButton_,
                    collageUndoButton_, collageCancelButton_, collageExportButton_}) {
                show(control, true);
            }
            for (HWND control : {collageRowsEdit_, collageMultiplyLabel_, collageColsEdit_, collageGridRatioButton_}) {
                show(control, isGrid);
            }
            for (HWND edit : {collageRowsEdit_, collageColsEdit_, collageOutputWidthEdit_, collageOutputHeightEdit_}) {
                if (edit && IsWindow(edit)) {
                    fasticc::SetCenteredEditRoundedBorderBaseColor(edit, RGB(246, 246, 246));
                }
            }
            show(collageVariantButton_, isSmart);
            show(collageReorderButton_, isSmart);

            const int modeW = Ui(54);
            const int modeH = Ui(23);
            const int modeGap = Ui(2);
            const int editW = Ui(38);
            const int mulW = Ui(14);
            const int outW = Ui(68);
            const int outMulW = Ui(14);
            const int row2H = Ui(qiewer::editorshell::kInputHeight);
            const int editH2 = Ui(qiewer::editorshell::kInputHeight - 2);
            const int autoW = std::max(Ui(45), MeasureControlButtonTextWidth(L"自动") + Ui(14));
            const int ratioW = std::max(Ui(54), MeasureControlButtonTextWidth(L"原比例") + Ui(14));
            const int variantW = std::max(Ui(74), MeasureControlButtonTextWidth(L"方案 6/6") + Ui(14));
            const int reorderW = std::max(Ui(76), MeasureControlButtonTextWidth(L"重排") + Ui(46));

            const int row1W = modeW * 4 + modeGap * 3;
            const int y1 = static_cast<int>(std::lround(panel.top + UiF(9.0f)));
            int x1 = static_cast<int>(std::lround((panel.left + panel.right - row1W) * 0.5f));
            place(collageSmartButton_, x1, y1, modeW, modeH); x1 += modeW + modeGap;
            place(collageGridButton_, x1, y1, modeW, modeH); x1 += modeW + modeGap;
            place(collageLongButton_, x1, y1, modeW, modeH); x1 += modeW + modeGap;
            place(collageWideButton_, x1, y1, modeW, modeH);

            const int outBoxW = outW + outMulW + outW;
            int row2W = outBoxW + gap + autoW;
            if (isGrid) {
                row2W += editW + mulW + editW + gap + ratioW + Ui(10);
            } else if (isSmart) {
                row2W += variantW + gap + reorderW + Ui(12);
            }
            const int y2 = static_cast<int>(std::lround(panel.top + UiF(41.0f)));
            const int editY2 = y2 + std::max(0, (row2H - editH2) / 2);
            int x2 = static_cast<int>(std::lround((panel.left + panel.right - row2W) * 0.5f));
            if (isGrid) {
                place(collageRowsEdit_, x2, editY2, editW, editH2); x2 += editW;
                place(collageMultiplyLabel_, x2, editY2, mulW, editH2); x2 += mulW;
                place(collageColsEdit_, x2, editY2, editW, editH2); x2 += editW + gap;
                place(collageGridRatioButton_, x2, y2, ratioW, row2H); x2 += ratioW + Ui(10);
            } else if (isSmart) {
                place(collageVariantButton_, x2, y2, variantW, row2H); x2 += variantW + gap;
                place(collageReorderButton_, x2, y2, reorderW, row2H); x2 += reorderW + Ui(12);
            }
            place(collageOutputWidthEdit_, x2, editY2, outW, editH2); x2 += outW;
            place(collageOutputMultiplyLabel_, x2, editY2, outMulW, editH2); x2 += outMulW;
            place(collageOutputHeightEdit_, x2, editY2, outW, editH2); x2 += outW + gap;
            place(collageSizeAutoButton_, x2, y2, autoW, row2H);

            const int addW = std::max(Ui(64), MeasureControlButtonTextWidth(L"+ 添加") + Ui(14));
            const int gapW = std::max(Ui(66), MeasureControlButtonTextWidth(L"间距 24") + Ui(14));
            const int bgW = std::max(Ui(66), MeasureControlButtonTextWidth(L"自选底") + Ui(26));
            const int undoW = std::max(Ui(46), MeasureControlButtonTextWidth(L"撤销") + Ui(12));
            const int cancelW = std::max(Ui(46), MeasureControlButtonTextWidth(L"取消") + Ui(12));
            const int exportW = std::max(Ui(64), MeasureControlButtonTextWidth(L"导出") + Ui(20));
            const int row3BtnH = Ui(31);
            const int row3BtnY = rowY + std::max(0, (buttonSize - row3BtnH) / 2);
            const int exportH = Ui(33);
            const int exportY = rowY + std::max(0, (buttonSize - exportH) / 2);
            const int row3Base = addW + gapW + bgW + undoW + cancelW + exportW + gap * 5;
            const int dividerGap = adaptiveGroupGap(row3Base, 1);
            const int row3W = row3Base + dividerGap - gap;
            int x3 = static_cast<int>(std::lround((panel.left + panel.right - row3W) * 0.5f));
            place(collageAddButton_, x3, row3BtnY, addW, row3BtnH); x3 += addW + gap;
            place(collageGapButton_, x3, row3BtnY, gapW, row3BtnH); x3 += gapW + gap;
            place(collageBackgroundButton_, x3, row3BtnY, bgW, row3BtnH); x3 += bgW + dividerGap;
            place(collageUndoButton_, x3, row3BtnY, undoW, row3BtnH); x3 += undoW + gap;
            place(collageCancelButton_, x3, row3BtnY, cancelW, row3BtnH); x3 += cancelW + gap;
            place(collageExportButton_, x3, exportY, exportW, exportH);
            finishLayout();
            return;
        }

        if (normal) {
            const bool cropToolbar = toolbarMode == fasticc::ToolbarLayoutMode::Crop;
            for (HWND control : {settingsButton_, sequenceButton_, advancedPreviewButton_, thumbnailListButton_, saveButton_,
                    buttons_[0], buttons_[1], buttons_[2], buttons_[3], operationsButton_, autoOptimizeButton_}) {
                show(control, true);
            }
            // Crop reused this browse rail before PR66. Only true Normal drops
            // the shared Open HWND and slot; Crop retains its original entry.
            if (cropToolbar) show(openButton_, true);
            const int optimizeWidth = buttonSize;
            const int operationWidth = buttonSize;
            const int groupCount = cropToolbar ? 3 : 4;
            const int compactWidth = buttonSize * (cropToolbar ? 12 : 11) +
                gap * (cropToolbar ? 11 : 10);
            const int spareWidth = static_cast<int>(panel.right - panel.left) -
                compactWidth - buttonSize - gap - Ui(12);
            const int groupGap = std::clamp(gap + spareWidth / groupCount, gap, std::max(gap, Ui(12)));
            const int rowWidth = compactWidth + (groupGap - gap) * groupCount;
            int x = static_cast<int>(std::lround((panel.left + panel.right - rowWidth) * 0.5f));
            place(settingsButton_, x, rowY, buttonSize, buttonSize); x += buttonSize + (cropToolbar ? gap : groupGap);
            place(sequenceButton_, x, rowY, buttonSize, buttonSize); x += buttonSize + gap;
            place(advancedPreviewButton_, x, rowY, buttonSize, buttonSize); x += buttonSize + (cropToolbar ? groupGap : gap);
            if (cropToolbar) {
                place(openButton_, x, rowY, buttonSize, buttonSize); x += buttonSize + gap;
            }
            place(thumbnailListButton_, x, rowY, buttonSize, buttonSize); x += buttonSize + gap;
            place(saveButton_, x, rowY, buttonSize, buttonSize); x += buttonSize + groupGap;
            for (std::size_t index = 0; index < 4; ++index) {
                place(buttons_[index], x, rowY, buttonSize, buttonSize);
                x += buttonSize + (index == 3 || (index == 1 && !cropToolbar) ? groupGap : gap);
            }
            place(operationsButton_, x, rowY, operationWidth, buttonSize);
            x += operationWidth + gap;
            place(autoOptimizeButton_, x, rowY, optimizeWidth, buttonSize);
        }
        finishLayout();
    }
    static void SetControlEnabledIfChanged(HWND control, bool enabled) {
        if (!control) return;
        const bool current = IsWindowEnabled(control) != FALSE;
        if (current == enabled) return;
        EnableWindow(control, enabled ? TRUE : FALSE);
        InvalidateRect(control, nullptr, FALSE);
    }

    static void SetControlTextIfChanged(HWND control, const std::wstring& text) {
        if (!control) {
            return;
        }
        const int length = GetWindowTextLengthW(control);
        std::wstring current(static_cast<size_t>(std::max(0, length)) + 1u, L'\0');
        GetWindowTextW(control, current.data(), static_cast<int>(current.size()));
        current.resize(static_cast<size_t>(std::max(0, length)));
        if (current != text) {
            SetWindowTextW(control, text.c_str());
            if (IsWindowVisible(control)) {
                InvalidateRect(control, nullptr, FALSE);
            }
        }
    }

    bool IsCurrentImageVisuallyEditable() const {
        const bool sourceSavePending = !files_.empty() && currentIndex_ < files_.size() &&
            recipeSave_.HasQueuedSource(files_[currentIndex_], LogicalCacheKey(files_[currentIndex_]));
        const bool aiDocument = !files_.empty() && currentIndex_ < files_.size() &&
            IsAiExtension(files_[currentIndex_]);
        const bool modelDocument = CurrentBrowseContentIsModel();
        const bool pdfDocument = !files_.empty() && currentIndex_ < files_.size() &&
            fasticc::IsPdfDocumentPath(files_[currentIndex_]);
        // Foreground decode is deliberately excluded here. During normal Next/Back
        // navigation the previous pixels stay visible until the new image arrives.
        // Repainting every edit control disabled/enabled for that short interval
        // made the entire lower toolbar visibly flash. Command handlers still use
        // IsCurrentImageReadyForEditing(), so clicking during the decode remains
        // safe and cannot edit the stale pixels under the new source path.
        const bool hasCurrentSource = (!files_.empty() && currentIndex_ < files_.size()) ||
            !transientSourceDisplayName_.empty();
        return currentImage_ && bitmap_ && hasCurrentSource &&
            !aiDocument && !modelDocument && !pdfDocument && !SequenceActive() && !currentImage_->IsAnimated() &&
            !clipboardPasteBusy_ && !sourceSavePending;
    }

    bool IsCurrentImageReadyForEditing() const {
        const bool sourceSavePending = !files_.empty() && currentIndex_ < files_.size() &&
            recipeSave_.HasQueuedSource(files_[currentIndex_], LogicalCacheKey(files_[currentIndex_]));
        // Interactive edits intentionally operate on the bounded display proxy.
        // The immutable source dimensions travel with DecodedImage and the save
        // worker replays the recipe against a separately decoded full source.
        // Requiring !displayProxy here would make the proxy-first/OOM-safe design
        // unusable: buttons would appear enabled but every edit command would exit.
        const bool aiDocument = !files_.empty() && currentIndex_ < files_.size() &&
            IsAiExtension(files_[currentIndex_]);
        const bool modelDocument = CurrentBrowseContentIsModel();
        const bool pdfDocument = pdfRuntime_.DocumentActive() || (!files_.empty() && currentIndex_ < files_.size() &&
            fasticc::IsPdfDocumentPath(files_[currentIndex_]));
        const bool hasCurrentSource = (!files_.empty() && currentIndex_ < files_.size()) ||
            !transientSourceDisplayName_.empty();
        const std::wstring currentSource = CurrentSourcePath();
        const bool editSessionMatchesSource = editWorkspaceRuntime_.Session().Active() &&
            !currentSource.empty() && SamePath(editWorkspaceRuntime_.SourcePath(), currentSource);
        const bool presentedSourceMatches = editSessionMatchesSource || (files_.empty()
            ? !transientSourceDisplayName_.empty()
            : currentImageMatchesSource_ && !displayedSourceIdentityPath_.empty() &&
                SamePath(displayedSourceIdentityPath_, files_[currentIndex_]));
        // A same-source quality promotion is not a reason to block editing once the
        // currently presented pixels are proven to belong to the logical source.
        // EnterEditWorkspace() cancels/retire any remaining browse-quality work
        // before the editable snapshot is captured. New-source navigation still
        // fails presentedSourceMatches, so stale pixels can never be edited.
        return currentImage_ && bitmap_ && hasCurrentSource && presentedSourceMatches &&
            !aiDocument && !modelDocument && !pdfDocument && !SequenceActive() && !currentImage_->IsAnimated() &&
            !clipboardPasteBusy_ && !sourceSavePending;
    }

    fasticc::OperationGateState BuildOperationGateState() const {
        fasticc::OperationGateState state{};
        state.shuttingDown = shuttingDown_.load(std::memory_order_acquire);
        state.windowEnabled = !hwnd_ || IsWindowEnabled(hwnd_) != FALSE;
        state.compareTransferLeaseActive = compareTransferLeaseActive_;
        state.normalWorkspace = workspaceMode_ == WorkspaceMode::Normal;
        state.sequenceWorkspace = workspaceMode_ == WorkspaceMode::Sequence;
        state.compareMode = workspaceMode_ == WorkspaceMode::Compare;
        state.compareVisualMode = IsCompareVisualMode();
        state.splitWorkspace = workspaceMode_ == WorkspaceMode::Split;
        state.collageWorkspace = IsCollageMode();
        state.compressionWorkspace = workspaceMode_ == WorkspaceMode::CompressionCompare;
        state.cropMode = IsCropMode() || workspaceMode_ == WorkspaceMode::Crop;
        state.chromaMode = IsChromaMode() || workspaceMode_ == WorkspaceMode::Chroma;
        state.redactMode = IsRedactMode();
        state.sequenceActive = SequenceActive();
        state.sequenceBuffering = SequenceBufferingInteractionLocked();
        state.psdQuickEditActive = PsdQuickEditActive();
        state.aiElementEditActive = AiElementEditActive();
        state.standaloneViewer = CurrentFileUsesStandaloneViewer();
        state.folderRefreshBusy = folderBrowse_.FolderRefreshInProgress();
        state.compressionBusy = compression_.busy;
        state.clipboardPasteBusy = clipboardPasteBusy_;
        state.foregroundLoadBusy = imageLoad_.IsForegroundActive();
        state.recipeSaveBusy = recipeSave_.PendingCount() > 0u;
        state.fileCommitBusy = activeFileCommitCount_.load(std::memory_order_acquire) > 0u;
        const std::wstring gateSourcePath = CurrentSourcePath();
        state.sourceSavePending = !gateSourcePath.empty() && recipeSave_.HasQueuedSource(gateSourcePath, LogicalCacheKey(gateSourcePath));
        state.editSaveBusy = editWorkspaceRuntime_.SaveBusy();
        state.editExitVisualActive = editWorkspaceExitVisualActive_;
        state.editCommitBusy = editCommitCoordinator_.Active();
        state.editorTransientAction = HasEditorTransientAction();
        state.deleteBusy = deletePhotoBusy_;
        state.deletedUndoBusy = deletedAssetUndoBusy_;
        state.externalEditPrepareBusy = externalEditPrepareBusy_;
        state.closeDrainPending = recipeSave_.HasDrainPostAction();
        state.ocrSplitWorkspace = ocrOverlay_.UsesSplitWorkspace();
        state.hasSource = !gateSourcePath.empty();
        state.hasImage = currentImage_ != nullptr && bitmap_ != nullptr;
        state.dirty = dirty_;
        state.currentImageReadyForEditing = IsCurrentImageReadyForEditing();
        state.currentImageVisuallyEditable = IsCurrentImageVisuallyEditable();
        state.currentImageAnimated = currentImage_ && currentImage_->IsAnimated();
        state.structuredDocument = !gateSourcePath.empty() &&
            (IsPsdExtension(gateSourcePath) || IsAiExtension(gateSourcePath));
        // AI element edit runs on its own independent PDFium worker and never
        // consumes the browse raster decode pipeline, so a transient foreground
        // scheduling fence must not disable or flicker its Edit entry button.
        state.structuredEditReady = state.hasImage &&
            (IsAiExtension(gateSourcePath) || !state.foregroundLoadBusy);
        state.editWorkspaceActive = editWorkspaceRuntime_.Active();
        state.editWorkspaceHasOriginalPreview = editWorkspaceRuntime_.OriginalPreview() != nullptr;
        state.editWorkspaceHasSourcePath = !editWorkspaceRuntime_.SourcePath().empty();
        return state;
    }

    fasticc::OperationGate CurrentOperationGate() const {
        return fasticc::OperationGate(BuildOperationGateState());
    }

    std::wstring OperationGateReason(fasticc::OperationGateBlock block) const {
        using Block = fasticc::OperationGateBlock;
        switch (block) {
            case Block::ShuttingDown: return L"Qiewer 正在关闭，请稍候";
            case Block::WindowDisabled: return L"当前窗口暂不可操作";
            case Block::CompareTransferLease: return L"图片正在移交到对比窗口，请稍候";
            case Block::CompareMode: return L"请先退出对比模式";
            case Block::SplitWorkspace: return L"切割图片中不能执行此操作，请先取消或确认切割";
            case Block::CollageWorkspace: return L"拼合图片中不能执行此操作，请先取消或导出拼合图片";
            case Block::CompressionWorkspace: return L"请先结束压缩对比";
            case Block::CompressionBusy: return L"正在压缩当前图片，请稍候";
            case Block::ClipboardPasteBusy: return L"正在粘贴剪贴板图片，请稍候";
            case Block::ForegroundLoad: return L"图片仍在加载，请稍候";
            case Block::FolderRefresh: return L"正在刷新当前文件夹，请稍候";
            case Block::RecipeSaveBusy: return L"请等待当前保存完成";
            case Block::FileCommitBusy: return L"文件提交尚未完成，请稍候";
            case Block::SourceSavePending: return L"当前图片正在保存，请稍候";
            case Block::EditSaveBusy: return L"正在保存当前编辑，请稍候";
            case Block::EditExitVisual: return L"正在退出编辑模式，请稍候";
            case Block::EditCommitBusy: return L"已有编辑提交正在进行";
            case Block::EditorTransientAction: return L"请先确认或取消当前工具操作";
            case Block::DeleteBusy: return L"正在删除当前图片，请稍候";
            case Block::NativeRecycleUnavailable: return fasticc::OperationGate::NativeRecycleUnavailableReason();
            case Block::DeletedUndoBusy: return L"正在恢复删除内容，请稍候";
            case Block::ExternalEditPrepareBusy: return L"正在准备外部编辑文件，请稍候";
            case Block::CloseDrainPending: return L"正在等待后台保存完成并退出，请稍候";
            case Block::OcrSplitWorkspace: return L"请先关闭文字识别分栏";
            case Block::CropMode: return L"请先完成或取消裁剪";
            case Block::ChromaMode: return L"请先完成或退出抠像模式";
            case Block::RedactMode: return L"请先退出或取消批注打码";
            case Block::SequenceMode: return L"请先退出序列帧模式";
            case Block::SequenceBuffering: return L"序列帧仍在缓冲，请稍候";
            case Block::StructuredEditorActive: return L"请先退出当前文档编辑工作区";
            case Block::NoSource: return L"当前没有可操作的源文件";
            case Block::NoImage: return L"当前没有可操作的图片";
            case Block::NoChanges: return L"当前没有需要保存的修改";
            case Block::ImageNotEditable: return L"当前图片尚未准备好进行编辑";
            case Block::AnimatedImage: return L"动画图片当前不支持此操作";
            case Block::StandaloneViewer: return L"当前内容使用独立查看器";
            case Block::WorkspaceMode: return L"请先完成或退出当前模式";
            case Block::None: return {};
        }
        return L"当前状态暂不允许执行此操作";
    }

    bool SequenceBufferingInteractionLocked() const noexcept {
        return SequenceActive() && sequenceSession_.Buffering();
    }

    bool IsCommandAllowedDuringSequenceBuffering(UINT id) const noexcept {
        // Buffering is background work, not a modal lock. Keep every control that
        // lets the user pause, leave, jump or retarget FPS alive.
        return id == kButtonSequence || id == kButtonSettings || id == kButtonOpen || id == kEditSequenceFps ||
            id == kEditSequenceFrame || id == kButtonSequencePlay || id == kButtonPrevious ||
            id == kButtonNext || id == kButtonSequenceLoop;
    }

    bool ExternalEditorOwnsFooter() const noexcept {
        // Keep a host cancel command while the hidden PSD workspace prepares.
        // Once ready, the native editor owns its footer and protected close path.
        return AiElementEditActive() ||
            (PsdQuickEditActive() && !psdQuickEditPendingReady_);
    }

    bool AdvancedPreviewToolbarSelected(UINT id) const {
        using Mode = qiewer::preview::AdvancedPreviewMode;
        using Shape = qiewer::preview::PreviewShape;
        const auto mode = advancedPreviewHost_.ActiveMode();
        if (mode == Mode::PbrMaterial) {
            const auto shape = advancedPreviewHost_.CurrentPbrShape();
            switch (id) {
                case kButtonPreviewSphere: return shape == Shape::Sphere;
                case kButtonPreviewPlane: return shape == Shape::Plane;
                case kButtonPreviewCube: return shape == Shape::Cube;
                case kButtonPreviewCylinder: return shape == Shape::Cylinder;
                default: break;
            }
        }
        if (mode == Mode::Hdr360 && id == kButtonPreviewToggle360)
            return advancedPreviewHost_.Hdr360ViewEnabled();
        if (mode == Mode::Model3D) {
            switch (id) {
                case kButtonPreviewEnvironment:
                    return advancedPreviewHost_.CurrentModelEnvironmentPreset() !=
                        qiewer::preview::ModelEnvironmentPreset::Default;
                case kButtonPreviewWireframe:
                    return advancedPreviewHost_.WireframeEnabled();
                case kButtonPreviewXRay:
                    return advancedPreviewHost_.XRayEnabled();
                case kButtonPreviewMaterial:
                    return !modelStaticPreviewActive_ &&
                        contextPopupWindow_ && IsWindowVisible(contextPopupWindow_) &&
                        contextPopupOwnerButton_ == previewMaterialButton_;
                default: break;
            }
        }
        return false;
    }

    fasticc::ToolbarPresentationSpec BuildToolbarPresentationSpec() const {
        fasticc::ToolbarPresentationSpec spec;
        spec.hidden = toolbarAutoHideTarget_ >= 0.5f;

        const WorkspaceMode effectiveMode = EffectiveWorkspaceMode();
        const WorkspaceSurface surface = ActiveWorkspaceSurface();
        if (AiElementEditActive() || PsdQuickEditActive()) {
            spec.mode = fasticc::ToolbarLayoutMode::QuickEdit;
        } else if (ocrOverlay_.UsesSplitWorkspace()) {
            spec.mode = fasticc::ToolbarLayoutMode::Ocr;
        } else if (editWorkspaceRuntime_.Active() && editorPresentation_ != EditorPresentation::Browse) {
            spec.mode = EditorInspectorSurfaceVisible() ? fasticc::ToolbarLayoutMode::Edit : fasticc::ToolbarLayoutMode::QuickOverlay;
        } else if (pdfRuntime_.DocumentActive()) {
            spec.mode = pdfRuntime_.PageSelectionActive()
                ? fasticc::ToolbarLayoutMode::PdfPageSelection
                : fasticc::ToolbarLayoutMode::PdfReading;
        } else if (surface == WorkspaceSurface::AdvancedPreview) {
            spec.mode = fasticc::ToolbarLayoutMode::AdvancedPreview;
        } else if (effectiveMode == WorkspaceMode::Compare ||
                   surface == WorkspaceSurface::Compare ||
                   surface == WorkspaceSurface::CompareThumbnailBrowser) {
            spec.mode = fasticc::ToolbarLayoutMode::Compare;
        } else if (effectiveMode == WorkspaceMode::Sequence ||
                   surface == WorkspaceSurface::Sequence) {
            spec.mode = fasticc::ToolbarLayoutMode::Sequence;
        } else if (effectiveMode == WorkspaceMode::Chroma) {
            spec.mode = fasticc::ToolbarLayoutMode::Chroma;
        } else if (effectiveMode == WorkspaceMode::CompressionCompare) {
            spec.mode = fasticc::ToolbarLayoutMode::Compression;
        } else if (effectiveMode == WorkspaceMode::Split) {
            spec.mode = fasticc::ToolbarLayoutMode::Split;
        } else if (effectiveMode == WorkspaceMode::Collage) {
            spec.mode = fasticc::ToolbarLayoutMode::Collage;
        } else if (effectiveMode == WorkspaceMode::Redact) {
            spec.mode = fasticc::ToolbarLayoutMode::Redact;
        } else if (effectiveMode == WorkspaceMode::Crop) {
            spec.mode = fasticc::ToolbarLayoutMode::Crop;
        } else {
            spec.mode = fasticc::ToolbarLayoutMode::Normal;
        }

        auto add = [&spec](UINT id, bool enabled = true, bool checked = false) {
            spec.buttons.push_back(fasticc::ToolbarButtonSpec{
                static_cast<unsigned int>(id), true, enabled, checked});
        };

        const fasticc::OperationGate operationGate = CurrentOperationGate();
        switch (spec.mode) {
            case fasticc::ToolbarLayoutMode::QuickOverlay:
                // Quick Crop has no Full Editor promotion button. The active
                // EditWorkspaceRuntime still owns cancel/save/exit semantics;
                // Full Editor keeps its separate "更多" action in the edit
                // layout path below.
                break;
            case fasticc::ToolbarLayoutMode::QuickEdit:
                if (!ExternalEditorOwnsFooter()) add(kEditorExit);
                break;

            case fasticc::ToolbarLayoutMode::Ocr:
                // OCR split owns a separate command strip, so the main toolbar
                // intentionally projects no buttons while this surface is active.
                break;

            case fasticc::ToolbarLayoutMode::Edit: {
                const bool interactive = operationGate.CanMutateImage().allowed;
                const bool canCommit = operationGate.CanCommit().allowed;
                add(kEditorToolAutoOptimize, interactive && CurrentAutoOptimizeEligible(nullptr));
                add(kEditorToolColor, interactive);
                add(kEditorToolCrop, interactive);
                add(kEditorToolMask, interactive);
                add(kEditorToolAnnotation, interactive);
                add(kEditorExit, interactive);
                add(kEditorSave, canCommit && editWorkspaceRuntime_.Session().HasUnsavedChanges());
                add(kEditorSaveCopy, canCommit);
                add(kEditorUndo, interactive && (editWorkspaceRuntime_.Session().CanUndo() ||
                    (editActiveTool_ == fasticc::EditTool::Mask && HasPendingChromaAction())));
                add(kEditorRedo, interactive && editWorkspaceRuntime_.Session().CanRedo());
                add(kEditorInspector, true, editorInspectorVisible_);
                add(kEditorHistory, interactive, editorHistoryVisible_);
                add(kEditorFit, true);
                if (editActiveTool_ == fasticc::EditTool::AutoOptimize) {
                    const bool autoOptEnabled = editWorkspaceRuntime_.Active() && CurrentEditSessionState().autoOptimize.enabled;
                    add(kEditorAutoToggle, interactive && CurrentAutoOptimizeEligible(nullptr), autoOptEnabled);
                    add(kEditorAutoReset, interactive && CurrentAutoOptimizeEligible(nullptr) && autoOptEnabled);
                } else if (editActiveTool_ == fasticc::EditTool::ColorAdjustment) {
                    add(kEditorColorInvert, interactive);
                    add(kEditorColorReset, interactive);
                } else if (editActiveTool_ == fasticc::EditTool::CropTransform) {
                    const auto& cropState = EditorCropOrientation();
                    const bool bgEnabled = ActiveTransformBgEnabled();
                    const std::uint32_t bgRgb = ActiveTransformBgRgb();
                    add(kButtonTransformTabCrop, interactive,
                        editorTransformSubMode_ == fasticc::CropTransformSubMode::Crop);
                    add(kButtonTransformTabFixedSize, interactive,
                        editorTransformSubMode_ == fasticc::CropTransformSubMode::FixedSize);
                    add(kButtonTransformTabExpand, interactive,
                        editorTransformSubMode_ == fasticc::CropTransformSubMode::ExpandMargins);
                    add(kButtonCropAspectMenu, interactive);
                    add(kButtonCropAspectLock, interactive, CropAspectIsLocked());
                    add(kEditorCropFlipHorizontal, interactive, cropState.flipHorizontal);
                    add(kEditorCropFlipVertical, interactive, cropState.flipVertical);
                    add(kEditorCropReset, interactive);
                    add(kEditorClearAppliedCrop, interactive && HasAppliedEditorCrop());
                    add(kEditorCropCancel, interactive);
                    add(kEditorCropConfirm, interactive);
                    add(kButtonTransformUnit, interactive);
                    add(kButtonTransformPreset, interactive);
                    add(kButtonTransformSwapOrientation, interactive);
                    add(kButtonTransformResizeLock, interactive, editorTransformResizeLocked_);
                    add(kButtonTransformFitContain, interactive,
                        editorTransformResizeFitMode_ == fasticc::CanvasResizeFitMode::Contain);
                    add(kButtonTransformFitCover, interactive,
                        editorTransformResizeFitMode_ == fasticc::CanvasResizeFitMode::Cover);
                    add(kButtonTransformExpandBgTransparent, interactive, !bgEnabled);
                    add(kButtonTransformExpandBgWhite, interactive, bgEnabled && bgRgb == 0xFFFFFFu);
                    add(kButtonTransformExpandBgColor, interactive, bgEnabled && bgRgb != 0xFFFFFFu);
                    add(kButtonTransformApply, interactive);
                } else if (editActiveTool_ == fasticc::EditTool::Mask) {
                    const bool maskInteractive = interactive && !chromaBusy_ &&
                        chromaWorkingImage_ && chromaSessionBaseline_;
                    const bool canRestore = CanChromaRestore();
                    const bool matteEnabled = EffectiveChromaMatte().enabled;
                    add(kButtonChromaGlobal, maskInteractive);
                    add(kButtonChromaLocal, maskInteractive);
                    add(kButtonChromaAdd, maskInteractive && chromaToolMode_ != ChromaToolMode::None);
                    add(kButtonChromaSubtract, maskInteractive && chromaToolMode_ != ChromaToolMode::None && canRestore);
                    add(kButtonChromaBackgroundTransparent, maskInteractive, !matteEnabled);
                    add(kButtonChromaBackgroundColor, maskInteractive, matteEnabled);
                    add(kEditorMaskReset, maskInteractive && (canRestore || matteEnabled));
                } else if (editActiveTool_ == fasticc::EditTool::Annotation) {
                    const bool hasObjects = HasErasableEditorAnnotations();
                    const bool drawing = !editorAnnotationMoveMode_ && !editorAnnotationEraserMode_;
                    add(kButtonRedactBrush, interactive, drawing && redactTool_ == fasticc::RedactToolKind::Brush);
                    add(kButtonRedactRect, interactive, drawing && redactTool_ == fasticc::RedactToolKind::Rectangle);
                    add(kButtonRedactLasso, interactive, drawing && redactTool_ == fasticc::RedactToolKind::Lasso);
                    const bool pointEditing = hasObjects && AnnotationPointMappingSupported();
                    add(kEditorAnnotationEraser, interactive && pointEditing, pointEditing && editorAnnotationEraserMode_);
                    add(kEditorAnnotationMove, interactive && pointEditing, pointEditing && editorAnnotationMoveMode_);
                    add(kEditorAnnotationDeleteLast, interactive && hasObjects);
                    add(kButtonRedactFill, interactive && !editorAnnotationEraserMode_);
                }
                break;
            }

            case fasticc::ToolbarLayoutMode::PdfReading: {
                const std::uint32_t pageCount = pdfRuntime_.Document().PageCount();
                const std::uint32_t page = PdfNavigationBasePage();
                const bool transientOcr = ocrOverlay_.UsesSplitWorkspace() && !ocrOverlay_.IsDocumentMode();
                add(kPdfPreviousPage, !transientOcr && page > 0u);
                add(kPdfNextPage, !transientOcr && page < pdfRuntime_.ReadingLastPage());
                add(kPdfSpread, pageCount > 1u && !ocrOverlay_.UsesSplitWorkspace() &&
                    !ocrBoxSelectionActive_ && !pdfRuntime_.SearchPanelActive(), pdfRuntime_.Spread());
                // Keep the HWND physically enabled so TTF_SUBCLASS hover/tooltip delivery
                // remains intact; logical busy/no-text handling stays in the PDF owner.
                add(kPdfSearch, pageCount > 0u);
                add(kPdfOcr, !transientOcr && pageCount > 0u && !ocrBusy_);
                add(kPdfExport, !transientOcr && pageCount > 0u &&
                    !pdfRuntime_.ExportBusy() && !pdfRuntime_.PhotoshopBusy());
                break;
            }

            case fasticc::ToolbarLayoutMode::PdfPageSelection: {
                const std::uint32_t pageCount = pdfRuntime_.Document().PageCount();
                const std::size_t selected = static_cast<std::size_t>(std::count(
                    pdfRuntime_.PageSelection().begin(), pdfRuntime_.PageSelection().end(), true));
                const bool busy = pdfRuntime_.PhotoshopBusy() || pdfRuntime_.ExportBusy();
                add(kPdfSelectAll, !busy && selected < pageCount);
                add(kPdfSelectNone, !busy && selected > 0u);
                add(kPdfSelectInvert, !busy && pageCount > 0u);
                add(kPdfSelectionCancel, true);
                add(kPdfExportAll, !busy && pageCount > 0u);
                add(kPdfExportCustom, !busy && selected > 0u);
                add(kPdfSendPhotoshop, !busy && pageCount > 0u);
                add(kPdfSelectionSend, !busy && selected > 0u);
                break;
            }

            case fasticc::ToolbarLayoutMode::AdvancedPreview: {
                const auto profile = advancedPreviewHost_.AdvancedActive()
                    ? advancedPreviewHost_.ToolbarProfile()
                    : (advancedPreviewPendingMode_ == qiewer::preview::AdvancedPreviewMode::Hdr360
                        ? qiewer::preview::PreviewToolbarProfile::Hdr360
                        : (advancedPreviewPendingMode_ == qiewer::preview::AdvancedPreviewMode::PbrMaterial
                            ? qiewer::preview::PreviewToolbarProfile::Pbr
                            : qiewer::preview::PreviewToolbarProfile::Model));
                if (profile != qiewer::preview::PreviewToolbarProfile::Model) {
                    add(kButtonPreviewExit);
                    add(kButtonPreviewOpen);
                }
                if (profile == qiewer::preview::PreviewToolbarProfile::Pbr) {
                    add(kButtonPreviewSphere, true, AdvancedPreviewToolbarSelected(kButtonPreviewSphere));
                    add(kButtonPreviewPlane, true, AdvancedPreviewToolbarSelected(kButtonPreviewPlane));
                    add(kButtonPreviewCube, true, AdvancedPreviewToolbarSelected(kButtonPreviewCube));
                    add(kButtonPreviewCylinder, true, AdvancedPreviewToolbarSelected(kButtonPreviewCylinder));
                    add(kButtonPreviewPbrControls);
                    add(kButtonPreviewFit);
                    add(kButtonPreviewReset);
                    add(kButtonPreviewEnvironment);
                } else if (profile == qiewer::preview::PreviewToolbarProfile::Hdr360) {
                    add(kButtonPreviewToggle360, true, AdvancedPreviewToolbarSelected(kButtonPreviewToggle360));
                    add(kButtonPreviewReset);
                } else {
                    add(kButtonPreviewFit);
                    add(kButtonPreviewReset);
                    add(kButtonPreviewEnvironment);
                    add(kButtonPreviewWireframe, true, AdvancedPreviewToolbarSelected(kButtonPreviewWireframe));
                    add(kButtonPreviewXRay, true, AdvancedPreviewToolbarSelected(kButtonPreviewXRay));
                    add(kButtonPreviewMaterial,
                        advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D &&
                            !modelStaticPreviewActive_,
                        AdvancedPreviewToolbarSelected(kButtonPreviewMaterial));
                }
                break;
            }

            case fasticc::ToolbarLayoutMode::Compare:
                add(kButtonCompareExit);
                add(kCompareLayoutSingleFlip, !autoCompareTransferActive_);
                add(kCompareLayoutTwoVertical, !autoCompareTransferActive_);
                add(kCompareLayoutTwoHorizontal, !autoCompareTransferActive_);
                add(kCompareLayoutThreeColumns, !autoCompareTransferActive_);
                add(kCompareLayoutFourGrid, !autoCompareTransferActive_);
                add(kButtonCompareSync, true, compareSession_.SyncOperations());
                add(kButtonCompareFollow, true, compareSession_.FollowNavigation());
                add(kButtonThumbnailList, !autoCompareTransferActive_, ThumbnailInputActive());
                add(kButtonCompareCandidateStrip, !autoCompareTransferActive_,
                    compareCandidateStripOpen_ && !compareCandidateStripCollapsed_);
                break;

            case fasticc::ToolbarLayoutMode::Sequence:
                add(kButtonSettings);
                add(kButtonSequence);
                add(kButtonOpen, !compression_.busy && !clipboardPasteBusy_);
                add(kButtonPrevious, sequenceSession_.Frames().size() > 1u);
                add(kButtonSequencePlay, true);
                add(kButtonNext, sequenceSession_.Frames().size() > 1u);
                add(kButtonSequenceLoop, true, settings_.sequenceAutoLoop);
                break;

            case fasticc::ToolbarLayoutMode::Chroma: {
                const bool matteEnabled = EffectiveChromaMatte().enabled;
                add(kButtonChromaExit);
                add(kButtonChromaGlobal, !chromaBusy_);
                add(kButtonChromaLocal, !chromaBusy_);
                add(kButtonChromaAdd, !chromaBusy_ && chromaToolMode_ != ChromaToolMode::None);
                add(kButtonChromaSubtract, !chromaBusy_ && chromaToolMode_ != ChromaToolMode::None && CanChromaRestore());
                add(kButtonChromaCancelSample, HasPendingChromaAction());
                add(kButtonChromaApplySample,
                    !chromaBusy_ && HasPendingChromaAction() && chromaPendingPreview_);
                add(kButtonChromaParameters, true, chromaParametersVisible_);
                add(kButtonChromaBackgroundTransparent, !chromaBusy_, !matteEnabled);
                add(kButtonChromaBackgroundColor, !chromaBusy_, matteEnabled);
                add(kButtonChromaFinish, !chromaBusy_ && !HasPendingChromaAction());
                break;
            }

            case fasticc::ToolbarLayoutMode::Compression:
                add(kButtonCompressionCancel, !compression_.busy);
                add(kButtonCompressionCopy, !compression_.busy);
                add(kButtonCompressionSave, !compression_.busy);
                break;

            case fasticc::ToolbarLayoutMode::Split: {
                const bool interactive = !splitPreparing_ && !splitExporting_ && splitSourceImage_ != nullptr;
                add(kButtonSplitLong, interactive);
                add(kButtonSplitWide, interactive);
                add(kButtonSplitGrid, interactive);
                add(kButtonSplitUndo, interactive && splitSession_.CanUndo());
                add(kButtonSplitRedetect, interactive && SplitRedetectNeeded());
                add(kButtonSplitCancel, !splitExporting_);
                add(kButtonSplitConfirm, interactive && SplitExportGeometryValid(1));
                break;
            }

            case fasticc::ToolbarLayoutMode::Collage: {
                const bool interactive = !collageExporting_;
                const auto kind = collageSession_.Style().kind;
                add(kButtonCollageSmart, interactive, kind == fasticc::CollageLayoutKind::Smart);
                add(kButtonCollageGrid, interactive, kind == fasticc::CollageLayoutKind::Grid);
                add(kButtonCollageLong, interactive, kind == fasticc::CollageLayoutKind::LongImage);
                add(kButtonCollageWide, interactive, kind == fasticc::CollageLayoutKind::WideImage);
                add(kButtonCollageGridRatio, interactive, collageSession_.Style().gridSquareCells);
                add(kButtonCollageVariant, interactive && collageSession_.SmartVariantCount() > 1u);
                add(kButtonCollageReorder, interactive, collageSession_.Style().smartAllowReorder);
                add(kButtonCollageSizeAuto, interactive && collageSession_.ItemCount() >= 1u,
                    collageSession_.Style().outputSizeLock == fasticc::CollageOutputSizeLock::Auto);
                add(kButtonCollageAdd, interactive);
                add(kButtonCollageGap, interactive);
                add(kButtonCollageBackground, interactive);
                add(kButtonCollageUndo, interactive && collageSession_.CanUndo());
                add(kButtonCollageCancel, interactive);
                add(kButtonCollageExport, interactive && collageSession_.ItemCount() >= 1u);
                break;
            }

            case fasticc::ToolbarLayoutMode::Redact:
                add(kButtonRedactExit);
                add(kButtonRedactFill);
                add(kButtonRedactRect, true, redactTool_ == fasticc::RedactToolKind::Rectangle);
                add(kButtonRedactLasso, true, redactTool_ == fasticc::RedactToolKind::Lasso);
                add(kButtonRedactBrush, true, redactTool_ == fasticc::RedactToolKind::Brush);
                add(kButtonRedactConfirm);
                break;

            case fasticc::ToolbarLayoutMode::Crop:
                // Dedicated Crop layout returns before the common browse rail.
                // Keep Open here (not only in that unreachable shared branch).
                add(kButtonOpen);
                add(kButtonCropAspectMenu);
                    add(kButtonCropAspectLock, true, CropAspectIsLocked());
                add(kButtonCustomCropCancel);
                add(kButtonCustomCropConfirm, cropHasSelection_);
                break;

            case fasticc::ToolbarLayoutMode::Normal: {
                const bool hasImage = currentImage_ && bitmap_;
                const bool canNavigate = !files_.empty() && operationGate.CanNavigate().allowed;
                // The retained complete frame keeps its rotation affordances
                // stable while a new logical target loads. Actual commands
                // still require CanMutateImage and matching source pixels.
                const bool canPresentMutation = operationGate.CanPresentEditControls().allowed;
                const bool thumbnailLocksToolbar = normalThumbnailBrowserState_.visible;
                const bool normalInteractionReady = !thumbnailLocksToolbar && !SequenceBufferingInteractionLocked();
                const bool sequenceSourceReady = sequenceSession_.Available() && hasImage &&
                    currentImageMatchesSource_;
                add(kButtonSettings);
                add(kButtonSequence,
                    !folderBrowse_.FolderRefreshInProgress() && !clipboardPasteBusy_ &&
                    sequenceSourceReady && !dirty_);
                add(kButtonAdvancedPreview, advancedPreviewHost_.ButtonState().enabled);
                add(kButtonPrevious, normalInteractionReady && canNavigate);
                add(kButtonNext, normalInteractionReady && canNavigate);
                add(kButtonRotateLeft, normalInteractionReady && canPresentMutation);
                add(kButtonRotateRight, normalInteractionReady && canPresentMutation);
                add(kButtonThumbnailList,
                    !compression_.busy && !clipboardPasteBusy_ && !files_.empty());
                add(kButtonSave, operationGate.CanCommit().allowed);
                add(kButtonOperations,
                    normalInteractionReady && !folderBrowse_.FolderRefreshInProgress() &&
                    !clipboardPasteBusy_ && (hasImage || CurrentHdrBrowse2D()));
                add(kButtonAutoOptimize,
                    normalInteractionReady && (canPresentMutation || operationGate.CanEnterEdit().allowed));
                break;
            }

        }
        return spec;
    }

    void ApplyToolbarPresentationSpecState(const fasticc::ToolbarPresentationSpec& spec) {
        if (!hwnd_ || !IsWindow(hwnd_)) return;
        for (const auto& button : spec.buttons) {
            const HWND control = GetDlgItem(hwnd_, static_cast<int>(button.id));
            if (!control) continue;
            SetControlEnabledIfChanged(control, button.enabled);
            const auto found = appliedToolbarCheckedState_.find(static_cast<UINT>(button.id));
            const bool changed = (found != appliedToolbarCheckedState_.end())
                ? (found->second != button.checked)
                : button.checked;
            appliedToolbarCheckedState_[static_cast<UINT>(button.id)] = button.checked;
            if (changed) {
                const LRESULT desired = button.checked ? BST_CHECKED : BST_UNCHECKED;
                SendMessageW(control, BM_SETCHECK, static_cast<WPARAM>(desired), 0);
                InvalidateRect(control, nullptr, FALSE);
            }
        }
    }

    void UpdateToolbarState() {
        NavigationUiTrace uiTrace(L"UpdateToolbarState", navigationActiveSerial_, imageLoad_.CurrentGeneration());
        const auto ensureImmediateVisibility = [this](bool hidden) {
            if (toolbarSuppressedForLiveWindowResize_ ||
                (toolbarRevealBlockedUntilZoneExit_ && !hidden)) hidden = true;
            const float target = hidden ? 1.0f : 0.0f;
            // A settled visibility projection does not require another full
            // native-child layout. Mode transitions perform their own layout;
            // this refresh still applies all enabled/checked states below.
            if (!toolbarAutoHideAnimating_ && !toolbarAnimationBitmap_ &&
                toolbarAnimationControls_.empty() &&
                std::fabs(toolbarAutoHideProgress_ - target) < 0.0001f &&
                std::fabs(toolbarAutoHideTarget_ - target) < 0.0001f) return;
            SetToolbarAutoHideStateImmediate(hidden, false);
        };
        NormalizeChromaCombineMode();
        if (NormalizeEditorAnnotationTools()) LayoutToolbarButtons();
        const auto toolbarSpec = BuildToolbarPresentationSpec();
        if (hwnd_ && IsWindow(hwnd_)) {
            NavigationUiTrace hostTrace(L"ToolbarHostProjection", navigationActiveSerial_, imageLoad_.CurrentGeneration());
            // Every file-backed Compare workspace is a continuation target. A normal
            // 2-image Compare window must remain visible to the taskbar/Explorer merge router,
            // independent of whether a version display is active, otherwise
            // a second Compare session can be created by mistake.
            if (workspaceMode_ == WorkspaceMode::Compare && !CurrentSourcePath().empty()) {
                SetPropW(hwnd_, kCompareMasterPropertyName, reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(1u)));
            } else {
                RemovePropW(hwnd_, kCompareMasterPropertyName);
            }
            const std::wstring runningImagePath = displayedSourceIdentity_.valid
                ? FullPath(displayedSourceIdentityPath_) : std::wstring{};
            const bool runningImageHost = RunningImagePanelEligible();
            if (runningImageHost) {
                SetPropW(hwnd_, kCompareNormalHostPropertyName, reinterpret_cast<HANDLE>(static_cast<UINT_PTR>(1u)));
            } else {
                RemovePropW(hwnd_, kCompareNormalHostPropertyName);
            }
            UpdateRunningImagePanelRefreshTimer(runningImageHost);
            const bool runningImagePublicationChanged = runningImageHost != runningImageHostPublished_ ||
                (runningImageHost && !SamePath(runningImageHostPublishedPath_, runningImagePath)) ||
                (!runningImageHost && !runningImageHostPublishedPath_.empty());
            if (runningImagePublicationChanged) {
                runningImageHostPublished_ = runningImageHost;
                runningImageHostPublishedPath_ = runningImagePath;
                PostMessageW(HWND_BROADCAST, RunningImageWindowsChangedMessage(), 0u, 0);
            }
        }
        const auto toolbarMode = toolbarSpec.mode;
        const bool isAdvancedContent = advancedPreviewHost_.AdvancedActive() || advancedPreviewActivationPending_ ||
            CurrentBrowseContentIsModel() || startupDirectModelEntryPending_ ||
            modelStaticPreviewActive_ || modelRealtimeActivationPending_;
        const bool pinnedAdvanced = isAdvancedContent &&
            !CurrentBrowseContentIsModel() && !startupDirectModelEntryPending_;
        if (pinnedAdvanced && !advancedPreviewToolbarHeldHidden_ &&
            toolbarContentTransitionPhase_ == ToolbarContentTransitionPhase::None) {
            const bool preserveHidden = settings_.toolbarAutoHideEnabled &&
                (startupToolbarPreferencePending_ ? !settings_.toolbarShowOnStartup
                                                  : toolbarAutoHideTarget_ >= 0.5f);
            if (startupToolbarPreferencePending_) startupToolbarPreferencePending_ = false;
            if (preserveHidden) {
                advancedPreviewToolbarHeldHidden_ = true;
                toolbarRevealBlockedUntilZoneExit_ = true;
            }
        }
        if (pinnedAdvanced && !advancedPreviewToolbarHeldHidden_) {
            toolbarHoldHiddenAfterContentTypeChange_ = false;
        }
        const bool startupToolbarWaitingForFirstImage = startupToolbarPreferencePending_ &&
            startupHasInitialPath_ && !currentImage_ && !advancedPreviewHost_.Browse2DActive() &&
            !isAdvancedContent && !IsCompareVisualMode();
        const bool startupToolbarReady = startupToolbarPreferencePending_ &&
            ToolbarCursorAutoHideEligible();
        auto projectToolbarVisibility = [&]() {
            NavigationUiTrace visibilityTrace(L"ToolbarVisibilityProjection", navigationActiveSerial_, imageLoad_.CurrentGeneration());
            if (toolbarContentTransitionPhase_ != ToolbarContentTransitionPhase::None ||
                editWorkspaceExitVisualActive_) {
                CancelToolbarAutoHideIdleTimer();
            } else if (startupToolbarWaitingForFirstImage) {
                // Preserve the selected startup state through WM_SIZE / layout passes
                // while the first requested image is still decoding. In particular,
                // the visible-start preference must not be replaced by a hidden blank
                // window just before its first image arrives.
                const bool startToolbarHidden = settings_.toolbarAutoHideEnabled &&
                    !settings_.toolbarShowOnStartup;
                SetToolbarAutoHideStateImmediate(startToolbarHidden, false);
            } else if (startupToolbarReady) {
                // The first real browsing canvas inherits the already-final startup
                // state. Startup is initialization, not an interaction, so neither
                // preference is animated.
                startupToolbarPreferencePending_ = false;
                const bool startToolbarHidden = settings_.toolbarAutoHideEnabled &&
                    !settings_.toolbarShowOnStartup;
                if (startToolbarHidden) {
                    SetToolbarAutoHideStateImmediate(true, false);
                    toolbarHoldHiddenAfterContentTypeChange_ = true;
                } else {
                    SetToolbarAutoHideStateImmediate(false, false);
                    toolbarHoldHiddenAfterContentTypeChange_ = false;
                    ScheduleToolbarAutoHideAfterIdle(false);
                }
            } else if (pinnedAdvanced && advancedPreviewToolbarHeldHidden_) {
                CancelToolbarAutoHideIdleTimer();
                ensureImmediateVisibility(true);
            } else if (advancedPreviewHost_.AdvancedActive() && normalThumbnailBrowserState_.visible) {
                // F-thumbnail is an explicit modal takeover, not passive auto-hide.
                // Keep the 3D toolbar retracted for the whole thumbnail transaction
                // even when the user's global toolbar auto-hide preference is off.
                CancelToolbarAutoHideIdleTimer();
                SetToolbarAutoHideTarget(true, true);
            } else if (pinnedAdvanced) {
                CancelToolbarAutoHideIdleTimer();
                toolbarHoldHiddenAfterContentTypeChange_ = false;
                ensureImmediateVisibility(false);
            } else if (toolbarHoldHiddenAfterContentTypeChange_) {
                CancelToolbarAutoHideIdleTimer();
                ensureImmediateVisibility(true);
            } else if (!settings_.toolbarAutoHideEnabled) {
                CancelToolbarAutoHideIdleTimer();
                SetToolbarAutoHideTarget(false, true);
            } else if (toolbarExternalDeactivated_) {
                CancelToolbarAutoHideIdleTimer();
                SetToolbarAutoHideTarget(true, true);
            } else if (!ToolbarCursorAutoHideEligible()) {
                CancelToolbarAutoHideIdleTimer();
                SetToolbarAutoHideTarget(false);
            } else {
                ScheduleToolbarAutoHideAfterIdle(false);
            }
        };
        const bool hasSequence = sequenceSession_.Frames().size() > 1;
        const bool sequenceActive = toolbarMode == fasticc::ToolbarLayoutMode::Sequence;
        const bool sequenceBufferLock = SequenceBufferingInteractionLocked();
        const bool cropWorkspace = toolbarMode == fasticc::ToolbarLayoutMode::Crop;
        const bool splitWorkspace = toolbarMode == fasticc::ToolbarLayoutMode::Split;
        const fasticc::OperationGate operationGate = CurrentOperationGate();

        if (toolbarMode == fasticc::ToolbarLayoutMode::QuickEdit) {
            ApplyToolbarPresentationSpecState(toolbarSpec);
            projectToolbarVisibility();
            return;
        }

        if (toolbarMode == fasticc::ToolbarLayoutMode::Edit) {
            const bool interactive = operationGate.CanMutateImage().allowed;
            const bool autoOptimizeEligible = CurrentAutoOptimizeEligible(nullptr);
            for (HWND control : {editorColorExposureButton_, editorColorContrastButton_, editorColorHighlightsButton_,
                    editorColorShadowsButton_, editorColorTemperatureButton_, editorColorTintButton_,
                    editorColorVibranceButton_, editorColorSaturationButton_, editorColorHueButton_, editorColorHslSaturationButton_,
                    editorColorLightnessButton_, editorEffectsTextureButton_, editorEffectsClarityButton_,
                    editorEffectsDehazeButton_, editorEffectsVignetteButton_, editorEffectsGrainButton_, editorEffectsGrainSizeButton_}) {
                SetControlEnabledIfChanged(control, interactive);
            }
            const bool autoOptEnabled = editWorkspaceRuntime_.Active() && CurrentEditSessionState().autoOptimize.enabled;
            SetControlEnabledIfChanged(editorAutoToggleButton_, interactive && autoOptimizeEligible);
            for (HWND control : {editorAutoStrengthButton_, editorAutoLuminanceButton_, editorAutoColorButton_, editorAutoResetButton_}) {
                SetControlEnabledIfChanged(control, interactive && autoOptimizeEligible && autoOptEnabled);
            }
            for (std::size_t i = 1; i < kEditorParameterCount; ++i) {
                const bool enabled = EditorParameterInputAllowed() && IsWindowEnabled(EditorControlForParameter(static_cast<EditorParameterKind>(i)));
                for (HWND control : {editorParameterWidgets_[i].value, editorParameterWidgets_[i].slider, editorParameterWidgets_[i].collapse, editorParameterWidgets_[i].minimum, editorParameterWidgets_[i].maximum})
                    SetControlEnabledIfChanged(control, enabled);
            }
        }

        if (toolbarMode == fasticc::ToolbarLayoutMode::PdfReading ||
            toolbarMode == fasticc::ToolbarLayoutMode::PdfPageSelection) {
            EnsurePdfControls();
            const std::uint32_t pageCount = pdfRuntime_.Document().PageCount();
            const std::uint32_t toolbarPage = PdfNavigationBasePage();
            const std::uint32_t pageNumber = pageCount ? std::min(toolbarPage + 1u, pageCount) : 0u;
            if (pdfPageEdit_ && GetFocus() != pdfPageEdit_) {
                SetControlTextIfChanged(pdfPageEdit_, std::to_wstring(pageNumber));
            }
            if (pdfPageTotalLabel_) {
                SetControlTextIfChanged(pdfPageTotalLabel_, L"/ " + std::to_wstring(pageCount));
            }
            const bool transientPdfOcrSplit = ocrOverlay_.UsesSplitWorkspace() && !ocrOverlay_.IsDocumentMode();
            SetControlEnabledIfChanged(pdfPageEdit_, !transientPdfOcrSplit && pageCount > 0u);
            if (pdfZoomRatioButton_) {
                const float scale = CurrentScale();
                const int percent = static_cast<int>(std::lround(scale * 100.0f));
                SetControlTextIfChanged(pdfZoomRatioButton_, std::to_wstring(percent) + L"%");
                SetControlEnabledIfChanged(pdfZoomRatioButton_, pageCount > 0u);
            }
            std::wstring pdfTextTooltip;
            if (pdfRuntime_.SearchBusy()) {
                pdfTextTooltip = L"正在检查文档文字内容…";
            } else if (pdfRuntime_.HasText()) {
                pdfTextTooltip = L"文本处理：按页查看 PDF 原生文字，并搜索定位文档内容";
            } else if (!pdfRuntime_.TextStatusError().empty()) {
                pdfTextTooltip = L"无法读取文档文字内容：" + pdfRuntime_.TextStatusError();
            } else {
                pdfTextTooltip = L"文档没有可处理的文字内容；扫描件请使用内容识别";
            }
            UpdateTooltipText(pdfSearchButton_, pdfRuntime_.TextTooltipText(), pdfTextTooltip);
            SetControlEnabledIfChanged(pdfSearchEdit_, pdfRuntime_.SearchPanelActive() && !pdfRuntime_.SearchBusy());
            SetControlEnabledIfChanged(pdfSearchGoButton_, pdfRuntime_.SearchPanelActive() && !pdfRuntime_.SearchBusy());
            SetControlEnabledIfChanged(pdfSearchCloseButton_, pdfRuntime_.SearchPanelActive());
            const std::size_t selected = static_cast<std::size_t>(std::count(pdfRuntime_.PageSelection().begin(), pdfRuntime_.PageSelection().end(), true));
            SetControlTextIfChanged(pdfSelectionStatusButton_, L"已选 " + std::to_wstring(selected) + L" / " + std::to_wstring(pageCount));
            SetControlEnabledIfChanged(pdfSelectionStatusButton_, false);
        }

        if (splitWorkspace) {
            const bool interactive = !splitPreparing_ && !splitExporting_ && splitSourceImage_ != nullptr;
            SetControlEnabledIfChanged(splitRowsEdit_, interactive);
            SetControlEnabledIfChanged(splitColsEdit_, interactive);
        }
        if (toolbarMode == fasticc::ToolbarLayoutMode::Collage) {
            const bool hasItems = !collageExporting_ && collageSession_.ItemCount() > 0u;
            const bool gridInteractive = hasItems &&
                collageSession_.Style().kind == fasticc::CollageLayoutKind::Grid;
            SetControlEnabledIfChanged(collageRowsEdit_, gridInteractive);
            SetControlEnabledIfChanged(collageColsEdit_, gridInteractive);
            SetControlEnabledIfChanged(collageOutputWidthEdit_, hasItems);
            SetControlEnabledIfChanged(collageOutputHeightEdit_, hasItems);
        }

        // Primary toolbar button enabled/checked state is projected by ToolbarPresentationSpec.
        const bool sourceTimedAnimation = sequenceActive && SequenceUsesEmbeddedAnimation();
        SetControlEnabledIfChanged(fpsEdit_, IsSequenceWorkspace() && !sourceTimedAnimation);
        SetControlEnabledIfChanged(fpsLabel_, IsSequenceWorkspace());
        if (sourceTimedAnimation != sequenceSession_.FpsShowsSourceTiming()) {
            if (fpsEdit_) {
                sequenceSession_.BeginFpsControlUpdate();
                SetControlTextIfChanged(fpsEdit_, sourceTimedAnimation ? L"原速" : std::to_wstring(sequenceSession_.Fps()));
                sequenceSession_.EndFpsControlUpdate();
            }
            if (fpsLabel_) SetControlTextIfChanged(fpsLabel_, sourceTimedAnimation ? L"帧时" : L"FPS");
            sequenceSession_.SetFpsShowsSourceTiming(sourceTimedAnimation);
        }
        SetControlEnabledIfChanged(frameEdit_, sequenceActive);

        for (HWND parameter : {chromaToleranceScrubButton_, chromaToleranceEdit_,
                chromaConnectivityScrubButton_, chromaConnectivityEdit_}) {
            SetControlEnabledIfChanged(parameter, !sequenceBufferLock && CanAdjustChromaParameter(parameter));
        }
        SetControlEnabledIfChanged(chromaBackgroundTransparentButton_, !sequenceBufferLock && IsChromaMode() && !chromaBusy_);
        SetControlEnabledIfChanged(chromaBackgroundColorButton_, !sequenceBufferLock && IsChromaMode() && !chromaBusy_);

        const bool cropControlsActive = (cropWorkspace ||
            (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform));
        for (HWND control : {cropPixelWidthEdit_, cropPixelHeightEdit_,
                transformDpiEdit_, transformResizeWidthEdit_, transformResizeHeightEdit_,
                transformExpandWidthEdit_, transformExpandHeightEdit_,
                transformExpandTopEdit_, transformExpandBottomEdit_, transformExpandLeftEdit_, transformExpandRightEdit_,
                cropAspectFreeButton_, cropAspectSquareButton_, cropAspectFourThreeButton_,
                cropAspectThreeTwoButton_, cropAspectSixteenNineButton_, cropAspectThreeFourButton_,
                cropAspectTwoThreeButton_, cropAspectNineSixteenButton_}) {
            SetControlEnabledIfChanged(control, cropControlsActive &&
                (!editWorkspaceRuntime_.Active() || operationGate.CanMutateImage().allowed));
        }
        if (cropAspectButton_) {
            SetControlTextIfChanged(cropAspectButton_, CropAspectSelectionName());
        }
        UpdateCropDimensionsDisplay();
        SetControlEnabledIfChanged(redactBrushSizeButton_,
            IsRedactMode() && !editorAnnotationMoveMode_ &&
            (editorAnnotationEraserMode_ ? CanEditAnnotationObjects() :
                redactTool_ == fasticc::RedactToolKind::Brush));
        SetControlEnabledIfChanged(redactEraserSizeEdit_,IsRedactMode() && !redactGestureActive_ &&
            !editorAnnotationMoveMode_ && (editorAnnotationEraserMode_ ? CanEditAnnotationObjects() :
                redactTool_==fasticc::RedactToolKind::Brush && AnnotationBrushSourceDiameterFactor()>0.0 &&
                (!FullEditorVisible() || CurrentOperationGate().CanMutateImage().allowed)));
        if (IsRedactMode() && GetFocus()!=redactEraserSizeEdit_) SyncAnnotationEraserSizeText();
        sequenceSession_.BeginFrameControlUpdate();
        if (frameEdit_) SetControlTextIfChanged(frameEdit_, sequenceActive ? std::to_wstring(sequenceSession_.Cursor() + 1) : L"1");
        if (frameTotalLabel_) SetControlTextIfChanged(frameTotalLabel_, L"/ " + std::to_wstring(hasSequence ? sequenceSession_.Frames().size() : 0));
        sequenceSession_.EndFrameControlUpdate();
        {
            NavigationUiTrace stateTrace(L"ToolbarControlProjection", navigationActiveSerial_, imageLoad_.CurrentGeneration());
            ApplyToolbarPresentationSpecState(toolbarSpec);
        }
        projectToolbarVisibility();
        {
            NavigationUiTrace tooltipTrace(L"ToolbarTooltipProjection", navigationActiveSerial_, imageLoad_.CurrentGeneration());
            RefreshContextTooltips();
        }
        UpdateToolbarMinimumWidth();
    }

    void UpdateSequencePositionControls(bool force = false) {
        if (!SequenceActive()) {
            return;
        }
        const ULONGLONG now = GetTickCount64();
        if (!force && GetFocus() == frameEdit_) {
            return;
        }
        if (!force && sequenceSession_.Playing() && now - lastSequenceControlTick_ < 100u) {
            return;
        }
        lastSequenceControlTick_ = now;
        sequenceSession_.BeginFrameControlUpdate();
        if (frameEdit_) {
            SetControlTextIfChanged(frameEdit_, std::to_wstring(sequenceSession_.Cursor() + 1));
        }
        if (frameTotalLabel_) {
            SetControlTextIfChanged(frameTotalLabel_, L"/ " + std::to_wstring(sequenceSession_.Frames().size()));
        }
        sequenceSession_.EndFrameControlUpdate();
    }

    void ShowOcrConfigurationPrompt(fasticc::ocr::OcrConfigState state) {
        std::wstring content = L"使用腾讯云 OCR 前，需要先配置 SecretId 和 SecretKey。";
        if (state == fasticc::ocr::OcrConfigState::MissingSecretId) {
            content = L"还需要配置腾讯云 SecretId。";
        } else if (state == fasticc::ocr::OcrConfigState::MissingSecretKey) {
            content = L"还需要配置腾讯云 SecretKey。";
        } else if (state == fasticc::ocr::OcrConfigState::Invalid) {
            content = L"OCR 配置无效，请检查配置内容。";
        }
        const TASKDIALOG_BUTTON buttons[] = {
            {kOcrPromptConfigure, L"前往配置"},
            {kOcrPromptCancel, L"取消"}
        };
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.hwndParent = hwnd_;
        config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
        config.pszWindowTitle = L"Qiewer";
        config.pszMainInstruction = L"尚未配置 OCR";
        config.pszContent = content.c_str();
        config.pszMainIcon = TD_WARNING_ICON;
        config.cButtons = static_cast<UINT>(std::size(buttons));
        config.pButtons = buttons;
        config.nDefaultButton = kOcrPromptConfigure;
        int pressed = kOcrPromptCancel;
        if (SUCCEEDED(TaskDialogIndirect(&config, &pressed, nullptr, nullptr)) &&
            pressed == kOcrPromptConfigure) {
            OpenSettingsToOcrConfiguration(state);
        }
    }

    void OpenSettingsToOcrConfiguration(fasticc::ocr::OcrConfigState state) {
        const fasticc::OcrConfigFocus focus =
            state == fasticc::ocr::OcrConfigState::MissingSecretKey
                ? fasticc::OcrConfigFocus::SecretKey
                : fasticc::OcrConfigFocus::SecretId;
        OpenSettings(focus);
    }

    bool EnsureOcrConfigured(fasticc::ocr::OcrConfiguration& configuration) {
        configuration = fasticc::ocr::LoadOcrConfiguration(settings_);
        const fasticc::ocr::OcrConfigState state =
            fasticc::ocr::CheckOcrConfiguration(configuration);
        if (state == fasticc::ocr::OcrConfigState::Ready) return true;
        ShowOcrConfigurationPrompt(state);
        return false;
    }

    void ShowOcrAuthenticationFailure() {
        const TASKDIALOG_BUTTON buttons[] = {
            {kOcrAuthConfigure, L"检查配置"},
            {kOcrAuthClose, L"关闭"}
        };
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.hwndParent = hwnd_;
        config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
        config.pszWindowTitle = L"Qiewer";
        config.pszMainInstruction = L"腾讯云 OCR 鉴权失败";
        config.pszContent = L"请检查 SecretId 和 SecretKey。";
        config.pszMainIcon = TD_WARNING_ICON;
        config.cButtons = static_cast<UINT>(std::size(buttons));
        config.pButtons = buttons;
        config.nDefaultButton = kOcrAuthConfigure;
        int pressed = kOcrAuthClose;
        if (SUCCEEDED(TaskDialogIndirect(&config, &pressed, nullptr, nullptr)) &&
            pressed == kOcrAuthConfigure) {
            OpenSettingsToOcrConfiguration(fasticc::ocr::OcrConfigState::Ready);
        }
    }

    void HandleOcrFailure(const fasticc::ocr::OcrResult& result) {
        std::wstring diagnostics = L"kind=" +
            std::to_wstring(static_cast<unsigned int>(result.errorKind));
        if (!result.errorCode.empty()) diagnostics += L" code=" + result.errorCode;
        if (!result.requestId.empty()) diagnostics += L" requestId=" + result.requestId;
        fasticc::AppendDiagnosticLog(L"OCR_ERROR", diagnostics);

        switch (result.errorKind) {
            case fasticc::ocr::OcrErrorKind::CredentialsMissing:
                ShowOcrConfigurationPrompt(fasticc::ocr::CheckOcrConfiguration(
                    fasticc::ocr::LoadOcrConfiguration(settings_)));
                return;
            case fasticc::ocr::OcrErrorKind::Signature:
                ShowOcrAuthenticationFailure();
                return;
            case fasticc::ocr::OcrErrorKind::Network:
                ShowCenteredMessageBox(hwnd_, L"无法连接腾讯云 OCR，请检查网络后重试。",
                    L"腾讯云 OCR", MB_OK | MB_ICONWARNING);
                return;
            case fasticc::ocr::OcrErrorKind::Timeout:
                ShowCenteredMessageBox(hwnd_, L"OCR 请求超时，请稍后重试。",
                    L"腾讯云 OCR", MB_OK | MB_ICONWARNING);
                return;
            case fasticc::ocr::OcrErrorKind::InvalidResponse:
                ShowCenteredMessageBox(hwnd_, L"OCR 服务返回了无效响应。",
                    L"腾讯云 OCR", MB_OK | MB_ICONWARNING);
                return;
            case fasticc::ocr::OcrErrorKind::LocalLanguageUnavailable:
                ShowCenteredMessageBox(hwnd_,
                    result.errorMessage.empty() ? L"Windows OCR 没有可用的识别语言。" : result.errorMessage.c_str(),
                    L"Windows 本地 OCR", MB_OK | MB_ICONWARNING);
                return;
            case fasticc::ocr::OcrErrorKind::Api:
            case fasticc::ocr::OcrErrorKind::Http:
            case fasticc::ocr::OcrErrorKind::QuotaExceeded:
            case fasticc::ocr::OcrErrorKind::ImageTooLarge:
            case fasticc::ocr::OcrErrorKind::UnsupportedFormat:
            case fasticc::ocr::OcrErrorKind::Internal:
                ShowCenteredMessageBox(
                    hwnd_,
                    result.errorMessage.empty() ? L"腾讯云 OCR 请求失败。" : result.errorMessage.c_str(),
                    L"腾讯云 OCR", MB_OK | MB_ICONWARNING);
                return;
            case fasticc::ocr::OcrErrorKind::Cancelled:
            case fasticc::ocr::OcrErrorKind::None:
                return;
        }
    }

    void CloseOcrWorkspace(bool animateLayout = true) {
        if (pointerInteractionOwner_ == fasticc::PointerInteractionOwner::OcrSplitDivider) {
            CancelPointerInteraction();
            EndPointerInteraction();
        }
        ocrSplitDividerHovered_ = false;
        const bool wasVisible = ocrOverlay_.IsVisible();
        const bool ownedSplit = ocrOverlay_.UsesSplitWorkspace();
        const D2D1_RECT_F splitStart = wasVisible && ownedSplit && bitmap_
            ? DestinationRect() : D2D1::RectF();
        ocrOverlay_.Close();
        if (wasVisible && hwnd_ && IsWindow(hwnd_)) {
            // OCR owns a real split workspace for both normal images and PDF.
            // Restore the master viewport only after the right pane has been
            // destroyed so no stale overlay/toolbar geometry survives.
            LayoutToolbarButtons();
            UpdateToolbarState();
            ClampPan();
            if (animateLayout && ownedSplit && bitmap_ &&
                splitStart.right > splitStart.left && splitStart.bottom > splitStart.top) {
                StartNormalRectVisualAnimation(splitStart, kCompareModeVisualDurationMs);
            }
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    bool StartOcrWorkspace(const std::wstring& status = L"正在识别文字…",
        const std::wstring& title = L"OCR 识别结果") {
        CloseOcrWorkspace(false);
        const D2D1_RECT_F sourceRect = bitmap_ ? DestinationRect() : D2D1::RectF();
        if (!ocrOverlay_.BeginWorkspace(
                hwnd_, instance_, OcrWorkspacePanelRect(), status, title)) return false;
        LayoutToolbarButtons();
        UpdateToolbarState();
        ClampPan();
        if (bitmap_ && sourceRect.right > sourceRect.left && sourceRect.bottom > sourceRect.top) {
            StartNormalRectVisualAnimation(sourceRect, kCompareModeVisualDurationMs);
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    void PresentOcrResult(const std::wstring& content) {
        if (!ocrOverlay_.ShowResult(content)) {
            CloseOcrWorkspace();
            ShowToast(L"无法显示 OCR 结果", fasticc::UiToastKind::WarningOrError);
        }
    }

    bool PostOcrCompletion(UINT message, std::uintptr_t id) {
        return !(ControlledGuiValidationMode() &&
                    GetEnvironmentVariableW(L"QIEWER_TEST_FAIL_OCR_COMPLETION_POST", nullptr, 0u)) &&
            hwnd_ && PostMessageW(hwnd_, message, 0, static_cast<LPARAM>(id));
    }

    void RecordOcrTerminal(std::uint64_t generation) noexcept {
        auto recorded = ocrTerminalFailure_.load(std::memory_order_acquire);
        while (recorded < generation && !ocrTerminalFailure_.compare_exchange_weak(
                recorded, generation, std::memory_order_acq_rel)) {}
    }

    void PublishOcrResult(std::unique_ptr<OcrAsyncResult> result) {
        const auto generation = result->generation;
        ocrAsyncGate_.DeliverIfCurrent(result->ticket, [this, &result, generation]() {
            const auto publication = ocrResultMailbox_.PublishRetained(std::move(result),
                [this](std::uintptr_t id) { return PostOcrCompletion(kMessageOcrReady, id); });
            if (publication.id == 0u) RecordOcrTerminal(generation);
            return publication.id != 0u;
        });
    }

    static void DeleteOwnedOcrPreparation(OcrPrepareAsyncResult& prepared) noexcept {
        prepared.requestImageOwner.reset();
    }

    struct OcrImageEncoderScope {
        HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IWICImagingFactory* factory = nullptr;
        ~OcrImageEncoderScope() {
            SafeRelease(factory);
            if (SUCCEEDED(comHr)) CoUninitialize();
        }
    };

    static bool IsOcrExclusiveNameCollision(HRESULT hr, const wchar_t* stage,
                                             const FileIdentityRecord& identity) noexcept {
        return !identity.valid && stage && wcscmp(stage, L"create-file-stream") == 0 &&
            (hr == STG_E_FILEALREADYEXISTS || hr == HRESULT_FROM_WIN32(ERROR_FILE_EXISTS) ||
             hr == HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS));
    }

    static HRESULT EncodeOcrStagedJpeg(OcrStagedInputLease& staged, const DecodedImage& image,
                                       int quality, IWICImagingFactory* factory,
                                       const wchar_t** failedStage = nullptr) {
        // Retry a genuinely colliding exclusive name, not an access denial,
        // encoder failure, or a file that might already belong to this lease.
        constexpr unsigned kMaximumAttempts = 4u;
        for (unsigned attempt = 0; attempt < kMaximumAttempts; ++attempt) {
            const wchar_t* stage = nullptr;
            const HRESULT hr = EncodeImageToFile(staged.path, GUID_ContainerFormatJpeg,
                image, quality, {}, factory, false, 0u, &staged.identity, nullptr, &stage);
            if (failedStage) *failedStage = stage;
            if (!IsOcrExclusiveNameCollision(hr, stage, staged.identity) ||
                attempt + 1u == kMaximumAttempts) return hr;
            // The colliding path was never ours. Do not delete it or reuse it.
            staged.path = (std::filesystem::path(staged.path).parent_path() /
                (L"qiewer_ocr_retry_" + CreateUniqueTempToken() + L".jpg")).wstring();
        }
        return E_UNEXPECTED;
    }

    void StartPreparedOcrRequest(OcrPrepareAsyncResult prepared) try {
        if (prepared.generation != ocrGeneration_.load(std::memory_order_acquire) ||
            !ocrAsyncGate_.CanCommit(prepared.ticket) ||
            prepared.imageGeneration != ocrImageGeneration_.load(std::memory_order_acquire) ||
            !SamePath(prepared.sourcePath, CurrentSourcePath()) ||
            !IsOcrEditInputSnapshotCurrent(prepared.editInput, prepared.sourcePath)) {
            DeleteOwnedOcrPreparation(prepared);
            RetireCurrentOcrRequestIfCurrent(prepared.generation, prepared.ticket);
            return;
        }

        std::uint64_t requestId = 0u;
        const std::uint64_t requestGeneration = prepared.generation;
        const bool sourceIsPdfPage = prepared.sourceIsPdfPage;
        const std::uint32_t pdfPageIndex = prepared.pdfPageIndex;
        const bool regional = prepared.regional;
        const OcrEditInputSnapshot editInput = prepared.editInput;
        const fasticc::ocr::OcrRequestStart requestStart = ocrController_.Start(
            fasticc::ocr::OcrRequestContext{
                prepared.requestImagePath,
                prepared.sourcePath,
                prepared.imageGeneration,
                false}, // The identity lease owns this staged file, not the pathname.
            prepared.configuration,
            [this, requestGeneration, ticket = prepared.ticket, sourceIsPdfPage, pdfPageIndex, regional,
             editInput, requestImageOwner = prepared.requestImageOwner](std::uint64_t completedRequestId,
                fasticc::ocr::OcrRequestContext context,
                fasticc::ocr::OcrResult result) mutable {
                requestImageOwner.reset();
                if (shuttingDown_.load(std::memory_order_acquire)) return;
                try {
                    auto message = std::make_unique<OcrAsyncResult>();
                    message->generation = requestGeneration;
                    message->ticket = ticket;
                    message->requestId = completedRequestId;
                    message->imageGeneration = context.imageGeneration;
                    message->editInput = editInput;
                    message->sourcePath = std::move(context.sourcePath);
                    message->result = std::move(result);
                    message->sourceIsPdfPage = sourceIsPdfPage;
                    message->pdfPageIndex = pdfPageIndex;
                    message->regional = regional;
                    PublishOcrResult(std::move(message));
                } catch (...) {
                    RecordOcrTerminal(requestGeneration);
                }
            },
            &requestId);
        if (requestStart != fasticc::ocr::OcrRequestStart::Started) {
            DeleteOwnedOcrPreparation(prepared);
            ocrBusy_ = false;
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::OcrProcessing);
            CloseOcrWorkspace();
            UpdateTitle();
            InvalidateRect(hwnd_, nullptr, FALSE);
            if (requestStart == fasticc::ocr::OcrRequestStart::NotConfigured) {
                ShowOcrConfigurationPrompt(fasticc::ocr::CheckOcrConfiguration(
                    fasticc::ocr::LoadOcrConfiguration(settings_)));
            } else if (requestStart == fasticc::ocr::OcrRequestStart::UnsupportedImage) {
                ShowToast(L"当前图片格式不支持 OCR");
            } else if (requestStart == fasticc::ocr::OcrRequestStart::Busy) {
                ShowToast(L"正在识别，请稍候");
            } else {
                ShowCenteredMessageBox(hwnd_, L"无法启动 OCR 后台任务。",
                    L"腾讯云 OCR", MB_OK | MB_ICONWARNING);
            }
            return;
        }
        ocrRequestId_ = requestId;
    } catch (...) {
        DeleteOwnedOcrPreparation(prepared);
        RetireCurrentOcrRequestIfCurrent(prepared.generation, prepared.ticket);
        ShowToast(L"无法启动 OCR 后台任务", fasticc::UiToastKind::WarningOrError);
    }

    void HandleOcrPrepared(OcrPrepareAsyncResult* rawResult) {
        std::unique_ptr<OcrPrepareAsyncResult> result(rawResult);
        if (!result) return;
        const bool current = result->generation == ocrGeneration_.load(std::memory_order_acquire) &&
            ocrAsyncGate_.CanCommit(result->ticket) &&
            result->imageGeneration == ocrImageGeneration_.load(std::memory_order_acquire) &&
            SamePath(result->sourcePath, CurrentSourcePath()) &&
            IsOcrEditInputSnapshotCurrent(result->editInput, result->sourcePath);
        if (!current) {
            DeleteOwnedOcrPreparation(*result);
            RetireCurrentOcrRequestIfCurrent(result->generation, result->ticket);
            return;
        }
        if (!result->error.empty() || result->requestImagePath.empty()) {
            DeleteOwnedOcrPreparation(*result);
            ocrBusy_ = false;
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::OcrProcessing);
            CloseOcrWorkspace();
            UpdateTitle();
            InvalidateRect(hwnd_, nullptr, FALSE);
            ShowCenteredMessageBox(
                hwnd_,
                (result->error.empty() ? L"无法准备当前图片用于 OCR。" : result->error).c_str(),
                L"腾讯云 OCR", MB_OK | MB_ICONWARNING);
            return;
        }
        ocrOverlay_.UpdateStatus(L"正在识别文字…");
        StartPreparedOcrRequest(std::move(*result));
    }

    bool CaptureOcrEditInputSnapshot(
        const std::wstring& sourcePath,
        OcrEditInputSnapshot& snapshot) const {
        const auto& runtime = editWorkspaceRuntime_;
        snapshot.recipeRevision = runtime.Recipe().revision;
        snapshot.recipeBacked = !runtime.Recipe().Empty();
        snapshot.sessionBacked = runtime.Session().Active();
        if (!snapshot.sessionBacked) {
            if (!sourcePath.empty()) {
                snapshot.sourceIdentity = ClipboardCopySourceIdentity(sourcePath, false);
                if (snapshot.recipeBacked && !snapshot.sourceIdentity.valid) return false;
            }
            return true;
        }

        snapshot.documentId = runtime.Document().Id();
        snapshot.contextEpoch = runtime.ContextEpoch();
        snapshot.previewGeneration = runtime.CurrentPreviewGeneration();
        snapshot.sessionStateVersion = runtime.Session().StateVersion();
        snapshot.sourceIdentity = runtime.SourceIdentity();
        if (!runtime.OriginalPreview() || !SamePath(sourcePath, runtime.SourcePath()) ||
            (!sourcePath.empty() && !snapshot.sourceIdentity.valid)) {
            return false;
        }
        return runtime.IsPreviewCurrent(
            snapshot.previewGeneration, snapshot.contextEpoch, snapshot.sourceIdentity,
            snapshot.documentId, snapshot.sessionStateVersion);
    }

    bool IsOcrEditInputSnapshotCurrent(
        const OcrEditInputSnapshot& snapshot,
        const std::wstring& sourcePath) const {
        const auto& runtime = editWorkspaceRuntime_;
        if (snapshot.recipeRevision != runtime.Recipe().revision ||
            snapshot.recipeBacked != !runtime.Recipe().Empty() ||
            snapshot.sessionBacked != runtime.Session().Active()) {
            return false;
        }
        if (!snapshot.sessionBacked) {
            if (sourcePath.empty() || !snapshot.sourceIdentity.valid) return true;
            const FileIdentityRecord currentIdentity = ClipboardCopySourceIdentity(sourcePath, false);
            return currentIdentity.valid && SameFileIdentity(snapshot.sourceIdentity, currentIdentity);
        }
        if (!SamePath(sourcePath, runtime.SourcePath())) return false;
        return runtime.IsPreviewCurrent(
            snapshot.previewGeneration, snapshot.contextEpoch, snapshot.sourceIdentity,
            snapshot.documentId, snapshot.sessionStateVersion);
    }

    std::wstring BuildOcrImageCacheKey(
        const std::wstring& sourcePath,
        std::uint64_t imageGeneration,
        bool sourceIsPdfPage,
        std::uint32_t pdfPageIndex,
        const OcrEditInputSnapshot& editInput) const {
        std::wstring key = sourcePath.empty()
            ? L"#memory:" + std::to_wstring(imageGeneration)
            : ToLower(std::filesystem::path(sourcePath).lexically_normal().wstring());
        if (sourceIsPdfPage) key += L"#page:" + std::to_wstring(pdfPageIndex);
        if (editInput.sessionBacked) {
            key += L"#document:" + std::to_wstring(editInput.documentId.value) +
                L"#context:" + std::to_wstring(editInput.contextEpoch) +
                L"#state:" + std::to_wstring(editInput.sessionStateVersion) +
                L"#recipe:" + std::to_wstring(editInput.recipeRevision);
        } else if (editInput.recipeBacked) {
            key += L"#recipe:" + std::to_wstring(editInput.recipeRevision);
        }
        return key;
    }

    static constexpr std::uintmax_t kMaximumOcrRawBytes =
        (10u * 1024u * 1024u / 4u) * 3u;

    static bool CanUseOriginalOcrSourcePath(
        bool sessionBacked,
        bool recipeBacked,
        bool sourceIsPdfPage,
        bool regional,
        bool supportedPath,
        bool sizeKnown,
        std::uintmax_t sourceBytes) noexcept {
        return !sessionBacked && !recipeBacked && !sourceIsPdfPage && !regional && supportedPath &&
            sizeKnown && sourceBytes > 0u && sourceBytes <= kMaximumOcrRawBytes;
    }

    std::shared_ptr<DecodedImage> RenderOcrSessionInput(
        const DecodedImage& fullSource,
        const fasticc::EditRecipe& recipe,
        const fasticc::EditSessionState& sessionSnapshot,
        const std::function<bool()>& shouldCancel,
        std::wstring* error) {
        const DecodedImage* sessionSource = &fullSource;
        std::shared_ptr<DecodedImage> recipeSource;
        if (!recipe.Empty()) {
            recipeSource = fasticc::ApplyEditRecipe(
                fullSource, recipe, shouldCancel, error, &restoreExecutionService_);
            if (!recipeSource || (shouldCancel && shouldCancel())) return {};
            sessionSource = recipeSource.get();
        }

        fasticc::EditSessionRenderResult execution{};
        auto rendered = fasticc::RenderEditSession(
            *sessionSource, sessionSnapshot, {}, shouldCancel, error,
            &restoreExecutionService_, &execution);
        if (execution.restoreDegraded || (execution.restoreRequested &&
            execution.restoreStatus != fasticc::RestoreSdkRunStatus::Success)) {
            if (error && error->empty()) {
                *error = L"Restore SDK 不可用，无法确认当前编辑结果用于 OCR。";
            }
            return {};
        }
        if (!rendered && error && error->empty() && !(shouldCancel && shouldCancel())) {
            *error = L"无法重放当前编辑会话用于 OCR。";
        }
        if (rendered && sessionSnapshot.convertToCmyk) {
            if (FAILED(ApplySessionCmykConversionToRenderedImage(nullptr, *rendered, shouldCancel))) {
                if (error && error->empty() && !(shouldCancel && shouldCancel())) {
                    *error = L"无法转换当前编辑会话的 CMYK 像素用于 OCR。";
                }
                return {};
            }
        }
        if (rendered) {
            const std::uint64_t pixelCount =
                static_cast<std::uint64_t>(rendered->width) * rendered->height;
            const auto& pixels = rendered->srgbPixels.empty()
                ? rendered->displayPixels : rendered->srgbPixels;
            if (rendered->width == 0u || rendered->height == 0u ||
                pixelCount > SIZE_MAX / 4u || pixels.size() < pixelCount * 4u) {
                if (error && error->empty()) *error = L"编辑会话没有可用于 OCR 的像素。";
                return {};
            }
        }
        return rendered;
    }

    void RetireCurrentOcrRequestIfCurrent(
        std::uint64_t generation,
        const fasticc::UiAsyncTicket& ticket) {
        if (generation != ocrGeneration_.load(std::memory_order_acquire) ||
            !ocrAsyncGate_.CanCommit(ticket)) {
            return;
        }
        ocrAsyncGate_.Cancel();
        ocrRequestId_ = 0u;
        ocrBusy_ = false;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::OcrProcessing);
        CloseOcrWorkspace();
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    static std::shared_ptr<DecodedImage> BuildOcrGestureRegionImage(
        const DecodedImage& source,
        const std::vector<fasticc::RedactPoint>& polygon) {
        if (source.width < 2u || source.height < 2u || polygon.size() < 3u) return nullptr;
        const auto& pixels = source.srgbPixels.empty() ? source.displayPixels : source.srgbPixels;
        const std::size_t expected = static_cast<std::size_t>(source.width) * source.height * 4u;
        if (pixels.size() < expected) return nullptr;

        struct P { float x; float y; };
        std::vector<P> points;
        points.reserve(polygon.size());
        float minX = static_cast<float>(source.width), minY = static_cast<float>(source.height);
        float maxX = 0.0f, maxY = 0.0f;
        for (const auto& p : polygon) {
            const P q{
                std::clamp(p.u, 0.0f, 1.0f) * static_cast<float>(source.width - 1u),
                std::clamp(p.v, 0.0f, 1.0f) * static_cast<float>(source.height - 1u)};
            points.push_back(q);
            minX = std::min(minX, q.x); maxX = std::max(maxX, q.x);
            minY = std::min(minY, q.y); maxY = std::max(maxY, q.y);
        }
        const int margin = 2;
        const int left = std::max(0, static_cast<int>(std::floor(minX)) - margin);
        const int top = std::max(0, static_cast<int>(std::floor(minY)) - margin);
        const int right = std::min(static_cast<int>(source.width), static_cast<int>(std::ceil(maxX)) + 1 + margin);
        const int bottom = std::min(static_cast<int>(source.height), static_cast<int>(std::ceil(maxY)) + 1 + margin);
        if (right - left < 2 || bottom - top < 2) return nullptr;

        auto output = std::make_shared<DecodedImage>();
        output->width = static_cast<UINT>(right - left);
        output->height = static_cast<UINT>(bottom - top);
        output->sourceWidth = output->width;
        output->sourceHeight = output->height;
        output->srgbPixels.assign(static_cast<std::size_t>(output->width) * output->height * 4u, 255u);

        std::vector<float> intersections;
        intersections.reserve(points.size());
        for (int y = top; y < bottom; ++y) {
            intersections.clear();
            const float scanY = static_cast<float>(y) + 0.5f;
            for (std::size_t i = 0u; i < points.size(); ++i) {
                const P& a = points[i];
                const P& b = points[(i + 1u) % points.size()];
                if ((a.y <= scanY && b.y > scanY) || (b.y <= scanY && a.y > scanY)) {
                    const float t = (scanY - a.y) / (b.y - a.y);
                    intersections.push_back(a.x + (b.x - a.x) * t);
                }
            }
            std::sort(intersections.begin(), intersections.end());
            for (std::size_t i = 0u; i + 1u < intersections.size(); i += 2u) {
                const int x0 = std::max(left, static_cast<int>(std::ceil(intersections[i])));
                const int x1 = std::min(right - 1, static_cast<int>(std::floor(intersections[i + 1u])));
                for (int x = x0; x <= x1; ++x) {
                    const std::size_t src = (static_cast<std::size_t>(y) * source.width + static_cast<std::size_t>(x)) * 4u;
                    const std::size_t dst = (static_cast<std::size_t>(y - top) * output->width +
                        static_cast<std::size_t>(x - left)) * 4u;
                    std::memcpy(output->srgbPixels.data() + dst, pixels.data() + src, 4u);
                }
            }
        }
        return output;
    }

    void RequestOcrForRegion(std::vector<fasticc::RedactPoint> regionPoints) {
        std::wstring reason;
        if (!OperationAvailable(kOperationOcr, &reason)) {
            if (!reason.empty()) ShowToast(reason);
            return;
        }
        const bool hdrBrowse = CurrentHdrBrowse2D();
        CloseOcrWorkspace();
        fasticc::ocr::OcrConfiguration configuration;
        if (!EnsureOcrConfigured(configuration)) return;
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动 OCR 结果通知", fasticc::UiToastKind::WarningOrError);
            return;
        }
        if (!StartOcrWorkspace(L"正在准备图片…")) {
            ShowToast(L"无法打开 OCR 分栏", fasticc::UiToastKind::WarningOrError);
            return;
        }

        const std::wstring sourcePath = CurrentSourcePath();
        const bool sourceIsPdfPage = pdfRuntime_.DocumentActive() && fasticc::IsPdfDocumentPath(sourcePath);
        const auto pdfOcrSession = sourceIsPdfPage ? pdfRuntime_.Session() : std::shared_ptr<fasticc::PdfDocumentSession>{};
        const std::uint32_t pdfOcrPageIndex = pdfRuntime_.PageIndex();
        OcrEditInputSnapshot editInput{};
        if (!CaptureOcrEditInputSnapshot(sourcePath, editInput)) {
            CloseOcrWorkspace();
            ShowCenteredMessageBox(hwnd_, L"当前编辑会话或源文件已变化，无法准备 OCR 图片。",
                L"腾讯云 OCR", MB_OK | MB_ICONWARNING);
            return;
        }
        const std::shared_ptr<DecodedImage> sourceImage = editInput.sessionBacked
            ? editWorkspaceRuntime_.OriginalPreview() : (hdrBrowse ? nullptr : currentImage_);
        const fasticc::EditRecipe recipeSnapshot = editWorkspaceRuntime_.Recipe();
        const fasticc::EditSessionState sessionSnapshot = editInput.sessionBacked
            ? CurrentEditSessionState() : fasticc::EditSessionState{};
        const auto transientBytes = currentClipboardEncodedBytes_;
        if (!sourceImage && (!hdrBrowse || !editInput.sourceIdentity.valid)) {
            CloseOcrWorkspace();
            ShowCenteredMessageBox(hwnd_, L"无法准备当前图片用于 OCR。",
                L"腾讯云 OCR", MB_OK | MB_ICONWARNING);
            return;
        }

        const bool regional = regionPoints.size() >= 3u;
        const std::uint64_t imageGeneration = ocrImageGeneration_.load(std::memory_order_acquire);
        const std::wstring cacheKey = BuildOcrImageCacheKey(
            sourcePath, imageGeneration, sourceIsPdfPage, pdfOcrPageIndex, editInput);
        const std::wstring ocrSourceIdentity = cacheKey;
        if (!regional) {
            std::lock_guard<std::mutex> lock(fullImageOcrCacheMutex_);
            auto it = fullImageOcrCache_.find(cacheKey);
            if (it != fullImageOcrCache_.end() && it->second.imageGeneration == imageGeneration) {
                PresentOcrResult(it->second.text);
                return;
            }
        }

        const std::uint64_t requestGeneration = ++ocrGeneration_;
        const fasticc::UiAsyncTicket ocrTicket = ocrAsyncGate_.Begin(ocrSourceIdentity);
        ocrBusy_ = true;
        ocrRequestId_ = 0u;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::OcrProcessing);
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);

        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back(
                [this, requestGeneration, imageGeneration, ocrTicket, sourcePath, sourceImage, sourceIsPdfPage, hdrBrowse,
                 pdfOcrSession, pdfOcrPageIndex, recipeSnapshot, sessionSnapshot, editInput, transientBytes,
                 regionPoints = std::move(regionPoints),
                 configuration = std::move(configuration), regional]() mutable {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority taskPriority(fasticc::TaskPriority::Background);
                    std::unique_ptr<OcrPrepareAsyncResult> prepared;
                    try {
                        prepared = std::make_unique<OcrPrepareAsyncResult>();
                        prepared->generation = requestGeneration;
                        prepared->ticket = ocrTicket;
                        prepared->imageGeneration = imageGeneration;
                        prepared->editInput = editInput;
                        prepared->sourcePath = sourcePath;
                        prepared->configuration = std::move(configuration);
                        prepared->sourceIsPdfPage = sourceIsPdfPage;
                        prepared->pdfPageIndex = pdfOcrPageIndex;
                        prepared->regional = regional;

                        const auto cancelled = [this, ocrTicket, requestGeneration, imageGeneration]() {
                            return ocrTicket.cancellation.IsCancelled() ||
                                shuttingDown_.load(std::memory_order_acquire) ||
                                requestGeneration != ocrGeneration_.load(std::memory_order_acquire) ||
                                imageGeneration != ocrImageGeneration_.load(std::memory_order_acquire);
                        };
                        constexpr UINT kOcrPrimaryEdge = 2600u;
                        constexpr UINT kPdfOcrPrimaryEdge = 3200u;
                        constexpr UINT kOcrFallbackEdge = 2200u;

                        bool useOriginal = false;
                        if (!editInput.sessionBacked && !editInput.recipeBacked &&
                            !sourceIsPdfPage && !regional &&
                            fasticc::ocr::TencentOcrClient::isSupportedImagePath(sourcePath)) {
                            std::error_code sizeError;
                            const std::uintmax_t sourceBytes = std::filesystem::file_size(sourcePath, sizeError);
                            useOriginal = CanUseOriginalOcrSourcePath(
                                editInput.sessionBacked, editInput.recipeBacked,
                                sourceIsPdfPage, regional, true,
                                !sizeError, sourceBytes);
                        }
                        if (useOriginal && !cancelled()) {
                            prepared->requestImagePath = sourcePath;
                        } else if (!cancelled()) {
                            wchar_t tempDirectory[MAX_PATH + 1]{};
                            const DWORD tempLength = GetTempPathW(
                                static_cast<DWORD>(std::size(tempDirectory)), tempDirectory);
                            if (tempLength == 0u || tempLength >= std::size(tempDirectory)) {
                                prepared->error = L"无法创建 OCR 临时图片。";
                            } else {
                                prepared->requestImagePath = (std::filesystem::path(tempDirectory) /
                                    (L"qiewer_ocr_" + CreateUniqueTempToken() + L".jpg")).wstring();
                                prepared->requestImageOwner = std::make_shared<OcrStagedInputLease>();
                                prepared->requestImageOwner->path = prepared->requestImagePath;

                                OcrImageEncoderScope encoder;
                                auto& factory = encoder.factory;
                                const HRESULT factoryHr = CoCreateInstance(
                                    CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                    IID_PPV_ARGS(&factory));
                                if (FAILED(factoryHr) || !factory) {
                                    prepared->error = L"无法创建 OCR 图片编码器。";
                                } else {
                                    std::shared_ptr<DecodedImage> ocrSource = sourceImage;
                                    if (editInput.sessionBacked && !cancelled()) {
                                        auto heavyLock = AcquireHeavyOperation(
                                            fasticc::HeavyAdmissionLane::OcrRegional, cancelled);
                                        if (heavyLock.owns_lock() && !cancelled()) {
                                            MarkControlledHeavyBusiness(
                                                fasticc::HeavyAdmissionLane::OcrRegional, false);
                                            std::shared_ptr<DecodedImage> fullSource;
                                            const HRESULT sourceHr = LoadClipboardCopySource(
                                                factory, sourcePath, transientBytes, sourceImage,
                                                editInput.sourceIdentity, cancelled, fullSource,
                                                &prepared->error);
                                            if (SUCCEEDED(sourceHr) && fullSource && !cancelled()) {
                                                ocrSource = RenderOcrSessionInput(
                                                    *fullSource, recipeSnapshot, sessionSnapshot,
                                                    cancelled, &prepared->error);
                                            } else if (prepared->error.empty() && !cancelled()) {
                                                prepared->error = L"无法安全取得当前编辑会话的源图片用于 OCR。";
                                            }
                                        } else if (!cancelled()) {
                                            prepared->error = L"无法取得 OCR 图片准备资源。";
                                        }
                                    }
                                    if (!editInput.sessionBacked && editInput.recipeBacked &&
                                        !sourceIsPdfPage && !regional && !cancelled()) {
                                        auto heavyLock = AcquireHeavyOperation(
                                            fasticc::HeavyAdmissionLane::OcrRegional, cancelled);
                                        if (heavyLock.owns_lock() && !cancelled()) {
                                            MarkControlledHeavyBusiness(
                                                fasticc::HeavyAdmissionLane::OcrRegional, false);
                                            std::shared_ptr<DecodedImage> fullSource;
                                            const HRESULT sourceHr = LoadClipboardCopySource(
                                                factory, sourcePath, transientBytes, sourceImage,
                                                editInput.sourceIdentity, cancelled, fullSource,
                                                &prepared->error);
                                            if (SUCCEEDED(sourceHr) && fullSource && !cancelled()) {
                                                ocrSource = fasticc::ApplyEditRecipe(
                                                    *fullSource, recipeSnapshot, cancelled,
                                                    &prepared->error, &restoreExecutionService_);
                                                if (!ocrSource && prepared->error.empty() && !cancelled()) {
                                                    prepared->error = L"无法重放当前编辑配方用于 OCR。";
                                                }
                                            } else if (prepared->error.empty() && !cancelled()) {
                                                prepared->error = L"无法安全取得当前编辑配方的源图片用于 OCR。";
                                            }
                                        } else if (!cancelled()) {
                                            prepared->error = L"无法取得 OCR 图片准备资源。";
                                        }
                                    }
                                    if (sourceIsPdfPage && !regional && pdfOcrSession && !cancelled()) {
                                        std::shared_ptr<DecodedImage> sharperPage;
                                        std::wstring pdfOcrError;
                                        RenderPdfOcrPreviewForCaller(
                                            pdfOcrSession, pdfOcrPageIndex, kPdfOcrPrimaryEdge,
                                            sharperPage, pdfOcrError, cancelled);
                                        if (sharperPage && !cancelled()) ocrSource = std::move(sharperPage);
                                    }
                                    if ((hdrBrowse || regional) && !editInput.sessionBacked) {
                                        // A fitted browsing image may be only a proxy. For a disk source,
                                        // re-open the full image off the UI thread, replay geometric edits,
                                        // then crop by normalized gesture coordinates. Clipboard images are
                                        // already decoded in memory at their source resolution.
                                        if (!sourceIsPdfPage && !sourcePath.empty() && !cancelled()) {
                                            auto heavyLock = AcquireHeavyOperation(fasticc::HeavyAdmissionLane::OcrRegional, cancelled);
                                            if (heavyLock.owns_lock() && !cancelled()) {
                                                MarkControlledHeavyBusiness(fasticc::HeavyAdmissionLane::OcrRegional, false);
                                                std::shared_ptr<DecodedImage> fullSource;
                                                std::wstring sourceError;
                                                const HRESULT decodeHr = LoadClipboardCopySource(
                                                    factory, sourcePath, transientBytes, sourceImage,
                                                    editInput.sourceIdentity, cancelled, fullSource,
                                                    &sourceError);
                                                if (SUCCEEDED(decodeHr) && fullSource) {
                                                    if (!recipeSnapshot.Empty()) {
                                                        std::wstring recipeError;
                                                        auto rendered = fasticc::ApplyEditRecipe(
                                                            *fullSource, recipeSnapshot, cancelled, &recipeError,
                                                            &restoreExecutionService_);
                                                        if (rendered) {
                                                            fullSource = std::move(rendered);
                                                        } else if (!cancelled()) {
                                                            // Keep the already-rendered UI image as a safe fallback.
                                                            // This preserves OCR for formats whose full edit replay is
                                                            // unavailable while ordinary raster/RAW paths still use the
                                                            // highest-quality background decode.
                                                            fullSource.reset();
                                                        }
                                                    }
                                                    if (fullSource) ocrSource = std::move(fullSource);
                                                } else if (hdrBrowse && !cancelled()) {
                                                    prepared->error = sourceError.empty()
                                                        ? L"无法取得当前 HDR 图片用于文字识别。" : std::move(sourceError);
                                                }
                                            }
                                        }
                                    }
                                    if (hdrBrowse && !ocrSource && prepared->error.empty() && !cancelled()) {
                                        prepared->error = L"无法取得当前 HDR 图片用于文字识别。";
                                    }
                                    if (regional && ocrSource && !cancelled() && prepared->error.empty()) {
                                        ocrSource = BuildOcrGestureRegionImage(*ocrSource, regionPoints);
                                        if (!ocrSource) prepared->error = L"圈选区域太小，无法进行文字识别。";
                                    }
                                    std::shared_ptr<DecodedImage> proxy;
                                    if (ocrSource && prepared->error.empty()) {
                                        proxy = fasticc::BuildPreviewProxy(
                                            *ocrSource, sourceIsPdfPage ? kPdfOcrPrimaryEdge : kOcrPrimaryEdge,
                                            cancelled, false);
                                        if (!proxy) {
                                            prepared->error = cancelled()
                                                ? L"OCR 图片准备已取消。"
                                                : L"无法生成 OCR 预览图。";
                                        }
                                    }
                                    if (proxy && prepared->error.empty()) {
                                        enum class OcrEncodeOutcome { Ready, TooLarge, Failed };
                                        const auto encodeWithinLimit = [&](int quality) {
                                            auto& staged = *prepared->requestImageOwner;
                                            if (!staged.Remove()) {
                                                prepared->error = L"无法清理已创建的 OCR 临时图片，已停止重试。";
                                                return OcrEncodeOutcome::Failed;
                                            }
                                            const wchar_t* failedStage = nullptr;
                                            const HRESULT encodeHr = EncodeOcrStagedJpeg(
                                                staged, *proxy, quality, factory, &failedStage);
                                            prepared->requestImagePath = staged.path;
                                            if (FAILED(encodeHr)) {
                                                wchar_t code[32]{};
                                                swprintf_s(code, L"0x%08X", static_cast<unsigned>(encodeHr));
                                                const bool creationFailed = failedStage &&
                                                    (wcscmp(failedStage, L"create-file-stream") == 0 ||
                                                     wcscmp(failedStage, L"pin-creator-identity") == 0);
                                                prepared->error = creationFailed
                                                    ? L"无法创建或确认 OCR 临时图片（" : L"OCR 图片编码失败（";
                                                prepared->error += code;
                                                prepared->error += L"）。";
                                                return OcrEncodeOutcome::Failed;
                                            }
                                            if (!staged.identity.valid || !staged.identity.hasStableFileId) {
                                                prepared->error = L"无法确认 OCR 临时图片的文件身份及大小。";
                                                return OcrEncodeOutcome::Failed;
                                            }
                                            if (staged.identity.fileSize == 0u) {
                                                prepared->error = L"OCR 编码生成了空图片文件。";
                                                return OcrEncodeOutcome::Failed;
                                            }
                                            fasticc::AppendDiagnosticLog(L"OCR_PREPARE",
                                                L"quality=" + std::to_wstring(quality) +
                                                L" width=" + std::to_wstring(proxy->width) +
                                                L" height=" + std::to_wstring(proxy->height) +
                                                L" bytes=" + std::to_wstring(staged.identity.fileSize) +
                                                L" limit=" + std::to_wstring(kMaximumOcrRawBytes));
                                            return staged.identity.fileSize <= kMaximumOcrRawBytes
                                                ? OcrEncodeOutcome::Ready : OcrEncodeOutcome::TooLarge;
                                        };
                                        auto outcome = encodeWithinLimit(86);
                                        if (outcome == OcrEncodeOutcome::TooLarge && !cancelled())
                                            outcome = encodeWithinLimit(74);
                                        if (outcome == OcrEncodeOutcome::TooLarge && !cancelled()) {
                                            proxy = fasticc::BuildPreviewProxy(
                                                *ocrSource, kOcrFallbackEdge, cancelled, false);
                                            if (proxy && !cancelled()) outcome = encodeWithinLimit(72);
                                            else if (!cancelled()) {
                                                prepared->error = L"无法生成 OCR 压缩预览图。";
                                                outcome = OcrEncodeOutcome::Failed;
                                            }
                                        }
                                        if (outcome == OcrEncodeOutcome::TooLarge && !cancelled()) {
                                            prepared->error = L"OCR 图片压缩后仍超过腾讯云上传限制。";
                                        }
                                    }
                                }
                            }
                        }

                        if (!cancelled()) {
                            ocrAsyncGate_.DeliverIfCurrent(ocrTicket, [this, &prepared, requestGeneration]() {
                                const auto publication = ocrPrepareMailbox_.PublishRetained(std::move(prepared),
                                    [this](std::uintptr_t id) { return PostOcrCompletion(kMessageOcrPrepared, id); });
                                if (publication.id == 0u) RecordOcrTerminal(requestGeneration);
                                return publication.id != 0u;
                            });
                        }
                    } catch (...) {
                        RecordOcrTerminal(requestGeneration);
                    }
                    if (prepared) DeleteOwnedOcrPreparation(*prepared);
                });
        } catch (...) {
            ++ocrGeneration_;
            ocrBusy_ = false;
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::OcrProcessing);
            CloseOcrWorkspace();
            UpdateTitle();
            InvalidateRect(hwnd_, nullptr, FALSE);
            ShowCenteredMessageBox(hwnd_, L"无法启动 OCR 图片准备线程。",
                L"腾讯云 OCR", MB_OK | MB_ICONWARNING);
        }
    }

    void RequestOcrForCurrentImage() {
        RequestOcrForRegion({});
    }

    void HandleOcrReady(OcrAsyncResult* rawResult) {
        std::unique_ptr<OcrAsyncResult> result(rawResult);
        if (!result || result->generation != ocrGeneration_.load(std::memory_order_acquire) ||
            !ocrAsyncGate_.CanCommit(result->ticket) ||
            result->requestId != ocrRequestId_) return;
        if (result->imageGeneration != ocrImageGeneration_.load(std::memory_order_acquire) ||
            !SamePath(result->sourcePath, CurrentSourcePath()) ||
            (!result->entireDocument &&
                !IsOcrEditInputSnapshotCurrent(result->editInput, result->sourcePath))) {
            RetireCurrentOcrRequestIfCurrent(result->generation, result->ticket);
            return;
        }
        ocrBusy_ = false;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::OcrProcessing);
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
        if (result->result.success) {
            const std::wstring content = result->result.text.empty()
                ? L"未识别到文字。" : result->result.text;
            if (!result->regional && !result->entireDocument) {
                const std::wstring cacheKey = BuildOcrImageCacheKey(
                    result->sourcePath, result->imageGeneration, result->sourceIsPdfPage,
                    result->pdfPageIndex, result->editInput);
                std::lock_guard<std::mutex> lock(fullImageOcrCacheMutex_);
                fullImageOcrCache_[cacheKey] = FullImageOcrCacheEntry{content, result->imageGeneration};
            }
            PresentOcrResult(content);
            return;
        }
        CloseOcrWorkspace();
        HandleOcrFailure(result->result);
    }

    void CancelOcr() {
        if (pointerInteractionOwner_ == fasticc::PointerInteractionOwner::OcrBox) {
            CancelPointerInteraction();
            if (GetCapture() == hwnd_) ReleaseCapture();
        } else {
            ocrBoxSelectionActive_ = false;
            ocrBoxDragging_ = false;
        }
        ++ocrGeneration_;
        ocrAsyncGate_.Cancel();
        ocrRequestId_ = 0u;
        ocrBusy_ = false;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::OcrProcessing);
        CloseOcrWorkspace();
        ocrController_.Cancel();
        heavyInteractiveMutex_.NotifyCancel();
    }

    bool HandleThumbnailCommand(UINT id, UINT notification) {
        switch (id) {
            case kThumbnailCustomFilterEdit:
                if (notification == EN_CHANGE && thumbnailCustomFilterEdit_) {
                    const int length = GetWindowTextLengthW(thumbnailCustomFilterEdit_);
                    std::wstring value(static_cast<std::size_t>(std::max(0, length)) + 1u, L'\0');
                    if (length > 0) GetWindowTextW(thumbnailCustomFilterEdit_, value.data(), length + 1);
                    value.resize(static_cast<std::size_t>(std::max(0, length)));
                    thumbnailCustomFilterExpression_ = std::move(value);
                }
                return true;
            case kThumbnailFilterDateStartEdit:
            case kThumbnailFilterDateEndEdit:
            case kThumbnailFilterSizeMinEdit:
            case kThumbnailFilterSizeMaxEdit:
            case kThumbnailFilterMinWidthEdit:
            case kThumbnailFilterMinHeightEdit:
                if (notification == EN_CHANGE && !thumbnailFilterSyncingControls_ && normalThumbnailFilterExpanded_) {
                    ParseThumbnailFilterDraftFieldsFromControls(id);
                    InvalidateImageViewport();
                }
                return true;
            case kThumbnailFilterExcludeEdit:
                return true;
            case kThumbnailSearchEdit:
                if (notification == EN_CHANGE && ViewportThumbnailBrowserActive() && thumbnailSearchEdit_) {
                    const int length = GetWindowTextLengthW(thumbnailSearchEdit_);
                    std::wstring query(static_cast<std::size_t>(std::max(0, length)) + 1u, L'\0');
                    if (length > 0) GetWindowTextW(thumbnailSearchEdit_, query.data(), length + 1);
                    query.resize(static_cast<std::size_t>(std::max(0, length)));
                    thumbnailSearchDraftQuery_ = std::move(query);
                    ArmThumbnailSearchDebounce();
                    LayoutThumbnailSearchEdit();
                    InvalidateImageViewport();
                }
                return true;
            case kButtonThumbnailList:
                if (notification == BN_CLICKED) ToggleViewportThumbnailBrowserAtCursor(true);
                return true;
            case kThumbnailContextCompareSelection:
                OpenNormalThumbnailSelectionInCompare();
                return true;
            case kThumbnailContextCollageSelection:
                OpenNormalThumbnailSelectionInCollage();
                return true;
            case kThumbnailContextMatchSimilar:
                MatchSimilarToThumbnailContextTarget();
                return true;
            case kThumbnailContextExportImage: {
                const PendingContextExportTarget captured = std::exchange(pendingContextExport_, {});
                if (!captured.armed || captured.expectedCommandId != kThumbnailContextExportImage ||
                    captured.path.empty()) {
                    return true;
                }
                bool contextStillValid = false;
                if (captured.context.source == AutoImageExportRequestSource::NormalThumbnailContextMenu) {
                    contextStillValid = workspaceMode_ == WorkspaceMode::Normal &&
                        normalThumbnailBrowserState_.visible && !normalThumbnailBrowserState_.closing;
                } else if (captured.context.source == AutoImageExportRequestSource::CompareThumbnailContextMenu) {
                    const int pane = captured.context.comparePane;
                    if (workspaceMode_ == WorkspaceMode::Compare && !autoCompareTransferActive_ &&
                        pane >= 0 && pane < ComparePaneCount() && ComparePaneShowsThumbnailBrowser(pane)) {
                        const CompareRole currentRole = CompareRoleAtPane(pane);
                        const std::size_t roleIndex = CompareRoleIndex(currentRole);
                        contextStillValid = (!captured.context.compareRole || *captured.context.compareRole == currentRole) &&
                            !compareThumbnailBrowserStates_[roleIndex].closing;
                    }
                }
                if (!contextStillValid) {
                    return true;
                }
                StartAutoImageExport({captured.path}, captured.context);
                return true;
            }
            case kThumbnailContextPinFolder:
                if (!thumbnailSidebarContextPath_.empty()) SetThumbnailFolderFavorite(thumbnailSidebarContextPath_, true);
                thumbnailSidebarContextPath_.clear();
                return true;
            case kThumbnailContextUnpinFolder:
                if (!thumbnailSidebarContextPath_.empty()) SetThumbnailFolderFavorite(thumbnailSidebarContextPath_, false);
                thumbnailSidebarContextPath_.clear();
                return true;
            default:
                break;
        }
        return false;
    }

    bool HandlePdfCommand(UINT id, UINT notification) {
        switch (id) {
            case kPdfPreviousPage:
                if (notification == BN_CLICKED && pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive() &&
                    (!ocrOverlay_.UsesSplitWorkspace() || ocrOverlay_.IsDocumentMode())) {
                    const std::uint32_t page = PdfNavigationBasePage();
                    if (page > 0u) RequestPdfPage(page - 1u);
                }
                return true;
            case kPdfNextPage:
                if (notification == BN_CLICKED && pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive() &&
                    (!ocrOverlay_.UsesSplitWorkspace() || ocrOverlay_.IsDocumentMode())) {
                    const std::uint32_t page = PdfNavigationBasePage();
                    if (page < pdfRuntime_.ReadingLastPage()) RequestPdfPage(page + 1u);
                }
                return true;
            case kPdfZoomOut:
                if (notification == BN_CLICKED && pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive() && currentImage_ && bitmap_) {
                    ZoomPdfByWheel(-WHEEL_DELTA, PdfZoomCursor());
                }
                return true;
            case kPdfZoomIn:
                if (notification == BN_CLICKED && pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive() && currentImage_ && bitmap_) {
                    ZoomPdfByWheel(WHEEL_DELTA, PdfZoomCursor());
                }
                return true;
            case kPdfSpread:
                if (notification == BN_CLICKED && pdfRuntime_.DocumentActive() &&
                    !pdfRuntime_.PageSelectionActive()) TogglePdfSpread();
                return true;
            case kPdfFit:
                if ((notification == BN_CLICKED || notification == BN_DBLCLK) && pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive()) {
                    ResetPdfZoomToFit();
                }
                return true;
            case kPdfSearch:
                if (notification == BN_CLICKED && pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive() &&
                    !pdfRuntime_.SearchBusy() && pdfRuntime_.HasText())
                    BeginPdfTextSearch();
                return true;
            case kPdfSearchGo:
                if (notification == BN_CLICKED && pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive())
                    BeginPdfTextSearch();
                return true;
            case kPdfSearchClose:
                if (notification == BN_CLICKED) ClosePdfSearchPanel();
                return true;
            case kPdfOcr:
                if (notification == BN_CLICKED && pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive())
                    ShowPdfOcrMenu();
                return true;
            case kPdfOcrEntireDocument:
                if (pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive())
                    StartPdfEntireDocumentOcr();
                return true;
            case kPdfOcrCurrentPage:
                if (pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive()) {
                    if (pdfRuntime_.Spread()) ResetPdfZoomToFit();
                    RequestOcrForCurrentImage();
                }
                return true;
            case kPdfOcrSelectionBox:
                if (pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive())
                    BeginPdfSelectionBoxOcr();
                return true;
            case kPdfExport:
                if (notification == BN_CLICKED && pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive())
                    EnterPdfPageSelection();
                return true;
            case kPdfExportAll:
                if (notification == BN_CLICKED && pdfRuntime_.DocumentActive() && pdfRuntime_.PageSelectionActive())
                    ExportAllPdfPages();
                return true;
            case kPdfExportCustom:
                if (notification == BN_CLICKED && pdfRuntime_.DocumentActive() && pdfRuntime_.PageSelectionActive())
                    ExportSelectedPdfPages();
                return true;
            case kPdfSendPhotoshop:
                if (notification == BN_CLICKED && pdfRuntime_.DocumentActive() && pdfRuntime_.PageSelectionActive())
                    SendAllPdfPagesToPhotoshop();
                return true;
            case kPdfSelectAll:
                if (notification == BN_CLICKED && pdfRuntime_.PageSelectionActive() && !pdfRuntime_.PhotoshopBusy() && !pdfRuntime_.ExportBusy()) {
                    pdfRuntime_.SetAllPagesSelected(true);
                    UpdateToolbarState(); InvalidateImageViewport();
                }
                return true;
            case kPdfSelectNone:
                if (notification == BN_CLICKED && pdfRuntime_.PageSelectionActive() && !pdfRuntime_.PhotoshopBusy() && !pdfRuntime_.ExportBusy()) {
                    pdfRuntime_.SetAllPagesSelected(false);
                    UpdateToolbarState(); InvalidateImageViewport();
                }
                return true;
            case kPdfSelectInvert:
                if (notification == BN_CLICKED && pdfRuntime_.PageSelectionActive() && !pdfRuntime_.PhotoshopBusy() && !pdfRuntime_.ExportBusy()) {
                    pdfRuntime_.InvertPageSelection();
                    UpdateToolbarState(); InvalidateImageViewport();
                }
                return true;
            case kPdfSelectionCancel:
                if (notification == BN_CLICKED && pdfRuntime_.PageSelectionActive()) CancelPdfPageSelection();
                return true;
            case kPdfSelectionSend:
                if (notification == BN_CLICKED && pdfRuntime_.PageSelectionActive())
                    SendSelectedPdfPagesToPhotoshop();
                return true;
            default:
                break;
        }
        return false;
    }

    bool HandleAdvancedPreviewCommand(UINT id, UINT notification) {
        switch (id) {
            case kButtonAdvancedPreview:
                if (notification == BN_CLICKED) EnterAdvancedPreview();
                return true;
            case kButtonPreviewExit:
                if (notification == BN_CLICKED) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::Exit);
                return true;
            case kButtonPreviewOpen:
                if (notification == BN_CLICKED) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::Open);
                return true;
            case kButtonPreviewFit:
                if (notification == BN_CLICKED) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::Fit);
                return true;
            case kButtonPreviewReset:
                if (notification == BN_CLICKED) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::Reset);
                return true;
            case kButtonPreviewEnvironment:
                if (notification == BN_CLICKED) {
                    if (advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D) {
                        ShowModelEnvironmentMenu();
                    } else {
                        ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::ToggleEnvironment);
                    }
                }
                return true;
            case kPreviewEnvironmentChoose:
                ChoosePreviewEnvironmentFile();
                return true;
            case kButtonPreviewWireframe:
                if (notification == BN_CLICKED) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::ToggleWireframe);
                return true;
            case kButtonPreviewXRay:
                if (notification == BN_CLICKED) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::ToggleXRay);
                return true;
            case kButtonPreviewMaterial:
                if (notification == BN_CLICKED) ShowModelMaterialMenu();
                return true;
            case kButtonPreviewToggle360:
                if (notification == BN_CLICKED) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::ToggleHdr360);
                return true;
            case kButtonPreviewSphere:
                if (notification == BN_CLICKED) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::ShapeSphere);
                return true;
            case kButtonPreviewPlane:
                if (notification == BN_CLICKED) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::ShapePlane);
                return true;
            case kButtonPreviewCube:
                if (notification == BN_CLICKED) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::ShapeCube);
                return true;
            case kButtonPreviewCylinder:
                if (notification == BN_CLICKED) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::ShapeCylinder);
                return true;
            default:
                break;
        }
        return false;
    }

    bool HandleCompareCommand(UINT id, UINT /*notification*/) {
        switch (id) {
            case kButtonCompareExit:
                if (workspaceMode_ == WorkspaceMode::Compare) ExitCompareWorkspace();
                return true;
            case kButtonCompareSync:
                if (workspaceMode_ == WorkspaceMode::Compare) {
                    compareSession_.SetSyncOperations(!compareSession_.SyncOperations());
                    UpdateToolbarState();
                    InvalidateRect(compareSyncButton_, nullptr, FALSE);
                }
                return true;
            case kButtonCompareFollow:
                if (workspaceMode_ == WorkspaceMode::Compare) {
                    compareSession_.SetFollowNavigation(!compareSession_.FollowNavigation());
                    if (!compareSession_.FollowNavigation()) {
                        CancelCompareFamilyNavigationPlan(false);
                    }
                    UpdateToolbarState();
                    InvalidateRect(compareFollowButton_, nullptr, FALSE);
                }
                return true;
            case kCompareLayoutSingleFlip:
                SetCompareLayout(CompareLayout::SingleFlip);
                if (hwnd_ && GetFocus() != hwnd_) SetFocus(hwnd_);
                return true;
            case kCompareLayoutTwoVertical:
                SetCompareLayout(CompareLayout::TwoVertical);
                if (hwnd_ && GetFocus() != hwnd_) SetFocus(hwnd_);
                return true;
            case kCompareLayoutTwoHorizontal:
                SetCompareLayout(CompareLayout::TwoHorizontal);
                if (hwnd_ && GetFocus() != hwnd_) SetFocus(hwnd_);
                return true;
            case kCompareLayoutThreeColumns:
                SetCompareLayout(CompareLayout::ThreeColumns);
                if (hwnd_ && GetFocus() != hwnd_) SetFocus(hwnd_);
                return true;
            case kCompareLayoutFourGrid:
                SetCompareLayout(CompareLayout::FourGrid);
                if (hwnd_ && GetFocus() != hwnd_) SetFocus(hwnd_);
                return true;
            case kButtonCompareCandidateStrip:
                ToggleCompareCandidateStrip();
                return true;
            case kCompareCurtainVertical:
            case kCompareCurtainHorizontal:
                pendingCompareContextTarget_ = {};
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (workspaceMode_ == WorkspaceMode::Compare &&
                    compareSession_.Layout() != CompareLayout::SingleFlip) {
                    compareCurtainActive_ = true;
                    compareCurtainVertical_ = (id == kCompareCurtainVertical);
                    compareCurtainPosition_ = 0.5f;
                    compareSession_.SetPanning(false);
                    ScheduleNextCompareNativeWarmup();
                    InvalidateImagePresentation();
                } else if (workspaceMode_ == WorkspaceMode::Compare) {
                    ShowToast(L"单图叠看模式下请切换分栏后使用幕帘");
                }
                return true;
            case kCompareCurtainExit:
                pendingCompareContextTarget_ = {};
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                compareCurtainActive_ = false;
                compareCurtainDragging_ = false;
                InvalidateImagePresentation();
                return true;
            case kCompareSwitchToCompare1:
            case kCompareSwitchToCompare2:
            case kCompareSwitchToCompare3: {
                const PendingCompareContextTarget captured = std::exchange(pendingCompareContextTarget_, {});
                const int targetPane = compareContextPane_ >= 0 ? compareContextPane_ : captured.pane;
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (const auto switchRole = CompareRoleForSwitchCommand(id);
                    switchRole && targetPane >= 0 && workspaceMode_ == WorkspaceMode::Compare) {
                    SwitchHiddenComparePaneRole(targetPane, *switchRole);
                }
                return true;
            }
            case kCompareDeletePane:
                pendingCompareContextTarget_ = {};
                DeleteCompareContextPane();
                contextMenuTargetRole_.reset();
                return true;
            case kCompareExcludePane:
                pendingCompareContextTarget_ = {};
                ExcludeCompareContextPane();
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                return true;
            case kComparePasteImage: {
                const PendingCompareContextTarget captured = std::exchange(pendingCompareContextTarget_, {});
                const auto role = contextMenuTargetRole_ ? contextMenuTargetRole_ : (captured.armed ? std::optional<CompareRole>(captured.role) : std::nullopt);
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (role) PasteClipboardIntoCompareRole(*role);
                return true;
            }
            case kCompareExportPaneImage: {
                const PendingContextExportTarget captured = std::exchange(pendingContextExport_, {});
                pendingCompareContextTarget_ = {};
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (!captured.armed || captured.expectedCommandId != kCompareExportPaneImage ||
                    captured.path.empty() || workspaceMode_ != WorkspaceMode::Compare ||
                    shuttingDown_.load(std::memory_order_acquire) || autoCompareTransferActive_) {
                    return true;
                }
                if (captured.context.compareRole) {
                    const std::size_t idx = CompareRoleIndex(*captured.context.compareRole);
                    if (compareSession_.PendingSourceByRole()[idx] ||
                        !SamePath(compareSession_.PanePath()[idx], captured.path)) {
                        return true;
                    }
                }
                StartAutoImageExport({captured.path}, captured.context);
                return true;
            }
            case kCompareContextToggleFixed: {
                const auto captured = std::exchange(pendingCompareContextTarget_, {});
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (captured.armed && workspaceMode_ == WorkspaceMode::Compare && IsComparisonRole(captured.role) &&
                    SamePath(compareSession_.PanePath()[CompareRoleIndex(captured.role)], captured.path)) {
                    CancelCompareFamilyNavigationPlan(false);
                    compareSession_.SetRoleFixed(captured.role, !compareSession_.RoleFixed(captured.role));
                    InvalidateVisibleComparePanes();
                }
                return true;
            }
            case kCompareContextAlignActive: {
                if (workspaceMode_ == WorkspaceMode::Compare) {
                    const auto index = CompareStorageIndexForPane(compareSession_.ActivePane());
                    CancelCompareSmoothZoom(false);
                    const float zoom = compareSession_.ZoomFactor()[index];
                    const float u = compareSession_.CenterU()[index], v = compareSession_.CenterV()[index];
                    for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                        const auto target = CompareStorageIndexForPane(pane);
                        if (compareSession_.PaneImage()[target]) compareSession_.SetPaneView(target, zoom, u, v);
                    }
                    InvalidateVisibleComparePanes();
                }
                return true;
            }
            case kCompareContextExternalEdit: {
                const PendingCompareContextTarget captured = std::exchange(pendingCompareContextTarget_, {});
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (!captured.armed || captured.path.empty() || workspaceMode_ != WorkspaceMode::Compare) return true;
                if (captured.role == CompareRole::Original && dirty_) {
                    EditCurrentImage(false);
                    return true;
                }
                const fasticc::OperationGateDecision externalEditGate =
                    CurrentOperationGate().CanStartExternalEdit();
                if (!externalEditGate.allowed) {
                    ShowToast(OperationGateReason(externalEditGate.block));
                    return true;
                }
                RequestExternalEditorLaunch(captured.path);
                return true;
            }
            case kCompareContextRawJpegMember: {
                const PendingCompareContextTarget captured = std::exchange(pendingCompareContextTarget_, {});
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (!captured.armed || workspaceMode_ != WorkspaceMode::Compare) return true;
                const std::size_t idx = CompareRoleIndex(captured.role);
                if (CanSwitchCompareFormat(idx) &&
                    SamePath(compareSession_.PanePath()[idx], captured.path)) {
                    if (const auto other = CompareRawJpegCounterpart(idx)) {
                        RequestReplaceCompareRole(captured.role, FileImageLoadSource(files_[*other]),
                            CompareLoadReason::FormatSwitch);
                    }
                }
                return true;
            }
            case kCompareContextAddToCandidateStrip: {
                const PendingCompareContextTarget captured = std::exchange(pendingCompareContextTarget_, {});
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (captured.armed && !captured.path.empty() && workspaceMode_ == WorkspaceMode::Compare) {
                    AddPathToCompareCandidateStrip(captured.path);
                }
                return true;
            }
            case kCompareContextCopyImage: {
                const PendingCompareContextTarget captured = std::exchange(pendingCompareContextTarget_, {});
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (captured.armed && workspaceMode_ == WorkspaceMode::Compare) {
                    const std::size_t idx = CompareRoleIndex(captured.role);
                    const auto& image = compareSession_.PaneImage()[idx];
                    if (image && CopyImagePixelsToClipboard(image)) ShowActionToast(L"已复制图片");
                    else ShowToast(L"复制图片失败", fasticc::UiToastKind::WarningOrError);
                }
                return true;
            }
            case kCompareContextCopyOriginalFile: {
                const PendingCompareContextTarget captured = std::exchange(pendingCompareContextTarget_, {});
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (captured.armed && !captured.path.empty()) {
                    if (CopyOriginalFileToClipboardForPath(captured.path)) ShowActionToast(L"已复制原文件");
                    else ShowToast(L"复制原文件失败", fasticc::UiToastKind::WarningOrError);
                }
                return true;
            }
            case kCompareContextCopyPath: {
                const PendingCompareContextTarget captured = std::exchange(pendingCompareContextTarget_, {});
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (captured.armed && !captured.path.empty()) {
                    if (CopyTextToClipboard(captured.path)) ShowActionToast(L"已复制路径");
                    else ShowToast(L"复制路径失败", fasticc::UiToastKind::WarningOrError);
                }
                return true;
            }
            case kCompareContextReveal: {
                const PendingCompareContextTarget captured = std::exchange(pendingCompareContextTarget_, {});
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (captured.armed && !captured.path.empty()) RevealPathInExplorer(captured.path);
                return true;
            }
            case kCompareCandidateStripFillActive: {
                const std::wstring targetPath = std::exchange(compareCandidateStripContextPath_, {});
                pendingCompareContextTarget_ = {};
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (!targetPath.empty() && workspaceMode_ == WorkspaceMode::Compare && ComparePaneCount() > 0) {
                    const int activePane = std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1);
                    StartCompareLoad(targetPath, activePane, CompareLoadReason::Drop);
                }
                return true;
            }
            case kCompareCandidateStripRemove: {
                const std::wstring targetPath = std::exchange(compareCandidateStripContextPath_, {});
                pendingCompareContextTarget_ = {};
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (!targetPath.empty() && workspaceMode_ == WorkspaceMode::Compare) {
                    RemovePathFromCompareCandidateStrip(targetPath);
                }
                return true;
            }
            case kCompareCandidateStripReveal: {
                const std::wstring targetPath = std::exchange(compareCandidateStripContextPath_, {});
                pendingCompareContextTarget_ = {};
                compareContextPane_ = -1;
                contextMenuTargetRole_.reset();
                if (!targetPath.empty()) RevealPathInExplorer(targetPath);
                return true;
            }
            default:
                break;
        }
        return false;
    }

    bool HandleSequenceCommand(UINT id, UINT notification) {
        switch (id) {
            case kButtonSequence:
                if (notification == BN_CLICKED) {
                    SetSequencePreviewEnabled(!IsSequenceWorkspace());
                }
                return true;
            case kButtonSequencePlay:
                if (notification == BN_CLICKED) {
                    ToggleSequencePlayback();
                }
                return true;
            case kButtonSequenceLoop:
                if (notification == BN_CLICKED && IsSequenceWorkspace()) {
                    settings_.sequenceAutoLoop = !settings_.sequenceAutoLoop;
                    QueueSettingsSave();
                    if (SequenceActive()) {
                        RebaseSequenceClock();
                        ResetSequenceBufferUiState();
                        UpdateSequenceResidentState();
                        if (sequenceSession_.PlaybackRequested() && !sequenceSession_.Playing()) {
                            TryStartBufferedSequencePlayback();
                        } else {
                            RefreshSequencePlaybackMode();
                            UpdateSequenceBufferUiState();
                        }
                    }
                    UpdateToolbarState();
                    InvalidateRect(sequenceLoopButton_, nullptr, FALSE);
                    ShowToast(settings_.sequenceAutoLoop ? L"循环播放：开" : L"循环播放：关");
                }
                return true;
            case kEditSequenceFrame:
                if (notification == EN_CHANGE) {
                    ReadSequenceFrame(false);
                } else if (notification == EN_KILLFOCUS) {
                    ReadSequenceFrame(true);
                }
                return true;
            case kEditSequenceFps:
                if (notification == EN_CHANGE) {
                    ReadSequenceFps(false);
                } else if (notification == EN_KILLFOCUS) {
                    ReadSequenceFps(true);
                }
                return true;
            default:
                break;
        }
        return false;
    }

    bool HandleSplitCommand(UINT id, UINT notification) {
        switch (id) {
            case kButtonSplitUndo:
                UndoSplitEdit();
                return true;
            case kButtonSplitRedetect:
                RequestSplitRedetect();
                return true;
            case kButtonSplitCancel:
                CancelSplitMode();
                return true;
            case kButtonSplitConfirm:
                ConfirmSplitExport();
                return true;
            case kButtonSplitLong:
                SetSplitLayoutMode(fasticc::SplitLayoutKind::LongImage);
                return true;
            case kButtonSplitWide:
                SetSplitLayoutMode(fasticc::SplitLayoutKind::WideImage);
                return true;
            case kButtonSplitGrid:
                SetSplitLayoutMode(fasticc::SplitLayoutKind::Grid);
                return true;
            case kEditSplitRows:
            case kEditSplitCols:
                if (notification == EN_CHANGE && IsSplitMode() && !splitUpdatingControls_) {
                    splitControlEditPending_ = true;
                    LayoutToolbarButtons();
                    UpdateToolbarState();
                }
                return true;
            default:
                break;
        }
        return false;
    }

    bool HandleEditCommand(UINT id, UINT notification) {
        switch (id) {
            case kButtonRedactExit:
                if (IsRedactMode()) RequestCancelRedactMode();
                return true;
            case kButtonRedactConfirm:
                if (IsRedactMode()) ConfirmRedactMode();
                return true;
            case kButtonRedactFill:
                if (IsRedactMode()) ShowRedactFillMenu();
                return true;
            case kButtonRedactRect:
                if (IsRedactMode()) SetRedactTool(fasticc::RedactToolKind::Rectangle);
                return true;
            case kButtonRedactLasso:
                if (IsRedactMode()) SetRedactTool(fasticc::RedactToolKind::Lasso);
                return true;
            case kButtonRedactBrush:
                if (IsRedactMode()) SetRedactTool(fasticc::RedactToolKind::Brush);
                return true;
            case kEditorAnnotationEraser:
                if (notification == BN_CLICKED) SetEditorAnnotationEraser();
                return true;
            case kRedactFillRed:
                if (IsRedactMode()) SetEditorAnnotationEffect(fasticc::RedactEffectKind::SolidRed);
                return true;
            case kRedactFillGreen:
                if (IsRedactMode()) SetEditorAnnotationEffect(fasticc::RedactEffectKind::SolidGreen);
                return true;
            case kRedactFillBlack:
                if (IsRedactMode()) SetEditorAnnotationEffect(fasticc::RedactEffectKind::SolidBlack);
                return true;
            case kRedactFillWhite:
                if (IsRedactMode()) SetEditorAnnotationEffect(fasticc::RedactEffectKind::SolidWhite);
                return true;
            case kRedactFillMosaic:
                if (IsRedactMode()) SetEditorAnnotationEffect(fasticc::RedactEffectKind::Mosaic);
                return true;
            case kRedactFillBlur:
                if (IsRedactMode()) SetEditorAnnotationEffect(fasticc::RedactEffectKind::Blur);
                return true;
            case kEditorToolAutoOptimize:
                if (notification == BN_CLICKED) SelectEditTool(fasticc::EditTool::AutoOptimize);
                return true;
            case kEditorToolColor:
                if (notification == BN_CLICKED) SelectEditTool(fasticc::EditTool::ColorAdjustment);
                return true;
            case kEditorToolCrop:
                if (notification == BN_CLICKED) SelectEditTool(fasticc::EditTool::CropTransform);
                return true;
            case kEditorToolMask:
                if (notification == BN_CLICKED) SelectEditTool(fasticc::EditTool::Mask);
                return true;
            case kEditorToolAnnotation:
                if (notification == BN_CLICKED) SelectEditTool(fasticc::EditTool::Annotation);
                return true;
            case kEditorExit:
                if (notification == BN_CLICKED) RequestExitEditWorkspace();
                return true;
            case kEditorSave:
                if (notification == BN_CLICKED) QueueInteractiveEditorSave(fasticc::EditCommitRequest::InteractiveSave());
                return true;
            case kEditorSaveCopy:
                if (notification == BN_CLICKED) PromptAndQueueEditSaveCopy();
                return true;
            case kEditorDefaultCopyFormatBase:
            case kEditorDefaultCopyFormatBase + 1:
            case kEditorDefaultCopyFormatBase + 2:
            case kEditorDefaultCopyFormatBase + 3:
            case kEditorDefaultCopyFormatBase + 4:
            case kEditorDefaultCopyFormatBase + 5:
                if (notification == BN_CLICKED) {
                    const int pref = static_cast<int>(id - kEditorDefaultCopyFormatBase);
                    settings_.editDefaultSaveFormat = std::clamp(pref, 0, fasticc::kEditDefaultSaveFormatMax);
                    QueueSettingsSave();
                    const auto* fmtInfo = fasticc::FindSaveCopyFormatInfo(
                        fasticc::SaveFormatFromPreference(settings_.editDefaultSaveFormat));
                    ShowToast(fmtInfo
                        ? (std::wstring(L"编辑副本默认格式已设为 ") + fmtInfo->shortLabel)
                        : L"编辑副本默认格式已设为自动（跟随设置）");
                }
                return true;
            case kEditorUndo:
                if (notification == BN_CLICKED) UndoEditSessionState();
                return true;
            case kEditorRedo:
                if (notification == BN_CLICKED) RedoEditSessionState();
                return true;
            case kEditorRecovery:
                if (notification == BN_CLICKED) { if (FullEditorVisible()) ShowQuickEditorMenu(); else PromoteQuickEditor(); }
                return true;
            case kEditorInspector:
                if (notification == BN_CLICKED && FullEditorVisible()) {
                    editorInspectorVisible_ = !editorInspectorVisible_;
                    LayoutToolbarButtons(); UpdateToolbarState(); InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return true;
            case kContextRevealLastEditCopy:
                if (!lastEditCopyOutputPath_.empty()) RevealPathInExplorer(lastEditCopyOutputPath_);
                return true;
            case kEditorToggleOriginal:
                if (notification == BN_CLICKED && editWorkspaceRuntime_.Active()) ToggleEditOriginalInspection();
                return true;
            case kEditorClearAppliedCrop:
                if (notification == BN_CLICKED) ClearAppliedEditorCrop();
                return true;
            case kEditorHistory:
                if (notification == BN_CLICKED && FullEditorVisible()) {
                    editorHistoryVisible_ = !editorHistoryVisible_;
                    editorHistoryManualOverride_ = true;
                    LayoutToolbarButtons(); InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return true;
            case kEditorFit:
                if (notification == BN_CLICKED) {
                    SetFitMode();
                    UpdateToolbarState();
                    InvalidateToolbarPanel();
                }
                return true;
            case kEditorActual:
                if (notification == BN_CLICKED) {
                    SetActualSize();
                    UpdateToolbarState();
                    InvalidateToolbarPanel();
                }
                return true;
            case kEditorAutoToggle:
                if (notification == BN_CLICKED && editWorkspaceRuntime_.Active()) {
                    auto& state = editWorkspaceRuntime_.Session().State().autoOptimize;
                    if (!state.enabled) {
                        if (!state.planValid) {
                            EnsureEditorAutoOptimizePlan();
                        } else {
                            state.enabled = true;
                        }
                        state.intent.enabled = true;
                        state.intentValid = true;
                        editWorkspaceRuntime_.Session().Checkpoint(L"启用自动优化");
                    } else {
                        state.enabled = false;
                        state.intent.enabled = false;
                        state.intentValid = true;
                        editWorkspaceRuntime_.Session().Checkpoint(L"关闭自动优化");
                    }
                    dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
                    RefreshEditSessionPreview(); UpdateEditorControlTexts(); UpdateToolbarState(); UpdateTitle();
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return true;
            case kEditorAutoReset:
                if (notification == BN_CLICKED && editWorkspaceRuntime_.Active()) {
                    auto& state = editWorkspaceRuntime_.Session().State().autoOptimize;
                    state.enabled = state.planValid;
                    state.intent = fasticc::AutoOptimizeIntent{state.enabled, 0.80f, 1.0f, 1.0f};
                    state.intentValid = true;
                    state.restoreArtifact = {};
                    state.restoreDiagnostics = {};
                    state.strength = 0.80f;
                    state.luminanceStrength = 1.0f;
                    state.colorStrength = 1.0f;
                    editWorkspaceRuntime_.Session().Checkpoint(L"重置自动优化");
                    dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
                    RefreshEditSessionPreview(); UpdateEditorControlTexts(); UpdateToolbarState(); UpdateTitle();
                }
                return true;
            case kEditorColorInvert:
                if (notification == BN_CLICKED && editWorkspaceRuntime_.Active()) {
                    editWorkspaceRuntime_.Session().State().color.invert = !editWorkspaceRuntime_.Session().State().color.invert;
                    editWorkspaceRuntime_.Session().Checkpoint(L"反相"); dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
                    RefreshEditSessionPreview(); UpdateEditorControlTexts(); UpdateToolbarState(); UpdateTitle();
                }
                return true;
            case kEditorColorReset:
                if (notification == BN_CLICKED && editWorkspaceRuntime_.Active()) {
                    editWorkspaceRuntime_.Session().State().color.Reset();
                    editWorkspaceRuntime_.Session().Checkpoint(L"重置颜色调整"); dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
                    RefreshEditSessionPreview(); UpdateEditorControlTexts(); UpdateToolbarState(); UpdateTitle();
                }
                return true;
            case kEditorCropFlipHorizontal:
                if (notification == BN_CLICKED && editWorkspaceRuntime_.Active()) {
                    ToggleEditorCropFlip(true);
                }
                return true;
            case kEditorCropFlipVertical:
                if (notification == BN_CLICKED && editWorkspaceRuntime_.Active()) {
                    ToggleEditorCropFlip(false);
                }
                return true;
            case kEditorCropReset:
                if (notification == BN_CLICKED && editWorkspaceRuntime_.Active() &&
                    editActiveTool_ == fasticc::EditTool::CropTransform && currentImage_) {
                    ResetPendingEditorCropSelection();
                }
                return true;
            case kEditorCropConfirm:
                if (notification == BN_CLICKED) ConfirmEditorCrop();
                return true;
            case kEditorCropCancel:
                if (notification == BN_CLICKED && editActiveTool_ == fasticc::EditTool::CropTransform) {
                    CancelEditorCrop();
                }
                return true;
            case kEditorMaskReset:
                if (notification == BN_CLICKED && editWorkspaceRuntime_.Active()) {
                    fasticc::ClearSessionMasks(editWorkspaceRuntime_.Session().State());
                    editWorkspaceRuntime_.Session().Checkpoint(L"恢复全部抠像");
                    dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges(); InitializeEditorMaskTool(); RefreshEditSessionPreview();
                    UpdateToolbarState(); UpdateTitle();
                }
                return true;
            case kEditorAnnotationMove:
                if (notification == BN_CLICKED && CanEditAnnotationObjects()) {
                    CancelEditorAnnotationMove();
                    if (redactRightLoopTracking_) {
                        redactRightLoopTracking_ = false;
                        redactRightLoopTrail_.clear();
                        EndPointerInteraction();
                    }
                    if (redactGestureActive_) ClearRedactGesture(false);
                    EndRedactBrushSizeScrub();
                    editorAnnotationEraserMode_ = false;
                    redactBrushPreviewValid_ = false;
                    editorAnnotationMoveMode_ = !editorAnnotationMoveMode_;
                    if (!editorAnnotationMoveMode_) editorAnnotationSelectedId_ = 0u;
                    SetCursor(LoadCursorW(nullptr, editorAnnotationMoveMode_ ? IDC_HAND : IDC_CROSS));
                    LayoutToolbarButtons(); UpdateToolbarState(); InvalidateToolbarPanel(); InvalidateImageViewport();
                }
                return true;
            case kEditorAnnotationDeleteLast:
                if (notification == BN_CLICKED && HasErasableEditorAnnotations() && FullEditorVisible() &&
                    CurrentOperationGate().CanMutateImage().allowed) {
                    CancelEditorAnnotationMove();
                    if (redactGestureActive_) ClearRedactGesture(false);
                    const auto& objects = CurrentEditSessionState().annotation.objects;
                    const auto* selected = EditorAnnotationById(editorAnnotationSelectedId_);
                    const auto latest = std::find_if(objects.rbegin(), objects.rend(), IsErasableAnnotationObject);
                    if (latest == objects.rend()) return true;
                    const auto annotationId = selected && IsErasableAnnotationObject(*selected)
                        ? selected->id : latest->id;
                    if (editWorkspaceRuntime_.Session().State().annotation.Remove(annotationId)) {
                        editorAnnotationSelectedId_ = 0u;
                        pendingSolidRedactOverlays_.clear();
                        editWorkspaceRuntime_.Session().Checkpoint(L"删除批注对象");
                        dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges(); RefreshEditSessionPreview(); UpdateToolbarState(); UpdateTitle();
                    }
                }
                return true;
            case kButtonCustomCropConfirm:
                if (workspaceMode_ == WorkspaceMode::Crop && cropHasSelection_) ConfirmCrop();
                return true;
            case kButtonCustomCropCancel:
                if (workspaceMode_ == WorkspaceMode::Crop) CancelCropMode();
                return true;
            case kButtonCropAspectMenu:
                if (notification == BN_CLICKED) {
                    if (popupToggleGuard_.ConsumePendingSuppress(cropAspectButton_)) return true;
                    if (editActiveTool_ == fasticc::EditTool::CropTransform && editorTransformPreviewActive_) {
                        editorTransformPreviewActive_ = false;
                        RefreshEditSessionPreview();
                    }
                    ShowCropAspectMenu();
                }
                return true;
            case kButtonCropAspectLock:
                if (notification == BN_CLICKED) {
                    if (editActiveTool_ == fasticc::EditTool::CropTransform && editorTransformPreviewActive_) {
                        editorTransformPreviewActive_ = false;
                        RefreshEditSessionPreview();
                    }
                    ToggleCropAspectLock();
                }
                return true;
            case kEditCropWidth:
                if (notification == EN_CHANGE) ReadCropWidthInput(false);
                else if (notification == EN_KILLFOCUS) ReadCropWidthInput(true);
                return true;
            case kEditCropHeight:
                if (notification == EN_CHANGE) ReadCropHeightInput(false);
                else if (notification == EN_KILLFOCUS) ReadCropHeightInput(true);
                return true;
            case kButtonCropAspectFree: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::Free); return true;
            case kButtonCropAspectSquare: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::Square); return true;
            case kButtonCropAspectFourThree: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::FourThree); return true;
            case kButtonCropAspectThreeTwo: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::ThreeTwo); return true;
            case kButtonCropAspectSixteenNine: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::SixteenNine); return true;
            case kButtonCropAspectThreeFour: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::ThreeFour); return true;
            case kButtonCropAspectFourFive: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::FourFive); return true;
            case kButtonCropAspectTwoThree: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::TwoThree); return true;
            case kButtonCropAspectNineSixteen: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::NineSixteen); return true;
            case kButtonCropAspectA4: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::A4); return true;
            case kButtonCropAspectOriginal: editorTransformPreviewActive_ = false; SetCropAspectPreset(CropAspectPreset::Original); return true;
            case kButtonTransformUnit:
                if (notification == BN_CLICKED) ShowTransformUnitMenu();
                return true;
            case kMenuTransformUnitPx:
                SetTransformSizeUnit(TransformSizeUnit::Pixels);
                return true;
            case kMenuTransformUnitCm:
                SetTransformSizeUnit(TransformSizeUnit::Centimeters);
                return true;
            case kMenuTransformUnitMm:
                SetTransformSizeUnit(TransformSizeUnit::Millimeters);
                return true;
            case kEditTransformDpi:
                if (notification == EN_CHANGE) ReadTransformDpiInput(false);
                else if (notification == EN_KILLFOCUS) ReadTransformDpiInput(true);
                return true;
            case kButtonTransformTabCrop:
                if (notification == BN_CLICKED) SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::Crop);
                return true;
            case kButtonTransformTabFixedSize:
                if (notification == BN_CLICKED) SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::FixedSize);
                return true;
            case kButtonTransformTabExpand:
                if (notification == BN_CLICKED) SetEditorCropTransformSubMode(fasticc::CropTransformSubMode::ExpandMargins);
                return true;
            case kButtonTransformFitContain:
                if (notification == BN_CLICKED) SetTransformResizeFitMode(fasticc::CanvasResizeFitMode::Contain);
                return true;
            case kButtonTransformFitCover:
                if (notification == BN_CLICKED) SetTransformResizeFitMode(fasticc::CanvasResizeFitMode::Cover);
                return true;
            case kButtonTransformPreset:
                if (notification == BN_CLICKED) ShowTransformPresetMenu();
                return true;
            case kMenuTransformPresetA4:
                ApplyTransformPreset(TransformPresetKind::A4);
                return true;
            case kMenuTransformPreset1080P:
                ApplyTransformPreset(TransformPresetKind::P1080);
                return true;
            case kMenuTransformPreset2K:
                ApplyTransformPreset(TransformPresetKind::QHD2K);
                return true;
            case kMenuTransformPreset4K:
                ApplyTransformPreset(TransformPresetKind::UHD4K);
                return true;
            case kMenuTransformPreset1080PVertical:
                ApplyTransformPreset(TransformPresetKind::P1080Vertical);
                return true;
            case kMenuTransformPreset2KVertical:
                ApplyTransformPreset(TransformPresetKind::QHD2KVertical);
                return true;
            case kMenuTransformPreset4KVertical:
                ApplyTransformPreset(TransformPresetKind::UHD4KVertical);
                return true;
            case kMenuTransformPresetSquare1080:
                ApplyTransformPreset(TransformPresetKind::Square1080);
                return true;
            case kButtonTransformSwapOrientation:
                if (notification == BN_CLICKED) SwapTransformOrientation();
                return true;
            case kEditTransformResizeWidth:
                if (notification == EN_CHANGE) ReadTransformResizeInput(true, false);
                else if (notification == EN_KILLFOCUS) ReadTransformResizeInput(true, true);
                return true;
            case kEditTransformResizeHeight:
                if (notification == EN_CHANGE) ReadTransformResizeInput(false, false);
                else if (notification == EN_KILLFOCUS) ReadTransformResizeInput(false, true);
                return true;
            case kButtonTransformResizeLock:
                if (notification == BN_CLICKED) ToggleTransformResizeLock();
                return true;
            case kEditTransformExpandWidth:
                if (notification == EN_CHANGE) ReadTransformExpandSizeInput(true, false);
                else if (notification == EN_KILLFOCUS) ReadTransformExpandSizeInput(true, true);
                return true;
            case kEditTransformExpandHeight:
                if (notification == EN_CHANGE) ReadTransformExpandSizeInput(false, false);
                else if (notification == EN_KILLFOCUS) ReadTransformExpandSizeInput(false, true);
                return true;
            case kEditTransformExpandTop:
                if (notification == EN_CHANGE) ReadTransformExpandPaddingInput(0, false);
                else if (notification == EN_KILLFOCUS) ReadTransformExpandPaddingInput(0, true);
                return true;
            case kEditTransformExpandBottom:
                if (notification == EN_CHANGE) ReadTransformExpandPaddingInput(1, false);
                else if (notification == EN_KILLFOCUS) ReadTransformExpandPaddingInput(1, true);
                return true;
            case kEditTransformExpandLeft:
                if (notification == EN_CHANGE) ReadTransformExpandPaddingInput(2, false);
                else if (notification == EN_KILLFOCUS) ReadTransformExpandPaddingInput(2, true);
                return true;
            case kEditTransformExpandRight:
                if (notification == EN_CHANGE) ReadTransformExpandPaddingInput(3, false);
                else if (notification == EN_KILLFOCUS) ReadTransformExpandPaddingInput(3, true);
                return true;
            case kButtonTransformExpandBgTransparent:
                if (notification == BN_CLICKED) ApplyTransformSolidBackground(false, 0u);
                return true;
            case kButtonTransformExpandBgWhite:
                if (notification == BN_CLICKED) ApplyTransformSolidBackground(true, 0xFFFFFFu);
                return true;
            case kButtonTransformExpandBgColor:
                if (notification == BN_CLICKED) OpenTransformExpandBgColorPicker();
                return true;
            case kButtonTransformApply:
                if (notification == BN_CLICKED) {
                    const HWND focused = GetFocus();
                    if (focused && IsWindow(focused) && GetParent(focused) == hwnd_) {
                        FlushTransformEditControl(static_cast<UINT>(GetDlgCtrlID(focused)), true);
                    }
                    ConfirmEditorCanvasTransform();
                }
                return true;
            case kButtonChromaExit:
                if (notification == BN_CLICKED) ExitChromaModeDiscard();
                return true;
            case kButtonChromaFinish:
                if (notification == BN_CLICKED) FinishChromaMode();
                return true;
            case kButtonChromaCancelSample:
                if (notification == BN_CLICKED) CancelPendingChromaAction();
                return true;
            case kButtonChromaApplySample:
                if (notification == BN_CLICKED) ConfirmPendingChromaAction();
                return true;
            case kButtonChromaGlobal:
                if (notification == BN_CLICKED) SetChromaToolMode(ChromaToolMode::Global);
                return true;
            case kButtonChromaLocal:
                if (notification == BN_CLICKED) SetChromaToolMode(ChromaToolMode::Local);
                return true;
            case kButtonChromaAdd:
                if (notification == BN_CLICKED) SetChromaCombineMode(ChromaCombineMode::Add);
                return true;
            case kButtonChromaSubtract:
                if (notification == BN_CLICKED) SetChromaCombineMode(ChromaCombineMode::Subtract);
                return true;
            case kButtonChromaParameters:
                if (notification == BN_CLICKED && IsChromaMode()) {
                    chromaParametersVisible_ = !chromaParametersVisible_;
                    LayoutToolbarButtons();
                    UpdateToolbarState();
                    InvalidateRect(hwnd_, nullptr, FALSE);
                }
                return true;
            case kButtonChromaBackgroundTransparent:
                if (notification == BN_CLICKED) SetChromaBackgroundTransparent();
                return true;
            case kButtonChromaBackgroundColor:
                if (notification == BN_CLICKED) OpenChromaBackgroundColorPicker();
                return true;
            case kEditChromaTolerance:
                if (notification == EN_CHANGE) ReadChromaTolerance(false);
                else if (notification == EN_KILLFOCUS) ReadChromaTolerance(true);
                return true;
            case kEditChromaConnectivity:
                if (notification == EN_CHANGE) ReadChromaConnectivity(false);
                else if (notification == EN_KILLFOCUS) ReadChromaConnectivity(true);
                return true;
            default:
                break;
        }
        return false;
    }

    bool HandleNormalCommand(UINT id, UINT notification) {
        switch (id) {
            case kButtonOpen: {
                if (IsSequenceWorkspace()) SetSequencePreviewEnabled(false);
                std::wstring reason;
                if (!CanReplaceCurrentSource(&reason)) {
                    if (!reason.empty()) ShowToast(reason);
                } else {
                    OpenDialog();
                }
                return true;
            }
            case kButtonSave:
                if (workspaceMode_ == WorkspaceMode::Normal && !SequenceActive()) SaveCurrentEdits();
                else ShowToast(L"请先完成或退出当前模式，再保存");
                return true;
            case kGestureLoopOcr:
                if (pendingRightLoopGeneration_ == imageLoad_.CurrentGeneration() && pendingRightLoopPoints_.size() >= 3u)
                    RequestOcrForRegion(std::exchange(pendingRightLoopPoints_, std::vector<fasticc::RedactPoint>{}));
                return true;
            case kGestureLoopQuickRedact:
                if (pendingRightLoopGeneration_ == imageLoad_.CurrentGeneration() && !CurrentHdrBrowse2D())
                    ApplyQuickMosaicLoop(std::exchange(pendingRightLoopPoints_, std::vector<fasticc::RedactPoint>{}));
                return true;
            case kButtonOperations:
                if (notification == BN_CLICKED) ShowOperationsMenu();
                return true;
            case kOperationRedact:
                EnterRedactMode();
                return true;
            case kOperationInvert:
                InvertCurrentImage();
                return true;
            case kOperationChroma:
                EnterChromaMode();
                return true;
            case kOperationCompare:
                ToggleCompareMode();
                return true;
            case kOperationSplit:
                EnterSplitMode();
                return true;
            case kOperationCollage:
                EnterCollageModeFromNormal();
                return true;
            case kContextTemporaryGroupCollage:
                EnterCollageModeFromTemporaryGroup();
                return true;
            case kOperationCompress:
                StartCompression();
                return true;
            case kOperationBatchConvert: {
                if (shuttingDown_.load(std::memory_order_acquire) || batchConversionDialogActive_) {
                    return true;
                }
                const fasticc::OperationGateDecision batchGate =
                    CurrentOperationGate().CanStartBatchConversion();
                if (!batchGate.allowed) {
                    ShowToast(OperationGateReason(batchGate.block));
                    return true;
                }
                struct ScopedBatchDialogFlag {
                    bool& active;
                    explicit ScopedBatchDialogFlag(bool& flag) noexcept : active(flag) { active = true; }
                    ~ScopedBatchDialogFlag() noexcept { active = false; }
                } dialogGuard(batchConversionDialogActive_);
                const std::wstring source = CurrentSourcePath();
                const std::vector<std::wstring> initialPaths =
                    workspaceMode_ == WorkspaceMode::Normal && IsOrdinary2DBrowsePath(source)
                        ? std::vector<std::wstring>{source} : std::vector<std::wstring>{};
                fasticc::BatchConversionOnboardingTip onboardingTip{};
                if (ShouldAutoShowOnboarding() &&
                    settings_.onboardingWelcomeVersion >= fasticc::kCurrentOnboardingWelcomeVersion &&
                    !fasticc::IsOnboardingTipRead(settings_, fasticc::OnboardingTipBit::BatchConvert) &&
                    (onboardingSessionDismissedMask_ &
                        fasticc::OnboardingTipMask(fasticc::OnboardingTipBit::BatchConvert)) == 0u) {
                    const auto content = fasticc::BuildOnboardingTipContent(
                        fasticc::OnboardingTipBit::BatchConvert, settings_);
                    onboardingTip.enabled = true;
                    onboardingTip.title = content.title;
                    onboardingTip.bullets = content.bullets;
                    onboardingTip.footerHint = content.footerHint;
                    const std::uint32_t mask =
                        fasticc::OnboardingTipMask(fasticc::OnboardingTipBit::BatchConvert);
                    onboardingTip.onAcknowledged = [this, mask]() {
                        onboardingSessionDismissedMask_ |= mask;
                        (void)fasticc::PersistOnboardingModeTipRead(settings_, mask);
                    };
                }
                fasticc::ShowBatchConversionDialog(
                    hwnd_, GetModuleHandleW(nullptr), initialPaths, MakeBatchConversionCallbacks(),
                    fasticc::ImageOutputIntent::ManualConvert, std::move(onboardingTip));
                return true;
            }
            case kOperationOcr:
            case kContextOcr:
                RequestOcrForCurrentImage();
                return true;
            case kButtonCompressionSave:
                if (workspaceMode_ == WorkspaceMode::CompressionCompare) ConfirmCompression();
                return true;
            case kButtonCompressionCopy:
                if (workspaceMode_ == WorkspaceMode::CompressionCompare) CreateCompressionCopy();
                return true;
            case kButtonCompressionCancel:
                if (workspaceMode_ == WorkspaceMode::CompressionCompare) CancelCompression();
                return true;
            case kButtonAutoOptimize:
                if (notification == BN_CLICKED) EnterEditWorkspace();
                return true;
            case kButtonPrevious:
                Navigate(-1);
                return true;
            case kButtonNext:
                Navigate(1);
                return true;
            case kButtonRotateLeft:
                RotateCurrent(false);
                return true;
            case kButtonRotateRight:
                RotateCurrent(true);
                return true;
            case kButtonSettings:
                if (notification == BN_CLICKED) {
                    if (workspaceMode_ == WorkspaceMode::Normal || workspaceMode_ == WorkspaceMode::Sequence) OpenSettings();
                    else ShowToast(L"请先完成或退出当前模式，再打开设置");
                }
                return true;
            case kContextPasteImage:
                if (workspaceMode_ == WorkspaceMode::Normal) PasteClipboardIntoNormal();
                return true;
            case kContextTemporaryGroupUnpin:
                RemoveTemporaryGroupContextItem();
                return true;
            case kContextEdit:
                EditCurrentImage(false);
                return true;
            case kContextExportImage: {
                const PendingContextExportTarget captured = std::exchange(pendingContextExport_, {});
                if (!captured.armed || captured.expectedCommandId != kContextExportImage ||
                    captured.path.empty()) {
                    return true;
                }
                if (workspaceMode_ != WorkspaceMode::Normal ||
                    captured.context.source != AutoImageExportRequestSource::NormalCanvasContextMenu ||
                    captured.context.normalGeneration != imageLoad_.CurrentGeneration() ||
                    !SamePath(CurrentSourcePath(), captured.path)) {
                    return true;
                }
                StartAutoImageExport({captured.path}, captured.context);
                return true;
            }
            case kContextPsdQuickEdit:
                EnterPsdQuickEdit();
                return true;
            case kContextReveal:
                RevealPathInExplorer(CurrentSourcePath());
                return true;
            case kContextModelShadingOriginal:
            case kContextModelShadingFlat:
            case kContextModelShadingAngle:
            case kContextModelShadingAngleCustom:
                return HandleModelShadingCommand(id);
            case kContextCopyPath:
                if (CopyTextToClipboard(CurrentSourcePath())) ShowActionToast(L"已复制路径");
                else ShowToast(L"复制路径失败", fasticc::UiToastKind::WarningOrError);
                return true;
            case kContextCopyImage:
                CopyCurrentImageToClipboard();
                return true;
            case kContextCopyOriginalFile:
                if (CopyOriginalFileToClipboard()) ShowActionToast(L"已复制原文件");
                else ShowToast(L"复制原文件失败", fasticc::UiToastKind::WarningOrError);
                return true;
            case kContextAnimationPlayPause:
                ToggleGifPlayback();
                return true;
            case kContextAnimationPrevFrame:
                StepGifFrame(-1);
                return true;
            case kContextAnimationNextFrame:
                StepGifFrame(1);
                return true;
            case kContextAnimationExportFrame:
                ExportCurrentAnimationFrame();
                return true;
            case kContextActualSize:
                SetActualSize();
                return true;
            case kContextFitToWindow:
                SetFitMode();
                return true;
            case kContextToggleViewLock:
                ToggleNormalViewLock();
                return true;
            case kContextFlipHorizontal:
                FlipCurrent(true);
                return true;
            case kContextFlipVertical:
                FlipCurrent(false);
                return true;
            case kContextOpenLastSplitOutput:
                OpenLastSplitOutput();
                return true;
            case kContextRecoveryRecords:
                ReviewRecoveryRecords();
                return true;
            case kContextRawJpegMember:
                SwitchRawJpegGroupMember();
                return true;
            default:
                break;
        }
        return false;
    }

    void HandleCommand(UINT id, UINT notification, HWND) {
        if (compareTransferLeaseActive_) return;
        if (id == kEditAnnotationEraserSize) {
            if (notification == EN_KILLFOCUS) CommitAnnotationEraserSizeInput();
            return;
        }
        if (HandleEditorParameterWidgetCommand(id, notification)) return;
        const bool transientPdfOcrSplit = pdfRuntime_.DocumentActive() &&
            ocrOverlay_.UsesSplitWorkspace() && !ocrOverlay_.IsDocumentMode();
        if (transientPdfOcrSplit) {
            const bool blockedPdfWorkspaceCommand =
                id == kPdfPreviousPage || id == kPdfNextPage ||
                id == kPdfSearch || id == kPdfSearchGo ||
                id == kPdfOcr || id == kPdfOcrEntireDocument ||
                id == kPdfOcrCurrentPage || id == kPdfOcrSelectionBox ||
                id == kPdfExport || id == kPdfExportAll || id == kPdfExportCustom ||
                id == kPdfSendPhotoshop || id == kPdfEditPage ||
                id == kPdfSelectAll || id == kPdfSelectNone || id == kPdfSelectInvert;
            if (blockedPdfWorkspaceCommand) return;
        }
        if (SequenceBufferingInteractionLocked() && !IsCommandAllowedDuringSequenceBuffering(id)) {
            return;
        }
        if (IsChromaMode() && (id == kButtonPrevious || id == kButtonNext ||
            id == kButtonThumbnailList || id == kButtonOpen)) {
            return;
        }
        if (workspaceMode_ == WorkspaceMode::Normal && normalThumbnailBrowserState_.visible &&
            (id == kButtonPrevious || id == kButtonNext || id == kButtonRotateLeft ||
             id == kButtonRotateRight || id == kButtonOperations || id == kButtonAutoOptimize)) {
            return;
        }
        if (HandleModelMaterialCommand(id)) return;
        if (HandleModelEnvironmentCommand(id)) return;
        if (HandlePbrUiCommand(id, notification)) return;
        if (!HandlePdfCommand(id, notification) &&
            !HandleThumbnailCommand(id, notification) &&
            !HandleAdvancedPreviewCommand(id, notification) &&
            !HandleCompareCommand(id, notification) &&
            !HandleSequenceCommand(id, notification) &&
            !HandleSplitCommand(id, notification) &&
            !HandleCollageCommand(id, notification) &&
            !HandleEditCommand(id, notification)) {
            HandleNormalCommand(id, notification);
        }

        if (id != kEditCropWidth && id != kEditCropHeight &&
            id != kEditTransformDpi && id != kEditTransformResizeWidth && id != kEditTransformResizeHeight &&
            id != kEditTransformExpandWidth && id != kEditTransformExpandHeight &&
            id != kEditTransformExpandTop && id != kEditTransformExpandBottom &&
            id != kEditTransformExpandLeft && id != kEditTransformExpandRight &&
            id != kEditSequenceFps && id != kEditSequenceFrame && id != kEditChromaTolerance &&
            id != kEditChromaConnectivity && id != kEditSplitRows && id != kEditSplitCols &&
            id != kEditCollageRows && id != kEditCollageCols &&
            id != kEditCollageOutputWidth && id != kEditCollageOutputHeight &&
            id != kPdfSearch && id != kPdfSearchEdit && id != kPdfSearchGo && id != kPdfEditPage &&
            id != kThumbnailSearchEdit && id != kThumbnailCustomFilterEdit && !IsThumbnailFilterEditId(id)) {
            SetFocus(hwnd_);
        }
    }

    static ImageLoadSource FileImageLoadSource(const std::wstring& path) {
        ImageLoadSource source;
        source.kind = ImageLoadSourceKind::File;
        source.path = path;
        source.displayName = std::filesystem::path(path).filename().wstring();
        if (source.displayName.empty()) source.displayName = path;
        return source;
    }

    ImageLoadSource CurrentCompareOriginalSource(
        const std::wstring& path,
        const std::wstring& displayName) const {
        ImageLoadSource source;
        source.kind = path.empty() ? ImageLoadSourceKind::Clipboard : ImageLoadSourceKind::File;
        source.path = path;
        source.displayName = displayName;
        if (source.kind == ImageLoadSourceKind::Clipboard) {
            source.encodedBytes = currentClipboardEncodedBytes_;
        }
        return source;
    }

    static bool CopyClipboardGlobalBytes(UINT format, std::vector<BYTE>& bytes) {
        bytes.clear();
        HANDLE handle = GetClipboardData(format);
        if (!handle) return false;
        const SIZE_T size = GlobalSize(handle);
        constexpr SIZE_T kMaximumClipboardImageBytes = 256ull * 1024ull * 1024ull;
        if (size == 0u || size > kMaximumClipboardImageBytes) return false;
        const void* data = GlobalLock(handle);
        if (!data) return false;
        try {
            const BYTE* begin = static_cast<const BYTE*>(data);
            bytes.assign(begin, begin + size);
        } catch (...) {
            GlobalUnlock(handle);
            bytes.clear();
            return false;
        }
        GlobalUnlock(handle);
        return !bytes.empty();
    }

    static bool WrapClipboardDibAsBmp(const std::vector<BYTE>& dib, std::vector<BYTE>& bmp) {
        bmp.clear();
        if (dib.size() < sizeof(DWORD)) return false;
        DWORD headerSize = 0u;
        std::memcpy(&headerSize, dib.data(), sizeof(headerSize));
        std::size_t bitsOffset = 0u;
        if (headerSize == sizeof(BITMAPCOREHEADER)) {
            if (dib.size() < sizeof(BITMAPCOREHEADER)) return false;
            const auto* core = reinterpret_cast<const BITMAPCOREHEADER*>(dib.data());
            std::size_t colors = 0u;
            if (core->bcBitCount > 0u && core->bcBitCount <= 8u) colors = std::size_t{1u} << core->bcBitCount;
            bitsOffset = sizeof(BITMAPCOREHEADER) + colors * sizeof(RGBTRIPLE);
        } else if (headerSize >= sizeof(BITMAPINFOHEADER) && headerSize <= dib.size()) {
            const auto* info = reinterpret_cast<const BITMAPINFOHEADER*>(dib.data());
            std::size_t colors = info->biClrUsed;
            if (colors == 0u && info->biBitCount > 0u && info->biBitCount <= 8u) {
                colors = std::size_t{1u} << info->biBitCount;
            }
            bitsOffset = static_cast<std::size_t>(headerSize);
            // BITMAPINFOHEADER stores bit masks immediately after the 40-byte
            // header. V4/V5 headers already contain the masks inside headerSize.
            if (headerSize == sizeof(BITMAPINFOHEADER)) {
                if (info->biCompression == BI_BITFIELDS) bitsOffset += 3u * sizeof(DWORD);
                else if (info->biCompression == 6u /* BI_ALPHABITFIELDS */) bitsOffset += 4u * sizeof(DWORD);
            }
            bitsOffset += colors * sizeof(RGBQUAD);
            if (headerSize >= sizeof(BITMAPV5HEADER)) {
                const auto* v5 = reinterpret_cast<const BITMAPV5HEADER*>(dib.data());
                if (v5->bV5ProfileData != 0u && v5->bV5ProfileSize != 0u) {
                    const std::uint64_t profileEnd = static_cast<std::uint64_t>(v5->bV5ProfileData) +
                        static_cast<std::uint64_t>(v5->bV5ProfileSize);
                    if (profileEnd <= dib.size()) {
                        bitsOffset = std::max(bitsOffset, static_cast<std::size_t>(profileEnd));
                    }
                }
            }
        } else {
            return false;
        }
        if (bitsOffset >= dib.size() || dib.size() > std::numeric_limits<DWORD>::max() - sizeof(BITMAPFILEHEADER)) {
            return false;
        }
        BITMAPFILEHEADER fileHeader{};
        fileHeader.bfType = 0x4D42u; // BM
        fileHeader.bfSize = static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + dib.size());
        fileHeader.bfOffBits = static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + bitsOffset);
        try {
            bmp.resize(sizeof(BITMAPFILEHEADER) + dib.size());
            std::memcpy(bmp.data(), &fileHeader, sizeof(fileHeader));
            std::memcpy(bmp.data() + sizeof(fileHeader), dib.data(), dib.size());
        } catch (...) {
            bmp.clear();
            return false;
        }
        return true;
    }

    static bool CopyClipboardBitmapAsBmp(std::vector<BYTE>& bmp) {
        bmp.clear();
        HBITMAP bitmap = reinterpret_cast<HBITMAP>(GetClipboardData(CF_BITMAP));
        if (!bitmap) return false;
        BITMAP object{};
        const int bitmapObjectSize = static_cast<int>(sizeof(object));
        if (GetObjectW(bitmap, bitmapObjectSize, &object) != bitmapObjectSize ||
            object.bmWidth <= 0 || object.bmHeight == 0) return false;
        const UINT width = static_cast<UINT>(object.bmWidth);
        const UINT height = static_cast<UINT>(std::abs(object.bmHeight));
        const std::uint64_t pixelBytes64 = static_cast<std::uint64_t>(width) * height * 4ull;
        if (pixelBytes64 == 0u || pixelBytes64 > std::numeric_limits<DWORD>::max()) return false;
        BITMAPINFO info{};
        info.bmiHeader.biSize = static_cast<DWORD>(sizeof(BITMAPINFOHEADER));
        info.bmiHeader.biWidth = static_cast<LONG>(width);
        info.bmiHeader.biHeight = -static_cast<LONG>(height);
        info.bmiHeader.biPlanes = 1u;
        info.bmiHeader.biBitCount = 32u;
        info.bmiHeader.biCompression = BI_RGB;
        info.bmiHeader.biSizeImage = static_cast<DWORD>(pixelBytes64);
        std::vector<BYTE> pixels(static_cast<std::size_t>(pixelBytes64));
        HDC dc = GetDC(nullptr);
        if (!dc) return false;
        const int rows = GetDIBits(dc, bitmap, 0u, height, pixels.data(), &info, DIB_RGB_COLORS);
        ReleaseDC(nullptr, dc);
        if (rows != static_cast<int>(height)) return false;
        // CF_BITMAP has no alpha contract. Treat it as opaque so screen captures
        // and legacy applications do not become fully transparent after paste.
        for (std::size_t offset = 3u; offset < pixels.size(); offset += 4u) pixels[offset] = 255u;
        BITMAPFILEHEADER fileHeader{};
        fileHeader.bfType = 0x4D42u;
        fileHeader.bfOffBits = static_cast<DWORD>(sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER));
        fileHeader.bfSize = static_cast<DWORD>(fileHeader.bfOffBits + pixels.size());
        try {
            bmp.resize(fileHeader.bfSize);
            std::memcpy(bmp.data(), &fileHeader, sizeof(fileHeader));
            std::memcpy(bmp.data() + sizeof(fileHeader), &info.bmiHeader, sizeof(info.bmiHeader));
            std::memcpy(bmp.data() + fileHeader.bfOffBits, pixels.data(), pixels.size());
        } catch (...) {
            bmp.clear();
            return false;
        }
        return true;
    }

    bool OpenClipboardWithRetry() const {
        for (int attempt = 0; attempt < 6; ++attempt) {
            if (OpenClipboard(hwnd_)) return true;
            if (attempt + 1 < 6) Sleep(8u);
        }
        return false;
    }

    bool ClipboardImageAvailable() const {
        const UINT pngFormat = RegisterClipboardFormatW(L"PNG");
        return IsClipboardFormatAvailable(CF_HDROP) ||
            (pngFormat != 0u && IsClipboardFormatAvailable(pngFormat)) ||
            IsClipboardFormatAvailable(CF_DIBV5) || IsClipboardFormatAvailable(CF_DIB) ||
            IsClipboardFormatAvailable(CF_BITMAP);
    }

    bool ReadClipboardImageSource(ImageLoadSource& source, std::wstring& error) const {
        source = {};
        error.clear();
        if (!OpenClipboardWithRetry()) {
            error = L"无法读取剪贴板";
            return false;
        }
        struct ClipboardCloser {
            ~ClipboardCloser() { CloseClipboard(); }
        } clipboardCloser;

        try {
            bool success = false;
            // Real copied files win over rendered clipboard representations so PSD,
            // PNG and ICC-bearing files are reopened from their original bytes.
            if (IsClipboardFormatAvailable(CF_HDROP)) {
                HDROP drop = reinterpret_cast<HDROP>(GetClipboardData(CF_HDROP));
                if (drop) {
                    const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
                    for (UINT index = 0u; index < count; ++index) {
                        const UINT length = DragQueryFileW(drop, index, nullptr, 0);
                        if (length == 0u) continue;
                        std::wstring path(static_cast<std::size_t>(length) + 1u, L'\0');
                        if (DragQueryFileW(drop, index, path.data(), length + 1u) == 0u) continue;
                        path.resize(length);
                        if (IsImageExtension(path)) {
                            // File existence/identity is validated by the foreground/compare
                            // decode worker. Clipboard paste must not synchronously wake a disk.
                            source = FileImageLoadSource(FullPath(path));
                            success = true;
                            break;
                        }
                    }
                }
            }
            std::vector<BYTE> encoded;
            const UINT pngFormat = RegisterClipboardFormatW(L"PNG");
            if (!success && pngFormat != 0u && IsClipboardFormatAvailable(pngFormat) &&
                CopyClipboardGlobalBytes(pngFormat, encoded)) {
                source.kind = ImageLoadSourceKind::Clipboard;
                source.displayName = L"剪贴板图片";
                source.displayFormat = L"PNG";
                source.encodedBytes = std::make_shared<const std::vector<BYTE>>(std::move(encoded));
                success = true;
            }
            for (UINT format : {CF_DIBV5, CF_DIB}) {
                if (success || !IsClipboardFormatAvailable(format)) continue;
                std::vector<BYTE> dib;
                std::vector<BYTE> bmp;
                if (CopyClipboardGlobalBytes(format, dib) && WrapClipboardDibAsBmp(dib, bmp)) {
                    source.kind = ImageLoadSourceKind::Clipboard;
                    source.displayName = L"剪贴板图片";
                    source.displayFormat = L"BMP";
                    source.encodedBytes = std::make_shared<const std::vector<BYTE>>(std::move(bmp));
                    success = true;
                }
            }
            if (!success && IsClipboardFormatAvailable(CF_BITMAP)) {
                std::vector<BYTE> bmp;
                if (CopyClipboardBitmapAsBmp(bmp)) {
                    source.kind = ImageLoadSourceKind::Clipboard;
                    source.displayName = L"剪贴板图片";
                    source.displayFormat = L"BMP";
                    source.encodedBytes = std::make_shared<const std::vector<BYTE>>(std::move(bmp));
                    success = true;
                }
            }
            if (!success) error = L"剪贴板中没有可粘贴的图片";
            return success && source.Valid();
        } catch (...) {
            source = {};
            error = L"剪贴板图片过大或无法读取";
            return false;
        }
    }

    bool AdoptClipboardImageAsCurrent(
        const ImageLoadSource& source,
        const std::shared_ptr<DecodedImage>& image,
        ID2D1Bitmap* preparedBitmap = nullptr) {
        if (!image || workspaceMode_ != WorkspaceMode::Normal) {
            SafeRelease(preparedBitmap);
            return false;
        }

        // Prepare the display resource before mutating the current browse source.
        // If GPU allocation fails, the old image, directory cursor and edit identity
        // must remain completely intact.
        EnsureRenderTarget();
        ID2D1Bitmap* replacementBitmap = preparedBitmap;
        D2dTiledPresentation replacementTiledPresentation;
        if (!replacementBitmap) {
            const HRESULT bitmapHr = PrepareD2dPresentation(
                image, &replacementBitmap, replacementTiledPresentation);
            if (FAILED(bitmapHr) || !replacementBitmap) {
                SafeRelease(replacementBitmap);
                return false;
            }
        }

        folderBrowse_.NextScanGeneration();
        folderBrowse_.ClearPendingFolderPath();
        folderBrowse_.SetFolderRefreshInProgress(false);
        CancelForegroundLoadOverlays();
        const auto generation = imageLoad_.AdvanceGeneration();
        if (advancedPreviewHost_.Browse2DActive()) {
            advancedPreviewHost_.OnCurrentFileChanged({}, generation, true);
            previewSurfaceRasterHandoffPending_ = true;
            retirePreviewSurfaceAfterRasterPaint_ = true;
        }
        imageLoad_.SetForegroundActive(false);
        imageLoad_.ClearForegroundQueue();
        ResetEditSession();
        ClearThumbnailBitmaps();
        ClearThumbnailImageCache();
        folderBrowse_.ClearCompanionIndex();
        photoAssets_.clear();
        folderBrowse_.ClearExplicitInputSource();
        files_.clear();
        InvalidateNormalThumbnailBrowserCandidateCache();
        sequenceSession_.ClearCandidateFlags();
        currentIndex_ = 0u;
        sequenceSession_.SetAvailability(false);
        sequenceSession_.ClearFrameCatalog();
        ResetEmbeddedAnimationSequenceState();
        ClearGpuFrameCache();
        currentSourceInfoPath_.clear();
        currentSourceFileSize_ = 0u;
        currentSourceFileSizeKnown_ = false;
        displayedSourceIdentity_ = {};
        displayedSourceIdentityPath_.clear();
        transientSourceDisplayName_ = source.displayName.empty() ? L"剪贴板图片" : source.displayName;
        transientSourceFileSize_ = source.encodedBytes ? source.encodedBytes->size() : 0u;
        transientSourceFileSizeKnown_ = static_cast<bool>(source.encodedBytes);
        transientSourceFormat_ = source.displayFormat.empty() ? L"BMP" : source.displayFormat;
        currentClipboardEncodedBytes_ = source.encodedBytes;
        ResetViewForNewImage();
        currentImage_ = image;
        currentImageMatchesSource_ = true;
        currentAnimationFrame_ = 0u;
        if (pendingDefaultView_) {
            ApplyConfiguredInitialView();
            pendingDefaultView_ = false;
        }
        ReleaseCurrentImagePresentation();
        bitmap_ = replacementBitmap;
        replacementBitmap = nullptr;
        normalTiledPresentation_ = std::move(replacementTiledPresentation);
        diskBaselineImage_ = currentImage_;
        BeginImagePresentationEpoch(L"clipboard");
        firstDrawPresentationSerial_ = presentationSerial_;
        imageReadyQpc_ = fasticc::QueryPerformanceTicks();
        firstDrawPending_ = true;
        RefreshCurrentImageFileInfo();
        RefreshSequenceAvailability();
        StartGifAnimation();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
        return true;
    }

    void StartNormalClipboardLoad(const ImageLoadSource& source) {
        const WorkspaceMode callerMode = workspaceMode_;
        const std::wstring callerSource = CurrentSourcePath();
        const std::uint64_t callerGen = imageLoad_.CurrentGeneration();
        const std::uint64_t callerContentRev = contentMutationRevision_;
        const DecodedImage* callerImage = currentImage_.get();
        const bool callerHdr = CurrentHdrBrowse2D();
        const bool drained = DrainUndeliveredClipboardPaste();
        if (shuttingDown_.load(std::memory_order_acquire)) return;
        if (drained && (workspaceMode_ != callerMode ||
                imageLoad_.CurrentGeneration() != callerGen ||
                contentMutationRevision_ != callerContentRev ||
                !SamePath(CurrentSourcePath(), callerSource) ||
                currentImage_.get() != callerImage ||
                CurrentHdrBrowse2D() != callerHdr)) {
            ShowToast(L"上一条粘贴结果刚刚生效，当前画面已更新，请重新粘贴");
            return;
        }
        if (workspaceMode_ != WorkspaceMode::Normal || source.kind != ImageLoadSourceKind::Clipboard || !source.Valid()) return;
        std::wstring reason;
        if (!CanReplaceCurrentSource(&reason)) {
            if (!reason.empty()) ShowToast(reason);
            return;
        }
        if (!ConfirmSaveOrDiscardEdits()) return;
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动剪贴板图片加载结果通知", fasticc::UiToastKind::WarningOrError);
            return;
        }
        // Paste becomes the pending source replacement immediately. Invalidate any
        // older foreground decode so it cannot repaint over the clipboard request.
        CancelForegroundLoadOverlays();
        imageLoad_.AdvanceGeneration();
        imageLoad_.SetForegroundActive(false);
        imageLoad_.ClearForegroundQueue();
        const std::uint64_t generation = ++clipboardPasteGeneration_;
        clipboardPasteBusy_ = true;
        normalClipboardPendingSource_ = source;
        BeginOverlayLease(fasticc::OverlayLeaseKind::ClipboardPaste, clipboardPasteGeneration_.load(), L"正在粘贴图片…");
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
        ReapAuxiliaryThreads();
        const std::wstring profile = monitorProfilePath_;
        try {
            auto pending = std::make_unique<ClipboardPasteAsyncResult>();
            auxiliaryThreads_.emplace_back(
                [this, generation, source, profile, result = std::move(pending)]() mutable {
                    try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Interactive);
                    result->generation = generation;
                    result->source = source;
                    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                    IWICImagingFactory* factory = nullptr;
                    result->result = CoCreateInstance(
                        CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
                    const auto cancelled = [this, generation]() {
                        return shuttingDown_.load() || generation != clipboardPasteGeneration_.load();
                    };
                    try {
                        if (SUCCEEDED(result->result) && factory && !cancelled()) {
                            result->result = DecodeWithWicMemory(
                                factory, *source.encodedBytes, profile, false, result->image,
                                0u, false, cancelled);
                        }
                    } catch (...) {
                        result->result = E_FAIL;
                        result->image.reset();
                    }
                    ClearWorkerColorContextCache();
                    SafeRelease(factory);
                    if (SUCCEEDED(com)) CoUninitialize();
                    if (!cancelled()) {
                        const auto publication = ControlledN09AdmissionAllowed()
                            ? clipboardPasteMailbox_.PublishRetained(
                                std::move(result), [this](std::uintptr_t id) {
                                    return ControlledN09PostAllowed() && hwnd_ && IsWindow(hwnd_) && PostMessageW(
                                        hwnd_, kMessageClipboardPasteReady, 0,
                                        static_cast<LPARAM>(id));
                                })
                            : fasticc::UiPayloadMailbox<ClipboardPasteAsyncResult>::PublishResult{};
                        if (!publication.posted) {
                            if (publication.id == 0u && result) result.reset();
                            if (!SignalUiTerminalMessage(
                                    kMessageClipboardPasteTerminal,
                                    static_cast<WPARAM>(generation),
                                    static_cast<LPARAM>(publication.id)) &&
                                publication.id == 0u) {
                                clipboardPasteTerminalFallbackGeneration_.store(generation);
                            }
                        }
                    }
                    } catch (...) {
                        if (!shuttingDown_.load(std::memory_order_acquire) &&
                            clipboardPasteGeneration_.load(std::memory_order_acquire) == generation) {
                            if (!SignalUiTerminalMessage(
                                    kMessageClipboardPasteTerminal,
                                    static_cast<WPARAM>(generation), 0)) {
                                clipboardPasteTerminalFallbackGeneration_.store(generation);
                            }
                        }
                    }
                });
        } catch (...) {
            clipboardPasteBusy_ = false;
            normalClipboardPendingSource_.reset();
            ++clipboardPasteGeneration_;
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ClipboardPaste);
            if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
            UpdateToolbarState();
            ShowToast(L"无法启动剪贴板图片加载任务", fasticc::UiToastKind::WarningOrError);
        }
    }

    void HandleClipboardPasteReady(ClipboardPasteAsyncResult* rawResult) {
        std::unique_ptr<ClipboardPasteAsyncResult> result(rawResult);
        if (!result || result->generation != clipboardPasteGeneration_.load()) return;
        std::uint64_t expectedFallback = result->generation;
        clipboardPasteTerminalFallbackGeneration_.compare_exchange_strong(expectedFallback, 0u);
        clipboardPasteBusy_ = false;
        normalClipboardPendingSource_.reset();
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ClipboardPaste);
        if (workspaceMode_ != WorkspaceMode::Normal) return;
        if (FAILED(result->result) || !result->image) {
            UpdateToolbarState();
            UpdateTitle();
            InvalidateImageViewport();
            ShowCenteredMessageBox(hwnd_, L"剪贴板中的图片无法打开。", L"Qiewer", MB_OK | MB_ICONWARNING);
            return;
        }
        if (!AdoptClipboardImageAsCurrent(result->source, result->image)) {
            UpdateToolbarState();
            UpdateTitle();
            InvalidateImageViewport();
            ShowCenteredMessageBox(hwnd_, L"剪贴板图片太大或无法创建显示纹理。",
                L"Qiewer", MB_OK | MB_ICONWARNING);
        }
    }

    void HandleClipboardPasteTerminal(std::uint64_t generation) {
        if (generation != clipboardPasteGeneration_.load()) return;
        clipboardPasteTerminalFallbackGeneration_.compare_exchange_strong(generation, 0u);
        clipboardPasteBusy_ = false;
        normalClipboardPendingSource_.reset();
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ClipboardPaste);
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    NormalPasteChoice ShowNormalPasteChoiceDialog() const {
        constexpr int kPasteCancel = 2271;
        constexpr int kPasteCompare = 2272;
        constexpr int kPasteReplace = 2273;
        const TASKDIALOG_BUTTON buttons[] = {
            {kPasteCompare, L"进入对比"},
            {kPasteReplace, L"替换"},
            {kPasteCancel, L"取消"}
        };
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.hwndParent = hwnd_;
        config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
        config.pszWindowTitle = L"Qiewer";
        config.pszMainInstruction = L"粘贴图片";
        config.pszContent = L"选择如何处理剪贴板中的图片。";
        config.cButtons = static_cast<UINT>(std::size(buttons));
        config.pButtons = buttons;
        // Comparing is non-destructive, so make it the keyboard default rather
        // than replacement. Esc and the window close button always mean Cancel.
        config.nDefaultButton = kPasteCompare;
        int pressed = kPasteCancel;
        if (FAILED(TaskDialogIndirect(&config, &pressed, nullptr, nullptr))) {
            return NormalPasteChoice::Cancel;
        }
        if (pressed == kPasteCompare) return NormalPasteChoice::EnterCompare;
        if (pressed == kPasteReplace) return NormalPasteChoice::Replace;
        return NormalPasteChoice::Cancel;
    }

    bool EnterCompareWithPastedSource(const ImageLoadSource& source) {
        return EnterCompareWithPastedSource(source, CompareLoadReason::Paste);
    }

    bool EnterCompareWithPastedSource(
        const ImageLoadSource& source,
        CompareLoadReason loadReason) {
        const bool preview2D = CurrentHdrBrowse2D();
        if (workspaceMode_ != WorkspaceMode::Normal ||
            (!preview2D && (!currentImage_ || !bitmap_)) || !source.Valid()) return false;
        std::wstring reason;
        if (!CanReplaceCurrentSource(&reason)) {
            if (!reason.empty()) ShowToast(reason);
            return false;
        }
        if (IsPreviewCoreTexturePath(CurrentSourcePath())) {
            ShowToast(kPreviewCoreTextureCompareReason);
            return false;
        }

        // Paste-created comparison sessions are intentionally local. Do not
        // auto-absorb other Qiewer windows just because the user chose Compare.
        CompareEntryRequest request;
        request.autoFill = CompareEntryAutoFillPolicy::None;
        request.directRecallSession = false;
        request.initialPopulatePending = true;
        request.initialLayout = CompareLayout::TwoVertical;
        request.roleMru = {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        request.roleOrder = BuildCompareLayoutRoles(CompareLayout::TwoVertical);
        request.explicitActivePane = 1;
        request.partnerSources.push_back({CompareRole::Compare1, source, loadReason});
        return EnterCompareWorkspace(request);
    }

    void ReplaceNormalWithPastedSource(const ImageLoadSource& source) {
        if (!source.Valid()) return;
        std::wstring reason;
        if (!CanReplaceCurrentSource(&reason)) {
            if (!reason.empty()) ShowToast(reason);
            return;
        }
        if (source.kind == ImageLoadSourceKind::File) {
            // OpenResolvedPath owns the single dirty-edit confirmation. Do not
            // prompt here as well or a pasted file produces two identical dialogs.
            OpenPath(source.path);
        } else {
            StartNormalClipboardLoad(source);
        }
    }

    void PasteClipboardIntoNormal() {
        if (CaptureControlledInputAction(L"PasteNormal")) return;
        const WorkspaceMode callerMode = workspaceMode_;
        const std::wstring callerSource = CurrentSourcePath();
        const std::uint64_t callerGen = imageLoad_.CurrentGeneration();
        const std::uint64_t callerContentRev = contentMutationRevision_;
        const DecodedImage* callerImage = currentImage_.get();
        const bool callerHdr = CurrentHdrBrowse2D();
        const bool drained = DrainUndeliveredClipboardPaste();
        if (shuttingDown_.load(std::memory_order_acquire)) return;
        if (drained && (workspaceMode_ != callerMode ||
                imageLoad_.CurrentGeneration() != callerGen ||
                contentMutationRevision_ != callerContentRev ||
                !SamePath(CurrentSourcePath(), callerSource) ||
                currentImage_.get() != callerImage ||
                CurrentHdrBrowse2D() != callerHdr)) {
            ShowToast(L"上一条粘贴结果刚刚生效，当前画面已更新，请重新粘贴");
            return;
        }
        if (workspaceMode_ != WorkspaceMode::Normal) return;
        std::wstring reason;
        if (!CanReplaceCurrentSource(&reason)) {
            if (!reason.empty()) ShowToast(reason);
            return;
        }
        if (!ClipboardImageAvailable()) {
            ShowToast(L"剪贴板中没有可粘贴的图片");
            return;
        }

        // The choice dialog must come before copying/normalizing the clipboard
        // payload. A 300 MB screenshot should cost essentially nothing when the
        // user presses Cancel.
        NormalPasteChoice choice = NormalPasteChoice::Replace;
        if (currentImage_ || CurrentHdrBrowse2D()) {
            choice = ShowNormalPasteChoiceDialog();
            if (choice == NormalPasteChoice::Cancel) return;
        }

        ImageLoadSource source;
        std::wstring error;
        if (!ReadClipboardImageSource(source, error)) {
            if (!error.empty()) ShowToast(error, fasticc::UiToastKind::WarningOrError);
            return;
        }
        if (!currentImage_ && !CurrentHdrBrowse2D()) {
            ReplaceNormalWithPastedSource(source);
            return;
        }
        if (choice == NormalPasteChoice::EnterCompare) {
            EnterCompareWithPastedSource(source);
        } else if (choice == NormalPasteChoice::Replace) {
            ReplaceNormalWithPastedSource(source);
        }
    }

    bool CanReplaceCurrentSource(std::wstring* reason = nullptr) const {
        const fasticc::OperationGateDecision decision = CurrentOperationGate().CanReplaceSource();
        if (decision.allowed) {
            if (reason) reason->clear();
            return true;
        }
        if (reason) *reason = OperationGateReason(decision.block);
        return false;
    }

    bool PrepareActiveWorkspaceForWindowClose() {
        if (workspaceMode_ == WorkspaceMode::Split) {
            if (splitExporting_) {
                ShowToast(L"切片正在写入，请稍候");
                return false;
            }
            if (splitSession_.ManualEdited() && ShowCenteredMessageBox(hwnd_,
                    L"切割图片尚未确认。退出 Qiewer 将放弃当前切线调整，确定退出吗？",
                    L"退出 Qiewer", MB_YESNO | MB_ICONQUESTION) != IDYES) return false;
            CancelSplitMode();
        } else if (workspaceMode_ == WorkspaceMode::Collage) {
            if (collageExporting_) {
                ShowToast(L"正在生成拼合图片，请稍候");
                return false;
            }
            if (collageSession_.ItemCount() >= 2u && ShowCenteredMessageBox(hwnd_,
                    L"拼合图片尚未导出。退出 Qiewer 将放弃当前拼图排版，确定退出吗？",
                    L"退出 Qiewer", MB_YESNO | MB_ICONQUESTION) != IDYES) return false;
            CancelCollageMode();
        } else if (workspaceMode_ == WorkspaceMode::Crop) {
            if (ShowCenteredMessageBox(hwnd_,
                    L"正在裁剪。退出 Qiewer 将取消本次裁剪，确定退出吗？",
                    L"退出 Qiewer", MB_YESNO | MB_ICONQUESTION) != IDYES) return false;
            CancelCropMode(false);
        } else if (workspaceMode_ == WorkspaceMode::Redact) {
            if (ShowCenteredMessageBox(hwnd_,
                    L"批注打码尚未退出。退出 Qiewer 将放弃本次批注打码，确定退出吗？",
                    L"退出 Qiewer", MB_YESNO | MB_ICONQUESTION) != IDYES) return false;
            CancelRedactMode(false);
        } else if (workspaceMode_ == WorkspaceMode::Chroma) {
            if ((chromaSessionChanged_ || chromaMatteChanged_ || HasPendingChromaAction()) &&
                ShowCenteredMessageBox(hwnd_,
                    L"抠像尚未完成。退出 Qiewer 将放弃本次抠像，确定退出吗？",
                    L"退出 Qiewer", MB_YESNO | MB_ICONQUESTION) != IDYES) return false;
            ExitChromaModeDiscard();
        } else if (compression_.busy || workspaceMode_ == WorkspaceMode::CompressionCompare) {
            if (ShowCenteredMessageBox(hwnd_,
                    compression_.busy
                        ? L"图片仍在压缩。退出将取消当前压缩任务，确定退出吗？"
                        : L"压缩结果尚未确认。退出将丢弃本次压缩结果，确定退出吗？",
                    L"退出 Qiewer", MB_YESNO | MB_ICONQUESTION) != IDYES) return false;
            CancelCompression();
        } else if (workspaceMode_ == WorkspaceMode::Compare) {
            if (autoCompareTransferActive_) {
                ShowToast(L"正在合并其他 Qiewer 窗口，请稍候");
                return false;
            }
            ExitCompareWorkspace();
            if (workspaceMode_ == WorkspaceMode::Compare) return false;
        } else if (SequenceActive() || workspaceMode_ == WorkspaceMode::Sequence) {
            SetSequencePreviewEnabled(false);
        }
        return true;
    }

    std::vector<std::wstring> ExtractDroppedImagePaths(HDROP drop) const {
        std::vector<std::wstring> paths;
        if (!drop) return paths;
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
        for (UINT index = 0u; index < count; ++index) {
            const UINT length = DragQueryFileW(drop, index, nullptr, 0);
            if (!length) continue;
            std::wstring path(static_cast<std::size_t>(length) + 1u, L'\0');
            if (!DragQueryFileW(drop, index, path.data(), length + 1u)) continue;
            path.resize(length);
            if (IsBrowseableFileExtension(path) || fasticc::IsPdfDocumentPath(path)) paths.push_back(FullPath(path));
        }
        return paths;
    }

    bool ExtractFirstDroppedImagePath(
        IDataObject* dataObject,
        std::wstring& selected,
        UINT* fileCount = nullptr,
        std::vector<std::wstring>* orderedPaths = nullptr) const {
        selected.clear();
        if (fileCount) *fileCount = 0u;
        if (!dataObject) return false;
        FORMATETC format{};
        format.cfFormat = CF_HDROP;
        format.dwAspect = DVASPECT_CONTENT;
        format.lindex = -1;
        format.tymed = TYMED_HGLOBAL;
        STGMEDIUM medium{};
        if (FAILED(dataObject->GetData(&format, &medium))) return false;
        HDROP drop = reinterpret_cast<HDROP>(medium.hGlobal);
        if (!drop) {
            ReleaseStgMedium(&medium);
            return false;
        }
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
        if (fileCount) *fileCount = count;
        auto paths = ExtractDroppedImagePaths(drop);
        if (!paths.empty()) selected = paths.front();
        if (orderedPaths) *orderedPaths = std::move(paths);
        ReleaseStgMedium(&medium);
        return !selected.empty();
    }

    bool CanStartBrowseCompare() const noexcept {
        return !IsPreviewCoreTexturePath(CurrentSourcePath()) &&
            workspaceMode_ == WorkspaceMode::Normal &&
            !pdfRuntime_.DocumentActive() && !CurrentBrowseContentIsModel() &&
            !SequenceActive() && !compression_.busy &&
            !imageLoad_.IsForegroundActive() &&
            !folderBrowse_.FolderRefreshInProgress() && !ocrBusy_ && !clipboardPasteBusy_ &&
            !settingsDialogOpen_ &&
            (advancedPreviewHost_.Browse2DActive() ? CurrentHdrBrowse2D() : currentImage_ && bitmap_);
    }

    EdgeCompareDropZone EdgeCompareZoneAtPoint(POINT point) const {
        if (!CanStartBrowseCompare()) return EdgeCompareDropZone::None;
        const RECT viewport = ImageViewportRect();
        if (!PtInRect(&viewport, point)) return EdgeCompareDropZone::None;
        // The temporary group is an interactive overlay, not a top-edge drop
        // target. Dragging files across it must never arm edge-to-compare.
        if (TemporaryGroupPanelContainsPoint(point.x, point.y)) return EdgeCompareDropZone::None;
        const float width = static_cast<float>(std::max<LONG>(1, viewport.right - viewport.left));
        const float height = static_cast<float>(std::max<LONG>(1, viewport.bottom - viewport.top));
        const float bandX = std::min(width * 0.45f, std::max(width * 0.20f, UiF(72.0f)));
        const float bandY = std::clamp(height * 0.105f, UiF(62.0f), UiF(122.0f));
        const float left = static_cast<float>(point.x - viewport.left);
        const float right = static_cast<float>(viewport.right - point.x);
        const float top = static_cast<float>(point.y - viewport.top);
        const float bottom = static_cast<float>(viewport.bottom - point.y);

        EdgeCompareDropZone zone = EdgeCompareDropZone::None;
        float best = 2.0f;
        auto consider = [&](bool eligible, float normalized, EdgeCompareDropZone candidate) {
            if (eligible && normalized < best) {
                best = normalized;
                zone = candidate;
            }
        };
        consider(left <= bandX, left / std::max(1.0f, bandX), EdgeCompareDropZone::Left);
        consider(right <= bandX, right / std::max(1.0f, bandX), EdgeCompareDropZone::Right);
        consider(top <= bandY, top / std::max(1.0f, bandY), EdgeCompareDropZone::Top);
        consider(bottom <= bandY, bottom / std::max(1.0f, bandY), EdgeCompareDropZone::Bottom);
        return zone;
    }

    bool CompareAllVisiblePanesOccupied() const noexcept {
        if (workspaceMode_ != WorkspaceMode::Compare) return false;
        const int paneCount = ComparePaneCount();
        if (paneCount <= 0) return false;
        for (int pane = 0; pane < paneCount; ++pane) {
            if (ComparePaneShowsThumbnailBrowser(pane)) return false;
            const std::size_t idx = CompareStorageIndexForPane(pane);
            const bool occupied = compareSession_.PaneImage()[idx] != nullptr ||
                compareSession_.PendingSourceByRole()[idx].has_value() ||
                !compareSession_.PendingPathByPane()[idx].empty();
            if (!occupied) return false;
        }
        return true;
    }

    int AvailableCompareExpansionSlot() const noexcept {
        const auto& order = compareSession_.RoleOrder();
        for (int slot = ComparePaneCount(); slot < static_cast<int>(order.size()); ++slot) {
            const CompareRole role = order[static_cast<std::size_t>(slot)];
            const auto index = CompareRoleIndex(role);
            const auto& browser = compareThumbnailBrowserStates_[index];
            if ((role == CompareRole::Original && dirty_) || compareSession_.PaneImage()[index] ||
                !compareSession_.PanePath()[index].empty() || compareSession_.PendingSourceByRole()[index] ||
                !compareSession_.PendingPathByPane()[index].empty() || browser.visible || browser.closing) {
                continue;
            }
            return slot;
        }
        return -1;
    }

    float CompareEdgeExpandBandWidth(CompareLayout layout, const RECT& canvas) const noexcept {
        const float canvasWidth = static_cast<float>(std::max<LONG>(1, canvas.right - canvas.left));
        switch (layout) {
            case CompareLayout::SingleFlip: {
                const float outerW = canvasWidth;
                return std::min(outerW * 0.45f, std::max(outerW * 0.20f, UiF(72.0f)));
            }
            case CompareLayout::TwoVertical:
            case CompareLayout::TwoHorizontal: {
                const float outerW = canvasWidth * 0.5f;
                return std::min(outerW * 0.45f, std::max(outerW * 0.20f, UiF(32.0f)));
            }
            case CompareLayout::ThreeColumns: {
                const float outerW = canvasWidth / 3.0f;
                return std::min(outerW * 0.45f, std::max(outerW * 0.20f, UiF(28.0f)));
            }
            case CompareLayout::FourGrid:
                return 0.0f;
        }
        return 0.0f;
    }

    CompareDropTarget ResolveCompareDropTarget(POINT clientPoint, bool allowEdgeExpand) const {
        if (workspaceMode_ != WorkspaceMode::Compare || autoCompareTransferActive_) {
            return {};
        }
        if (CompareCandidateStripContainsPoint(clientPoint.x, clientPoint.y)) {
            CompareDropTarget target;
            target.kind = CompareDropTargetKind::CandidateStrip;
            return target;
        }
        if (ToolbarPanelContainsPoint(clientPoint.x, clientPoint.y)) {
            return {};
        }

        const CompareLayout layout = compareSession_.Layout();
        if (allowEdgeExpand && !compareCurtainActive_ && layout != CompareLayout::FourGrid &&
            CompareAllVisiblePanesOccupied() && AvailableCompareExpansionSlot() >= 0) {
            const RECT canvas = ImageCanvasRect();
            if (PtInRect(&canvas, clientPoint)) {
                const float bandX = CompareEdgeExpandBandWidth(layout, canvas);
                const float left = static_cast<float>(clientPoint.x - canvas.left);
                const float right = static_cast<float>(canvas.right - clientPoint.x);
                if (layout == CompareLayout::SingleFlip) {
                    const float height = static_cast<float>(std::max<LONG>(1, canvas.bottom - canvas.top));
                    const float bandY = std::clamp(height * 0.105f, UiF(62.0f), UiF(122.0f));
                    const float top = static_cast<float>(clientPoint.y - canvas.top);
                    const float bottom = static_cast<float>(canvas.bottom - clientPoint.y);
                    EdgeCompareDropZone zone = EdgeCompareDropZone::None;
                    float best = 2.0f;
                    auto consider = [&](bool eligible, float normalized, EdgeCompareDropZone candidate) {
                        if (eligible && normalized < best) {
                            best = normalized;
                            zone = candidate;
                        }
                    };
                    consider(bandX > 0.0f && left <= bandX, left / std::max(1.0f, bandX), EdgeCompareDropZone::Left);
                    consider(bandX > 0.0f && right <= bandX, right / std::max(1.0f, bandX), EdgeCompareDropZone::Right);
                    consider(bandY > 0.0f && top <= bandY, top / std::max(1.0f, bandY), EdgeCompareDropZone::Top);
                    consider(bandY > 0.0f && bottom <= bandY, bottom / std::max(1.0f, bandY), EdgeCompareDropZone::Bottom);
                    if (zone != EdgeCompareDropZone::None) {
                        CompareDropTarget target;
                        target.kind = CompareDropTargetKind::ExpandEdge;
                        target.edgeZone = zone;
                        target.targetLayout = (zone == EdgeCompareDropZone::Left || zone == EdgeCompareDropZone::Right)
                            ? CompareLayout::TwoVertical
                            : CompareLayout::TwoHorizontal;
                        target.insertSlot = (zone == EdgeCompareDropZone::Left || zone == EdgeCompareDropZone::Top) ? 0 : 1;
                        return target;
                    }
                } else if (layout == CompareLayout::TwoVertical || layout == CompareLayout::TwoHorizontal) {
                    if (bandX > 0.0f) {
                        if (left <= bandX && left <= right) {
                            CompareDropTarget target;
                            target.kind = CompareDropTargetKind::ExpandEdge;
                            target.edgeZone = EdgeCompareDropZone::Left;
                            target.targetLayout = CompareLayout::ThreeColumns;
                            target.insertSlot = 0;
                            return target;
                        }
                        if (right <= bandX) {
                            CompareDropTarget target;
                            target.kind = CompareDropTargetKind::ExpandEdge;
                            target.edgeZone = EdgeCompareDropZone::Right;
                            target.targetLayout = CompareLayout::ThreeColumns;
                            target.insertSlot = 2;
                            return target;
                        }
                    }
                } else if (layout == CompareLayout::ThreeColumns) {
                    if (bandX > 0.0f) {
                        if (left <= bandX && left <= right) {
                            CompareDropTarget target;
                            target.kind = CompareDropTargetKind::ExpandEdge;
                            target.edgeZone = EdgeCompareDropZone::Left;
                            target.targetLayout = CompareLayout::FourGrid;
                            target.insertSlot = 0;
                            return target;
                        }
                        if (right <= bandX) {
                            CompareDropTarget target;
                            target.kind = CompareDropTargetKind::ExpandEdge;
                            target.edgeZone = EdgeCompareDropZone::Right;
                            target.targetLayout = CompareLayout::FourGrid;
                            target.insertSlot = 3;
                            return target;
                        }
                    }
                }
            }
        }

        const int pane = ComparePaneAtPoint(clientPoint.x, clientPoint.y);
        if (pane >= 0) {
            CompareDropTarget target;
            target.kind = CompareDropTargetKind::ReplacePane;
            target.replacePane = pane;
            return target;
        }
        return {};
    }

    D2D1_RECT_F EdgeCompareSideRect(EdgeCompareDropZone zone, bool incomingSide) const {
        const RECT viewport = ImageViewportRect();
        const float l = static_cast<float>(viewport.left);
        const float t = static_cast<float>(viewport.top);
        const float r = static_cast<float>(viewport.right);
        const float b = static_cast<float>(viewport.bottom);
        const float mx = (l + r) * 0.5f;
        const float my = (t + b) * 0.5f;
        bool wantLeading = incomingSide;
        if (zone == EdgeCompareDropZone::Right || zone == EdgeCompareDropZone::Bottom) {
            wantLeading = !incomingSide;
        }
        if (zone == EdgeCompareDropZone::Left || zone == EdgeCompareDropZone::Right) {
            return wantLeading ? D2D1::RectF(l, t, mx, b) : D2D1::RectF(mx, t, r, b);
        }
        return wantLeading ? D2D1::RectF(l, t, r, my) : D2D1::RectF(l, my, r, b);
    }

    D2D1_RECT_F FitImageIntoRect(float width, float height, const D2D1_RECT_F& side) const {
        const float sideWidth = std::max(1.0f, side.right - side.left);
        const float sideHeight = std::max(1.0f, side.bottom - side.top);
        const float scale = std::max(0.0001f,
            std::min(sideWidth / std::max(1.0f, width), sideHeight / std::max(1.0f, height)));
        const float drawWidth = width * scale;
        const float drawHeight = height * scale;
        const float centerX = (side.left + side.right) * 0.5f;
        const float centerY = (side.top + side.bottom) * 0.5f;
        return D2D1::RectF(centerX - drawWidth * 0.5f, centerY - drawHeight * 0.5f,
            centerX + drawWidth * 0.5f, centerY + drawHeight * 0.5f);
    }

    D2D1_RECT_F FitImageIntoRect(const DecodedImage& image, const D2D1_RECT_F& side) const {
        return FitImageIntoRect(static_cast<float>(image.width), static_cast<float>(image.height), side);
    }

    D2D1_RECT_F EdgeCompareBrowseDestination() const {
        if (CurrentHdrBrowse2D()) return DestinationRect();
        RECT bounds{};
        if (CurrentStaticPreview2D() && advancedPreviewHost_.Browse2DImageBounds(bounds)) {
            return D2D1::RectF(static_cast<float>(bounds.left), static_cast<float>(bounds.top),
                static_cast<float>(bounds.right), static_cast<float>(bounds.bottom));
        }
        return DestinationRect();
    }

    D2D1_RECT_F EdgeCompareOriginalTargetRect(EdgeCompareDropZone zone) const {
        if (CurrentStaticPreview2D()) {
            const auto image = EdgeCompareBrowseDestination();
            if (zone == EdgeCompareDropZone::None) return image;
            return FitImageIntoRect(image.right - image.left, image.bottom - image.top,
                EdgeCompareSideRect(zone, false));
        }
        if (!currentImage_ || zone == EdgeCompareDropZone::None) return DestinationRect();
        return FitImageIntoRect(*currentImage_, EdgeCompareSideRect(zone, false));
    }

    float EdgeComparePreviewProgress() const {
        if (!edgeComparePreviewAnimating_) return 1.0f;
        const ULONGLONG elapsed = UiMotionNowMs() - edgeComparePreviewStartedAt_;
        const float t = std::clamp(
            static_cast<float>(elapsed) / static_cast<float>(kEdgeComparePreviewDurationMs),
            0.0f, 1.0f);
        const float inv = 1.0f - t;
        return 1.0f - inv * inv * inv;
    }

    D2D1_RECT_F EdgeComparePreviewDestination() const {
        // Only the bitmap rectangle interpolates. Pane identity is not involved,
        // so right-swipe preview can move smoothly without reintroducing the old
        // Original/Compare role swap regression.
        if (edgeComparePreviewAnimating_) {
            return LerpRect(edgeComparePreviewFrom_, edgeComparePreviewTo_,
                EdgeComparePreviewProgress());
        }
        return edgeComparePreviewZone_ != EdgeCompareDropZone::None
            ? EdgeCompareOriginalTargetRect(edgeComparePreviewZone_)
            : EdgeCompareBrowseDestination();
    }

    float EdgeCompareCommitFadeOpacity() const {
        if (!edgeCompareCommitFadeActive_) return 1.0f;
        const ULONGLONG elapsed = UiMotionNowMs() - edgeCompareCommitFadeStartedAt_;
        const float t = std::clamp(
            static_cast<float>(elapsed) / static_cast<float>(kEdgeCompareCommitFadeDurationMs),
            0.0f, 1.0f);
        const float inv = 1.0f - t;
        return 1.0f - inv * inv * inv;
    }

    void StartEdgeCompareTicker() {
        RefreshUiFeedbackTicker();
    }

    void ResetCompareDropPreviewState() {
        compareDropPreviewTarget_ = {};
        compareDropPreviewLastExpand_ = {};
        compareDropPreviewAnimating_ = false;
        compareDropPreviewStartedAt_ = 0u;
        compareDropPreviewPaneFrom_ = {};
        compareDropPreviewPaneTo_ = {};
    }

    void StopEdgeComparePreviewAnimation() {
        edgeComparePreviewAnimating_ = false;
        edgeComparePreviewLastZone_ = EdgeCompareDropZone::None;
        edgeCompareCommitFadeActive_ = false;
        edgeComparePreviewStartedAt_ = 0u;
        edgeCompareCommitFadeStartedAt_ = 0u;
        edgeComparePreviewFrom_ = D2D1::RectF();
        edgeComparePreviewTo_ = D2D1::RectF();
        edgeReplaceDropPreviewActive_ = false;
        ResetCompareDropPreviewState();
        RefreshUiFeedbackTicker();
    }

    float CompareDropPreviewProgress() const {
        if (!compareDropPreviewAnimating_) return 1.0f;
        const ULONGLONG elapsed = UiMotionNowMs() - compareDropPreviewStartedAt_;
        const float t = std::clamp(
            static_cast<float>(elapsed) / static_cast<float>(kEdgeComparePreviewDurationMs),
            0.0f, 1.0f);
        const float inv = 1.0f - t;
        return 1.0f - inv * inv * inv;
    }

    D2D1_RECT_F CurrentCompareDropPreviewPaneRect(int pane) const {
        const auto baseRects = ComparePaneRects();
        if (pane < 0 || pane >= ComparePaneCount()) return D2D1::RectF();
        const std::size_t idx = static_cast<std::size_t>(pane);
        if (compareDropPreviewAnimating_) {
            return LerpRect(compareDropPreviewPaneFrom_[idx], compareDropPreviewPaneTo_[idx],
                CompareDropPreviewProgress());
        }
        if (compareDropPreviewTarget_.kind == CompareDropTargetKind::ExpandEdge &&
            compareDropPreviewTarget_.insertSlot >= 0) {
            const auto nextRects = ComparePaneRectsForLayout(compareDropPreviewTarget_.targetLayout);
            const int shifted = pane >= compareDropPreviewTarget_.insertSlot ? pane + 1 : pane;
            if (shifted >= 0 && shifted < 4) return nextRects[static_cast<std::size_t>(shifted)];
        }
        return baseRects[idx];
    }

    D2D1_RECT_F ComparePaneReplaceOverlayRect(int pane) const {
        if (workspaceMode_ != WorkspaceMode::Compare || pane < 0 || pane >= ComparePaneCount()) {
            return D2D1::RectF();
        }
        const D2D1_RECT_F side = CurrentCompareDropPreviewPaneRect(pane);
        if (side.right <= side.left || side.bottom <= side.top) return D2D1::RectF();
        if (!ComparePaneShowsThumbnailBrowser(pane)) {
            const std::size_t index = CompareStorageIndexForPane(pane);
            const auto& image = compareSession_.PaneImage()[index];
            if (image && image->width > 0u && image->height > 0u && compareSession_.PaneBitmap()[index]) {
                const D2D1_RECT_F dest = ComparePaneDestination(*image, side, pane);
                const D2D1_RECT_F clipped = D2D1::RectF(
                    std::max(dest.left, side.left),
                    std::max(dest.top, side.top),
                    std::min(dest.right, side.right),
                    std::min(dest.bottom, side.bottom));
                if (clipped.right > clipped.left && clipped.bottom > clipped.top) {
                    return clipped;
                }
            }
        }
        const float inset = UiF(6.0f);
        if (side.right - side.left > inset * 2.0f && side.bottom - side.top > inset * 2.0f) {
            return D2D1::RectF(side.left + inset, side.top + inset, side.right - inset, side.bottom - inset);
        }
        return side;
    }

    void SetCompareDropPreviewTarget(const CompareDropTarget& nextTarget) {
        CompareDropTarget target = nextTarget;
        if (workspaceMode_ != WorkspaceMode::Compare || autoCompareTransferActive_) {
            target = {};
        }
        if (target == compareDropPreviewTarget_ && !compareDropPreviewAnimating_) return;

        const bool wasExpand = compareDropPreviewTarget_.kind == CompareDropTargetKind::ExpandEdge;
        const bool isExpand = target.kind == CompareDropTargetKind::ExpandEdge;
        const bool expandChanged =
            (wasExpand != isExpand) ||
            (isExpand && (compareDropPreviewTarget_.edgeZone != target.edgeZone ||
                compareDropPreviewTarget_.targetLayout != target.targetLayout ||
                compareDropPreviewTarget_.insertSlot != target.insertSlot));

        if (isExpand) {
            compareDropPreviewLastExpand_ = target;
        } else if (wasExpand) {
            compareDropPreviewLastExpand_ = compareDropPreviewTarget_;
        }

        if (!expandChanged) {
            compareDropPreviewTarget_ = target;
            InvalidateVisibleComparePanes();
            if (CompareCandidateStripVisible()) InvalidateCompareCandidateStripVisuals();
            return;
        }

        std::array<D2D1_RECT_F, 4> currentRects{};
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            currentRects[static_cast<std::size_t>(pane)] = CurrentCompareDropPreviewPaneRect(pane);
        }
        std::array<D2D1_RECT_F, 4> destRects = ComparePaneRects();
        if (isExpand && target.insertSlot >= 0) {
            const auto layoutRects = ComparePaneRectsForLayout(target.targetLayout);
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                const int shifted = pane >= target.insertSlot ? pane + 1 : pane;
                if (shifted >= 0 && shifted < 4) {
                    destRects[static_cast<std::size_t>(pane)] = layoutRects[static_cast<std::size_t>(shifted)];
                }
            }
        }

        compareDropPreviewTarget_ = target;
        compareDropPreviewPaneFrom_ = currentRects;
        compareDropPreviewPaneTo_ = destRects;
        if (!settings_.uiAnimations) {
            compareDropPreviewAnimating_ = false;
            compareDropPreviewStartedAt_ = 0u;
            compareDropPreviewPaneFrom_ = compareDropPreviewPaneTo_;
            if (!isExpand) compareDropPreviewLastExpand_ = {};
            RefreshUiFeedbackTicker();
            InvalidateVisibleComparePanes();
            if (CompareCandidateStripVisible()) InvalidateCompareCandidateStripVisuals();
            return;
        }
        compareDropPreviewStartedAt_ = UiMotionNowMs();
        compareDropPreviewAnimating_ = true;
        StartEdgeCompareTicker();
        InvalidateVisibleComparePanes();
        if (CompareCandidateStripVisible()) InvalidateCompareCandidateStripVisuals();
    }

    void AdvanceCompareDropPreviewAnimation() {
        if (!compareDropPreviewAnimating_) return;
        InvalidateVisibleComparePanes();
        if (UiMotionNowMs() - compareDropPreviewStartedAt_ >= kEdgeComparePreviewDurationMs) {
            compareDropPreviewAnimating_ = false;
            compareDropPreviewPaneFrom_ = compareDropPreviewPaneTo_;
            if (compareDropPreviewTarget_.kind != CompareDropTargetKind::ExpandEdge) {
                compareDropPreviewLastExpand_ = {};
            }
        }
    }

    void DrawCompareDropPreview(ID2D1RenderTarget* paintTarget) {
        if (!paintTarget || workspaceMode_ != WorkspaceMode::Compare) return;
        const CompareDropTarget visualExpand =
            compareDropPreviewTarget_.kind == CompareDropTargetKind::ExpandEdge
                ? compareDropPreviewTarget_
                : compareDropPreviewLastExpand_;
        if (visualExpand.kind == CompareDropTargetKind::ExpandEdge &&
            visualExpand.insertSlot >= 0 && visualExpand.insertSlot < 4 &&
            (compareDropPreviewTarget_.kind == CompareDropTargetKind::ExpandEdge ||
             compareDropPreviewAnimating_)) {
            const auto nextRects = ComparePaneRectsForLayout(visualExpand.targetLayout);
            const D2D1_RECT_F target = nextRects[static_cast<std::size_t>(visualExpand.insertSlot)];
            const float progress = CompareDropPreviewProgress();
            const float reveal = compareDropPreviewTarget_.kind == CompareDropTargetKind::ExpandEdge
                ? progress : (1.0f - progress);
            if (reveal > 0.001f) {
                D2D1_RECT_F collapsed = target;
                const float edge = UiF(2.0f);
                switch (visualExpand.edgeZone) {
                    case EdgeCompareDropZone::Left:
                        collapsed.right = std::min(target.right, target.left + edge);
                        break;
                    case EdgeCompareDropZone::Right:
                        collapsed.left = std::max(target.left, target.right - edge);
                        break;
                    case EdgeCompareDropZone::Top:
                        collapsed.bottom = std::min(target.bottom, target.top + edge);
                        break;
                    case EdgeCompareDropZone::Bottom:
                        collapsed.top = std::max(target.top, target.bottom - edge);
                        break;
                    default:
                        break;
                }
                const D2D1_RECT_F preview = LerpRect(collapsed, target, EaseOutCubic(reveal));
                ID2D1SolidColorBrush* accent = GestureVisualBrush(paintTarget, kDropReplacePureOrangeColor);
                if (accent) {
                    accent->SetOpacity(std::clamp(kEdgeExpandSlotFillOpacity * reveal, 0.0f, 1.0f));
                    paintTarget->FillRectangle(preview, accent);

                    accent->SetOpacity(std::clamp(kEdgeExpandSeamStrokeOpacity * reveal, 0.0f, 1.0f));
                    const float stroke = fasticc::BoundedOverlayStroke(preview, UiF(2.0f));
                    if (visualExpand.targetLayout == CompareLayout::FourGrid) {
                        if (visualExpand.insertSlot == 0) {
                            paintTarget->FillRectangle(
                                D2D1::RectF(preview.right - stroke, preview.top, preview.right, preview.bottom), accent);
                            paintTarget->FillRectangle(
                                D2D1::RectF(preview.left, preview.bottom - stroke, preview.right, preview.bottom), accent);
                        } else {
                            paintTarget->FillRectangle(
                                D2D1::RectF(preview.left, preview.top, preview.left + stroke, preview.bottom), accent);
                            paintTarget->FillRectangle(
                                D2D1::RectF(preview.left, preview.top, preview.right, preview.top + stroke), accent);
                        }
                    } else {
                        switch (visualExpand.edgeZone) {
                            case EdgeCompareDropZone::Left:
                                paintTarget->FillRectangle(
                                    D2D1::RectF(preview.right - stroke, preview.top, preview.right, preview.bottom), accent);
                                break;
                            case EdgeCompareDropZone::Right:
                                paintTarget->FillRectangle(
                                    D2D1::RectF(preview.left, preview.top, preview.left + stroke, preview.bottom), accent);
                                break;
                            case EdgeCompareDropZone::Top:
                                paintTarget->FillRectangle(
                                    D2D1::RectF(preview.left, preview.bottom - stroke, preview.right, preview.bottom), accent);
                                break;
                            case EdgeCompareDropZone::Bottom:
                                paintTarget->FillRectangle(
                                    D2D1::RectF(preview.left, preview.top, preview.right, preview.top + stroke), accent);
                                break;
                            default:
                                break;
                        }
                    }
                    accent->SetOpacity(1.0f);

                    if (compareDropPreviewTarget_.kind == CompareDropTargetKind::ExpandEdge &&
                        reveal > 0.58f && timelineTextFormat_) {
                        std::wstring hint = L"松开新增对比";
                        if (visualExpand.targetLayout == CompareLayout::TwoVertical ||
                            visualExpand.targetLayout == CompareLayout::TwoHorizontal) {
                            switch (visualExpand.edgeZone) {
                                case EdgeCompareDropZone::Left: hint = L"松开左侧对比"; break;
                                case EdgeCompareDropZone::Right: hint = L"松开右侧对比"; break;
                                case EdgeCompareDropZone::Top: hint = L"松开上方对比"; break;
                                case EdgeCompareDropZone::Bottom: hint = L"松开下方对比"; break;
                                default: break;
                            }
                        } else if (visualExpand.targetLayout == CompareLayout::ThreeColumns) {
                            hint = visualExpand.edgeZone == EdgeCompareDropZone::Left
                                ? L"松开左侧新增对比" : L"松开右侧新增对比";
                        } else if (visualExpand.targetLayout == CompareLayout::FourGrid) {
                            hint = visualExpand.edgeZone == EdgeCompareDropZone::Left
                                ? L"松开左侧新增 4 图" : L"松开右侧新增 4 图";
                        }
                        const float cx = (target.left + target.right) * 0.5f;
                        const float cy = (target.top + target.bottom) * 0.5f;
                        const float halfW = std::min(UiF(78.0f),
                            std::max(UiF(48.0f), (target.right - target.left) * 0.5f - UiF(8.0f)));
                        const D2D1_RECT_F box = D2D1::RectF(
                            cx - halfW, cy - UiF(17.0f), cx + halfW, cy + UiF(17.0f));
                        DrawGestureStatusCard(paintTarget, hint, box, target, reveal);
                    }
                    accent->SetOpacity(1.0f);
                    SafeRelease(accent);
                }
            }
        }

        if (compareDropPreviewTarget_.kind == CompareDropTargetKind::ReplacePane &&
            compareDropPreviewTarget_.replacePane >= 0 &&
            compareDropPreviewTarget_.replacePane < ComparePaneCount()) {
            const int pane = compareDropPreviewTarget_.replacePane;
            const D2D1_RECT_F paneRect = CurrentCompareDropPreviewPaneRect(pane);
            const D2D1_RECT_F imageRect = ComparePaneReplaceOverlayRect(pane);
            if (imageRect.right > imageRect.left && imageRect.bottom > imageRect.top) {
                ID2D1SolidColorBrush* accent = GestureVisualBrush(paintTarget, kDropReplacePureOrangeColor);
                if (accent) {
                    accent->SetOpacity(kDropReplaceMaskFillOpacity);
                    paintTarget->FillRectangle(imageRect, accent);

                    const float stroke = UiF(2.0f);
                    if (imageRect.right - imageRect.left >= stroke * 2.0f &&
                        imageRect.bottom - imageRect.top >= stroke * 2.0f) {
                        const float half = stroke * 0.5f;
                        accent->SetOpacity(kDropReplaceBorderStrokeOpacity);
                        paintTarget->DrawRectangle(
                            D2D1::RectF(
                                imageRect.left + half,
                                imageRect.top + half,
                                imageRect.right - half,
                                imageRect.bottom - half),
                            accent, stroke);
                    }
                    accent->SetOpacity(1.0f);

                    if (timelineTextFormat_) {
                        const std::size_t idx = CompareStorageIndexForPane(pane);
                        const bool hasLoadedImage = !ComparePaneShowsThumbnailBrowser(pane) &&
                            compareSession_.PaneImage()[idx] != nullptr &&
                            compareSession_.PaneBitmap()[idx] != nullptr;
                        const std::wstring badge = ComparePaneRoleBadge(CompareRoleAtPane(pane));
                        const std::wstring hint = (hasLoadedImage ? L"松开替换窗格 " : L"松开填入窗格 ") + badge;
                        const D2D1_RECT_F anchor = D2D1::RectF(
                            std::max(imageRect.left, paneRect.left),
                            std::max(imageRect.top, paneRect.top),
                            std::min(imageRect.right, paneRect.right),
                            std::min(imageRect.bottom, paneRect.bottom));
                        const D2D1_RECT_F pillRegion = (anchor.right > anchor.left && anchor.bottom > anchor.top)
                            ? anchor : imageRect;
                        const float cx = (pillRegion.left + pillRegion.right) * 0.5f;
                        const float cy = (pillRegion.top + pillRegion.bottom) * 0.5f;
                        const float halfW = std::min(UiF(82.0f),
                            std::max(UiF(48.0f), (paneRect.right - paneRect.left) * 0.5f - UiF(8.0f)));
                        const D2D1_RECT_F box = D2D1::RectF(
                            cx - halfW, cy - UiF(17.0f), cx + halfW, cy + UiF(17.0f));
                        DrawGestureStatusCard(paintTarget, hint, box, paneRect, 1.0f);
                    }
                    accent->SetOpacity(1.0f);
                    SafeRelease(accent);
                }
            }
        }
    }

    void SetEdgeReplaceDropPreview(bool active) {
        if ((!currentImage_ || !bitmap_) && !CurrentStaticPreview2D()) active = false;
        if (normalThumbnailBrowserState_.visible) active = false;
        if (active == edgeReplaceDropPreviewActive_) return;
        edgeReplaceDropPreviewActive_ = active;
        InvalidateImageViewportOnly();
    }

    D2D1_RECT_F EdgeCompareReplaceOverlayRect() const {
        if (normalThumbnailBrowserState_.visible) return D2D1::RectF();
        if ((!currentImage_ || !bitmap_) && !CurrentStaticPreview2D()) return D2D1::RectF();
        const D2D1_RECT_F imageRect = EdgeComparePreviewDestination();
        const RECT clip = ocrOverlay_.UsesSplitWorkspace()
            ? OcrWorkspaceImageViewportRect()
            : ImageCanvasRect();
        const D2D1_RECT_F clipped = D2D1::RectF(
            std::max(imageRect.left, static_cast<float>(clip.left)),
            std::max(imageRect.top, static_cast<float>(clip.top)),
            std::min(imageRect.right, static_cast<float>(clip.right)),
            std::min(imageRect.bottom, static_cast<float>(clip.bottom)));
        if (clipped.right <= clipped.left || clipped.bottom <= clipped.top) {
            return D2D1::RectF();
        }
        return clipped;
    }

    void SetEdgeComparePreviewZone(EdgeCompareDropZone zone) {
        if ((!currentImage_ || !bitmap_) && !CurrentStaticPreview2D()) zone = EdgeCompareDropZone::None;
        if (zone == edgeComparePreviewZone_ && !edgeComparePreviewAnimating_) return;
        const D2D1_RECT_F current = EdgeComparePreviewDestination();
        const EdgeCompareDropZone previousZone = edgeComparePreviewZone_;
        if (zone != EdgeCompareDropZone::None) edgeComparePreviewLastZone_ = zone;
        else if (previousZone != EdgeCompareDropZone::None) edgeComparePreviewLastZone_ = previousZone;
        edgeComparePreviewZone_ = zone;
        edgeComparePreviewFrom_ = current;
        edgeComparePreviewTo_ = zone == EdgeCompareDropZone::None
            ? EdgeCompareBrowseDestination() : EdgeCompareOriginalTargetRect(zone);
        if (!settings_.uiAnimations) {
            edgeComparePreviewAnimating_ = false;
            edgeComparePreviewStartedAt_ = 0u;
            edgeComparePreviewFrom_ = edgeComparePreviewTo_;
            if (zone == EdgeCompareDropZone::None) edgeComparePreviewLastZone_ = EdgeCompareDropZone::None;
            RefreshUiFeedbackTicker();
            InvalidateImageViewportOnly();
            return;
        }
        edgeComparePreviewStartedAt_ = UiMotionNowMs();
        edgeComparePreviewAnimating_ = true;
        StartEdgeCompareTicker();
        InvalidateImageViewportOnly();
    }

    void AdvanceEdgeCompareAnimations() {
        bool needsMore = false;
        if (edgeComparePreviewAnimating_) {
            InvalidateImageViewportOnly();
            if (UiMotionNowMs() - edgeComparePreviewStartedAt_ >= kEdgeComparePreviewDurationMs) {
                edgeComparePreviewAnimating_ = false;
                edgeComparePreviewFrom_ = edgeComparePreviewTo_;
                if (edgeComparePreviewZone_ == EdgeCompareDropZone::None) {
                    edgeComparePreviewLastZone_ = EdgeCompareDropZone::None;
                }
            } else {
                needsMore = true;
            }
        }
        if (edgeCompareCommitFadeActive_) {
            InvalidateVisibleComparePanes();
            if (UiMotionNowMs() - edgeCompareCommitFadeStartedAt_ >= kEdgeCompareCommitFadeDurationMs) {
                edgeCompareCommitFadeActive_ = false;
            } else {
                needsMore = true;
            }
        }
        if (!needsMore && !edgeCompareDragTracking_ && edgeComparePreviewZone_ == EdgeCompareDropZone::None) {
            InvalidateImageViewportOnly();
        }
    }

    void DrawEdgeCompareDropPreview(ID2D1RenderTarget* paintTarget) {
        if (!paintTarget || workspaceMode_ != WorkspaceMode::Normal ||
            (!edgeCompareDragTracking_ && !edgeCompareGestureTracking_ && !edgeComparePreviewAnimating_)) return;
        const EdgeCompareDropZone visualZone = edgeComparePreviewZone_ != EdgeCompareDropZone::None
            ? edgeComparePreviewZone_ : edgeComparePreviewLastZone_;
        if (visualZone != EdgeCompareDropZone::None &&
            (edgeComparePreviewZone_ != EdgeCompareDropZone::None || edgeComparePreviewAnimating_)) {
            const D2D1_RECT_F target = EdgeCompareSideRect(visualZone, true);
            const float progress = EdgeComparePreviewProgress();
            const float reveal = edgeComparePreviewZone_ == EdgeCompareDropZone::None
                ? (1.0f - progress) : progress;
            if (reveal > 0.001f) {
                D2D1_RECT_F collapsed = target;
                const float edge = UiF(2.0f);
                switch (visualZone) {
                    case EdgeCompareDropZone::Left:
                        collapsed.right = std::min(target.right, target.left + edge);
                        break;
                    case EdgeCompareDropZone::Right:
                        collapsed.left = std::max(target.left, target.right - edge);
                        break;
                    case EdgeCompareDropZone::Top:
                        collapsed.bottom = std::min(target.bottom, target.top + edge);
                        break;
                    case EdgeCompareDropZone::Bottom:
                        collapsed.top = std::max(target.top, target.bottom - edge);
                        break;
                    default:
                        break;
                }
                const D2D1_RECT_F preview = LerpRect(collapsed, target, EaseOutCubic(reveal));
                // Shared cached brushes are mutable Direct2D state objects. Use one
                // accent brush sequentially and restore its baseline opacity after every
                // draw so fill/stroke users can never alias different opacity states.
                ID2D1SolidColorBrush* accent = GestureVisualBrush(paintTarget,
                    D2D1::ColorF(0.75f, 0.49f, 0.24f, 1.0f));
                if (accent) {
                    accent->SetOpacity(std::clamp(0.10f * reveal, 0.0f, 1.0f));
                    paintTarget->FillRectangle(preview, accent);

                    accent->SetOpacity(std::clamp(0.90f * reveal, 0.0f, 1.0f));
                    const float stroke = fasticc::BoundedOverlayStroke(preview, UiF(2.0f));
                    switch (visualZone) {
                        case EdgeCompareDropZone::Left:
                            paintTarget->FillRectangle(
                                D2D1::RectF(preview.right - stroke, preview.top, preview.right, preview.bottom), accent);
                            break;
                        case EdgeCompareDropZone::Right:
                            paintTarget->FillRectangle(
                                D2D1::RectF(preview.left, preview.top, preview.left + stroke, preview.bottom), accent);
                            break;
                        case EdgeCompareDropZone::Top:
                            paintTarget->FillRectangle(
                                D2D1::RectF(preview.left, preview.bottom - stroke, preview.right, preview.bottom), accent);
                            break;
                        case EdgeCompareDropZone::Bottom:
                            paintTarget->FillRectangle(
                                D2D1::RectF(preview.left, preview.top, preview.right, preview.top + stroke), accent);
                            break;
                        default:
                            break;
                    }
                    accent->SetOpacity(1.0f);
                }

                if (edgeComparePreviewZone_ != EdgeCompareDropZone::None && reveal > 0.58f &&
                    timelineTextFormat_ && accent) {
                    std::wstring hint = L"松开进入对比";
                    if (edgeCompareGestureTracking_) {
                        hint = RightCompareGestureCommitReady(temporaryGroupPointer_.x, temporaryGroupPointer_.y)
                            ? L"松开进入对比" : L"继续右拖";
                    } else {
                        switch (visualZone) {
                            case EdgeCompareDropZone::Left: hint = L"松开左侧对比"; break;
                            case EdgeCompareDropZone::Right: hint = L"松开右侧对比"; break;
                            case EdgeCompareDropZone::Top: hint = L"松开上方对比"; break;
                            case EdgeCompareDropZone::Bottom: hint = L"松开下方对比"; break;
                            default: break;
                        }
                    }
                    const float cx = (target.left + target.right) * 0.5f;
                    const float cy = (target.top + target.bottom) * 0.5f;
                    const D2D1_RECT_F box = D2D1::RectF(
                        cx - UiF(72.0f), cy - UiF(17.0f), cx + UiF(72.0f), cy + UiF(17.0f));
                    DrawGestureStatusCard(paintTarget, hint, box, target, reveal);
                }
                if (accent) accent->SetOpacity(1.0f);
                SafeRelease(accent);
            }
        }

        if (edgeCompareDragTracking_ && !edgeCompareGestureTracking_ &&
            edgeReplaceDropPreviewActive_ && edgeComparePreviewZone_ == EdgeCompareDropZone::None) {
            const D2D1_RECT_F imageRect = EdgeCompareReplaceOverlayRect();
            const float replaceReveal = edgeComparePreviewAnimating_
                ? EaseOutCubic(EdgeComparePreviewProgress()) : 1.0f;
            if (imageRect.right > imageRect.left && imageRect.bottom > imageRect.top &&
                replaceReveal > 0.001f) {
                ID2D1SolidColorBrush* accent = GestureVisualBrush(paintTarget, kDropReplacePureOrangeColor);
                if (accent) {
                    // Semi-transparent pure orange strictly on the center image rect, never on the background.
                    accent->SetOpacity(std::clamp(kDropReplaceMaskFillOpacity * replaceReveal, 0.0f, 1.0f));
                    paintTarget->FillRectangle(imageRect, accent);

                    const float stroke = UiF(2.0f);
                    if (imageRect.right - imageRect.left >= stroke * 2.0f &&
                        imageRect.bottom - imageRect.top >= stroke * 2.0f) {
                        const float half = stroke * 0.5f;
                        accent->SetOpacity(std::clamp(kDropReplaceBorderStrokeOpacity * replaceReveal, 0.0f, 1.0f));
                        paintTarget->DrawRectangle(
                            D2D1::RectF(
                                imageRect.left + half,
                                imageRect.top + half,
                                imageRect.right - half,
                                imageRect.bottom - half),
                            accent, stroke);
                    }
                    accent->SetOpacity(1.0f);

                    if (replaceReveal > 0.45f && timelineTextFormat_) {
                        const RECT viewport = ImageViewportRect();
                        const D2D1_RECT_F anchor = D2D1::RectF(
                            std::max(imageRect.left, static_cast<float>(viewport.left)),
                            std::max(imageRect.top, static_cast<float>(viewport.top)),
                            std::min(imageRect.right, static_cast<float>(viewport.right)),
                            std::min(imageRect.bottom, static_cast<float>(viewport.bottom)));
                        const D2D1_RECT_F pillRegion = (anchor.right > anchor.left && anchor.bottom > anchor.top)
                            ? anchor : imageRect;
                        const float cx = (pillRegion.left + pillRegion.right) * 0.5f;
                        const float cy = (pillRegion.top + pillRegion.bottom) * 0.5f;
                        const D2D1_RECT_F box = D2D1::RectF(
                            cx - UiF(84.0f), cy - UiF(17.0f), cx + UiF(84.0f), cy + UiF(17.0f));
                        DrawGestureStatusCard(paintTarget, L"松开替换当前图片", box, D2D1::RectF(static_cast<float>(viewport.left), static_cast<float>(viewport.top), static_cast<float>(viewport.right), static_cast<float>(viewport.bottom)), replaceReveal);
                    }
                    accent->SetOpacity(1.0f);
                    SafeRelease(accent);
                }
            }
        }
    }

    void BeginEdgeCompareIncomingFade(CompareRole role) {
        edgeCompareCommitFadeRole_ = role;
        edgeCompareCommitFadeStartedAt_ = UiMotionNowMs();
        edgeCompareCommitFadeActive_ = true;
        StartEdgeCompareTicker();
    }

    struct PreviewGestureOverlay {
        HWND window = nullptr;
        HDC memory = nullptr;
        HBITMAP dib = nullptr;
        HGDIOBJ previous = nullptr;
        void* bits = nullptr;
        SIZE size{};
        Microsoft::WRL::ComPtr<IWICBitmap> pixels;
        Microsoft::WRL::ComPtr<ID2D1RenderTarget> target;

        ~PreviewGestureOverlay() {
            if (window) DestroyWindow(window);
            if (memory && previous && previous != HGDI_ERROR) SelectObject(memory, previous);
            if (dib) DeleteObject(dib);
            if (memory) DeleteDC(memory);
        }
    };

    bool EnsurePreviewGestureOverlay(SIZE size) {
        if (previewGestureOverlay_ && previewGestureOverlay_->size.cx == size.cx &&
            previewGestureOverlay_->size.cy == size.cy) return true;
        previewGestureOverlay_.reset();
        if (!wicFactory_ || !d2dFactory_ || size.cx <= 0 || size.cy <= 0 ||
            static_cast<std::uint64_t>(size.cx) * size.cy * 4u > UINT_MAX) return false;

        auto frame = std::make_unique<PreviewGestureOverlay>();
        frame->size = size;
        if (FAILED(wicFactory_->CreateBitmap(size.cx, size.cy, GUID_WICPixelFormat32bppPBGRA,
                WICBitmapCacheOnLoad, frame->pixels.GetAddressOf()))) return false;
        const auto properties = D2D1::RenderTargetProperties(D2D1_RENDER_TARGET_TYPE_SOFTWARE,
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (FAILED(d2dFactory_->CreateWicBitmapRenderTarget(
                frame->pixels.Get(), properties, frame->target.GetAddressOf()))) return false;
        frame->target->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);

        BITMAPINFO info{};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = size.cx;
        info.bmiHeader.biHeight = -size.cy;
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        frame->memory = CreateCompatibleDC(nullptr);
        if (!frame->memory) return false;
        frame->dib = CreateDIBSection(frame->memory, &info, DIB_RGB_COLORS, &frame->bits, nullptr, 0);
        if (!frame->dib || !frame->bits) return false;
        frame->previous = SelectObject(frame->memory, frame->dib);
        if (!frame->previous || frame->previous == HGDI_ERROR) return false;
        frame->window = CreateWindowExW(WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW,
            L"STATIC", nullptr, WS_POPUP, 0, 0, size.cx, size.cy, hwnd_, nullptr, instance_, nullptr);
        if (!frame->window) return false;
        previewGestureOverlay_ = std::move(frame);
        return true;
    }

    RECT CurrentBrowse2DPresentationRect() const {
        RECT image{};
        if (edgeCompareGestureTracking_ || edgeCompareDragTracking_ || edgeComparePreviewAnimating_) {
            const auto dest = EdgeComparePreviewDestination();
            image = {std::lround(dest.left), std::lround(dest.top),
                std::lround(dest.right), std::lround(dest.bottom)};
        }
        if (IsRectEmpty(&image) && CurrentHdrBrowse2D()) {
            const auto dest = DestinationRect();
            image = {std::lround(dest.left), std::lround(dest.top),
                std::lround(dest.right), std::lround(dest.bottom)};
        }
        return image;
    }

    void ResizeAdvancedPreviewSurface(bool allowGpuResize) {
        if (!advancedPreviewHost_.SurfaceReady()) return;
        if (allowGpuResize && CurrentHdrBrowse2D()) {
            const RECT image = CurrentBrowse2DPresentationRect();
            advancedPreviewHost_.Resize(ImageCanvasRect(), true, &image);
            return;
        }
        advancedPreviewHost_.Resize(ImageCanvasRect(), allowGpuResize);
    }

    void PresentPreviewGestureVisuals(bool drawOverlay) {
        if (!CurrentStaticPreview2D()) {
            previewGestureOverlay_.reset();
            return;
        }
        advancedPreviewHost_.PresentBrowse2DInRect(CurrentBrowse2DPresentationRect());
        if (!drawOverlay) {
            previewGestureOverlay_.reset();
            if (!edgeComparePreviewAnimating_ && edgeComparePreviewZone_ == EdgeCompareDropZone::None) {
                edgeComparePreviewStartedAt_ = 0u;
            }
            return;
        }
        RECT client{};
        GetClientRect(hwnd_, &client);
        if (!EnsurePreviewGestureOverlay(SIZE{client.right, client.bottom})) return;

        auto& frame = *previewGestureOverlay_;
        frame.target->BeginDraw();
        const auto transparent = D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.0f);
        frame.target->Clear(transparent);
        DrawEdgeCompareDropPreview(frame.target.Get());
        // The parent also paints the split below its basket. Keep the divider
        // under that panel, while the trail and result hint stay above it.
        const auto basket = TemporaryGroupVisualArea();
        if ((edgeCompareGestureTracking_ || edgeCompareDragTracking_) &&
            basket.right > basket.left && basket.bottom > basket.top) {
            frame.target->PushAxisAlignedClip(basket, D2D1_ANTIALIAS_MODE_ALIASED);
            frame.target->Clear(transparent);
            frame.target->PopAxisAlignedClip();
        }
        DrawRightLoopSelectionVeil(frame.target.Get());
        DrawGestureTrail(frame.target.Get());
        DrawRightMouseGestureHint(frame.target.Get());
        POINT position{};
        POINT origin{};
        BLENDFUNCTION blend{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        const UINT stride = static_cast<UINT>(frame.size.cx) * 4u;
        if (FAILED(frame.target->EndDraw()) || !ClientToScreen(hwnd_, &position) ||
            FAILED(frame.pixels->CopyPixels(nullptr, stride, stride * static_cast<UINT>(frame.size.cy),
                static_cast<BYTE*>(frame.bits))) ||
            !UpdateLayeredWindow(frame.window, nullptr, &position, &frame.size,
                frame.memory, &origin, 0, &blend, ULW_ALPHA)) {
            previewGestureOverlay_.reset();
            return;
        }
        if (!IsWindowVisible(frame.window)) ShowWindow(frame.window, SW_SHOWNOACTIVATE);
    }

    enum class CompareEntryAutoFillPolicy : std::uint8_t {
        None = 0,
        RecallPrefixOrWindows,
        GesturePrefixOnly
    };

    struct CompareEntryPartnerSource {
        CompareRole role = CompareRole::Compare1;
        ImageLoadSource source;
        CompareLoadReason reason = CompareLoadReason::ManualOpen;
    };

    struct CompareEntryRequest {
        CompareEntryAutoFillPolicy autoFill = CompareEntryAutoFillPolicy::None;
        bool directRecallSession = false;
        bool decodeOriginalInCompare = false;
        bool initialPopulatePending = false;
        bool edgeInitialDropPending = false;
        bool hasEntrySourceRect = false;
        D2D1_RECT_F entrySourceRect{};
        CompareLayout initialLayout = CompareLayout::TwoVertical;
        std::array<CompareRole, 4> roleOrder{
            CompareRole::Original, CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        std::array<CompareRole, 3> roleMru{
            CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        std::optional<int> explicitActivePane;
        std::vector<std::wstring> candidatePoolPaths;
        std::vector<CompareEntryPartnerSource> partnerSources;
    };

    bool EnterEmptyCompareFromGesture(const D2D1_RECT_F& sourceRect) {
        if (!CanStartBrowseCompare()) return false;
        // Gesture entry keeps the current main image in the left pane and
        // preserves the rightward preview position while matching only
        // same-family partners without absorbing other Qiewer windows.
        CompareEntryRequest request;
        request.autoFill = CompareEntryAutoFillPolicy::GesturePrefixOnly;
        request.directRecallSession = false;
        request.hasEntrySourceRect = true;
        request.entrySourceRect = sourceRect;
        request.initialLayout = CompareLayout::TwoVertical;
        request.roleMru = {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        request.roleOrder = BuildCompareLayoutRoles(CompareLayout::TwoVertical);
        return EnterCompareWorkspace(request);
    }

    bool EnterCompareWorkspace(const CompareEntryRequest& request) {
        const bool enteringCompare = workspaceMode_ != WorkspaceMode::Compare;
        const bool preview2D = CurrentHdrBrowse2D();
        EnsureCompareControls();
        CancelAutoCompareTransfer();
        compareSession_.ClearAllPendingLoadsAndInvalidate();

        const D2D1_RECT_F sourceRect = request.hasEntrySourceRect
            ? request.entrySourceRect : EdgeCompareBrowseDestination();
        const std::wstring originalPath = CurrentSourcePath();
        const std::wstring originalDisplayName = originalPath.empty()
            ? (transientSourceDisplayName_.empty() ? L"原图" : transientSourceDisplayName_)
            : std::filesystem::path(originalPath).filename().wstring();

        ClearComparePanes();
        compareSession_.SetDirectRecallSession(request.directRecallSession);
        SetWorkspaceMode(WorkspaceMode::Compare);
        ActivateModeGuidance();
        compareSession_.ConfigureLayout(request.initialLayout, request.roleMru, request.roleOrder);
        compareSession_.SetSyncOperations(settings_.compareDefaultSync);
        compareSession_.SetFollowNavigation(true);
        compareSession_.SetActivePane(0);

        const std::size_t originalIndex = CompareRoleIndex(CompareRole::Original);
        FileIdentityRecord originalIdentity = originalPath.empty() ? FileIdentityRecord{} :
            (displayedSourceIdentity_.valid && SamePath(displayedSourceIdentityPath_, originalPath)
                ? displayedSourceIdentity_ : CachedFolderIdentity(originalPath));
        if (!originalPath.empty() &&
            originalIdentity.creationTime.dwLowDateTime == 0u &&
            originalIdentity.creationTime.dwHighDateTime == 0u &&
            SamePath(originalPath, currentSourceInfoPath_) &&
            (currentSourceCreationTime_.dwLowDateTime != 0u || currentSourceCreationTime_.dwHighDateTime != 0u)) {
            originalIdentity.creationTime = currentSourceCreationTime_;
            originalIdentity.valid = true;
        }
        const bool deferOriginalToCompareDecode = preview2D || request.decodeOriginalInCompare;
        compareSession_.CommitPaneSource(
            originalIndex,
            deferOriginalToCompareDecode ? nullptr : currentImage_,
            CurrentCompareOriginalSource(originalPath, originalDisplayName),
            originalIdentity);
        if (!originalPath.empty() && currentSourceFileSizeKnown_) {
            compareSession_.SetPaneFileMetadata(
                originalIndex, currentSourceFileSize_, true, originalIdentity);
        }
        if (!request.candidatePoolPaths.empty()) {
            compareSession_.ConfigureCandidatePool(request.candidatePoolPaths);
        } else if (!originalPath.empty()) {
            compareSession_.AppendCandidate(originalPath);
        }
        AutoSyncCompareCandidateStripOnEntry();
        if (!deferOriginalToCompareDecode && !originalPath.empty() && originalIdentity.valid && currentImage_) {
            compareSession_.StoreSessionImage(originalPath, currentImage_, originalIdentity);
        }

        ResetCompareTransforms();
        if (request.decodeOriginalInCompare) {
            previewGestureOverlay_.reset();
            advancedPreviewHost_.LeaveAdvanced();
            imageLoad_.SetForegroundActive(false);
            StartCompareLoadForRole(
                FileImageLoadSource(originalPath), CompareRole::Original, CompareLoadReason::ManualOpen);
        } else if (preview2D) {
            LoadCurrentHdrAsCompareOriginal(originalPath);
        } else {
            EnsureRenderTarget();
            AttachCurrentCompareOriginalPresentation(originalIndex);
            StartCompareEnterVisualAnimation(sourceRect);
        }

        if (request.edgeInitialDropPending) edgeCompareInitialDropPending_ = true;
        if (request.initialPopulatePending) compareSession_.SetInitialPopulatePending(true);
        RefreshCompareLayoutButtonVisuals();

        for (const auto& partner : request.partnerSources) {
            StartCompareLoadForRole(partner.source, partner.role, partner.reason);
        }

        if (request.autoFill == CompareEntryAutoFillPolicy::RecallPrefixOrWindows) {
            const bool restoredDirectPairing = RestoreDirectCompareRecallIfEligible(originalPath);
            const auto prefixCandidate = !restoredDirectPairing
                ? FindPrefixCompareCandidate() : std::optional<std::wstring>{};
            if (restoredDirectPairing) {
                // Exact same image object re-entering Compare: restore the user's
                // previous direct pairing.
            } else if (prefixCandidate) {
                const CompareRole role = CompareRole::Compare1;
                ActivatePrefixCompareRule(originalPath);
                StartCompareLoadForRole(
                    FileImageLoadSource(*prefixCandidate), role, CompareLoadReason::ManualOpen);
                compareSession_.SetActivePane(std::max(0, ComparePaneForRole(role)));
            } else if (!originalPath.empty() &&
                ((folderBrowse_.FolderScanPending() &&
                  folderBrowse_.PendingScanKind() == fasticc::FolderBrowseRuntime::ScanKind::Ordinary &&
                  SamePath(folderBrowse_.PendingFolderPath(), originalPath)) ||
                 (HasCurrentDeferredFolderScan() && SamePath(folderBrowse_.DeferredFolderScanPath(), originalPath)))) {
                // The initial index can still discover a same-family comparison.
                compareSession_.MarkPendingPrefixAfterFolderScan();
            } else {
                BeginAutoCompareFromOtherWindows();
            }
        } else if (request.autoFill == CompareEntryAutoFillPolicy::GesturePrefixOnly) {
            if (!originalPath.empty()) {
                if (!SamePath(rightCompareCandidateSource_, originalPath) ||
                    (!rightCompareCandidatePending_ && !rightCompareCandidateReady_)) {
                    PrepareRightCompareCandidateAsync(originalPath);
                }
                ApplyPreparedRightCompareCandidateIfPossible(originalPath);
            }
        }

        if (request.explicitActivePane) {
            compareSession_.SetActivePane(std::max(0, *request.explicitActivePane));
        } else if (!request.partnerSources.empty()) {
            compareSession_.SetActivePane(std::max(0, ComparePaneForRole(compareSession_.RoleMru()[0])));
        }

        EnsureCompareThumbnailDirectory();
        if (enteringCompare) SetThumbnailSidebarExpanded(true);
        if (ViewportThumbnailBrowserActive()) EnsureThumbnailSearchEdit();
        LayoutThumbnailSearchEdit();
        ScheduleNextCompareNativeWarmup();
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateVisibleComparePanes();
        return true;
    }

    bool EnterExplicitMultiFileCompare(
        const std::vector<std::wstring>& rawPaths,
        bool decodeOriginalInCompare = false,
        std::optional<D2D1_RECT_F> entrySourceRect = std::nullopt) {
        if (rawPaths.size() < 2u || workspaceMode_ != WorkspaceMode::Normal) return false;
        const std::wstring currentPath = FullPath(CurrentSourcePath());
        if (currentPath.empty() || !SamePath(currentPath, FullPath(rawPaths.front()))) return false;
        if (IsPreviewCoreTexturePath(currentPath)) {
            ShowToast(kPreviewCoreTextureCompareReason);
            return false;
        }
        if (!decodeOriginalInCompare && (!currentImage_ || !bitmap_)) return false;

        // Keep a lightweight session candidate pool beyond the four visible panes.
        // Only A/B/C/D decode immediately; spare candidates remain path-only until
        // a visible pane is explicitly excluded.
        std::vector<std::wstring> paths;
        paths.reserve(std::min<std::size_t>(rawPaths.size(), kCompareCandidatePoolMaximumItems));
        bool skippedPreviewCoreTexture = false;
        for (const std::wstring& rawPath : rawPaths) {
            if (paths.size() >= kCompareCandidatePoolMaximumItems) break;
            const std::wstring path = FullPath(rawPath);
            if (path.empty() || BrowseContentKindForPath(path) != BrowseContentKind::Image2D) continue;
            if (!IsCompareRasterPath(path)) {
                skippedPreviewCoreTexture = true;
                continue;
            }
            const bool duplicate = std::any_of(paths.begin(), paths.end(), [&](const std::wstring& existing) {
                return SamePath(existing, path);
            });
            if (!duplicate) paths.push_back(path);
        }
        if (skippedPreviewCoreTexture) {
            ShowToast(kPreviewCoreTextureCompareReason);
        }
        if (paths.size() < 2u || !SamePath(currentPath, paths.front())) {
            ShowToast(L"至少需要 2 张不同图片才能进入对比");
            return false;
        }

        const std::size_t compareCount = std::min<std::size_t>(3u, paths.size() - 1u);
        CompareLayout initialLayout = CompareLayout::TwoVertical;
        std::array<CompareRole, 3> initialMru{CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        if (compareCount >= 3u) {
            initialLayout = CompareLayout::FourGrid;
            initialMru = {CompareRole::Compare3, CompareRole::Compare2, CompareRole::Compare1};
        } else if (compareCount == 2u) {
            initialLayout = CompareLayout::ThreeColumns;
            initialMru = {CompareRole::Compare2, CompareRole::Compare1, CompareRole::Compare3};
        }

        CompareEntryRequest request;
        request.autoFill = CompareEntryAutoFillPolicy::None;
        request.directRecallSession = false;
        request.decodeOriginalInCompare = decodeOriginalInCompare;
        if (entrySourceRect) {
            request.hasEntrySourceRect = true;
            request.entrySourceRect = *entrySourceRect;
        }
        request.initialLayout = initialLayout;
        request.roleOrder = {CompareRole::Original, CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        request.roleMru = initialMru;
        request.candidatePoolPaths = paths;
        request.partnerSources.reserve(compareCount);
        for (std::size_t index = 0u; index < compareCount; ++index) {
            request.partnerSources.push_back({
                static_cast<CompareRole>(index),
                FileImageLoadSource(paths[index + 1u]),
                CompareLoadReason::ManualOpen
            });
        }
        if (!EnterCompareWorkspace(request)) return false;

        const auto startupFamily = fasticc::DescribeCompareFamilyPath(currentPath);
        const bool versionPair = std::any_of(paths.begin() + 1, paths.end(), [&](const std::wstring& candidate) {
            return fasticc::SameCompareFamily(startupFamily, fasticc::DescribeCompareFamilyPath(candidate));
        });
        if (versionPair) ActivatePrefixCompareRule(currentPath);
        return true;
    }

    void CommitEdgeCompareDrop(const std::wstring& selected, EdgeCompareDropZone zone) {
        if (selected.empty() || zone == EdgeCompareDropZone::None || !CanStartBrowseCompare()) return;
        if (!IsCompareRasterPath(selected)) {
            if (IsPreviewCoreTexturePath(selected)) {
                ShowToast(kPreviewCoreTextureCompareReason);
            }
            return;
        }
        StopEdgeComparePreviewAnimation();
        edgeCompareDragTracking_ = false;
        edgeComparePreviewZone_ = EdgeCompareDropZone::None;
        edgeReplaceDropPreviewActive_ = false;

        const CompareLayout edgeLayout = (zone == EdgeCompareDropZone::Left || zone == EdgeCompareDropZone::Right)
            ? CompareLayout::TwoVertical : CompareLayout::TwoHorizontal;
        const bool comparisonFirst = zone == EdgeCompareDropZone::Left || zone == EdgeCompareDropZone::Top;
        const std::array<CompareRole, 4> edgeOrder = comparisonFirst
            ? std::array<CompareRole, 4>{CompareRole::Compare1, CompareRole::Original, CompareRole::Compare2, CompareRole::Compare3}
            : std::array<CompareRole, 4>{CompareRole::Original, CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};

        CompareEntryRequest request;
        request.autoFill = CompareEntryAutoFillPolicy::None;
        request.directRecallSession = false;
        request.edgeInitialDropPending = true;
        request.initialPopulatePending = true;
        request.initialLayout = edgeLayout;
        request.roleMru = {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        request.roleOrder = edgeOrder;
        request.explicitActivePane = comparisonFirst ? 0 : 1;
        request.partnerSources.push_back({
            CompareRole::Compare1,
            FileImageLoadSource(FullPath(selected)),
            CompareLoadReason::Drop
        });
        EnterCompareWorkspace(request);
    }

    bool CommitCompareEdgeExpandDrop(const std::wstring& selected, const CompareDropTarget& target) {
        if (workspaceMode_ != WorkspaceMode::Compare || autoCompareTransferActive_ ||
            selected.empty() || target.kind != CompareDropTargetKind::ExpandEdge) {
            return false;
        }
        if (!IsCompareRasterPath(selected)) {
            if (IsPreviewCoreTexturePath(selected)) {
                ShowToast(kPreviewCoreTextureCompareReason);
            }
            return false;
        }
        if (BrowseContentKindForPath(selected) != BrowseContentKind::Image2D) {
            ShowToast(L"对比仅支持 2D 图片");
            return false;
        }
        const int oldCount = ComparePaneCount();
        if (oldCount < 1 || oldCount > 3 || target.insertSlot < 0 || target.insertSlot > oldCount) {
            return false;
        }
        const int availableSlot = AvailableCompareExpansionSlot();
        if (availableSlot < 0) return false;
        const std::array<CompareRole, 4> oldOrder = compareSession_.RoleOrder();
        const CompareRole incomingRole = oldOrder[static_cast<std::size_t>(availableSlot)];
        std::array<CompareRole, 4> nextOrder = oldOrder;
        std::rotate(nextOrder.begin() + oldCount, nextOrder.begin() + availableSlot,
            nextOrder.begin() + availableSlot + 1);
        for (int slot = 0, src = 0; slot <= oldCount; ++slot) {
            if (slot == target.insertSlot) {
                nextOrder[static_cast<std::size_t>(slot)] = incomingRole;
            } else {
                nextOrder[static_cast<std::size_t>(slot)] = oldOrder[static_cast<std::size_t>(src++)];
            }
        }

        StopEdgeComparePreviewAnimation();
        edgeCompareDragTracking_ = false;
        edgeComparePreviewZone_ = EdgeCompareDropZone::None;
        edgeReplaceDropPreviewActive_ = false;

        CancelCompareSmoothZoom(false);
        CancelCompareDetailUpgradesForInteraction();
        DemoteCompareDetailToInteractiveProxiesForGesture();
        PauseSpeculativePrefetchForViewportInteraction();
        ArmViewportInteractionSettle(140u);

        const std::size_t incomingIndex = CompareRoleIndex(incomingRole);
        if (compareNativeUpload_ && compareNativeUpload_->roleIndex == incomingIndex) {
            CancelCompareNativeUpload();
            compareSession_.ClearReadyNativeImage(incomingIndex);
        }
        CancelCompareDetailUpgradeIo(incomingIndex);
        ReleaseComparePanePresentation(incomingIndex);
        SafeRelease(compareSession_.InteractiveProxyBitmap()[incomingIndex]);
        compareSession_.ClearInteractiveProxyImage(incomingIndex);
        compareSession_.ClearPaneBusinessState(incomingIndex);
        compareSession_.ResetPaneView(incomingIndex);
        compareThumbnailBrowserStates_[incomingIndex].visible = false;
        compareThumbnailBrowserStates_[incomingIndex].closing = false;

        compareCurtainActive_ = false;
        compareCurtainDragging_ = false;
        compareSession_.ApplyLayout(target.targetLayout, nextOrder);
        TouchCompareRoleMru(incomingRole);
        compareSession_.SetActivePane(target.insertSlot);
        if (compareSession_.SyncOperations()) {
            const auto visible = CompareVisibleStorageIndices();
            const std::size_t preferredPeer = visible.second > 0u && visible.first[0] != incomingIndex
                ? visible.first[0]
                : (visible.second > 1u ? visible.first[1] : incomingIndex);
            compareSession_.SyncPaneViewFromPeer(
                incomingIndex, visible.first, visible.second, preferredPeer);
        }

        const std::wstring fullSelected = FullPath(selected);
        if (!RequestReplaceCompareRole(incomingRole, FileImageLoadSource(fullSelected), CompareLoadReason::Drop)) {
            RefreshCompareLayoutButtonVisuals();
            UpdateToolbarState();
            LayoutToolbarButtons();
            UpdateTitle();
            InvalidateVisibleComparePanes();
            return false;
        }
        BeginEdgeCompareIncomingFade(incomingRole);

        RefreshCompareLayoutButtonVisuals();
        UpdateToolbarState();
        LayoutToolbarButtons();
        UpdateTitle();
        if (ViewportThumbnailBrowserActive()) EnsureThumbnailSearchEdit();
        LayoutThumbnailSearchEdit();
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            MaybeUpgradeComparePane(pane);
        }
        RefreshCompareInspectionStateAfterMutation();
        InvalidateVisibleComparePanes();
        if (CompareCandidateStripVisible() && !compareCandidateStripCollapsed_) {
            InvalidateCompareCandidateStripVisuals();
        }
        return true;
    }

    void HandleDroppedImagePath(
        const std::wstring& selected, POINT point, bool hasClientPoint, UINT count) {
        if (selected.empty()) return;
        // Explicitly opening across the standalone-viewer boundary is never a
        // replacement of the current workspace. Launch the requested file in a
        // fresh Qiewer process before Compare/Crop/OCR/etc. can reject the drop.
        if (IsCollageMode()) {
            AddCollageFiles({selected});
            return;
        }
        if (ShouldOpenPathInNewWindow(selected)) {
            OpenPath(selected);
            if (count > 1u) ShowToast(L"已在新窗口打开拖入的第一个文件");
            return;
        }
        const bool comparisonDrop = IsCompareVisualMode() && workspaceMode_ == WorkspaceMode::Compare;
        if (comparisonDrop) {
            if (BrowseContentKindForPath(selected) != BrowseContentKind::Image2D) {
                ShowToast(L"对比仅支持 2D 图片");
                return;
            }
            const bool allowEdgeExpand = !suppressCompareEdgeExpandOnDrop_ && count <= 1u;
            const CompareDropTarget target = hasClientPoint
                ? ResolveCompareDropTarget(point, allowEdgeExpand)
                : CompareDropTarget{};
            if (target.kind == CompareDropTargetKind::CandidateStrip) {
                AddPathToCompareCandidateStrip(selected);
            } else if (target.kind == CompareDropTargetKind::ExpandEdge) {
                CommitCompareEdgeExpandDrop(selected, target);
            } else if (target.kind == CompareDropTargetKind::ReplacePane && target.replacePane >= 0) {
                StartCompareLoad(selected, target.replacePane, CompareLoadReason::Drop);
            } else {
                ShowToast(L"请把图片拖到要替换的对比窗格上");
            }
            return;
        }
        if (workspaceMode_ == WorkspaceMode::Normal) {
            const bool canEdgeCompare = CanStartBrowseCompare() &&
                !fasticc::IsPdfDocumentPath(selected) &&
                qiewer::integration::DecideBrowseRoute(selected, false).route != qiewer::integration::BrowseRoute::ModelPlaceholder;
            const EdgeCompareDropZone zone = (hasClientPoint && canEdgeCompare)
                ? EdgeCompareZoneAtPoint(point) : EdgeCompareDropZone::None;
            if (zone != EdgeCompareDropZone::None && canEdgeCompare) {
                CommitEdgeCompareDrop(selected, zone);
                return;
            }
            // Same-viewer 2D drops may replace the current normal source here.
            // Standalone PDF/3D boundary opens were already diverted to a fresh
            // Qiewer window at the top of this handler.
            OpenPath(selected);
            if (count > 1u) ShowToast(L"已打开拖入的第一张图片");
            return;
        }
        ShowToast(L"请先完成或退出当前模式，再打开拖入的图片");
    }

    void HandleDroppedImagePaths(const std::vector<std::wstring>& paths, POINT point, bool hasPoint, UINT count) {
        if (paths.empty()) {
            ShowToast(L"未接纳拖入文件：没有支持的文件（目录不递归导入）。");
            return;
        }
        if (IsCollageMode()) {
            AddCollageFiles(paths);
            return;
        }
        if (IsCompareVisualMode() && workspaceMode_ == WorkspaceMode::Compare &&
            hasPoint && CompareCandidateStripContainsPoint(point.x, point.y)) {
            if (autoCompareTransferActive_) {
                ShowToast(L"正在接入其他 Qiewer 窗口，请稍候");
                return;
            }
            bool anyAdded = false;
            bool anyRejected = false;
            for (const auto& candidatePath : paths) {
                if (!ShouldOpenPathInNewWindow(candidatePath) &&
                    IsCompareRasterPath(candidatePath) &&
                    BrowseContentKindForPath(candidatePath) == BrowseContentKind::Image2D) {
                    compareSession_.RestoreOrAppendCandidate(candidatePath);
                    anyAdded = true;
                } else {
                    anyRejected = true;
                }
            }
            if (anyAdded) {
                compareCandidateStripCollapsed_ = false;
                compareCandidateStripOpen_ = true;
                QueueCompareCandidateStripPrefetch();
                UpdateToolbarState();
                LayoutToolbarButtons();
                InvalidateImageViewportOnly();
                ShowToast(anyRejected ? L"已将支持的图片加入对比临时区" : L"已加入对比临时区");
            } else {
                ShowToast(L"对比仅支持 2D 图片");
            }
            return;
        }
        if (count <= 1u) { HandleDroppedImagePath(paths.front(), point, hasPoint, count); return; }
        if (workspaceMode_ == WorkspaceMode::Normal) {
            std::vector<std::wstring> droppedComparePaths;
            bool sawSameWindow2D = false;
            bool skippedPreviewCoreTexture = false;
            droppedComparePaths.reserve(paths.size());
            for (const auto& rawPath : paths) {
                const std::wstring full = FullPath(rawPath);
                if (full.empty() || ShouldOpenPathInNewWindow(full) ||
                    BrowseContentKindForPath(full) != BrowseContentKind::Image2D) {
                    continue;
                }
                sawSameWindow2D = true;
                if (!IsCompareRasterPath(full)) {
                    skippedPreviewCoreTexture = true;
                    continue;
                }
                const DWORD attrs = GetFileAttributesW(full.c_str());
                if (attrs == INVALID_FILE_ATTRIBUTES || (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0u) {
                    continue;
                }
                const bool duplicate = std::any_of(droppedComparePaths.begin(), droppedComparePaths.end(),
                    [&](const std::wstring& existing) { return SamePath(existing, full); });
                if (!duplicate) droppedComparePaths.push_back(full);
            }
            if (sawSameWindow2D) {
                std::wstring reason;
                if (!CanReplaceCurrentSource(&reason)) { if (!reason.empty()) ShowToast(reason); return; }
                const std::wstring currentPath = FullPath(CurrentSourcePath());
                if (!currentPath.empty()) {
                    if (IsPreviewCoreTexturePath(currentPath)) {
                        ShowToast(kPreviewCoreTextureCompareReason);
                        return;
                    }
                    if (!CanStartBrowseCompare()) {
                        ShowToast(imageLoad_.IsForegroundActive() ? L"图片仍在加载，请稍候" : L"当前状态暂不允许进入对比");
                        return;
                    }
                    std::vector<std::wstring> comparePaths;
                    comparePaths.reserve(std::min<std::size_t>(1u + droppedComparePaths.size(), kCompareCandidatePoolMaximumItems));
                    comparePaths.push_back(currentPath);
                    bool truncated = false;
                    for (const auto& candidate : droppedComparePaths) {
                        if (SamePath(candidate, currentPath)) continue;
                        if (comparePaths.size() >= kCompareCandidatePoolMaximumItems) {
                            truncated = true;
                            break;
                        }
                        comparePaths.push_back(candidate);
                    }
                    if (comparePaths.size() >= 2u) {
                        CloseModeGuidancePopup();
                        CancelEditWorkspacePreparation();
                        if (normalThumbnailBrowserState_.visible) {
                            normalThumbnailBrowserState_.visible = false;
                            normalThumbnailBrowserState_.closing = false;
                            CloseThumbnailPopupPanels(false);
                            HideThumbnailSearchEdit();
                        }
                        if (EnterExplicitMultiFileCompare(comparePaths, CurrentHdrBrowse2D(), DestinationRect())) {
                            if (truncated) {
                                ShowToast(L"已按前 " + std::to_wstring(kCompareCandidatePoolMaximumItems) + L" 张图片进入对比模式");
                            } else if (skippedPreviewCoreTexture) {
                                ShowToast(kPreviewCoreTextureCompareReason);
                            }
                        }
                        return;
                    }
                    ShowToast(skippedPreviewCoreTexture ? kPreviewCoreTextureCompareReason : L"至少需要 2 张不同图片才能进入对比");
                    return;
                }
                if (!CurrentFileUsesStandaloneViewer()) {
                    if (droppedComparePaths.size() >= 2u) {
                        const bool truncated = droppedComparePaths.size() > kCompareCandidatePoolMaximumItems;
                        if (truncated) droppedComparePaths.resize(kCompareCandidatePoolMaximumItems);
                        CloseModeGuidancePopup();
                        CancelEditWorkspacePreparation();
                        startupCompareStarted_ = false;
                        SetStartupComparePaths(droppedComparePaths);
                        OpenPath(droppedComparePaths.front());
                        if (truncated) {
                            ShowToast(L"已按前 " + std::to_wstring(kCompareCandidatePoolMaximumItems) + L" 张图片进入对比模式");
                        } else if (skippedPreviewCoreTexture) {
                            ShowToast(kPreviewCoreTextureCompareReason);
                        }
                        return;
                    }
                    if (droppedComparePaths.size() == 1u) {
                        HandleDroppedImagePath(droppedComparePaths.front(), point, hasPoint, 1u);
                        if (skippedPreviewCoreTexture) ShowToast(kPreviewCoreTextureCompareReason);
                        return;
                    }
                    if (skippedPreviewCoreTexture) {
                        ShowToast(kPreviewCoreTextureCompareReason);
                        return;
                    }
                }
            }
        }
        // Preserve the established standalone and Compare admission boundaries.
        // Extra inputs are reported explicitly; no other pane/window is replaced.
        const bool previousSuppressEdgeExpand = suppressCompareEdgeExpandOnDrop_;
        suppressCompareEdgeExpandOnDrop_ = count > 1u;
        HandleDroppedImagePath(paths.front(), point, hasPoint, 1u);
        suppressCompareEdgeExpandOnDrop_ = previousSuppressEdgeExpand;
        ShowToast(L"本次仅向落点提交首个文件；其余 " + std::to_wstring(count - 1u) +
            L" 项未打开。对比请逐栏拖入；独立文档/3D 请逐项打开。", fasticc::UiToastKind::WarningOrError);
    }

    HRESULT HandleOleDragEnter(
        IDataObject* dataObject, DWORD, POINTL point, DWORD* effect) {
        edgeOleDropPath_.clear();
        edgeOleDropFileCount_ = 0u;
        ExtractFirstDroppedImagePath(dataObject, edgeOleDropPath_, &edgeOleDropFileCount_);
        edgeCompareDragTracking_ = !edgeOleDropPath_.empty();
        return HandleOleDragOver(0u, point, effect);
    }

    HRESULT HandleOleDragOver(DWORD, POINTL point, DWORD* effect) {
        if (!effect) return E_POINTER;
        *effect = DROPEFFECT_NONE;
        if (edgeOleDropPath_.empty()) return S_OK;
        POINT clientPoint{point.x, point.y};
        ScreenToClient(hwnd_, &clientPoint);
        if (IsCollageMode()) {
            SetEdgeReplaceDropPreview(false);
            if (edgeComparePreviewZone_ != EdgeCompareDropZone::None || edgeComparePreviewAnimating_) {
                SetEdgeComparePreviewZone(EdgeCompareDropZone::None);
            }
            if (IsCompareRasterPath(edgeOleDropPath_) && !collageExporting_) {
                *effect = DROPEFFECT_COPY;
            }
            return S_OK;
        }
        if (ShouldOpenPathInNewWindow(edgeOleDropPath_)) {
            SetEdgeReplaceDropPreview(false);
            if (edgeComparePreviewZone_ != EdgeCompareDropZone::None || edgeComparePreviewAnimating_) {
                SetEdgeComparePreviewZone(EdgeCompareDropZone::None);
            }
            *effect = DROPEFFECT_COPY;
            return S_OK;
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            SetEdgeReplaceDropPreview(false);
            if (edgeComparePreviewZone_ != EdgeCompareDropZone::None || edgeComparePreviewAnimating_) {
                SetEdgeComparePreviewZone(EdgeCompareDropZone::None);
            }
            const bool validCompareFile = IsCompareRasterPath(edgeOleDropPath_) && !autoCompareTransferActive_;
            const CompareDropTarget target = validCompareFile
                ? ResolveCompareDropTarget(clientPoint, edgeOleDropFileCount_ <= 1u)
                : CompareDropTarget{};
            SetCompareDropPreviewTarget(target);
            if (compareDropPreviewAnimating_) {
                AdvanceCompareDropPreviewAnimation();
                RefreshUiFeedbackTicker();
            }
            if (target.kind != CompareDropTargetKind::None) {
                *effect = DROPEFFECT_COPY;
            }
            return S_OK;
        }
        if (workspaceMode_ != WorkspaceMode::Normal) {
            SetEdgeReplaceDropPreview(false);
            return S_OK;
        }

        if (edgeOleDropFileCount_ > 1u) {
            SetEdgeReplaceDropPreview(false);
            if (edgeComparePreviewZone_ != EdgeCompareDropZone::None || edgeComparePreviewAnimating_) {
                SetEdgeComparePreviewZone(EdgeCompareDropZone::None);
            }
            std::wstring reason;
            if (CanReplaceCurrentSource(&reason) && (CanStartBrowseCompare() || CurrentSourcePath().empty())) {
                *effect = DROPEFFECT_COPY;
            }
            return S_OK;
        }

        const bool canEdgeCompare = CanStartBrowseCompare() &&
            IsCompareRasterPath(edgeOleDropPath_) &&
            !fasticc::IsPdfDocumentPath(edgeOleDropPath_) &&
            qiewer::integration::DecideBrowseRoute(edgeOleDropPath_, false).route != qiewer::integration::BrowseRoute::ModelPlaceholder;
        const EdgeCompareDropZone zone = canEdgeCompare ? EdgeCompareZoneAtPoint(clientPoint) : EdgeCompareDropZone::None;
        if (zone != edgeComparePreviewZone_) SetEdgeComparePreviewZone(zone);
        else if (edgeComparePreviewAnimating_) {
            AdvanceEdgeCompareAnimations();
            RefreshUiFeedbackTicker();
        }
        if (zone != EdgeCompareDropZone::None) {
            SetEdgeReplaceDropPreview(false);
            *effect = DROPEFFECT_COPY;
            return S_OK;
        }
        std::wstring reason;
        const bool canReplace = CanReplaceCurrentSource(&reason);
        SetEdgeReplaceDropPreview(canReplace);
        if (canReplace) *effect = DROPEFFECT_COPY;
        return S_OK;
    }

    HRESULT HandleOleDragLeave() {
        edgeCompareDragTracking_ = false;
        edgeOleDropPath_.clear();
        edgeOleDropFileCount_ = 0u;
        SetEdgeReplaceDropPreview(false);
        SetCompareDropPreviewTarget({});
        if (edgeComparePreviewZone_ != EdgeCompareDropZone::None || edgeComparePreviewAnimating_) {
            SetEdgeComparePreviewZone(EdgeCompareDropZone::None);
        }
        return S_OK;
    }

    HRESULT HandleOleDrop(
        IDataObject* dataObject, DWORD, POINTL point, DWORD* effect) {
        if (!effect) return E_POINTER;
        std::wstring selected;
        std::vector<std::wstring> orderedPaths;
        UINT count = 0u;
        ExtractFirstDroppedImagePath(dataObject, selected, &count, &orderedPaths);
        POINT clientPoint{point.x, point.y};
        ScreenToClient(hwnd_, &clientPoint);
        const bool openInNewWindow = !selected.empty() && ShouldOpenPathInNewWindow(selected);
        bool accepted = !selected.empty();
        bool compareTextureRejected = false;
        if (accepted && IsCollageMode()) {
            accepted = IsCompareRasterPath(selected) && !collageExporting_;
        } else if (accepted && !openInNewWindow) {
            if (workspaceMode_ == WorkspaceMode::Compare) {
                const CompareDropTarget target = ResolveCompareDropTarget(clientPoint, count <= 1u);
                const bool validDropSpot = target.kind != CompareDropTargetKind::None;
                compareTextureRejected = IsPreviewCoreTexturePath(selected) &&
                    validDropSpot && !autoCompareTransferActive_;
                accepted = IsCompareRasterPath(selected) &&
                    validDropSpot &&
                    !autoCompareTransferActive_;
            } else if (workspaceMode_ == WorkspaceMode::Normal) {
                if (count > 1u) {
                    const bool hasCompareRaster = std::any_of(orderedPaths.begin(), orderedPaths.end(), [&](const std::wstring& path) {
                        return !ShouldOpenPathInNewWindow(path) &&
                            BrowseContentKindForPath(path) == BrowseContentKind::Image2D &&
                            IsCompareRasterPath(path);
                    });
                    const bool hasPreviewCoreTexture = std::any_of(orderedPaths.begin(), orderedPaths.end(), [&](const std::wstring& path) {
                        return IsPreviewCoreTexturePath(path);
                    });
                    if (hasCompareRaster) {
                        std::wstring reason;
                        accepted = CanReplaceCurrentSource(&reason) &&
                            (!CurrentSourcePath().empty() ? CanStartBrowseCompare() : !CurrentFileUsesStandaloneViewer());
                    } else if (hasPreviewCoreTexture) {
                        compareTextureRejected = true;
                        accepted = false;
                    } else {
                        std::wstring reason;
                        accepted = CanReplaceCurrentSource(&reason);
                    }
                } else {
                    const EdgeCompareDropZone zone = EdgeCompareZoneAtPoint(clientPoint);
                    if (zone != EdgeCompareDropZone::None) {
                        compareTextureRejected = IsPreviewCoreTexturePath(selected);
                        accepted = IsCompareRasterPath(selected) && CanStartBrowseCompare();
                    } else {
                        std::wstring reason;
                        accepted = CanReplaceCurrentSource(&reason);
                    }
                }
            } else {
                accepted = false;
            }
        }
        edgeCompareDragTracking_ = false;
        edgeOleDropPath_.clear();
        edgeOleDropFileCount_ = 0u;
        edgeComparePreviewZone_ = EdgeCompareDropZone::None;
        edgeReplaceDropPreviewActive_ = false;
        StopEdgeComparePreviewAnimation();
        if (!accepted) {
            *effect = DROPEFFECT_NONE;
            if (selected.empty() && count) ShowToast(L"未接纳拖入文件：没有支持的文件（目录不递归导入）。");
            else if (compareTextureRejected) {
                ShowToast(kPreviewCoreTextureCompareReason);
            }
            InvalidateImageViewportOnly();
            return S_OK;
        }
        HandleDroppedImagePaths(orderedPaths, clientPoint, true, count);
        *effect = DROPEFFECT_COPY;
        PostMessageW(hwnd_, kMessageActivateAfterExternalDrop, 0, 0);
        return S_OK;
    }

    void HandleDropFiles(HDROP drop) {
        if (!drop) return;
        POINT dropPoint{};
        const bool hasClientDropPoint = DragQueryPoint(drop, &dropPoint) != FALSE;
        const UINT count = DragQueryFileW(drop, 0xFFFFFFFFu, nullptr, 0);
        const auto paths = ExtractDroppedImagePaths(drop);
        DragFinish(drop);
        HandleDroppedImagePaths(paths, dropPoint, hasClientDropPoint, count);
        if (!paths.empty()) {
            PostMessageW(hwnd_, kMessageActivateAfterExternalDrop, 0, 0);
        }
    }

    bool DrawToolbarGlyph(HDC dc, UINT id, const RECT& input, COLORREF color, bool /*pressed*/) {
        NavigationUiTrace uiTrace(L"DrawToolbarGlyph", navigationActiveSerial_, imageLoad_.CurrentGeneration(), WM_DRAWITEM, id);
        using qiewer::lucide::Icon;
        Icon icon{};
        switch (id) {
            case kButtonSettings: icon = Icon::Settings; break;
            case kButtonModeGuidanceHelp: icon = Icon::CircleQuestionMark; break;
            case kButtonSequence: icon = Icon::Video; break;
            case kButtonAdvancedPreview: icon = Icon::Box; break;
            case kButtonOpen: icon = Icon::FolderOpen; break;
            case kButtonPreviewExit: icon = Icon::LogOut; break;
            case kButtonPreviewOpen: icon = Icon::FolderOpen; break;
            case kButtonPreviewFit: icon = Icon::Maximize; break;
            case kButtonPreviewReset: icon = Icon::RotateCcw; break;
            case kButtonPreviewEnvironment: icon = Icon::SunHorizon; break;
            case kButtonPreviewWireframe: icon = Icon::WireframeCube; break;
            case kButtonPreviewXRay: icon = Icon::XrayBoxes; break;
            case kButtonPreviewMaterial: icon = Icon::MaterialBall; break;
            case kButtonPreviewToggle360: icon = Icon::Orbit; break;
            case kButtonPreviewSphere: icon = Icon::Globe; break;
            case kButtonPreviewPlane: icon = Icon::PlaneQuad; break;
            case kButtonPreviewCube: icon = Icon::Box; break;
            case kButtonPreviewCylinder: icon = Icon::Cylinder; break;
            case kButtonPreviewPbrControls: icon = Icon::SlidersHorizontal; break;
            case kButtonThumbnailList: icon = Icon::GalleryHorizontalEnd; break;
            case kCompareLayoutSingleFlip: icon = Icon::Copy; break;
            case kCompareLayoutTwoVertical: icon = Icon::Columns2; break;
            case kCompareLayoutTwoHorizontal: icon = Icon::Rows2; break;
            case kCompareLayoutThreeColumns: icon = Icon::Columns3; break;
            case kCompareLayoutFourGrid: icon = Icon::Grid2x2; break;
            case kButtonCompareCandidateStrip: icon = Icon::Images; break;
            case kButtonSave: icon = Icon::Save; break;
            case kButtonOperations: icon = Icon::TableOfContents; break;
            case kButtonAutoOptimize: icon = Icon::SquarePen; break;
            case kButtonPrevious: icon = Icon::ChevronLeft; break;
            case kButtonNext: icon = Icon::ChevronRight; break;
            case kPdfPreviousPage: icon = Icon::ChevronLeft; break;
            case kPdfNextPage: icon = Icon::ChevronRight; break;
            case kPdfZoomRatio: icon = Icon::Search; break;
            case kPdfSpread: icon = Icon::Columns2; break;
            case kPdfSearch: icon = Icon::FileSearch; break;
            case kPdfOcr: icon = Icon::ScanText; break;
            case kPdfExport: icon = Icon::Images; break;
            case kPdfSelectAll: icon = Icon::ListChecks; break;
            case kPdfSelectNone: icon = Icon::ListX; break;
            case kPdfSelectInvert: icon = Icon::ArrowLeftRight; break;
            case kPdfSelectionCancel: icon = Icon::X; break;
            case kPdfExportAll: icon = Icon::Download; break;
            case kPdfExportCustom: icon = Icon::FileDown; break;
            case kPdfSendPhotoshop: icon = Icon::FolderUp; break;
            case kPdfSelectionSend: icon = Icon::FileUp; break;
            case kPdfSearchGo: icon = Icon::Search; break;
            case kPdfSearchClose: icon = Icon::X; break;
            case kButtonRotateLeft: icon = Icon::RotateCcw; break;
            case kButtonRotateRight: icon = Icon::RotateCw; break;
            case kButtonSequencePlay: icon = sequenceSession_.Playing() ? Icon::Pause : Icon::Play; break;
            case kButtonSequenceLoop: icon = Icon::Repeat; break;
            case kButtonCropAspectMenu: icon = Icon::ChevronDown; break;
            case kButtonCropAspectLock: icon = CropAspectIsLocked() ? Icon::LockKeyhole : Icon::LockKeyholeOpen; break;
            case kButtonTransformUnit:
            case kButtonTransformPreset: icon = Icon::ChevronDown; break;
            case kButtonTransformSwapOrientation: icon = Icon::ArrowLeftRight; break;
            case kButtonTransformResizeLock: icon = editorTransformResizeLocked_ ? Icon::LockKeyhole : Icon::LockKeyholeOpen; break;
            case kButtonRedactFill: icon = Icon::ChevronDown; break;
            case kButtonRedactBrush: icon = Icon::Paintbrush; break;
            case kButtonRedactRect: icon = Icon::Square; break;
            case kButtonRedactLasso: icon = Icon::LassoSelect; break;
            case kEditorAnnotationEraser: icon = Icon::Eraser; break;
            case kButtonCompareExit: icon = Icon::LogOut; break;
            case kButtonChromaParameters: icon = Icon::SlidersHorizontal; break;
            default: return false;
        }
        int targetDip = 22;
        if (icon == Icon::Settings) {
            targetDip = 23;
        } else if (icon == Icon::ChevronLeft || icon == Icon::ChevronRight || icon == Icon::ChevronDown) {
            targetDip = 21;
        }
        const int extent = std::min<int>({Ui(targetDip), input.right - input.left, input.bottom - input.top});
        const int left = (input.left + input.right - extent) / 2;
        const int top = (input.top + input.bottom - extent) / 2;
        const RECT glyph{left, top, left + extent, top + extent};
        std::optional<fasticc::ScopedPerformanceStage> iconTiming;
        if (UiResourceProfilingEnabled()) iconTiming.emplace(fasticc::PerformanceStage::UiLucide);
        const COLORREF iconColor = qiewer::editorshell::ResolveIconColor(color);
        if (FullEditorVisible() && id == kButtonModeGuidanceHelp) {
            constexpr float kEditRailStrokeWidth = qiewer::lucide::kDefaultStrokeWidth;
            if (!lucideGlyphCache_.Draw(dc, glyph, icon, iconColor, kEditRailStrokeWidth)) {
                qiewer::lucide::Draw(dc, glyph, icon, iconColor, kEditRailStrokeWidth);
            }
        } else if (!lucideGlyphCache_.Draw(dc, glyph, icon, iconColor)) {
            qiewer::lucide::Draw(dc, glyph, icon, iconColor);
        }
        return true;
    }

    void ReleaseOwnerButtonPresentationCaches() noexcept {
        lucideGlyphCache_.Clear();
        roundRectSurfaceCache_.Clear();
        if (ownerButtonScratchBitmap_) {
            DeleteObject(ownerButtonScratchBitmap_);
            ownerButtonScratchBitmap_ = nullptr;
            ownerButtonScratchWidth_ = 0;
            ownerButtonScratchHeight_ = 0;
        }
        if (ownerButtonScratchDc_) {
            DeleteDC(ownerButtonScratchDc_);
            ownerButtonScratchDc_ = nullptr;
        }
    }

    bool DrawOwnerButtonFrame(DRAWITEMSTRUCT* item) {
        if (!item || !item->hDC || item->CtlType != ODT_BUTTON) return DrawOwnerButton(item);
        const RECT rect = item->rcItem;
        const int width = rect.right - rect.left;
        const int height = rect.bottom - rect.top;
        if (width <= 0 || height <= 0) return false;

        constexpr int kMaxReusableScratchWidth = 2048;
        constexpr int kMaxReusableScratchHeight = 512;
        if (width <= kMaxReusableScratchWidth && height <= kMaxReusableScratchHeight) {
            if (!ownerButtonScratchDc_) {
                ownerButtonScratchDc_ = CreateCompatibleDC(item->hDC);
            }
            if (ownerButtonScratchDc_ &&
                (!ownerButtonScratchBitmap_ ||
                 width > ownerButtonScratchWidth_ ||
                 height > ownerButtonScratchHeight_)) {
                const int newW = std::max(width, ownerButtonScratchWidth_);
                const int newH = std::max(height, ownerButtonScratchHeight_);
                HBITMAP grown = CreateCompatibleBitmap(item->hDC, newW, newH);
                if (grown) {
                    if (ownerButtonScratchBitmap_) DeleteObject(ownerButtonScratchBitmap_);
                    ownerButtonScratchBitmap_ = grown;
                    ownerButtonScratchWidth_ = newW;
                    ownerButtonScratchHeight_ = newH;
                }
            }
            if (ownerButtonScratchDc_ && ownerButtonScratchBitmap_ &&
                width <= ownerButtonScratchWidth_ && height <= ownerButtonScratchHeight_) {
                HGDIOBJ previous = SelectObject(ownerButtonScratchDc_, ownerButtonScratchBitmap_);
                if (previous && previous != HGDI_ERROR &&
                    BitBlt(ownerButtonScratchDc_, 0, 0, width, height, item->hDC, rect.left, rect.top, SRCCOPY)) {
                    DRAWITEMSTRUCT frame = *item;
                    frame.hDC = ownerButtonScratchDc_;
                    frame.rcItem = RECT{0, 0, width, height};
                    const bool painted = DrawOwnerButton(&frame);
                    const bool copied = !painted ||
                        BitBlt(item->hDC, rect.left, rect.top, width, height, ownerButtonScratchDc_, 0, 0, SRCCOPY);
                    SelectObject(ownerButtonScratchDc_, previous);
                    return copied ? painted : DrawOwnerButton(item);
                }
                if (previous && previous != HGDI_ERROR) SelectObject(ownerButtonScratchDc_, previous);
            }
        }

        HDC memory = CreateCompatibleDC(item->hDC);
        HBITMAP bitmap = memory ? CreateCompatibleBitmap(item->hDC, width, height) : nullptr;
        if (!bitmap) {
            if (memory) DeleteDC(memory);
            return DrawOwnerButton(item);
        }

        HGDIOBJ previous = SelectObject(memory, bitmap);
        if (!previous || previous == HGDI_ERROR ||
            !BitBlt(memory, 0, 0, width, height, item->hDC, rect.left, rect.top, SRCCOPY)) {
            if (previous && previous != HGDI_ERROR) SelectObject(memory, previous);
            DeleteObject(bitmap);
            DeleteDC(memory);
            return DrawOwnerButton(item);
        }
        DRAWITEMSTRUCT frame = *item;
        frame.hDC = memory;
        frame.rcItem = RECT{0, 0, width, height};
        const bool painted = DrawOwnerButton(&frame);
        const bool copied = !painted ||
            BitBlt(item->hDC, rect.left, rect.top, width, height, memory, 0, 0, SRCCOPY);
        SelectObject(memory, previous);
        DeleteObject(bitmap);
        DeleteDC(memory);
        return copied ? painted : DrawOwnerButton(item);
    }

    bool DrawOwnerButton(DRAWITEMSTRUCT* item) {
        if (!item || !item->hDC) return false;
        const UINT id = item->CtlID;
        const bool known = id == kButtonModeGuidanceHelp || id == kButtonOpen || id == kButtonSave || id == kButtonAdvancedPreview ||
            id == kButtonPreviewExit || id == kButtonPreviewOpen ||
            id == kButtonPreviewFit || id == kButtonPreviewReset || id == kButtonPreviewEnvironment || id == kButtonPreviewWireframe || id == kButtonPreviewXRay || id == kButtonPreviewMaterial ||
            id == kButtonPreviewToggle360 || id == kButtonPreviewSphere || id == kButtonPreviewPlane || id == kButtonPreviewCube || id == kButtonPreviewCylinder || id == kButtonPreviewPbrControls ||
            id == kButtonAutoOptimize || id == kButtonPrevious || id == kButtonNext ||
            id == kButtonRotateLeft || id == kButtonRotateRight ||
            id == kButtonSequence || id == kButtonSequencePlay || id == kButtonSequenceLoop || id == kButtonSettings ||
            id == kButtonThumbnailList ||
            id == kButtonChromaExit || id == kButtonChromaFinish || id == kButtonChromaCancelSample || id == kButtonChromaApplySample || id == kButtonChromaGlobal ||
            id == kButtonChromaLocal || id == kButtonChromaAdd || id == kButtonChromaSubtract || id == kButtonChromaParameters ||
            id == kButtonChromaToleranceScrub || id == kButtonChromaConnectivityScrub ||
            id == kButtonChromaSwatch || id == kButtonChromaBackgroundTransparent || id == kButtonChromaBackgroundColor ||
            id == kButtonOperations || id == kButtonCompareExit || id == kButtonCompareSync || id == kButtonCompareFollow ||
            id == kButtonCompareCandidateStrip ||
            id == kCompareLayoutSingleFlip || id == kCompareLayoutTwoVertical || id == kCompareLayoutTwoHorizontal ||
            id == kCompareLayoutThreeColumns || id == kCompareLayoutFourGrid ||
            id == kButtonCompressionSave || id == kButtonCompressionCopy || id == kButtonCompressionCancel ||
            id == kButtonCustomCropConfirm || id == kButtonCustomCropCancel ||
            id == kButtonCropAspectMenu || id == kButtonCropAspectLock ||
            id == kButtonTransformUnit || id == kButtonTransformTabCrop ||
            id == kButtonTransformTabFixedSize || id == kButtonTransformTabExpand ||
            id == kButtonTransformPreset || id == kButtonTransformSwapOrientation || id == kButtonTransformResizeLock ||
            id == kButtonTransformFitContain || id == kButtonTransformFitCover ||
            id == kButtonTransformExpandBgTransparent || id == kButtonTransformExpandBgWhite || id == kButtonTransformExpandBgColor ||
            id == kButtonTransformApply ||
            id == kButtonCropAspectFree || id == kButtonCropAspectSquare || id == kButtonCropAspectFourThree ||
            id == kButtonCropAspectThreeTwo || id == kButtonCropAspectSixteenNine ||
            id == kButtonCropAspectThreeFour || id == kButtonCropAspectTwoThree || id == kButtonCropAspectNineSixteen ||
            id == kButtonSplitLong || id == kButtonSplitWide || id == kButtonSplitGrid || id == kButtonSplitUndo || id == kButtonSplitRedetect ||
            id == kButtonSplitCancel || id == kButtonSplitConfirm ||
            id == kButtonCollageSmart || id == kButtonCollageGrid || id == kButtonCollageLong || id == kButtonCollageWide ||
            id == kButtonCollageGridRatio || id == kButtonCollageVariant || id == kButtonCollageReorder ||
            id == kButtonCollageSizeAuto ||
            id == kButtonCollageAdd || id == kButtonCollageGap || id == kButtonCollageBackground ||
            id == kButtonCollageUndo || id == kButtonCollageCancel || id == kButtonCollageExport ||
            id == kButtonRedactExit || id == kButtonRedactConfirm || id == kButtonRedactFill || id == kButtonRedactRect ||
            id == kButtonRedactLasso || id == kButtonRedactBrush || id == kButtonRedactBrushSize || id == kEditorAnnotationEraser ||
            (id >= kEditorToolAutoOptimize && id <= kEditorInspectorDown) ||
            (id >= kEditorColorVibrance && id <= kEditorCropFlipVertical) ||
            id == kEditorClearAppliedCrop ||
            (id > kEditorParameterCollapseBase && id < kEditorParameterCollapseBase + kEditorParameterCount) ||
            (id >= kPdfPreviousPage && id <= kPdfSpread);
        if (!known) return false;

        RECT rect = item->rcItem;
        const bool platformEnabled = (item->itemState & ODS_DISABLED) == 0;
        // Keep the PDF text-processing HWND enabled so its tooltip can still be
        // shown for scanned/no-text documents. It is logically disabled until
        // native PDF text has been extracted; drawing and command routing both
        // honor this soft-disabled state.
        const bool softDisabled = id == kPdfSearch && pdfRuntime_.DocumentActive() &&
            (pdfRuntime_.SearchBusy() || !pdfRuntime_.HasText() ||
             (ocrOverlay_.UsesSplitWorkspace() && !ocrOverlay_.IsDocumentMode()));
        const bool enabled = platformEnabled && !softDisabled;
        const bool pressed = enabled && (item->itemState & ODS_SELECTED) != 0;
        const bool hovered = enabled && hoveredButton_ == item->hwndItem;
        const bool active =
            AdvancedPreviewToolbarSelected(id) ||
            (id == kPdfSpread && pdfRuntime_.Spread()) ||
            (id == kButtonSequence && IsSequenceWorkspace()) ||
            (id == kButtonSequencePlay && sequenceSession_.Playing() && SequenceActive()) ||
            (id == kButtonSequenceLoop && settings_.sequenceAutoLoop && SequenceActive()) ||
            (id == kButtonThumbnailList &&
             (workspaceMode_ == WorkspaceMode::Compare ? ThumbnailInputActive() : ViewportThumbnailBrowserActive())) ||
            (id == kButtonChromaGlobal && chromaToolMode_ == ChromaToolMode::Global) ||
            (id == kButtonChromaLocal && chromaToolMode_ == ChromaToolMode::Local) ||
            (id == kButtonChromaAdd && chromaCombineMode_ == ChromaCombineMode::Add) ||
            (id == kButtonChromaSubtract && chromaCombineMode_ == ChromaCombineMode::Subtract) ||
            (id == kButtonChromaParameters && chromaParametersVisible_) ||
            (id == kButtonChromaBackgroundTransparent && IsChromaMode() && !EffectiveChromaMatte().enabled) ||
            (id == kButtonChromaBackgroundColor && IsChromaMode() && EffectiveChromaMatte().enabled) ||
            (id == kButtonCompareSync && compareSession_.SyncOperations()) ||
            (id == kButtonCompareFollow && compareSession_.FollowNavigation()) ||
            (id == kButtonCompareCandidateStrip && workspaceMode_ == WorkspaceMode::Compare &&
                compareCandidateStripOpen_ && !compareCandidateStripCollapsed_) ||
            (id == kCompareLayoutSingleFlip && compareSession_.Layout() == CompareLayout::SingleFlip) ||
            (id == kCompareLayoutTwoVertical && compareSession_.Layout() == CompareLayout::TwoVertical) ||
            (id == kCompareLayoutTwoHorizontal && compareSession_.Layout() == CompareLayout::TwoHorizontal) ||
            (id == kCompareLayoutThreeColumns && compareSession_.Layout() == CompareLayout::ThreeColumns) ||
            (id == kCompareLayoutFourGrid && compareSession_.Layout() == CompareLayout::FourGrid) ||
            (id == kButtonCropAspectLock && CropAspectIsLocked()) ||
            (id == kButtonCropAspectFree && CropAspectPresetIsSelected(CropAspectPreset::Free)) ||
            (id == kButtonCropAspectSquare && CropAspectPresetIsSelected(CropAspectPreset::Square)) ||
            (id == kButtonCropAspectFourThree && CropAspectPresetIsSelected(CropAspectPreset::FourThree)) ||
            (id == kButtonCropAspectThreeTwo && CropAspectPresetIsSelected(CropAspectPreset::ThreeTwo)) ||
            (id == kButtonCropAspectSixteenNine && CropAspectPresetIsSelected(CropAspectPreset::SixteenNine)) ||
            (id == kButtonCropAspectThreeFour && CropAspectPresetIsSelected(CropAspectPreset::ThreeFour)) ||
            (id == kButtonCropAspectTwoThree && CropAspectPresetIsSelected(CropAspectPreset::TwoThree)) ||
            (id == kButtonCropAspectNineSixteen && CropAspectPresetIsSelected(CropAspectPreset::NineSixteen)) ||
            (id == kButtonCropAspectFourFive && CropAspectPresetIsSelected(CropAspectPreset::FourFive)) ||
            (id == kButtonSplitLong && IsSplitMode() && splitSession_.Detection().kind == fasticc::SplitLayoutKind::LongImage) ||
            (id == kButtonSplitWide && IsSplitMode() && splitSession_.Detection().kind == fasticc::SplitLayoutKind::WideImage) ||
            (id == kButtonSplitGrid && IsSplitMode() && splitSession_.Detection().kind == fasticc::SplitLayoutKind::Grid) ||
            (id == kButtonCollageSmart && IsCollageMode() && collageSession_.Style().kind == fasticc::CollageLayoutKind::Smart) ||
            (id == kButtonCollageGrid && IsCollageMode() && collageSession_.Style().kind == fasticc::CollageLayoutKind::Grid) ||
            (id == kButtonCollageLong && IsCollageMode() && collageSession_.Style().kind == fasticc::CollageLayoutKind::LongImage) ||
            (id == kButtonCollageWide && IsCollageMode() && collageSession_.Style().kind == fasticc::CollageLayoutKind::WideImage) ||
            (id == kButtonCollageGridRatio && IsCollageMode() && collageSession_.Style().gridSquareCells) ||
            (id == kButtonCollageReorder && IsCollageMode() && collageSession_.Style().smartAllowReorder) ||
            (id == kButtonCollageSizeAuto && IsCollageMode() &&
                collageSession_.Style().outputSizeLock == fasticc::CollageOutputSizeLock::Auto) ||
            (id == kButtonRedactRect && IsRedactMode() && !editorAnnotationMoveMode_ && !editorAnnotationEraserMode_ && redactTool_ == fasticc::RedactToolKind::Rectangle) ||
            (id == kButtonRedactLasso && IsRedactMode() && !editorAnnotationMoveMode_ && !editorAnnotationEraserMode_ && redactTool_ == fasticc::RedactToolKind::Lasso) ||
            (id == kButtonRedactBrush && IsRedactMode() && !editorAnnotationMoveMode_ && !editorAnnotationEraserMode_ && redactTool_ == fasticc::RedactToolKind::Brush) ||
            (id == kEditorAnnotationEraser && IsRedactMode() && editorAnnotationEraserMode_ && HasErasableEditorAnnotations()) ||
            (id == kEditorToolAutoOptimize && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::AutoOptimize) ||
            (id == kEditorToolColor && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::ColorAdjustment) ||
            (id == kEditorToolCrop && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform) ||
            (id == kEditorToolMask && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::Mask) ||
            (id == kEditorToolAnnotation && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::Annotation) ||
            (id == kEditorColorInvert && editWorkspaceRuntime_.Active() && CurrentEditSessionState().color.invert) ||
            (id == kEditorCropFlipHorizontal && editWorkspaceRuntime_.Active() && EditorCropOrientation().flipHorizontal) ||
            (id == kEditorCropFlipVertical && editWorkspaceRuntime_.Active() && EditorCropOrientation().flipVertical) ||
            (id == kButtonTransformTabCrop && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform && editorTransformSubMode_ == fasticc::CropTransformSubMode::Crop) ||
            (id == kButtonTransformTabFixedSize && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform && editorTransformSubMode_ == fasticc::CropTransformSubMode::FixedSize) ||
            (id == kButtonTransformTabExpand && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform && editorTransformSubMode_ == fasticc::CropTransformSubMode::ExpandMargins) ||
            (id == kButtonTransformFitContain && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform && editorTransformResizeFitMode_ == fasticc::CanvasResizeFitMode::Contain) ||
            (id == kButtonTransformFitCover && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform && editorTransformResizeFitMode_ == fasticc::CanvasResizeFitMode::Cover) ||
            (id == kButtonTransformResizeLock && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform && editorTransformResizeLocked_) ||
            (id == kButtonTransformExpandBgTransparent && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform && !ActiveTransformBgEnabled()) ||
            (id == kButtonTransformExpandBgWhite && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform && ActiveTransformBgEnabled() && ActiveTransformBgRgb() == 0xFFFFFFu) ||
            (id == kButtonTransformExpandBgColor && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform && ActiveTransformBgEnabled() && ActiveTransformBgRgb() != 0xFFFFFFu) ||
            (id == kEditorAnnotationMove && editWorkspaceRuntime_.Active() && editorAnnotationMoveMode_);
        const bool toleranceLabel = id == kButtonChromaToleranceScrub || id == kButtonChromaConnectivityScrub;
        const bool chromaChoice = id == kButtonChromaGlobal || id == kButtonChromaLocal ||
            id == kButtonChromaAdd || id == kButtonChromaSubtract ||
            id == kButtonChromaBackgroundTransparent || id == kButtonChromaBackgroundColor ||
            id == kButtonTransformTabCrop || id == kButtonTransformTabFixedSize || id == kButtonTransformTabExpand ||
            id == kButtonTransformFitContain || id == kButtonTransformFitCover ||
            id == kButtonTransformResizeLock ||
            id == kButtonTransformExpandBgTransparent || id == kButtonTransformExpandBgWhite || id == kButtonTransformExpandBgColor;
        const bool cancelAction = ((id == kButtonChromaExit || id == kButtonChromaCancelSample) && IsChromaMode()) ||
            (id == kButtonCompressionCancel && workspaceMode_ == WorkspaceMode::CompressionCompare) ||
            (id == kButtonCustomCropCancel && workspaceMode_ == WorkspaceMode::Crop) ||
            (id == kEditorCropCancel && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform) ||
            (id == kButtonSplitCancel && IsSplitMode()) ||
            (id == kButtonCollageCancel && IsCollageMode()) ||
            (id == kButtonRedactExit && IsRedactMode());
        const bool compressionSecondaryAction = id == kButtonCompressionCopy &&
            workspaceMode_ == WorkspaceMode::CompressionCompare;
        const bool confirmAction = (id == kButtonChromaFinish && IsChromaMode()) ||
            (id == kButtonCompressionSave && workspaceMode_ == WorkspaceMode::CompressionCompare) ||
            (id == kButtonCustomCropConfirm && workspaceMode_ == WorkspaceMode::Crop) ||
            ((id == kEditorCropConfirm || id == kButtonTransformApply) && editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform) ||
            (id == kButtonSplitConfirm && IsSplitMode()) ||
            (id == kButtonCollageExport && IsCollageMode()) ||
            (id == kButtonRedactConfirm && IsRedactMode());
        const bool dangerAction = false;

        wchar_t caption[64]{};
        GetWindowTextW(item->hwndItem, caption, static_cast<int>(std::size(caption)));
        const bool exitAction = wcsncmp(caption, L"退出", 2) == 0;

        const bool isInspectorScrub = FullEditorVisible() && (
            (id >= kEditorAutoStrength && id <= kEditorAutoColor) ||
            (id >= kEditorColorExposure && id <= kEditorColorLightness) ||
            (id >= kEditorColorVibrance && id <= kEditorEffectsGrainSize) ||
            id == kButtonChromaToleranceScrub || id == kButtonChromaConnectivityScrub ||
            id == kButtonRedactBrushSize);

        const bool isInspectorChoice = EditorInspectorSurfaceVisible() && (
            id == kButtonChromaGlobal || id == kButtonChromaLocal ||
            id == kButtonChromaAdd || id == kButtonChromaSubtract ||
            id == kButtonChromaBackgroundTransparent || id == kButtonChromaBackgroundColor ||
            id == kButtonRedactRect || id == kButtonRedactLasso ||
            id == kButtonRedactBrush || id == kEditorAnnotationMove || id == kEditorAnnotationEraser ||
            id == kButtonCropAspectLock ||
            id == kEditorCropFlipHorizontal || id == kEditorCropFlipVertical ||
            id == kButtonTransformTabCrop || id == kButtonTransformTabFixedSize || id == kButtonTransformTabExpand ||
            id == kButtonTransformFitContain || id == kButtonTransformFitCover ||
            id == kButtonTransformResizeLock ||
            id == kButtonTransformExpandBgTransparent || id == kButtonTransformExpandBgWhite || id == kButtonTransformExpandBgColor);

        const bool inspectorRedactFill = FullEditorVisible() && id == kButtonRedactFill;
        const bool isInspectorAction = EditorInspectorSurfaceVisible() && (
            id == kEditorColorInvert || id == kEditorColorReset ||
            id == kEditorCropReset || id == kEditorClearAppliedCrop || id == kEditorMaskReset ||
            id == kEditorAnnotationDeleteLast || inspectorRedactFill || id == kEditorAutoReset ||
            id == kEditorAutoToggle ||
            id == kButtonCropAspectMenu ||
            id == kButtonTransformUnit || id == kButtonTransformPreset ||
            id == kButtonTransformSwapOrientation);

        const bool isInspectorHeaderAction = FullEditorVisible() && (id == kEditorUndo || id == kEditorRedo);
        // These native HWNDs retain their original command IDs and hit areas.
        // Only the paint role changes: choices, editable parameters and quiet
        // actions must not all look like outlined primary buttons.
        const bool cropCardControl = EditorInspectorSurfaceVisible() && (
            id == kEditorCropCancel || id == kEditorCropConfirm);
        const bool inspectorQuietAction = EditorInspectorSurfaceVisible() && (
            id == kEditorAutoReset || id == kEditorColorReset || id == kEditorCropReset || id == kEditorClearAppliedCrop ||
            id == kEditorMaskReset);
        const bool inspectorSoftChoice = EditorInspectorSurfaceVisible() && (
            id == kButtonCropAspectLock || id == kButtonTransformResizeLock || id == kEditorCropFlipHorizontal ||
            id == kEditorCropFlipVertical || id == kButtonChromaAdd ||
            id == kButtonChromaSubtract);
        const bool inspectorMaskScrub = FullEditorVisible() &&
            (toleranceLabel || id == kButtonRedactBrushSize);
        const COLORREF quietFill = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kQuietControlFill);
        const COLORREF quietHover = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kQuietControlHover);
        const COLORREF quietPress = qiewer::editorshell::ToColorRef(fasticc::UiPalette::kQuietControlPress);

        const bool inInspectorCard = (id > kEditorParameterCollapseBase && id < kEditorParameterCollapseBase + kEditorParameterCount) || isInspectorScrub || isInspectorChoice ||
            cropCardControl || (EditorInspectorSurfaceVisible() && (id == kButtonCropAspectMenu || id == kButtonRedactFill || id == kButtonChromaSwatch ||
                id == kEditorAutoToggle || id == kEditorAutoReset || id == kEditorCropReset || id == kEditorClearAppliedCrop ||
                id == kEditorMaskReset || id == kEditorAnnotationDeleteLast ||
                id == kButtonTransformUnit || id == kButtonTransformPreset || id == kButtonTransformSwapOrientation ||
                id == kButtonTransformApply));
        const bool inToolbarSegmentedGroup =
            id == kButtonCollageSmart || id == kButtonCollageGrid || id == kButtonCollageLong || id == kButtonCollageWide ||
            id == kButtonSplitLong || id == kButtonSplitWide || id == kButtonSplitGrid ||
            id == kCompareLayoutTwoVertical || id == kCompareLayoutTwoHorizontal ||
            id == kCompareLayoutThreeColumns || id == kCompareLayoutFourGrid;
        const bool inInspectorSegmentedGroup = EditorInspectorSurfaceVisible() && (
            id == kButtonChromaGlobal || id == kButtonChromaLocal ||
            id == kButtonChromaBackgroundTransparent || id == kButtonChromaBackgroundColor ||
            id == kButtonRedactRect || id == kButtonRedactLasso || id == kButtonRedactBrush || id == kEditorAnnotationEraser ||
            id == kButtonTransformTabCrop || id == kButtonTransformTabFixedSize || id == kButtonTransformTabExpand);
        const bool inSegmentedGroup = inToolbarSegmentedGroup || inInspectorSegmentedGroup;
        const bool groupBacked = inSegmentedGroup;

        const COLORREF cardBase = groupBacked
            ? qiewer::editorshell::kGroupBg
            : ((inInspectorCard || isInspectorHeaderAction) ? qiewer::editorshell::kSurfaceCard : qiewer::editorshell::kPanelColor);
        HBRUSH baseBrush = (groupBacked || inInspectorCard || isInspectorHeaderAction)
            ? CreateSolidBrush(cardBase) : panelControlBrush_;
        bool ownsBaseBrush = inInspectorCard || groupBacked || isInspectorHeaderAction;
        if (!baseBrush) {
            baseBrush = CreateSolidBrush(cardBase);
            ownsBaseBrush = true;
        }
        FillRect(item->hDC, &rect, baseBrush);
        if (ownsBaseBrush) DeleteObject(baseBrush);

        COLORREF background = cardBase;
        COLORREF text = qiewer::editorshell::kToolbarIconNeutral;
        COLORREF border = qiewer::editorshell::kControlBorder;
        bool drawSurface = false;
        bool drawBorder = false;

        if (inSegmentedGroup) {
            const auto visual = fasticc::ResolveSegmentVisual(enabled, active, hovered, pressed);
            background = qiewer::editorshell::ToColorRef(visual.background);
            text = qiewer::editorshell::ToColorRef(visual.text);
            border = qiewer::editorshell::ToColorRef(visual.border);
            drawSurface = visual.drawSurface;
            drawBorder = visual.drawBorder;
        } else if (!enabled) {
            if (inspectorQuietAction) {
                text = qiewer::editorshell::kTextDisabled;
            } else if (inspectorMaskScrub) {
                text = qiewer::editorshell::kTextDisabled;
            } else if (inspectorSoftChoice) {
                drawSurface = true;
                background = quietFill;
                text = qiewer::editorshell::kTextDisabled;
            } else if (isInspectorScrub && EditorParameterForControl(item->hwndItem) != EditorParameterKind::None) {
                drawSurface = false;
                drawBorder = false;
                text = qiewer::editorshell::kTextDisabled;
            } else if (isInspectorHeaderAction) {
                text = qiewer::editorshell::kTextDisabled;
            } else if (isInspectorAction || isInspectorChoice || isInspectorScrub) {
                drawSurface = true;
                drawBorder = true;
                background = qiewer::editorshell::kSurfaceCard;
                border = qiewer::editorshell::kDividerColor;
                text = qiewer::editorshell::kTextDisabled;
            } else {
                text = qiewer::editorshell::kToolbarIconDisabled;
            }
        } else if (inspectorQuietAction) {
            drawSurface = hovered || pressed;
            background = pressed ? quietPress : quietHover;
            text = hovered || pressed ? qiewer::editorshell::kTextPrimary : qiewer::editorshell::kTextSecondary;
        } else if (inspectorMaskScrub) {
            // The label and real slider share this control. Only the track
            // has a slider hit target; the adjacent numeric edit shares its value.
            text = qiewer::editorshell::kTextPrimary;
        } else if (inspectorSoftChoice) {
            drawSurface = true;
            if (active) {
                background = pressed ? qiewer::editorshell::kToolSelectedPress :
                    (hovered ? qiewer::editorshell::kToolSelectedHover : qiewer::editorshell::kToolSelectedFill);
                text = qiewer::editorshell::kToolSelectedText;
            } else {
                background = pressed ? quietPress : (hovered ? quietHover : quietFill);
                text = qiewer::editorshell::kTextSecondary;
            }
        } else if (id == kButtonCollageReorder) {
            drawSurface = hovered || pressed;
            drawBorder = hovered || pressed;
            background = pressed ? qiewer::editorshell::kToolbarPressFill : RGB(255, 255, 255);
            border = qiewer::editorshell::kControlBorder;
            text = qiewer::editorshell::kTextPrimary;
        } else if (id == kButtonCollageBackground) {
            drawSurface = hovered || pressed;
            drawBorder = hovered || pressed;
            background = pressed ? qiewer::editorshell::kToolbarPressFill : RGB(255, 255, 255);
            border = qiewer::editorshell::kControlBorder;
            text = qiewer::editorshell::kTextPrimary;
        } else if (isInspectorScrub) {
            const auto paramKind = EditorParameterForControl(item->hwndItem);
            if (paramKind != EditorParameterKind::None) {
                const bool modified = std::fabs(EditorParameterValue(paramKind) -
                    static_cast<float>(EditorParameterScrubSpec(paramKind).defaultValue)) > 1e-3f;
                drawSurface = false;
                drawBorder = false;
                if (pressed) {
                    text = qiewer::editorshell::kPrimarySubmitPress;
                } else if (hovered) {
                    text = qiewer::editorshell::kBrandLightText;
                } else if (modified) {
                    text = qiewer::editorshell::kBrandLightText;
                } else {
                    text = qiewer::editorshell::kTextPrimary;
                }
            } else {
                drawSurface = true;
                drawBorder = true;
                if (pressed) {
                    background = qiewer::editorshell::kToolSelectedPress;
                    border = qiewer::editorshell::kToolAccent;
                    text = qiewer::editorshell::kToolSelectedText;
                } else if (hovered) {
                    background = qiewer::editorshell::kToolSelectedFill;
                    border = qiewer::editorshell::kToolSelectedBorder;
                    text = qiewer::editorshell::kToolSelectedText;
                } else {
                    background = qiewer::editorshell::kSurfaceCard;
                    border = qiewer::editorshell::kControlBorder;
                    text = qiewer::editorshell::kTextPrimary;
                }
            }
        } else if (isInspectorChoice) {
            drawSurface = true;
            drawBorder = true;
            if (active) {
                background = pressed ? qiewer::editorshell::kToolSelectedPress
                    : (hovered ? qiewer::editorshell::kToolSelectedHover : qiewer::editorshell::kToolSelectedFill);
                border = qiewer::editorshell::kToolSelectedBorder;
                text = qiewer::editorshell::kToolSelectedText;
            } else {
                background = pressed ? qiewer::editorshell::kBrandPressedFill : (hovered ? qiewer::editorshell::kBrandHoverFill : qiewer::editorshell::kSurfaceCard);
                border = (hovered || pressed) ? qiewer::editorshell::kToolSelectedBorder : qiewer::editorshell::kControlBorder;
                text = (hovered || pressed) ? qiewer::editorshell::kTextPrimary : qiewer::editorshell::kTextSecondary;
            }
        } else if (isInspectorAction) {
            drawSurface = true;
            drawBorder = true;
            if (id == kEditorAutoToggle) {
                const bool autoOptEnabled = editWorkspaceRuntime_.Active() && CurrentEditSessionState().autoOptimize.enabled;
                if (autoOptEnabled) {
                    background = pressed ? qiewer::editorshell::kToolSelectedPress
                        : (hovered ? qiewer::editorshell::kToolSelectedHover : qiewer::editorshell::kToolSelectedFill);
                    border = qiewer::editorshell::kToolSelectedBorder;
                    text = qiewer::editorshell::kToolSelectedText;
                } else {
                    background = pressed ? qiewer::editorshell::kBrandPressedFill
                        : (hovered ? qiewer::editorshell::kBrandHoverFill : qiewer::editorshell::kSurfaceCard);
                    border = (hovered || pressed) ? qiewer::editorshell::kToolSelectedBorder : qiewer::editorshell::kControlBorder;
                    text = (hovered || pressed) ? qiewer::editorshell::kToolSelectedText : qiewer::editorshell::kTextPrimary;
                }
            } else if (inspectorRedactFill) {
                background = pressed ? qiewer::editorshell::kBrandPressedFill :
                    (hovered ? qiewer::editorshell::kBrandHoverFill : qiewer::editorshell::kSurfaceCard);
                border = (hovered || pressed) ? qiewer::editorshell::kToolSelectedBorder : qiewer::editorshell::kControlBorder;
                text = qiewer::editorshell::kTextPrimary;
            } else if (id == kEditorAnnotationDeleteLast) {
                background = pressed ? RGB(252, 226, 224) : (hovered ? RGB(254, 242, 242) : RGB(255, 255, 255));
                border = (hovered || pressed) ? RGB(236, 174, 168) : qiewer::editorshell::kControlBorder;
                text = (hovered || pressed) ? qiewer::editorshell::kFeedbackError : qiewer::editorshell::kTextSecondary;
            } else if (active) {
                background = pressed ? qiewer::editorshell::kToolSelectedPress
                    : (hovered ? qiewer::editorshell::kToolSelectedHover : qiewer::editorshell::kToolSelectedFill);
                border = qiewer::editorshell::kToolSelectedBorder;
                text = qiewer::editorshell::kToolSelectedText;
            } else {
                background = pressed ? qiewer::editorshell::kBrandPressedFill : (hovered ? qiewer::editorshell::kSurfaceCard : RGB(255, 255, 255));
                border = (hovered || pressed) ? qiewer::editorshell::kToolSelectedBorder : qiewer::editorshell::kControlBorder;
                text = (hovered || pressed) ? qiewer::editorshell::kToolSelectedText : qiewer::editorshell::kTextSecondary;
            }
        } else if (isInspectorHeaderAction) {
            drawSurface = hovered || pressed;
            drawBorder = false;
            if (pressed) {
                background = qiewer::editorshell::kToolSelectedPress;
                border = qiewer::editorshell::kToolSelectedBorder;
                text = qiewer::editorshell::kToolSelectedText;
            } else if (hovered) {
                background = qiewer::editorshell::kToolSelectedFill;
                border = qiewer::editorshell::kToolSelectedBorder;
                text = qiewer::editorshell::kToolSelectedText;
            } else {
                background = RGB(255, 255, 255);
                border = qiewer::editorshell::kControlBorder;
                text = qiewer::editorshell::kTextSecondary;
            }
        } else if (toleranceLabel) {
            text = hovered || pressed ? qiewer::editorshell::kToolSelectedText : qiewer::editorshell::kTextPrimary;
        } else if (dangerAction) {
            background = pressed ? RGB(216, 182, 182) : (hovered ? RGB(228, 198, 198) : RGB(242, 222, 222));
            text = hovered || pressed ? RGB(102, 48, 48) : RGB(116, 66, 66);
            drawSurface = true;
            drawBorder = false;
        } else if (exitAction && (hovered || pressed)) {
            background = pressed ? qiewer::editorshell::kBrandPressedFill : qiewer::editorshell::kBrandHoverFill;
            text = qiewer::editorshell::kTextPrimary;
            drawSurface = true;
            drawBorder = false;
        } else if (compressionSecondaryAction) {
            // Create Copy is deliberately secondary to the source-disposition Save action.
            background = pressed ? qiewer::editorshell::kBrandPressedFill
                : (hovered ? qiewer::editorshell::kBrandHoverFill : RGB(255, 255, 255));
            text = hovered || pressed ? qiewer::editorshell::kTextPrimary : qiewer::editorshell::kTextSecondary;
            border = hovered || pressed ? qiewer::editorshell::kToolSelectedBorder
                : qiewer::editorshell::kControlBorder;
            drawSurface = true;
            drawBorder = true;
        } else if (cancelAction) {
            if (id == kButtonCompressionCancel && workspaceMode_ == WorkspaceMode::CompressionCompare) {
                // Compression Cancel is tertiary: quiet until hover/press.
                background = pressed ? qiewer::editorshell::kBrandPressedFill
                    : qiewer::editorshell::kBrandHoverFill;
                text = hovered || pressed ? qiewer::editorshell::kTextPrimary
                    : qiewer::editorshell::kTextSecondary;
                border = qiewer::editorshell::kControlBorder;
                drawSurface = hovered || pressed;
                drawBorder = false;
            } else {
                // Cancel/Exit stays neutral on the original light toolbar theme.
                background = cropCardControl ? (pressed ? quietPress : (hovered ? quietHover : quietFill))
                    : (pressed ? qiewer::editorshell::kDividerColor
                        : (hovered ? qiewer::editorshell::kSurfaceCard : (FullEditorVisible() ? RGB(255, 255, 255) : qiewer::editorshell::kPanelColor)));
                text = qiewer::editorshell::kTextPrimary;
                border = qiewer::editorshell::kControlBorder;
                drawSurface = true;
                drawBorder = FullEditorVisible() && !cropCardControl;
            }
        } else if (confirmAction) {
            background = pressed ? qiewer::editorshell::kPrimarySubmitPress
                : (hovered ? qiewer::editorshell::kPrimarySubmitHover : qiewer::editorshell::kPrimarySubmit);
            text = RGB(255, 255, 255);
            border = background;
            drawSurface = true;
            drawBorder = false;
        } else if (active && chromaChoice) {
            background = pressed ? qiewer::editorshell::kToolbarPressFill
                : (hovered ? qiewer::editorshell::kToolbarHoverFill : qiewer::editorshell::kToolbarSelectedFill);
            text = qiewer::editorshell::kBrandLightText;
            border = qiewer::editorshell::kToolbarSelectedBorder;
            drawSurface = true;
            drawBorder = true;
        } else if (active) {
            background = pressed ? qiewer::editorshell::kToolbarPressFill
                : (hovered ? qiewer::editorshell::kToolbarHoverFill : qiewer::editorshell::kToolbarSelectedFill);
            text = qiewer::editorshell::kBrandLightText;
            border = qiewer::editorshell::kToolbarSelectedBorder;
            drawSurface = true;
            drawBorder = true;
        } else if (pressed) {
            background = qiewer::editorshell::kToolbarPressFill;
            text = qiewer::editorshell::kBrandLightText;
            border = qiewer::editorshell::kToolbarPressFill;
            drawSurface = true;
            drawBorder = false;
        } else if (hovered) {
            // Stronger hover with enhanced contrast on light theme without hue alteration.
            background = qiewer::editorshell::kToolbarHoverFill;
            text = qiewer::editorshell::kBrandLightText;
            border = qiewer::editorshell::kToolbarHoverFill;
            drawSurface = true;
            drawBorder = false;
        }

        // Ordinary image toolbar: quiet glyphs; active, hover and press remain distinct.
        const bool normalGlyphState = workspaceMode_ == WorkspaceMode::Normal &&
            editorPresentation_ == EditorPresentation::Browse && !pdfRuntime_.DocumentActive() &&
            !ocrOverlay_.UsesSplitWorkspace() && !AiElementEditActive() && !PsdQuickEditActive() &&
            ActiveWorkspaceSurface() != WorkspaceSurface::AdvancedPreview &&
            (id == kButtonSettings || id == kButtonModeGuidanceHelp || id == kButtonSequence ||
                id == kButtonAdvancedPreview || id == kButtonPrevious || id == kButtonNext ||
                id == kButtonRotateLeft || id == kButtonRotateRight || id == kButtonThumbnailList ||
                id == kButtonSave || id == kButtonOperations || id == kButtonAutoOptimize);
        if (normalGlyphState) {
            using Palette = fasticc::UiPalette;
            const auto color = qiewer::editorshell::ToColorRef;
            text = color(!enabled ? Palette::kNeutralDisabled : (active || hovered || pressed
                ? Palette::kBrandLightText : Palette::kNeutralIcon));
            background = color(pressed ? Palette::kBrandPressedFill :
                (hovered ? Palette::kBrandHoverFill : Palette::kBrandLightFill));
            border = color(Palette::kBrandLightBorder);
            drawSurface = enabled && (active || hovered || pressed);
            drawBorder = enabled && active;
        }

        const bool parameterChevron = id > kEditorParameterCollapseBase && id < kEditorParameterCollapseBase + kEditorParameterCount;
        const bool editorGlyphOnly = FullEditorVisible() && (parameterChevron || id == kButtonModeGuidanceHelp);
        if (editorGlyphOnly) {
            drawSurface = enabled && (hovered || pressed);
            drawBorder = false;
            if (drawSurface) {
                background = pressed
                    ? (parameterChevron ? qiewer::editorshell::kToolSelectedPress : qiewer::editorshell::kToolbarPressFill)
                    : (parameterChevron ? qiewer::editorshell::kToolSelectedFill : qiewer::editorshell::kToolbarHoverFill);
            }
            text = !enabled ? qiewer::editorshell::kTextDisabled
                : (active || hovered || pressed
                    ? (parameterChevron ? qiewer::editorshell::kToolSelectedText : qiewer::editorshell::kBrandLightText)
                    : qiewer::editorshell::kTextMuted);
        }
        if (toleranceLabel) {
            drawSurface = false;
            drawBorder = false;
            text = enabled ? qiewer::editorshell::kTextPrimary : qiewer::editorshell::kTextDisabled;
        }
        if (enabled && !active && !hovered && !pressed && caption[0] == L'\0' && !inspectorRedactFill && !confirmAction && !cancelAction && !dangerAction)
            text = qiewer::editorshell::kNeutralIcon;
        if (item->hwndItem == editorSaveFeedbackButton_ && SamePath(CurrentSourcePath(), editorSaveFeedbackSource_)) {
            text = qiewer::editorshell::kFeedbackSuccess;
        }

        const COLORREF baseColor = cardBase;
        const float cornerRadiusPx = inSegmentedGroup
            ? UiF(5.0f)
            : ((inInspectorCard ||
                (FullEditorVisible() && (isInspectorAction || isInspectorHeaderAction)) ||
                (FullEditorVisible() && (confirmAction || cancelAction)))
                    ? UiF(6.0f)
                    : UiF(7.0f));
        if (drawSurface || drawBorder) {
            roundRectSurfaceCache_.Paint(
                item->hDC,
                rect,
                cornerRadiusPx,
                baseColor,
                drawSurface,
                background,
                drawBorder,
                border,
                std::max(1.0f, UiF(1.0f)));
        }
        // The cached rounded surface is opaque, even for a border-only draw.
        // Compose the help focus ring before drawing its glyph.
        if (!normalGlyphState && id == kButtonModeGuidanceHelp && enabled &&
            (item->itemState & ODS_FOCUS) != 0 && (item->itemState & ODS_NOFOCUSRECT) == 0) {
            RECT focusRect = rect;
            InflateRect(&focusRect, -Ui(1), -Ui(1));
            roundRectSurfaceCache_.Paint(
                item->hDC, focusRect, cornerRadiusPx, drawSurface ? background : baseColor,
                false, 0, true, qiewer::editorshell::kBrandAccent, std::max(1.0f, UiF(1.2f)));
        }

        SetBkMode(item->hDC, TRANSPARENT);
        SetTextColor(item->hDC, text);
        // All textual toolbar actions share the UI font. This fixes the vertical
        // mismatch between 抠像 mode labels and the normal toolbar.
        // RedactFill paints a localized effect name even though its HWND
        // caption is empty. Choose its text font by role, not caption storage.
        HFONT font = controlFont_;
        HFONT previousFont = nullptr;
        if (font) previousFont = static_cast<HFONT>(SelectObject(item->hDC, font));

        if (parameterChevron) {
            const int extent = std::min<int>({Ui(16), rect.right - rect.left, rect.bottom - rect.top});
            const int left = (rect.left + rect.right - extent) / 2;
            const int top = (rect.top + rect.bottom - extent) / 2;
            const RECT glyph{left, top, left + extent, top + extent};
            const COLORREF iconColor = qiewer::editorshell::ResolveIconColor(text);
            if (!lucideGlyphCache_.Draw(item->hDC, glyph, qiewer::lucide::Icon::ChevronUp, iconColor)) {
                qiewer::lucide::Draw(item->hDC, glyph, qiewer::lucide::Icon::ChevronUp, iconColor);
            }
        } else if (id >= kEditorToolAutoOptimize && id <= kEditorToolAnnotation) {
            const qiewer::editorshell::ToolGlyph glyphs[] = {
                qiewer::editorshell::ToolGlyph::Optimize, qiewer::editorshell::ToolGlyph::Color,
                qiewer::editorshell::ToolGlyph::Crop, qiewer::editorshell::ToolGlyph::Mask,
                qiewer::editorshell::ToolGlyph::Annotation};
            RECT icon = rect;
            const int extent = Ui(qiewer::editorshell::kToolGlyphExtent);
            icon.left = (rect.left + rect.right - extent) / 2; icon.top = (rect.top + rect.bottom - extent) / 2;
            icon.right = icon.left + extent; icon.bottom = icon.top + extent;
            qiewer::editorshell::DrawToolGlyph(item->hDC, icon, text, glyphs[id - kEditorToolAutoOptimize]);
            // Effect enabled is independent of which inspector page is selected.
            if (id == kEditorToolAutoOptimize && enabled && !active &&
                editWorkspaceRuntime_.Active() && CurrentEditSessionState().autoOptimize.enabled) {
                qiewer::editorshell::PaintSmoothCircle(item->hDC,
                    static_cast<float>(rect.right) - UiF(6.0f), static_cast<float>(rect.top) + UiF(6.0f),
                    UiF(2.5f), qiewer::editorshell::kToolAccent);
            }
        } else if (FullEditorVisible() && (id == kEditorUndo || id == kEditorRedo || id == kEditorSave || id == kEditorSaveCopy || id == kEditorRecovery || id == kEditorExit || id == kEditorFit)) {
            using qiewer::editorshell::ToolGlyph;
            const auto glyph = id == kEditorUndo ? ToolGlyph::Undo :
                               id == kEditorRedo ? ToolGlyph::Redo :
                               id == kEditorSave ? ToolGlyph::Save :
                               id == kEditorSaveCopy ? ToolGlyph::SaveCopy :
                               id == kEditorFit ? ToolGlyph::Fit :
                               id == kEditorExit ? ToolGlyph::Exit : ToolGlyph::Menu;
            const int extent = (id == kEditorUndo || id == kEditorRedo) ? Ui(16) : Ui(qiewer::editorshell::kToolGlyphExtent);
            RECT icon = rect;
            icon.left = (rect.left + rect.right - extent) / 2; icon.top = (rect.top + rect.bottom - extent) / 2;
            icon.right = icon.left + extent; icon.bottom = icon.top + extent;
            qiewer::editorshell::DrawToolGlyph(item->hDC, icon, text, glyph);
        } else if (const auto kind = EditorParameterForControl(item->hwndItem);
            FullEditorVisible() && kind != EditorParameterKind::None) {
            RECT label = rect;
            label.left += Ui(1);
            label.right -= Ui(1);
            DrawTextW(item->hDC, EditorParameterLabel(kind), -1, &label,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
        } else if (id == kButtonCollageReorder) {
            const int trackW = Ui(30);
            const int trackH = Ui(16);
            const int rightPad = Ui(6);
            const int trackRight = rect.right - rightPad;
            const int trackLeft = trackRight - trackW;
            const int cy = (rect.top + rect.bottom) / 2;
            const RECT trackRc{trackLeft, cy - trackH / 2, trackRight, cy + trackH / 2};
            const COLORREF btnBase = drawSurface ? background : baseColor;
            const COLORREF trackColor = !enabled ? RGB(218, 222, 228)
                : (active ? qiewer::editorshell::kToolAccent : RGB(186, 194, 204));
            roundRectSurfaceCache_.Paint(
                item->hDC, trackRc, static_cast<float>(trackH) * 0.5f, btnBase,
                true, trackColor, false, 0, 0.0f);
            const float knobRadius = UiF(6.0f);
            const float knobCx = active
                ? static_cast<float>(trackRight) - UiF(8.0f)
                : static_cast<float>(trackLeft) + UiF(8.0f);
            qiewer::editorshell::PaintSmoothCircle(
                item->hDC, knobCx, static_cast<float>(cy), knobRadius,
                RGB(255, 255, 255), true,
                active ? qiewer::editorshell::kToolSelectedBorder : RGB(168, 176, 186), 1.0f);
            RECT labelRc{rect.left + Ui(8), rect.top, trackLeft - Ui(4), rect.bottom};
            DrawTextW(item->hDC, caption, -1, &labelRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        } else if (id == kButtonCollageBackground) {
            const int swatchSide = Ui(13);
            const int cy = (rect.top + rect.bottom) / 2;
            const int swatchLeft = rect.left + Ui(7);
            const RECT swatchRc{swatchLeft, cy - swatchSide / 2, swatchLeft + swatchSide, cy - swatchSide / 2 + swatchSide};
            const COLORREF btnBase = drawSurface ? background : baseColor;
            const auto& style = collageSession_.Style();
            if (style.backgroundKind == fasticc::CollageBackgroundKind::Transparent) {
                roundRectSurfaceCache_.Paint(
                    item->hDC, swatchRc, UiF(3.0f), btnBase,
                    true, RGB(246, 247, 249), true, qiewer::editorshell::kControlBorder, 1.0f);
                const int cell = std::max(2, swatchSide / 3);
                const int clipRadius = std::max(3, Ui(6));
                HRGN clipRgn = CreateRoundRectRgn(swatchRc.left + 1, swatchRc.top + 1, swatchRc.right, swatchRc.bottom, clipRadius, clipRadius);
                const int savedDc = SaveDC(item->hDC);
                if (clipRgn && savedDc) {
                    SelectClipRgn(item->hDC, clipRgn);
                    HBRUSH darkBrush = CreateSolidBrush(RGB(196, 200, 206));
                    HBRUSH lightBrush = CreateSolidBrush(RGB(250, 250, 252));
                    for (int y = swatchRc.top + 1; y < swatchRc.bottom - 1; y += cell) {
                        for (int x = swatchRc.left + 1; x < swatchRc.right - 1; x += cell) {
                            const bool alt = (((x - swatchRc.left) / cell) + ((y - swatchRc.top) / cell)) & 1;
                            RECT cRc{x, y, std::min<LONG>(x + cell, swatchRc.right - 1), std::min<LONG>(y + cell, swatchRc.bottom - 1)};
                            FillRect(item->hDC, &cRc, alt ? darkBrush : lightBrush);
                        }
                    }
                    DeleteObject(lightBrush);
                    DeleteObject(darkBrush);
                }
                if (savedDc) RestoreDC(item->hDC, savedDc);
                if (clipRgn) DeleteObject(clipRgn);
            } else {
                COLORREF swatchColor = RGB(255, 255, 255);
                if (style.backgroundKind == fasticc::CollageBackgroundKind::Black) {
                    swatchColor = RGB(24, 24, 27);
                } else if (style.backgroundKind == fasticc::CollageBackgroundKind::Custom) {
                    swatchColor = RGB(
                        style.customBackground.r,
                        style.customBackground.g,
                        style.customBackground.b);
                }
                roundRectSurfaceCache_.Paint(
                    item->hDC, swatchRc, UiF(3.0f), btnBase,
                    true, swatchColor, true, qiewer::editorshell::kControlBorder, 1.0f);
            }
            RECT labelRc{swatchRc.right + Ui(5), rect.top, rect.right - Ui(4), rect.bottom};
            DrawTextW(item->hDC, caption, -1, &labelRc,
                DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        } else if (toleranceLabel) {
            const bool connectivity = id == kButtonChromaConnectivityScrub;
            const RECT track = ChromaParameterTrackRect(rect, connectivity);
            RECT label = rect;
            label.left += Ui(1);
            label.right = track.right > track.left ? track.left - Ui(7) : rect.right - Ui(1);
            SetTextColor(item->hDC, enabled ? qiewer::editorshell::kTextPrimary : qiewer::editorshell::kTextDisabled);
            if (label.right > label.left)
                DrawTextW(item->hDC, caption, -1, &label, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
            PaintLinearParameterTrack(item->hDC, track, connectivity ? chromaConnectivityStrictness_ : chromaTolerance_,
                0, 100, enabled, hovered, GetCapture() == item->hwndItem, drawSurface ? background : baseColor);
        } else if (id == kButtonRedactFill) {
            const bool inspectorFill = FullEditorVisible();
            RECT swatch = rect;
            if (inspectorFill) {
                const int side = Ui(18);
                const int cy = (rect.top + rect.bottom) / 2;
                swatch = RECT{rect.left + Ui(8), cy - side / 2, rect.left + Ui(8) + side, cy - side / 2 + side};
            } else {
                swatch.left += Ui(7);
                swatch.top += Ui(6);
                swatch.right -= Ui(17);
                swatch.bottom -= Ui(6);
            }
            const float radiusPx = std::max(2.0f, UiF(4.0f));
            const COLORREF swatchBase = drawSurface ? background : baseColor;
            const auto fillRounded = [&](COLORREF color, bool withBorder = false, COLORREF borderCol = 0) {
                roundRectSurfaceCache_.Paint(
                    item->hDC, swatch, radiusPx, swatchBase,
                    true, color, withBorder, borderCol, 1.0f);
            };
            const auto displayedEffect = DisplayedEditorAnnotationEffect();
            const wchar_t* effectLabel = L"当前颜色";
            if (displayedEffect == fasticc::RedactEffectKind::SolidRed) {
                fillRounded(RGB(236, 69, 62));
                effectLabel = L"红色";
            } else if (displayedEffect == fasticc::RedactEffectKind::SolidGreen) {
                fillRounded(RGB(55, 174, 91));
                effectLabel = L"绿色";
            } else if (displayedEffect == fasticc::RedactEffectKind::SolidBlack) {
                fillRounded(RGB(34, 34, 34));
                effectLabel = L"黑色";
            } else if (displayedEffect == fasticc::RedactEffectKind::SolidWhite) {
                fillRounded(RGB(250, 250, 250), true, RGB(184, 184, 184));
                effectLabel = L"白色";
            } else if (displayedEffect == fasticc::RedactEffectKind::Mosaic) {
                fillRounded(RGB(144,159,174));
                effectLabel = L"马赛克";
                const int clipRadius = std::max(4, static_cast<int>(std::lround(radiusPx * 2.0f)));
                HRGN clipRgn = CreateRoundRectRgn(swatch.left, swatch.top, swatch.right + 1, swatch.bottom + 1,
                    clipRadius, clipRadius);
                const int savedDc = SaveDC(item->hDC);
                if (clipRgn && savedDc) {
                    SelectClipRgn(item->hDC, clipRgn);
                    const int cell = std::max(2, Ui(4));
                    const COLORREF colors[] = {RGB(54,68,84),RGB(144,159,174),RGB(209,183,151),
                        RGB(92,104,116),RGB(179,193,204),RGB(113,85,67)};
                    HBRUSH tiles[6]{};
                    for (int i=0;i<6;++i) tiles[i]=CreateSolidBrush(colors[i]);
                    for (int yy=swatch.top;yy<swatch.bottom;yy+=cell) {
                        for (int xx=swatch.left;xx<swatch.right;xx+=cell) {
                            const int x=(xx-swatch.left)/cell,y=(yy-swatch.top)/cell;
                            RECT block{xx,yy,std::min(xx+cell,static_cast<int>(swatch.right)),
                                std::min(yy+cell,static_cast<int>(swatch.bottom))};
                            if (auto brush=tiles[(x*5+y*7+x*y)%6]) FillRect(item->hDC,&block,brush);
                        }
                    }
                    for (auto brush:tiles) if (brush) DeleteObject(brush);
                }
                if (savedDc) RestoreDC(item->hDC,savedDc);
                if (clipRgn) DeleteObject(clipRgn);
            } else {
                fillRounded(RGB(200, 204, 207));
                effectLabel = L"模糊";
                RECT inner = swatch;
                InflateRect(&inner, -Ui(4), -Ui(3));
                qiewer::editorshell::PaintSmoothRoundRect(
                    item->hDC, inner, std::max(1.5f, radiusPx - 1.5f),
                    RGB(200, 204, 207), true, RGB(232, 233, 234), false, 0);
            }
            if (inspectorFill) {
                RECT labelRc{swatch.right + Ui(8), rect.top, rect.right - Ui(20), rect.bottom};
                DrawTextW(item->hDC, effectLabel, -1, &labelRc,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            }
            RECT arrowRect{rect.right - Ui(17), rect.top, rect.right - Ui(1), rect.bottom};
            DrawToolbarGlyph(item->hDC, id, arrowRect, text, pressed);
        } else if (id == kButtonRedactBrushSize) {
            const RECT track = RedactBrushTrackRect(rect);
            PaintLinearParameterTrack(item->hDC, track, ActiveRedactBrushSliderValue(),
                kRedactBrushSliderMinimum, kRedactBrushSliderMaximum, enabled, hovered,
                GetCapture() == item->hwndItem, drawSurface ? background : baseColor);
        } else if (id == kButtonChromaSwatch) {
            RECT swatch = rect;
            InflateRect(&swatch, -Ui(4), -Ui(4));
            const COLORREF swatchBase = drawSurface ? background : baseColor;
            const COLORREF swatchBorder = hovered
                ? qiewer::editorshell::kBrandAccent
                : qiewer::editorshell::kControlBorder;
            if (chromaSample_.valid) {
                roundRectSurfaceCache_.Paint(
                    item->hDC, swatch, UiF(3.0f), swatchBase,
                    true, RGB(chromaSample_.red, chromaSample_.green, chromaSample_.blue),
                    true, swatchBorder, std::max(1.0f, UiF(1.0f)));
            } else {
                // Empty swatch uses the shared rounded transparency checkerboard.
                roundRectSurfaceCache_.Paint(
                    item->hDC, swatch, UiF(3.0f), swatchBase,
                    true, RGB(246, 247, 249), true, swatchBorder, std::max(1.0f, UiF(1.0f)));
                const int cell = std::max(2, Ui(4));
                const int clipRadius = std::max(3, Ui(6));
                HRGN clipRgn = CreateRoundRectRgn(
                    swatch.left + 1, swatch.top + 1, swatch.right, swatch.bottom, clipRadius, clipRadius);
                const int savedDc = SaveDC(item->hDC);
                if (clipRgn && savedDc) {
                    SelectClipRgn(item->hDC, clipRgn);
                    HBRUSH checkerDark = CreateSolidBrush(RGB(196, 200, 206));
                    for (int y = swatch.top + 1; y < swatch.bottom - 1; y += cell) {
                        for (int x = swatch.left + 1; x < swatch.right - 1; x += cell) {
                            const bool alternate = (((x - swatch.left) / cell) + ((y - swatch.top) / cell)) & 1;
                            if (!alternate) continue;
                            RECT cellRect{
                                static_cast<LONG>(x), static_cast<LONG>(y),
                                std::min<LONG>(static_cast<LONG>(x + cell), swatch.right - 1),
                                std::min<LONG>(static_cast<LONG>(y + cell), swatch.bottom - 1)};
                            FillRect(item->hDC, &cellRect, checkerDark);
                        }
                    }
                    DeleteObject(checkerDark);
                }
                if (savedDc) RestoreDC(item->hDC, savedDc);
                if (clipRgn) DeleteObject(clipRgn);
            }
        } else if (id == kButtonChromaBackgroundTransparent || id == kButtonChromaBackgroundColor ||
            id == kButtonTransformExpandBgTransparent || id == kButtonTransformExpandBgWhite || id == kButtonTransformExpandBgColor) {
            SIZE textSize{};
            const int captionLen = lstrlenW(caption);
            GetTextExtentPoint32W(item->hDC, caption, captionLen, &textSize);
            const int iconSize = Ui(12);
            const int iconGap = Ui(5);
            const int contentWidth = iconSize + iconGap + textSize.cx;
            const int left = rect.left + std::max(Ui(5), static_cast<int>((rect.right - rect.left - contentWidth) / 2));
            const int cy = (rect.top + rect.bottom) / 2;
            const int iconTop = cy - iconSize / 2;
            const COLORREF ringColor = (active && (isInspectorChoice || chromaChoice))
                ? qiewer::editorshell::kToolAccent : qiewer::editorshell::kControlBorder;
            if (id == kButtonChromaBackgroundTransparent || id == kButtonTransformExpandBgTransparent) {
                const RECT iconRect{left, iconTop, left + iconSize, iconTop + iconSize};
                qiewer::editorshell::PaintSmoothCircle(
                    item->hDC,
                    static_cast<float>(left) + static_cast<float>(iconSize) * 0.5f,
                    static_cast<float>(cy),
                    static_cast<float>(iconSize) * 0.5f,
                    RGB(246, 247, 249),
                    true,
                    ringColor,
                    std::max(1.0f, UiF(1.2f)));
                const int cell = std::max(2, iconSize / 3);
                HRGN clipRgn = CreateEllipticRgn(
                    iconRect.left + 1, iconRect.top + 1, iconRect.right, iconRect.bottom);
                const int savedDc = SaveDC(item->hDC);
                if (clipRgn && savedDc) {
                    SelectClipRgn(item->hDC, clipRgn);
                    HBRUSH darkBrush = CreateSolidBrush(RGB(196, 200, 206));
                    for (int y = iconRect.top + 1; y < iconRect.bottom - 1; y += cell) {
                        for (int x = iconRect.left + 1; x < iconRect.right - 1; x += cell) {
                            const bool alt = (((x - iconRect.left) / cell) + ((y - iconRect.top) / cell)) & 1;
                            if (!alt) continue;
                            RECT cellRc{x, y, std::min<LONG>(x + cell, iconRect.right - 1), std::min<LONG>(y + cell, iconRect.bottom - 1)};
                            FillRect(item->hDC, &cellRc, darkBrush);
                        }
                    }
                    DeleteObject(darkBrush);
                }
                if (savedDc) RestoreDC(item->hDC, savedDc);
                if (clipRgn) DeleteObject(clipRgn);
            } else {
                const std::uint32_t swatchRgb = (id == kButtonTransformExpandBgWhite)
                    ? 0xFFFFFFu
                    : ((id == kButtonTransformExpandBgColor) ? ActiveTransformBgRgb() : EffectiveChromaMatte().rgb);
                const COLORREF dotColor = RGB(
                    (swatchRgb >> 16) & 0xffu,
                    (swatchRgb >> 8) & 0xffu,
                    swatchRgb & 0xffu);
                qiewer::editorshell::PaintSmoothCircle(
                    item->hDC,
                    static_cast<float>(left) + static_cast<float>(iconSize) * 0.5f,
                    static_cast<float>(cy),
                    static_cast<float>(iconSize) * 0.5f,
                    dotColor,
                    true,
                    ringColor,
                    std::max(1.0f, UiF(1.2f)));
            }
            RECT textRect{left + iconSize + iconGap, rect.top, rect.right - Ui(4), rect.bottom};
            if (textRect.right > textRect.left) {
                DrawTextW(item->hDC, caption, captionLen, &textRect,
                    DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            }
        } else if (id == kButtonCropAspectMenu || id == kButtonTransformUnit || id == kButtonTransformPreset) {
            const std::wstring aspectCaption(caption);
            RECT textRect = rect;
            textRect.right = std::max(textRect.left, textRect.right - Ui(17));
            DrawTextW(item->hDC, aspectCaption.c_str(), -1, &textRect,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            RECT arrowRect{std::max(rect.left, rect.right - Ui(17)), rect.top, rect.right - Ui(1), rect.bottom};
            if (arrowRect.right > arrowRect.left) DrawToolbarGlyph(item->hDC, id, arrowRect, text, pressed);
        } else if (id == kPdfZoomRatio) {
            SIZE valueSize{};
            GetTextExtentPoint32W(item->hDC, caption, lstrlenW(caption), &valueSize);
            const int iconSize = Ui(18);
            const int contentWidth = iconSize + Ui(4) + valueSize.cx;
            const int left = rect.left + (rect.right - rect.left - contentWidth) / 2;
            const RECT glyph{left, rect.top, left + iconSize, rect.bottom};
            DrawToolbarGlyph(item->hDC, id, glyph, text, pressed);
            RECT valueRect{glyph.right + Ui(4), rect.top, rect.right, rect.bottom};
            DrawTextW(item->hDC, caption, -1, &valueRect, DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX);
        } else if (id == kButtonRedactRect || id == kButtonRedactLasso || id == kButtonRedactBrush || id == kEditorAnnotationEraser) {
            if (FullEditorVisible()) {
                // The Inspector's four equal cells use a stacked glyph and
                // short label, including the disabled eraser. Retain the
                // original HWND names, tooltips, hit rectangles and IDs.
                const wchar_t* toolLabel = id == kButtonRedactBrush ? L"画笔" :
                    id == kButtonRedactRect ? L"矩形" :
                    id == kButtonRedactLasso ? L"套索" : L"橡皮擦";
                const int labelHeight = Ui(16);
                const int glyphHeight = std::min<int>(Ui(18), rect.bottom - rect.top - labelHeight);
                if (glyphHeight >= Ui(12) && rect.right - rect.left >= Ui(32)) {
                    const int contentTop = rect.top + (rect.bottom - rect.top - glyphHeight - labelHeight) / 2;
                    const RECT glyph{rect.left, contentTop, rect.right, contentTop + glyphHeight};
                    DrawToolbarGlyph(item->hDC, id, glyph, text, pressed);
                    RECT label{rect.left + Ui(1), glyph.bottom, rect.right - Ui(1), glyph.bottom + labelHeight};
                    DrawTextW(item->hDC, toolLabel, -1, &label,
                        DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                } else DrawToolbarGlyph(item->hDC, id, rect, text, pressed);
            } else {
                // Keep the lightweight Redact toolbar's horizontal projection.
                SIZE labelSize{};
                GetTextExtentPoint32W(item->hDC, caption, lstrlenW(caption), &labelSize);
                const int glyphWidth = Ui(22);
                const int contentWidth = glyphWidth + Ui(4) + labelSize.cx;
                if (caption[0] && rect.right - rect.left >= contentWidth + Ui(8)) {
                    const int left = (rect.left + rect.right - contentWidth) / 2;
                    const RECT glyph{left, rect.top, left + glyphWidth, rect.bottom};
                    DrawToolbarGlyph(item->hDC, id, glyph, text, pressed);
                    RECT label{glyph.right + Ui(4), rect.top, rect.right - Ui(3), rect.bottom};
                    DrawTextW(item->hDC, caption, -1, &label,
                        DT_LEFT | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
                } else DrawToolbarGlyph(item->hDC, id, rect, text, pressed);
            }
        } else if (!DrawToolbarGlyph(item->hDC, id, rect, text, pressed)) {
            RECT textRect = rect;
            // Keep text geometrically centered; do not apply the traditional
            // one-pixel pressed offset, which made 取消/确认 look misaligned.
            DrawTextW(item->hDC, caption, -1, &textRect,
                DT_CENTER | DT_VCENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
        }

        if (id == kButtonSave && settings_.autoSaveEdits) {
            const float radius = UiF(dirty_ ? 4.0f : 3.2f);
            const float dotX = static_cast<float>(rect.right - Ui(6));
            const float dotY = static_cast<float>(rect.top + Ui(6));
            const COLORREF haloColor = drawSurface ? background : baseColor;
            qiewer::editorshell::PaintSmoothCircle(
                item->hDC,
                dotX,
                dotY,
                radius + UiF(1.0f),
                dirty_ ? RGB(202, 126, 53) : RGB(211, 154, 95),
                true,
                haloColor,
                std::max(1.0f, UiF(1.0f)));
        }
        if (previousFont) SelectObject(item->hDC, previousFont);
        // Borderless secondary actions still need a keyboard focus cue. Do
        // not repaint a filled rounded surface over the text to draw it.
        if (enabled && (id != kButtonModeGuidanceHelp || normalGlyphState) &&
            (item->itemState & ODS_FOCUS) != 0 && (item->itemState & ODS_NOFOCUSRECT) == 0) {
            RECT focusRect = rect;
            InflateRect(&focusRect, -Ui(2), -Ui(2));
            if (focusRect.right > focusRect.left && focusRect.bottom > focusRect.top)
                DrawFocusRect(item->hDC, &focusRect);
        }
        return true;
    }

    static D2D1_COLOR_F PaletteColor(const fasticc::UiRgb& rgb, float alpha = 1.0f) noexcept {
        return D2D1::ColorF(rgb.Rf(), rgb.Gf(), rgb.Bf(), alpha);
    }

    static std::size_t HashSolidBrushColor(const D2D1_COLOR_F& color) noexcept {
        // Normalize -0.0f to +0.0f so equal D2D1_COLOR_F values always hash identically.
        const float channels[4] = {
            color.r == 0.0f ? 0.0f : color.r,
            color.g == 0.0f ? 0.0f : color.g,
            color.b == 0.0f ? 0.0f : color.b,
            color.a == 0.0f ? 0.0f : color.a
        };
        std::uint64_t lo = 0u;
        std::uint64_t hi = 0u;
        std::memcpy(&lo, channels, sizeof(lo));
        std::memcpy(&hi, channels + 2, sizeof(hi));
        std::uint64_t h = lo ^ (hi * 0x9E3779B97F4A7C15ull + 0xBF58476D1CE4E5B9ull);
        h = (h ^ (h >> 30u)) * 0xBF58476D1CE4E5B9ull;
        h = (h ^ (h >> 27u)) * 0x94D049BB133111EBull;
        h ^= (h >> 31u);
        return static_cast<std::size_t>(h);
    }

    D2D1_COLOR_F MapColorForTarget(const D2D1_COLOR_F& srgb) const noexcept {
        if (!swapChainIsHdr16F_) return srgb;
        return D2D1::ColorF(
            SrgbChannelToLinear(std::clamp(srgb.r, 0.0f, 1.0f)) * monitorSdrWhiteScale_,
            SrgbChannelToLinear(std::clamp(srgb.g, 0.0f, 1.0f)) * monitorSdrWhiteScale_,
            SrgbChannelToLinear(std::clamp(srgb.b, 0.0f, 1.0f)) * monitorSdrWhiteScale_,
            srgb.a);
    }

    ID2D1SolidColorBrush* GetCachedSolidColorBrush(const D2D1_COLOR_F& color) {
        if (!renderTarget_) return nullptr;
        std::optional<fasticc::ScopedPerformanceStage> brushTiming;
        if (UiResourceProfilingEnabled()) brushTiming.emplace(fasticc::PerformanceStage::UiBrushAcquire);
        constexpr std::size_t kMask = kSolidBrushHashCapacity - 1u;
        std::size_t slotIndex = HashSolidBrushColor(color) & kMask;
        for (std::size_t probe = 0u; probe < kSolidBrushHashCapacity; ++probe) {
            auto& slot = solidBrushSlots_[slotIndex];
            if (!slot.occupied) break;
            if (slot.color.r == color.r && slot.color.g == color.g &&
                slot.color.b == color.b && slot.color.a == color.a && slot.brush) {
                // Animated callers may temporarily change brush opacity. Reset it
                // whenever a cached brush is acquired so static UI never inherits
                // a previous frame's opacity.
                slot.brush->SetOpacity(1.0f);
                slot.brush->AddRef();
                return slot.brush;
            }
            slotIndex = (slotIndex + 1u) & kMask;
        }
        ID2D1SolidColorBrush* brush = nullptr;
        if (FAILED(renderTarget_->CreateSolidColorBrush(MapColorForTarget(color), &brush)) || !brush) return nullptr;
        // Keep this cache bounded. Dynamic user colours (for example the live
        // sampler) must never turn a convenience cache into an unbounded COM
        // resource store. Once full, return a normal caller-owned transient brush.
        if (solidBrushCount_ >= kMaxSolidBrushCacheEntries) {
            return brush;
        }
        auto& insertSlot = solidBrushSlots_[slotIndex];
        insertSlot.color = color;
        insertSlot.brush = brush;
        insertSlot.occupied = true;
        ++solidBrushCount_;
        brush->AddRef();
        return brush;
    }

    ID2D1SolidColorBrush* GetCachedSolidColorBrushWithOpacity(
        const D2D1_COLOR_F& color, float opacity) {
        // Keep shared brush Opacity at its invariant baseline (1.0f). Dynamic
        // transparency lives in the immutable cache key's colour alpha instead,
        // so two callers can safely hold the same RGB at different alpha levels.
        D2D1_COLOR_F stable = color;
        stable.a = std::clamp(color.a * opacity, 0.0f, 1.0f);
        return GetCachedSolidColorBrush(stable);
    }

    void ClearCachedSolidBrushes() {
        for (auto& slot : solidBrushSlots_) {
            if (slot.occupied) {
                SafeRelease(slot.brush);
                slot.occupied = false;
            }
        }
        solidBrushCount_ = 0u;
    }

    static LRESULT CALLBACK D2dCanvasStaticWndProc(
        HWND hwnd, UINT message, WPARAM wParam, LPARAM lParam) {
        auto* app = reinterpret_cast<ViewerApp*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        switch (message) {
            case WM_NCHITTEST:
                return HTTRANSPARENT;
            case WM_ERASEBKGND:
                return 1;
            case WM_PAINT: {
                PAINTSTRUCT ps{};
                BeginPaint(hwnd, &ps);
                EndPaint(hwnd, &ps);
                if (app && !app->inPaint_ && app->usingFlipModelPipeline_ &&
                    app->hwnd_ && !IsRectEmpty(&ps.rcPaint)) {
                    RedrawWindow(app->hwnd_, &ps.rcPaint, nullptr,
                        RDW_INVALIDATE | RDW_NOCHILDREN);
                }
                return 0;
            }
            case WM_NCDESTROY:
                SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
                if (app && app->d2dCanvasHwnd_ == hwnd) {
                    app->d2dCanvasHwnd_ = nullptr;
                    app->advancedPreviewHost_.SetBackdropWindow(nullptr);
                }
                return 0;
            default:
                return DefWindowProcW(hwnd, message, wParam, lParam);
        }
    }

    void SetMainWindowClipChildren(bool enable) noexcept {
        if (!hwnd_ || !IsWindow(hwnd_)) return;
        const LONG_PTR style = GetWindowLongPtrW(hwnd_, GWL_STYLE);
        const LONG_PTR updated = enable ? (style | WS_CLIPCHILDREN) : (style & ~WS_CLIPCHILDREN);
        if (updated != style) SetWindowLongPtrW(hwnd_, GWL_STYLE, updated);
    }

    bool EnsureD2dCanvasWindow(UINT width, UINT height) {
        if (!hwnd_ || !IsWindow(hwnd_)) return false;
        if (d2dCanvasHwnd_ && IsWindow(d2dCanvasHwnd_)) {
            if (!IsWindowVisible(d2dCanvasHwnd_)) {
                ShowWindow(d2dCanvasHwnd_, SW_SHOWNOACTIVATE);
            }
            advancedPreviewHost_.SetBackdropWindow(d2dCanvasHwnd_);
            return true;
        }
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = &ViewerApp::D2dCanvasStaticWndProc;
        wc.hInstance = instance_;
        wc.lpszClassName = L"QiewerD2dCanvas";
        if (!GetClassInfoExW(instance_, wc.lpszClassName, &wc)) {
            WNDCLASSEXW reg = wc;
            if (!RegisterClassExW(&reg) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) {
                return false;
            }
        }
        d2dCanvasHwnd_ = CreateWindowExW(
            WS_EX_NOPARENTNOTIFY,
            L"QiewerD2dCanvas",
            L"",
            WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS,
            0, 0, static_cast<int>(std::max(1u, width)), static_cast<int>(std::max(1u, height)),
            hwnd_, nullptr, instance_, nullptr);
        if (!d2dCanvasHwnd_) return false;
        SetWindowLongPtrW(d2dCanvasHwnd_, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(this));
        SetWindowPos(d2dCanvasHwnd_, HWND_BOTTOM, 0, 0,
            static_cast<int>(std::max(1u, width)), static_cast<int>(std::max(1u, height)),
            SWP_NOACTIVATE | SWP_NOREDRAW);
        advancedPreviewHost_.SetBackdropWindow(d2dCanvasHwnd_);
        lastD2dCanvasSize_ = {};
        lastD2dCanvasCutouts_.clear();
        return true;
    }

    void EnsureD2dCanvasBottomZOrder() noexcept {
        if (!usingFlipModelPipeline_ || !d2dCanvasHwnd_ || !IsWindow(d2dCanvasHwnd_)) return;
        if (GetWindow(d2dCanvasHwnd_, GW_HWNDNEXT) != nullptr) {
            SetWindowPos(d2dCanvasHwnd_, HWND_BOTTOM, 0, 0, 0, 0,
                SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOREDRAW);
        }
    }

    static RECT EditorShellPixelRect(const fasticc::ToolbarRectF& r, LONG clientW, LONG clientH) noexcept {
        RECT out{
            std::clamp<LONG>(static_cast<LONG>(std::lround(r.left)), 0, clientW),
            std::clamp<LONG>(static_cast<LONG>(std::lround(r.top)), 0, clientH),
            std::clamp<LONG>(static_cast<LONG>(std::lround(r.right)), 0, clientW),
            std::clamp<LONG>(static_cast<LONG>(std::lround(r.bottom)), 0, clientH)
        };
        if (out.right < out.left) out.right = out.left;
        if (out.bottom < out.top) out.bottom = out.top;
        return out;
    }

    void SyncD2dCanvasRegion() {
        if (!usingFlipModelPipeline_ || !d2dCanvasHwnd_ || !IsWindow(d2dCanvasHwnd_) ||
            !hwnd_ || !IsWindow(hwnd_)) {
            return;
        }
        RECT client{};
        if (!GetClientRect(hwnd_, &client)) return;
        const LONG clientW = std::max<LONG>(1, client.right - client.left);
        const LONG clientH = std::max<LONG>(1, client.bottom - client.top);

        const HWND advancedSurface = advancedPreviewHost_.SurfaceWindow();
        const RECT bounds{0, 0, clientW, clientH};
        auto& cutouts = d2dCanvasCutoutsScratch_;
        cutouts.clear();
        const LONG titleBarH = std::min<LONG>(clientH, CustomTitleBarHeightPx());
        if (titleBarH > 0) {
            cutouts.push_back(RECT{0, 0, clientW, titleBarH});
        }
        const bool gdiEditorChrome = EditorInspectorSurfaceVisible() && editWorkspacePresentationReady_ &&
            !toolbarSuppressedForLiveWindowResize_;
        RECT dockRects[3]{};
        int dockCount = 0;
        if (gdiEditorChrome) {
            const auto shell = CurrentEditorShellLayout();
            for (const auto& dock : {shell.rail, shell.inspector, shell.bottom}) {
                const RECT rc = EditorShellPixelRect(dock, clientW, clientH);
                if (rc.right > rc.left && rc.bottom > rc.top) {
                    dockRects[dockCount++] = rc;
                    cutouts.push_back(rc);
                }
            }
        }
        auto coveredByDock = [&](const RECT& rc) noexcept {
            for (int i = 0; i < dockCount; ++i) {
                if (rc.left >= dockRects[i].left && rc.top >= dockRects[i].top &&
                    rc.right <= dockRects[i].right && rc.bottom <= dockRects[i].bottom) {
                    return true;
                }
            }
            return false;
        };
        for (HWND child = GetWindow(hwnd_, GW_CHILD); child; child = GetWindow(child, GW_HWNDNEXT)) {
            if (child == d2dCanvasHwnd_ || child == advancedSurface) continue;
            if (!IsWindowVisible(child)) continue;
            RECT childRc{};
            if (!GetWindowRect(child, &childRc)) continue;
            MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&childRc), 2);
            RECT clipped{};
            if (IntersectRect(&clipped, &bounds, &childRc) &&
                clipped.right > clipped.left && clipped.bottom > clipped.top &&
                !coveredByDock(clipped)) {
                cutouts.push_back(clipped);
            }
        }

        const bool sizeChanged =
            lastD2dCanvasSize_.cx != clientW || lastD2dCanvasSize_.cy != clientH;
        bool cutoutsChanged = sizeChanged || cutouts.size() != lastD2dCanvasCutouts_.size();
        if (!cutoutsChanged) {
            for (std::size_t i = 0u; i < cutouts.size(); ++i) {
                if (!EqualRect(&cutouts[i], &lastD2dCanvasCutouts_[i])) {
                    cutoutsChanged = true;
                    break;
                }
            }
        }

        if (sizeChanged) {
            SetWindowPos(d2dCanvasHwnd_, HWND_BOTTOM, 0, 0, clientW, clientH,
                SWP_NOACTIVATE | SWP_NOREDRAW);
        } else {
            EnsureD2dCanvasBottomZOrder();
        }

        if (cutoutsChanged) {
            HRGN visible = CreateRectRgn(0, 0, clientW, clientH);
            if (visible) {
                for (const RECT& rc : cutouts) {
                    HRGN hole = CreateRectRgnIndirect(&rc);
                    if (hole) {
                        CombineRgn(visible, visible, hole, RGN_DIFF);
                        DeleteObject(hole);
                    }
                }
                if (SetWindowRgn(d2dCanvasHwnd_, visible, FALSE) == 0) {
                    DeleteObject(visible);
                } else {
                    lastD2dCanvasSize_ = {clientW, clientH};
                    lastD2dCanvasCutouts_ = cutouts;
                }
            }
        }
    }

    bool CurrentSourcePrefersWideGamutOrHdr() const noexcept {
        if (currentImage_ && currentImage_->usedEmbeddedIcc) return true;
        const std::wstring path = CurrentSourcePath();
        if (path.empty()) return false;
        if (IsRawExtension(path)) return true;
        return HasExtension(path, {
            L".png", L".tif", L".tiff", L".exr", L".hdr", L".pic",
            L".heic", L".heif", L".avif", L".psd", L".psb"});
    }

    bool CurrentSwapChainShouldUseHdr16F() noexcept {
        const int envHdr = EnvD2dHdrMode();
        if (envHdr == 0) return false;
        if (!HostMonitorUsesAdvancedColorD2d(hwnd_)) {
            hdr16FLatchedOnMonitor_ = false;
            return false;
        }
        if (envHdr == 1) {
            hdr16FLatchedOnMonitor_ = true;
            return true;
        }
        if (hdr16FLatchedOnMonitor_ || CurrentSourcePrefersWideGamutOrHdr()) {
            hdr16FLatchedOnMonitor_ = true;
            return true;
        }
        return false;
    }

    void UpdateHdrWhiteLevelMatrix() noexcept {
        if (!hdrWhiteLevelEffect_) return;
        const float s = monitorSdrWhiteScale_;
        const D2D1_MATRIX_5X4_F scaleMatrix = D2D1::Matrix5x4F(
            s, 0.0f, 0.0f, 0.0f,
            0.0f, s, 0.0f, 0.0f,
            0.0f, 0.0f, s, 0.0f,
            0.0f, 0.0f, 0.0f, 1.0f,
            0.0f, 0.0f, 0.0f, 0.0f);
        hdrWhiteLevelEffect_->SetValue(D2D1_COLORMATRIX_PROP_COLOR_MATRIX, scaleMatrix);
        hdrWhiteLevelEffect_->SetValue(D2D1_COLORMATRIX_PROP_ALPHA_MODE, D2D1_COLORMATRIX_ALPHA_MODE_PREMULTIPLIED);
        hdrWhiteLevelEffect_->SetValue(D2D1_COLORMATRIX_PROP_CLAMP_OUTPUT, FALSE);
    }

    void EnsureHdrBitmapEffects() {
        SafeRelease(hdrWhiteLevelEffect_);
        SafeRelease(hdrColorManagementEffect_);
        SafeRelease(hdrScRgbDestContext_);
        SafeRelease(hdrSrgbSourceContext_);
        if (!swapChainIsHdr16F_ || !d2dDeviceContext_) return;
        if (FAILED(d2dDeviceContext_->CreateColorContext(
                D2D1_COLOR_SPACE_SRGB, nullptr, 0u, &hdrSrgbSourceContext_)) ||
            FAILED(d2dDeviceContext_->CreateColorContext(
                D2D1_COLOR_SPACE_SCRGB, nullptr, 0u, &hdrScRgbDestContext_)) ||
            FAILED(d2dDeviceContext_->CreateEffect(
                CLSID_D2D1ColorManagement, &hdrColorManagementEffect_)) ||
            FAILED(d2dDeviceContext_->CreateEffect(
                CLSID_D2D1ColorMatrix, &hdrWhiteLevelEffect_))) {
            SafeRelease(hdrWhiteLevelEffect_);
            SafeRelease(hdrColorManagementEffect_);
            SafeRelease(hdrScRgbDestContext_);
            SafeRelease(hdrSrgbSourceContext_);
            return;
        }
        hdrColorManagementEffect_->SetValue(
            D2D1_COLORMANAGEMENT_PROP_SOURCE_COLOR_CONTEXT, hdrSrgbSourceContext_);
        hdrColorManagementEffect_->SetValue(
            D2D1_COLORMANAGEMENT_PROP_DESTINATION_COLOR_CONTEXT, hdrScRgbDestContext_);
        if (FAILED(hdrColorManagementEffect_->SetValue(
                D2D1_COLORMANAGEMENT_PROP_QUALITY, D2D1_COLORMANAGEMENT_QUALITY_BEST))) {
            hdrColorManagementEffect_->SetValue(
                D2D1_COLORMANAGEMENT_PROP_QUALITY, D2D1_COLORMANAGEMENT_QUALITY_NORMAL);
        }
        hdrWhiteLevelEffect_->SetInputEffect(0u, hdrColorManagementEffect_);
        UpdateHdrWhiteLevelMatrix();
    }

    HRESULT BindSwapChainBackBuffer() {
        if (!d2dDeviceContext_ || !d2dSwapChain_) return E_FAIL;
        SafeRelease(d2dTargetBitmap_);
        d2dDeviceContext_->SetTarget(nullptr);

        Microsoft::WRL::ComPtr<IDXGISurface> backBuffer;
        HRESULT hr = d2dSwapChain_->GetBuffer(0u, IID_PPV_ARGS(&backBuffer));
        if (FAILED(hr) || !backBuffer) return FAILED(hr) ? hr : E_FAIL;

        const DXGI_FORMAT pixelFormat = swapChainIsHdr16F_
            ? DXGI_FORMAT_R16G16B16A16_FLOAT
            : DXGI_FORMAT_B8G8R8A8_UNORM;
        const D2D1_BITMAP_PROPERTIES1 props = D2D1::BitmapProperties1(
            D2D1_BITMAP_OPTIONS_TARGET | D2D1_BITMAP_OPTIONS_CANNOT_DRAW,
            D2D1::PixelFormat(pixelFormat, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        hr = d2dDeviceContext_->CreateBitmapFromDxgiSurface(
            backBuffer.Get(), &props, &d2dTargetBitmap_);
        if (FAILED(hr) || !d2dTargetBitmap_) {
            SafeRelease(d2dTargetBitmap_);
            return FAILED(hr) ? hr : E_FAIL;
        }
        d2dDeviceContext_->SetTarget(d2dTargetBitmap_);
        d2dDeviceContext_->SetDpi(96.0f, 96.0f);
        d2dDeviceContext_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_GRAYSCALE);
        return S_OK;
    }

    void ReleaseSwapChainObjectsOnly() noexcept {
        if (d2dDeviceContext_) d2dDeviceContext_->SetTarget(nullptr);
        SafeRelease(hdrWhiteLevelEffect_);
        SafeRelease(hdrColorManagementEffect_);
        SafeRelease(hdrScRgbDestContext_);
        SafeRelease(hdrSrgbSourceContext_);
        SafeRelease(d2dTargetBitmap_);
        SafeRelease(d2dDeviceContext_);
        SafeRelease(d2dDevice_);
        if (d2dFrameLatencyWaitable_) {
            CloseHandle(d2dFrameLatencyWaitable_);
            d2dFrameLatencyWaitable_ = nullptr;
        }
        SafeRelease(d2dSwapChain_);
        SafeRelease(d3dContext_);
        SafeRelease(d3dDevice_);
        SafeRelease(legacyHwndRenderTarget_);
        SafeRelease(renderTarget_);
        usingFlipModelPipeline_ = false;
        swapChainIsHdr16F_ = false;
        d2dSwapChainFlags_ = 0u;
    }

    void DiscardDeviceResources(bool forTeardown) {
        if (compressionPreviewUpload_) {
            if (forTeardown) RetireCompressionPreviewUpload();
            else FailCompressionPreviewUpload();
        }
        cmykProofBitmap_.Reset();
        pdfNeighborTextures_ = {};
        for (auto& item : runningImagePanelWindows_) item.previewBitmap.reset();
        if (!forTeardown) {
            StopTemporaryGroupAnimation();
            StopTemporaryGroupGapAnimation();
            ResetTemporaryGroupPointerState(false);
        }
        ClearDeleteVisualStateResources();
        ReleaseCurrentImagePresentation();
        for (std::size_t paneIndex = 0u; paneIndex < compareSession_.PaneBitmap().size(); ++paneIndex) {
            ReleaseComparePanePresentation(paneIndex);
        }
        for (auto*& paneBitmap : compareSession_.InteractiveProxyBitmap()) SafeRelease(paneBitmap);
        for (auto*& paneBitmap : compareDifferenceBitmap_) SafeRelease(paneBitmap);
        SafeRelease(editDifferenceBitmap_);
        SafeRelease(editOriginalInspectBitmap_);
        SafeRelease(editorClippingOverlayBitmap_);
        SafeRelease(chromaPreviewBitmap_);
        SafeRelease(splitLensBitmap_);
        DiscardCollageGraphicsResources();
        SafeRelease(toolbarAnimationBitmap_);
        DestroyToolbarAnimationOverlay();
        SafeRelease(toolbarLiveResizeSnapshot_);
        SafeRelease(toolbarLayer_);
        ReleaseEditorChromeDcResources();
        SafeRelease(metadataHudLayer_);
        SafeRelease(chromaCheckerBrush_);
        SafeRelease(chromaCheckerBitmap_);
        SafeRelease(processingLogoGradientBrush_);
        ClearThumbnailBitmaps();
        for (ID2D1Bitmap* thumbnailBitmap : pdfRuntime_.TakeThumbnailBitmaps()) SafeRelease(thumbnailBitmap);
        CancelPendingForegroundPresentation();
        ClearGpuFrameCache();
        ClearCachedSolidBrushes();
        ReleaseSwapChainObjectsOnly();
    }

    HRESULT EnsureFlipModelSwapChain(UINT width, UINT height) {
        if (!d2dFactory_ || !EnsureD2dCanvasWindow(width, height)) return E_FAIL;

        const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
        const D3D_FEATURE_LEVEL level11Only[] = {D3D_FEATURE_LEVEL_11_0};
        D3D_FEATURE_LEVEL obtainedLevel = D3D_FEATURE_LEVEL_11_0;
        const UINT d3dFlags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;

        HRESULT hr = D3D11CreateDevice(
            nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, d3dFlags,
            levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
            &d3dDevice_, &obtainedLevel, &d3dContext_);
        if (hr == E_INVALIDARG) {
            hr = D3D11CreateDevice(
                nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, d3dFlags,
                level11Only, ARRAYSIZE(level11Only), D3D11_SDK_VERSION,
                &d3dDevice_, &obtainedLevel, &d3dContext_);
        }
        if (FAILED(hr) || !d3dDevice_) {
            SafeRelease(d3dContext_);
            SafeRelease(d3dDevice_);
            hr = D3D11CreateDevice(
                nullptr, D3D_DRIVER_TYPE_WARP, nullptr, d3dFlags,
                levels, ARRAYSIZE(levels), D3D11_SDK_VERSION,
                &d3dDevice_, &obtainedLevel, &d3dContext_);
            if (hr == E_INVALIDARG) {
                hr = D3D11CreateDevice(
                    nullptr, D3D_DRIVER_TYPE_WARP, nullptr, d3dFlags,
                    level11Only, ARRAYSIZE(level11Only), D3D11_SDK_VERSION,
                    &d3dDevice_, &obtainedLevel, &d3dContext_);
            }
        }
        if (FAILED(hr) || !d3dDevice_) {
            ReleaseSwapChainObjectsOnly();
            return FAILED(hr) ? hr : E_FAIL;
        }

        Microsoft::WRL::ComPtr<IDXGIDevice> dxgiDevice;
        Microsoft::WRL::ComPtr<IDXGIAdapter> dxgiAdapter;
        Microsoft::WRL::ComPtr<IDXGIFactory2> dxgiFactory2;
        hr = d3dDevice_->QueryInterface(IID_PPV_ARGS(&dxgiDevice));
        if (SUCCEEDED(hr) && dxgiDevice) hr = dxgiDevice->GetAdapter(&dxgiAdapter);
        if (SUCCEEDED(hr) && dxgiAdapter) hr = dxgiAdapter->GetParent(IID_PPV_ARGS(&dxgiFactory2));
        if (FAILED(hr) || !dxgiFactory2) {
            ReleaseSwapChainObjectsOnly();
            return FAILED(hr) ? hr : E_FAIL;
        }

        hr = d2dFactory_->CreateDevice(dxgiDevice.Get(), &d2dDevice_);
        if (SUCCEEDED(hr) && d2dDevice_) {
            hr = d2dDevice_->CreateDeviceContext(D2D1_DEVICE_CONTEXT_OPTIONS_NONE, &d2dDeviceContext_);
        }
        if (FAILED(hr) || !d2dDeviceContext_) {
            ReleaseSwapChainObjectsOnly();
            return FAILED(hr) ? hr : E_FAIL;
        }

        const bool wantHdr16F = CurrentSwapChainShouldUseHdr16F();
        monitorSdrWhiteScale_ = wantHdr16F ? QueryMonitorSdrWhiteScaleD2d(hwnd_) : 1.0f;

        auto createSwapChain = [&](DXGI_FORMAT format, UINT flags) -> HRESULT {
            SafeRelease(d2dSwapChain_);
            DXGI_SWAP_CHAIN_DESC1 scDesc{};
            scDesc.Width = std::max(1u, width);
            scDesc.Height = std::max(1u, height);
            scDesc.Format = format;
            scDesc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            scDesc.BufferCount = 2u;
            scDesc.SampleDesc.Count = 1u;
            scDesc.SampleDesc.Quality = 0u;
            scDesc.Scaling = DXGI_SCALING_STRETCH;
            scDesc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
            scDesc.AlphaMode = DXGI_ALPHA_MODE_IGNORE;
            scDesc.Flags = flags;
            return dxgiFactory2->CreateSwapChainForHwnd(
                d3dDevice_, d2dCanvasHwnd_, &scDesc, nullptr, nullptr, &d2dSwapChain_);
        };

        bool useHdr16F = wantHdr16F;
        d2dSwapChainFlags_ = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
        hr = createSwapChain(
            useHdr16F ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM,
            d2dSwapChainFlags_);
        if (FAILED(hr)) {
            d2dSwapChainFlags_ = 0u;
            hr = createSwapChain(
                useHdr16F ? DXGI_FORMAT_R16G16B16A16_FLOAT : DXGI_FORMAT_B8G8R8A8_UNORM,
                0u);
        }
        if (FAILED(hr) && useHdr16F) {
            useHdr16F = false;
            monitorSdrWhiteScale_ = 1.0f;
            d2dSwapChainFlags_ = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;
            hr = createSwapChain(DXGI_FORMAT_B8G8R8A8_UNORM, d2dSwapChainFlags_);
            if (FAILED(hr)) {
                d2dSwapChainFlags_ = 0u;
                hr = createSwapChain(DXGI_FORMAT_B8G8R8A8_UNORM, 0u);
            }
        }
        if (FAILED(hr) || !d2dSwapChain_) {
            ReleaseSwapChainObjectsOnly();
            return FAILED(hr) ? hr : E_FAIL;
        }

        dxgiFactory2->MakeWindowAssociation(hwnd_, DXGI_MWA_NO_ALT_ENTER);

        if (useHdr16F) {
            bool colorSpaceOk = false;
            Microsoft::WRL::ComPtr<IDXGISwapChain3> swap3;
            if (SUCCEEDED(d2dSwapChain_->QueryInterface(IID_PPV_ARGS(&swap3))) && swap3) {
                UINT support = 0u;
                if (SUCCEEDED(swap3->CheckColorSpaceSupport(
                        DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709, &support)) &&
                    (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) != 0u &&
                    SUCCEEDED(swap3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709))) {
                    colorSpaceOk = true;
                }
            }
            if (!colorSpaceOk) {
                useHdr16F = false;
                monitorSdrWhiteScale_ = 1.0f;
                hr = createSwapChain(DXGI_FORMAT_B8G8R8A8_UNORM, d2dSwapChainFlags_);
                if (FAILED(hr) || !d2dSwapChain_) {
                    ReleaseSwapChainObjectsOnly();
                    return FAILED(hr) ? hr : E_FAIL;
                }
            }
        }
        if (!useHdr16F) {
            Microsoft::WRL::ComPtr<IDXGISwapChain3> swap3;
            if (SUCCEEDED(d2dSwapChain_->QueryInterface(IID_PPV_ARGS(&swap3))) && swap3) {
                UINT support = 0u;
                if (SUCCEEDED(swap3->CheckColorSpaceSupport(
                        DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709, &support)) &&
                    (support & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) != 0u) {
                    swap3->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709);
                }
            }
        }

        if ((d2dSwapChainFlags_ & DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT) != 0u) {
            Microsoft::WRL::ComPtr<IDXGISwapChain2> swap2;
            if (SUCCEEDED(d2dSwapChain_->QueryInterface(IID_PPV_ARGS(&swap2))) && swap2) {
                swap2->SetMaximumFrameLatency(2u);
                d2dFrameLatencyWaitable_ = swap2->GetFrameLatencyWaitableObject();
            }
        }

        swapChainIsHdr16F_ = useHdr16F;
        hr = BindSwapChainBackBuffer();
        if (FAILED(hr)) {
            ReleaseSwapChainObjectsOnly();
            return hr;
        }
        EnsureHdrBitmapEffects();
        hr = d2dDeviceContext_->QueryInterface(IID_PPV_ARGS(&renderTarget_));
        if (FAILED(hr) || !renderTarget_) {
            ReleaseSwapChainObjectsOnly();
            return FAILED(hr) ? hr : E_FAIL;
        }
        usingFlipModelPipeline_ = true;
        SetMainWindowClipChildren(false);
        SyncD2dCanvasRegion();
        return S_OK;
    }

    HRESULT EnsureRenderTarget() {
        if (renderTarget_) {
            return S_OK;
        }

        RECT client{};
        GetClientRect(hwnd_, &client);
        const UINT width = std::max<LONG>(1, client.right - client.left);
        const UINT height = std::max<LONG>(1, client.bottom - client.top);

        if (!EnvD2dPipelineRequestsLegacy() && SUCCEEDED(EnsureFlipModelSwapChain(width, height))) {
            return S_OK;
        }

        SetMainWindowClipChildren(true);
        advancedPreviewHost_.SetBackdropWindow(nullptr);
        if (d2dCanvasHwnd_ && IsWindow(d2dCanvasHwnd_)) {
            ShowWindow(d2dCanvasHwnd_, SW_HIDE);
        }
        usingFlipModelPipeline_ = false;
        swapChainIsHdr16F_ = false;
        monitorSdrWhiteScale_ = 1.0f;

        const HRESULT hr = d2dFactory_->CreateHwndRenderTarget(
            D2D1::RenderTargetProperties(
                D2D1_RENDER_TARGET_TYPE_DEFAULT,
                D2D1::PixelFormat(DXGI_FORMAT_UNKNOWN, D2D1_ALPHA_MODE_UNKNOWN),
                0.0f,
                0.0f,
                D2D1_RENDER_TARGET_USAGE_NONE,
                D2D1_FEATURE_LEVEL_DEFAULT),
            D2D1::HwndRenderTargetProperties(hwnd_, D2D1::SizeU(width, height), D2D1_PRESENT_OPTIONS_RETAIN_CONTENTS),
            &legacyHwndRenderTarget_);
        if (SUCCEEDED(hr) && legacyHwndRenderTarget_) {
            legacyHwndRenderTarget_->SetDpi(96.0f, 96.0f);
            legacyHwndRenderTarget_->SetTextAntialiasMode(D2D1_TEXT_ANTIALIAS_MODE_CLEARTYPE);
            renderTarget_ = legacyHwndRenderTarget_;
            renderTarget_->AddRef();
        }
        return hr;
    }

    void ResizeRenderTarget(UINT width, UINT height) {
        if (!renderTarget_ || width == 0u || height == 0u) return;
        const UINT safeW = std::max(1u, width);
        const UINT safeH = std::max(1u, height);
        if (usingFlipModelPipeline_ && d2dSwapChain_ && d2dDeviceContext_) {
            const D2D1_SIZE_U current = d2dTargetBitmap_
                ? d2dTargetBitmap_->GetPixelSize()
                : D2D1::SizeU(0u, 0u);
            if (current.width == safeW && current.height == safeH) {
                SyncD2dCanvasRegion();
                return;
            }
            d2dDeviceContext_->SetTarget(nullptr);
            SafeRelease(d2dTargetBitmap_);
            const HRESULT hr = d2dSwapChain_->ResizeBuffers(
                0u, safeW, safeH, DXGI_FORMAT_UNKNOWN, d2dSwapChainFlags_);
            if (hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET ||
                FAILED(hr) || FAILED(BindSwapChainBackBuffer())) {
                DiscardDeviceResources(false);
                PostMessageW(hwnd_, kMessageReloadBitmap, 0, 0);
                return;
            }
            SafeRelease(metadataHudLayer_);
            SyncD2dCanvasRegion();
            return;
        }
        if (legacyHwndRenderTarget_) {
            const D2D1_SIZE_U current = legacyHwndRenderTarget_->GetPixelSize();
            if (current.width != safeW || current.height != safeH) {
                legacyHwndRenderTarget_->Resize(D2D1::SizeU(safeW, safeH));
                SafeRelease(metadataHudLayer_);
            }
        }
    }

    bool IsInteractivePresentation() const noexcept {
        const bool compareInfoAnimating = std::any_of(
            compareInfoExpansionAnimating_.begin(), compareInfoExpansionAnimating_.end(),
            [](bool animating) { return animating; });
        return zoomAnimating_ || panning_ || compareSession_.Panning() ||
            windowMoveSizeActive_ || liveWindowResizeActive_ ||
            rotationVisualActive_ || flipVisualActive_ || normalRectVisualActive_ ||
            toolbarAutoHideAnimating_ || compareEnterVisualActive_ || compressionResultRevealActive_ ||
            editWorkspaceEnterVisualActive_ || editWorkspaceExitVisualActive_ ||
            temporaryGroupAnimationActive_ || temporaryGroupGapAnimationActive_ ||
            compareDropPreviewAnimating_ || edgeCompareCommitFadeActive_ ||
            modeGuidancePopupAnimating_ || currentImageInfoExpansionAnimating_ || compareInfoAnimating ||
            thumbnailSidebarAnimationActive_ || pdfSelectionTransitionActive_ ||
            NormalThumbnailBrowserTransitionAnimating() || CompareThumbnailBrowserTransitionAnimating() ||
            deleteVisualState_ == DeleteVisualState::ExitAnimating;
    }

    D2D1_INTERPOLATION_MODE ResolveD2dInterpolation(
        UINT srcW, UINT srcH, D2D1_RECT_F& destination,
        bool isProxy, bool isInteractive, bool forceLinear = false) const noexcept {
        if (forceLinear) return D2D1_INTERPOLATION_MODE_LINEAR;
        const float destW = destination.right - destination.left;
        const float destH = destination.bottom - destination.top;
        if (!isProxy && srcW > 0u && srcH > 0u &&
            std::fabs(destW - static_cast<float>(srcW)) < 0.5f &&
            std::fabs(destH - static_cast<float>(srcH)) < 0.5f) {
            destination.left = std::round(destination.left);
            destination.top = std::round(destination.top);
            destination.right = destination.left + static_cast<float>(srcW);
            destination.bottom = destination.top + static_cast<float>(srcH);
            return D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR;
        }
        const float scaleX = srcW > 0u ? destW / static_cast<float>(srcW) : 1.0f;
        const float scaleY = srcH > 0u ? destH / static_cast<float>(srcH) : 1.0f;
        const float scale = std::min(scaleX, scaleY);
        if (!isProxy && (scale >= 3.0f || pixelSharpMode_)) {
            return D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR;
        }
        if (!isInteractive && scale < 0.999f) {
            return D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC;
        }
        return D2D1_INTERPOLATION_MODE_LINEAR;
    }

    void DrawBitmapScaled(
        ID2D1Bitmap* bitmap,
        const D2D1_RECT_F& destination,
        float opacity = 1.0f,
        D2D1_INTERPOLATION_MODE interpolation = D2D1_INTERPOLATION_MODE_LINEAR,
        const D2D1_RECT_F* sourceRect = nullptr) {
        if (!renderTarget_ || !bitmap || opacity <= 0.0f) return;
        if (destination.right <= destination.left || destination.bottom <= destination.top) return;

        if (d2dDeviceContext_ && usingFlipModelPipeline_) {
            if (swapChainIsHdr16F_ && hdrColorManagementEffect_ && hdrWhiteLevelEffect_) {
                const D2D1_SIZE_U px = bitmap->GetPixelSize();
                const D2D1_RECT_F src = sourceRect
                    ? *sourceRect
                    : D2D1::RectF(0.0f, 0.0f, static_cast<float>(px.width), static_cast<float>(px.height));
                const float srcW = src.right - src.left;
                const float srcH = src.bottom - src.top;
                if (srcW <= 0.0f || srcH <= 0.0f) return;
                hdrColorManagementEffect_->SetInput(0u, bitmap);
                Microsoft::WRL::ComPtr<ID2D1Image> outputImage;
                hdrWhiteLevelEffect_->GetOutput(&outputImage);
                if (outputImage) {
                    D2D1_MATRIX_3X2_F savedTransform{};
                    d2dDeviceContext_->GetTransform(&savedTransform);
                    const float sx = (destination.right - destination.left) / srcW;
                    const float sy = (destination.bottom - destination.top) / srcH;
                    const D2D1_MATRIX_3X2_F drawTransform =
                        D2D1::Matrix3x2F::Scale(sx, sy) *
                        D2D1::Matrix3x2F::Translation(destination.left, destination.top);
                    d2dDeviceContext_->SetTransform(drawTransform * savedTransform);
                    const bool pushedLayer = opacity < 0.999f;
                    if (pushedLayer) {
                        d2dDeviceContext_->PushLayer(
                            D2D1::LayerParameters1(
                                D2D1::InfiniteRect(), nullptr,
                                D2D1_ANTIALIAS_MODE_ALIASED,
                                D2D1::IdentityMatrix(), opacity),
                            nullptr);
                    }
                    d2dDeviceContext_->DrawImage(outputImage.Get(), nullptr, &src, interpolation);
                    if (pushedLayer) {
                        d2dDeviceContext_->PopLayer();
                    }
                    d2dDeviceContext_->SetTransform(savedTransform);
                }
                hdrColorManagementEffect_->SetInput(0u, nullptr);
                return;
            }
            d2dDeviceContext_->DrawBitmap(
                bitmap, &destination, opacity, interpolation, sourceRect, nullptr);
            return;
        }

        const D2D1_BITMAP_INTERPOLATION_MODE legacyMode =
            interpolation == D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                ? D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                : D2D1_BITMAP_INTERPOLATION_MODE_LINEAR;
        renderTarget_->DrawBitmap(bitmap, destination, opacity, legacyMode, sourceRect);
    }

    bool BuildBlackWhitePreviewPixels(
        UINT width,
        UINT height,
        const std::vector<BYTE>& normalDisplayPixels,
        const std::vector<BYTE>* srgbPixels,
        std::vector<BYTE>& output) {
        output.clear();
        if (!blackWhitePreview_) return false;
        const std::uint64_t required64 = static_cast<std::uint64_t>(width) * height * 4ull;
        if (required64 == 0u || required64 > std::numeric_limits<std::size_t>::max()) return false;
        const std::size_t required = static_cast<std::size_t>(required64);
        const bool haveSrgb = srgbPixels && srgbPixels->size() >= required;
        const auto& source = haveSrgb ? *srgbPixels : normalDisplayPixels;
        if (source.size() < required ||
            !fasticc::ConvertPremultipliedBgraToOklchGray(source, width, height, output)) {
            output.clear();
            return false;
        }

        // Preserve the existing monitor-color-management contract. The OKLCH
        // neutralization is performed in sRGB when source sRGB pixels exist,
        // then that neutral preview is transformed for the active monitor.
        if (haveSrgb && wicFactory_) {
            std::vector<BYTE> managed;
            const HRESULT hr = ConvertSrgbPixelsForMonitor(
                wicFactory_, width, height, output, monitorProfilePath_, managed);
            if (SUCCEEDED(hr) && managed.size() >= required) output.swap(managed);
        }
        return output.size() >= required;
    }

    void HandleAnimationColorWindowReady(AnimationColorWindowAsyncResult* rawResult) {
        std::unique_ptr<AnimationColorWindowAsyncResult> result(rawResult);
        if (!result || result->generation != animationColorWindowGeneration_.load() ||
            !currentImage_ || result->image.get() != currentImage_.get() ||
            _wcsicmp(result->profilePath.c_str(), monitorProfilePath_.c_str()) != 0) {
            return;
        }
        const auto cacheOwner = animationDisplayCacheOwner_.lock();
        if (cacheOwner.get() != currentImage_.get()) {
            animationDisplayCacheOwner_ = currentImage_;
            animationDisplayFrameCache_.clear();
            animationDisplayFrameLru_.clear();
        }
        for (auto& frame : result->frames) {
            if (frame.second.empty()) continue;
            animationDisplayFrameCache_[frame.first] = std::move(frame.second);
            animationDisplayFrameLru_.erase(
                std::remove(animationDisplayFrameLru_.begin(), animationDisplayFrameLru_.end(), frame.first),
                animationDisplayFrameLru_.end());
            animationDisplayFrameLru_.push_back(frame.first);
        }
        const std::size_t cacheLimit = std::max<std::size_t>(1u,
            ManagedAnimationFrameCacheLimit(
                currentImage_->width, currentImage_->height,
                currentImage_->animationSrgbFrames.size()));
        while (animationDisplayFrameLru_.size() > cacheLimit) {
            const std::size_t victim = animationDisplayFrameLru_.front();
            animationDisplayFrameLru_.pop_front();
            animationDisplayFrameCache_.erase(victim);
        }
        InvalidateImageViewport();
    }

    void QueueAnimationColorWindow(
        const std::shared_ptr<DecodedImage>& image,
        std::size_t currentFrame) {
        if (!image || !image->IsAnimated() || image->animationSrgbFrames.empty() ||
            monitorProfilePath_.empty() || shuttingDown_.load(std::memory_order_acquire)) return;
        ReapFinishedThread(animationColorWindowThread_);
        if (animationColorWindowThread_.joinable()) return;
        const std::wstring profile = monitorProfilePath_;
        const std::uint64_t generation = ++animationColorWindowGeneration_;
        try {
            animationColorWindowThread_ = std::thread([this, image, currentFrame, profile, generation]() {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Background);
                const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                IWICImagingFactory* factory = nullptr;
                CoCreateInstance(
                    CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                    IID_PPV_ARGS(&factory));
                auto result = std::make_unique<AnimationColorWindowAsyncResult>();
                result->generation = generation;
                result->profilePath = profile;
                result->image = image;
                if (factory) {
                    const std::size_t frameCount = image->animationSrgbFrames.size();
                    const std::size_t limit = ManagedAnimationFrameCacheLimit(
                        image->width, image->height, frameCount);
                    const std::size_t anchor = std::min(currentFrame, frameCount - 1u);
                    const std::size_t half = limit / 2u;
                    const std::size_t start = std::min(
                        anchor > half ? anchor - half : 0u,
                        frameCount > limit ? frameCount - limit : 0u);
                    const std::size_t end = std::min(frameCount, start + limit);
                    const auto cancelled = [this, generation]() {
                        return shuttingDown_.load(std::memory_order_acquire) ||
                            animationColorWindowGeneration_.load(std::memory_order_acquire) != generation;
                    };
                    for (std::size_t index = start; index < end && !cancelled(); ++index) {
                        std::vector<BYTE> converted;
                        const HRESULT hr = ConvertSrgbPixelsForMonitor(
                            factory, image->width, image->height,
                            image->animationSrgbFrames[index], profile, converted, cancelled);
                        if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) break;
                        if (SUCCEEDED(hr) && hr != S_FALSE && !converted.empty()) {
                            result->frames.emplace_back(index, std::move(converted));
                        }
                    }
                }
                ClearWorkerColorContextCache();
                SafeRelease(factory);
                if (SUCCEEDED(comHr)) CoUninitialize();
                if (shuttingDown_.load(std::memory_order_acquire) ||
                    animationColorWindowGeneration_.load(std::memory_order_acquire) != generation) return;
                const HWND owner = hwnd_;
                if (owner && IsWindow(owner) && PostMessageW(
                        owner, kMessageAnimationColorWindowReady, 0,
                        reinterpret_cast<LPARAM>(result.get()))) {
                    result.release();
                }
            });
        } catch (...) {
            ++animationColorWindowGeneration_;
        }
    }

    const std::vector<BYTE>& CurrentFramePixels() {
        static const std::vector<BYTE> empty;
        if (!currentImage_) return empty;

        const std::vector<BYTE>* srgb = nullptr;
        const std::vector<BYTE>* normal = nullptr;
        if (currentImage_->IsAnimated()) {
            const size_t index = std::min(
                currentAnimationFrame_, currentImage_->animationSrgbFrames.size() - 1);
            srgb = &currentImage_->animationSrgbFrames[index];
            if (currentImage_->animationDisplayFrames.size() == currentImage_->animationSrgbFrames.size() &&
                !currentImage_->animationDisplayFrames[index].empty()) {
                normal = &currentImage_->animationDisplayFrames[index];
            } else if (monitorProfilePath_.empty() || !wicFactory_) {
                normal = srgb;
            } else {
                // Do not duplicate the whole animation just for monitor color
                // management. Cache only the current/recent display frames.
                const auto cacheOwner = animationDisplayCacheOwner_.lock();
                if (cacheOwner.get() != currentImage_.get()) {
                    animationDisplayCacheOwner_ = currentImage_;
                    animationDisplayFrameCache_.clear();
                    animationDisplayFrameLru_.clear();
                }
                auto cached = animationDisplayFrameCache_.find(index);
                if (cached == animationDisplayFrameCache_.end()) {
                    // Never color-convert an animation frame on the UI/paint lane.
                    // Draw the sRGB frame immediately and fill a bounded monitor-
                    // managed window on a background worker.
                    normal = srgb;
                    QueueAnimationColorWindow(currentImage_, index);
                } else {
                    animationDisplayFrameLru_.erase(
                        std::remove(animationDisplayFrameLru_.begin(), animationDisplayFrameLru_.end(), index),
                        animationDisplayFrameLru_.end());
                    animationDisplayFrameLru_.push_back(index);
                    normal = &cached->second;
                }
            }
        } else {
            animationDisplayCacheOwner_.reset();
            animationDisplayFrameCache_.clear();
            animationDisplayFrameLru_.clear();
            srgb = currentImage_->srgbPixels.empty() ? nullptr : &currentImage_->srgbPixels;
            normal = currentImage_->displayPixels.empty()
                ? &currentImage_->srgbPixels
                : &currentImage_->displayPixels;
        }
        if (!normal || normal->empty()) return empty;
        if (blackWhitePreview_ && BuildBlackWhitePreviewPixels(
                currentImage_->width, currentImage_->height, *normal, srgb,
                blackWhiteFrameScratch_)) {
            return blackWhiteFrameScratch_;
        }
        return *normal;
    }

    UINT UiAnimationTickMs() const {
        return uiMotionRuntime_.TickIntervalMs(hwnd_);
    }

    UINT UiAnimationTickUs() const {
        return uiMotionRuntime_.TickIntervalUs(hwnd_);
    }

    void InvalidateImageViewportOnly() {
        if (!hwnd_) return;
        const RECT viewport = ImagePresentationInvalidationRect();
        if (usingFlipModelPipeline_) {
            RedrawWindow(hwnd_, &viewport, nullptr, RDW_INVALIDATE | RDW_NOCHILDREN);
        } else {
            InvalidateRect(hwnd_, &viewport, FALSE);
        }
    }

    void StopGifAnimation(bool resetFrame = true) {
        KillTimer(hwnd_, kGifTimerId); // clean up timers created by older sessions
        animationTicker_.Stop();
        animationTimerFallback_ = false;
        animationTimeline_ = {};
        animationClockOffsetMs_ = 0u;
        if (resetFrame) {
            currentAnimationFrame_ = 0u;
            animationPaused_ = false;
        }
    }

    void StartGifAnimation(bool preserveCurrentFrame = false) {
        const size_t requestedFrame = preserveCurrentFrame ? currentAnimationFrame_ : 0u;
        StopGifAnimation(!preserveCurrentFrame);
        animationPaused_ = false;
        if (!currentImage_ || !currentImage_->IsAnimated()) return;
        animationTimeline_ = fasticc::BuildAnimationTimeline(currentImage_->animationDelaysMs);
        if (animationTimeline_.cycleMs == 0 || animationTimeline_.frameEndMs.size() !=
            currentImage_->animationSrgbFrames.size()) {
            return;
        }
        currentAnimationFrame_ = std::min(requestedFrame, currentImage_->animationSrgbFrames.size() - 1u);
        if (preserveCurrentFrame && currentAnimationFrame_ > 0u) {
            animationClockOffsetMs_ = animationTimeline_.frameEndMs[currentAnimationFrame_ - 1u];
        } else {
            animationClockOffsetMs_ = 0u;
        }
        QueryPerformanceCounter(&animationClockOrigin_);
        if (windowMinimized_) {
            resumeGifAfterMinimize_ = true;
            return;
        }
        UINT minimumDelay = 100u;
        for (UINT delay : currentImage_->animationDelaysMs) {
            if (delay > 0u) minimumDelay = std::min(minimumDelay, delay);
        }
        const UINT interval = std::clamp<UINT>(
            std::min(UiAnimationTickMs(), std::max<UINT>(4u, minimumDelay / 2u)), 4u, 16u);
        // QPC and the cumulative frame timeline determine the exact frame, so
        // delayed UI work drops stale frames instead of slowing the animation.
        if (!StartAnimationTicker(interval)) {
            animationTimeline_ = {};
            animationClockOffsetMs_ = 0u;
        }
    }

    bool StartAnimationTicker(UINT interval) {
        if (animationTicker_.Start(hwnd_, kMessageAnimationTick, interval)) return true;
        animationTimerFallback_ = SetTimer(hwnd_, kGifTimerId, interval, nullptr) != 0u;
        return animationTimerFallback_;
    }

    bool ComparePaneCanAnimate(int pane) const {
        const auto index = CompareStorageIndexForPane(pane);
        const auto& image = compareSession_.PaneImage()[index];
        return image && image->IsAnimated() && compareSession_.PaneBitmap()[index] &&
            image->animationDelaysMs.size() == image->animationSrgbFrames.size();
    }

    void EnsureCompareAnimationTicker() {
        if (workspaceMode_ != WorkspaceMode::Compare || windowMinimized_ ||
            animationTicker_.Running() || animationTimerFallback_) return;
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            if (ComparePaneCanAnimate(pane)) {
                StartAnimationTicker(std::min<UINT>(UiAnimationTickMs(), 16u));
                return;
            }
        }
    }

    void LoadCurrentHdrAsCompareOriginal(const std::wstring& path) {
        previewGestureOverlay_.reset();
        advancedPreviewHost_.LeaveAdvanced();
        const int activePane = compareSession_.ActivePane();
        StartCompareLoadForRole(FileImageLoadSource(path), CompareRole::Original, CompareLoadReason::ManualOpen);
        compareSession_.SetActivePane(activePane);
    }

    void AttachCurrentCompareOriginalPresentation(std::size_t index) {
        bitmap_->AddRef();
        compareSession_.PaneBitmap()[index] = bitmap_;
        compareTiledPresentation_[index].ShareFrom(normalTiledPresentation_);
        StopGifAnimation(false);
        const auto& path = compareSession_.PanePath()[index];
        if (currentImage_->animationSource && currentImage_->displayProxy && !currentImage_->IsAnimated() &&
            !path.empty()) {
            // Compare can open while Browse is still showing its prefetched first frame.
            StartCompareLoadForRole(FileImageLoadSource(path), CompareRole::Original, CompareLoadReason::ManualOpen);
        }
    }

    void AdvanceCompareAnimationFrames() {
        const ULONGLONG now = GetTickCount64();
        bool active = false;
        bool changed = false;
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            if (!ComparePaneCanAnimate(pane)) continue;
            const auto index = CompareStorageIndexForPane(pane);
            const auto& image = *compareSession_.PaneImage()[index];
            auto* bitmap = compareSession_.PaneBitmap()[index];
            auto& playback = compareAnimation_[index];
            const bool newBitmap = playback.bitmap != bitmap;
            if (newBitmap) {
                playback.bitmap = bitmap;
                playback.timeline = fasticc::BuildAnimationTimeline(image.animationDelaysMs);
                playback.startedAt = now;
            }
            active = true;
            const auto frame = fasticc::ResolveAnimationClockTarget(now - playback.startedAt, playback.timeline, true).frameIndex;
            if (!newBitmap && playback.frame == frame) continue;
            const auto& pixels = image.animationDisplayFrames.size() == image.animationSrgbFrames.size() &&
                !image.animationDisplayFrames[frame].empty()
                ? image.animationDisplayFrames[frame] : image.animationSrgbFrames[frame];
            if (FAILED(CopyAnimationPresentationPixels(
                    bitmap, compareTiledPresentation_[index], image.width, pixels))) {
                playback.bitmap = nullptr;
                continue;
            }
            playback.frame = frame;
            if (bitmap == bitmap_) currentAnimationFrame_ = frame;
            changed = true;
            if (!compareCurtainActive_ && !colorSamplerActive_ && !compareEnterVisualActive_) {
                InvalidateComparePane(pane);
            }
        }
        if (!active) StopGifAnimation(false);
        if (!changed) return;
        if (colorSamplerActive_) {
            UpdateCompareColorSampler(colorSamplerLastPoint_.x, colorSamplerLastPoint_.y, false);
        }
        if (compareCurtainActive_ || colorSamplerActive_ || compareEnterVisualActive_) {
            InvalidateVisibleComparePanes();
        }
    }

    bool StandaloneAnimationActive() const noexcept {
        return workspaceMode_ == WorkspaceMode::Normal && !SequenceActive() &&
            currentImage_ && currentImage_->IsAnimated();
    }

    bool PresentCurrentAnimationFrame() {
        if (!currentImage_ || !currentImage_->IsAnimated() || !bitmap_ ||
            currentAnimationFrame_ >= currentImage_->animationSrgbFrames.size()) return false;
        const auto& pixels = CurrentFramePixels();
        HRESULT hr = CopyAnimationPresentationPixels(bitmap_, normalTiledPresentation_, currentImage_->width, pixels);
        if (FAILED(hr)) hr = RecreateD2DBitmap();
        if (SUCCEEDED(hr)) InvalidateImageViewportOnly();
        return SUCCEEDED(hr);
    }

    void ToggleGifPlayback() {
        if (!StandaloneAnimationActive()) return;
        if (!animationPaused_) {
            StopGifAnimation(false);
            animationPaused_ = true;
            ShowActionToast(L"动画已暂停");
        } else {
            StartGifAnimation(true);
            ShowActionToast(L"动画继续播放");
        }
        UpdateToolbarState();
    }

    void StepGifFrame(int direction) {
        if (!StandaloneAnimationActive() || direction == 0) return;
        StopGifAnimation(false);
        animationPaused_ = true;
        const std::size_t frameCount = currentImage_->animationSrgbFrames.size();
        if (direction < 0) {
            currentAnimationFrame_ = currentAnimationFrame_ == 0u ? frameCount - 1u : currentAnimationFrame_ - 1u;
        } else {
            currentAnimationFrame_ = (currentAnimationFrame_ + 1u) % frameCount;
        }
        PresentCurrentAnimationFrame();
        ShowToast(L"帧 " + std::to_wstring(currentAnimationFrame_ + 1u) + L" / " + std::to_wstring(frameCount));
    }

    void ExportCurrentAnimationFrame() {
        if (!StandaloneAnimationActive() || !wicFactory_ ||
            currentAnimationFrame_ >= currentImage_->animationSrgbFrames.size()) return;
        std::wstring suggested = std::filesystem::path(CurrentSourcePath()).stem().wstring();
        if (suggested.empty()) suggested = L"animation";
        suggested += L"_frame_" + std::to_wstring(currentAnimationFrame_ + 1u) + L".png";
        wchar_t fileBuffer[32768]{};
        wcsncpy_s(fileBuffer, std::size(fileBuffer), suggested.c_str(), _TRUNCATE);
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = hwnd_;
        dialog.lpstrTitle = L"导出当前动画帧";
        dialog.lpstrFile = fileBuffer;
        dialog.nMaxFile = static_cast<DWORD>(std::size(fileBuffer));
        dialog.lpstrFilter = L"PNG 图片 (*.png)\0*.png\0\0";
        dialog.lpstrDefExt = L"png";
        dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetSaveFileNameW(&dialog)) return;

        DecodedImage frame{};
        frame.width = currentImage_->width;
        frame.height = currentImage_->height;
        frame.sourceWidth = currentImage_->sourceWidth;
        frame.sourceHeight = currentImage_->sourceHeight;
        frame.srgbPixels = currentImage_->animationSrgbFrames[currentAnimationFrame_];
        const DWORD attributes = GetFileAttributesW(fileBuffer);
        const FileIdentityRecord targetIdentity = attributes != INVALID_FILE_ATTRIBUTES
            ? QueryFileIdentity(fileBuffer, fasticc::FileIdentityQuerySite::WriteBoundary)
            : FileIdentityRecord{};
        if (attributes != INVALID_FILE_ATTRIBUTES && !targetIdentity.valid) {
            ShowToast(L"无法确认覆盖目标，当前帧未导出", fasticc::UiToastKind::WarningOrError);
            return;
        }
        std::wstring error;
        if (SaveImageToChosenPath(frame, fileBuffer, GUID_ContainerFormatPng,
                CurrentSourcePath(), &error, wicFactory_, nullptr, {},
                targetIdentity.valid ? &targetIdentity : nullptr, 100, true, 0u)) {
            ShowActionToast(L"当前帧已导出");
        } else {
            ShowCenteredMessageBox(hwnd_, error.c_str(), L"当前帧导出", MB_OK | MB_ICONWARNING);
        }
    }

    void AdvanceGifFrame() {
        if (windowMinimized_) return;
        if (workspaceMode_ == WorkspaceMode::Compare) {
            AdvanceCompareAnimationFrames();
            return;
        }
        if (!currentImage_ || !currentImage_->IsAnimated() || !bitmap_ ||
            qpcFrequency_.QuadPart <= 0 || animationTimeline_.cycleMs == 0) {
            StopGifAnimation();
            return;
        }
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        const std::uint64_t elapsedTicks = now.QuadPart > animationClockOrigin_.QuadPart
            ? static_cast<std::uint64_t>(now.QuadPart - animationClockOrigin_.QuadPart)
            : 0u;
        const std::uint64_t elapsedMs = animationClockOffsetMs_ + static_cast<std::uint64_t>(
            (static_cast<long double>(elapsedTicks) * 1000.0L) /
            static_cast<long double>(qpcFrequency_.QuadPart));
        const fasticc::AnimationClockTarget target = fasticc::ResolveAnimationClockTarget(
            elapsedMs, animationTimeline_, true);
        if (target.frameIndex == currentAnimationFrame_) return;
        currentAnimationFrame_ = target.frameIndex;
        const auto& pixels = CurrentFramePixels();
        HRESULT hr = CopyAnimationPresentationPixels(bitmap_, normalTiledPresentation_, currentImage_->width, pixels);
        if (FAILED(hr)) hr = RecreateD2DBitmap();
        if (SUCCEEDED(hr)) InvalidateImageViewportOnly();
    }

    size_t MaximumCacheBytes() const noexcept {
        constexpr std::uint64_t minimum = 128ull * 1024ull * 1024ull;
        const std::uint64_t configured = std::max<std::uint64_t>(minimum, imageCache_.MaximumCacheBytes().load());
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        const bool controlledMemorySnapshot = ControlledGuiValidationMode() &&
            controlledTotalPhysBytes_ != 0u && controlledAvailablePhysBytes_ != 0u;
        if (controlledMemorySnapshot) {
            memory.ullTotalPhys = controlledTotalPhysBytes_;
            memory.ullAvailPhys = controlledAvailablePhysBytes_;
        } else if (!GlobalMemoryStatusEx(&memory) || memory.ullTotalPhys == 0) {
            return static_cast<size_t>(std::min<std::uint64_t>(
                configured, std::numeric_limits<size_t>::max()));
        }
        // Respect the user ceiling but automatically back off on lower-memory
        // systems and under pressure. This prevents a 4K sequence from holding
        // a fixed multi-gigabyte cache just because the setting was copied from
        // a larger workstation.
        const std::uint64_t physicalCap = std::max<std::uint64_t>(minimum, memory.ullTotalPhys / 10ull);
        const std::uint64_t availableCap = std::max<std::uint64_t>(minimum, memory.ullAvailPhys / 4ull);
        const std::uint64_t adaptive = std::min(configured, std::min(physicalCap, availableCap));
        return static_cast<size_t>(std::min<std::uint64_t>(
            std::max(minimum, adaptive), std::numeric_limits<size_t>::max()));
    }

    size_t MaximumGpuCacheBytes() const noexcept {
        const size_t total = MaximumCacheBytes();
        const size_t share = std::max<size_t>(24u * 1024u * 1024u,
            imageCache_.SequenceBudgetMode().load() ? total * 44u / 100u : total * 28u / 100u);
        if (sequenceSession_.GpuBudgetBytes() != 0u) return std::min(sequenceSession_.GpuBudgetBytes(), share);
        return share;
    }

    size_t MaximumCpuCacheBytes() const noexcept {
        MEMORYSTATUSEX memory{};
        memory.dwLength = sizeof(memory);
        const bool controlledMemorySnapshot = ControlledGuiValidationMode() &&
            controlledTotalPhysBytes_ != 0u && controlledAvailablePhysBytes_ != 0u;
        if (controlledMemorySnapshot) {
            memory.ullTotalPhys = controlledTotalPhysBytes_;
            memory.ullAvailPhys = controlledAvailablePhysBytes_;
        } else if (!GlobalMemoryStatusEx(&memory) || memory.ullTotalPhys == 0) {
            const size_t total = MaximumCacheBytes();
            return std::max<size_t>(32u * 1024u * 1024u, total * 44u / 100u);
        }
        return fasticc::CalculateHardwareAdaptiveCpuSoftQuota(
            memory.ullTotalPhys, memory.ullAvailPhys);
    }

    size_t PdfCacheSoftQuotaBytes() const noexcept {
        return std::max<size_t>(8u * 1024u * 1024u, MaximumCpuCacheBytes() / 4u);
    }

    size_t AdvancedPreviewRetained2DSoftQuotaBytes() const noexcept {
        // A 4K HDR/EXR viewport proxy is about 50-80 MiB in the current
        // half-float pipeline. Keep enough headroom for current + a useful
        // +/-2 hot ring on 64 GiB-class machines; byte pressure still wins
        // before this owner can crowd out the ordinary raster cache.
        const size_t cpuBudget = MaximumCpuCacheBytes();
        const size_t retainedBudget = std::clamp<size_t>(
            cpuBudget / 3u,
            192u * 1024u * 1024u,
            384u * 1024u * 1024u);
        return std::min(cpuBudget, retainedBudget);
    }

    void ClearGpuFrameCache() {
        currentBitmapPayload_.reset();
        imageCache_.ClearGpuFrames([](ID2D1Bitmap* bitmap) {
            SafeRelease(bitmap);
        });
        sequenceSession_.ResetGpuResidency();
        sequenceSession_.MarkResidencyIncomplete();
        sequenceSession_.ResetBufferUi();
    }

    void RemoveGpuFrameCacheEntry(const std::wstring& path) {
        const fasticc::GpuEvictionResult removed = imageCache_.EraseGpuFrame(
            LogicalCacheKey(path), [](ID2D1Bitmap* bitmap) { SafeRelease(bitmap); });
        if (!removed.Any()) return;
        sequenceSession_.RemoveGpuReadyFrames(removed.removedReadySequenceFrames);
    }

    HRESULT CloneNormalGpuBitmap(ID2D1Bitmap* source, ID2D1Bitmap** output) {
        if (!output) return E_POINTER;
        *output = nullptr;
        if (!renderTarget_ || !source) return E_INVALIDARG;
        FLOAT dpiX = 96.0f, dpiY = 96.0f;
        source->GetDpi(&dpiX, &dpiY);
        HRESULT hr = renderTarget_->CreateBitmap(source->GetPixelSize(), nullptr, 0u,
            D2D1::BitmapProperties(source->GetPixelFormat(), dpiX, dpiY), output);
        if (SUCCEEDED(hr)) hr = (*output)->CopyFromBitmap(nullptr, source, nullptr);
        if (FAILED(hr)) SafeRelease(*output);
        return hr;
    }

    bool AcquireNormalGpuBitmap(
        const std::wstring& path,
        const std::shared_ptr<DecodedImage>& image,
        ID2D1Bitmap** output,
        const FileIdentityRecord* knownIdentity = nullptr) {
        if (!output) return false;
        *output = nullptr;
        if (path.empty() || !image || SequenceActive() || IsCompareVisualMode()) return false;
        const bool nativeDetail = !image->displayProxy && !image->sequenceProxy && !image->IsAnimated();
        GpuFrameEntry found{};
        const bool cached = nativeDetail
            ? imageCache_.PeekNativeGpuFrame(LogicalCacheKey(path), found)
            : imageCache_.PeekGpuFrame(LogicalCacheKey(path), found);
        if (!cached || found.sequence || !found.bitmap ||
            !MatchesGpuFramePayload(found, image)) {
            return false;
        }
        FileIdentityRecord queriedIdentity{};
        if (!knownIdentity) queriedIdentity = CachedFolderIdentity(path);
        const FileIdentityRecord& identity = knownIdentity ? *knownIdentity : queriedIdentity;
        if (!identity.valid || !found.identity.valid || !SameFileIdentity(identity, found.identity)) {
            RemoveGpuFrameCacheEntry(path);
            return false;
        }
        GpuFrameEntry touched{};
        const bool touchedReady = nativeDetail
            ? imageCache_.TouchNativeGpuFrame(LogicalCacheKey(path), touched)
            : imageCache_.TouchGpuFrame(LogicalCacheKey(path), touched);
        if (!touchedReady || !touched.bitmap) return false;
        if (image->IsAnimated()) {
            // Playback writes subsequent frames with CopyFromMemory. Retained
            // frame zero must stay immutable, so give playback its own bitmap
            // with a GPU copy instead of sharing the cache object or uploading
            // the source pixels again on every revisit.
            if (FAILED(CloneNormalGpuBitmap(touched.bitmap, output)) || !*output) return false;
            fasticc::AppendDiagnosticLogVerbose(L"GPU_COPY",
                L"reason=animation-playback path=" + path);
        } else {
            touched.bitmap->AddRef();
            *output = touched.bitmap;
        }
        fasticc::AppendDiagnosticLogVerbose(L"GPU_HIT",
            L"size=" + std::to_wstring(image->width) + L"x" + std::to_wstring(image->height) +
            L" path=" + path);
        return true;
    }

    bool SelectNormalGpuBitmap(
        const std::wstring& path,
        const std::shared_ptr<DecodedImage>& image,
        const FileIdentityRecord* knownIdentity = nullptr) {
        ID2D1Bitmap* replacement = nullptr;
        if (!AcquireNormalGpuBitmap(path, image, &replacement, knownIdentity) || !replacement) return false;
        ReleaseCurrentImagePresentation();
        bitmap_ = replacement;
        currentBitmapPayload_ = image;
        imageCache_.SetCurrentCachePath(LogicalCacheKey(path));
        return true;
    }

    bool CacheNormalGpuBitmap(
        const std::wstring& path,
        const std::shared_ptr<DecodedImage>& image,
        const FileIdentityRecord* knownIdentity = nullptr,
        fasticc::RawPreviewAuthority rawAuthority = fasticc::RawPreviewAuthority::Unknown) {
        if (path.empty() || !image || SequenceActive() || IsCompareVisualMode()) return false;
        const bool nativeDetail = !image->displayProxy && !image->sequenceProxy && !image->IsAnimated();
        FileIdentityRecord queriedIdentity{};
        if (!knownIdentity) queriedIdentity = CachedFolderIdentity(path);
        const FileIdentityRecord& identity = knownIdentity ? *knownIdentity : queriedIdentity;
        if (!identity.valid) return false;
        GpuFrameEntry existing{};
        const bool hasExisting = nativeDetail
            ? imageCache_.PeekNativeGpuFrame(LogicalCacheKey(path), existing)
            : imageCache_.PeekGpuFrame(LogicalCacheKey(path), existing);
        if (hasExisting) {
            if (!existing.sequence && existing.bitmap &&
                existing.identity.valid && SameFileIdentity(identity, existing.identity) &&
                MatchesGpuFramePayload(existing, image)) {
                GpuFrameEntry touched{};
                const bool touchedReady = nativeDetail
                    ? imageCache_.TouchNativeGpuFrame(LogicalCacheKey(path), touched)
                    : imageCache_.TouchGpuFrame(LogicalCacheKey(path), touched);
                if (touchedReady && touched.bitmap != nullptr) {
                    fasticc::AppendDiagnosticLogVerbose(L"GPU_TOUCH", L"path=" + path);
                    return true;
                }
            }
            // An identity mismatch invalidates both quality levels. A mere size
            // or payload mismatch only replaces the selected quality slot below.
            if (!existing.identity.valid || !SameFileIdentity(identity, existing.identity)) {
                RemoveGpuFrameCacheEntry(path);
            }
        }
        ID2D1Bitmap* uploaded = nullptr;
        auto currentPayload = currentBitmapPayload_.lock();
        if (LogicalCacheKey(path) == LogicalCacheKey(CurrentSourcePath()) && bitmap_ &&
            currentPayload && currentPayload.get() == image.get() &&
            bitmap_->GetPixelSize().width == image->width && bitmap_->GetPixelSize().height == image->height &&
            (!image->IsAnimated() || currentAnimationFrame_ == 0u)) {
            if (image->IsAnimated()) {
                // Keep the cached first frame independent of the mutable current
                // playback bitmap. Only frame zero may seed this immutable copy.
                if (FAILED(CloneNormalGpuBitmap(bitmap_, &uploaded)) || !uploaded) return false;
                fasticc::AppendDiagnosticLogVerbose(L"GPU_COPY",
                    L"reason=animation-first-frame path=" + path);
            } else {
                uploaded = bitmap_;
                uploaded->AddRef();
            }
        } else if (FAILED(CreateBitmapForImage(*image, &uploaded)) || !uploaded) {
            return false;
        }
        GpuFrameEntry entry{};
        entry.bitmap = uploaded;
        entry.width = image->width;
        entry.height = image->height;
        entry.bytes = static_cast<std::uint64_t>(image->width) * static_cast<std::uint64_t>(image->height) * 4ull;
        entry.identity = identity;
        entry.sequence = false;
        entry.nativeDetail = nativeDetail;
        entry.payloadBinding = image;
        entry.displayProxy = image->displayProxy;
        entry.sourceWidth = image->sourceWidth;
        entry.sourceHeight = image->sourceHeight;
        entry.maximumDecodedEdge = image->maximumDecodedEdge;
        entry.fromPsdPreview = image->fromPsdPreview;
        entry.fromRawPreview = image->fromRawPreview;
        entry.rawPreviewAuthority = rawAuthority != fasticc::RawPreviewAuthority::Unknown
            ? rawAuthority
            : imageCache_.LookupRawPreviewAuthority(LogicalCacheKey(path), image.get());
        entry.usedEmbeddedIcc = image->usedEmbeddedIcc;
        entry.ignoredBrokenIcc = image->ignoredBrokenIcc;
        entry.displayPrepared = !image->displayPixels.empty() ||
            image->displayColor.state == fasticc::ColorState::DisplayPrepared;
        imageCache_.StoreGpuFrame(LogicalCacheKey(path), entry, [](ID2D1Bitmap* bitmap) { SafeRelease(bitmap); });
        TrimGpuFrameCache();
        fasticc::AppendDiagnosticLogVerbose(L"GPU_UPLOAD",
            L"size=" + std::to_wstring(image->width) + L"x" + std::to_wstring(image->height) +
            L" path=" + path);
        return nativeDetail ? imageCache_.HasNativeGpuFrame(LogicalCacheKey(path)) : imageCache_.HasGpuFrame(LogicalCacheKey(path));
    }

    void ReleaseCurrentImagePresentation() noexcept {
        {
            std::lock_guard<std::mutex> lock(embeddedThumbnailPresentationMutex_);
            embeddedThumbnailPresentation_ = {};
        }
        embeddedThumbnailStableViewSince_ = 0u;
        embeddedThumbnailStableView_ = {};
        currentPresentationIsFastFeedback_ = false;
        SafeRelease(editRegionBitmap_);
        editRegionImage_.reset();
        // Once the old bitmap is no longer drawable, its temporary cache
        // protection is no longer needed.  The protection is installed by the
        // cache commit path while cooperative foreground upload is pending.
        imageCache_.ClearActivePresentationPath();
        currentBitmapPayload_.reset();
        normalTiledPresentation_.Reset();
        SafeRelease(bitmap_);
        lastPresentedAnnotationGesturePreview_ = {};
        ResetPdfRegionPresentation();
    }

    void ReleaseComparePanePresentation(std::size_t index) noexcept {
        if (index >= compareTiledPresentation_.size()) return;
        if (compareNativeUpload_ && compareNativeUpload_->roleIndex == index) CancelCompareNativeUpload();
        compareAnimation_[index] = {};
        compareTiledPresentation_[index].Reset();
        compareCmykProof_[index].bitmap.Reset();
        SafeRelease(compareSession_.PaneBitmap()[index]);
    }

    HRESULT CopyAnimationPresentationPixels(ID2D1Bitmap* bitmap,
        const D2dTiledPresentation& tiled, UINT width, const std::vector<BYTE>& pixels) {
        const UINT pitch = width * 4u;
        if (pixels.empty()) return E_FAIL;
        if (!tiled.Valid()) return bitmap->CopyFromMemory(nullptr, pixels.data(), pitch);
        for (const auto& resource : tiled.resources) {
            const auto& tile = resource.tile;
            const auto offset = static_cast<std::size_t>(tile.uploadY) * pitch + tile.uploadX * 4u;
            const HRESULT hr = resource.bitmap->CopyFromMemory(nullptr, pixels.data() + offset, pitch);
            if (FAILED(hr)) return hr;
        }
        return S_OK;
    }

    bool RequiresTiledD2dPresentation(const DecodedImage& image) const noexcept {
        if (!renderTarget_ || image.width == 0u || image.height == 0u) return false;
        const UINT maximumBitmapSize = renderTarget_->GetMaximumBitmapSize();
        return maximumBitmapSize > 0u &&
            (image.width > maximumBitmapSize || image.height > maximumBitmapSize);
    }

    HRESULT CreatePresentationMarkerBitmap(ID2D1Bitmap** output) {
        if (!output) return E_POINTER;
        *output = nullptr;
        if (!renderTarget_) return E_FAIL;
        const DWORD transparentPixel = 0u;
        const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        return renderTarget_->CreateBitmap(
            D2D1::SizeU(1u, 1u), &transparentPixel, sizeof(transparentPixel), properties, output);
    }

    HRESULT AppendD2dPresentationTile(D2dTiledPresentation& presentation,
        const std::vector<BYTE>& pixels, const fasticc::TiledPresentationTile& tile) {
        const std::size_t pitch = static_cast<std::size_t>(presentation.width) * 4u;
        const std::size_t offset = tile.uploadY * pitch + static_cast<std::size_t>(tile.uploadX) * 4u;
        if (offset >= pixels.size()) return E_INVALIDARG;
        const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        Microsoft::WRL::ComPtr<ID2D1Bitmap> bitmap;
        const HRESULT hr = renderTarget_->CreateBitmap(
            D2D1::SizeU(tile.uploadWidth, tile.uploadHeight), pixels.data() + offset,
            static_cast<UINT>(pitch), properties, &bitmap);
        if (FAILED(hr) || !bitmap) return FAILED(hr) ? hr : E_FAIL;
        presentation.resources.push_back({bitmap.Get(), tile});
        bitmap.Detach();
        return S_OK;
    }

    bool PrepareCooperativeD2dTiles(const std::shared_ptr<DecodedImage>& image,
        D2dTiledPresentation& staged, std::vector<fasticc::TiledPresentationTile>& layout,
        ID2D1Bitmap** marker) {
        staged.sourceImage = image;
        staged.width = image->width;
        staged.height = image->height;
        staged.maximumBitmapSize = renderTarget_->GetMaximumBitmapSize();
        try {
            layout = fasticc::BuildTiledPresentationLayout(image->width, image->height,
                staged.maximumBitmapSize, fasticc::kCooperativeQualityTileEdge);
            staged.resources.reserve(layout.size());
        } catch (const std::bad_alloc&) {
            return false;
        }
        return !layout.empty() && SUCCEEDED(CreatePresentationMarkerBitmap(marker)) && *marker;
    }

    HRESULT CreateEmptyD2dUploadBitmap(const DecodedImage& image, ID2D1Bitmap** output) {
        const auto properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        return renderTarget_->CreateBitmap(D2D1::SizeU(image.width, image.height), nullptr, 0u, properties, output);
    }

    HRESULT CopyD2dUploadRows(ID2D1Bitmap* bitmap, const DecodedImage& image, UINT first, UINT end) {
        if (ControlledGuiValidationMode() && controlledCooperativeUploadFailure_) return E_FAIL;
        const auto& pixels = image.displayPixels.empty() ? image.srgbPixels : image.displayPixels;
        const UINT pitch = image.width * 4u;
        const auto rect = D2D1::RectU(0u, first, image.width, end);
        return bitmap->CopyFromMemory(&rect, pixels.data() + static_cast<std::size_t>(first) * pitch, pitch);
    }

    HRESULT AdvanceD2dPreviewUpload(const DecodedImage& image, ID2D1Bitmap* bitmap,
        D2dTiledPresentation& tiles, const std::vector<fasticc::TiledPresentationTile>& layout,
        UINT& uploadedRows, bool& complete) {
        if (!layout.empty()) {
            const auto& pixels = image.displayPixels.empty() ? image.srgbPixels : image.displayPixels;
            const HRESULT hr = ControlledGuiValidationMode() && controlledCooperativeUploadFailure_
                ? E_FAIL : AppendD2dPresentationTile(tiles, pixels, layout[tiles.resources.size()]);
            complete = tiles.resources.size() == layout.size();
            return hr;
        }
        constexpr UINT sliceBytes = 2u * 1024u * 1024u;
        const UINT rows = std::max(1u, sliceBytes / (image.width * 4u));
        const UINT end = uploadedRows + std::min(rows, image.height - uploadedRows);
        const HRESULT hr = CopyD2dUploadRows(bitmap, image, uploadedRows, end);
        if (SUCCEEDED(hr)) uploadedRows = end;
        complete = uploadedRows == image.height;
        return hr;
    }

    HRESULT CreateTiledD2dPresentation(
        const std::shared_ptr<DecodedImage>& image,
        D2dTiledPresentation& output) {
        output.Reset();
        if (!image || image->width == 0u || image->height == 0u ||
            image->width > std::numeric_limits<UINT>::max() / 4u) return E_INVALIDARG;
        HRESULT hr = EnsureRenderTarget();
        if (FAILED(hr) || !renderTarget_) return FAILED(hr) ? hr : E_FAIL;
        const UINT maximumBitmapSize = renderTarget_->GetMaximumBitmapSize();
        if (maximumBitmapSize == 0u ||
            (image->width <= maximumBitmapSize && image->height <= maximumBitmapSize)) {
            return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        }

        const std::vector<BYTE>& normalPixels = image->displayPixels.empty()
            ? image->srgbPixels : image->displayPixels;
        const std::uint64_t requiredBytes = static_cast<std::uint64_t>(image->width) * image->height * 4ull;
        if (requiredBytes > normalPixels.size()) return E_INVALIDARG;
        std::vector<BYTE> blackWhitePixels;
        const std::size_t required = static_cast<std::size_t>(requiredBytes);
        const std::vector<BYTE>* srgb = image->srgbPixels.size() >= required ? &image->srgbPixels : nullptr;
        const std::vector<BYTE>* pixels = &normalPixels;
        if (blackWhitePreview_ && BuildBlackWhitePreviewPixels(
                image->width, image->height, normalPixels, srgb, blackWhitePixels)) {
            pixels = &blackWhitePixels;
        }

        const auto layout = fasticc::BuildTiledPresentationLayout(
            image->width, image->height, maximumBitmapSize);
        if (layout.empty()) return E_FAIL;
        D2dTiledPresentation prepared;
        prepared.sourceImage = image;
        prepared.width = image->width;
        prepared.height = image->height;
        prepared.maximumBitmapSize = maximumBitmapSize;
        prepared.resources.reserve(layout.size());
        for (const auto& tile : layout) {
            hr = AppendD2dPresentationTile(prepared, *pixels, tile);
            if (FAILED(hr)) return hr;
        }
        output = std::move(prepared);
        return S_OK;
    }

    HRESULT PrepareD2dPresentation(
        const std::shared_ptr<DecodedImage>& image,
        ID2D1Bitmap** bitmapOutput,
        D2dTiledPresentation& tiledOutput) {
        if (!image || !bitmapOutput) return E_INVALIDARG;
        *bitmapOutput = nullptr;
        tiledOutput.Reset();
        HRESULT hr = EnsureRenderTarget();
        if (FAILED(hr) || !renderTarget_) return FAILED(hr) ? hr : E_FAIL;
        if (!RequiresTiledD2dPresentation(*image)) {
            return CreateBitmapForImage(*image, bitmapOutput);
        }
        hr = CreateTiledD2dPresentation(image, tiledOutput);
        if (FAILED(hr)) return hr;
        hr = CreatePresentationMarkerBitmap(bitmapOutput);
        if (FAILED(hr) || !*bitmapOutput) {
            SafeRelease(*bitmapOutput);
            tiledOutput.Reset();
            return FAILED(hr) ? hr : E_FAIL;
        }
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"TILED_PRESENT",
                L"prepared " + std::to_wstring(image->width) + L"x" + std::to_wstring(image->height) +
                L" max=" + std::to_wstring(tiledOutput.maximumBitmapSize) +
                L" tiles=" + std::to_wstring(tiledOutput.resources.size()));
        }
        return S_OK;
    }

    void DrawTiledD2dPresentation(
        const D2dTiledPresentation& presentation,
        const D2D1_RECT_F& destination,
        float opacity,
        D2D1_INTERPOLATION_MODE interpolation) {
        if (!renderTarget_ || !presentation.Valid()) return;
        const float destinationWidth = destination.right - destination.left;
        const float destinationHeight = destination.bottom - destination.top;
        if (destinationWidth == 0.0f || destinationHeight == 0.0f) return;
        const float scaleX = destinationWidth / static_cast<float>(presentation.width);
        const float scaleY = destinationHeight / static_cast<float>(presentation.height);

        D2D1_MATRIX_3X2_F savedTransform{};
        renderTarget_->GetTransform(&savedTransform);
        const D2D1_ANTIALIAS_MODE savedAntialiasMode = renderTarget_->GetAntialiasMode();
        // Use a single shared transform and aliased coverage so adjacent tiles
        // share exact mathematical edges without per-primitive alpha seams.
        const D2D1_MATRIX_3X2_F sharedTransform =
            D2D1::Matrix3x2F::Scale(scaleX, scaleY) *
            D2D1::Matrix3x2F::Translation(destination.left, destination.top) *
            savedTransform;
        renderTarget_->SetTransform(sharedTransform);
        renderTarget_->SetAntialiasMode(D2D1_ANTIALIAS_MODE_ALIASED);

        const bool hdrDrawImage = d2dDeviceContext_ && usingFlipModelPipeline_ && swapChainIsHdr16F_;
        for (const auto& resource : presentation.resources) {
            if (!resource.bitmap) continue;
            const auto& tile = resource.tile;
            const D2D1_RECT_F tileDestination = D2D1::RectF(
                static_cast<float>(tile.x),
                static_cast<float>(tile.y),
                static_cast<float>(tile.x + tile.width),
                static_cast<float>(tile.y + tile.height));
            const D2D1_RECT_F tileSource = D2D1::RectF(
                static_cast<float>(tile.sourceOffsetX),
                static_cast<float>(tile.sourceOffsetY),
                static_cast<float>(tile.sourceOffsetX + tile.width),
                static_cast<float>(tile.sourceOffsetY + tile.height));
            if (hdrDrawImage) {
                renderTarget_->PushAxisAlignedClip(tileDestination, D2D1_ANTIALIAS_MODE_ALIASED);
                DrawBitmapScaled(resource.bitmap, tileDestination, opacity, interpolation, &tileSource);
                renderTarget_->PopAxisAlignedClip();
            } else {
                DrawBitmapScaled(resource.bitmap, tileDestination, opacity, interpolation, &tileSource);
            }
        }
        renderTarget_->SetTransform(savedTransform);
        renderTarget_->SetAntialiasMode(savedAntialiasMode);
    }

    void DrawTiledD2dPresentation(
        const D2dTiledPresentation& presentation,
        const D2D1_RECT_F& destination,
        float opacity,
        D2D1_BITMAP_INTERPOLATION_MODE interpolation) {
        DrawTiledD2dPresentation(
            presentation, destination, opacity,
            interpolation == D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                ? D2D1_INTERPOLATION_MODE_NEAREST_NEIGHBOR
                : D2D1_INTERPOLATION_MODE_LINEAR);
    }

    HRESULT CreateBitmapForImage(const DecodedImage& image, ID2D1Bitmap** output,
        bool applyLocalBlackWhite = true) {
        fasticc::ScopedPerformanceStage timing(fasticc::PerformanceStage::D2dUpload);
        if (!output || image.width == 0 || image.height == 0) {
            return E_INVALIDARG;
        }
        *output = nullptr;
        HRESULT hr = EnsureRenderTarget();
        if (FAILED(hr)) {
            return hr;
        }
        const std::vector<BYTE>& normalPixels = image.displayPixels.empty()
            ? image.srgbPixels
            : image.displayPixels;
        const std::size_t required = static_cast<std::size_t>(image.width) * image.height * 4u;
        if (normalPixels.size() < required) return E_FAIL;
        std::vector<BYTE> blackWhitePixels;
        const std::vector<BYTE>* srgb = image.srgbPixels.size() >= required ? &image.srgbPixels : nullptr;
        const std::vector<BYTE>* pixels = &normalPixels;
        if (applyLocalBlackWhite && blackWhitePreview_ && BuildBlackWhitePreviewPixels(
                image.width, image.height, normalPixels, srgb, blackWhitePixels)) {
            pixels = &blackWhitePixels;
        }
        const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f,
            96.0f);
        hr = renderTarget_->CreateBitmap(
            D2D1::SizeU(image.width, image.height),
            pixels->data(),
            image.width * 4u,
            properties,
            output);
        return hr;
    }

    void TrimGpuFrameCache() {
        const bool sequenceMode = SequenceActive();
        const size_t budget = MaximumGpuCacheBytes();
        // Normal browsing keeps the current viewport plus the settled N±1/N±2
        // hot ring GPU-resident when budget permits.  The byte budget remains the
        // hard pressure authority; this item cap only stops an artificial three-
        // frame ceiling from evicting a prewarmed neighbour before navigation.
        const size_t itemLimit = sequenceMode ? std::numeric_limits<size_t>::max() : 5u;
        std::vector<std::wstring> diagEvicted;
        const fasticc::GpuEvictionResult removed = imageCache_.TrimGpuFrames(
            budget,
            itemLimit,
            sequenceMode,
            imageCache_.CurrentCachePathSnapshot(),
            [this](const LogicalPathKey& key) { return IsProtectedGpuSequencePath(key.DisplayPath()); },
            [](ID2D1Bitmap* bitmap) { SafeRelease(bitmap); },
            BrowseDiagEnabled() ? &diagEvicted : nullptr);
        if (BrowseDiagEnabled() && !diagEvicted.empty()) {
            std::wstring joined;
            for (const auto& item : diagEvicted) {
                if (!joined.empty()) joined += L"|";
                joined += item;
            }
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=cache_evict qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" kind=gpu budget=" + std::to_wstring(budget) +
                L" afterBytes=" + std::to_wstring(imageCache_.GpuCacheBytesSnapshot()) +
                L" count=" + std::to_wstring(diagEvicted.size()) +
                L" evicted=" + joined);
        }
        if (!removed.Any()) return;
        sequenceSession_.RemoveGpuReadyFrames(removed.removedReadySequenceFrames);
    }

    bool UploadSequenceFrameToGpu(
        const std::wstring& path,
        const std::shared_ptr<DecodedImage>& image) {
        if (SequenceUsesEmbeddedAnimation()) {
            return SequenceActive() && sequenceSession_.Cursor() < sequenceSession_.Frames().size();
        }
        if (!SequenceActive() || !image || !renderTarget_) {
            return false;
        }
        GpuFrameEntry existing{};
        const FileIdentityRecord identity = CachedFolderIdentity(path);
        const bool existingIdentityMatches = imageCache_.PeekGpuFrame(
            LogicalCacheKey(path), existing) && existing.bitmap && identity.valid &&
            SameFileIdentity(identity, existing.identity);
        const bool imageIsFull = fasticc::RasterQualityIsFull(
            image->maximumDecodedEdge, image->displayProxy, image->sequenceProxy);
        const UINT imageEdge = imageIsFull ? 0u : fasticc::RasterQualityDecodedEdge(
            image->width, image->height, image->maximumDecodedEdge);
        const bool existingAtLeastImage = existingIdentityMatches &&
            (imageIsFull
                ? fasticc::RasterQualityIsFull(existing.maximumDecodedEdge, existing.displayProxy)
                : fasticc::RasterQualitySatisfies(existing, imageEdge));
        if (existingAtLeastImage) {
            GpuFrameEntry touched{};
            return imageCache_.TouchGpuFrame(LogicalCacheKey(path), touched) && touched.bitmap != nullptr;
        }
        ID2D1Bitmap* uploaded = nullptr;
        if (FAILED(CreateBitmapForImage(*image, &uploaded)) || !uploaded) {
            return false;
        }
        GpuFrameEntry entry;
        entry.bitmap = uploaded;
        entry.width = image->width;
        entry.height = image->height;
        entry.sourceWidth = image->sourceWidth;
        entry.sourceHeight = image->sourceHeight;
        entry.maximumDecodedEdge = image->maximumDecodedEdge;
        entry.displayProxy = image->displayProxy;
        entry.bytes = static_cast<size_t>(image->width) * image->height * 4u;
        entry.identity = identity;
        if (!entry.identity.valid) { SafeRelease(uploaded); return false; }
        entry.sequence = true;
        const fasticc::GpuStoreResult stored = imageCache_.StoreGpuFrame(
            LogicalCacheKey(path), entry,
            [](ID2D1Bitmap* bitmap) { SafeRelease(bitmap); });
        // A quality replacement keeps the same logical GPU-ready frame. Only a
        // path that had no ready bitmap before this upload increases the
        // session's diagnostic count; the cache itself remains the residency
        // authority and can still recompute exact readiness after eviction.
        if (!stored.previousReady && stored.storedReady) {
            sequenceSession_.IncrementGpuReadyCount();
        }
        TrimGpuFrameCache();
        if (!imageCache_.HasGpuFrame(LogicalCacheKey(path))) return false;
        ReleaseSequenceCpuCopyIfGpuResident(path);
        UpdateSequenceResidentState();
        return true;
    }

    size_t UploadSequenceFramesToGpu(size_t maximumUploads) {
        if (SequenceUsesEmbeddedAnimation()) return 0u;
        if (!SequenceActive() || !renderTarget_ || maximumUploads == 0) {
            return 0;
        }
        LARGE_INTEGER started{};
        LARGE_INTEGER frequency{};
        QueryPerformanceCounter(&started);
        QueryPerformanceFrequency(&frequency);
        size_t uploaded = 0;
        const size_t target = SequenceCanStayFullyResident()
            ? sequenceSession_.Frames().size() - 1u
            : DesiredSequenceBufferFrames();
        const size_t count = std::min(target, sequenceSession_.Frames().size() - 1u);
        for (size_t offset = 0; offset <= count && uploaded < maximumUploads; ++offset) {
            const size_t index = (sequenceSession_.Cursor() + offset) % sequenceSession_.Frames().size();
            const std::wstring& path = sequenceSession_.Frames()[index];
            GpuFrameEntry resident{};
            const FileIdentityRecord identity = CachedFolderIdentity(path);
            if (imageCache_.PeekGpuFrame(LogicalCacheKey(path), resident) && resident.bitmap &&
                identity.valid && SameFileIdentity(identity, resident.identity) &&
                fasticc::RasterQualitySatisfies(resident, SequenceProxyEdge())) {
                continue;
            }
            const std::shared_ptr<DecodedImage> image = GetCachedImage(path, true);
            if (!image) {
                continue;
            }
            if (UploadSequenceFrameToGpu(path, image)) {
                ++uploaded;
            }
            LARGE_INTEGER now{};
            QueryPerformanceCounter(&now);
            if (frequency.QuadPart > 0 &&
                (now.QuadPart - started.QuadPart) * 1000 / frequency.QuadPart >= 3) {
                break;
            }
        }
        return uploaded;
    }

    bool SelectGpuSequenceFrame(const std::wstring& path) {
        GpuFrameEntry found{};
        if (!imageCache_.TouchGpuFrame(LogicalCacheKey(path), found) || !found.bitmap ||
            !SameFileIdentity(CachedFolderIdentity(path), found.identity)) {
            return false;
        }
        ReleaseCurrentImagePresentation();
        found.bitmap->AddRef();
        bitmap_ = found.bitmap;
        return true;
    }

    HRESULT RecreateD2DBitmap() {
        fasticc::ScopedPerformanceStage timing(fasticc::PerformanceStage::D2dUpload);
        if (!currentImage_ || currentImage_->width == 0 || currentImage_->height == 0) return E_FAIL;
        HRESULT hr = EnsureRenderTarget();
        if (FAILED(hr) || !renderTarget_) return hr;
        const std::vector<BYTE>& pixels = CurrentFramePixels();
        if (pixels.empty() || currentImage_->width > std::numeric_limits<UINT>::max() / 4u) return E_INVALIDARG;
        const std::uint64_t requiredBytes = static_cast<std::uint64_t>(currentImage_->width) * currentImage_->height * 4ull;
        if (requiredBytes > pixels.size()) return E_INVALIDARG;
        const UINT maximumBitmapSize = renderTarget_->GetMaximumBitmapSize();
        if ((maximumBitmapSize > 0u) &&
            (currentImage_->width > maximumBitmapSize || currentImage_->height > maximumBitmapSize)) {
            if (currentImage_->IsAnimated()) return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
            ID2D1Bitmap* marker = nullptr;
            D2dTiledPresentation tiled;
            hr = PrepareD2dPresentation(currentImage_, &marker, tiled);
            if (SUCCEEDED(hr) && marker && tiled.Valid()) {
                ReleaseCurrentImagePresentation();
                bitmap_ = marker;
                normalTiledPresentation_ = std::move(tiled);
                return S_OK;
            }
            SafeRelease(marker);
            return FAILED(hr) ? hr : E_FAIL;
        }
        const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        ID2D1Bitmap* replacement = nullptr;
        hr = renderTarget_->CreateBitmap(
            D2D1::SizeU(currentImage_->width, currentImage_->height),
            pixels.data(), static_cast<UINT>(currentImage_->width * 4u), properties, &replacement);
        if (SUCCEEDED(hr) && replacement) {
            ReleaseCurrentImagePresentation();
            bitmap_ = replacement;
        } else {
            SafeRelease(replacement);
        }
        return hr;
    }

    HRESULT UpdateOrRecreateD2DBitmap() {
        if (!currentImage_ || currentImage_->width == 0 || currentImage_->height == 0) {
            return E_FAIL;
        }
        const std::vector<BYTE>& pixels = CurrentFramePixels();
        if (pixels.empty()) {
            return E_FAIL;
        }
        if (bitmap_) {
            const D2D1_SIZE_U size = bitmap_->GetPixelSize();
            if (size.width == currentImage_->width && size.height == currentImage_->height) {
                const HRESULT copyHr = bitmap_->CopyFromMemory(
                    nullptr,
                    pixels.data(),
                    currentImage_->width * 4u);
                if (SUCCEEDED(copyHr)) {
                    return S_OK;
                }
            }
        }
        return RecreateD2DBitmap();
    }

    int ComparePaneCount() const noexcept {
        if (workspaceMode_ == WorkspaceMode::CompressionCompare) return 2;
        switch (compareSession_.Layout()) {
            case CompareLayout::SingleFlip: return 1;
            case CompareLayout::ThreeColumns: return 3;
            case CompareLayout::FourGrid: return 4;
            case CompareLayout::TwoVertical:
            case CompareLayout::TwoHorizontal: return 2;
        }
        return 2;
    }

    std::array<CompareRole, 4> CompareLayoutRoles() const noexcept {
        return compareSession_.RoleOrder();
    }

    std::array<CompareRole, 4> BuildCompareLayoutRoles(CompareLayout layout) const noexcept {
        switch (layout) {
            case CompareLayout::SingleFlip:
                return compareSession_.RoleOrder();
            case CompareLayout::TwoVertical:
            case CompareLayout::TwoHorizontal:
                return {CompareRole::Original, compareSession_.RoleMru()[0], compareSession_.RoleMru()[1], compareSession_.RoleMru()[2]};
            case CompareLayout::ThreeColumns: {
                CompareRole first = compareSession_.RoleMru()[0];
                CompareRole second = compareSession_.RoleMru()[1];
                if (CompareRoleIndex(first) > CompareRoleIndex(second)) std::swap(first, second);
                return {CompareRole::Original, first, second, compareSession_.RoleMru()[2]};
            }
            case CompareLayout::FourGrid:
                // Stable A/B/C/D geometry. MRU selects roles only when reducing to 2/3 panes.
                return {CompareRole::Original, CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        }
        return {CompareRole::Original, compareSession_.RoleMru()[0], compareSession_.RoleMru()[1], compareSession_.RoleMru()[2]};
    }

    CompareRole CompareRoleAtPane(int pane) const noexcept {
        const auto roles = CompareLayoutRoles();
        return roles[static_cast<std::size_t>(std::clamp(pane, 0, 3))];
    }

    int ComparePaneForRole(CompareRole role) const noexcept {
        if (workspaceMode_ == WorkspaceMode::CompressionCompare) {
            const int raw = static_cast<int>(CompareRoleIndex(role));
            return raw < 2 ? raw : -1;
        }
        const auto roles = CompareLayoutRoles();
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            if (roles[static_cast<std::size_t>(pane)] == role) return pane;
        }
        return -1;
    }

    bool CompareRoleVisible(CompareRole role) const noexcept {
        return ComparePaneForRole(role) >= 0;
    }

    std::size_t CompareStorageIndexForPane(int pane) const noexcept {
        if (workspaceMode_ == WorkspaceMode::CompressionCompare) {
            return static_cast<std::size_t>(std::clamp(pane, 0, 1));
        }
        return CompareRoleIndex(CompareRoleAtPane(pane));
    }

    std::pair<std::array<std::size_t, 4>, std::size_t> CompareVisibleStorageIndices() const noexcept {
        std::pair<std::array<std::size_t, 4>, std::size_t> result{};
        const int paneCount = ComparePaneCount();
        result.second = static_cast<std::size_t>(std::clamp(paneCount, 0, 4));
        for (std::size_t pane = 0u; pane < result.second; ++pane) {
            result.first[pane] = CompareStorageIndexForPane(static_cast<int>(pane));
        }
        return result;
    }

    std::array<D2D1_RECT_F, 4> ComparePaneRectsForLayout(CompareLayout layout) const {
        std::array<D2D1_RECT_F, 4> rects{};
        // Compare panes are a continuous canvas. The bottom toolbar floats above
        // them; reserving the Fit-safe strip here created the visible horizontal
        // gap below every compare layout.
        const RECT v = ImageCanvasRect();
        const float l = static_cast<float>(v.left), t = static_cast<float>(v.top);
        const float r = static_cast<float>(v.right), b = static_cast<float>(v.bottom);
        const float mx = (l + r) * 0.5f, my = (t + b) * 0.5f;
        if (layout == CompareLayout::SingleFlip) {
            rects[0] = D2D1::RectF(l, t, r, b);
        } else if (layout == CompareLayout::ThreeColumns) {
            const float oneThird = l + (r - l) / 3.0f;
            const float twoThirds = l + (r - l) * 2.0f / 3.0f;
            rects[0] = D2D1::RectF(l, t, oneThird, b);
            rects[1] = D2D1::RectF(oneThird, t, twoThirds, b);
            rects[2] = D2D1::RectF(twoThirds, t, r, b);
        } else if (layout == CompareLayout::FourGrid) {
            rects[0] = D2D1::RectF(l, t, mx, my);
            rects[1] = D2D1::RectF(mx, t, r, my);
            rects[2] = D2D1::RectF(l, my, mx, b);
            rects[3] = D2D1::RectF(mx, my, r, b);
        } else if (layout == CompareLayout::TwoHorizontal) {
            rects[0] = D2D1::RectF(l, t, r, my);
            rects[1] = D2D1::RectF(l, my, r, b);
        } else if (layout == CompareLayout::TwoVertical) {
            rects[0] = D2D1::RectF(l, t, mx, b);
            rects[1] = D2D1::RectF(mx, t, r, b);
        } else {
            // Defensive fallback for an invalid persisted enum; normal layout
            // selection always resolves to one of the five named modes above.
            rects[0] = D2D1::RectF(l, t, mx, b);
            rects[1] = D2D1::RectF(mx, t, r, b);
        }
        return rects;
    }

    std::array<D2D1_RECT_F, 4> ComparePaneRects() const {
        const CompareLayout effectiveLayout = workspaceMode_ == WorkspaceMode::CompressionCompare
            ? CompareLayout::TwoVertical
            : compareSession_.Layout();
        return ComparePaneRectsForLayout(effectiveLayout);
    }

    std::optional<CompareRole> CompareCurtainPeerRole() const {
        for (CompareRole role : {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3}) {
            const std::size_t index = CompareRoleIndex(role);
            if (CompareRoleVisible(role) && compareSession_.PaneImage()[index] && compareSession_.PaneBitmap()[index]) {
                return role;
            }
        }
        return std::nullopt;
    }

    bool UpdateCompareActivePaneFromPointer(int x, int y) {
        if (!IsCompareVisualMode() || fasticc::IsPointerInteractionActive(pointerInteractionOwner_)) return false;
        const int pane = ComparePaneAtPoint(x, y);
        if (pane < 0 || pane == compareSession_.ActivePane()) return false;
        const int previous = compareSession_.ActivePane();
        // Session remains the sole pane authority. Hover is an input target,
        // never a click, focus transfer, role promotion or document mutation.
        compareSession_.SetActivePane(pane);
        InvalidateComparePane(previous); InvalidateComparePane(pane);
        UpdateToolbarState();
        return true;
    }

    int ComparePaneAtPoint(int x, int y) const {
        // The toolbar and compare candidate strip float above full-canvas compare
        // panes and must consume pointer input before any pane under them.
        if (ToolbarPanelContainsPoint(x, y)) return -1;
        if (CompareCandidateStripContainsPoint(x, y)) return -1;
        if (workspaceMode_ == WorkspaceMode::Compare && compareCurtainActive_) {
            const RECT canvas = ImageCanvasRect();
            if (x < canvas.left || x >= canvas.right || y < canvas.top || y >= canvas.bottom) return -1;
            const auto peer = CompareCurtainPeerRole();
            if (!peer) return -1;
            const float position = std::clamp(compareCurtainPosition_, 0.02f, 0.98f);
            const bool originalSide = compareCurtainVertical_
                ? static_cast<float>(x) <= canvas.left + (canvas.right - canvas.left) * position
                : static_cast<float>(y) <= canvas.top + (canvas.bottom - canvas.top) * position;
            const CompareRole role = originalSide ? CompareRole::Original : *peer;
            return ComparePaneForRole(role);
        }
        const auto rects = ComparePaneRects();
        for (int i = 0; i < ComparePaneCount(); ++i) {
            if (IsPointInsideRect(rects[static_cast<std::size_t>(i)], static_cast<float>(x), static_cast<float>(y))) return i;
        }
        return -1;
    }

    D2D1_RECT_F ComparePaneDestination(const DecodedImage& image, const D2D1_RECT_F& side, int pane) const {
        const std::size_t index = CompareStorageIndexForPane(pane);
        const float sideWidth = std::max(1.0f, side.right - side.left);
        const float sideHeight = std::max(1.0f, side.bottom - side.top);
        const float fit = std::min(sideWidth / image.width, sideHeight / image.height);
        const float scale = std::max(0.0001f, fit * compareSession_.ZoomFactor()[index]);
        const float centerX = (side.left + side.right) * 0.5f;
        const float centerY = (side.top + side.bottom) * 0.5f;
        const float left = centerX - compareSession_.CenterU()[index] * image.width * scale;
        const float top = centerY - compareSession_.CenterV()[index] * image.height * scale;
        return D2D1::RectF(left, top, left + image.width * scale, top + image.height * scale);
    }

    D2D1_RECT_F CompareRoleDestination(const DecodedImage& image, const D2D1_RECT_F& side, CompareRole role) const {
        const std::size_t index = CompareRoleIndex(role);
        const float sideWidth = std::max(1.0f, side.right - side.left);
        const float sideHeight = std::max(1.0f, side.bottom - side.top);
        const float fit = std::min(sideWidth / image.width, sideHeight / image.height);
        const float scale = std::max(0.0001f, fit * compareSession_.ZoomFactor()[index]);
        const float centerX = (side.left + side.right) * 0.5f;
        const float centerY = (side.top + side.bottom) * 0.5f;
        const float left = centerX - compareSession_.CenterU()[index] * image.width * scale;
        const float top = centerY - compareSession_.CenterV()[index] * image.height * scale;
        return D2D1::RectF(left, top, left + image.width * scale, top + image.height * scale);
    }

    bool CompareCurtainDividerHit(int x, int y) const {
        if (!compareCurtainActive_ || workspaceMode_ != WorkspaceMode::Compare) return false;
        const RECT canvas = ImageCanvasRect();
        if (x < canvas.left || x >= canvas.right || y < canvas.top || y >= canvas.bottom) return false;
        const float position = std::clamp(compareCurtainPosition_, 0.02f, 0.98f);
        const float divider = compareCurtainVertical_
            ? canvas.left + (canvas.right - canvas.left) * position
            : canvas.top + (canvas.bottom - canvas.top) * position;
        const float pointer = compareCurtainVertical_ ? static_cast<float>(x) : static_cast<float>(y);
        return std::fabs(pointer - divider) <= UiF(12.0f);
    }

    void UpdateCompareCurtainPosition(int x, int y) {
        const RECT canvas = ImageCanvasRect();
        const float extent = compareCurtainVertical_
            ? static_cast<float>(std::max(1L, canvas.right - canvas.left))
            : static_cast<float>(std::max(1L, canvas.bottom - canvas.top));
        const float coordinate = compareCurtainVertical_
            ? static_cast<float>(x - canvas.left) : static_cast<float>(y - canvas.top);
        compareCurtainPosition_ = std::clamp(coordinate / extent, 0.02f, 0.98f);
        InvalidateImagePresentation();
    }

    bool DrawCompareCurtainView(const RECT& paintRect) {
        if (!renderTarget_ || workspaceMode_ != WorkspaceMode::Compare || !compareCurtainActive_) return false;
        const auto peer = CompareCurtainPeerRole();
        if (!peer) return false;
        const std::size_t originalIndex = CompareRoleIndex(CompareRole::Original);
        const std::size_t peerIndex = CompareRoleIndex(*peer);
        const auto& originalImage = compareSession_.PaneImage()[originalIndex];
        const auto& peerImage = compareSession_.PaneImage()[peerIndex];
        ID2D1Bitmap* originalBitmap = compareSession_.PaneBitmap()[originalIndex];
        ID2D1Bitmap* peerBitmap = compareSession_.PaneBitmap()[peerIndex];
        if (!originalImage || !peerImage || !originalBitmap || !peerBitmap) return false;

        const RECT canvasRect = ImageCanvasRect();
        const D2D1_RECT_F canvas = D2D1::RectF(static_cast<float>(canvasRect.left), static_cast<float>(canvasRect.top),
            static_cast<float>(canvasRect.right), static_cast<float>(canvasRect.bottom));
        const float position = std::clamp(compareCurtainPosition_, 0.02f, 0.98f);
        D2D1_RECT_F originalClip = canvas;
        D2D1_RECT_F peerClip = canvas;
        float dividerCoordinate = 0.0f;
        if (compareCurtainVertical_) {
            dividerCoordinate = canvas.left + (canvas.right - canvas.left) * position;
            originalClip.right = dividerCoordinate;
            peerClip.left = dividerCoordinate;
        } else {
            dividerCoordinate = canvas.top + (canvas.bottom - canvas.top) * position;
            originalClip.bottom = dividerCoordinate;
            peerClip.top = dividerCoordinate;
        }

        const auto drawRole = [&](CompareRole role, std::size_t index, const std::shared_ptr<DecodedImage>& image,
                                  ID2D1Bitmap* bitmap, const D2D1_RECT_F& clip) {
            renderTarget_->PushAxisAlignedClip(clip, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);
            const D2D1_RECT_F destination = CompareRoleDestination(*image, canvas, role);
            auto* proof = CompareCmykProofBitmap(index);
            if (proof) {
                DrawBitmapScaled(proof, destination, 1.0f,
                    IsInteractivePresentation() ? D2D1_INTERPOLATION_MODE_LINEAR : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            } else if (compareTiledPresentation_[index].Matches(image.get())) {
                DrawTiledD2dPresentation(compareTiledPresentation_[index], destination, 1.0f,
                    IsInteractivePresentation() ? D2D1_INTERPOLATION_MODE_LINEAR : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            } else {
                DrawBitmapScaled(bitmap, destination, 1.0f,
                    IsInteractivePresentation() ? D2D1_INTERPOLATION_MODE_LINEAR : D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC);
            }
            if (!proof && CompareDrawIntersectsPaint(destination, clip, paintRect))
                comparePaintedRoles_ |= 1u << index;
            renderTarget_->PopAxisAlignedClip();
        };
        drawRole(CompareRole::Original, originalIndex, originalImage, originalBitmap, originalClip);
        drawRole(*peer, peerIndex, peerImage, peerBitmap, peerClip);

        ID2D1SolidColorBrush* dividerBrush = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 0.48f, 0.08f, 0.96f));
        if (dividerBrush) {
            if (compareCurtainVertical_) {
                renderTarget_->DrawLine(D2D1::Point2F(dividerCoordinate, canvas.top),
                    D2D1::Point2F(dividerCoordinate, canvas.bottom), dividerBrush, UiF(2.0f));
            } else {
                renderTarget_->DrawLine(D2D1::Point2F(canvas.left, dividerCoordinate),
                    D2D1::Point2F(canvas.right, dividerCoordinate), dividerBrush, UiF(2.0f));
            }
        }
        SafeRelease(dividerBrush);
        return true;
    }

    float MeasureCompareInfoTextWidth(const std::wstring& text, bool filename = false) const {
        if (text.empty()) return 0.0f;
        float width = UiF(static_cast<float>(text.size()) * (filename ? 7.5f : 7.0f));
        if (!dwriteFactory_ || !imageInfoTextFormat_) return width;
        Microsoft::WRL::ComPtr<IDWriteTextLayout> layout;
        if (SUCCEEDED(dwriteFactory_->CreateTextLayout(
                text.c_str(), static_cast<UINT32>(text.size()), imageInfoTextFormat_,
                UiF(4096.0f), UiF(32.0f), layout.GetAddressOf()))) {
            layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
            if (filename) layout->SetFontWeight(DWRITE_FONT_WEIGHT_NORMAL, {0u, static_cast<UINT32>(text.size())});
            DWRITE_TEXT_METRICS metrics{};
            if (SUCCEEDED(layout->GetMetrics(&metrics))) width = metrics.widthIncludingTrailingWhitespace;
        }
        return width;
    }

    std::wstring ComparePrefixBaseForPath(const std::wstring& path) const {
        return fasticc::DescribeCompareFamilyPath(path).familyKey;
    }



    void ActivatePrefixCompareRule(const std::wstring& sourcePath) {
        compareSession_.SetPrefixRule(ComparePrefixBaseForPath(sourcePath));
    }

    std::wstring CompareRuleSuffixForFilename(const std::wstring& filename) const {
        if (filename.empty()) return {};
        const auto descriptor = fasticc::DescribeCompareFamilyPath(filename);
        if (descriptor.explicitVariant) {
            return descriptor.variantLabel.empty() ? descriptor.variantKey : descriptor.variantLabel;
        }
        // Keep the suffix of Qiewer's crop exports in Compare labels.
        const std::wstring stem = std::filesystem::path(filename).stem().wstring();
        constexpr wchar_t cropSuffix[] = L"_crop";
        constexpr std::size_t cropSuffixLength = std::size(cropSuffix) - 1u;
        if (stem.size() > cropSuffixLength) {
            const std::size_t suffixStart = stem.size() - cropSuffixLength;
            if (_wcsicmp(stem.c_str() + suffixStart, cropSuffix) == 0) {
                return stem.substr(suffixStart + 1u);
            }
        }
        return {};
    }

    std::wstring CompactCompareFilenameToWidth(
        const std::wstring& displayName, const std::wstring& suffix, float maximumTextWidth,
        const std::wstring& preferredStemTail = {}) const {
        if (displayName.empty()) return suffix;
        const std::wstring full = displayName + suffix;
        if (MeasureCompareInfoTextWidth(full, true) <= maximumTextWidth) return full;

        // The extension is already shown by the format badge, so the filename lane
        // intentionally works on an extension-free display name. Preserve the
        // useful beginning/end and any automatic compare-family suffix instead.
        if (!preferredStemTail.empty() && displayName.size() >= preferredStemTail.size() &&
            displayName.compare(displayName.size() - preferredStemTail.size(), preferredStemTail.size(), preferredStemTail) == 0) {
            const std::wstring tail = preferredStemTail + suffix;
            const std::wstring tailOnly = L"…" + tail;
            if (MeasureCompareInfoTextWidth(tailOnly, true) <= maximumTextWidth) {
                const std::size_t prefixLength = displayName.size() - preferredStemTail.size();
                std::size_t low = 0u;
                std::size_t high = prefixLength;
                std::wstring best = tailOnly;
                while (low <= high) {
                    const std::size_t keep = low + (high - low) / 2u;
                    const std::wstring candidate = displayName.substr(0u, keep) + L"…" + tail;
                    if (MeasureCompareInfoTextWidth(candidate, true) <= maximumTextWidth) {
                        best = candidate;
                        low = keep + 1u;
                    } else {
                        if (keep == 0u) break;
                        high = keep - 1u;
                    }
                }
                return best;
            }
            if (MeasureCompareInfoTextWidth(tail, true) <= maximumTextWidth) return tail;
            for (std::size_t keep = preferredStemTail.size(); keep > 0u; --keep) {
                const std::wstring candidate = L"…" + preferredStemTail.substr(preferredStemTail.size() - keep);
                if (MeasureCompareInfoTextWidth(candidate, true) <= maximumTextWidth) return candidate;
            }
        }

        // General middle ellipsis: keep both the beginning and the end of the
        // extension-free filename, with a slight bias toward the tail.
        std::size_t low = 1u;
        std::size_t high = displayName.size();
        std::wstring best = L"…" + displayName.substr(displayName.size() - 1u) + suffix;
        while (low <= high) {
            const std::size_t keepTotal = low + (high - low) / 2u;
            const std::size_t tailKeep = std::min(displayName.size(), std::max<std::size_t>(1u, (keepTotal * 3u) / 5u));
            const std::size_t headKeep = std::min(displayName.size() - tailKeep, keepTotal - tailKeep);
            const std::wstring candidate = displayName.substr(0u, headKeep) + L"…" +
                displayName.substr(displayName.size() - tailKeep) + suffix;
            if (MeasureCompareInfoTextWidth(candidate, true) <= maximumTextWidth) {
                best = candidate;
                low = keepTotal + 1u;
            } else {
                if (keepTotal == 0u) break;
                high = keepTotal - 1u;
            }
        }
        if (MeasureCompareInfoTextWidth(best, true) <= maximumTextWidth) return best;

        for (std::size_t keep = std::min<std::size_t>(displayName.size(), 6u); keep >= 1u; --keep) {
            const std::wstring candidate = L"…" + displayName.substr(displayName.size() - keep) + suffix;
            if (MeasureCompareInfoTextWidth(candidate, true) <= maximumTextWidth) return candidate;
            if (keep == 1u) break;
        }
        return MeasureCompareInfoTextWidth(L"…" + suffix, true) <= maximumTextWidth ? L"…" + suffix : L"…";
    }

    std::wstring BuildCompareFilenamePresentation(
        const std::wstring& filename, float maximumTextWidth) const {
        std::wstring displayName = std::filesystem::path(filename).stem().wstring();
        if (displayName.empty()) displayName = filename;
        return CompactCompareFilenameToWidth(
            displayName, L"", maximumTextWidth, CompareRuleSuffixForFilename(filename));
    }

    void ReleaseCompareHudFilenameLayouts() {
        for (std::size_t index = 0; index < compareHudFilenameLayout_.size(); ++index) {
            SafeRelease(compareHudFilenameLayout_[index]);
            compareHudFilenameLayoutText_[index].clear();
        }
    }

    IDWriteTextLayout* CompareHudFilenameLayout(
        std::size_t index, const std::wstring& text, float width, float height) {
        auto*& layout = compareHudFilenameLayout_[index];
        if (layout && compareHudFilenameLayoutText_[index] == text) {
            layout->SetMaxWidth(width);
            layout->SetMaxHeight(height);
            return layout;
        }
        SafeRelease(layout);
        if (!dwriteFactory_ || FAILED(dwriteFactory_->CreateTextLayout(
                text.c_str(), static_cast<UINT32>(text.size()),
                imageInfoTextFormat_, width, height, &layout))) return nullptr;
        layout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_LEADING);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
        layout->SetFontWeight(DWRITE_FONT_WEIGHT_NORMAL, {0u, static_cast<UINT32>(text.size())});
        compareHudFilenameLayoutText_[index] = text;
        return layout;
    }

    bool ComparePaneHasDuplicateSource(int pane) const noexcept {
        if (workspaceMode_ != WorkspaceMode::Compare || pane < 0 || pane >= ComparePaneCount()) {
            return false;
        }
        const std::size_t index = CompareStorageIndexForPane(pane);
        const auto& image = compareSession_.PaneImage()[index];
        if (!image) return false;
        for (int otherPane = 0; otherPane < ComparePaneCount(); ++otherPane) {
            if (otherPane == pane) continue;
            const std::size_t otherIndex = CompareStorageIndexForPane(otherPane);
            const auto& otherImage = compareSession_.PaneImage()[otherIndex];
            if (!otherImage) continue;
            if (image.get() == otherImage.get()) return true;
            if (compareSession_.PaneSourceKind()[index] == ImageLoadSourceKind::File &&
                compareSession_.PaneSourceKind()[otherIndex] == ImageLoadSourceKind::File &&
                !compareSession_.PanePath()[index].empty() && !compareSession_.PanePath()[otherIndex].empty() &&
                SamePath(compareSession_.PanePath()[index], compareSession_.PanePath()[otherIndex])) {
                return true;
            }
        }
        return false;
    }

    void DrawComparePaneInfo(int pane, const D2D1_RECT_F& side, const D2D1_RECT_F& roleBox) {
        if (pane < 0 || pane >= ComparePaneCount()) return;
        const std::size_t index = CompareStorageIndexForPane(pane);
        compareHudFilenameRects_[index] = D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);
        compareHudFilenameFullNames_[index].clear();
        compareInfoHitRects_[index] = D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);
        compareFormatBadgeRects_[index] = D2D1::RectF(0.0f, 0.0f, 0.0f, 0.0f);
        if (workspaceMode_ != WorkspaceMode::Compare || !renderTarget_ ||
            !imageInfoTextFormat_ || !dwriteFactory_) return;
        const auto& image = compareSession_.PaneImage()[index];
        if (!image) return;
        const UINT width = image->sourceWidth ? image->sourceWidth : image->width;
        const UINT height = image->sourceHeight ? image->sourceHeight : image->height;
        if (width == 0u || height == 0u) return;
        if (fileDetailsHidden_) {
            DrawCompareZoomScalePill(pane, side, roleBox);
            return;
        }

        const std::wstring filename = CompareSourceDisplayName(index);
        const std::wstring displayName = filename.empty() ? L"剪贴板图片" : filename;
        const auto& path = compareSession_.PanePath()[index];
        const bool hasRealFile = compareSession_.PaneSourceKind()[index] == ImageLoadSourceKind::File && !path.empty();
        const std::wstring expansionKey = hasRealFile
            ? path
            : (L"#pane:" + std::to_wstring(index) + L":" + displayName);
        if (compareInfoExpandedPath_[index] != expansionKey) {
            CancelCompareShootingInfoRead(index);
            compareInfoExpanded_[index] = false;
            compareInfoExpansionAnimating_[index] = false;
            compareInfoExpansionStartedAt_[index] = 0u;
            compareInfoExpansionFrom_[index] = 0.0f;
            compareInfoExpandedPath_[index] = expansionKey;
        }

        std::wstring formatLabel = DisplayFormatName(path);
        if (formatLabel == L"JPEG" && CompareRawJpegCounterpart(index)) formatLabel = DisplayRasterCompanionFormatName(path);
        if (formatLabel.empty()) formatLabel = L"图片";
        if (image->sourceCmyk) {
            formatLabel = FormatBadgeLabelWithColorMode(formatLabel, true);
        }

        FileInfoCardSpec spec{};
        spec.bounds = side;
        spec.formatLabel = std::move(formatLabel);
        spec.cmykProofVisible = !compareDifferencePreviewActive_ && CompareCmykProofVisible(index);
        spec.formatButtonEnabled = !compareDifferencePreviewActive_ && CanSwitchCompareFormat(index);
        spec.formatHovered = (compareFormatHoveredRole_ == static_cast<int>(index));
        spec.expansionProgress = ComparePaneInfoExpansionProgress(index);
        spec.shootingSection = !compareDifferencePreviewActive_ && hasRealFile &&
            (IsRawExtension(path) || fasticc::IsJpegFamilyExtension(path));
        spec.shootingText = (spec.shootingSection && spec.expansionProgress > 0.001f)
            ? CurrentCompareShootingInfoText(index) : std::wstring_view{};
        spec.navigationHudActive = navigationProcessFeedbackActive_ &&
            compareNavigationFeedbackRoleIndex_ == static_cast<int>(index);
        spec.clearPersistentOverlays = false;
        spec.anchorTopRight = true;

        const std::wstring dimensions = std::to_wstring(width) + L" × " + std::to_wstring(height);
        const std::wstring fileSize = FormatFileSizeWithUnknown(
            compareSession_.PaneFileBytes()[index], compareSession_.PaneFileBytesKnown()[index]);
        spec.summaryText = dimensions + L" — " + fileSize;
        if (spec.expansionProgress > 0.001f) {
            const auto& identity = compareSession_.PaneIdentity()[index];
            AppendFileInfoDetailRow(spec, L"尺寸", dimensions);
            AppendFileInfoDetailRow(spec, L"文件大小", fileSize);
            AppendFileInfoDetailRow(spec, L"宽高比", FormatAspectRatio(width, height));
            if (hasRealFile) {
                AppendFileInfoDetailRow(spec, L"创建时间", FormatModifiedTimeWithUnknown(identity.creationTime, identity.valid, true));
                AppendFileInfoDetailRow(spec, L"修改时间", FormatModifiedTimeWithUnknown(identity.lastWrite, identity.valid, true));
            }
        }
        DrawFileInfoCard(spec, &compareInfoHitRects_[index], &compareFormatBadgeRects_[index]);

        const float gap = UiF(4.0f);
        const float padding = UiF(7.0f);
        float infoLeft = side.right - UiF(10.0f);
        if (compareInfoHitRects_[index].right > compareInfoHitRects_[index].left) {
            infoLeft = std::min(infoLeft, compareInfoHitRects_[index].left);
        }
        if (compareFormatBadgeRects_[index].right > compareFormatBadgeRects_[index].left) {
            infoLeft = std::min(infoLeft, compareFormatBadgeRects_[index].left);
        }
        const float right = std::max(roleBox.right, infoLeft - UiF(6.0f));
        const float contentWidth = right - roleBox.right - gap * 2.0f;
        const auto& identity = compareSession_.PaneIdentity()[index];
        const std::wstring creationTimeText = hasRealFile
            ? FormatCreationHourMinute(identity.creationTime, identity.valid)
            : std::wstring{};
        const float timeWidth = !creationTimeText.empty()
            ? (MeasureCompareInfoTextWidth(creationTimeText, false) + padding * 2.0f)
            : 0.0f;
        const std::wstring preferredVariantTail = CompareRuleSuffixForFilename(displayName);
        const float variantTailWidth = preferredVariantTail.empty() ? UiF(0.0f)
            : MeasureCompareInfoTextWidth(L"…" + preferredVariantTail, true);
        const float minimumFilenameLane = std::max(UiF(96.0f), variantTailWidth + padding * 2.0f);
        const bool showTimePill = timeWidth > 0.0f &&
            contentWidth > timeWidth + gap + padding * 2.0f + minimumFilenameLane;
        const float nameBudget = contentWidth - (showTimePill ? (timeWidth + gap) : 0.0f);
        if (nameBudget > padding * 2.0f) {
            const bool duplicate = ComparePaneHasDuplicateSource(pane);
            auto* background = GetCachedSolidColorBrush(duplicate
                ? PaletteColor(fasticc::UiPalette::kBrandLightFill, 0.98f)
                : PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.96f));
            auto* textBrush = GetCachedSolidColorBrush(PaletteColor(duplicate
                ? fasticc::UiPalette::kBrandLightText : fasticc::UiPalette::kTextPrimary));
            const float nameLimit = std::min(UiF(340.0f), nameBudget);
            const auto compact = BuildCompareFilenamePresentation(displayName, nameLimit - padding * 2.0f);
            const float nameWidth = std::min(nameLimit,
                MeasureCompareInfoTextWidth(compact, true) + padding * 2.0f);
            const float left = roleBox.right + gap;
            const auto nameBox = D2D1::RectF(left, roleBox.top, left + nameWidth, roleBox.bottom);
            compareHudFilenameRects_[index] = nameBox;
            compareHudFilenameFullNames_[index] = displayName;
            if (background) renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(nameBox, UiF(5.0f), UiF(5.0f)), background);
            auto* nameBorder = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kControlBorder, 0.78f));
            if (!duplicate && nameBorder) renderTarget_->DrawRoundedRectangle(
                D2D1::RoundedRect(nameBox, UiF(5.0f), UiF(5.0f)), nameBorder, UiF(1.0f));
            SafeRelease(nameBorder);
            if (duplicate) {
                auto* duplicateBorder = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandAccent));
                if (duplicateBorder) renderTarget_->DrawRoundedRectangle(
                    D2D1::RoundedRect(nameBox, UiF(5.0f), UiF(5.0f)), duplicateBorder, UiF(1.0f));
                SafeRelease(duplicateBorder);
            }
            if (textBrush) {
                imageInfoTextFormat_->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                if (auto* layout = CompareHudFilenameLayout(index, compact,
                        nameWidth - padding * 2.0f, roleBox.bottom - roleBox.top)) {
                    renderTarget_->DrawTextLayout(D2D1::Point2F(left + padding, roleBox.top),
                        layout, textBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
            if (showTimePill) {
                const float timeLeft = nameBox.right + gap;
                const auto timeBox = D2D1::RectF(timeLeft, roleBox.top, timeLeft + timeWidth, roleBox.bottom);
                compareHudFilenameRects_[index].right = std::max(compareHudFilenameRects_[index].right, timeBox.right);
                compareHudFilenameRects_[index].top = std::min(compareHudFilenameRects_[index].top, timeBox.top);
                compareHudFilenameRects_[index].bottom = std::max(compareHudFilenameRects_[index].bottom, timeBox.bottom);
                auto* timeBackground = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.96f));
                if (timeBackground) renderTarget_->FillRoundedRectangle(
                    D2D1::RoundedRect(timeBox, UiF(5.0f), UiF(5.0f)), timeBackground);
                auto* timeBorder = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kControlBorder, 0.78f));
                if (timeBorder) renderTarget_->DrawRoundedRectangle(
                    D2D1::RoundedRect(timeBox, UiF(5.0f), UiF(5.0f)), timeBorder, UiF(1.0f));
                SafeRelease(timeBorder);
                SafeRelease(timeBackground);
                IDWriteTextLayout* timeLayout = nullptr;
                if (textBrush && dwriteFactory_ && SUCCEEDED(dwriteFactory_->CreateTextLayout(
                        creationTimeText.c_str(), static_cast<UINT32>(creationTimeText.size()),
                        imageInfoTextFormat_, std::max(UiF(1.0f), timeWidth - padding * 2.0f),
                        roleBox.bottom - roleBox.top, &timeLayout)) && timeLayout) {
                    timeLayout->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
                    timeLayout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
                    timeLayout->SetWordWrapping(DWRITE_WORD_WRAPPING_NO_WRAP);
                    timeLayout->SetFontWeight(DWRITE_FONT_WEIGHT_NORMAL, {0u, static_cast<UINT32>(creationTimeText.size())});
                    renderTarget_->DrawTextLayout(D2D1::Point2F(timeLeft + padding, roleBox.top),
                        timeLayout, textBrush, D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
                SafeRelease(timeLayout);
            }
            SafeRelease(textBrush);
            SafeRelease(background);
        }
        DrawCompareZoomScalePill(pane, side, roleBox);
    }

    bool CompressionSaveRequestsRecycle(const std::wstring& source, const std::wstring& target) const {
        return !SamePath(source, target) && settings_.replaceSourceAfterFormatChange;
    }

    struct CompressionSavePresentation {
        const wchar_t* button;
        const wchar_t* detail;
    };

    CompressionSavePresentation CurrentCompressionSavePresentation() const {
        if (compression_.finalPath.empty()) return {L"保存新文件", L"原图保留"};
        if (SamePath(compression_.sourcePath, compression_.finalPath))
            return {L"替换原图", L"替换原图（可撤销）"};
        if (CompressionSaveRequestsRecycle(compression_.sourcePath, compression_.finalPath) &&
            fasticc::OperationGate::NativeRecycleAvailable())
            return {L"保存并回收原图", L"新文件保存成功后回收原图"};
        return {L"保存新文件", L"保存新文件并保留原图"};
    }

    void DrawCompressionSummary() {
        if (!renderTarget_ || workspaceMode_ != WorkspaceMode::CompressionCompare ||
            compression_.sourceBytes == 0u || compression_.candidateBytes == 0u || !timelineTextFormat_) return;

        // Compression metadata belongs to the result pane, not the center of
        // the whole canvas. The role badge remains on its own first row.
        const auto paneRects = ComparePaneRects();
        const D2D1_RECT_F resultPane = CompressionResultVisualSide(paneRects[1]);
        const std::filesystem::path targetPath(compression_.finalPath);
        std::wstring outputFormat = targetPath.extension().wstring();
        if (!outputFormat.empty()) {
            if (outputFormat.front() == L'.') outputFormat.erase(outputFormat.begin());
            std::transform(outputFormat.begin(), outputFormat.end(), outputFormat.begin(), [](wchar_t c) {
                return static_cast<wchar_t>(std::towupper(c));
            });
        }
        if (outputFormat.empty()) outputFormat = L"未知格式";

        std::wstring formatLine = outputFormat;
        if (compression_.jpegQuality > 0) {
            formatLine += L" · 质量 " + std::to_wstring(compression_.jpegQuality);
        } else if (compression_.pngQuality > 0) {
            formatLine += L" · 质量 " + std::to_wstring(compression_.pngQuality);
        }
        const std::wstring sizeLine = FormatFileSize(compression_.sourceBytes) + L" → " +
            FormatFileSize(compression_.candidateBytes);
        std::wstring outputLine = L"输出 ";
        if (compression_.outputWidth && compression_.outputHeight) {
            outputLine += std::to_wstring(compression_.outputWidth) + L" × " +
                std::to_wstring(compression_.outputHeight);
        } else {
            outputLine += L"尺寸未知";
        }
        const std::wstring dispositionLine = CurrentCompressionSavePresentation().detail;
        const std::wstring targetName = targetPath.filename().wstring();
        const float width = std::min(UiF(360.0f),
            resultPane.right - resultPane.left - UiF(20.0f));
        const float left = resultPane.left + UiF(10.0f);
        const float top = resultPane.top + UiF(44.0f);
        const float rowHeight = UiF(18.0f);
        const float verticalPadding = UiF(5.0f);
        const float availableHeight = resultPane.bottom - top - UiF(10.0f);
        if (width < UiF(24.0f) || availableHeight < rowHeight + 2.0f * verticalPadding) return;
        const int maxRows = targetName.empty() ? 3 : 4;
        const int visibleRows = std::min(maxRows, static_cast<int>((availableHeight - 2.0f * verticalPadding) / rowHeight));
        const float height = static_cast<float>(visibleRows) * rowHeight + 2.0f * verticalPadding;
        const std::wstring roleLabel = L"压缩结果";
        const float minimumRoleWidth = UiF(64.0f);
        const float maximumRoleWidth = std::max(minimumRoleWidth,
            resultPane.right - resultPane.left - UiF(20.0f));
        const float roleWidth = std::min(maximumRoleWidth,
            std::max(minimumRoleWidth, std::ceil(MeasureSingleLineTextWidth(roleLabel)) + UiF(18.0f)));
        const D2D1_RECT_F roleBox = D2D1::RectF(
            resultPane.left + UiF(10.0f), resultPane.top + UiF(10.0f),
            resultPane.left + UiF(10.0f) + roleWidth, resultPane.top + UiF(34.0f));
        const auto box = KeepMetadataHudClearOfPersistentOverlays(D2D1::RectF(
            left, top, left + width, top + height), resultPane, true, roleBox);

        ID2D1SolidColorBrush* background = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.97f));
        ID2D1SolidColorBrush* textBrush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kTextPrimary, 1.0f));
        ID2D1SolidColorBrush* secondaryBrush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kTextSecondary, 1.0f));
        auto* border = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kControlBorder, 0.92f));
        const auto rounded = D2D1::RoundedRect(box, UiF(6.0f), UiF(6.0f));
        if (background) renderTarget_->FillRoundedRectangle(rounded, background);
        if (border) renderTarget_->DrawRoundedRectangle(rounded, border, UiF(1.0f));
        SafeRelease(border);

        if (textBrush || secondaryBrush) {
            const float padding = UiF(8.0f);
            const auto rowRect = [&](int row) {
                const float y = box.top + verticalPadding + static_cast<float>(row) * rowHeight;
                return D2D1::RectF(box.left + padding, y, box.right - padding,
                    std::min(y + rowHeight, box.bottom - verticalPadding));
            };
            auto* primaryInk = textBrush ? textBrush : secondaryBrush;
            auto* secondaryInk = secondaryBrush ? secondaryBrush : textBrush;
            if (visibleRows == 1) {
                DrawThumbnailText(dispositionLine + L" · " + sizeLine, rowRect(0), primaryInk);
            } else {
                DrawThumbnailText(sizeLine, rowRect(0), primaryInk);
                if (visibleRows == 2) {
                    DrawThumbnailText(dispositionLine + L" · " + outputLine, rowRect(1), secondaryInk);
                } else {
                    DrawThumbnailText(formatLine, rowRect(1), secondaryInk);
                    DrawThumbnailText(dispositionLine + L" · " + outputLine, rowRect(2), secondaryInk);
                    if (visibleRows == 4) DrawThumbnailAddressText(L"目标文件  " + targetName,
                        rowRect(3), secondaryInk);
                }
            }
        }
        SafeRelease(secondaryBrush);
        SafeRelease(textBrush);
        SafeRelease(background);
    }
