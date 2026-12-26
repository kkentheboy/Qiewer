    struct PanBounds {
        float maxX = 0.0f;
        float maxY = 0.0f;
    };

    PanBounds ComputeNormalPanBounds() const {
        const auto imageSize = ViewportImageSize();
        PanBounds bounds{};
        if (!HasViewportImage()) return bounds;
        const RECT viewport = ActiveImageViewportRect();
        const float viewportWidth = static_cast<float>(viewport.right - viewport.left);
        const float viewportHeight = static_cast<float>(viewport.bottom - viewport.top);
        const float imageWidth = imageSize.cx * actualZoom_;
        const float imageHeight = imageSize.cy * actualZoom_;
        bounds.maxX = std::max(0.0f, (imageWidth - viewportWidth) * 0.5f);
        bounds.maxY = std::max(0.0f, (imageHeight - viewportHeight) * 0.5f);
        return bounds;
    }

    PanBounds ComputeUnlockedPanBounds() const {
        PanBounds bounds = ComputeNormalPanBounds();
        const RECT viewport = ActiveImageViewportRect();
        // Preserve the existing unlocked bounds for canvas drag and other
        // non-wheel inputs. Ordinary raster wheel uses StepWheelZoomPanAndAnchor
        // instead, which independently centers each non-overflowing axis.
        constexpr float kUnlockedOverscrollViewportFraction = 0.50f;
        const float viewportWidth = static_cast<float>(std::max<LONG>(0, viewport.right - viewport.left));
        const float viewportHeight = static_cast<float>(std::max<LONG>(0, viewport.bottom - viewport.top));
        bounds.maxX += viewportWidth * kUnlockedOverscrollViewportFraction;
        bounds.maxY += viewportHeight * kUnlockedOverscrollViewportFraction;
        return bounds;
    }

    void ClampPanToBounds(const PanBounds& bounds) {
        panX_ = std::clamp(panX_, -bounds.maxX, bounds.maxX);
        panY_ = std::clamp(panY_, -bounds.maxY, bounds.maxY);
    }

    bool OverscrollScaleEligible() const {
        if (!HasViewportImage() || ocrOverlay_.UsesSplitWorkspace()) return false;
        return CurrentScale() > FitScale() + 0.0005f;
    }

    bool PanWithinNormalBounds() const {
        const PanBounds bounds = ComputeNormalPanBounds();
        constexpr float epsilon = 0.75f;
        return panX_ >= -bounds.maxX - epsilon && panX_ <= bounds.maxX + epsilon &&
            panY_ >= -bounds.maxY - epsilon && panY_ <= bounds.maxY + epsilon;
    }

    void ResetOverscrollRuntime(bool clampNormal = false) {
        overscrollState_ = OverscrollState::Locked;
        overscrollArmingAxis_ = 0;
        overscrollArmingDirection_ = 0;
        overscrollArmingStartedAt_ = 0u;
        overscrollRearmStartedAt_ = 0u;
        if (clampNormal && HasViewportImage()) ClampPanToBounds(ComputeNormalPanBounds());
        RefreshUiFeedbackTicker();
    }

    void UpdateOverscrollRuntime(float dx, float dy, ULONGLONG now) {
        if (!OverscrollScaleEligible()) { ResetOverscrollRuntime(false); return; }
        const PanBounds bounds = ComputeNormalPanBounds();
        constexpr float edgeEpsilon = 0.75f;
        auto outwardX = [&]() -> int {
            if (bounds.maxX <= edgeEpsilon) return 0;
            if (dx > 0.0f && panX_ >= bounds.maxX - edgeEpsilon) return 1;
            if (dx < 0.0f && panX_ <= -bounds.maxX + edgeEpsilon) return -1;
            return 0;
        };
        auto outwardY = [&]() -> int {
            if (bounds.maxY <= edgeEpsilon) return 0;
            if (dy > 0.0f && panY_ >= bounds.maxY - edgeEpsilon) return 1;
            if (dy < 0.0f && panY_ <= -bounds.maxY + edgeEpsilon) return -1;
            return 0;
        };
        int axis = 0, direction = 0;
        const int ox = outwardX(), oy = outwardY();
        if (ox != 0 && (oy == 0 || std::fabs(dx) >= std::fabs(dy))) { axis = 1; direction = ox; }
        else if (oy != 0) { axis = 2; direction = oy; }

        if (overscrollState_ == OverscrollState::Locked) {
            if (axis != 0) {
                overscrollState_ = OverscrollState::Arming;
                overscrollArmingAxis_ = axis;
                overscrollArmingDirection_ = direction;
                overscrollArmingStartedAt_ = now;
                RefreshUiFeedbackTicker();
            }
            return;
        }
        if (overscrollState_ == OverscrollState::Arming) {
            if (axis == 0 || axis != overscrollArmingAxis_ || direction != overscrollArmingDirection_) {
                ResetOverscrollRuntime(false);
                return;
            }
            if (overscrollArmingStartedAt_ != 0u && now - overscrollArmingStartedAt_ >= 300u) {
                overscrollState_ = OverscrollState::Unlocked;
                overscrollArmingStartedAt_ = 0u;
                RefreshUiFeedbackTicker();
            }
            return;
        }
        if (overscrollState_ == OverscrollState::Rearming && axis != 0) {
            overscrollState_ = OverscrollState::Unlocked;
            overscrollRearmStartedAt_ = 0u;
            RefreshUiFeedbackTicker();
        }
    }

    void UpdateOverscrollRearmAfterPan(ULONGLONG now) {
        if (overscrollState_ != OverscrollState::Unlocked && overscrollState_ != OverscrollState::Rearming) return;
        if (!PanWithinNormalBounds()) {
            if (overscrollState_ == OverscrollState::Rearming) {
                overscrollState_ = OverscrollState::Unlocked;
                overscrollRearmStartedAt_ = 0u;
                RefreshUiFeedbackTicker();
            }
            return;
        }
        if (overscrollState_ == OverscrollState::Unlocked) {
            overscrollState_ = OverscrollState::Rearming;
            overscrollRearmStartedAt_ = now;
            RefreshUiFeedbackTicker();
        }
    }

    void AdvanceOverscrollRuntime(ULONGLONG now) {
        if (overscrollState_ == OverscrollState::Arming) {
            if (!(panning_ || gesturePanActive_) || !OverscrollScaleEligible()) {
                ResetOverscrollRuntime(false);
            } else if (overscrollArmingStartedAt_ != 0u && now - overscrollArmingStartedAt_ >= 300u) {
                overscrollState_ = OverscrollState::Unlocked;
                overscrollArmingStartedAt_ = 0u;
                RefreshUiFeedbackTicker();
            }
        } else if (overscrollState_ == OverscrollState::Rearming) {
            if (!PanWithinNormalBounds()) {
                overscrollState_ = OverscrollState::Unlocked;
                overscrollRearmStartedAt_ = 0u;
            } else if (overscrollRearmStartedAt_ != 0u && now - overscrollRearmStartedAt_ >= 1000u) {
                ResetOverscrollRuntime(true);
                InvalidateImageViewport();
            }
        }
    }

    void FinishOverscrollDirectGesture() {
        if (overscrollState_ == OverscrollState::Arming) ResetOverscrollRuntime(false);
        else if (overscrollState_ == OverscrollState::Unlocked && PanWithinNormalBounds()) {
            overscrollState_ = OverscrollState::Rearming;
            overscrollRearmStartedAt_ = UiMotionNowMs();
            RefreshUiFeedbackTicker();
        }
    }

    void ClampPan(bool allowUnlocked = false) {
        if (fitMode_ || !HasViewportImage()) {
            panX_ = 0.0f; panY_ = 0.0f;
            ResetOverscrollRuntime(false);
            return;
        }
        if (!allowUnlocked) {
            if (overscrollState_ != OverscrollState::Locked) ResetOverscrollRuntime(false);
            ClampPanToBounds(ComputeNormalPanBounds());
            return;
        }
        const bool unlocked = overscrollState_ == OverscrollState::Unlocked || overscrollState_ == OverscrollState::Rearming;
        ClampPanToBounds(unlocked ? ComputeUnlockedPanBounds() : ComputeNormalPanBounds());
    }

    void StartViewTransformAnimation(
        float targetScale, bool targetFit, float targetPanX = 0.0f, float targetPanY = 0.0f,
        float durationMs = 135.0f) {
        if (CanvasExpansionMustFit()) { KeepCanvasExpansionFit(); InvalidateImageViewport(); return; }
        if (!HasViewportImage()) return;
        PauseSpeculativePrefetchForViewportInteraction();
        ResetBrowseWheelZoomGroup();
        compareZoomAnimating_ = false;
        compareZoomAnimRoles_ = {};
        StopSmoothZoomTicker();
        if (!settings_.uiAnimations) {
            zoomAnimating_ = false;
            zoomEaseInOut_ = false;
            fitMode_ = targetFit;
            actualZoom_ = std::max(0.0001f, targetScale);
            zoomTarget_ = actualZoom_;
            panX_ = targetFit ? 0.0f : targetPanX;
            panY_ = targetFit ? 0.0f : targetPanY;
            ClampPan();
            InvalidateImageViewport();
            SyncNormalViewLockAfterManualZoom();
            ResumeSpeculativePrefetchAfterViewportInteraction();
            return;
        }
        zoomAnimating_ = false;
        zoomEaseInOut_ = false;

        const float startScale = CurrentScale();
        const float startPanX = fitMode_ ? 0.0f : panX_;
        const float startPanY = fitMode_ ? 0.0f : panY_;
        // Ease animations run in explicit-scale mode. Preserve the exact visual
        // start frame before leaving Fit so the first animated frame cannot jump.
        if (fitMode_) {
            fitMode_ = false;
            actualZoom_ = startScale;
            panX_ = 0.0f;
            panY_ = 0.0f;
        }
        zoomEaseInOut_ = true;
        zoomAnimTargetFit_ = targetFit;
        zoomAnimStartScale_ = startScale;
        zoomAnimTargetScale_ = targetScale;
        zoomAnimStartPanX_ = startPanX;
        zoomAnimStartPanY_ = startPanY;
        zoomAnimTargetPanX_ = targetPanX;
        zoomAnimTargetPanY_ = targetPanY;
        zoomAnimDurationMs_ = durationMs;
        zoomAnimStartTimeMs_ = UiMotionNowPreciseMs();
        zoomTarget_ = targetScale;
        zoomAnimating_ = true;
        SyncNormalViewLockAfterManualZoom();
        zoomLastQpc_ = fasticc::QueryPerformanceTicks();
        bool wakeSourceReady = true;
        if (zoomUsingFallbackTimer_) {
            wakeSourceReady = SetTimer(hwnd_, kZoomTimerId, UiAnimationTickMs(), nullptr) != 0u;
        } else if (!zoomTicker_.Running() && !zoomTicker_.StartUs(hwnd_, kMessageZoomTick, UiAnimationTickUs())) {
            zoomUsingFallbackTimer_ = SetTimer(hwnd_, kZoomTimerId, UiAnimationTickMs(), nullptr) != 0u;
            wakeSourceReady = zoomUsingFallbackTimer_;
        } else if (zoomTicker_.Running()) {
            zoomUsingFallbackTimer_ = false;
        }
        if (!wakeSourceReady) FinishSmoothZoomImmediately();
    }

    void SetFitMode() {
        EndEditorParameterScrub();
        if (CaptureControlledInputAction(L"Fit")) return;
        ResetBrowseWheelZoomGroup();
        ResetOverscrollRuntime(false);
        KillTimer(hwnd_, kZoomDetailDebounceTimerId);
        // Fit changes only the view transform. Keep any current/in-flight RAW
        // native result alive; the shared stable presentation check will commit it
        // against the final stable view instead of forcing a second RAW decode.
        imageLoad_.ClearRawActualSizeUpgrade();
        if (!HasViewportImage()) {
            fitMode_ = true;
            panX_ = 0.0f;
            panY_ = 0.0f;
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (fitMode_ && !zoomAnimating_) return;
        HideToolbarForViewportTransform();
        StartViewTransformAnimation(FitScale(), true, 0.0f, 0.0f, 135.0f);
    }

    void SetActualSize() {
        EndEditorParameterScrub();
        if (CaptureControlledInputAction(L"Actual")) return;
        if (CurrentHdrBrowse2D()) {
            HideToolbarForViewportTransform();
            StartViewTransformAnimation(1.0f, false);
            return;
        }
        if (!bitmap_) return;
        if (editorCanvasLogicalView_) {
            HideToolbarForViewportTransform();
            StartViewTransformAnimation(1.0f, false, 0.0f, 0.0f, 135.0f);
            return;
        }
        // 100% is defined in original pixels. Zero requests an unbounded source
        // decode instead of promoting a bounded proxy to the permanent source.
        if (currentImage_ && (currentImage_->displayProxy || currentImage_->fromRawPreview) &&
            !(currentImage_->fromRawPreview && RawFullDecodeKnownUnavailable(CurrentSourcePath()))) {
            if (currentImage_->fromRawPreview) {
                imageLoad_.SetRawActualSizeUpgrade(CurrentSourcePath(), imageLoad_.CurrentGeneration());
            } else {
                imageLoad_.ClearRawActualSizeUpgrade();
            }
            ArmCurrentFullUpgrade(0u, 0u);
        } else {
            imageLoad_.ClearRawActualSizeUpgrade();
        }
        float actualSizeScale = 1.0f;
        if (currentImage_ && currentImage_->displayProxy && currentImage_->width > 0u) {
            const UINT sourceWidth = ResolveDisplayedOutputDimensions().first;
            actualSizeScale = std::max(1.0f, static_cast<float>(sourceWidth) /
                static_cast<float>(currentImage_->width));
        }
        HideToolbarForViewportTransform();
        StartViewTransformAnimation(actualSizeScale, false, 0.0f, 0.0f, 135.0f);
    }

    void StartToggleFitActualZoom(int mouseX, int mouseY) {
        if (CanvasExpansionMustFit()) { KeepCanvasExpansionFit(); InvalidateImageViewport(); return; }
        const auto imageSize = ViewportImageSize();
        if (!HasViewportImage()) return;

        // Toggling Fit/100% is presentation-only. Do not demote or cancel RAW
        // native work; an already-ready/in-flight result is reusable at either view.
        PauseSpeculativePrefetchForViewportInteraction();
        ResetBrowseWheelZoomGroup();
        compareZoomAnimating_ = false;
        compareZoomAnimRoles_ = {};
        StopSmoothZoomTicker();
        zoomAnimating_ = false;
        zoomEaseInOut_ = false;

        const float fitScale = FitScale();
        const RECT canvas = ActiveImageViewportRect();
        const float canvasCenterX = (canvas.left + canvas.right) * 0.5f;
        const float canvasCenterY = (canvas.top + canvas.bottom) * 0.5f;

        if (fitMode_) {
            float actualSizeScale = 1.0f;
            if (!editorCanvasLogicalView_ && !CurrentHdrBrowse2D() && currentImage_->displayProxy && imageSize.cx > 0) {
                const UINT sourceWidth = ResolveDisplayedOutputDimensions().first;
                actualSizeScale = std::max(1.0f, static_cast<float>(sourceWidth) /
                    static_cast<float>(imageSize.cx));
            }
            if (!editorCanvasLogicalView_ && !CurrentHdrBrowse2D() && (currentImage_->fromRawPreview || currentImage_->displayProxy)) {
                if (currentImage_->fromRawPreview) {
                    imageLoad_.SetRawActualSizeUpgrade(CurrentSourcePath(), imageLoad_.CurrentGeneration());
                } else {
                    imageLoad_.ClearRawActualSizeUpgrade();
                }
                ArmCurrentFullUpgrade(0u, 0u);
            } else {
                imageLoad_.ClearRawActualSizeUpgrade();
            }

            const RECT fitViewport = ocrOverlay_.UsesSplitWorkspace()
                ? ActiveImageViewportRect()
                : ImageFitViewportRect();
            const int clampedX = std::clamp(mouseX, static_cast<int>(fitViewport.left), static_cast<int>(fitViewport.right));
            const int clampedY = std::clamp(mouseY, static_cast<int>(fitViewport.top), static_cast<int>(fitViewport.bottom));
            const D2D1_POINT_2F anchorImage = ScreenToImagePointForZoom(
                static_cast<float>(clampedX), static_cast<float>(clampedY));
            const D2D1_POINT_2F anchorScreen = D2D1::Point2F(
                static_cast<float>(clampedX), static_cast<float>(clampedY));

            const float targetZoom = actualSizeScale;
            float targetPanX = anchorScreen.x - canvasCenterX -
                (anchorImage.x - imageSize.cx * 0.5f) * targetZoom;
            float targetPanY = anchorScreen.y - canvasCenterY -
                (anchorImage.y - imageSize.cy * 0.5f) * targetZoom;

            const float viewportWidth = static_cast<float>(canvas.right - canvas.left);
            const float viewportHeight = static_cast<float>(canvas.bottom - canvas.top);
            const float maxX = std::max(0.0f, (imageSize.cx * targetZoom - viewportWidth) * 0.5f);
            const float maxY = std::max(0.0f, (imageSize.cy * targetZoom - viewportHeight) * 0.5f);
            targetPanX = std::clamp(targetPanX, -maxX, maxX);
            targetPanY = std::clamp(targetPanY, -maxY, maxY);

            fitMode_ = false;
            actualZoom_ = fitScale;
            panX_ = 0.0f;
            panY_ = 0.0f;

            zoomEaseInOut_ = true;
            zoomAnimTargetFit_ = false;
            zoomAnimStartScale_ = fitScale;
            zoomAnimTargetScale_ = targetZoom;
            zoomAnimStartPanX_ = 0.0f;
            zoomAnimStartPanY_ = 0.0f;
            zoomAnimTargetPanX_ = targetPanX;
            zoomAnimTargetPanY_ = targetPanY;
            zoomAnimDurationMs_ = 145.0f;
            zoomAnimStartTimeMs_ = UiMotionNowPreciseMs();
            zoomTarget_ = targetZoom;
        } else {
            imageLoad_.ClearRawActualSizeUpgrade();

            zoomEaseInOut_ = true;
            zoomAnimTargetFit_ = true;
            zoomAnimStartScale_ = actualZoom_;
            zoomAnimTargetScale_ = fitScale;
            zoomAnimStartPanX_ = panX_;
            zoomAnimStartPanY_ = panY_;
            zoomAnimTargetPanX_ = 0.0f;
            zoomAnimTargetPanY_ = 0.0f;
            zoomAnimDurationMs_ = 145.0f;
            zoomAnimStartTimeMs_ = UiMotionNowPreciseMs();
            zoomTarget_ = fitScale;
        }

        zoomAnimating_ = true;
        SyncNormalViewLockAfterManualZoom();
        zoomLastQpc_ = fasticc::QueryPerformanceTicks();
        bool wakeSourceReady = true;
        if (zoomUsingFallbackTimer_) {
            wakeSourceReady = SetTimer(hwnd_, kZoomTimerId, UiAnimationTickMs(), nullptr) != 0u;
        } else if (!zoomTicker_.Running() && !zoomTicker_.StartUs(hwnd_, kMessageZoomTick, UiAnimationTickUs())) {
            zoomUsingFallbackTimer_ = SetTimer(hwnd_, kZoomTimerId, UiAnimationTickMs(), nullptr) != 0u;
            wakeSourceReady = zoomUsingFallbackTimer_;
        } else if (zoomTicker_.Running()) {
            zoomUsingFallbackTimer_ = false;
        }
        if (!wakeSourceReady) FinishSmoothZoomImmediately();
    }

    void ToggleFitAndActual(int x = -1, int y = -1) {
        if (x < 0 || y < 0) {
            const RECT viewport = ocrOverlay_.UsesSplitWorkspace()
            ? ActiveImageViewportRect()
            : (fitMode_ ? ImageFitViewportRect() : ImageCanvasRect());
            x = (viewport.left + viewport.right) / 2;
            y = (viewport.top + viewport.bottom) / 2;
        }
        StartToggleFitActualZoom(x, y);
    }

    HCURSOR SamplerCursor() const {
        HCURSOR cursor = LoadCursorW(instance_, MAKEINTRESOURCEW(101));
        return cursor ? cursor : LoadCursorW(nullptr, IDC_CROSS);
    }

    static BYTE UnpremultiplySamplerChannel(BYTE value, BYTE alpha) noexcept {
        if (alpha == 0u) return 0u;
        if (alpha == 255u) return value;
        return static_cast<BYTE>(std::min(255u,
            (static_cast<unsigned int>(value) * 255u + alpha / 2u) / alpha));
    }

    bool ColorSamplerAllowed() const noexcept {
        if (!currentImage_ || !bitmap_ || SequenceActive() || IsSequenceWorkspace()) return false;
        if (workspaceMode_ == WorkspaceMode::Normal) {
            return !IsCropMode() && !IsChromaMode() && !compression_.busy &&
                !ocrBusy_ && !ocrOverlay_.IsVisible() &&
                !clipboardPasteBusy_ && !imageLoad_.IsForegroundActive();
        }
        return workspaceMode_ == WorkspaceMode::Compare && !autoCompareTransferActive_;
    }

    const std::vector<BYTE>* SamplerPixelsForImage(
        const std::shared_ptr<DecodedImage>& image, bool useCurrentAnimationFrame) const {
        if (!image) return nullptr;
        if (useCurrentAnimationFrame && image->IsAnimated() &&
            currentAnimationFrame_ < image->animationSrgbFrames.size()) {
            return &image->animationSrgbFrames[currentAnimationFrame_];
        }
        if (!image->srgbPixels.empty()) return &image->srgbPixels;
        if (!image->displayPixels.empty()) return &image->displayPixels;
        return nullptr;
    }

    std::shared_ptr<DecodedImage> BuildDifferenceHeatmap(
        const std::shared_ptr<DecodedImage>& geometryImage,
        const std::shared_ptr<DecodedImage>& otherImage) const {
        if (!geometryImage || !otherImage || geometryImage->width == 0u || geometryImage->height == 0u ||
            otherImage->width == 0u || otherImage->height == 0u) return {};
        const std::vector<BYTE>* firstPixels = SamplerPixelsForImage(geometryImage, false);
        const std::vector<BYTE>* secondPixels = SamplerPixelsForImage(otherImage, false);
        const std::size_t firstRequired = static_cast<std::size_t>(geometryImage->width) * geometryImage->height * 4u;
        const std::size_t secondRequired = static_cast<std::size_t>(otherImage->width) * otherImage->height * 4u;
        if (!firstPixels || !secondPixels || firstPixels->size() < firstRequired || secondPixels->size() < secondRequired) {
            return {};
        }

        // D is a hold-to-inspect gesture, so the heatmap must appear immediately.
        // A bounded 1600px working edge is enough for a full-pane difference view
        // while avoiding a synchronous 40-60MP CPU pass on camera originals.
        constexpr UINT kDifferenceMaximumEdge = 1600u;
        UINT outputWidth = geometryImage->width;
        UINT outputHeight = geometryImage->height;
        const UINT maximumEdge = std::max(outputWidth, outputHeight);
        if (maximumEdge > kDifferenceMaximumEdge) {
            const double scale = static_cast<double>(kDifferenceMaximumEdge) / static_cast<double>(maximumEdge);
            outputWidth = std::max<UINT>(1u, static_cast<UINT>(std::lround(outputWidth * scale)));
            outputHeight = std::max<UINT>(1u, static_cast<UINT>(std::lround(outputHeight * scale)));
        }

        auto heatmap = std::make_shared<DecodedImage>();
        heatmap->width = outputWidth;
        heatmap->height = outputHeight;
        heatmap->sourceWidth = geometryImage->sourceWidth ? geometryImage->sourceWidth : geometryImage->width;
        heatmap->sourceHeight = geometryImage->sourceHeight ? geometryImage->sourceHeight : geometryImage->height;
        heatmap->srgbPixels.resize(static_cast<std::size_t>(outputWidth) * outputHeight * 4u);

        std::vector<UINT> firstX(outputWidth);
        std::vector<UINT> secondX(outputWidth);
        for (UINT x = 0u; x < outputWidth; ++x) {
            firstX[x] = std::min<UINT>(geometryImage->width - 1u,
                static_cast<UINT>((static_cast<std::uint64_t>(x) * geometryImage->width) / outputWidth));
            secondX[x] = std::min<UINT>(otherImage->width - 1u,
                static_cast<UINT>((static_cast<std::uint64_t>(x) * otherImage->width) / outputWidth));
        }

        for (UINT y = 0u; y < outputHeight; ++y) {
            const UINT firstY = std::min<UINT>(geometryImage->height - 1u,
                static_cast<UINT>((static_cast<std::uint64_t>(y) * geometryImage->height) / outputHeight));
            const UINT secondY = std::min<UINT>(otherImage->height - 1u,
                static_cast<UINT>((static_cast<std::uint64_t>(y) * otherImage->height) / outputHeight));
            for (UINT x = 0u; x < outputWidth; ++x) {
                const std::size_t firstOffset =
                    (static_cast<std::size_t>(firstY) * geometryImage->width + firstX[x]) * 4u;
                const std::size_t secondOffset =
                    (static_cast<std::size_t>(secondY) * otherImage->width + secondX[x]) * 4u;
                const BYTE firstAlpha = (*firstPixels)[firstOffset + 3u];
                const BYTE secondAlpha = (*secondPixels)[secondOffset + 3u];
                const int firstBlue = UnpremultiplySamplerChannel((*firstPixels)[firstOffset + 0u], firstAlpha);
                const int firstGreen = UnpremultiplySamplerChannel((*firstPixels)[firstOffset + 1u], firstAlpha);
                const int firstRed = UnpremultiplySamplerChannel((*firstPixels)[firstOffset + 2u], firstAlpha);
                const int secondBlue = UnpremultiplySamplerChannel((*secondPixels)[secondOffset + 0u], secondAlpha);
                const int secondGreen = UnpremultiplySamplerChannel((*secondPixels)[secondOffset + 1u], secondAlpha);
                const int secondRed = UnpremultiplySamplerChannel((*secondPixels)[secondOffset + 2u], secondAlpha);
                const int difference = std::max({
                    std::abs(firstRed - secondRed),
                    std::abs(firstGreen - secondGreen),
                    std::abs(firstBlue - secondBlue),
                    std::abs(static_cast<int>(firstAlpha) - static_cast<int>(secondAlpha))});
                const BYTE intensity = static_cast<BYTE>(std::clamp(difference, 0, 255));
                const std::size_t outputOffset =
                    (static_cast<std::size_t>(y) * outputWidth + x) * 4u;
                heatmap->srgbPixels[outputOffset + 0u] = intensity;
                heatmap->srgbPixels[outputOffset + 1u] = intensity;
                heatmap->srgbPixels[outputOffset + 2u] = intensity;
                heatmap->srgbPixels[outputOffset + 3u] = 255u;
            }
        }
        return heatmap;
    }

    HRESULT CreateDifferenceBitmap(const DecodedImage& image, ID2D1Bitmap** output) {
        if (!output || image.width == 0u || image.height == 0u) return E_INVALIDARG;
        *output = nullptr;
        const std::size_t required = static_cast<std::size_t>(image.width) * image.height * 4u;
        if (image.srgbPixels.size() < required) return E_FAIL;
        HRESULT hr = EnsureRenderTarget();
        if (FAILED(hr)) return hr;
        const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED),
            96.0f, 96.0f);
        // Difference heatmaps are UI diagnostics. Do not pass them through the
        // optional black/white preview transform used for real image bitmaps.
        return renderTarget_->CreateBitmap(
            D2D1::SizeU(image.width, image.height), image.srgbPixels.data(),
            image.width * 4u, properties, output);
    }

    void ClearEditInspectionBitmaps(bool clearToggleState = false) {
        const bool wasVisible = editDifferencePreviewActive_ || editEffectsHidden_;
        editDifferencePreviewActive_ = false;
        editDifferenceImage_.reset();
        SafeRelease(editDifferenceBitmap_);
        SafeRelease(editOriginalInspectBitmap_);
        SafeRelease(editorClippingOverlayBitmap_);
        if (clearToggleState) {
            editEffectsHidden_ = false;
            editDifferenceKeyDown_ = false;
            editOriginalToggleKeyDown_ = false;
        }
        if (wasVisible) InvalidateImageViewport();
    }

    bool EnsureEditOriginalInspectBitmap() {
        if (!editWorkspaceRuntime_.Active() || !editWorkspaceRuntime_.OriginalPreview()) return false;
        if (editOriginalInspectBitmap_) return true;
        return SUCCEEDED(CreateBitmapForImage(
            *editWorkspaceRuntime_.OriginalPreview(), &editOriginalInspectBitmap_)) && editOriginalInspectBitmap_;
    }

    std::shared_ptr<DecodedImage> CurrentEditDifferenceResult() {
        if (!editWorkspaceRuntime_.Active() || !currentImage_) return {};
        if (editActiveTool_ != fasticc::EditTool::CropTransform || !cropHasSelection_) {
            return currentImage_;
        }

        // Crop tool presentation intentionally keeps currentImage_ untransformed so
        // the user can manipulate its overlay. H must inspect the final rendered
        // result without changing history/dirty state, so derive a transient crop
        // state from the live overlay and reuse EditSession's geometry seam only.
        const D2D1_RECT_F selected = NormalizeRect(cropRectImage_);
        fasticc::CropTransformState crop = CurrentEditSessionState().crop;
        crop.enabled = true;
        crop.left = std::clamp(
            selected.left / std::max(1.0f, static_cast<float>(currentImage_->width)), 0.0f, 1.0f);
        crop.top = std::clamp(
            selected.top / std::max(1.0f, static_cast<float>(currentImage_->height)), 0.0f, 1.0f);
        crop.right = std::clamp(
            selected.right / std::max(1.0f, static_cast<float>(currentImage_->width)), 0.0f, 1.0f);
        crop.bottom = std::clamp(
            selected.bottom / std::max(1.0f, static_cast<float>(currentImage_->height)), 0.0f, 1.0f);
        // D is a presentation-only inspection gesture. Never run the crop recipe
        // against a 40-100 MP native buffer on the UI thread just to build a
        // diagnostic heatmap. Bound the geometry source first, then reuse the
        // EditSession crop/rotation seam. Crop scale changes output pixel count,
        // not the normalized visible composition, so keep it at 1x for this
        // bounded inspection surface and let the heatmap itself remain <=1600 px.
        constexpr UINT kEditDifferenceGeometryEdge = 1600u;
        std::shared_ptr<DecodedImage> geometrySource = currentImage_;
        if (std::max(currentImage_->width, currentImage_->height) > kEditDifferenceGeometryEdge) {
            auto bounded = fasticc::BuildPreviewProxy(
                *currentImage_, kEditDifferenceGeometryEdge, {}, false);
            // A failed bound must never fall back to a native-size crop on the UI
            // thread. Failing the inspection gesture is safer than a multi-hundred
            // MiB temporary allocation or a visible input stall.
            if (!bounded) return {};
            geometrySource = std::move(bounded);
        }
        crop.scale = 1.0;
        // currentImage_ already includes the accepted whole-image orientation.
        crop.quarterTurns = 0;
        crop.rotationDegrees = cropRotationDegrees_;
        std::wstring error;
        return fasticc::RenderCropTransformPreview(*geometrySource, crop, {}, &error);
    }

    bool BeginEditDifferencePreview() {
        if (!editWorkspaceRuntime_.Active() || !editWorkspaceRuntime_.OriginalPreview() || !currentImage_) return false;
        const bool profile = fasticc::VerboseDiagnosticsEnabled();
        const auto startedAt = profile ? fasticc::QueryPerformanceTicks() : 0;
        editDifferencePreviewActive_ = false;
        editDifferenceImage_.reset();
        SafeRelease(editDifferenceBitmap_);
        const auto editedResult = CurrentEditDifferenceResult();
        auto heatmap = BuildDifferenceHeatmap(editedResult, editWorkspaceRuntime_.OriginalPreview());
        if (!heatmap) return false;
        const auto builtAt = profile ? fasticc::QueryPerformanceTicks() : 0;
        ID2D1Bitmap* bitmap = nullptr;
        if (FAILED(CreateDifferenceBitmap(*heatmap, &bitmap)) || !bitmap) {
            SafeRelease(bitmap);
            return false;
        }
        editDifferenceImage_ = std::move(heatmap);
        editDifferenceBitmap_ = bitmap;
        editDifferencePreviewActive_ = true;
        if (profile) {
            const auto uploadedAt = fasticc::QueryPerformanceTicks();
            const double ticksPerMs = static_cast<double>(qpcFrequency_.QuadPart) / 1000.0;
            fasticc::AppendDiagnosticLogVerbose(L"AUTO_OPT_PROFILE",
                L"stage=edit-difference route=edit-workspace mode=cpu-heatmap"
                L" buildMs=" + std::to_wstring(ticksPerMs > 0 ? (builtAt - startedAt) / ticksPerMs : 0.0) +
                L" d2dBitmapCreateMs=" + std::to_wstring(ticksPerMs > 0 ? (uploadedAt - builtAt) / ticksPerMs : 0.0) +
                L" width=" + std::to_wstring(editDifferenceImage_->width) +
                L" height=" + std::to_wstring(editDifferenceImage_->height) +
                L" qpc=" + std::to_wstring(uploadedAt));
        }
        InvalidateImageViewport();
        return true;
    }

    void RefreshEditInspectionAfterMutation() {
        if (!editWorkspaceRuntime_.Active()) return;
        SafeRelease(editOriginalInspectBitmap_);
        if (editDifferenceKeyDown_) BeginEditDifferencePreview();
        else if (editDifferencePreviewActive_) {
            editDifferencePreviewActive_ = false;
            editDifferenceImage_.reset();
            SafeRelease(editDifferenceBitmap_);
        }
        if (editEffectsHidden_) EnsureEditOriginalInspectBitmap();
    }

    void ToggleEditOriginalInspection() {
        if (!editWorkspaceRuntime_.Active()) return;
        editEffectsHidden_ = !editEffectsHidden_;
        if (editEffectsHidden_ && !EnsureEditOriginalInspectBitmap()) {
            editEffectsHidden_ = false;
            return;
        }
        InvalidateImageViewport();
    }

    void ClearCompareDifferencePreview(bool invalidate = true) {
        const bool wasActive = compareDifferencePreviewActive_;
        compareDifferencePreviewActive_ = false;
        for (std::size_t index = 0u; index < compareDifferenceBitmap_.size(); ++index) {
            SafeRelease(compareDifferenceBitmap_[index]);
            compareDifferenceImage_[index].reset();
        }
        if (invalidate && wasActive) InvalidateVisibleComparePanes();
    }

    bool BeginCompareDifferencePreview() {
        if (!IsCompareVisualMode() || autoCompareTransferActive_) return false;
        ClearCompareDifferencePreview(false);

        const int originalPane = ComparePaneForRole(CompareRole::Original);
        std::shared_ptr<DecodedImage> originalImage;
        if (originalPane >= 0) {
            originalImage = compareSession_.PaneImage()[CompareStorageIndexForPane(originalPane)];
        }

        int preferredComparePane = -1;
        if (compareSession_.ActivePane() >= 0 && compareSession_.ActivePane() < ComparePaneCount() &&
            CompareRoleAtPane(compareSession_.ActivePane()) != CompareRole::Original &&
            compareSession_.PaneImage()[CompareStorageIndexForPane(compareSession_.ActivePane())]) {
            preferredComparePane = compareSession_.ActivePane();
        }
        if (preferredComparePane < 0) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                if (CompareRoleAtPane(pane) == CompareRole::Original) continue;
                if (compareSession_.PaneImage()[CompareStorageIndexForPane(pane)]) {
                    preferredComparePane = pane;
                    break;
                }
            }
        }

        // The overwhelmingly common case is a two-pane same-size comparison.
        // Difference is symmetric, so build/upload it once and share the exact
        // same heatmap between both panes. This keeps D effectively instant.
        if (ComparePaneCount() == 2) {
            const std::size_t firstIndex = CompareStorageIndexForPane(0);
            const std::size_t secondIndex = CompareStorageIndexForPane(1);
            const auto& firstImage = compareSession_.PaneImage()[firstIndex];
            const auto& secondImage = compareSession_.PaneImage()[secondIndex];
            if (firstImage && secondImage && firstImage->width == secondImage->width &&
                firstImage->height == secondImage->height) {
                auto heatmap = BuildDifferenceHeatmap(firstImage, secondImage);
                ID2D1Bitmap* bitmap = nullptr;
                if (heatmap && SUCCEEDED(CreateDifferenceBitmap(*heatmap, &bitmap)) && bitmap) {
                    compareDifferenceImage_[firstIndex] = heatmap;
                    compareDifferenceImage_[secondIndex] = heatmap;
                    compareDifferenceBitmap_[firstIndex] = bitmap;
                    bitmap->AddRef();
                    compareDifferenceBitmap_[secondIndex] = bitmap;
                    compareDifferencePreviewActive_ = true;
                    InvalidateVisibleComparePanes();
                    return true;
                }
                SafeRelease(bitmap);
            }
        }

        int generated = 0;
        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            const std::size_t index = CompareStorageIndexForPane(pane);
            const auto& geometryImage = compareSession_.PaneImage()[index];
            if (!geometryImage) continue;

            std::shared_ptr<DecodedImage> otherImage;
            if (CompareRoleAtPane(pane) == CompareRole::Original) {
                if (preferredComparePane >= 0) {
                    otherImage = compareSession_.PaneImage()[CompareStorageIndexForPane(preferredComparePane)];
                }
            } else if (originalImage) {
                otherImage = originalImage;
            } else {
                for (int otherPane = 0; otherPane < ComparePaneCount(); ++otherPane) {
                    if (otherPane == pane) continue;
                    const auto& candidate = compareSession_.PaneImage()[CompareStorageIndexForPane(otherPane)];
                    if (candidate) { otherImage = candidate; break; }
                }
            }
            if (!otherImage) continue;

            auto heatmap = BuildDifferenceHeatmap(geometryImage, otherImage);
            if (!heatmap) continue;
            ID2D1Bitmap* bitmap = nullptr;
            if (FAILED(CreateDifferenceBitmap(*heatmap, &bitmap)) || !bitmap) {
                SafeRelease(bitmap);
                continue;
            }
            compareDifferenceImage_[index] = std::move(heatmap);
            compareDifferenceBitmap_[index] = bitmap;
            ++generated;
        }

        compareDifferencePreviewActive_ = generated > 0;
        if (compareDifferencePreviewActive_) InvalidateVisibleComparePanes();
        return compareDifferencePreviewActive_;
    }

    void RefreshCompareInspectionStateAfterMutation() {
        if (workspaceMode_ != WorkspaceMode::Compare) return;
        // D is a hold gesture. If a pane finishes loading/upgrading or the visible
        // role layout changes while the key is still down, refresh the heatmap
        // instead of leaving a stale diagnostic frame on screen.
        if (compareDifferenceKeyDown_) {
            BeginCompareDifferencePreview();
        } else if (compareDifferencePreviewActive_) {
            ClearCompareDifferencePreview(false);
        }
        // The synchronized sampler stores both values and panel positions. Reflow
        // them whenever pane content/geometry changes so old panels cannot linger.
        if (colorSamplerActive_) {
            UpdateCompareColorSampler(colorSamplerLastPoint_.x, colorSamplerLastPoint_.y, false);
        }
    }

    D2D1_RECT_F ColorSamplerOverlayRectForPointInBounds(
        int x, int y, const D2D1_RECT_F& bounds, bool compact,
        const std::array<D2D1_RECT_F, 8>& localObstacles = {}) const {
        const float margin = UiF(6.0f);
        const auto safe = D2D1::RectF(bounds.left + margin, bounds.top + margin,
            bounds.right - margin, bounds.bottom - margin);
        const float width = std::min(UiF(compact ? 146.0f : 162.0f), safe.right - safe.left);
        const float height = std::min(UiF(compact ? 80.0f : 92.0f), safe.bottom - safe.top);
        if (width < UiF(24.0f) || height < UiF(18.0f)) return {};
        const float gap = UiF(compact ? 10.0f : 16.0f);
        float left = static_cast<float>(x) + gap;
        float top = static_cast<float>(y) + gap;
        if (left + width > safe.right) left = static_cast<float>(x) - width - gap;
        if (top + height > safe.bottom) top = static_cast<float>(y) - height - gap;
        const float px = static_cast<float>(x), py = static_cast<float>(y);
        const auto sample = D2D1::RectF(px - UiF(2.0f), py - UiF(2.0f), px + UiF(2.0f), py + UiF(2.0f));
        return KeepMetadataHudClearOfPersistentOverlays(D2D1::RectF(left, top, left + width, top + height),
            safe, !compact, sample, localObstacles);
    }

    D2D1_RECT_F ColorSamplerOverlayRectForPoint(int x, int y) const {
        const RECT viewport = ImageViewportRect();
        return ColorSamplerOverlayRectForPointInBounds(
            x, y, D2D1::RectF(static_cast<float>(viewport.left), static_cast<float>(viewport.top),
                static_cast<float>(viewport.right), static_cast<float>(viewport.bottom)), false);
    }

    void RecordFeedbackPaintRect(D2D1_RECT_F& previous, const D2D1_RECT_F& current,
                                 bool feedbackTickerActive = false) {
        if (previous.left == current.left && previous.top == current.top &&
            previous.right == current.right && previous.bottom == current.bottom) return;
        // Small slide motion is already covered by the feedback ticker's dirty
        // halo. Do not turn a timed animation into an unpaced WM_PAINT loop.
        const float halo = UiF(3.0f);
        const bool smallMove = feedbackTickerActive &&
            previous.right > previous.left && previous.bottom > previous.top &&
            current.right > current.left && current.bottom > current.top &&
            std::fabs(previous.left - current.left) <= halo &&
            std::fabs(previous.top - current.top) <= halo &&
            std::fabs(previous.right - current.right) <= halo &&
            std::fabs(previous.bottom - current.bottom) <= halo;
        if (!smallMove) InvalidateOverlayRect(previous);
        previous = current;
        if (!smallMove) InvalidateOverlayRect(current);
    }

    void InvalidateOverlayRect(const D2D1_RECT_F& rect) {
        if (rect.right <= rect.left || rect.bottom <= rect.top || !hwnd_) return;
        RECT dirty{
            static_cast<LONG>(std::floor(rect.left - UiF(3.0f))),
            static_cast<LONG>(std::floor(rect.top - UiF(3.0f))),
            static_cast<LONG>(std::ceil(rect.right + UiF(3.0f))),
            static_cast<LONG>(std::ceil(rect.bottom + UiF(3.0f)))};
        InvalidateRect(hwnd_, &dirty, FALSE);
    }

    bool ReadColorSamplerAtNormalized(
        std::size_t index, float u, float v, ColorSamplerReading& reading) const {
        reading = {};
        const auto& image = compareSession_.PaneImage()[index];
        if (!image || image->width == 0u || image->height == 0u) return false;
        const auto& playback = compareAnimation_[index];
        const std::vector<BYTE>* pixels =
            playback.bitmap && playback.bitmap == compareSession_.PaneBitmap()[index] &&
            playback.frame < image->animationSrgbFrames.size()
                ? &image->animationSrgbFrames[playback.frame] : SamplerPixelsForImage(image, false);
        const std::size_t required = static_cast<std::size_t>(image->width) * image->height * 4u;
        if (!pixels || pixels->size() < required) return false;
        const UINT px = static_cast<UINT>(std::clamp<int>(
            static_cast<int>(std::floor(std::clamp(u, 0.0f, 1.0f) * image->width)),
            0, static_cast<int>(image->width) - 1));
        const UINT py = static_cast<UINT>(std::clamp<int>(
            static_cast<int>(std::floor(std::clamp(v, 0.0f, 1.0f) * image->height)),
            0, static_cast<int>(image->height) - 1));
        const std::size_t offset = (static_cast<std::size_t>(py) * image->width + px) * 4u;
        reading.alpha = (*pixels)[offset + 3u];
        reading.blue = UnpremultiplySamplerChannel((*pixels)[offset + 0u], reading.alpha);
        reading.green = UnpremultiplySamplerChannel((*pixels)[offset + 1u], reading.alpha);
        reading.red = UnpremultiplySamplerChannel((*pixels)[offset + 2u], reading.alpha);
        wchar_t hex[16]{};
        swprintf_s(hex, L"#%02X%02X%02X", reading.red, reading.green, reading.blue);
        reading.hex = hex;
        reading.valid = true;
        return true;
    }

    void UpdateCompareColorSampler(int x, int y, bool invalidate) {
        const auto previous = compareColorSamplerReadings_;
        for (auto& reading : compareColorSamplerReadings_) reading = {};
        colorSamplerReading_ = {};

        if (TemporaryGroupPanelContainsPoint(x, y)) {
            if (invalidate) {
                for (const auto& reading : previous) InvalidateOverlayRect(reading.overlayRect);
            }
            return;
        }
        const int sourcePane = ComparePaneAtPoint(x, y);
        if (sourcePane < 0) {
            if (invalidate) {
                for (const auto& reading : previous) InvalidateOverlayRect(reading.overlayRect);
            }
            return;
        }
        const std::size_t sourceIndex = CompareStorageIndexForPane(sourcePane);
        const auto& sourceImage = compareSession_.PaneImage()[sourceIndex];
        if (!sourceImage) {
            if (invalidate) {
                for (const auto& reading : previous) InvalidateOverlayRect(reading.overlayRect);
            }
            colorSamplerLastPoint_ = POINT{x, y};
            return;
        }
        const auto rects = ComparePaneRects();
        D2D1_RECT_F sourceSide = rects[static_cast<std::size_t>(sourcePane)];
        sourceSide = CurrentCompareVisualSide(sourceSide, CompareRoleAtPane(sourcePane));
        const D2D1_RECT_F sourceDestination = ComparePaneDestination(*sourceImage, sourceSide, sourcePane);
        if (!IsPointInsideRect(sourceDestination, static_cast<float>(x), static_cast<float>(y))) {
            if (invalidate) {
                for (const auto& reading : previous) InvalidateOverlayRect(reading.overlayRect);
            }
            return;
        }
        const float u = std::clamp((static_cast<float>(x) - sourceDestination.left) /
            std::max(0.0001f, sourceDestination.right - sourceDestination.left), 0.0f, 1.0f);
        const float v = std::clamp((static_cast<float>(y) - sourceDestination.top) /
            std::max(0.0001f, sourceDestination.bottom - sourceDestination.top), 0.0f, 1.0f);

        for (int pane = 0; pane < ComparePaneCount(); ++pane) {
            const std::size_t index = CompareStorageIndexForPane(pane);
            const auto& image = compareSession_.PaneImage()[index];
            ColorSamplerReading reading;
            if (!ReadColorSamplerAtNormalized(index, u, v, reading)) continue;
            D2D1_RECT_F side = rects[static_cast<std::size_t>(pane)];
            side = CurrentCompareVisualSide(side, CompareRoleAtPane(pane));
            const D2D1_RECT_F destination = ComparePaneDestination(*image, side, pane);
            const int sampleX = static_cast<int>(std::lround(destination.left +
                u * (destination.right - destination.left)));
            const int sampleY = static_cast<int>(std::lround(destination.top +
                v * (destination.bottom - destination.top)));
            reading.clientPoint = POINT{sampleX, sampleY};
            reading.overlayRect = ColorSamplerOverlayRectForPointInBounds(sampleX, sampleY, side, true,
                {{compareInfoHitRects_[index], compareFormatBadgeRects_[index], compareHudFilenameRects_[index]}});
            compareColorSamplerReadings_[index] = std::move(reading);
        }
        colorSamplerReading_ = compareColorSamplerReadings_[sourceIndex];
        colorSamplerLastPoint_ = POINT{x, y};
        if (invalidate) {
            for (const auto& reading : previous) InvalidateOverlayRect(reading.overlayRect);
            for (const auto& reading : compareColorSamplerReadings_) InvalidateOverlayRect(reading.overlayRect);
        }
    }

    bool ReadColorSamplerAtPoint(int x, int y, ColorSamplerReading& reading) const {
        reading = {};
        if (TemporaryGroupPanelContainsPoint(x, y)) return false;
        std::shared_ptr<DecodedImage> image;
        D2D1_RECT_F destination{};
        const std::vector<BYTE>* pixels = nullptr;
        if (workspaceMode_ == WorkspaceMode::Compare) {
            const int pane = ComparePaneAtPoint(x, y);
            if (pane < 0) return false;
            const std::size_t index = CompareStorageIndexForPane(pane);
            image = compareSession_.PaneImage()[index];
            if (!image) return false;
            const auto rects = ComparePaneRects();
            destination = ComparePaneDestination(*image, rects[static_cast<std::size_t>(pane)], pane);
            pixels = SamplerPixelsForImage(image, false);
        } else if (workspaceMode_ == WorkspaceMode::Normal) {            image = currentImage_;
            if (!image) return false;
            destination = DestinationRect();
            pixels = SamplerPixelsForImage(image, image == currentImage_);
        } else {
            return false;
        }
        if (!pixels || image->width == 0u || image->height == 0u ||
            !IsPointInsideRect(destination, static_cast<float>(x), static_cast<float>(y))) return false;
        const float dw = std::max(0.0001f, destination.right - destination.left);
        const float dh = std::max(0.0001f, destination.bottom - destination.top);
        const UINT px = static_cast<UINT>(std::clamp<int>(
            static_cast<int>(std::floor((x - destination.left) * image->width / dw)),
            0, static_cast<int>(image->width) - 1));
        const UINT py = static_cast<UINT>(std::clamp<int>(
            static_cast<int>(std::floor((y - destination.top) * image->height / dh)),
            0, static_cast<int>(image->height) - 1));
        const std::size_t offset = (static_cast<std::size_t>(py) * image->width + px) * 4u;
        if (offset + 3u >= pixels->size()) return false;
        reading.alpha = (*pixels)[offset + 3u];
        reading.blue = UnpremultiplySamplerChannel((*pixels)[offset + 0u], reading.alpha);
        reading.green = UnpremultiplySamplerChannel((*pixels)[offset + 1u], reading.alpha);
        reading.red = UnpremultiplySamplerChannel((*pixels)[offset + 2u], reading.alpha);
        wchar_t hex[16]{};
        swprintf_s(hex, L"#%02X%02X%02X", reading.red, reading.green, reading.blue);
        reading.hex = hex;
        reading.valid = true;
        reading.clientPoint = POINT{x, y};
        reading.overlayRect = ColorSamplerOverlayRectForPoint(x, y);
        return true;
    }

    void UpdateColorSampler(int x, int y, bool invalidate = true) {
        if (!colorSamplerActive_) return;
        ClearColorSamplerCopyFeedback();
        if (workspaceMode_ == WorkspaceMode::Compare) {
            UpdateCompareColorSampler(x, y, invalidate);
            return;
        }
        const D2D1_RECT_F previous = colorSamplerReading_.overlayRect;
        ColorSamplerReading next;
        ReadColorSamplerAtPoint(x, y, next);
        colorSamplerReading_ = std::move(next);
        colorSamplerLastPoint_ = POINT{x, y};
        if (invalidate) {
            InvalidateOverlayRect(previous);
            InvalidateOverlayRect(colorSamplerReading_.overlayRect);
        }
    }

    void ExitColorSampler(bool showFeedback = false) {
        if (!colorSamplerActive_) return;
        ClearColorSamplerCopyFeedback();
        const D2D1_RECT_F oldRect = colorSamplerReading_.overlayRect;
        const auto oldCompareReadings = compareColorSamplerReadings_;
        colorSamplerActive_ = false;
        colorSamplerReading_ = {};
        for (auto& reading : compareColorSamplerReadings_) reading = {};
        InvalidateOverlayRect(oldRect);
        for (const auto& reading : oldCompareReadings) InvalidateOverlayRect(reading.overlayRect);
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        if (showFeedback) ShowToast(L"取色器已关闭", fasticc::UiToastKind::ActionSuccess);
    }

    void ExitColorSamplerForExclusiveWorkspace() {
        colorSamplerToggleKeyDown_ = false;
        if (colorSamplerActive_) ExitColorSampler();
    }

    void ToggleColorSampler() {
        if (colorSamplerActive_) {
            ExitColorSampler(true);
            return;
        }
        if (!ColorSamplerAllowed()) {
            ShowToast(L"当前模式不能使用取色器");
            return;
        }
        colorSamplerActive_ = true;
        if (workspaceMode_ == WorkspaceMode::Compare) ScheduleNextCompareNativeWarmup();
        POINT point{};
        GetCursorPos(&point);
        ScreenToClient(hwnd_, &point);
        UpdateColorSampler(point.x, point.y, false);
        InvalidateOverlayRect(colorSamplerReading_.overlayRect);
        SetCursor(SamplerCursor());
        ShowToast(workspaceMode_ == WorkspaceMode::Compare
            ? L"取色器：各分栏同步取样 · 点击复制当前分栏 HEX · I / Esc 退出"
            : L"取色器：移动查看颜色 · 点击复制十六进制 · I / Esc 退出");
    }

    void ClearColorSamplerCopyFeedback() {
        if (!colorSamplerCopyConfirmed_) return;
        colorSamplerCopyConfirmed_ = false;
        InvalidateOverlayRect(colorSamplerReading_.overlayRect);
    }

    void CopyColorSamplerHex() {
        if (!colorSamplerActive_ || !colorSamplerReading_.valid || colorSamplerReading_.hex.empty()) return;
        if (CopyTextToClipboard(colorSamplerReading_.hex)) {
            ShowActionToast(L"已复制 " + colorSamplerReading_.hex);
            colorSamplerCopyConfirmed_ = toastActive_;
            if (colorSamplerCopyConfirmed_) InvalidateOverlayRect(colorSamplerReading_.overlayRect);
        } else {
            ShowToast(L"复制颜色失败", fasticc::UiToastKind::WarningOrError);
        }
    }

    void DrawColorSamplerReadingPanel(const ColorSamplerReading& reading, bool compact, bool copied) {
        if (!reading.valid || !renderTarget_ || !timelineTextFormat_) return;
        const D2D1_RECT_F box = reading.overlayRect;
        if (box.right <= box.left || box.bottom <= box.top) return;
        renderTarget_->PushAxisAlignedClip(box, D2D1_ANTIALIAS_MODE_ALIASED);
        ID2D1SolidColorBrush* panel = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.98f));
        ID2D1SolidColorBrush* border = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kPrimarySubmit));
        ID2D1SolidColorBrush* swatch = nullptr;
        renderTarget_->CreateSolidColorBrush(MapColorForTarget(D2D1::ColorF(
            reading.red / 255.0f, reading.green / 255.0f, reading.blue / 255.0f, 1.0f)), &swatch);
        ID2D1SolidColorBrush* text = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kTextPrimary));
        const auto rounded = D2D1::RoundedRect(box, UiF(compact ? 6.0f : 8.0f), UiF(compact ? 6.0f : 8.0f));
        if (panel) renderTarget_->FillRoundedRectangle(rounded, panel);
        if (border) renderTarget_->DrawRoundedRectangle(rounded, border, UiF(1.0f));
        if (box.bottom - box.top < UiF(compact ? 49.0f : 56.0f)) {
            // Preserve the value used by the existing click-to-copy action when
            // the pane cannot accommodate the full swatch and RGB/HEX rows.
            DrawThumbnailText(reading.hex, D2D1::RectF(box.left + UiF(3.0f), box.top,
                box.right - UiF(3.0f), box.bottom), text, DWRITE_TEXT_ALIGNMENT_CENTER);
            SafeRelease(text); SafeRelease(swatch); SafeRelease(border); SafeRelease(panel);
            renderTarget_->PopAxisAlignedClip();
            return;
        }
        const float inset = UiF(compact ? 7.0f : 8.0f);
        const float swatchHeight = std::max(0.0f, std::min(UiF(compact ? 24.0f : 30.0f),
            box.bottom - box.top - inset - UiF(compact ? 45.0f : 52.0f)));
        const D2D1_RECT_F swatchRect = D2D1::RectF(
            box.left + inset, box.top + inset, box.right - inset, box.top + inset + swatchHeight);
        if (swatch && swatchHeight > 0.0f) renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(swatchRect, UiF(5.0f), UiF(5.0f)), swatch);
        auto* swatchBorder = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kControlBorder));
        if (swatchBorder && swatchHeight > 0.0f) renderTarget_->DrawRoundedRectangle(
            D2D1::RoundedRect(swatchRect, UiF(5.0f), UiF(5.0f)), swatchBorder, UiF(1.0f));
        SafeRelease(swatchBorder);
        wchar_t rgb[64]{};
        swprintf_s(rgb, L"RGB  %u, %u, %u", reading.red, reading.green, reading.blue);
        if (text) {
            const float rgbTop = swatchRect.bottom + UiF(compact ? 2.0f : 4.0f);
            const float rgbBottom = rgbTop + UiF(compact ? 19.0f : 22.0f);
            const D2D1_RECT_F rgbRect = D2D1::RectF(
                box.left + UiF(9.0f), rgbTop, box.right - UiF(7.0f), rgbBottom);
            const D2D1_RECT_F hexRect = D2D1::RectF(
                box.left + UiF(9.0f), rgbBottom, box.right - UiF(7.0f), box.bottom - UiF(4.0f));
            DrawThumbnailText(rgb, rgbRect, text);
            auto hexTextRect = hexRect;
            if (copied) hexTextRect.right -= UiF(16.0f);
            DrawThumbnailText(reading.hex, hexTextRect, text);
            if (copied) {
                ID2D1SolidColorBrush* check = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kFeedbackSuccess));
                if (check) {
                    const float x = hexRect.right - UiF(8.0f);
                    const float y = (hexRect.top + hexRect.bottom) * 0.5f;
                    const auto corner = D2D1::Point2F(x - UiF(2.0f), y + UiF(3.0f));
                    renderTarget_->DrawLine(D2D1::Point2F(x - UiF(6.0f), y - UiF(1.0f)), corner, check, UiF(1.7f));
                    renderTarget_->DrawLine(corner, D2D1::Point2F(x + UiF(4.0f), y - UiF(4.0f)), check, UiF(1.7f));
                    SafeRelease(check);
                }
            }
        }
        SafeRelease(text);
        SafeRelease(swatch);
        SafeRelease(border);
        SafeRelease(panel);
        renderTarget_->PopAxisAlignedClip();
    }

    void DrawColorSamplerOverlay() {
        if (!colorSamplerActive_ || !renderTarget_ || !timelineTextFormat_) return;
        if (workspaceMode_ == WorkspaceMode::Compare) {
            const int copiedPane = colorSamplerCopyConfirmed_
                ? ComparePaneAtPoint(colorSamplerLastPoint_.x, colorSamplerLastPoint_.y) : -1;
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                const std::size_t index = CompareStorageIndexForPane(pane);
                DrawColorSamplerReadingPanel(compareColorSamplerReadings_[index], true, pane == copiedPane);
            }
            return;
        }
        DrawColorSamplerReadingPanel(colorSamplerReading_, false, colorSamplerCopyConfirmed_);
    }

    void BeginPointerInteraction(fasticc::PointerInteractionOwner owner) noexcept {
        if (pointerInteractionOwner_ != fasticc::PointerInteractionOwner::None &&
            pointerInteractionOwner_ != owner) {
            CancelPointerInteraction();
        }
        pointerInteractionOwner_ = owner;
        // Recapturing the same HWND sends WM_CAPTURECHANGED and can cancel the
        // newly selected gesture. Keep the existing physical capture in that case.
        if (GetCapture() != hwnd_) SetCapture(hwnd_);
    }

    void EndPointerInteraction() noexcept {
        pointerInteractionOwner_ = fasticc::PointerInteractionOwner::None;
        if (GetCapture() == hwnd_) {
            ReleaseCapture();
        }
    }

    void CancelPointerInteraction() noexcept {
        annotationPenPointerId_ = 0u;
        const auto owner = pointerInteractionOwner_;
        pointerInteractionOwner_ = fasticc::PointerInteractionOwner::None;
        switch (owner) {
            case fasticc::PointerInteractionOwner::OcrBox:
                ocrBoxDragging_ = false;
                ocrBoxSelectionActive_ = false;
                InvalidateImageViewport();
                break;
            case fasticc::PointerInteractionOwner::PdfSelection:
                ResetPdfPageSelectionDrag(false);
                break;
            case fasticc::PointerInteractionOwner::PdfPageScrub:
                EndPdfPageScrub(false);
                break;
            case fasticc::PointerInteractionOwner::ThumbnailMarquee:
                normalThumbnailPointerDown_ = false;
                normalThumbnailMarqueeActive_ = false;
                compareThumbnailMarqueePane_ = -1;
                normalThumbnailMarqueeBaseSelection_.clear();
                normalThumbnailSimilarityRerankPending_ = false;
                break;
            case fasticc::PointerInteractionOwner::ThumbnailScrollbar:
                thumbnailScrollbarDragComparePane_ = -1;
                break;
            case fasticc::PointerInteractionOwner::TemporaryGroupRight:
                suppressNextContextMenu_ = true;
                ResetTemporaryGroupPointerState(false);
                break;
            case fasticc::PointerInteractionOwner::TemporaryGroupLeft:
                ResetTemporaryGroupPointerState(false);
                break;
            case fasticc::PointerInteractionOwner::CompareCandidateStrip:
                SetCompareDropPreviewTarget({});
                compareCandidateStripPressedControl_ = 0;
                compareCandidateStripPressedIndex_.reset();
                compareCandidateStripDragging_ = false;
                compareCandidateStripPressMoved_ = false;
                compareCandidateStripDropPane_ = -1;
                compareCandidateStripDropCellIndex_.reset();
                InvalidateImageViewport();
                break;
            case fasticc::PointerInteractionOwner::BrowseSideButton:
                browseSideButton_ = 0;
                break;
            case fasticc::PointerInteractionOwner::AdvancedPreviewOrbit:
            case fasticc::PointerInteractionOwner::AdvancedPreviewLight:
                advancedPreviewOrbiting_ = false;
                advancedPreviewLightOrbiting_ = false;
                modelRightClickPending_ = false;
                pendingModelOrbitDx_ = pendingModelOrbitDy_ = 0.0f;
                break;
            case fasticc::PointerInteractionOwner::AdvancedPreviewPan:
                advancedPreviewPanning_ = false;
                advancedPreviewMiddlePan_ = false;
                break;
            case fasticc::PointerInteractionOwner::CompareCurtain:
                compareCurtainDragging_ = false;
                break;
            case fasticc::PointerInteractionOwner::OcrSplitDivider:
                ocrSplitDividerHovered_ = false;
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                InvalidateOcrSplitDividerArea();
                break;
            case fasticc::PointerInteractionOwner::EditorHistoryDivider:
                SetCursor(LoadCursorW(nullptr, IDC_ARROW)); break;
            case fasticc::PointerInteractionOwner::EditorAnnotationMove:
                if (editorAnnotationMoveActive_) CancelEditorAnnotationMove();
                break;
            case fasticc::PointerInteractionOwner::RedactGesture:
                RetireEditorAnnotationGesturePreview();
                editorAnnotationErasePaths_.clear();
                redactGestureActive_ = false;
                redactGesturePoints_.clear();
                editorAnnotationEraserPendingIds_.clear();
                editorAnnotationEraserDragged_ = false;
                editorAnnotationEraserOutside_ = false;
                redactBrushPreviewValid_ = false;
                InvalidateImageViewport();
                break;
            case fasticc::PointerInteractionOwner::RedactRightLoop:
                redactRightLoopTracking_ = false;
                redactRightLoopTrail_.clear();
                break;
            case fasticc::PointerInteractionOwner::ComparePan:
                compareSession_.SetPanning(false);
                ResumeSpeculativePrefetchAfterViewportInteraction();
                if (!windowMinimized_) {
                    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                    ArmViewportInteractionSettle(80u);
                }
                break;
            case fasticc::PointerInteractionOwner::SequenceScrub:
                if (sequenceSession_.Scrubbing()) {
                    sequenceSession_.EndScrub();
                    SeekSequenceFromTimeline(sequenceSession_.LastScrubX(), true);
                    RefreshSequencePlaybackMode();
                }
                break;
            case fasticc::PointerInteractionOwner::CropDrag:
                cropDragMode_ = CropDragMode::None;
                break;
            case fasticc::PointerInteractionOwner::SplitDrag:
                HandleSplitCaptureChanged();
                break;
            case fasticc::PointerInteractionOwner::CollageDrag:
                HandleCollageCaptureChanged();
                break;
            case fasticc::PointerInteractionOwner::ViewportPan:
                panning_ = false;
                gesturePanActive_ = false;
                FinishOverscrollDirectGesture();
                SyncNormalViewLockAfterManualZoom();
                ResumeSpeculativePrefetchAfterViewportInteraction();
                if (!windowMinimized_) {
                    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                    ArmViewportInteractionSettle(80u);
                }
                break;
            case fasticc::PointerInteractionOwner::None:
                break;
        }
    }

    bool DispatchPointerInteractionMove(int x, int y, WPARAM wParam) {
        if (!fasticc::IsPointerInteractionActive(pointerInteractionOwner_)) {
            return false;
        }
        switch (pointerInteractionOwner_) {
            case fasticc::PointerInteractionOwner::EditorHistoryDivider: {
                const auto shell = CurrentEditorShellLayout();
                editorHistoryHeightDip_ = std::max(0.0f,
                    (shell.inspector.bottom - y) / UiF(1.0f) -
                    qiewer::editorshell::kHistoryHeaderHeight - qiewer::editorshell::kHistoryDividerHeight);
                LayoutToolbarButtons(); InvalidateRect(hwnd_, nullptr, FALSE); return true;
            }
            case fasticc::PointerInteractionOwner::OcrBox: {
                if (ocrBoxSelectionActive_ && ocrBoxDragging_) {
                    ocrBoxCurrent_ = POINT{x, y};
                    InvalidateImageViewport();
                }
                return true;
            }
            case fasticc::PointerInteractionOwner::PdfSelection: {
                if (pdfRuntime_.DocumentActive() && pdfRuntime_.PageSelectionActive() && pdfPageSelectionDragging_) {
                    pdfPageSelectionDragCurrent_ = POINT{x, y};
                    const int threshold = std::max(4, static_cast<int>(Ui(4)));
                    pdfPageSelectionDragMoved_ =
                        std::abs(x - pdfPageSelectionDragStart_.x) >= threshold ||
                        std::abs(y - pdfPageSelectionDragStart_.y) >= threshold;
                    InvalidateImageViewport();
                }
                return true;
            }
            case fasticc::PointerInteractionOwner::PdfPageScrub: {
                UpdatePdfPageScrub(x, y);
                return true;
            }
            case fasticc::PointerInteractionOwner::ThumbnailMarquee: {
                UpdateThumbnailChromePointer(x, y);
                if (normalThumbnailBrowserState_.visible && normalThumbnailMarqueeActive_) {
                    UpdateNormalThumbnailMarqueeSelection(x, y);
                } else if (workspaceMode_ == WorkspaceMode::Compare && normalThumbnailMarqueeActive_ && compareThumbnailMarqueePane_ >= 0) {
                    UpdateCompareThumbnailMarqueeSelection(x, y);
                }
                return true;
            }
            case fasticc::PointerInteractionOwner::ThumbnailScrollbar: {
                UpdateThumbnailChromePointer(x, y);
                if (thumbnailScrollbarDragComparePane_ < 0 && normalThumbnailBrowserState_.visible) {
                    const D2D1_RECT_F side = NormalThumbnailBrowserGridRect();
                    const auto layout = BuildNormalThumbnailBrowserLayout(side, NormalThumbnailBrowserDisplayItemCount());
                    if (SetThumbnailGridScrollFromPoint(side, layout, x, y, normalThumbnailBrowserState_.scrollRow, false)) {
                        normalThumbnailBrowserState_.prefetchPending = true;
                        QueueNormalThumbnailBrowserPrefetch();
                        InvalidateImageViewport();
                    }
                } else if (workspaceMode_ == WorkspaceMode::Compare &&
                           thumbnailScrollbarDragComparePane_ >= 0 &&
                           ComparePaneShowsThumbnailBrowser(thumbnailScrollbarDragComparePane_)) {
                    const int pane = thumbnailScrollbarDragComparePane_;
                    const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
                    const auto chrome = BuildCompareThumbnailBrowserChromeLayout(pane);
                    const std::size_t total = ThumbnailBrowserChildFolders().size() + CompareEmptyPickerCandidateIndices(pane).size();
                    const auto layout = BuildCompareEmptyPickerLayout(pane, chrome.grid, total);
                    if (SetThumbnailGridScrollFromPoint(chrome.grid, layout, x, y, compareThumbnailBrowserStates_[roleIndex].scrollRow, false)) {
                        compareThumbnailBrowserStates_[roleIndex].prefetchPending = true;
                        QueueCompareEmptyPickerPrefetch(pane);
                        InvalidateComparePane(pane);
                    }
                }
                return true;
            }
            case fasticc::PointerInteractionOwner::TemporaryGroupLeft:
            case fasticc::PointerInteractionOwner::TemporaryGroupRight:
                UpdateTemporaryGroupMouseMove(x, y, wParam);
                return true;
            case fasticc::PointerInteractionOwner::CompareCandidateStrip:
                HandleCompareCandidateStripMouseMove(x, y);
                return true;
            case fasticc::PointerInteractionOwner::AdvancedPreviewOrbit:
            case fasticc::PointerInteractionOwner::AdvancedPreviewLight: {
                if (modelRightClickPending_) {
                    if (std::abs(x - advancedPreviewLastPoint_.x) < std::max(1, GetSystemMetrics(SM_CXDRAG)) &&
                        std::abs(y - advancedPreviewLastPoint_.y) < std::max(1, GetSystemMetrics(SM_CYDRAG))) {
                        return true;
                    }
                    modelRightClickPending_ = false;
                    if (!advancedPreviewHost_.AdvancedActive()) ActivateModelRealtimeFromInteraction();
                }
                if (modelRealtimeActivationPending_ && !advancedPreviewHost_.AdvancedActive()) {
                    const float dx = static_cast<float>(x - advancedPreviewLastPoint_.x);
                    const float dy = static_cast<float>(y - advancedPreviewLastPoint_.y);
                    advancedPreviewLastPoint_ = POINT{x, y};
                    if (pointerInteractionOwner_ == fasticc::PointerInteractionOwner::AdvancedPreviewLight) {
                        pendingModelLightOrbitDx_ += dx;
                        pendingModelLightOrbitDy_ += dy;
                    } else {
                        pendingModelOrbitDx_ += dx;
                        pendingModelOrbitDy_ += dy;
                    }
                    return true;
                }
                if (advancedPreviewHost_.AdvancedActive()) {
                    const float dx = static_cast<float>(x - advancedPreviewLastPoint_.x);
                    const float dy = static_cast<float>(y - advancedPreviewLastPoint_.y);
                    advancedPreviewLastPoint_ = POINT{x, y};
                    if (pointerInteractionOwner_ == fasticc::PointerInteractionOwner::AdvancedPreviewLight) {
                        FlushPendingModelOrbit();
                        advancedPreviewHost_.OrbitLight(dx, dy);
                        if (advancedPreviewHost_.ModelOrbitFramePending()) RefreshUiFeedbackTicker();
                    } else if (advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D) {
                        // Merge motion until the next presentation tick. Rendering
                        // may wait for the worker, so don't do it per WM_MOUSEMOVE.
                        const bool alreadyQueued = PendingModelOrbitReady();
                        pendingModelOrbitDx_ += dx;
                        pendingModelOrbitDy_ += dy;
                        if (!alreadyQueued && PendingModelOrbitReady()) RefreshUiFeedbackTicker();
                    } else {
                        advancedPreviewHost_.Orbit(dx, dy);
                    }
                }
                return true;
            }
            case fasticc::PointerInteractionOwner::AdvancedPreviewPan: {
                const float dx = static_cast<float>(x - advancedPreviewLastPoint_.x);
                const float dy = static_cast<float>(y - advancedPreviewLastPoint_.y);
                advancedPreviewLastPoint_ = POINT{x, y};
                if (advancedPreviewMiddlePan_ && modelRealtimeActivationPending_ &&
                    !advancedPreviewHost_.AdvancedActive()) {
                    pendingModelPanDx_ += dx;
                    pendingModelPanDy_ += dy;
                } else {
                    advancedPreviewHost_.Pan(dx, dy);
                    if (advancedPreviewHost_.ModelOrbitFramePending()) RefreshUiFeedbackTicker();
                }
                return true;
            }
            case fasticc::PointerInteractionOwner::CompareCurtain: {
                UpdateCompareCurtainPosition(x, y);
                return true;
            }
            case fasticc::PointerInteractionOwner::OcrSplitDivider: {
                UpdateOcrSplitPosition(x);
                SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
                return true;
            }
            case fasticc::PointerInteractionOwner::EditorAnnotationMove: {
                UpdateEditorAnnotationMove(x, y);
                return true;
            }
            case fasticc::PointerInteractionOwner::RedactGesture: {
                UpdateRedactBrushCursorPreview(x, y);
                UpdateRedactGesture(x, y);
                return true;
            }
            case fasticc::PointerInteractionOwner::RedactRightLoop:
                UpdateRedactRightLoopGesture(x, y);
                return true;
            case fasticc::PointerInteractionOwner::ComparePan: {
                if (compareSession_.Panning() && IsCompareVisualMode()) {
                    const int pane = std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1);
                    const std::size_t index = CompareStorageIndexForPane(pane);
                    const auto& image = compareSession_.PaneImage()[index];
                    if (image) {
                        const auto rects = ComparePaneRects();
                        const D2D1_RECT_F side = rects[static_cast<std::size_t>(pane)];
                        const float fit = std::min(std::max(1.0f, side.right - side.left) / image->width,
                            std::max(1.0f, side.bottom - side.top) / image->height);
                        const float scale = std::max(0.0001f, fit * compareSession_.ZoomFactor()[index]);
                        const float nextU = std::clamp(compareSession_.CenterU()[index] -
                            (x - lastMouse_.x) / (image->width * scale), 0.0f, 1.0f);
                        const float nextV = std::clamp(compareSession_.CenterV()[index] -
                            (y - lastMouse_.y) / (image->height * scale), 0.0f, 1.0f);
                        const auto visible = CompareVisibleStorageIndices();
                        compareSession_.ApplyPan(index, nextU, nextV, visible.first, visible.second);
                        lastMouse_ = POINT{x, y};
                        InvalidateMouseDrivenViewport();
                    }
                }
                return true;
            }
            case fasticc::PointerInteractionOwner::SequenceScrub: {
                sequenceSession_.UpdateScrubX(x);
                SeekSequenceFromTimeline(x, false);
                return true;
            }
            case fasticc::PointerInteractionOwner::CropDrag: {
                if (cropDragMode_ != CropDragMode::None) {
                    UpdateCropDrag(x, y, (wParam & MK_SHIFT) != 0);
                } else {
                    UpdateCropCursor(x, y);
                }
                return true;
            }
            case fasticc::PointerInteractionOwner::SplitDrag: {
                HandleSplitMouseMove(x, y);
                return true;
            }
            case fasticc::PointerInteractionOwner::CollageDrag: {
                HandleCollageMouseMove(x, y);
                return true;
            }
            case fasticc::PointerInteractionOwner::ViewportPan: {
                if (panning_) {
                    const POINT current{x, y};
                    const float dx = static_cast<float>(current.x - lastMouse_.x);
                    const float dy = static_cast<float>(current.y - lastMouse_.y);
                    const ULONGLONG now = UiMotionNowMs();
                    UpdateOverscrollRuntime(dx, dy, now);
                    panX_ += dx; panY_ += dy;
                    lastMouse_ = current;
                    ClampPan(true);
                    UpdateOverscrollRearmAfterPan(now);
                    InvalidateMouseDrivenViewport();
                }
                return true;
            }
            default:
                break;
        }
        return false;
    }

    bool DispatchPointerInteractionUp(int x, int y) {
        if (!fasticc::IsPointerInteractionActive(pointerInteractionOwner_)) {
            return false;
        }
        const auto owner = pointerInteractionOwner_;
        if (owner == fasticc::PointerInteractionOwner::AdvancedPreviewOrbit &&
            CurrentBrowseContentIsModel() &&
            (x != advancedPreviewLastPoint_.x || y != advancedPreviewLastPoint_.y)) {
            DispatchPointerInteractionMove(x, y, 0);
        }
        // WM_MOUSEMOVE may be coalesced before button-up. Commit the last
        // pointer coordinate while the pan owner is still active; reuse the
        // same bounds, overscroll and Compare synchronization as normal moves.
        if ((owner == fasticc::PointerInteractionOwner::ViewportPan ||
             owner == fasticc::PointerInteractionOwner::ComparePan) &&
            (x != lastMouse_.x || y != lastMouse_.y)) {
            DispatchPointerInteractionMove(x, y, 0);
        }
        pointerInteractionOwner_ = fasticc::PointerInteractionOwner::None;
        switch (owner) {
            case fasticc::PointerInteractionOwner::EditorHistoryDivider:
                if (GetCapture() == hwnd_) ReleaseCapture();
                SetCursor(LoadCursorW(nullptr, IDC_ARROW)); return true;
            case fasticc::PointerInteractionOwner::OcrBox: {
                if (ocrBoxSelectionActive_ && ocrBoxDragging_) {
                    if (GetCapture() == hwnd_) ReleaseCapture();
                    ocrBoxDragging_ = false;
                    ocrBoxSelectionActive_ = false;
                    InvalidateImageViewport();
                    const float x0 = static_cast<float>(std::min<int>(static_cast<int>(ocrBoxStart_.x), x));
                    const float x1 = static_cast<float>(std::max<int>(static_cast<int>(ocrBoxStart_.x), x));
                    const float y0 = static_cast<float>(std::min<int>(static_cast<int>(ocrBoxStart_.y), y));
                    const float y1 = static_cast<float>(std::max<int>(static_cast<int>(ocrBoxStart_.y), y));
                    if (x1 - x0 >= 6.0f && y1 - y0 >= 6.0f && currentImage_) {
                        const D2D1_RECT_F destination = DestinationRect();
                        const float destWidth = std::max(0.0001f, destination.right - destination.left);
                        const float destHeight = std::max(0.0001f, destination.bottom - destination.top);
                        const float u0 = std::clamp((x0 - destination.left) / destWidth, 0.0f, 1.0f);
                        const float u1 = std::clamp((x1 - destination.left) / destWidth, 0.0f, 1.0f);
                        const float v0 = std::clamp((y0 - destination.top) / destHeight, 0.0f, 1.0f);
                        const float v1 = std::clamp((y1 - destination.top) / destHeight, 0.0f, 1.0f);
                        if (u1 - u0 >= 0.005f && v1 - v0 >= 0.005f) {
                            std::vector<fasticc::RedactPoint> region;
                            region.push_back({u0, v0});
                            region.push_back({u1, v0});
                            region.push_back({u1, v1});
                            region.push_back({u0, v1});
                            RequestOcrForRegion(std::move(region));
                            return true;
                        }
                    }
                    ShowToast(L"框选区域太小，已取消");
                }
                return true;
            }
            case fasticc::PointerInteractionOwner::PdfSelection: {
                if (pdfRuntime_.DocumentActive() && pdfRuntime_.PageSelectionActive() && pdfPageSelectionDragging_) {
                    pdfPageSelectionDragCurrent_ = POINT{x, y};
                    const RECT drag = PdfPageSelectionDragRect();
                    const bool moved = pdfPageSelectionDragMoved_ ||
                        std::abs(x - pdfPageSelectionDragStart_.x) >= std::max(4, static_cast<int>(Ui(4))) ||
                        std::abs(y - pdfPageSelectionDragStart_.y) >= std::max(4, static_cast<int>(Ui(4)));
                    if (moved) SelectPdfPagesInMarquee(drag);
                    else TogglePdfPageSelectionAtPoint(x, y);
                    ResetPdfPageSelectionDrag();
                }
                return true;
            }
            case fasticc::PointerInteractionOwner::PdfPageScrub: {
                UpdatePdfPageScrub(x, y, false);
                EndPdfPageScrub(true);
                return true;
            }
            case fasticc::PointerInteractionOwner::ThumbnailMarquee: {
                normalThumbnailPointerDown_ = false;
                if (normalThumbnailBrowserState_.visible) {
                    if (normalThumbnailMarqueeActive_) EndNormalThumbnailMarquee();
                    if (normalThumbnailSimilarityRerankPending_) CommitThumbnailSimilarityRerank();
                } else if (workspaceMode_ == WorkspaceMode::Compare && normalThumbnailMarqueeActive_ && compareThumbnailMarqueePane_ >= 0) {
                    EndThumbnailMarquee();
                    if (normalThumbnailSimilarityRerankPending_) CommitThumbnailSimilarityRerank();
                }
                return true;
            }
            case fasticc::PointerInteractionOwner::ThumbnailScrollbar: {
                thumbnailScrollbarDragComparePane_ = -1;
                if (GetCapture() == hwnd_) ReleaseCapture();
                InvalidateImageViewport();
                return true;
            }
            case fasticc::PointerInteractionOwner::TemporaryGroupLeft:
                HandleTemporaryGroupLeftButtonUp(x, y);
                return true;
            case fasticc::PointerInteractionOwner::CompareCandidateStrip:
                if (GetCapture() == hwnd_) ReleaseCapture();
                HandleCompareCandidateStripLeftButtonUp(x, y);
                return true;
            case fasticc::PointerInteractionOwner::AdvancedPreviewOrbit:
            case fasticc::PointerInteractionOwner::AdvancedPreviewLight: {
                advancedPreviewOrbiting_ = false;
                advancedPreviewLightOrbiting_ = false;
                modelRightClickPending_ = false;
                if (GetCapture() == hwnd_) ReleaseCapture();
                ScheduleToolbarAutoHideAfterIdle(false);
                return true;
            }
            case fasticc::PointerInteractionOwner::AdvancedPreviewPan: {
                advancedPreviewPanning_ = false;
                if (GetCapture() == hwnd_) ReleaseCapture();
                return true;
            }
            case fasticc::PointerInteractionOwner::CompareCurtain: {
                compareCurtainDragging_ = false;
                UpdateCompareCurtainPosition(x, y);
                if (GetCapture() == hwnd_) ReleaseCapture();
                return true;
            }
            case fasticc::PointerInteractionOwner::OcrSplitDivider: {
                UpdateOcrSplitPosition(x);
                if (GetCapture() == hwnd_) ReleaseCapture();
                ocrSplitDividerHovered_ = OcrSplitDividerHit(x, y);
                SetCursor(LoadCursorW(nullptr, ocrSplitDividerHovered_ ? IDC_SIZEWE : IDC_ARROW));
                InvalidateOcrSplitDividerArea();
                return true;
            }
            case fasticc::PointerInteractionOwner::EditorAnnotationMove: {
                UpdateEditorAnnotationMove(x, y);
                ConfirmEditorAnnotationMove();
                return true;
            }
            case fasticc::PointerInteractionOwner::RedactGesture: {
                EndRedactGesture(x, y);
                return true;
            }
            case fasticc::PointerInteractionOwner::ComparePan: {
                compareSession_.SetPanning(false);
                if (GetCapture() == hwnd_) ReleaseCapture();
                ResumeSpeculativePrefetchAfterViewportInteraction();
                return true;
            }
            case fasticc::PointerInteractionOwner::SequenceScrub: {
                sequenceSession_.EndScrub();
                SeekSequenceFromTimeline(sequenceSession_.LastScrubX(), true);
                RefreshSequencePlaybackMode();
                if (GetCapture() == hwnd_) ReleaseCapture();
                return true;
            }
            case fasticc::PointerInteractionOwner::CropDrag: {
                if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform) {
                    UpdateCropDrag(x, y, (GetKeyState(VK_SHIFT) & 0x8000) != 0);
                    if (!cropDragMoved_) {
                        const auto image = DestinationRect();
                        const bool onImage = IsPointInsideRect(image,
                            static_cast<float>(cropDragStartScreen_.x), static_cast<float>(cropDragStartScreen_.y)) &&
                            IsPointInsideRect(image, static_cast<float>(x), static_cast<float>(y));
                        if (onImage && !IsCropRotateDragMode(cropDragMode_)) {
                            const bool insideExistingSelection = cropStartHadSelection_ &&
                                IsPointInsideCropSelectionScreen(
                                    cropDragStartScreen_.x, cropDragStartScreen_.y,
                                    cropStartRect_, cropStartRotationDegrees_) &&
                                IsPointInsideCropSelectionScreen(
                                    x, y, cropStartRect_, cropStartRotationDegrees_);
                            SelectWholeEditorCropImage();
                            if (insideExistingSelection) {
                                cropDoubleClickRestoreValid_ = true;
                                cropDoubleClickRestoreTick_ = GetTickCount64();
                                cropDoubleClickRestoreScreenPoint_ = POINT{x, y};
                                cropDoubleClickRestoreRect_ = cropStartRect_;
                                cropDoubleClickRestoreRotationDegrees_ = cropStartRotationDegrees_;
                                cropDoubleClickRestoreAspectSelection_ = cropStartAspectSelection_;
                            } else if (!cropStartHadSelection_) {
                                cropFirstClickCreatedWholeSelection_ = true;
                                cropDoubleClickRestoreTick_ = GetTickCount64();
                                cropDoubleClickRestoreScreenPoint_ = POINT{x, y};
                            }
                        } else {
                            ClearCropDoubleClickRestore();
                            cropRectImage_ = cropStartRect_;
                            cropHasSelection_ = cropStartHadSelection_;
                            cropRotationDegrees_ = cropStartRotationDegrees_;
                            UpdateCropDimensionsDisplay();
                            InvalidateImageViewport();
                        }
                    } else {
                        ClearCropDoubleClickRestore();
                    }
                }
                cropDragMode_ = CropDragMode::None;
                if (GetCapture() == hwnd_) ReleaseCapture();
                UpdateCropCursor(lastMouse_.x, lastMouse_.y);
                return true;
            }
            case fasticc::PointerInteractionOwner::SplitDrag: {
                HandleSplitLeftButtonUp(x, y);
                return true;
            }
            case fasticc::PointerInteractionOwner::CollageDrag: {
                HandleCollageLeftButtonUp(x, y);
                return true;
            }
            case fasticc::PointerInteractionOwner::ViewportPan: {
                panning_ = false;
                if (GetCapture() == hwnd_) ReleaseCapture();
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                FinishOverscrollDirectGesture();
                SyncNormalViewLockAfterManualZoom();
                InvalidateImageViewport();
                ResumeSpeculativePrefetchAfterViewportInteraction();
                if (pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive() && !pdfRuntime_.Fit()) {
                    SchedulePdfRegionSettleCheck();
                }
                return true;
            }
            default:
                break;
        }
        return false;
    }

    bool DispatchPointerInteractionRightUp(int x, int y) {
        switch (pointerInteractionOwner_) {
            case fasticc::PointerInteractionOwner::AdvancedPreviewOrbit:
            case fasticc::PointerInteractionOwner::AdvancedPreviewLight: {
                const bool openMenu = std::exchange(modelRightClickPending_, false);
                advancedPreviewOrbiting_ = false;
                advancedPreviewLightOrbiting_ = false;
                advancedPreviewPanning_ = false;
                EndPointerInteraction();
                if (openMenu && ModelContextMenuAvailable()) {
                    POINT screen{x, y};
                    ClientToScreen(hwnd_, &screen);
                    ShowModelContextMenu(screen.x, screen.y);
                }
                return true;
            }
            case fasticc::PointerInteractionOwner::RedactRightLoop:
                EndRedactRightLoopGesture(x, y);
                suppressNextContextMenu_ = true;
                return true;
            case fasticc::PointerInteractionOwner::TemporaryGroupRight: {
                EndPointerInteraction();
                return HandleTemporaryGroupRightButtonUp(x, y);
            }
            default:
                return false;
        }
    }

    void HandleLeftButtonDown(int x, int y) {
        if (HandleRunningImagePanelLeftButtonDown(x, y)) {
            SetFocus(hwnd_);
            return;
        }
        if (HandleTemporaryGroupLeftButtonDown(x, y)) {
            SetFocus(hwnd_);
            return;
        }
        if (HandleCompareCandidateStripLeftButtonDown(x, y)) {
            SetFocus(hwnd_);
            return;
        }
        if (ToolbarPanelContainsPoint(x, y)) {
            if (!SplitDimensionFocused() && !CollageDimensionFocused()) {
                SetFocus(hwnd_);
            }
            return;
        }
        SetFocus(hwnd_);
        FinishTransientLayoutVisualsForInput();
        if (HandleNormalThumbnailBrowserClick(x, y)) return;
        if (workspaceMode_ == WorkspaceMode::Compare) {
            const int browserPane = ComparePaneAtPoint(x, y);
            if (browserPane >= 0 && !compareCurtainActive_ && ComparePaneShowsThumbnailBrowser(browserPane)) {
                if (autoCompareTransferActive_) {
                    ShowToast(L"正在接入其他 Qiewer 窗口，请稍候");
                    return;
                }
                std::wstring selectedPath;
                HitCompareEmptyPicker(browserPane, x, y, selectedPath);
                if (!selectedPath.empty()) {
                    StartCompareLoad(selectedPath, browserPane, CompareLoadReason::Thumbnail);
                }
                return;
            }
        }
        if (pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive()) {
            if (HandlePdfScrollIndicatorLeftButtonDown(x, y)) return;
        }
        if (ocrOverlay_.UsesSplitWorkspace() && OcrSplitDividerHit(x, y)) {
            ocrSplitDividerHovered_ = true;
            UpdateOcrSplitPosition(x);
            BeginPointerInteraction(fasticc::PointerInteractionOwner::OcrSplitDivider);
            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
            return;
        }
        if (IsCollageMode()) {
            HandleCollageLeftButtonDown(x, y);
            return;
        }
        if (!HasViewportImage()) {
            return;
        }
        if (workspaceMode_ == WorkspaceMode::Compare && compareCurtainActive_ && CompareCurtainDividerHit(x, y)) {
            compareCurtainDragging_ = true;
            UpdateCompareCurtainPosition(x, y);
            BeginPointerInteraction(fasticc::PointerInteractionOwner::CompareCurtain);
            return;
        }

        if (IsRedactMode()) {
            if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::Annotation && editorAnnotationMoveMode_) {
                BeginEditorAnnotationMove(x, y);
            } else {
                BeginRedactGesture(x, y);
            }
            return;
        }
        if (IsSplitMode()) {
            HandleSplitLeftButtonDown(x, y);
            return;
        }
        if (IsChromaMode()) {
            if (chromaToolMode_ == ChromaToolMode::None || chromaBusy_ ||
                !currentImage_ || !chromaWorkingImage_) return;
            const D2D1_RECT_F destination = DestinationRect();
            if (!IsPointInsideRect(destination, static_cast<float>(x), static_cast<float>(y))) return;
            const D2D1_POINT_2F point = ScreenToImagePoint(static_cast<float>(x), static_cast<float>(y));
            std::uint32_t imageX = static_cast<std::uint32_t>(std::clamp<int>(
                static_cast<int>(std::floor(point.x)), 0, static_cast<int>(currentImage_->width) - 1));
            std::uint32_t imageY = static_cast<std::uint32_t>(std::clamp<int>(
                static_cast<int>(std::floor(point.y)), 0, static_cast<int>(currentImage_->height) - 1));
            if (editWorkspaceRuntime_.Active() && chromaWorkingImage_) {
                const float renderedU = currentImage_->width > 1u ? static_cast<float>(imageX) / static_cast<float>(currentImage_->width - 1u) : 0.0f;
                const float renderedV = currentImage_->height > 1u ? static_cast<float>(imageY) / static_cast<float>(currentImage_->height - 1u) : 0.0f;
                const auto originalPoint = fasticc::MapRenderedPointToOriginal(renderedU, renderedV, CurrentEditSessionState().crop);
                imageX = static_cast<std::uint32_t>(std::clamp<long>(std::lround(originalPoint.u * std::max(1u, chromaWorkingImage_->width - 1u)), 0, static_cast<long>(chromaWorkingImage_->width - 1u)));
                imageY = static_cast<std::uint32_t>(std::clamp<long>(std::lround(originalPoint.v * std::max(1u, chromaWorkingImage_->height - 1u)), 0, static_cast<long>(chromaWorkingImage_->height - 1u)));
            }
            // EditSession mask clicks commit directly into the non-destructive Mask state.
            // The legacy standalone chroma workspace keeps its pending Apply step.
            StartChromaPreview(imageX, imageY, true, true, editWorkspaceRuntime_.Active());
            return;
        }
        if (IsCompareVisualMode()) {
            const int pane = ComparePaneAtPoint(x, y);
            const auto route = fasticc::RoutePointerDown(fasticc::PointerDownRouteInputs{
                false, false, false, true, true, pane >= 0, fitMode_});
            if (route != fasticc::PointerDownRoute::Compare) return;
            const std::size_t index = CompareStorageIndexForPane(pane);
            if (!compareSession_.PaneImage()[index]) {
                if (workspaceMode_ == WorkspaceMode::Compare && ComparePaneIsEmptyReplaceable(pane) &&
                    !CompareFamilyLookupPendingForPane(pane)) {
                    if (autoCompareTransferActive_) {
                        ShowToast(L"正在接入其他 Qiewer 窗口，请稍候");
                        return;
                    }
                    if (!ComparePaneShowsThumbnailBrowser(pane)) {
                        ToggleCompareThumbnailBrowser(pane);
                        suppressViewportDoubleClickUntil_ = GetTickCount64() +
                            static_cast<ULONGLONG>(GetDoubleClickTime()) + 80u;
                        return;
                    }
                    std::wstring selectedPath;
                    HitCompareEmptyPicker(pane, x, y, selectedPath);
                    if (!selectedPath.empty()) {
                        StartCompareLoad(selectedPath, pane, CompareLoadReason::Thumbnail);
                    }
                }
                return;
            }
            CancelCompareDetailUpgradesForInteraction();
            // Wheel zoom already switches every pane to a bounded interactive
            // proxy. Dragging previously skipped that step, so it could repaint
            // several source-resolution textures for each mouse move.
            DemoteCompareDetailToInteractiveProxiesForGesture();
            PauseSpeculativePrefetchForViewportInteraction();
            CancelCompareSmoothZoom(false);
            compareSession_.SetPanning(true);
            compareSession_.SetActivePane(pane);
            const CompareRole clickedRole = CompareRoleAtPane(pane);
            if (IsComparisonRole(clickedRole)) TouchCompareRoleMru(clickedRole);
            lastMouse_ = POINT{x, y};
            BeginPointerInteraction(fasticc::PointerInteractionOwner::ComparePan);
            return;
        }
        if (SequenceActive()) {
            const D2D1_RECT_F timeline = SequenceTimelineRect();
            if (IsPointInsideRect(timeline, static_cast<float>(x), static_cast<float>(y))) {
                sequenceSession_.BeginScrub(x);
                BeginPointerInteraction(fasticc::PointerInteractionOwner::SequenceScrub);
                SeekSequenceFromTimeline(x, true);
                return;
            }
        }
        if (CropOverlayInteractive()) {
            BeginCropDrag(x, y);
            return;
        }

        if (ocrOverlay_.UsesSplitWorkspace()) {
            const RECT ocrViewport = ActiveImageViewportRect();
            if (!PtInRect(&ocrViewport, POINT{x, y})) return;
        }
        const auto route = fasticc::RoutePointerDown(fasticc::PointerDownRouteInputs{
            false, false, false, true, false, false, fitMode_});
        if (route == fasticc::PointerDownRoute::Pan) {
            // Panning never invalidates decoded pixels, including RAW Full. Keep
            // the decode/result and only restart the stable presentation window.
            PauseSpeculativePrefetchForViewportInteraction();
            ResetBrowseWheelZoomGroup();
            StopSmoothZoomTicker();
            zoomAnimating_ = false;
            panning_ = true;
            if (!OverscrollScaleEligible()) ResetOverscrollRuntime(false);
            lastMouse_.x = x;
            lastMouse_.y = y;
            BeginPointerInteraction(fasticc::PointerInteractionOwner::ViewportPan);
            SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
        }
    }

    bool UpdateEditorHistoryHover(int x, int y) {
        if (!FullEditorVisible()) {
            if (editHistoryHeaderHovered_ || editHistoryDividerHovered_ || editHistoryHoverIndex_ >= 0) {
                editHistoryHeaderHovered_ = false;
                editHistoryDividerHovered_ = false;
                editHistoryHoverIndex_ = -1;
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
            return false;
        }
        const auto shell = CurrentEditorShellLayout();
        const D2D1_RECT_F headerRect = EditorRect(shell.historyHeader);
        const D2D1_RECT_F dividerRect = EditorRect(shell.historyDivider);
        const D2D1_RECT_F panel = EditorHistoryPanelRect();
        const float fx = static_cast<float>(x);
        const float fy = static_cast<float>(y);
        const bool nextHeaderHovered = IsPointInsideRect(headerRect, fx, fy);
        const bool nextDividerHovered = !nextHeaderHovered && IsPointInsideRect(dividerRect, fx, fy);
        int nextHoverIndex = -1;
        if (!nextHeaderHovered && !nextDividerHovered && IsPointInsideRect(panel, fx, fy)) {
            const auto history = editWorkspaceRuntime_.Session().History();
            const float listLeft = panel.left + UiF(14.0f);
            const float listRight = std::max(listLeft, panel.right - UiF(kEditorScrollbarReserveDip));
            const D2D1_RECT_F listBox = D2D1::RectF(listLeft, panel.top + UiF(2.0f),
                listRight, panel.bottom - UiF(4.0f));
            if (IsPointInsideRect(listBox, fx, fy)) {
                const float localY = fy - panel.top - UiF(6.0f) + editHistoryScrollOffset_;
                const int idx = static_cast<int>(std::floor(localY / UiF(30.0f)));
                const float rowOffset = localY - static_cast<float>(idx) * UiF(30.0f);
                if (idx >= 0 && static_cast<std::size_t>(idx) < history.size() && rowOffset >= 0.0f && rowOffset <= UiF(26.0f)) {
                    nextHoverIndex = idx;
                }
            }
        }
        if (nextHeaderHovered != editHistoryHeaderHovered_ ||
            nextDividerHovered != editHistoryDividerHovered_ ||
            nextHoverIndex != editHistoryHoverIndex_) {
            editHistoryHeaderHovered_ = nextHeaderHovered;
            editHistoryDividerHovered_ = nextDividerHovered;
            editHistoryHoverIndex_ = nextHoverIndex;
            const float top = std::min(dividerRect.top, headerRect.top);
            const float bottom = std::max(headerRect.bottom, panel.bottom);
            const float left = std::min(headerRect.left, panel.left);
            const float right = std::max(headerRect.right, panel.right);
            if (right > left && bottom > top) {
                const RECT dirty{
                    static_cast<LONG>(std::floor(left)),
                    static_cast<LONG>(std::floor(top)),
                    static_cast<LONG>(std::ceil(right)),
                    static_cast<LONG>(std::ceil(bottom))};
                InvalidateRect(hwnd_, &dirty, FALSE);
            } else {
                InvalidateRect(hwnd_, nullptr, FALSE);
            }
        }
        if (nextDividerHovered) {
            SetCursor(LoadCursorW(nullptr, IDC_SIZENS));
            return true;
        }
        if (nextHeaderHovered || nextHoverIndex >= 0) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return true;
        }
        return false;
    }

    void HandleMouseMove(int x, int y, WPARAM /*keyState*/) {
        const int formatPane = CompareFormatButtonAtPoint(x, y);
        const int formatRole = formatPane >= 0 ? static_cast<int>(CompareStorageIndexForPane(formatPane)) : -1;
        if (formatRole != compareFormatHoveredRole_) {
            compareFormatHoveredRole_ = formatRole;
            InvalidateVisibleComparePanes();
        }
        const bool formatHovered = CanSwitchImageFormatBadge() &&
            IsPointInsideRect(currentImageFormatBadgeRect_, static_cast<float>(x), static_cast<float>(y));
        if (formatHovered != rawJpegFormatButtonHovered_) {
            rawJpegFormatButtonHovered_ = formatHovered;
            InvalidateCurrentImageInfoArea();
        }
        const bool lockPillHovered = NormalViewLockPillContainsPoint(x, y);
        if (lockPillHovered != normalViewLockPillHovered_) {
            normalViewLockPillHovered_ = lockPillHovered;
            InvalidateNormalViewLockPillArea();
        }
        if (UpdateEditorHistoryHover(x, y)) {
            return;
        }
        const bool ocrDividerHovered = OcrSplitDividerHit(x, y);
        if (ocrDividerHovered != ocrSplitDividerHovered_) {
            ocrSplitDividerHovered_ = ocrDividerHovered;
            InvalidateOcrSplitDividerArea();
        }
        if (ocrDividerHovered) {
            SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
            return;
        }
        // Active drags are consumed by DispatchPointerInteractionMove before this
        // passive hover path is reached.
        if (pdfRuntime_.DocumentActive() && !pdfRuntime_.PageSelectionActive() &&
            pdfRuntime_.Document().PageCount() > 1u && PdfScrollIndicatorHitTest(x, y)) {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
            return;
        }
        if (IsRedactMode()) {
            if (editWorkspaceRuntime_.Active() && editorAnnotationMoveMode_) {
                const auto h=EditorAnnotationResizeHit(x,y);
                SetCursor(LoadCursorW(nullptr,h?EditorAnnotationResizeCursor(h):IDC_HAND));
            } else {
                UpdateRedactBrushCursorPreview(x, y);
            }
            return;
        }
        if (IsSplitMode()) {
            HandleSplitMouseMove(x, y);
            return;
        }
        if (IsCollageMode()) {
            HandleCollageMouseMove(x, y);
            return;
        }
        if (CropOverlayInteractive()) {
            if (!EditorChromeContainsPoint(x, y)) {
                UpdateCropCursor(x, y);
            }
        }
    }

    double CropAspectRatio(CropAspectPreset preset) const noexcept {
        const auto logical = CropOverlayLogicalDimensions();
        const double frameFactor = currentImage_ && currentImage_->width && currentImage_->height &&
            logical.width && logical.height ? static_cast<double>(currentImage_->width) * logical.height /
            (static_cast<double>(currentImage_->height) * logical.width) : 1.0;
        switch (preset) {
            case CropAspectPreset::Square: return (1.0) * frameFactor;
            case CropAspectPreset::FourThree: return (4.0 / 3.0) * frameFactor;
            case CropAspectPreset::ThreeTwo: return (3.0 / 2.0) * frameFactor;
            case CropAspectPreset::SixteenNine: return (16.0 / 9.0) * frameFactor;
            case CropAspectPreset::ThreeFour: return (3.0 / 4.0) * frameFactor;
            case CropAspectPreset::FourFive: return (4.0 / 5.0) * frameFactor;
            case CropAspectPreset::TwoThree: return (2.0 / 3.0) * frameFactor;
            case CropAspectPreset::NineSixteen: return (9.0 / 16.0) * frameFactor;
            case CropAspectPreset::A4: return (210.0 / 297.0) * frameFactor;
            case CropAspectPreset::Original:
                if (currentImage_ && currentImage_->height > 0) {
                    return static_cast<double>(currentImage_->width) / static_cast<double>(currentImage_->height);
                }
                return 0.0;
            case CropAspectPreset::Free:
            default:
                return 0.0;
        }
    }

    bool CropAspectIsLocked() const noexcept {
        if (const auto* preset = std::get_if<CropAspectPreset>(&cropAspectSelection_)) {
            return *preset != CropAspectPreset::Free;
        }
        return true;
    }

    bool CropAspectPresetIsSelected(CropAspectPreset preset) const noexcept {
        const auto* selected = std::get_if<CropAspectPreset>(&cropAspectSelection_);
        return selected && *selected == preset;
    }

    double ActiveCropAspect() const noexcept {
        if (const auto* preset = std::get_if<CropAspectPreset>(&cropAspectSelection_)) {
            return CropAspectRatio(*preset);
        }
        if (const auto* locked = std::get_if<CropAspectLockedCurrentRatio>(&cropAspectSelection_)) {
            return std::isfinite(locked->ratio) && locked->ratio > 0.0 ? locked->ratio : 0.0;
        }
        return 0.0;
    }

    void HandleQuickCropRatioWheel(int delta) {
        if (!QuickCropModeHintVisible() || !currentImage_ ||
            editWorkspaceRuntime_.PrepareBusy() || editWorkspaceRuntime_.SaveBusy() ||
            editWorkspaceExitVisualActive_ || cropDragMode_ != CropDragMode::None) {
            quickCropWheelRemainder_ = 0;
            return;
        }
        // Use the same preset values as the menu, ordered from portrait to landscape.
        std::array<CropAspectPreset, 9> presets{{
            CropAspectPreset::NineSixteen, CropAspectPreset::TwoThree,
            CropAspectPreset::FourFive, CropAspectPreset::ThreeFour, CropAspectPreset::Square,
            CropAspectPreset::FourThree, CropAspectPreset::ThreeTwo,
            CropAspectPreset::SixteenNine, CropAspectPreset::Original}};
        std::stable_sort(presets.begin(), presets.end(), [this](auto a, auto b) {
            return CropAspectRatio(a) < CropAspectRatio(b);
        });
        quickCropWheelRemainder_ += delta;
        while (std::abs(quickCropWheelRemainder_) >= WHEEL_DELTA) {
            const int direction = quickCropWheelRemainder_ > 0 ? 1 : -1;
            quickCropWheelRemainder_ -= direction * WHEEL_DELTA;
            double aspect = ActiveCropAspect();
            if (cropHasSelection_) {
                const double width = cropRectImage_.right - cropRectImage_.left;
                const double height = cropRectImage_.bottom - cropRectImage_.top;
                if (width > 0.0 && height > 0.0) aspect = width / height;
            }
            if (!(aspect > 0.0) || !std::isfinite(aspect)) aspect = CropAspectRatio(CropAspectPreset::Original);
            std::size_t nearest = 0;
            double distance = (std::numeric_limits<double>::max)();
            for (std::size_t i = 0; i < presets.size(); ++i) {
                // Log distance treats reciprocal portrait/landscape changes equally.
                const double candidate = std::fabs(std::log(CropAspectRatio(presets[i]) / aspect));
                if (candidate < distance) { distance = candidate; nearest = i; }
            }
            // A free or off-preset selection snaps first; an already matched
            // selection advances immediately. Skip numerically duplicate Original.
            std::size_t target = nearest;
            const auto* preset = std::get_if<CropAspectPreset>(&cropAspectSelection_);
            if (preset && *preset != CropAspectPreset::Free && distance < 0.0001) {
                int next = static_cast<int>(nearest) + direction;
                while (next >= 0 && next < static_cast<int>(presets.size())) {
                    if (std::fabs(std::log(CropAspectRatio(presets[next]) /
                            CropAspectRatio(presets[nearest]))) >= 0.0001) {
                        target = static_cast<std::size_t>(next);
                        break;
                    }
                    next += direction;
                }
            }
            SetCropAspectPreset(presets[target]);
        }
    }

    void ResetCropRectForAspect(double aspect) {
        if (!currentImage_ || aspect <= 0.0 || !std::isfinite(aspect)) return;
        cropRotationDegrees_ = 0.0f;
        const float imageWidth = static_cast<float>(currentImage_->width);
        const float imageHeight = static_cast<float>(currentImage_->height);
        float width = imageWidth;
        float height = width / static_cast<float>(aspect);
        if (height > imageHeight) {
            height = imageHeight;
            width = height * static_cast<float>(aspect);
        }
        const float left = (imageWidth - width) * 0.5f;
        const float top = (imageHeight - height) * 0.5f;
        cropRectImage_ = D2D1::RectF(left, top, left + width, top + height);
        cropHasSelection_ = true;
    }

    void SetCropAspectPreset(CropAspectPreset preset) {
        if (!IsCropMode()) return;
        cropAspectSelection_ = preset;
        const double aspect = ActiveCropAspect();
        if (aspect > 0.0 && currentImage_) {
            if (!cropHasSelection_) {
                ResetCropRectForAspect(aspect);
            } else {
                // Ratio changes preserve the user's composition: keep the current
                // center and approximately the same area, shrinking only when the
                // new ratio would exceed the image bounds.
                const float imageWidth = static_cast<float>(currentImage_->width);
                const float imageHeight = static_cast<float>(currentImage_->height);
                const float oldWidth = std::max(1.0f, cropRectImage_.right - cropRectImage_.left);
                const float oldHeight = std::max(1.0f, cropRectImage_.bottom - cropRectImage_.top);
                const float centerX = (cropRectImage_.left + cropRectImage_.right) * 0.5f;
                const float centerY = (cropRectImage_.top + cropRectImage_.bottom) * 0.5f;
                const double area = static_cast<double>(oldWidth) * static_cast<double>(oldHeight);
                float newWidth = static_cast<float>(std::sqrt(area * aspect));
                float newHeight = newWidth / static_cast<float>(aspect);
                const float fitScale = std::min({1.0f,
                    imageWidth / std::max(1.0f, newWidth),
                    imageHeight / std::max(1.0f, newHeight)});
                newWidth *= fitScale;
                newHeight *= fitScale;
                const float left = std::clamp(centerX - newWidth * 0.5f, 0.0f,
                    std::max(0.0f, imageWidth - newWidth));
                const float top = std::clamp(centerY - newHeight * 0.5f, 0.0f,
                    std::max(0.0f, imageHeight - newHeight));
                cropRectImage_ = D2D1::RectF(left, top, left + newWidth, top + newHeight);
                cropHasSelection_ = true;
            }
        }
        if (cropHasSelection_ && std::fabs(cropRotationDegrees_) > 0.001f) {
            ScaleCropRectToFitRotation();
        }
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    std::optional<fasticc::RedactPoint> RedactPointFromScreen(int x, int y, bool clampToImage) const {
        if (!currentImage_ || currentImage_->width == 0u || currentImage_->height == 0u) return std::nullopt;
        const D2D1_RECT_F destination = DestinationRect();
        float px = static_cast<float>(x);
        float py = static_cast<float>(y);
        if (!clampToImage && !IsPointInsideRect(destination, px, py)) return std::nullopt;
        px = std::clamp(px, destination.left, destination.right);
        py = std::clamp(py, destination.top, destination.bottom);
        const float width = std::max(1.0f, destination.right - destination.left);
        const float height = std::max(1.0f, destination.bottom - destination.top);
        return fasticc::RedactPoint{
            std::clamp((px - destination.left) / width, 0.0f, 1.0f),
            std::clamp((py - destination.top) / height, 0.0f, 1.0f)};
    }

    D2D1_POINT_2F RedactPointToScreen(const fasticc::RedactPoint& point) const noexcept {
        const D2D1_RECT_F destination = DestinationRect();
        return D2D1::Point2F(
            destination.left + std::clamp(point.u, 0.0f, 1.0f) * (destination.right - destination.left),
            destination.top + std::clamp(point.v, 0.0f, 1.0f) * (destination.bottom - destination.top));
    }

    void ClearPendingSolidRedactOverlaysThrough(std::uint64_t stateVersion) noexcept {
        const auto contextEpoch = editWorkspaceRuntime_.ContextEpoch();
        pendingSolidRedactOverlays_.erase(
            std::remove_if(pendingSolidRedactOverlays_.begin(), pendingSolidRedactOverlays_.end(),
                [contextEpoch, stateVersion](const PendingSolidRedactOverlay& item) {
                    return item.contextEpoch != contextEpoch || item.stateVersion <= stateVersion;
                }),
            pendingSolidRedactOverlays_.end());
    }

    void DrawRedactBrushStrokeOverlay(const std::vector<fasticc::RedactPoint>& points,
        fasticc::RedactEffectKind effect, float brushRadius, const D2D1_RECT_F& destination,
        ID2D1SolidColorBrush* accent) {
        if (!renderTarget_ || points.empty()) return;
        const float brushRadiusPx = std::max(0.5f, brushRadius *
            std::min(destination.right - destination.left, destination.bottom - destination.top));
        const float brushDiameterPx = brushRadiusPx * 2.0f;
        // Build one path and stroke it with round caps/joins. Drawing each
        // sampled segment separately used flat caps and could leave a fan of
        // retained orange rectangles while moving quickly.
        ID2D1PathGeometry* geometry = nullptr;
        ID2D1GeometrySink* sink = nullptr;
        if (!gestureRoundStroke_ && d2dFactory_) {
            const D2D1_STROKE_STYLE_PROPERTIES props = D2D1::StrokeStyleProperties(
                D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND, D2D1_CAP_STYLE_ROUND,
                D2D1_LINE_JOIN_ROUND);
            d2dFactory_->CreateStrokeStyle(props, nullptr, 0u, &gestureRoundStroke_);
        }
        if (d2dFactory_ && SUCCEEDED(d2dFactory_->CreatePathGeometry(&geometry)) && geometry &&
            SUCCEEDED(geometry->Open(&sink)) && sink) {
            const auto first = RedactPointToScreen(points.front());
            sink->BeginFigure(first, D2D1_FIGURE_BEGIN_HOLLOW);
            for (std::size_t index = 1u; index < points.size(); ++index) {
                sink->AddLine(RedactPointToScreen(points[index]));
            }
            sink->EndFigure(D2D1_FIGURE_END_OPEN);
            sink->Close();
            SafeRelease(sink);
            ID2D1SolidColorBrush* solid = nullptr;
            switch (effect) {
                case fasticc::RedactEffectKind::SolidRed: solid = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 0.0f, 0.0f)); break;
                case fasticc::RedactEffectKind::SolidGreen: solid = GetCachedSolidColorBrush(D2D1::ColorF(0.0f, 1.0f, 0.0f)); break;
                case fasticc::RedactEffectKind::SolidBlack: solid = GetCachedSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f)); break;
                case fasticc::RedactEffectKind::SolidWhite: solid = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f)); break;
                default: break;
            }
            // Mosaic/blur pixels come from the shared temporary render.
            ID2D1Brush* ink = solid ? static_cast<ID2D1Brush*>(solid) : static_cast<ID2D1Brush*>(accent);
            ink->SetOpacity(solid ? 1.0f : 0.55f);
            renderTarget_->DrawGeometry(geometry, ink, solid ? brushDiameterPx : UiF(1.0f), gestureRoundStroke_);
            if (solid) {
                renderTarget_->FillEllipse(D2D1::Ellipse(first, brushRadiusPx, brushRadiusPx), ink);
                const auto last = RedactPointToScreen(points.back());
                renderTarget_->FillEllipse(D2D1::Ellipse(last, brushRadiusPx, brushRadiusPx), ink);
            }
            SafeRelease(solid);
        }
        SafeRelease(sink);
        SafeRelease(geometry);
    }

    void DrawRedactOverlay() {
        if (!renderTarget_ || !IsRedactMode()) return;
        const D2D1_RECT_F destination = DestinationRect();
        if (destination.right <= destination.left || destination.bottom <= destination.top) return;
        if (!editWorkspaceRuntime_.Session().Active()) {
            pendingSolidRedactOverlays_.clear();
        } else {
            const auto contextEpoch = editWorkspaceRuntime_.ContextEpoch();
            pendingSolidRedactOverlays_.erase(
                std::remove_if(pendingSolidRedactOverlays_.begin(), pendingSolidRedactOverlays_.end(),
                    [contextEpoch](const PendingSolidRedactOverlay& item) {
                        return item.contextEpoch != contextEpoch;
                    }),
                pendingSolidRedactOverlays_.end());
        }
        const bool haveGesture = redactGestureActive_ && !redactGesturePoints_.empty();
        const bool showBrushPreview = !editorAnnotationMoveMode_ && redactBrushPreviewValid_ &&
            (!haveGesture && (editorAnnotationEraserMode_ || redactTool_ == fasticc::RedactToolKind::Brush));
        const auto* selectedObject = editorAnnotationSelectedId_ != 0u
            ? EditorAnnotationById(editorAnnotationSelectedId_) : nullptr;
        const bool showSelectedOutline = selectedObject && !selectedObject->points.empty();
        if (!haveGesture && !showBrushPreview && !showSelectedOutline && pendingSolidRedactOverlays_.empty()) return;

        ID2D1SolidColorBrush* accent = GetCachedSolidColorBrush(D2D1::ColorF(0.96f, 0.50f, 0.18f, 1.0f));
        if (!accent) return;
        renderTarget_->PushAxisAlignedClip(destination, D2D1_ANTIALIAS_MODE_PER_PRIMITIVE);

        const float brushRadiusPx = std::max(0.5f, redactBrushRadius_ *
            std::min(destination.right - destination.left, destination.bottom - destination.top));

        for (const auto& pending : pendingSolidRedactOverlays_) {
            DrawRedactBrushStrokeOverlay(pending.points, pending.effect, pending.brushRadius, destination, accent);
        }

        if (haveGesture) {
            if (editorAnnotationEraserMode_) {
                accent->SetOpacity(0.80f);
                auto previous = RedactPointToScreen(redactGesturePoints_.front());
                for (const auto& p : redactGesturePoints_) {
                    const auto current = RedactPointToScreen(p);
                    renderTarget_->DrawLine(previous, current, accent, UiF(1.5f));
                    previous = current;
                }
                if (!editorAnnotationEraserOutside_) DrawEditorAnnotationEraserCircle(previous,accent);
            } else if (redactTool_ == fasticc::RedactToolKind::Rectangle && redactGesturePoints_.size() >= 2u) {
                const auto a = RedactPointToScreen(redactGesturePoints_.front());
                const auto b = RedactPointToScreen(redactGesturePoints_.back());
                const D2D1_RECT_F r = D2D1::RectF(std::min(a.x, b.x), std::min(a.y, b.y),
                    std::max(a.x, b.x), std::max(a.y, b.y));
                // Actual fill comes from the temporary source-pixel snapshot.
                accent->SetOpacity(0.85f);
                renderTarget_->DrawRectangle(r, accent, UiF(1.6f));
            } else if (redactTool_ == fasticc::RedactToolKind::Brush) {
                DrawRedactBrushStrokeOverlay(redactGesturePoints_, redactEffect_, redactBrushRadius_, destination, accent);
            } else {
                accent->SetOpacity(0.90f);
                D2D1_POINT_2F previous = RedactPointToScreen(redactGesturePoints_.front());
                for (std::size_t index = 1u; index < redactGesturePoints_.size(); ++index) {
                    const D2D1_POINT_2F current = RedactPointToScreen(redactGesturePoints_[index]);
                    renderTarget_->DrawLine(previous, current, accent, UiF(1.8f));
                    previous = current;
                }
                if (redactTool_ == fasticc::RedactToolKind::Lasso && redactGesturePoints_.size() >= 3u) {
                    const auto first = RedactPointToScreen(redactGesturePoints_.front());
                    accent->SetOpacity(0.40f);
                    renderTarget_->DrawLine(previous, first, accent, UiF(1.2f));
                }
            }
        }

        if (showBrushPreview && editorAnnotationEraserMode_) {
            accent->SetOpacity(0.90f);
            DrawEditorAnnotationEraserCircle(redactBrushPreviewPoint_,accent);
        } else if (showBrushPreview) {
            // Brush diameter ghost is fixed at the image centre while the size slider is dragged.
            // This makes size comparison stable and independent of cursor position.
            const D2D1_POINT_2F center = redactBrushPreviewPoint_;
            ID2D1SolidColorBrush* outer = GetCachedSolidColorBrush(
                D2D1::ColorF(0.10f, 0.10f, 0.10f, redactBrushSizeScrubbing_ ? 0.56f : 0.38f));
            ID2D1SolidColorBrush* inner = GetCachedSolidColorBrush(
                D2D1::ColorF(1.0f, 1.0f, 1.0f, redactBrushSizeScrubbing_ ? 0.74f : 0.56f));
            if (outer) renderTarget_->DrawEllipse(
                D2D1::Ellipse(center, brushRadiusPx + UiF(1.0f), brushRadiusPx + UiF(1.0f)),
                outer, UiF(2.0f));
            if (inner) renderTarget_->DrawEllipse(
                D2D1::Ellipse(center, brushRadiusPx, brushRadiusPx), inner, UiF(1.0f));
            SafeRelease(inner);
            SafeRelease(outer);
        }

        // Erasing is local coverage subtraction, not whole-object selection.
        // The cursor/path above is the only gesture highlight.
        if (showSelectedOutline) {
            const auto bounds=EditorAnnotationObjectBounds(*selectedObject);
            const fasticc::RedactPoint corners[]{{bounds.left,bounds.top},{bounds.right,bounds.top},
                {bounds.right,bounds.bottom},{bounds.left,bounds.bottom}};
            const auto p0=EditorAnnotationSourceToScreen(corners[0]);
            float minX=p0.x,maxX=p0.x,minY=p0.y,maxY=p0.y;
            for (const auto& pt:corners) {
                const auto s=EditorAnnotationSourceToScreen(pt);
                minX = std::min(minX, s.x); maxX = std::max(maxX, s.x);
                minY = std::min(minY, s.y); maxY = std::max(maxY, s.y);
            }
            const float pad=UiF(1.0f);
            const D2D1_RECT_F selBox = D2D1::RectF(minX - pad, minY - pad, maxX + pad, maxY + pad);
            ID2D1SolidColorBrush* whiteSel = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f));
            if (whiteSel) {
                renderTarget_->DrawRectangle(
                    D2D1::RectF(selBox.left - UiF(1.0f), selBox.top - UiF(1.0f),
                        selBox.right + UiF(1.0f), selBox.bottom + UiF(1.0f)),
                    whiteSel, UiF(2.5f));
                SafeRelease(whiteSel);
            }
            accent->SetOpacity(0.98f);
            for (unsigned i=0;i<4u;++i)
                renderTarget_->DrawLine(EditorAnnotationSourceToScreen(corners[i]),
                    EditorAnnotationSourceToScreen(corners[(i+1u)%4u]),accent,UiF(1.5f));
            for (const auto& handle : EditorAnnotationResizeHandles(*selectedObject)) {
                const float r = UiF(3.5f);
                renderTarget_->FillRectangle(D2D1::RectF(handle.x-r, handle.y-r, handle.x+r, handle.y+r), accent);
            }
        }

        accent->SetOpacity(1.0f);
        renderTarget_->PopAxisAlignedClip();
        SafeRelease(accent);
    }

    void ClearRedactGesture(bool repaint = true, bool preserveErasePaths = false) {
        RetireEditorAnnotationGesturePreview();
        if (!preserveErasePaths) editorAnnotationErasePaths_.clear();
        redactGestureActive_ = false;
        redactGesturePoints_.clear();
        editorAnnotationEraserPendingIds_.clear();
        editorAnnotationEraserDragged_ = false;
        editorAnnotationEraserOutside_ = false;
        if (pointerInteractionOwner_ == fasticc::PointerInteractionOwner::RedactGesture) EndPointerInteraction();
        else if (GetCapture() == hwnd_) ReleaseCapture();
        if (repaint) InvalidateImageViewport();
    }

    void UpdateRedactBrushCursorPreview(int x, int y) {
        if (redactBrushSizeScrubbing_) return;
        const bool brush = !editorAnnotationMoveMode_ && redactTool_ == fasticc::RedactToolKind::Brush;
        const RECT viewport = ImageViewportRect();
        const bool inside = x >= viewport.left && x < viewport.right && y >= viewport.top && y < viewport.bottom;
        const bool valid = inside && (editorAnnotationEraserMode_
            ? CanEditAnnotationObjects() && EditorEraserPointFromScreen(x, y).has_value()
            : brush && RedactPointFromScreen(x, y, false).has_value());
        const auto point = D2D1::Point2F(static_cast<float>(x), static_cast<float>(y));
        if (valid == redactBrushPreviewValid_ && (!valid ||
            (point.x == redactBrushPreviewPoint_.x && point.y == redactBrushPreviewPoint_.y))) return;
        redactBrushPreviewValid_ = valid;
        redactBrushPreviewPoint_ = point;
        InvalidateImageViewport();
    }

    void BeginRedactGesture(int x, int y) {
        if (!IsRedactMode() || !currentImage_) return;
        if (FullEditorVisible() && !CurrentOperationGate().CanMutateImage().allowed) return;
        if (editorAnnotationEraserMode_ && !CanEditAnnotationObjects()) return;
        const auto point = editorAnnotationEraserMode_ ? EditorEraserPointFromScreen(x, y)
            : RedactPointFromScreen(x, y, false);
        if (!point) return;
        if (!editorAnnotationEraserMode_ && redactTool_ == fasticc::RedactToolKind::Brush) EnsureRedactBrushPreviewPoint();
        redactGestureActive_ = true;
        redactGestureStartVersion_ = editWorkspaceRuntime_.Session().StateVersion();
        redactGesturePoints_.clear();
        redactGesturePoints_.push_back(*point);
        if (editorAnnotationEraserMode_) {
            editorAnnotationEraserStart_ = {static_cast<float>(x), static_cast<float>(y)};
            editorAnnotationEraserDragged_ = false;
            editorAnnotationEraserOutside_ = false;
            editorAnnotationEraserStartVersion_ = editWorkspaceRuntime_.Session().StateVersion();
            editorAnnotationEraserStartDestination_=DestinationRect();
            editorAnnotationEraserPendingIds_ = EditorAnnotationEraseHits(redactGesturePoints_);
        }
        if (!editorAnnotationEraserMode_ && redactTool_ == fasticc::RedactToolKind::Rectangle) redactGesturePoints_.push_back(*point);
        BeginPointerInteraction(fasticc::PointerInteractionOwner::RedactGesture);
        if (NeedsEditorAnnotationGesturePreview()) QueueEditorAnnotationGesturePreview();
        InvalidateImageViewport();
    }

    void UpdateRedactGesture(int x, int y, bool finalSample = false) {
        if (!redactGestureActive_ || redactGesturePoints_.empty()) return;
        if (editorAnnotationEraserMode_) {
            if (!CanEditAnnotationObjects() || editWorkspaceRuntime_.Session().StateVersion() != editorAnnotationEraserStartVersion_ ||
                !SamePreviewDestination(editorAnnotationEraserStartDestination_,DestinationRect())) {
                ClearRedactGesture();
                return;
            }
            const auto p = EditorEraserPointFromScreen(x, y);
            if (!p) {
                // Break the path; never clamp or bridge across an outside excursion.
                editorAnnotationEraserOutside_ = true;
                redactBrushPreviewValid_ = false;
                if (!editorAnnotationEraserDragged_) {
                    editorAnnotationEraserPendingIds_.clear();
                    editorAnnotationErasePaths_.clear();
                }
                if (!finalSample) QueueEditorAnnotationGesturePreview();
                InvalidateImageViewport();
                return;
            }
            if (editorAnnotationEraserOutside_) {
                if (finalSample) return;
                const fasticc::RedactPoint screen{static_cast<float>(x), static_cast<float>(y)};
                if (!editorAnnotationEraserDragged_ &&
                    !fasticc::annotation_geometry::DragThresholdExceeded(editorAnnotationEraserStart_, screen, UiF(4.0f))) return;
                editorAnnotationEraserOutside_ = false;
                editorAnnotationEraserDragged_ = true;
                redactGesturePoints_.assign(1u, *p);
                const auto hits = EditorAnnotationEraseHits({*p}, &editorAnnotationEraserPendingIds_);
                editorAnnotationEraserPendingIds_.insert(editorAnnotationEraserPendingIds_.end(), hits.begin(), hits.end());
                if (!finalSample) QueueEditorAnnotationGesturePreview();
                InvalidateImageViewport();
                return;
            }
            const bool promotingClick = !editorAnnotationEraserDragged_;
            if (promotingClick) {
                const fasticc::RedactPoint screen{static_cast<float>(x), static_cast<float>(y)};
                if (!fasticc::annotation_geometry::DragThresholdExceeded(editorAnnotationEraserStart_, screen, UiF(4.0f))) return;
                editorAnnotationEraserDragged_ = true;
                editorAnnotationEraserPendingIds_.clear();
            }
            const auto last = redactGesturePoints_.back();
            const bool samePoint = last.u == p->u && last.v == p->v;
            if (samePoint && !promotingClick) return;
            if (!samePoint) redactGesturePoints_.push_back(*p);
            const auto hits = EditorAnnotationEraseHits({last, *p},
                &editorAnnotationEraserPendingIds_);
            for (const auto id : hits) {
                if (std::find(editorAnnotationEraserPendingIds_.begin(), editorAnnotationEraserPendingIds_.end(), id) == editorAnnotationEraserPendingIds_.end())
                    editorAnnotationEraserPendingIds_.push_back(id);
            }
            if (!finalSample) QueueEditorAnnotationGesturePreview();
            InvalidateImageViewport();
            return;
        }
        const auto point = RedactPointFromScreen(x, y, true);
        if (!point) return;
        if (redactTool_ == fasticc::RedactToolKind::Rectangle) {
            if (redactGesturePoints_.size() < 2u) redactGesturePoints_.push_back(*point);
            else redactGesturePoints_[1] = *point;
        } else {
            const fasticc::RedactPoint& last = redactGesturePoints_.back();
            const D2D1_RECT_F destination = DestinationRect();
            const float dx = (point->u - last.u) * std::max(1.0f, destination.right - destination.left);
            const float dy = (point->v - last.v) * std::max(1.0f, destination.bottom - destination.top);
            const float sampleStep=std::max(0.5f,std::min(UiF(2.0f),
                redactBrushRadius_*std::min(destination.right-destination.left,destination.bottom-destination.top)));
            if ((finalSample || dx*dx+dy*dy>=sampleStep*sampleStep) && (dx!=0.0f || dy!=0.0f))
                redactGesturePoints_.push_back(*point);
        }
        if (!finalSample && NeedsEditorAnnotationGesturePreview()) QueueEditorAnnotationGesturePreview();
        InvalidateImageViewport();
    }

    // The transient frame and final history use identical object construction.
    std::optional<fasticc::AnnotationObject> BuildCurrentAnnotationGestureObject() {
        if (!IsRedactMode() || !currentImage_ || redactGesturePoints_.empty() || editorAnnotationEraserMode_) return std::nullopt;
        if (FullEditorVisible() && !CurrentOperationGate().CanMutateImage().allowed) return std::nullopt;
        fasticc::EditOperation operation;
        operation.kind = fasticc::EditOperationKind::Redact;
        operation.redactTool = redactTool_;
        operation.redactEffect = redactEffect_;
        operation.redactBrushRadius = redactBrushRadius_;
        operation.redactPoints = redactGesturePoints_;
        if (operation.redactTool == fasticc::RedactToolKind::Rectangle && operation.redactPoints.size() >= 2u) {
            const float du = std::fabs(operation.redactPoints[1].u - operation.redactPoints[0].u);
            const float dv = std::fabs(operation.redactPoints[1].v - operation.redactPoints[0].v);
            if (du * currentImage_->width < 2.0f || dv * currentImage_->height < 2.0f) return std::nullopt;
        }
        if (operation.redactTool == fasticc::RedactToolKind::Lasso && operation.redactPoints.size() < 3u) return std::nullopt;

        const std::wstring redactSource = CurrentSourcePath();
        const bool redactSessionOwnsCurrentSource = editWorkspaceRuntime_.Session().Active() &&
            SamePath(editWorkspaceRuntime_.SourcePath(), redactSource);
        const bool editorAnnotation = editWorkspaceRuntime_.Active() &&
            editActiveTool_ == fasticc::EditTool::Annotation;
        if ((editorAnnotation || redactSessionUsesDocument_) && editWorkspaceRuntime_.Session().Active() &&
            redactSessionOwnsCurrentSource) {
            fasticc::AnnotationObject object;
            object.tool = operation.redactTool;
            object.effect = operation.redactEffect;
            fasticc::annotation_projection::Extent source{};
            const auto map=EditorAnnotationProjection(&source);
            if (!map.valid) return std::nullopt;
            const auto axes=map.CircleAxes(1.0,source);
            const double ax=std::hypot(axes.first.x*map.output.w,axes.first.y*map.output.h);
            const double ay=std::hypot(axes.second.x*map.output.w,axes.second.y*map.output.h);
            const double scale=std::max(1e-9,std::min(ax,ay));
            object.brushRadius=static_cast<float>(std::clamp(
                operation.redactBrushRadius*std::min(map.output.w,map.output.h)/
                    (scale*std::max(1u,std::min(source.w,source.h))),0.0,0.25));
            auto points=operation.redactPoints;
            if (object.tool==fasticc::RedactToolKind::Rectangle && points.size()>=2u &&
                std::fabs(map.map.a*map.map.b)+std::fabs(map.map.c*map.map.d)>1e-9) {
                const auto a=points[0],b=points[1];
                points={a,{b.u,a.v},b,{a.u,b.v}};
                object.tool=fasticc::RedactToolKind::Lasso;
            }
            object.points.reserve(points.size());
            for (const auto& p:points) {
                const auto q=map.Unproject(p.u,p.v);
                if (!q) return std::nullopt; // background has no original annotation coordinate
                object.points.push_back({static_cast<float>(q->x),static_cast<float>(q->y)});
            }
            return object;
        }
        return std::nullopt;
    }

    void ApplyCurrentRedactGesture() {
        auto object=BuildCurrentAnnotationGestureObject();
        if (!object) return;
        editWorkspaceRuntime_.Session().State().annotation.Add(std::move(*object));
        editWorkspaceRuntime_.Session().Checkpoint(L"批注打码");
        const std::uint64_t committedVersion = editWorkspaceRuntime_.Session().StateVersion();
        const bool trackPendingSolid = !NeedsEditorAnnotationGesturePreview() &&
            redactTool_ == fasticc::RedactToolKind::Brush &&
            !editorAnnotationEraserMode_ && !redactGesturePoints_.empty();
        if (trackPendingSolid) {
            PendingSolidRedactOverlay overlay;
            overlay.contextEpoch = editWorkspaceRuntime_.ContextEpoch();
            overlay.stateVersion = committedVersion;
            overlay.effect = redactEffect_;
            overlay.brushRadius = redactBrushRadius_;
            overlay.points = redactGesturePoints_;
            pendingSolidRedactOverlays_.push_back(std::move(overlay));
        }
        dirty_=editWorkspaceRuntime_.Session().HasUnsavedChanges();
        redactSessionApplied_=true;
        if (redactSessionUsesDocument_) redactSessionHadEdit_=true;
        const bool refreshStarted = RefreshEditSessionPreview();
        if (trackPendingSolid && !refreshStarted && pendingRestorePreviewToken_.generation == 0u) {
            ClearPendingSolidRedactOverlaysThrough(committedVersion);
        }
        UpdateToolbarState();
        UpdateTitle();
    }

    void UndoRedactSessionStep() {
        if (!IsRedactMode()) return;
        if (!redactSessionUsesDocument_ || !editWorkspaceRuntime_.Session().Active()) {
            ShowToast(L"没有可撤销的打码操作");
            return;
        }
        // Redact is modal: Ctrl+Z may only consume nodes created after entry.
        // Numeric indexes are not an authority because a rewritten redo branch
        // can reuse an index for a different history node.
        if (editWorkspaceRuntime_.Session().CurrentHistoryNodeId() ==
            redactSessionHistoryStartNodeId_) {
            ShowToast(L"没有可撤销的打码操作");
            return;
        }
        const std::uint64_t before = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        UndoEditSessionState();
        if (before == editWorkspaceRuntime_.Session().CurrentHistoryNodeId()) {
            ShowToast(L"没有可撤销的打码操作");
        } else {
            redactSessionApplied_ = editWorkspaceRuntime_.Session().CurrentHistoryNodeId() !=
                redactSessionHistoryStartNodeId_;
        }
    }

    void EndRedactGesture(int x, int y) {
        if (!redactGestureActive_) return;
        UpdateRedactGesture(x, y, true);
        if (!redactGestureActive_) return; // permission or version change cancelled capture
        if (editorAnnotationEraserMode_) {
            const bool valid = CanEditAnnotationObjects() &&
                editWorkspaceRuntime_.Session().StateVersion() == editorAnnotationEraserStartVersion_ &&
                (!editorAnnotationEraserOutside_ || editorAnnotationEraserDragged_);
            const auto version = editorAnnotationEraserStartVersion_;
            auto hits = std::move(editorAnnotationEraserPendingIds_);
            ClearRedactGesture(false,true);
            // Commit exactly the previewed path; never re-hit-test a changed view.
            if (valid) CommitEditorAnnotationEraseHits(hits,version);
            editorAnnotationErasePaths_.clear();
            PumpEditorAnnotationGesturePreview();
        } else {
            ApplyCurrentRedactGesture();
            ClearRedactGesture(false);
        }
        InvalidateImageViewport();
    }

    bool BeginRedactRightLoopGesture(int x, int y) {
        if (!IsRedactMode() || !currentImage_ || !bitmap_ || editorAnnotationMoveMode_ || editorAnnotationEraserMode_) return false;
        const D2D1_RECT_F destination = DestinationRect();
        if (!IsPointInsideRect(destination, static_cast<float>(x), static_cast<float>(y))) return false;
        ClearRedactGesture(false);
        redactRightLoopTracking_ = true;
        redactRightLoopTrail_.clear();
        redactRightLoopTrail_.push_back(D2D1::Point2F(static_cast<float>(x), static_cast<float>(y)));
        BeginPointerInteraction(fasticc::PointerInteractionOwner::RedactRightLoop);
        InvalidateImageViewport();
        return true;
    }

    void UpdateRedactRightLoopGesture(int x, int y) {
        if (!redactRightLoopTracking_) return;
        const D2D1_POINT_2F point = D2D1::Point2F(static_cast<float>(x), static_cast<float>(y));
        const D2D1_POINT_2F previous = redactRightLoopTrail_.empty()
            ? point : redactRightLoopTrail_.back();
        if (AppendGestureTrailPoint(redactRightLoopTrail_, point)) {
            InvalidateGestureTrailSegment(previous, point);
        }
    }

    void ApplyMosaicLassoPoints(const std::vector<fasticc::RedactPoint>& points) {
        if (!IsRedactMode() || points.size() < 3u || editorAnnotationMoveMode_ || editorAnnotationEraserMode_) return;
        const auto savedTool = redactTool_;
        const auto savedEffect = redactEffect_;
        auto savedPoints = std::move(redactGesturePoints_);
        redactTool_ = fasticc::RedactToolKind::Lasso;
        redactEffect_ = fasticc::RedactEffectKind::Mosaic;
        redactGesturePoints_ = points;
        ApplyCurrentRedactGesture();
        redactGesturePoints_ = std::move(savedPoints);
        redactTool_ = savedTool;
        redactEffect_ = savedEffect;
        UpdateRedactControlText();
        InvalidateToolbarPanel();
    }

    void EndRedactRightLoopGesture(int x, int y) {
        if (!redactRightLoopTracking_) return;
        UpdateRedactRightLoopGesture(x, y);
        const auto loop = ExtractClosedGestureLoop(redactRightLoopTrail_);
        const auto points = GestureLoopToImagePoints(loop);
        redactRightLoopTracking_ = false;
        redactRightLoopTrail_.clear();
        EndPointerInteraction();
        if (points.size() >= 3u) ApplyMosaicLassoPoints(points);
        InvalidateImageViewport();
    }

    void ApplyQuickMosaicLoop(std::vector<fasticc::RedactPoint> points) {
        if (points.size() < 3u || workspaceMode_ != WorkspaceMode::Normal) return;
        EnterRedactMode();
        if (!IsRedactMode()) return;
        SetRedactTool(fasticc::RedactToolKind::Lasso);
        redactEffect_ = fasticc::RedactEffectKind::Mosaic;
        UpdateRedactControlText();
        InvalidateToolbarPanel();
        redactGesturePoints_ = std::move(points);
        ApplyCurrentRedactGesture();
        redactGesturePoints_.clear();
        InvalidateImageViewport();
    }

    void EnterRedactMode() {
        if (workspaceMode_ != WorkspaceMode::Normal) return;
        std::wstring reason;
        if (!OperationAvailable(kOperationRedact, &reason)) {
            if (!reason.empty()) ShowToast(reason);
            return;
        }
        const std::wstring redactSource = CurrentSourcePath();
        const bool existingRedactSession = editWorkspaceRuntime_.Session().Active() &&
            SamePath(editWorkspaceRuntime_.SourcePath(), redactSource);
        redactSessionUsesDocument_ = existingRedactSession || EnsureQuickRasterEditSession();
        redactSessionHistoryStartNodeId_ = redactSessionUsesDocument_
            ? editWorkspaceRuntime_.Session().CurrentHistoryNodeId() : 0u;
        if (!redactSessionUsesDocument_) {
            ShowToast(CurrentSourcePath().empty()
                ? L"当前剪贴板图片无法建立编辑会话"
                : L"当前图片无法建立编辑会话，请先保存或撤销后再开始批注打码");
            return;
        }
        redactSessionApplied_ = false;
        redactSessionHadEdit_ = false;
        redactGestureActive_ = false;
        redactGesturePoints_.clear();
        redactBrushPreviewValid_ = false;
        editorAnnotationEraserMode_ = false;
        // Preserve drawing preferences across entries; initialize once.
        EnsureRedactControls();
        UpdateRedactControlText();
        ExitColorSamplerForExclusiveWorkspace();
        SetWorkspaceMode(WorkspaceMode::Redact);
        SetCursor(LoadCursorW(nullptr, IDC_CROSS));
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
        ActivateModeGuidance();
    }

    void RequestCancelRedactMode() {
        if (!IsRedactMode()) return;
        if (redactSessionApplied_) {
            constexpr int kRedactDiscardExit = 2285;
            constexpr int kRedactContinue = 2286;
            const TASKDIALOG_BUTTON buttons[] = {
                {kRedactDiscardExit, L"丢弃并退出"},
                {kRedactContinue, L"继续编辑"}
            };
            TASKDIALOGCONFIG config{};
            config.cbSize = sizeof(config);
            config.hwndParent = hwnd_;
            config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
            config.pszWindowTitle = L"Qiewer";
            config.pszMainInstruction = L"放弃本次修改？";
            config.pszContent = L"本次批注和打码修改将撤销，原文件不受影响。";
            config.pszMainIcon = TD_WARNING_ICON;
            config.cButtons = static_cast<UINT>(std::size(buttons));
            config.pButtons = buttons;
            config.nDefaultButton = kRedactContinue;
            int pressed = kRedactContinue;
            if (FAILED(TaskDialogIndirect(&config, &pressed, nullptr, nullptr)) ||
                pressed != kRedactDiscardExit) return;
        }
        CancelRedactMode();
    }

    void CancelRedactMode(bool invalidate = true) {
        if (!IsRedactMode()) return;
        redactBrushSizeScrubbing_ = false;
        redactBrushPreviewValid_ = false;
        pendingSolidRedactOverlays_.clear();
        ClearRedactGesture(false);
        SetWorkspaceMode(WorkspaceMode::Normal);
        bool restored = false;
        if (redactSessionUsesDocument_) {
            if (editWorkspaceRuntime_.Session().Active() &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != redactSessionHistoryStartNodeId_) {
                editWorkspaceRuntime_.Session().JumpToHistoryNode(redactSessionHistoryStartNodeId_);
            }
            dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
            RefreshEditSessionPreview();
            restored = true;
        }
        redactSessionApplied_ = false;
        redactSessionUsesDocument_ = false;
        redactSessionHistoryStartNodeId_ = 0u;
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        if (invalidate && !restored) InvalidateImageViewport();
    }

    void ConfirmRedactMode() {
        if (!IsRedactMode()) return;
        pendingSolidRedactOverlays_.clear();
        ClearRedactGesture(false);
        if (!redactSessionApplied_) {
            SetWorkspaceMode(WorkspaceMode::Normal);
            if (redactSessionUsesDocument_) {
                if (editWorkspaceRuntime_.Session().Active() &&
                    editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != redactSessionHistoryStartNodeId_) {
                    editWorkspaceRuntime_.Session().JumpToHistoryNode(redactSessionHistoryStartNodeId_);
                }
                dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
                RefreshEditSessionPreview();
            }
        } else {
            SetWorkspaceMode(WorkspaceMode::Normal);
        }
        redactSessionApplied_ = false;
        redactSessionUsesDocument_ = false;
        redactSessionHistoryStartNodeId_ = 0u;
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    static const wchar_t* CropAspectPresetName(CropAspectPreset preset) noexcept {
        switch (preset) {
            case CropAspectPreset::Original: return L"原比例";
            case CropAspectPreset::Square: return L"1:1";
            case CropAspectPreset::FourThree: return L"4:3";
            case CropAspectPreset::ThreeTwo: return L"3:2";
            case CropAspectPreset::SixteenNine: return L"16:9";
            case CropAspectPreset::ThreeFour: return L"3:4";
            case CropAspectPreset::FourFive: return L"4:5";
            case CropAspectPreset::TwoThree: return L"2:3";
            case CropAspectPreset::NineSixteen: return L"9:16";
            case CropAspectPreset::A4: return L"A4";
            case CropAspectPreset::Free:
            default: return L"自由";
        }
    }

    std::wstring CropAspectSelectionName() const {
        if (const auto* preset = std::get_if<CropAspectPreset>(&cropAspectSelection_)) {
            return CropAspectPresetName(*preset);
        }
        if (std::holds_alternative<CropAspectLockedCurrentRatio>(cropAspectSelection_)) {
            return L"自定义";
        }
        return CropAspectPresetName(CropAspectPreset::Free);
    }

    static const wchar_t* TransformUnitLabel(TransformSizeUnit unit) noexcept {
        switch (unit) {
            case TransformSizeUnit::Centimeters: return L"厘米 (cm)";
            case TransformSizeUnit::Millimeters: return L"毫米 (mm)";
            case TransformSizeUnit::Pixels:
            default: return L"像素 (px)";
        }
    }

    static const wchar_t* TransformPresetLabel(TransformPresetKind preset) noexcept {
        switch (preset) {
            case TransformPresetKind::A4: return L"预设: A4 (300DPI)";
            case TransformPresetKind::P1080: return L"预设: 1080P 横屏";
            case TransformPresetKind::QHD2K: return L"预设: 2K 横屏";
            case TransformPresetKind::UHD4K: return L"预设: 4K 横屏";
            case TransformPresetKind::P1080Vertical: return L"预设: 1080P 竖屏";
            case TransformPresetKind::QHD2KVertical: return L"预设: 2K 竖屏";
            case TransformPresetKind::UHD4KVertical: return L"预设: 4K 竖屏";
            case TransformPresetKind::Square1080: return L"预设: 1080方形";
            case TransformPresetKind::Custom:
            default: return L"预设: 自定义";
        }
    }

    unsigned int EffectiveEditDpi() const noexcept {
        if (editorTransformDpi_ >= 1u && editorTransformDpi_ <= 2400u) return editorTransformDpi_;
        if (editSourceDpi_ >= 1u && editSourceDpi_ <= 2400u) return editSourceDpi_;
        return 72u;
    }

    static unsigned int ReadImageFileDpi(IWICImagingFactory* factory, const std::wstring& path) noexcept {
        if (!factory || path.empty()) return 72u;
        IWICBitmapDecoder* decoder = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICMetadataQueryReader* reader = nullptr;
        unsigned int resolvedDpi = 72u;
        const HRESULT hr = factory->CreateDecoderFromFilename(
            path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
        if (SUCCEEDED(hr) && decoder && SUCCEEDED(decoder->GetFrame(0, &frame)) && frame) {
            double dpiX = 0.0;
            double dpiY = 0.0;
            const bool hasResolution = SUCCEEDED(frame->GetResolution(&dpiX, &dpiY)) &&
                std::isfinite(dpiX) && dpiX >= 1.0 && dpiX <= 2400.0;
            bool hasExplicitMetadata = false;
            if (SUCCEEDED(frame->GetMetadataQueryReader(&reader)) && reader) {
                static constexpr const wchar_t* kQueries[] = {
                    L"/pHYs/PixelsPerUnitX",
                    L"/app1/ifd/{ushort=282}",
                    L"/ifd/{ushort=282}",
                    L"/app0/{ushort=1}"
                };
                for (const wchar_t* query : kQueries) {
                    PROPVARIANT value{};
                    PropVariantInit(&value);
                    if (SUCCEEDED(reader->GetMetadataByName(query, &value)) && value.vt != VT_EMPTY) {
                        hasExplicitMetadata = true;
                        PropVariantClear(&value);
                        break;
                    }
                    PropVariantClear(&value);
                }
            }
            if (hasResolution && (hasExplicitMetadata || std::fabs(dpiX - 96.0) > 0.25)) {
                resolvedDpi = static_cast<unsigned int>(std::clamp<long>(std::lround(dpiX), 1L, 2400L));
            }
        }
        SafeRelease(reader);
        SafeRelease(frame);
        SafeRelease(decoder);
        return resolvedDpi;
    }

    static double PixelsToTransformUnit(double pixels, TransformSizeUnit unit, unsigned int dpi) noexcept {
        const double safeDpi = static_cast<double>(std::clamp(dpi, 1u, 2400u));
        switch (unit) {
            case TransformSizeUnit::Centimeters: return pixels * 2.54 / safeDpi;
            case TransformSizeUnit::Millimeters: return pixels * 25.4 / safeDpi;
            case TransformSizeUnit::Pixels:
            default: return pixels;
        }
    }

    static double TransformUnitToPixels(double value, TransformSizeUnit unit, unsigned int dpi) noexcept {
        const double safeDpi = static_cast<double>(std::clamp(dpi, 1u, 2400u));
        switch (unit) {
            case TransformSizeUnit::Centimeters: return value * safeDpi / 2.54;
            case TransformSizeUnit::Millimeters: return value * safeDpi / 25.4;
            case TransformSizeUnit::Pixels:
            default: return value;
        }
    }

    static std::wstring FormatTransformNumber(double value, int decimals) {
        if (!std::isfinite(value)) value = 0.0;
        if (decimals <= 0) {
            return std::to_wstring(std::llround(value));
        }
        wchar_t fmt[16]{};
        swprintf_s(fmt, L"%%.%df", decimals);
        wchar_t buffer[64]{};
        swprintf_s(buffer, fmt, value);
        std::wstring result(buffer);
        const auto dot = result.find(L'.');
        if (dot != std::wstring::npos) {
            while (!result.empty() && result.back() == L'0') result.pop_back();
            if (!result.empty() && result.back() == L'.') result.pop_back();
        }
        if (result == L"-0") result = L"0";
        return result;
    }

    static std::wstring FormatTransformValue(UINT pixels, TransformSizeUnit unit, unsigned int dpi) {
        const double val = PixelsToTransformUnit(static_cast<double>(pixels), unit, dpi);
        // At 2400 DPI, two decimal places in centimetres can hide several
        // pixels. Preserve round-trip pixel identity when an edit loses focus.
        const int decimals = unit == TransformSizeUnit::Pixels ? 0 :
            unit == TransformSizeUnit::Centimeters ? 4 : 3;
        return FormatTransformNumber(val, decimals);
    }

    static bool ParseTransformInputDouble(HWND edit, double& outValue) {
        if (!edit || !IsWindow(edit)) return false;
        wchar_t raw[64]{};
        if (GetWindowTextLengthW(edit) >= static_cast<int>(std::size(raw))) return false;
        GetWindowTextW(edit, raw, static_cast<int>(std::size(raw)));
        const wchar_t* p = raw;
        while (*p == L' ' || *p == L'\t') ++p;
        if (*p == L'\0') return false;
        wchar_t* end = nullptr;
        const double parsed = wcstod(p, &end);
        if (end == p) return false;
        while (*end == L' ' || *end == L'\t') ++end;
        if (*end != L'\0' || !std::isfinite(parsed)) return false;
        outValue = parsed;
        return true;
    }

    std::pair<UINT, UINT> EditTransformBaseDimensions() const noexcept {
        if (!editWorkspaceRuntime_.Active()) {
            if (!currentImage_) return {0u, 0u};
            return SourceDimensionsForImage(*currentImage_);
        }
        const auto src = EditorTransformGroupSourceDimensions();
        if (src.width == 0u || src.height == 0u) return {0u, 0u};
        const auto base = fasticc::ResolveCropBaseDimensions(src.width, src.height, CurrentEditSessionState().crop);
        return {base.width, base.height};
    }

    std::pair<UINT, UINT> EditExpandBaseDimensions() const noexcept {
        if (!editWorkspaceRuntime_.Active()) return EditTransformBaseDimensions();
        const auto src = EditorTransformGroupSourceDimensions();
        if (src.width == 0u || src.height == 0u) return {0u, 0u};
        const auto postResize = fasticc::ResolveCropResizeDimensions(
            src.width, src.height, CurrentEditSessionState().crop);
        return {postResize.width, postResize.height};
    }

    bool CurrentTransformResizeNeedsFitChoice() const noexcept {
        if (!editWorkspaceRuntime_.Active() ||
            editActiveTool_ != fasticc::EditTool::CropTransform ||
            editorTransformSubMode_ != fasticc::CropTransformSubMode::FixedSize) {
            return false;
        }
        const auto [baseW, baseH] = EditTransformBaseDimensions();
        const UINT targetW = editorTransformResizeWidthPx_ > 0u ? editorTransformResizeWidthPx_ : baseW;
        const UINT targetH = editorTransformResizeHeightPx_ > 0u ? editorTransformResizeHeightPx_ : baseH;
        return fasticc::CanvasResizeNeedsFitChoice(baseW, baseH, targetW, targetH);
    }

    void CancelTransformInstantApply() noexcept {
        if (editorTransformInstantApplyArmed_ && hwnd_ && IsWindow(hwnd_)) {
            KillTimer(hwnd_, kEditorTransformInstantApplyTimerId);
        }
        editorTransformInstantApplyArmed_ = false;
    }

    void ArmTransformInstantApply(UINT delayMs = kEditorTransformInstantApplyMs) {
        if (!StageEditorCanvasTransform()) return;
        // Keep the last in-flight complete frame; the timer coalesces to the
        // newest draft. Explicit confirmation/cancel still invalidates it.
        if (editorCanvasTransformDraft_) FreezeCanvasTransformFit();
        if (hwnd_ && IsWindow(hwnd_) && (!editorTransformInstantApplyArmed_ || delayMs == kEditorTransformInstantApplyMs)) {
            editorTransformInstantApplyArmed_ =
                SetTimer(hwnd_, kEditorTransformInstantApplyTimerId, delayMs, nullptr) != 0;
        }
        if (!editorTransformInstantApplyArmed_) PreviewEditorCanvasTransform(true);
    }

    void SyncTransformLayoutIfNeeded() {
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::CropTransform) return;
        const bool needsFitChoice = CurrentTransformResizeNeedsFitChoice();
        if (needsFitChoice == editorTransformLastLayoutNeedsFitChoice_) return;
        ScopedEditorLayoutRedraw redraw(this, false, true);
        LayoutToolbarButtons();
        UpdateToolbarState();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    bool ActiveTransformBgEnabled() const noexcept {
        return editorTransformSubMode_ == fasticc::CropTransformSubMode::FixedSize
            ? editorTransformResizeBgEnabled_ : editorTransformExpandBgEnabled_;
    }

    std::uint32_t ActiveTransformBgRgb() const noexcept {
        return editorTransformSubMode_ == fasticc::CropTransformSubMode::FixedSize
            ? editorTransformResizeBgRgb_ : editorTransformExpandBgRgb_;
    }

    void SyncTransformDraftFromSession(bool preserveActiveTab = false) {
        const auto [baseW, baseH] = EditTransformBaseDimensions();
        const auto& crop = CurrentEditSessionState().crop;
        editorTransformDpi_ = crop.outputDpi >= 1u && crop.outputDpi <= 2400u
            ? crop.outputDpi : (editSourceDpi_ >= 1u && editSourceDpi_ <= 2400u ? editSourceDpi_ : 72u);
        if (!preserveActiveTab) {
            if (crop.HasExpand() && !crop.HasResize()) editorTransformSubMode_ = fasticc::CropTransformSubMode::ExpandMargins;
            else if (crop.HasResize()) editorTransformSubMode_ = fasticc::CropTransformSubMode::FixedSize;
        }
        // Crop and expansion have no unit selector: never inherit a hidden
        // physical unit from the resize inspector.
        if (editorTransformSubMode_ != fasticc::CropTransformSubMode::FixedSize)
            editorTransformUnit_ = TransformSizeUnit::Pixels;
        editorTransformResizeWidthPx_ = crop.HasResize() ? std::clamp(crop.resizeWidthPx, 2u, 32768u) : std::max<UINT>(2u, baseW);
        editorTransformResizeHeightPx_ = crop.HasResize() ? std::clamp(crop.resizeHeightPx, 2u, 32768u) : std::max<UINT>(2u, baseH);
        if (editorTransformResizeLocked_ && fasticc::CanvasResizeNeedsFitChoice(baseW, baseH,
                editorTransformResizeWidthPx_, editorTransformResizeHeightPx_))
            editorTransformResizeLocked_ = false;
        editorTransformResizeFitMode_ = crop.resizeFitMode;
        editorTransformResizeBgEnabled_ = crop.HasResize() ? crop.resizeBackgroundEnabled : editorTransformDefaultOpaqueWhite_;
        editorTransformResizeBgRgb_ = crop.HasResize() ? crop.resizeBackgroundRgb : 0xFFFFFFu;
        editorTransformExpandLeftPx_ = crop.HasExpand() ? crop.expandLeftPx : 0u;
        editorTransformExpandTopPx_ = crop.HasExpand() ? crop.expandTopPx : 0u;
        editorTransformExpandRightPx_ = crop.HasExpand() ? crop.expandRightPx : 0u;
        editorTransformExpandBottomPx_ = crop.HasExpand() ? crop.expandBottomPx : 0u;
        editorTransformExpandBgEnabled_ = crop.HasExpand() ? crop.expandBackgroundEnabled : editorTransformDefaultOpaqueWhite_;
        editorTransformExpandBgRgb_ = crop.HasExpand() ? crop.expandBackgroundRgb : 0xFFFFFFu;
        editorTransformPreset_ = TransformPresetKind::Custom;
        UpdateEditorTransformControlTexts();
    }

    void UpdateEditorTransformControlTexts(bool preserveFocusedEdit = false) {
        if (!transformUnitButton_ || editorTransformUpdatingInputs_) return;
        editorTransformUpdatingInputs_ = true;
        const HWND focused = preserveFocusedEdit ? GetFocus() : nullptr;
        const auto [resizeBaseW, resizeBaseH] = EditTransformBaseDimensions();
        const auto [expandBaseW, expandBaseH] = EditExpandBaseDimensions();
        const unsigned int dpi = EffectiveEditDpi();
        const TransformSizeUnit unit = editorTransformUnit_;

        SetControlTextIfChanged(transformUnitButton_, TransformUnitLabel(unit));
        SetControlTextIfChanged(transformPresetButton_, TransformPresetLabel(editorTransformPreset_));
        if (focused != transformDpiEdit_) {
            SetControlTextIfChanged(transformDpiEdit_, std::to_wstring(dpi));
        }

        const UINT resizeW = editorTransformResizeWidthPx_ > 0u ? editorTransformResizeWidthPx_ : std::max<UINT>(2u, resizeBaseW);
        const UINT resizeH = editorTransformResizeHeightPx_ > 0u ? editorTransformResizeHeightPx_ : std::max<UINT>(2u, resizeBaseH);
        if (focused != transformResizeWidthEdit_) {
            SetControlTextIfChanged(transformResizeWidthEdit_, FormatTransformValue(resizeW, unit, dpi));
        }
        if (focused != transformResizeHeightEdit_) {
            SetControlTextIfChanged(transformResizeHeightEdit_, FormatTransformValue(resizeH, unit, dpi));
        }

        const UINT totalExpandW = expandBaseW + editorTransformExpandLeftPx_ + editorTransformExpandRightPx_;
        const UINT totalExpandH = expandBaseH + editorTransformExpandTopPx_ + editorTransformExpandBottomPx_;
        if (focused != transformExpandWidthEdit_) {
            SetControlTextIfChanged(transformExpandWidthEdit_, FormatTransformValue(totalExpandW, unit, dpi));
        }
        if (focused != transformExpandHeightEdit_) {
            SetControlTextIfChanged(transformExpandHeightEdit_, FormatTransformValue(totalExpandH, unit, dpi));
        }
        if (focused != transformExpandTopEdit_) {
            SetControlTextIfChanged(transformExpandTopEdit_, FormatTransformValue(editorTransformExpandTopPx_, unit, dpi));
        }
        if (focused != transformExpandBottomEdit_) {
            SetControlTextIfChanged(transformExpandBottomEdit_, FormatTransformValue(editorTransformExpandBottomPx_, unit, dpi));
        }
        if (focused != transformExpandLeftEdit_) {
            SetControlTextIfChanged(transformExpandLeftEdit_, FormatTransformValue(editorTransformExpandLeftPx_, unit, dpi));
        }
        if (focused != transformExpandRightEdit_) {
            SetControlTextIfChanged(transformExpandRightEdit_, FormatTransformValue(editorTransformExpandRightPx_, unit, dpi));
        }
        editorTransformUpdatingInputs_ = false;
    }

    void RefreshTransformOutputHintInPlace() {
        if (!hwnd_ || !IsWindow(hwnd_)) return;
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    std::optional<fasticc::CropTransformState> ProjectEditorResizeInput(UINT width, UINT height,
        UINT dpi) const noexcept {
        if (!editWorkspaceRuntime_.Active() || width < 2u || height < 2u ||
            width > 32768u || height > 32768u || dpi < 1u || dpi > 2400u) return std::nullopt;
        const UINT sourceDpi = editSourceDpi_ >= 1u && editSourceDpi_ <= 2400u ? editSourceDpi_ : 72u;
        return fasticc::ProjectCanvasResizeDraft(EditorTransformGroupSourceDimensions(),
            CurrentEditSessionState().crop, width, height, editorTransformResizeFitMode_,
            editorTransformResizeBgEnabled_, editorTransformResizeBgRgb_, dpi == sourceDpi ? 0u : dpi);
    }

    fasticc::CanvasExpandMargins CurrentTransformExpandMargins() const noexcept {
        return {editorTransformExpandLeftPx_, editorTransformExpandTopPx_,
            editorTransformExpandRightPx_, editorTransformExpandBottomPx_};
    }

    std::optional<fasticc::CropTransformState> ProjectEditorExpandInput(
        const fasticc::CanvasExpandMargins& margins) const noexcept {
        if (!editWorkspaceRuntime_.Active() || margins.left > 32768u || margins.right > 32768u ||
            margins.top > 32768u || margins.bottom > 32768u) return std::nullopt;
        return fasticc::ProjectCanvasExpandDraft(EditorTransformGroupSourceDimensions(),
            CurrentEditSessionState().crop, margins.left, margins.top, margins.right, margins.bottom,
            editorTransformExpandBgEnabled_, editorTransformExpandBgRgb_);
    }

    bool SetValidatedTransformResize(UINT width, UINT height, UINT dpi) {
        if (!ProjectEditorResizeInput(width, height, dpi)) return false;
        editorTransformResizeWidthPx_ = width;
        editorTransformResizeHeightPx_ = height;
        editorTransformDpi_ = dpi;
        return true;
    }

    bool SetValidatedTransformDpi(UINT newDpi, UINT width, UINT height, UINT oldDpi) {
        if (editorTransformSubMode_ != fasticc::CropTransformSubMode::FixedSize || !oldDpi) return false;
        if (editorTransformUnit_ != TransformSizeUnit::Pixels && newDpi != oldDpi) {
            const double factor = static_cast<double>(newDpi) / oldDpi;
            if (!fasticc::TryRoundCanvasInput(width * factor, 2u, 32768u, width) ||
                !fasticc::TryRoundCanvasInput(height * factor, 2u, 32768u, height)) return false;
        }
        return SetValidatedTransformResize(width, height, newDpi);
    }

    bool SetValidatedTransformDpi(UINT newDpi) {
        return SetValidatedTransformDpi(newDpi, editorTransformResizeWidthPx_,
            editorTransformResizeHeightPx_, EffectiveEditDpi());
    }

    bool SetValidatedTransformResizeEdge(bool widthInput, UINT pixels) {
        const auto [baseW, baseH] = EditTransformBaseDimensions();
        if (!baseW || !baseH) return false;
        UINT width = widthInput ? pixels : editorTransformResizeWidthPx_;
        UINT height = widthInput ? editorTransformResizeHeightPx_ : pixels;
        if (editorTransformResizeLocked_) {
            const double paired = widthInput
                ? static_cast<double>(pixels) * baseH / baseW
                : static_cast<double>(pixels) * baseW / baseH;
            if (!fasticc::TryRoundCanvasInput(paired, 2u, 32768u, widthInput ? height : width)) return false;
        }
        return SetValidatedTransformResize(width, height, EffectiveEditDpi());
    }

    bool SetValidatedTransformExpandMargins(const fasticc::CanvasExpandMargins& margins) {
        if (!ProjectEditorExpandInput(margins)) return false;
        editorTransformExpandLeftPx_ = margins.left;
        editorTransformExpandTopPx_ = margins.top;
        editorTransformExpandRightPx_ = margins.right;
        editorTransformExpandBottomPx_ = margins.bottom;
        return true;
    }

    bool SetValidatedTransformExpandEdge(bool widthInput, UINT pixels) {
        const auto [baseW, baseH] = EditExpandBaseDimensions();
        auto margins = CurrentTransformExpandMargins();
        const std::uint64_t currentTotal = widthInput
            ? static_cast<std::uint64_t>(baseW) + margins.left + margins.right
            : static_cast<std::uint64_t>(baseH) + margins.top + margins.bottom;
        // Merely focusing and leaving the final-size field must not recenter
        // an existing asymmetric canvas.
        if (currentTotal == pixels) return ProjectEditorExpandInput(margins).has_value();
        // Recenter only the changed axis; preserve asymmetric margins on the other axis.
        const bool resolved = widthInput
            ? fasticc::ResolveCenteredCanvasMargins(baseW, pixels, margins.left, margins.right)
            : fasticc::ResolveCenteredCanvasMargins(baseH, pixels, margins.top, margins.bottom);
        return resolved && SetValidatedTransformExpandMargins(margins);
    }

    bool SetValidatedTransformPadding(int edge, UINT pixels) {
        auto margins = CurrentTransformExpandMargins();
        if (edge == 0) margins.top = pixels;
        else if (edge == 1) margins.bottom = pixels;
        else if (edge == 2) margins.left = pixels;
        else if (edge == 3) margins.right = pixels;
        else return false;
        return SetValidatedTransformExpandMargins(margins);
    }

    void RejectTransformInput(bool finalize) {
        if (!finalize) return;
        ShowToast(L"尺寸或分辨率超出有效范围，已保留上次有效参数", fasticc::UiToastKind::WarningOrError);
        UpdateEditorTransformControlTexts();
    }

    std::optional<fasticc::CropTransformState> ProjectCurrentEditorCanvasTransform() const noexcept {
        if (editorTransformSubMode_ == fasticc::CropTransformSubMode::ExpandMargins)
            return ProjectEditorExpandInput(CurrentTransformExpandMargins());
        if (editorTransformSubMode_ == fasticc::CropTransformSubMode::FixedSize)
            return ProjectEditorResizeInput(editorTransformResizeWidthPx_, editorTransformResizeHeightPx_, EffectiveEditDpi());
        return std::nullopt;
    }

    bool IsEditorCanvasTransformDraftMode() const noexcept {
        return editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform &&
            editorTransformSubMode_ != fasticc::CropTransformSubMode::Crop;
    }

    // Controls are the existing input projection. The Session issues the only
    // committable draft; no live reference to its state is retained here.
    bool StageEditorCanvasTransform() {
        if (!IsEditorCanvasTransformDraftMode() || !CurrentOperationGate().CanMutateImage().allowed) return false;
        const auto proposal = ProjectCurrentEditorCanvasTransform();
        if (!proposal) {
            RejectTransformInput(true);
            return false;
        }
        if (editorCanvasTransformDraft_ && !editWorkspaceRuntime_.Session().IsCanvasTransformDraftCurrent(*editorCanvasTransformDraft_)) {
            DiscardEditorCanvasTransformDraft();
            RefreshEditSessionPreview();
            ShowToast(L"调整已过期，请重新输入", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        if (fasticc::CropStateEqual(*proposal, CurrentEditSessionState().crop)) {
            editorCanvasTransformDraft_.reset();
            return true;
        }
        if (!editorCanvasTransformDraft_) {
            editorCanvasTransformDraft_ = editWorkspaceRuntime_.Session().BeginCanvasTransformDraft();
            if (!editorCanvasTransformDraft_) {
                ShowToast(L"当前编辑状态无法开始尺寸调整", fasticc::UiToastKind::WarningOrError);
                return false;
            }
        }
        editorCanvasTransformDraft_->crop = *proposal;
        return true;
    }

    void DiscardEditorCanvasTransformDraft() {
        editorCanvasScrubProjectionActive_ = false;
        preservePendingCropOverlayOnce_ = false;
        CancelTransformInstantApply();
        editorCanvasTransformDraft_.reset();
        editWorkspaceRuntime_.CancelRestoreRequest();
        pendingRestorePreviewToken_ = {};
        if (IsEditorCanvasTransformDraftMode()) SyncTransformDraftFromSession(true);
    }

    void RefreshCanvasTransformControls(bool preserveFocusedEdit = false) {
        preserveFocusedTransformEditDuringSync_ = preserveFocusedEdit;
        UpdateEditorControlTexts();
        preserveFocusedTransformEditDuringSync_ = false;
        SyncTransformLayoutIfNeeded();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    void PreviewEditorCanvasTransform(bool preserveFocusedEdit = false, bool live = false) {
        CancelTransformInstantApply();
        if (!StageEditorCanvasTransform()) return;
        editWorkspaceRuntime_.CancelRestoreRequest();
        pendingRestorePreviewToken_ = {};
        if (editorCanvasTransformDraft_) FreezeCanvasTransformFit();
        editorTransformPreviewActive_ = true;
        RefreshEditSessionPreview();
        if (live) {
            RefreshTransformOutputHintInPlace();
            SyncTransformLayoutIfNeeded();
            UpdateToolbarState();
            InvalidateImageViewport();
        } else RefreshCanvasTransformControls(preserveFocusedEdit);
    }

    bool ConfirmEditorCanvasTransform() {
        CancelTransformInstantApply();
        if (!StageEditorCanvasTransform()) return false;
        auto& session = editWorkspaceRuntime_.Session();
        editWorkspaceRuntime_.CancelRestoreRequest();
        pendingRestorePreviewToken_ = {};
        if (editorCanvasTransformDraft_) FreezeCanvasTransformFit();
        if (editorCanvasTransformDraft_ && !session.CommitCanvasTransformDraft(*editorCanvasTransformDraft_,
                editorTransformSubMode_ == fasticc::CropTransformSubMode::ExpandMargins ? L"扩展画布" : L"缩放变换")) {
            DiscardEditorCanvasTransformDraft();
            RefreshEditSessionPreview();
            RefreshCanvasTransformControls();
            ShowToast(L"调整已过期或无效，请重新输入", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        editorCanvasTransformDraft_.reset();
        dirty_ = session.HasUnsavedChanges();
        editorTransformPreviewActive_ = true;
        SyncTransformDraftFromSession(true);
        RefreshEditSessionPreview();
        RefreshCanvasTransformControls();
        if (QuickResizeInspectorVisible()) {
            if (!session.HasUnsavedChanges()) {
                BeginEditWorkspaceExitAnimation();
                return true;
            }
            return QueueQuickEditSaveAndExit(QuickEditAction::Resize);
        }
        return true;
    }

    void ResetEditorCanvasTransformState() {
        // Reset only the current unconfirmed adjustment, never earlier history.
        if (!IsEditorCanvasTransformDraftMode() || !CurrentOperationGate().CanMutateImage().allowed) return;
        DiscardEditorCanvasTransformDraft();
        RefreshEditSessionPreview();
        RefreshCanvasTransformControls();
    }

    // Keep an explicit logical-pixel scale while editing the output canvas.
    // FixedSize starts at 80% of Fit. Later changes keep that logical scale.
    void RebaseCanvasTransformView(bool logical, bool freezeFit) {
        if (logical == editorCanvasLogicalView_ && (!freezeFit || !fitMode_)) return;
        const auto before = DestinationRect();
        const bool entering = logical && !editorCanvasLogicalView_;
        const bool wasFit = fitMode_;
        editorCanvasLogicalView_ = logical;
        if (wasFit && !freezeFit) return;
        const auto size = ViewportImageSize();
        if (size.cx <= 0.0f || size.cy <= 0.0f || before.right <= before.left) return;
        StopSmoothZoomTicker();
        zoomAnimating_ = zoomEaseInOut_ = false;
        fitMode_ = false;
        actualZoom_ = zoomTarget_ = (before.right - before.left) / size.cx;
        const RECT viewport = ActiveImageViewportRect();
        panX_ = (before.left + before.right - viewport.left - viewport.right) * 0.5f;
        panY_ = (before.top + before.bottom - viewport.top - viewport.bottom) * 0.5f;
        if (entering) {
            const RECT safe=ActiveImageFitRect();
            actualZoom_ = zoomTarget_ = 0.8f * FitScale();
            panX_=(safe.left+safe.right-viewport.left-viewport.right)*0.5f;
            panY_=(safe.top+safe.bottom-viewport.top-viewport.bottom)*0.5f;
        }
    }

    bool CanvasExpansionMustFit() const noexcept {
        return IsEditorCanvasTransformDraftMode() &&
            editorTransformSubMode_ == fasticc::CropTransformSubMode::ExpandMargins;
    }

    void KeepCanvasExpansionFit() {
        // FixedSize keeps a stable logical scale and may exceed the viewport.
        // ExpandMargins must always fit the complete output canvas.
        if (!CanvasExpansionMustFit()) return;
        StopSmoothZoomTicker();
        zoomAnimating_ = zoomEaseInOut_ = false;
        editorCanvasLogicalView_ = true;
        fitMode_ = true;
        actualZoom_ = zoomTarget_ = FitScale();
        panX_ = panY_ = 0.0f;
    }

    void FreezeCanvasTransformFit() {
        if (CanvasExpansionMustFit()) KeepCanvasExpansionFit();
        else RebaseCanvasTransformView(true, true);
    }

    void SetEditorCropTransformSubMode(fasticc::CropTransformSubMode subMode) {
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::CropTransform) return;
        if (editorTransformSubMode_ == subMode || QuickResizeInspectorVisible()) return;
        DiscardEditorCanvasTransformDraft();
        const bool enteringResize = subMode == fasticc::CropTransformSubMode::FixedSize;
        if (enteringResize && editorCanvasLogicalView_) RebaseCanvasTransformView(false, false);
        ScopedEditorLayoutRedraw redraw(this, false, true);
        editorTransformSubMode_ = subMode;
        if (CanvasExpansionMustFit()) KeepCanvasExpansionFit();
        else RebaseCanvasTransformView(enteringResize, enteringResize);
        SyncTransformDraftFromSession(true);
        editorTransformPreset_ = TransformPresetKind::Custom;
        editorTransformPreviewActive_ = (subMode != fasticc::CropTransformSubMode::Crop);
        UpdateEditorTransformControlTexts();
        LayoutToolbarButtons();
        RefreshEditSessionPreview();
        if (subMode == fasticc::CropTransformSubMode::Crop) {
            RestoreEditorCropOverlayFromState();
        } else {
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        }
        UpdateToolbarState();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void SetTransformResizeFitMode(fasticc::CanvasResizeFitMode fitMode) {
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::CropTransform) return;
        if (editorTransformResizeFitMode_ == fitMode) return;
        ScopedEditorLayoutRedraw redraw(this, false, true);
        editorTransformResizeFitMode_ = fitMode;
        LayoutToolbarButtons();
        PreviewEditorCanvasTransform();
    }

    void ShowTransformUnitMenu() {
        if (!transformUnitButton_) return;
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING | (editorTransformUnit_ == TransformSizeUnit::Pixels ? MF_CHECKED : 0),
            kMenuTransformUnitPx, L"像素 (px)");
        AppendMenuW(menu, MF_STRING | (editorTransformUnit_ == TransformSizeUnit::Centimeters ? MF_CHECKED : 0),
            kMenuTransformUnitCm, L"厘米 (cm)");
        AppendMenuW(menu, MF_STRING | (editorTransformUnit_ == TransformSizeUnit::Millimeters ? MF_CHECKED : 0),
            kMenuTransformUnitMm, L"毫米 (mm)");
        RECT rect{};
        GetWindowRect(transformUnitButton_, &rect);
        TPMPARAMS tpm{sizeof(tpm), rect};
        const UINT selected = fasticc::TrackTogglePopupMenuEx(
            menu, TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_VERTICAL,
            rect.left, rect.top, hwnd_, transformUnitButton_, popupToggleGuard_, &tpm);
        DestroyMenu(menu);
        if (selected != 0u) {
            SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(selected, 0), 0);
        }
    }

    void SetTransformSizeUnit(TransformSizeUnit unit) {
        if (!IsEditorCanvasTransformDraftMode() ||
            editorTransformSubMode_ != fasticc::CropTransformSubMode::FixedSize) return;
        editorTransformUnit_ = unit;
        UpdateCropDimensionsDisplay();
        UpdateEditorTransformControlTexts();
        UpdateToolbarState();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void ShowTransformPresetMenu() {
        if (!transformPresetButton_) return;
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING | (editorTransformPreset_ == TransformPresetKind::A4 ? MF_CHECKED : 0),
            kMenuTransformPresetA4, L"A4 纸张 (210 × 297 mm · 300 DPI)");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (editorTransformPreset_ == TransformPresetKind::P1080 ? MF_CHECKED : 0),
            kMenuTransformPreset1080P, L"1080P 横屏 (1920 × 1080)");
        AppendMenuW(menu, MF_STRING | (editorTransformPreset_ == TransformPresetKind::QHD2K ? MF_CHECKED : 0),
            kMenuTransformPreset2K, L"2K 横屏 (2560 × 1440)");
        AppendMenuW(menu, MF_STRING | (editorTransformPreset_ == TransformPresetKind::UHD4K ? MF_CHECKED : 0),
            kMenuTransformPreset4K, L"4K 横屏 (3840 × 2160)");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (editorTransformPreset_ == TransformPresetKind::P1080Vertical ? MF_CHECKED : 0),
            kMenuTransformPreset1080PVertical, L"1080P 竖屏 (1080 × 1920)");
        AppendMenuW(menu, MF_STRING | (editorTransformPreset_ == TransformPresetKind::QHD2KVertical ? MF_CHECKED : 0),
            kMenuTransformPreset2KVertical, L"2K 竖屏 (1440 × 2560)");
        AppendMenuW(menu, MF_STRING | (editorTransformPreset_ == TransformPresetKind::UHD4KVertical ? MF_CHECKED : 0),
            kMenuTransformPreset4KVertical, L"4K 竖屏 (2160 × 3840)");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (editorTransformPreset_ == TransformPresetKind::Square1080 ? MF_CHECKED : 0),
            kMenuTransformPresetSquare1080, L"1:1 方形 (1080 × 1080)");
        RECT rect{};
        GetWindowRect(transformPresetButton_, &rect);
        TPMPARAMS tpm{sizeof(tpm), rect};
        const UINT selected = fasticc::TrackTogglePopupMenuEx(
            menu, TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_VERTICAL,
            rect.left, rect.top, hwnd_, transformPresetButton_, popupToggleGuard_, &tpm);
        DestroyMenu(menu);
        if (selected != 0u) {
            SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(selected, 0), 0);
        }
    }

    void ApplyTransformPreset(TransformPresetKind preset) {
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::CropTransform) return;
        UINT presetW = 0u;
        UINT presetH = 0u;
        unsigned int presetDpi = EffectiveEditDpi();
        switch (preset) {
            case TransformPresetKind::A4:
                presetDpi = 300u;
                presetW = 2480u;
                presetH = 3508u;
                break;
            case TransformPresetKind::P1080:
                presetW = 1920u;
                presetH = 1080u;
                break;
            case TransformPresetKind::QHD2K:
                presetW = 2560u;
                presetH = 1440u;
                break;
            case TransformPresetKind::UHD4K:
                presetW = 3840u;
                presetH = 2160u;
                break;
            case TransformPresetKind::P1080Vertical:
                presetW = 1080u;
                presetH = 1920u;
                break;
            case TransformPresetKind::QHD2KVertical:
                presetW = 1440u;
                presetH = 2560u;
                break;
            case TransformPresetKind::UHD4KVertical:
                presetW = 2160u;
                presetH = 3840u;
                break;
            case TransformPresetKind::Square1080:
                presetW = 1080u;
                presetH = 1080u;
                break;
            case TransformPresetKind::Custom:
            default:
                return;
        }
        const auto [baseW, baseH] = EditTransformBaseDimensions();
        const double baseRatio = baseH > 0u ? static_cast<double>(baseW) / static_cast<double>(baseH) : 1.0;
        if (!SetValidatedTransformResize(presetW, presetH, presetDpi)) {
            RejectTransformInput(true);
            return;
        }
        const double presetRatio = static_cast<double>(presetW) / static_cast<double>(presetH);
        if (std::fabs(presetRatio - baseRatio) / std::max(presetRatio, baseRatio) > 1.0e-3) {
            editorTransformResizeLocked_ = false;
        }
        editorTransformSubMode_ = fasticc::CropTransformSubMode::FixedSize;
        editorTransformPreset_ = preset;
        UpdateEditorTransformControlTexts();
        PreviewEditorCanvasTransform();
    }

    void SwapTransformOrientation() {
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::CropTransform) return;
        if (!SetValidatedTransformResize(editorTransformResizeHeightPx_, editorTransformResizeWidthPx_, EffectiveEditDpi())) {
            RejectTransformInput(true);
            return;
        }
        // The lock means the original aspect, not a conflicting swapped pair.
        if (CurrentTransformResizeNeedsFitChoice()) editorTransformResizeLocked_ = false;
        editorTransformPreset_ = TransformPresetKind::Custom;
        UpdateEditorTransformControlTexts();
        PreviewEditorCanvasTransform();
    }

    void ToggleTransformResizeLock() {
        editorTransformResizeLocked_ = !editorTransformResizeLocked_;
        if (editorTransformResizeLocked_) {
            const auto [baseW, baseH] = EditTransformBaseDimensions();
            if (baseW > 0u && baseH > 0u && editorTransformResizeWidthPx_ >= 2u) {
                if (!SetValidatedTransformResizeEdge(true, editorTransformResizeWidthPx_)) {
                    editorTransformResizeLocked_ = false;
                    RejectTransformInput(true);
                    return;
                }
                editorTransformPreset_ = TransformPresetKind::Custom;
                UpdateEditorTransformControlTexts();
                PreviewEditorCanvasTransform();
                ShowToast(L"目标比例已锁定");
                return;
            }
        }
        UpdateToolbarState();
        InvalidateRect(hwnd_, nullptr, FALSE);
        ShowToast(editorTransformResizeLocked_
            ? L"目标比例已锁定"
            : L"目标比例已解锁（目标比例与原图不同时可选择补边或裁切）");
    }

    void ReadTransformDpiInput(bool finalize) {
        if (editorTransformUpdatingInputs_ || editorTransformSubMode_ != fasticc::CropTransformSubMode::FixedSize) return;
        double parsed = 0.0;
        UINT newDpi = 0u;
        if (!ParseTransformInputDouble(transformDpiEdit_, parsed) ||
            !fasticc::TryRoundCanvasInput(parsed, 1u, 2400u, newDpi)) {
            RejectTransformInput(finalize);
            return;
        }
        const UINT oldDpi = EffectiveEditDpi();
        if (!finalize && editorTransformUnit_ != TransformSizeUnit::Pixels) return;
        if (newDpi == oldDpi && !editorTransformInstantApplyArmed_) return;
        if (!SetValidatedTransformDpi(newDpi)) {
            RejectTransformInput(finalize);
            return;
        }
        editorTransformPreset_ = TransformPresetKind::Custom;
        UpdateCropDimensionsDisplay();
        if (finalize) {
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform();
        } else {
            RefreshTransformOutputHintInPlace();
            ArmTransformInstantApply();
        }
    }

    void ReadTransformResizeInput(bool widthInput, bool finalize) {
        if (editorTransformUpdatingInputs_) return;
        const HWND edit = widthInput ? transformResizeWidthEdit_ : transformResizeHeightEdit_;
        double parsed = 0.0;
        UINT pixels = 0u;
        const UINT current = widthInput ? editorTransformResizeWidthPx_ : editorTransformResizeHeightPx_;
        wchar_t displayed[64]{};
        GetWindowTextW(edit, displayed, static_cast<int>(std::size(displayed)));
        if (FormatTransformValue(current, editorTransformUnit_, EffectiveEditDpi()) == displayed) {
            if (finalize && editorTransformInstantApplyArmed_) PreviewEditorCanvasTransform();
            return;
        }
        if (!ParseTransformInputDouble(edit, parsed) ||
            !fasticc::TryRoundCanvasInput(TransformUnitToPixels(parsed, editorTransformUnit_, EffectiveEditDpi()),
                2u, 32768u, pixels) || !SetValidatedTransformResizeEdge(widthInput, pixels)) {
            RejectTransformInput(finalize);
            return;
        }
        editorTransformPreset_ = TransformPresetKind::Custom;
        editorTransformUpdatingInputs_ = true;
        const HWND paired = widthInput ? transformResizeHeightEdit_ : transformResizeWidthEdit_;
        const UINT pairedVal = widthInput ? editorTransformResizeHeightPx_ : editorTransformResizeWidthPx_;
        SetControlTextIfChanged(paired, FormatTransformValue(pairedVal, editorTransformUnit_, EffectiveEditDpi()));
        editorTransformUpdatingInputs_ = false;
        if (finalize) {
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform();
        } else {
            SyncTransformLayoutIfNeeded();
            RefreshTransformOutputHintInPlace();
            ArmTransformInstantApply();
        }
    }

    void ReadTransformExpandSizeInput(bool widthInput, bool finalize) {
        if (editorTransformUpdatingInputs_) return;
        const HWND edit = widthInput ? transformExpandWidthEdit_ : transformExpandHeightEdit_;
        double parsed = 0.0;
        UINT pixels = 0u;
        if (!ParseTransformInputDouble(edit, parsed) ||
            !fasticc::TryRoundCanvasInput(TransformUnitToPixels(parsed, editorTransformUnit_, EffectiveEditDpi()),
                1u, 65536u, pixels) || !SetValidatedTransformExpandEdge(widthInput, pixels)) {
            RejectTransformInput(finalize);
            return;
        }
        editorTransformUpdatingInputs_ = true;
        const unsigned int dpi = EffectiveEditDpi();
        if (widthInput) {
            SetControlTextIfChanged(transformExpandLeftEdit_, FormatTransformValue(editorTransformExpandLeftPx_, editorTransformUnit_, dpi));
            SetControlTextIfChanged(transformExpandRightEdit_, FormatTransformValue(editorTransformExpandRightPx_, editorTransformUnit_, dpi));
        } else {
            SetControlTextIfChanged(transformExpandTopEdit_, FormatTransformValue(editorTransformExpandTopPx_, editorTransformUnit_, dpi));
            SetControlTextIfChanged(transformExpandBottomEdit_, FormatTransformValue(editorTransformExpandBottomPx_, editorTransformUnit_, dpi));
        }
        editorTransformUpdatingInputs_ = false;
        if (finalize) {
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform();
        } else {
            RefreshTransformOutputHintInPlace();
            ArmTransformInstantApply();
        }
    }

    void ReadTransformExpandPaddingInput(int edge, bool finalize) {
        if (editorTransformUpdatingInputs_) return;
        HWND edit = nullptr;
        if (edge == 0) edit = transformExpandTopEdit_;
        else if (edge == 1) edit = transformExpandBottomEdit_;
        else if (edge == 2) edit = transformExpandLeftEdit_;
        else if (edge == 3) edit = transformExpandRightEdit_;
        else return;
        double parsed = 0.0;
        UINT pixels = 0u;
        if (!ParseTransformInputDouble(edit, parsed) ||
            !fasticc::TryRoundCanvasInput(TransformUnitToPixels(parsed, editorTransformUnit_, EffectiveEditDpi()),
                0u, 32768u, pixels) || !SetValidatedTransformPadding(edge, pixels)) {
            RejectTransformInput(finalize);
            return;
        }
        editorTransformUpdatingInputs_ = true;
        const auto [baseW, baseH] = EditExpandBaseDimensions();
        const unsigned int dpi = EffectiveEditDpi();
        if (edge >= 2) {
            SetControlTextIfChanged(transformExpandWidthEdit_,
                FormatTransformValue(baseW + editorTransformExpandLeftPx_ + editorTransformExpandRightPx_, editorTransformUnit_, dpi));
        } else {
            SetControlTextIfChanged(transformExpandHeightEdit_,
                FormatTransformValue(baseH + editorTransformExpandTopPx_ + editorTransformExpandBottomPx_, editorTransformUnit_, dpi));
        }
        editorTransformUpdatingInputs_ = false;
        if (finalize) {
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform();
        } else {
            RefreshTransformOutputHintInPlace();
            ArmTransformInstantApply();
        }
    }

    bool NudgeTransformEditControl(UINT cid, int direction, bool fast) {
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::CropTransform) return false;
        if (direction == 0) return false;
        const int sign = direction > 0 ? 1 : -1;
        const int mult = fast ? 5 : 1;
        const unsigned int dpi = EffectiveEditDpi();
        double unitStep = 10.0;
        if (editorTransformUnit_ == TransformSizeUnit::Millimeters) unitStep = 5.0;
        else if (editorTransformUnit_ == TransformSizeUnit::Centimeters) unitStep = 0.5;
        const long stepPx = std::max<long>(1L, std::lround(
            TransformUnitToPixels(unitStep * mult, editorTransformUnit_, dpi))) * sign;

        if (cid == kEditTransformDpi) {
            if (editorTransformSubMode_ != fasticc::CropTransformSubMode::FixedSize) return true;
            UINT nextDpi = 0u;
            if (!fasticc::TryRoundCanvasInput(static_cast<double>(EffectiveEditDpi()) + sign * 10.0 * mult,
                1u, 2400u, nextDpi) ||
                !SetValidatedTransformDpi(nextDpi)) {
                RejectTransformInput(true);
                return true;
            }
            UpdateCropDimensionsDisplay();
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform();
            return true;
        }
        if (cid == kEditTransformResizeWidth || cid == kEditTransformResizeHeight) {
            const bool widthInput = cid == kEditTransformResizeWidth;
            const UINT current = widthInput ? editorTransformResizeWidthPx_ : editorTransformResizeHeightPx_;
            UINT pixels = 0u;
            if (!fasticc::TryRoundCanvasInput(static_cast<double>(current) + stepPx, 2u, 32768u, pixels) ||
                !SetValidatedTransformResizeEdge(widthInput, pixels)) {
                RejectTransformInput(true);
                return true;
            }
            editorTransformPreset_ = TransformPresetKind::Custom;
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform();
            return true;
        }
        if (cid == kEditTransformExpandWidth || cid == kEditTransformExpandHeight) {
            const bool widthInput = cid == kEditTransformExpandWidth;
            const auto [baseW, baseH] = EditExpandBaseDimensions();
            const auto margins = CurrentTransformExpandMargins();
            const double current = widthInput
                ? static_cast<double>(baseW) + margins.left + margins.right
                : static_cast<double>(baseH) + margins.top + margins.bottom;
            UINT pixels = 0u;
            if (!fasticc::TryRoundCanvasInput(current + stepPx, 1u, 65536u, pixels) ||
                !SetValidatedTransformExpandEdge(widthInput, pixels)) {
                RejectTransformInput(true);
                return true;
            }
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform();
            return true;
        }
        int edge = -1;
        UINT current = 0u;
        if (cid == kEditTransformExpandTop) { edge = 0; current = editorTransformExpandTopPx_; }
        else if (cid == kEditTransformExpandBottom) { edge = 1; current = editorTransformExpandBottomPx_; }
        else if (cid == kEditTransformExpandLeft) { edge = 2; current = editorTransformExpandLeftPx_; }
        else if (cid == kEditTransformExpandRight) { edge = 3; current = editorTransformExpandRightPx_; }
        if (edge >= 0) {
            UINT pixels = 0u;
            if (!fasticc::TryRoundCanvasInput(static_cast<double>(current) + stepPx, 0u, 32768u, pixels) ||
                !SetValidatedTransformPadding(edge, pixels)) {
                RejectTransformInput(true);
                return true;
            }
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform();
            return true;
        }
        return false;
    }

    void FlushTransformEditControl(UINT cid, bool applyIfFocused = true) {
        if (!applyIfFocused) return;
        if (cid == kEditCropWidth) ReadCropWidthInput(true);
        else if (cid == kEditCropHeight) ReadCropHeightInput(true);
        else if (cid == kEditTransformDpi) ReadTransformDpiInput(true);
        else if (cid == kEditTransformResizeWidth) ReadTransformResizeInput(true, true);
        else if (cid == kEditTransformResizeHeight) ReadTransformResizeInput(false, true);
        else if (cid == kEditTransformExpandWidth) ReadTransformExpandSizeInput(true, true);
        else if (cid == kEditTransformExpandHeight) ReadTransformExpandSizeInput(false, true);
        else if (cid == kEditTransformExpandTop) ReadTransformExpandPaddingInput(0, true);
        else if (cid == kEditTransformExpandBottom) ReadTransformExpandPaddingInput(1, true);
        else if (cid == kEditTransformExpandLeft) ReadTransformExpandPaddingInput(2, true);
        else if (cid == kEditTransformExpandRight) ReadTransformExpandPaddingInput(3, true);
    }

    bool CanScrubTransformControl(HWND edit, UINT cid) const {
        if (!edit || !IsWindowEnabled(edit)) return false;
        if (cid == kEditCropWidth || cid == kEditCropHeight) {
            return currentImage_ != nullptr &&
                (workspaceMode_ == WorkspaceMode::Crop ||
                 (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform));
        }
        return editWorkspaceRuntime_.Active() &&
            editActiveTool_ == fasticc::EditTool::CropTransform &&
            CurrentOperationGate().CanMutateImage().allowed;
    }

    fasticc::numeric_scrub::NumericScrubStepSpec TransformEditScrubSpec(UINT cid) const noexcept {
        fasticc::numeric_scrub::NumericScrubStepSpec spec{};
        if (cid == kEditTransformDpi) {
            const unsigned int defDpi = editSourceDpi_ >= 1u && editSourceDpi_ <= 2400u ? editSourceDpi_ : 72u;
            spec.minValue = 1.0;
            spec.maxValue = 2400.0;
            spec.defaultValue = static_cast<double>(defDpi);
            spec.normalStep = 1.0;
            spec.normalPixelsPerStepDip = 2.0;
            spec.shiftStep = 10.0;
            spec.shiftPixelsPerStepDip = 10.0;
            spec.ctrlStep = 1.0;
            spec.ctrlPixelsPerStepDip = 10.0;
            return spec;
        }
        const bool useTransformUnit = editWorkspaceRuntime_.Active() &&
            editActiveTool_ == fasticc::EditTool::CropTransform;
        const TransformSizeUnit unit = useTransformUnit && cid != kEditCropWidth && cid != kEditCropHeight
            ? editorTransformUnit_ : TransformSizeUnit::Pixels;
        const unsigned int dpi = EffectiveEditDpi();
        if (unit == TransformSizeUnit::Centimeters) {
            spec.normalStep = 0.1;
            spec.normalPixelsPerStepDip = 3.0;
            spec.shiftStep = 0.5;
            spec.shiftPixelsPerStepDip = 10.0;
            spec.ctrlStep = 0.01;
            spec.ctrlPixelsPerStepDip = 6.0;
        } else if (unit == TransformSizeUnit::Millimeters) {
            spec.normalStep = 1.0;
            spec.normalPixelsPerStepDip = 3.0;
            spec.shiftStep = 10.0;
            spec.shiftPixelsPerStepDip = 12.0;
            spec.ctrlStep = 0.1;
            spec.ctrlPixelsPerStepDip = 6.0;
        } else {
            spec.normalStep = 2.0;
            spec.normalPixelsPerStepDip = 2.0;
            spec.shiftStep = 10.0;
            spec.shiftPixelsPerStepDip = 8.0;
            spec.ctrlStep = 1.0;
            spec.ctrlPixelsPerStepDip = 8.0;
        }

        double minPx = 2.0;
        double maxPx = 32768.0;
        double defPx = 2.0;
        if (cid == kEditCropWidth || cid == kEditCropHeight) {
            const auto logical = CropOverlayLogicalDimensions();
            const UINT imgDim = cid == kEditCropWidth ? logical.width : logical.height;
            maxPx = static_cast<double>(std::max<UINT>(2u, imgDim));
            defPx = maxPx;
        } else if (cid == kEditTransformResizeWidth || cid == kEditTransformResizeHeight) {
            const auto [baseW, baseH] = EditTransformBaseDimensions();
            defPx = static_cast<double>(std::max<UINT>(2u, cid == kEditTransformResizeWidth ? baseW : baseH));
        } else if (cid == kEditTransformExpandWidth || cid == kEditTransformExpandHeight) {
            const auto [baseW, baseH] = EditExpandBaseDimensions();
            const UINT baseEdge = std::max<UINT>(1u, cid == kEditTransformExpandWidth ? baseW : baseH);
            minPx = static_cast<double>(baseEdge);
            maxPx = 65536.0;
            defPx = minPx;
        } else {
            minPx = 0.0;
            maxPx = 32768.0;
            defPx = 0.0;
        }
        spec.minValue = PixelsToTransformUnit(minPx, unit, dpi);
        spec.maxValue = PixelsToTransformUnit(maxPx, unit, dpi);
        spec.defaultValue = PixelsToTransformUnit(defPx, unit, dpi);
        return spec;
    }

    double TransformEditCurrentValue(UINT cid) const noexcept {
        if (cid == kEditTransformDpi) return static_cast<double>(EffectiveEditDpi());
        const bool useTransformUnit = editWorkspaceRuntime_.Active() &&
            editActiveTool_ == fasticc::EditTool::CropTransform;
        const TransformSizeUnit unit = useTransformUnit && cid != kEditCropWidth && cid != kEditCropHeight
            ? editorTransformUnit_ : TransformSizeUnit::Pixels;
        const unsigned int dpi = EffectiveEditDpi();
        double px = 0.0;
        if (cid == kEditCropWidth || cid == kEditCropHeight) {
            const auto dimensions = CropSelectionLogicalDimensions();
            px = cid == kEditCropWidth ? dimensions.width : dimensions.height;
        } else if (cid == kEditTransformResizeWidth) {
            px = static_cast<double>(editorTransformResizeWidthPx_);
        } else if (cid == kEditTransformResizeHeight) {
            px = static_cast<double>(editorTransformResizeHeightPx_);
        } else if (cid == kEditTransformExpandWidth) {
            const auto [baseW, baseH] = EditExpandBaseDimensions();
            px = static_cast<double>(baseW + editorTransformExpandLeftPx_ + editorTransformExpandRightPx_);
        } else if (cid == kEditTransformExpandHeight) {
            const auto [baseW, baseH] = EditExpandBaseDimensions();
            px = static_cast<double>(baseH + editorTransformExpandTopPx_ + editorTransformExpandBottomPx_);
        } else if (cid == kEditTransformExpandTop) {
            px = static_cast<double>(editorTransformExpandTopPx_);
        } else if (cid == kEditTransformExpandBottom) {
            px = static_cast<double>(editorTransformExpandBottomPx_);
        } else if (cid == kEditTransformExpandLeft) {
            px = static_cast<double>(editorTransformExpandLeftPx_);
        } else if (cid == kEditTransformExpandRight) {
            px = static_cast<double>(editorTransformExpandRightPx_);
        }
        return PixelsToTransformUnit(px, unit, dpi);
    }

    void PreviewEditorCanvasTransformLive() {
        PreviewEditorCanvasTransform(true);
    }

    // Geometry only. The input is the last owner-qualified, fully presented frame.
    // Never try to reconstruct pixels lost by a previous Cover or opaque matte.
    struct CanvasScrubProjection {
        UINT width = 0u, height = 0u;
        D2D1_RECT_F source{}; // normalized source rectangle
        D2D1_RECT_F image{};  // logical output coordinates
        D2D1_RECT_F resizeCanvas{};
        bool resizeBackground = false, expandBackground = false;
        std::uint32_t resizeRgb = 0u, expandRgb = 0u;
    };

    std::optional<CanvasScrubProjection> CurrentCanvasScrubProjection() const {
        if (!editorCanvasScrubProjectionActive_ || !IsEditorCanvasTransformDraftMode() ||
            !editorCanvasLogicalView_ || !bitmap_ || !currentImage_ ||
            editorCanvasPresentedImage_.lock() != currentImage_ ||
            editorCanvasPresentedContext_ != editWorkspaceRuntime_.ContextEpoch() ||
            editorCanvasPresentedVersion_ != editWorkspaceRuntime_.Session().StateVersion() ||
            editEffectsHidden_ || editDifferencePreviewActive_ || editorHighlightWarning_ || editorShadowWarning_ ||
            (cmykProof_ && cmykProofVisibleGeneration_ == cmykProof_->generation)) return std::nullopt;
        if (editorCanvasTransformDraft_ &&
            !editWorkspaceRuntime_.Session().IsCanvasTransformDraftCurrent(*editorCanvasTransformDraft_)) return std::nullopt;
        const auto& old = editorCanvasPresentedCrop_;
        const auto& next = editorCanvasTransformDraft_ ? editorCanvasTransformDraft_->crop : CurrentEditSessionState().crop;
        auto baseOnly = [](fasticc::CropTransformState crop) {
            crop.resizeEnabled = crop.expandEnabled = false;
            crop.outputDpi = 0u;
            return crop;
        };
        if (!fasticc::CropStateEqual(baseOnly(old), baseOnly(next))) return std::nullopt;
        const auto [baseW, baseH] = EditTransformBaseDimensions();
        if (!baseW || !baseH) return std::nullopt;
        if (old.HasExpand() && (editorTransformSubMode_ != fasticc::CropTransformSubMode::ExpandMargins ||
            (old.expandBackgroundEnabled && (!next.HasExpand() || !next.expandBackgroundEnabled ||
                old.expandBackgroundRgb != next.expandBackgroundRgb)))) return std::nullopt;
        const UINT oldW = old.HasResize() ? old.resizeWidthPx : baseW;
        const UINT oldH = old.HasResize() ? old.resizeHeightPx : baseH;
        const UINT w = next.HasResize() ? next.resizeWidthPx : baseW;
        const UINT h = next.HasResize() ? next.resizeHeightPx : baseH;
        const bool oldFit = fasticc::CanvasResizeNeedsFitChoice(baseW, baseH, oldW, oldH);
        const bool newFit = fasticc::CanvasResizeNeedsFitChoice(baseW, baseH, w, h);
        const bool sameFittedCanvas = oldFit && newFit && old.resizeFitMode == next.resizeFitMode &&
            old.resizeBackgroundEnabled == next.resizeBackgroundEnabled &&
            (!old.resizeBackgroundEnabled || old.resizeBackgroundRgb == next.resizeBackgroundRgb) &&
            !fasticc::CanvasResizeNeedsFitChoice(oldW, oldH, w, h);
        const bool reusableContain = oldFit && old.resizeFitMode == fasticc::CanvasResizeFitMode::Contain &&
            (!old.resizeBackgroundEnabled || (newFit && next.resizeFitMode == fasticc::CanvasResizeFitMode::Contain &&
                next.resizeBackgroundEnabled && old.resizeBackgroundRgb == next.resizeBackgroundRgb));
        if (oldFit && !sameFittedCanvas && !reusableContain) return std::nullopt;
        // The old frame's logical dimensions must agree with the witness.
        const UINT frameW = currentImage_->outputWidth ? currentImage_->outputWidth :
            (currentImage_->sourceWidth ? currentImage_->sourceWidth : currentImage_->width);
        const UINT frameH = currentImage_->outputHeight ? currentImage_->outputHeight :
            (currentImage_->sourceHeight ? currentImage_->sourceHeight : currentImage_->height);
        const UINT oldLeft = old.HasExpand() ? old.expandLeftPx : 0u;
        const UINT oldTop = old.HasExpand() ? old.expandTopPx : 0u;
        if (frameW != oldW + oldLeft + (old.HasExpand() ? old.expandRightPx : 0u) ||
            frameH != oldH + oldTop + (old.HasExpand() ? old.expandBottomPx : 0u)) return std::nullopt;
        CanvasScrubProjection p;
        const UINT left = next.HasExpand() ? next.expandLeftPx : 0u;
        const UINT top = next.HasExpand() ? next.expandTopPx : 0u;
        p.width = w + left + (next.HasExpand() ? next.expandRightPx : 0u);
        p.height = h + top + (next.HasExpand() ? next.expandBottomPx : 0u);
        p.source = D2D1::RectF(static_cast<float>(oldLeft) / frameW, static_cast<float>(oldTop) / frameH,
            static_cast<float>(oldLeft + oldW) / frameW, static_cast<float>(oldTop + oldH) / frameH);
        p.resizeCanvas = p.image = D2D1::RectF(static_cast<float>(left), static_cast<float>(top),
            static_cast<float>(left + w), static_cast<float>(top + h));
        p.expandBackground = next.HasExpand() && next.expandBackgroundEnabled;
        p.expandRgb = next.expandBackgroundRgb;
        if (reusableContain && !sameFittedCanvas) {
            const auto fit = fasticc::annotation_projection::ContainSize({baseW, baseH}, {oldW, oldH},
                {currentImage_->width, currentImage_->height});
            const UINT x = (currentImage_->width - fit.w) / 2u, y = (currentImage_->height - fit.h) / 2u;
            p.source = D2D1::RectF(static_cast<float>(x) / currentImage_->width,
                static_cast<float>(y) / currentImage_->height,
                static_cast<float>(x + fit.w) / currentImage_->width,
                static_cast<float>(y + fit.h) / currentImage_->height);
        }
        if (newFit && !sameFittedCanvas) {
            if (next.resizeFitMode == fasticc::CanvasResizeFitMode::Contain) {
                const auto fitted = fasticc::annotation_projection::ContainSize({baseW, baseH}, {w, h}, {w, h});
                const UINT x = left + (w - fitted.w) / 2u, y = top + (h - fitted.h) / 2u;
                p.image = D2D1::RectF(static_cast<float>(x), static_cast<float>(y),
                    static_cast<float>(x + fitted.w), static_cast<float>(y + fitted.h));
                p.resizeBackground = next.resizeBackgroundEnabled;
                p.resizeRgb = next.resizeBackgroundRgb;
            } else {
                // Crop the reusable image region, not its surrounding letterbox.
                const auto src = p.source;
                const auto box = fasticc::annotation_projection::CoverBox({baseW, baseH}, {w, h}, {baseW, baseH});
                p.source = D2D1::RectF(src.left + (src.right - src.left) * box.l / baseW,
                    src.top + (src.bottom - src.top) * box.t / baseH,
                    src.left + (src.right - src.left) * box.r / baseW,
                    src.top + (src.bottom - src.top) * box.b / baseH);
            }
        }
        return p;
    }

    void RecordCanvasPresentedFrame(const fasticc::EditSessionState& snapshot,
        const fasticc::EditSessionRenderOptions& options) {
        editorCanvasScrubProjectionActive_ = false;
        editorCanvasPresentedImage_.reset();
        if (!IsEditorCanvasTransformDraftMode() || !options.applyCropTransform || !currentImage_) return;
        editorCanvasPresentedImage_ = currentImage_;
        editorCanvasPresentedCrop_ = snapshot.crop;
        editorCanvasPresentedContext_ = editWorkspaceRuntime_.ContextEpoch();
        editorCanvasPresentedVersion_ = editWorkspaceRuntime_.Session().StateVersion();
    }

    void BeginTransformEditScrub(UINT cid) {
        CancelTransformInstantApply();
        if (cid == kEditCropWidth || cid == kEditCropHeight) {
            if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform &&
                editorTransformPreviewActive_) {
                editorTransformPreviewActive_ = false;
                RefreshEditSessionPreview();
                RestoreEditorCropOverlayFromState();
            }
            cropScrubStartRect_ = cropRectImage_;
            cropScrubStartHasSelection_ = cropHasSelection_;
            return;
        }
        if (!editWorkspaceRuntime_.Active()) return;
        editorTransformScrubStartDpi_ = EffectiveEditDpi();
        editorTransformScrubStartResizeW_ = editorTransformResizeWidthPx_;
        editorTransformScrubStartResizeH_ = editorTransformResizeHeightPx_;
        editorTransformScrubStartExpandLeft_ = editorTransformExpandLeftPx_;
        editorTransformScrubStartExpandTop_ = editorTransformExpandTopPx_;
        editorTransformScrubStartExpandRight_ = editorTransformExpandRightPx_;
        editorTransformScrubStartExpandBottom_ = editorTransformExpandBottomPx_;
        editorTransformScrubStartPreset_ = editorTransformPreset_;
    }

    void UpdateTransformEditScrub(HWND edit, UINT cid, double value) {
        if (cid == kEditCropWidth || cid == kEditCropHeight) {
            if (!currentImage_) return;
            const bool widthInput = cid == kEditCropWidth;
            const auto logical = CropOverlayLogicalDimensions();
            const UINT maxPx = widthInput ? logical.width : logical.height;
            UINT pixels = 0u;
            if (!fasticc::TryRoundCanvasInput(value, 2u, maxPx, pixels)) return;
            ApplyCropDimensionInput(widthInput, pixels, true);
            if (edit) RedrawWindow(edit, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
            return;
        }
        const UINT dpi = EffectiveEditDpi();
        UINT pixels = 0u;
        if (cid == kEditTransformDpi) {
            if (editorTransformSubMode_ != fasticc::CropTransformSubMode::FixedSize ||
                !fasticc::TryRoundCanvasInput(value, 1u, 2400u, pixels) ||
                !SetValidatedTransformDpi(pixels, editorTransformScrubStartResizeW_,
                    editorTransformScrubStartResizeH_, editorTransformScrubStartDpi_)) return;
            editorTransformPreset_ = TransformPresetKind::Custom;
            UpdateCropDimensionsDisplay();
        } else if (cid == kEditTransformResizeWidth || cid == kEditTransformResizeHeight) {
            if (!fasticc::TryRoundCanvasInput(TransformUnitToPixels(value, editorTransformUnit_, dpi),
                2u, 32768u, pixels) || !SetValidatedTransformResizeEdge(cid == kEditTransformResizeWidth, pixels)) return;
            editorTransformPreset_ = TransformPresetKind::Custom;
        } else if (cid == kEditTransformExpandWidth || cid == kEditTransformExpandHeight) {
            if (!fasticc::TryRoundCanvasInput(TransformUnitToPixels(value, editorTransformUnit_, dpi),
                1u, 65536u, pixels) || !SetValidatedTransformExpandEdge(cid == kEditTransformExpandWidth, pixels)) return;
        } else {
            const int edge = cid == kEditTransformExpandTop ? 0 : cid == kEditTransformExpandBottom ? 1 :
                cid == kEditTransformExpandLeft ? 2 : cid == kEditTransformExpandRight ? 3 : -1;
            if (!fasticc::TryRoundCanvasInput(TransformUnitToPixels(value, editorTransformUnit_, dpi),
                0u, 32768u, pixels) || !SetValidatedTransformPadding(edge, pixels)) return;
        }
        UpdateEditorTransformControlTexts();
        SyncTransformLayoutIfNeeded();
        // Stage through the existing Session authority, but do not submit pixel
        // work for a gesture sample if the retained frame can project it safely.
        if (StageEditorCanvasTransform()) {
            if (editorCanvasTransformDraft_) FreezeCanvasTransformFit();
            editorCanvasScrubProjectionActive_ = true;
            if (CurrentCanvasScrubProjection()) {
                CancelTransformInstantApply();
                if (pendingRestorePreviewToken_.generation != 0u) {
                    editWorkspaceRuntime_.CancelRestoreRequest();
                    pendingRestorePreviewToken_ = {};
                }
                editorTransformPreviewActive_ = true;
                InvalidateImageViewport();
            } else {
                editorCanvasScrubProjectionActive_ = false;
                ArmTransformInstantApply(33u);
            }
        } else editorCanvasScrubProjectionActive_ = false;
        RefreshTransformOutputHintInPlace();
        if (edit) InvalidateRect(edit,nullptr,FALSE);
    }

    void EndTransformEditScrub(UINT cid, bool commit, bool changed) {
        if (cid == kEditCropWidth || cid == kEditCropHeight) {
            if (!commit && changed) {
                cropRectImage_ = cropScrubStartRect_;
                cropHasSelection_ = cropScrubStartHasSelection_;
                UpdateCropDimensionsDisplay();
                InvalidateImageViewport();
            }
            return;
        }
        if (!editWorkspaceRuntime_.Active()) return;
        if (!changed) {
            if (editorCanvasTransformDraft_) PreviewEditorCanvasTransform(true);
            return;
        }
        if (!commit) {
            editorCanvasScrubProjectionActive_ = false;
            editorTransformDpi_ = editorTransformScrubStartDpi_;
            editorTransformResizeWidthPx_ = editorTransformScrubStartResizeW_;
            editorTransformResizeHeightPx_ = editorTransformScrubStartResizeH_;
            editorTransformExpandLeftPx_ = editorTransformScrubStartExpandLeft_;
            editorTransformExpandTopPx_ = editorTransformScrubStartExpandTop_;
            editorTransformExpandRightPx_ = editorTransformScrubStartExpandRight_;
            editorTransformExpandBottomPx_ = editorTransformScrubStartExpandBottom_;
            editorTransformPreset_ = editorTransformScrubStartPreset_;
            UpdateCropDimensionsDisplay();
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform(true);
            return;
        }
        PreviewEditorCanvasTransform();
    }

    void ResetTransformEditControl(UINT cid) {
        CancelTransformInstantApply();
        if (cid == kEditCropWidth || cid == kEditCropHeight) {
            if (!currentImage_) return;
            if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform &&
                editorTransformPreviewActive_) {
                editorTransformPreviewActive_ = false;
                RefreshEditSessionPreview();
                RestoreEditorCropOverlayFromState();
            }
            const bool widthInput = cid == kEditCropWidth;
            const auto logical = CropOverlayLogicalDimensions();
            const UINT fullDim = widthInput ? logical.width : logical.height;
            ApplyCropDimensionInput(widthInput, fullDim, true);
            return;
        }
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::CropTransform) return;
        if (cid == kEditTransformDpi) {
            const unsigned int defDpi = editSourceDpi_ >= 1u && editSourceDpi_ <= 2400u ? editSourceDpi_ : 72u;
            if (!SetValidatedTransformDpi(defDpi)) {
                RejectTransformInput(true);
                return;
            }
            editorTransformPreset_ = TransformPresetKind::Custom;
            UpdateCropDimensionsDisplay();
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform();
        } else if (cid == kEditTransformResizeWidth || cid == kEditTransformResizeHeight) {
            const auto [baseW, baseH] = EditTransformBaseDimensions();
            const bool widthInput = cid == kEditTransformResizeWidth;
            const UINT width = widthInput || editorTransformResizeLocked_ ? baseW : editorTransformResizeWidthPx_;
            const UINT height = !widthInput || editorTransformResizeLocked_ ? baseH : editorTransformResizeHeightPx_;
            if (!SetValidatedTransformResize(width, height, EffectiveEditDpi())) {
                RejectTransformInput(true);
                return;
            }
            editorTransformPreset_ = TransformPresetKind::Custom;
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform();
        } else if (cid == kEditTransformExpandWidth) {
            editorTransformExpandLeftPx_ = 0u;
            editorTransformExpandRightPx_ = 0u;
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform();
        } else if (cid == kEditTransformExpandHeight) {
            editorTransformExpandTopPx_ = 0u;
            editorTransformExpandBottomPx_ = 0u;
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform();
        } else {
            if (cid == kEditTransformExpandTop) editorTransformExpandTopPx_ = 0u;
            else if (cid == kEditTransformExpandBottom) editorTransformExpandBottomPx_ = 0u;
            else if (cid == kEditTransformExpandLeft) editorTransformExpandLeftPx_ = 0u;
            else if (cid == kEditTransformExpandRight) editorTransformExpandRightPx_ = 0u;
            UpdateEditorTransformControlTexts();
            PreviewEditorCanvasTransform();
        }
    }

    void AttachTransformNumericScrub(HWND edit, UINT cid) {
        if (!edit) return;
        fasticc::numeric_scrub::NumericScrubCallbacks cb;
        cb.unfocusTarget = hwnd_;
        cb.forwardWheelToParent = true;
        cb.canInteract = [this, edit, cid] { return CanScrubTransformControl(edit, cid); };
        cb.getSpec = [this, cid] { return TransformEditScrubSpec(cid); };
        cb.getValue = [this, cid] { return TransformEditCurrentValue(cid); };
        cb.onBeginScrub = [this, cid] { BeginTransformEditScrub(cid); };
        cb.onScrubValue = [this, edit, cid](double val, fasticc::numeric_scrub::ScrubModifier) {
            UpdateTransformEditScrub(edit, cid, val);
        };
        cb.onEnterInsertEdit = [this, cid](HWND editControl) {
            if (QuickResizeInspectorVisible() && editControl &&
                (cid == kEditTransformResizeWidth || cid == kEditTransformResizeHeight)) {
                // NumericScrub owns the first click and places the caret after
                // its default point selection; Quick S replaces that with all.
                SendMessageW(editControl, EM_SETSEL, 0, -1);
            }
        };
        cb.onEndScrub = [this, cid](bool commit, bool changed, double) {
            EndTransformEditScrub(cid, commit, changed);
        };
        cb.onReset = [this, cid] { ResetTransformEditControl(cid); };
        fasticc::numeric_scrub::AttachNumericScrubEdit(edit, std::move(cb));
    }

    void ApplyTransformSolidBackground(bool enabled, std::uint32_t rgb) {
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::CropTransform) return;
        if (editorTransformSubMode_ == fasticc::CropTransformSubMode::FixedSize) {
            editorTransformResizeBgEnabled_ = enabled;
            if (enabled) editorTransformResizeBgRgb_ = rgb;
        } else {
            editorTransformSubMode_ = fasticc::CropTransformSubMode::ExpandMargins;
            editorTransformExpandBgEnabled_ = enabled;
            if (enabled) editorTransformExpandBgRgb_ = rgb;
        }
        PreviewEditorCanvasTransform();
    }

    void OpenTransformExpandBgColorPicker() {
        if (!transformExpandBgColorButton_ || !editWorkspaceRuntime_.Active()) return;
        if (popupToggleGuard_.ConsumePendingSuppress(transformExpandBgColorButton_)) return;
        const bool isFixedSize = editorTransformSubMode_ == fasticc::CropTransformSubMode::FixedSize;
        if (!isFixedSize) editorTransformSubMode_ = fasticc::CropTransformSubMode::ExpandMargins;
        RECT buttonRect{};
        GetWindowRect(transformExpandBgColorButton_, &buttonRect);
        const POINT anchor{buttonRect.left, buttonRect.bottom};
        const std::uint32_t previousRgb = isFixedSize ? editorTransformResizeBgRgb_ : editorTransformExpandBgRgb_;
        const bool previousEnabled = isFixedSize ? editorTransformResizeBgEnabled_ : editorTransformExpandBgEnabled_;
        std::uint32_t chosenRgb = previousRgb;
        const bool applied = fasticc::ShowHslColorPicker(
            hwnd_, instance_, anchor, previousRgb, &chosenRgb,
            [this, isFixedSize](std::uint32_t previewRgb) {
                if (isFixedSize) {
                    editorTransformResizeBgEnabled_ = true;
                    editorTransformResizeBgRgb_ = previewRgb;
                } else {
                    editorTransformExpandBgEnabled_ = true;
                    editorTransformExpandBgRgb_ = previewRgb;
                }
                if (transformExpandBgColorButton_) InvalidateRect(transformExpandBgColorButton_, nullptr, FALSE);
            },
            transformExpandBgColorButton_);
        popupToggleGuard_.OnModalPopupDismissed(transformExpandBgColorButton_, applied);
        if (applied) {
            ApplyTransformSolidBackground(true, chosenRgb);
        } else {
            if (isFixedSize) {
                editorTransformResizeBgEnabled_ = previousEnabled;
                editorTransformResizeBgRgb_ = previousRgb;
            } else {
                editorTransformExpandBgEnabled_ = previousEnabled;
                editorTransformExpandBgRgb_ = previousRgb;
            }
            if (transformExpandBgColorButton_) InvalidateRect(transformExpandBgColorButton_, nullptr, FALSE);
            UpdateToolbarState();
        }
    }

    fasticc::RecipeDimensions CropOverlayLogicalDimensions() const noexcept {
        if (!currentImage_) return {};
        if (currentImage_->outputWidth && currentImage_->outputHeight)
            return {currentImage_->outputWidth, currentImage_->outputHeight};
        const auto source = SourceDimensionsForImage(*currentImage_);
        return {source.first, source.second};
    }

    fasticc::CropTransformState EditorCropOverlayProposal() const noexcept {
        auto next = EditorCropOrientation();
        if (!cropHasSelection_ || !currentImage_ || !currentImage_->width || !currentImage_->height) return next;
        const auto selected = NormalizeRect(cropRectImage_);
        next.enabled = true;
        next.left = std::clamp(selected.left / currentImage_->width, 0.0f, 1.0f);
        next.top = std::clamp(selected.top / currentImage_->height, 0.0f, 1.0f);
        next.right = std::clamp(selected.right / currentImage_->width, 0.0f, 1.0f);
        next.bottom = std::clamp(selected.bottom / currentImage_->height, 0.0f, 1.0f);
        next.rotationDegrees = cropRotationDegrees_;
        next.scale = 1.0;
        ApplyFlipToNormalizedCrop(next.left, next.top, next.right, next.bottom, next.rotationDegrees,
            next.flipHorizontal, next.flipVertical);
        return next;
    }

    fasticc::RecipeDimensions CropSelectionLogicalDimensions() const noexcept {
        const auto logical = CropOverlayLogicalDimensions();
        if (!cropHasSelection_ || !currentImage_ || !currentImage_->width || !currentImage_->height) return logical;
        fasticc::EditOperation op;
        op.kind = fasticc::EditOperationKind::Crop;
        if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform) {
            const auto crop = EditorCropOverlayProposal();
            op.left = crop.left; op.top = crop.top; op.right = crop.right; op.bottom = crop.bottom;
            op.cropRotationDegrees = crop.rotationDegrees;
        } else {
            const auto selected = NormalizeRect(cropRectImage_);
            op.left = selected.left / currentImage_->width;
            op.top = selected.top / currentImage_->height;
            op.right = selected.right / currentImage_->width;
            op.bottom = selected.bottom / currentImage_->height;
            op.cropRotationDegrees = cropRotationDegrees_;
        }
        fasticc::EditRecipe recipe;
        recipe.Append(op);
        return fasticc::ResolveEditRecipeDimensions(logical.width, logical.height, recipe);
    }

    void UpdateCropDimensionsDisplay() {
        if (cropUpdatingDimensionsInput_) return;
        if (!cropPixelWidthEdit_ || !cropPixelHeightEdit_) return;
        cropUpdatingDimensionsInput_ = true;
        if (currentImage_) {
            const auto dimensions = CropSelectionLogicalDimensions();
            SetControlTextIfChanged(cropPixelWidthEdit_, std::to_wstring(dimensions.width));
            SetControlTextIfChanged(cropPixelHeightEdit_, std::to_wstring(dimensions.height));
        } else {
            SetControlTextIfChanged(cropPixelWidthEdit_, L"");
            SetControlTextIfChanged(cropPixelHeightEdit_, L"");
        }
        cropUpdatingDimensionsInput_ = false;
    }

    void ShowCropAspectMenu() {
        if (!cropAspectButton_) return;
        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::Free) ? MF_CHECKED : 0), kButtonCropAspectFree, L"自由比例");
        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::Original) ? MF_CHECKED : 0), kButtonCropAspectOriginal, L"原图比例");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::Square) ? MF_CHECKED : 0), kButtonCropAspectSquare, L"1:1 (正方形)");
        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::FourThree) ? MF_CHECKED : 0), kButtonCropAspectFourThree, L"4:3 (横向)");
        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::ThreeTwo) ? MF_CHECKED : 0), kButtonCropAspectThreeTwo, L"3:2 (标准单反)");
        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::SixteenNine) ? MF_CHECKED : 0), kButtonCropAspectSixteenNine, L"16:9 (宽屏)");
        AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::ThreeFour) ? MF_CHECKED : 0), kButtonCropAspectThreeFour, L"3:4 (竖向)");
        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::FourFive) ? MF_CHECKED : 0), kButtonCropAspectFourFive, L"4:5 (人像)");
        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::TwoThree) ? MF_CHECKED : 0), kButtonCropAspectTwoThree, L"2:3 (竖向单反)");
        AppendMenuW(menu, MF_STRING | (CropAspectPresetIsSelected(CropAspectPreset::NineSixteen) ? MF_CHECKED : 0), kButtonCropAspectNineSixteen, L"9:16 (手机全屏)");

        RECT rect{};
        GetWindowRect(cropAspectButton_, &rect);
        TPMPARAMS tpm{};
        tpm.cbSize = sizeof(tpm);
        tpm.rcExclude = rect;
        const UINT selected = fasticc::TrackTogglePopupMenuEx(
            menu, TPM_LEFTALIGN | TPM_BOTTOMALIGN | TPM_VERTICAL,
            rect.left, rect.top, hwnd_, cropAspectButton_, popupToggleGuard_, &tpm);
        DestroyMenu(menu);
        if (selected != 0u) {
            SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(selected, 0), 0);
        }
    }

    void ToggleCropAspectLock() {
        if (!CropAspectIsLocked()) {
            if (!currentImage_) return;
            if (!cropHasSelection_) {
                cropAspectSelection_ = CropAspectPreset::Original;
                ResetCropRectForAspect(ActiveCropAspect());
            } else {
                const D2D1_RECT_F rect = NormalizeRect(cropRectImage_);
                const float width = rect.right - rect.left;
                const float height = rect.bottom - rect.top;
                const double ratio = height > 0.0f ? static_cast<double>(width) / height : 0.0;
                if (std::isfinite(ratio) && ratio > 0.0) {
                    cropAspectSelection_ = CropAspectLockedCurrentRatio{ratio};
                } else {
                    cropAspectSelection_ = CropAspectPreset::Original;
                    ResetCropRectForAspect(ActiveCropAspect());
                }
            }
        } else {
            cropAspectSelection_ = CropAspectPreset::Free;
        }
        UpdateToolbarState();
        InvalidateImageViewport();
        ShowToast(CropAspectIsLocked() ? L"宽高比已锁定" : L"宽高比已解锁");
    }

    void ApplyCropDimensionInput(bool widthInput, UINT targetDimension, bool finalize) {
        const auto logical = CropOverlayLogicalDimensions();
        if (!currentImage_ || logical.width < 2u || logical.height < 2u ||
            !currentImage_->width || !currentImage_->height || targetDimension < 2u) return;
        const auto before = CropSelectionLogicalDimensions();
        if (cropHasSelection_ && targetDimension == (widthInput ? before.width : before.height)) {
            if (finalize) UpdateCropDimensionsDisplay();
            return;
        }
        const double frameW = currentImage_->width, frameH = currentImage_->height;
        const auto rect = cropHasSelection_ ? NormalizeRect(cropRectImage_)
            : D2D1::RectF(0.0f, 0.0f, static_cast<float>(frameW), static_cast<float>(frameH));
        double w = widthInput ? targetDimension : std::max(2u, before.width);
        double h = widthInput ? std::max(2u, before.height) : targetDimension;
        if (CropAspectIsLocked()) {
            // ActiveCropAspect is expressed in overlay coordinates. Convert
            // its ratio to logical pixels before solving the constrained pair.
            double aspect = ActiveCropAspect() * logical.width * frameH / (logical.height * frameW);
            if (!(aspect > 0.0) || !std::isfinite(aspect)) aspect = w / h;
            if (widthInput) h = w / aspect; else w = h * aspect;
            const double fit = std::min({1.0, logical.width / w, logical.height / h});
            w *= fit; h *= fit;
        }
        const UINT targetW = static_cast<UINT>(std::clamp(std::round(w), 2.0, static_cast<double>(logical.width)));
        const UINT targetH = static_cast<UINT>(std::clamp(std::round(h), 2.0, static_cast<double>(logical.height)));
        const auto axis = [](double center, UINT extent, UINT wanted, double frame) {
            const double start = std::clamp(std::round(center * extent - wanted * 0.5),
                0.0, static_cast<double>(extent - wanted));
            const double end = start + wanted;
            // Interior quarter-pixel positions keep normalized float and
            // mirrored-coordinate roundoff from adding an extra output pixel.
            // At image edges retain exact full-image boundaries.
            const double left = start == 0.0 ? 0.0 : start + 0.25;
            const double right = end == extent ? end : end - 0.25;
            return std::pair<float, float>{static_cast<float>(left * frame / extent),
                static_cast<float>(right * frame / extent)};
        };
        const auto x = axis((rect.left + rect.right) * 0.5 / frameW, logical.width, targetW, frameW);
        const auto y = axis((rect.top + rect.bottom) * 0.5 / frameH, logical.height, targetH, frameH);
        const auto candidate = D2D1::RectF(x.first, y.first, x.second, y.second);
        if (!CropRotationFitsImage(cropRotationDegrees_, candidate)) {
            if (finalize) {
                UpdateCropDimensionsDisplay();
                ShowToast(L"裁剪区域超出旋转后的图像范围，已保留原参数", fasticc::UiToastKind::WarningOrError);
            }
            return;
        }
        cropRectImage_ = candidate;
        cropHasSelection_ = true;
        if (finalize) UpdateCropDimensionsDisplay();
        else {
            const auto dimensions = CropSelectionLogicalDimensions();
            const HWND paired = widthInput ? cropPixelHeightEdit_ : cropPixelWidthEdit_;
            cropUpdatingDimensionsInput_ = true;
            SetControlTextIfChanged(paired, std::to_wstring(widthInput ? dimensions.height : dimensions.width));
            cropUpdatingDimensionsInput_ = false;
        }
        InvalidateImageViewport();
    }

    void ReadCropDimensionInput(bool widthInput, bool finalize) {
        const HWND edit = widthInput ? cropPixelWidthEdit_ : cropPixelHeightEdit_;
        if (cropUpdatingDimensionsInput_ || !currentImage_ || !edit || !CropOverlayInteractive()) return;
        double parsed = 0.0;
        const auto logical = CropOverlayLogicalDimensions();
        const UINT maximum = widthInput ? logical.width : logical.height;
        UINT pixels = 0u;
        if (!ParseTransformInputDouble(edit, parsed) ||
            !fasticc::TryRoundCanvasInput(parsed, 2u, maximum, pixels)) {
            if (finalize) {
                UpdateCropDimensionsDisplay();
                ShowToast(L"裁剪尺寸超出有效范围，已保留上次有效参数", fasticc::UiToastKind::WarningOrError);
            }
            return;
        }
        ApplyCropDimensionInput(widthInput, pixels, finalize);
    }

    void ReadCropWidthInput(bool finalize) { ReadCropDimensionInput(true, finalize); }

    void ReadCropHeightInput(bool finalize) {
        ReadCropDimensionInput(false, finalize);
    }



    static const wchar_t* EditorParameterLabel(EditorParameterKind kind, bool history = false) noexcept {
        switch (kind) {
            case EditorParameterKind::AutoStrength: return history ? L"自动优化强度" : L"强度";
            case EditorParameterKind::AutoLuminance: return history ? L"自动优化明暗" : L"明暗";
            case EditorParameterKind::AutoColor: return history ? L"自动优化颜色" : L"颜色";
            case EditorParameterKind::Exposure: return L"曝光";
            case EditorParameterKind::Contrast: return L"对比";
            case EditorParameterKind::Highlights: return L"高光";
            case EditorParameterKind::Shadows: return L"阴影";
            case EditorParameterKind::Temperature: return L"色温";
            case EditorParameterKind::Tint: return L"色调";
            case EditorParameterKind::Vibrance: return L"自然饱和";
            case EditorParameterKind::Saturation: return L"饱和";
            case EditorParameterKind::Hue: return L"色相";
            case EditorParameterKind::HslSaturation: return history ? L"HSL 纯度" : L"纯度";
            case EditorParameterKind::Lightness: return L"明度";
            case EditorParameterKind::Texture: return L"纹理";
            case EditorParameterKind::Clarity: return L"清晰度";
            case EditorParameterKind::Dehaze: return L"去薄雾";
            case EditorParameterKind::Vignette: return L"晕影";
            case EditorParameterKind::Grain: return L"颗粒";
            case EditorParameterKind::GrainSize: return L"颗粒大小";
            case EditorParameterKind::None: return L"";
        }
        return L"";
    }

    std::wstring EditorParameterHistoryLabel(EditorParameterKind kind, bool reset = false) const {
        if (kind == EditorParameterKind::None) return {};
        std::wstring label = reset ? L"重置" : L"";
        label += EditorParameterLabel(kind, true);
        label += L" " + EditorParameterValueText(kind);
        return label;
    }

    static float EditorClampParameter(EditorParameterKind kind, float value) noexcept {
        switch (kind) {
            case EditorParameterKind::GrainSize:
                return std::clamp(value, fasticc::kGrainSizeMinimum, fasticc::kGrainSizeMaximum);
            case EditorParameterKind::AutoStrength:
            case EditorParameterKind::AutoLuminance:
            case EditorParameterKind::AutoColor:
                return std::clamp(value, 0.0f, 100.0f);
            case EditorParameterKind::Exposure:
                return std::clamp(value, -5.0f, 5.0f);
            case EditorParameterKind::Hue:
                return std::clamp(value, -180.0f, 180.0f);
            case EditorParameterKind::Grain:
                return std::clamp(value, 0.0f, 100.0f);
            case EditorParameterKind::Contrast:
            case EditorParameterKind::Highlights:
            case EditorParameterKind::Shadows:
            case EditorParameterKind::Temperature:
            case EditorParameterKind::Tint:
            case EditorParameterKind::Vibrance:
            case EditorParameterKind::Saturation:
            case EditorParameterKind::HslSaturation:
            case EditorParameterKind::Lightness:
            case EditorParameterKind::Texture:
            case EditorParameterKind::Clarity:
            case EditorParameterKind::Dehaze:
            case EditorParameterKind::Vignette:
                return std::clamp(value, -100.0f, 100.0f);
            case EditorParameterKind::None:
            default:
                return value;
        }
    }

    EditorParameterKind EditorParameterForControl(HWND control) const noexcept {
        if (!editWorkspaceRuntime_.Active() || !control) return EditorParameterKind::None;
        if (control == editorAutoStrengthButton_) return EditorParameterKind::AutoStrength;
        if (control == editorAutoLuminanceButton_) return EditorParameterKind::AutoLuminance;
        if (control == editorAutoColorButton_) return EditorParameterKind::AutoColor;
        if (control == editorColorExposureButton_) return EditorParameterKind::Exposure;
        if (control == editorColorContrastButton_) return EditorParameterKind::Contrast;
        if (control == editorColorHighlightsButton_) return EditorParameterKind::Highlights;
        if (control == editorColorShadowsButton_) return EditorParameterKind::Shadows;
        if (control == editorColorTemperatureButton_) return EditorParameterKind::Temperature;
        if (control == editorColorTintButton_) return EditorParameterKind::Tint;
        if (control == editorColorVibranceButton_) return EditorParameterKind::Vibrance;
        if (control == editorColorSaturationButton_) return EditorParameterKind::Saturation;
        if (control == editorColorHueButton_) return EditorParameterKind::Hue;
        if (control == editorColorHslSaturationButton_) return EditorParameterKind::HslSaturation;
        if (control == editorColorLightnessButton_) return EditorParameterKind::Lightness;
        if (control == editorEffectsTextureButton_) return EditorParameterKind::Texture;
        if (control == editorEffectsClarityButton_) return EditorParameterKind::Clarity;
        if (control == editorEffectsDehazeButton_) return EditorParameterKind::Dehaze;
        if (control == editorEffectsVignetteButton_) return EditorParameterKind::Vignette;
        if (control == editorEffectsGrainButton_) return EditorParameterKind::Grain;
        if (control == editorEffectsGrainSizeButton_) return EditorParameterKind::GrainSize;
        return EditorParameterKind::None;
    }

    float EditorParameterValue(EditorParameterKind kind) const noexcept {
        const auto& state = CurrentEditSessionState();
        switch (kind) {
            case EditorParameterKind::AutoStrength: return state.autoOptimize.strength * 100.0f;
            case EditorParameterKind::AutoLuminance: return state.autoOptimize.luminanceStrength * 100.0f;
            case EditorParameterKind::AutoColor: return state.autoOptimize.colorStrength * 100.0f;
            case EditorParameterKind::Exposure: return state.color.exposureEv;
            case EditorParameterKind::Contrast: return state.color.contrast;
            case EditorParameterKind::Highlights: return state.color.highlights;
            case EditorParameterKind::Shadows: return state.color.shadows;
            case EditorParameterKind::Temperature: return state.color.temperature;
            case EditorParameterKind::Tint: return state.color.tint;
            case EditorParameterKind::Vibrance: return state.color.vibrance;
            case EditorParameterKind::Saturation: return state.color.saturation;
            case EditorParameterKind::Hue: return state.color.hslHueDegrees;
            case EditorParameterKind::HslSaturation: return state.color.hslSaturation;
            case EditorParameterKind::Lightness: return state.color.hslLightness;
            case EditorParameterKind::Texture: return state.color.texture;
            case EditorParameterKind::Clarity: return state.color.clarity;
            case EditorParameterKind::Dehaze: return state.color.dehaze;
            case EditorParameterKind::Vignette: return state.color.vignette;
            case EditorParameterKind::Grain: return state.color.grain;
            case EditorParameterKind::GrainSize: return state.color.grainSize;
            case EditorParameterKind::None:
            default: return 0.0f;
        }
    }

    void SetEditorParameterValue(EditorParameterKind kind, float value, bool refresh = true) {
        if (!editWorkspaceRuntime_.Active() || kind == EditorParameterKind::None) return;
        value = EditorClampParameter(kind, value);
        if (value == EditorParameterValue(kind)) return;
        auto& state = editWorkspaceRuntime_.Session().State();
        switch (kind) {
            case EditorParameterKind::AutoStrength:
                state.autoOptimize.enabled = state.autoOptimize.planValid;
                state.autoOptimize.strength = value / 100.0f;
                break;
            case EditorParameterKind::AutoLuminance:
                state.autoOptimize.enabled = state.autoOptimize.planValid;
                state.autoOptimize.luminanceStrength = value / 100.0f;
                break;
            case EditorParameterKind::AutoColor:
                state.autoOptimize.enabled = state.autoOptimize.planValid;
                state.autoOptimize.colorStrength = value / 100.0f;
                break;
            case EditorParameterKind::Exposure: state.color.exposureEv = value; break;
            case EditorParameterKind::Contrast: state.color.contrast = value; break;
            case EditorParameterKind::Highlights: state.color.highlights = value; break;
            case EditorParameterKind::Shadows: state.color.shadows = value; break;
            case EditorParameterKind::Temperature: state.color.temperature = value; break;
            case EditorParameterKind::Tint: state.color.tint = value; break;
            case EditorParameterKind::Vibrance: state.color.vibrance = value; break;
            case EditorParameterKind::Saturation: state.color.saturation = value; break;
            case EditorParameterKind::Hue: state.color.hslHueDegrees = value; break;
            case EditorParameterKind::HslSaturation: state.color.hslSaturation = value; break;
            case EditorParameterKind::Lightness: state.color.hslLightness = value; break;
            case EditorParameterKind::Texture: state.color.texture = value; break;
            case EditorParameterKind::Clarity: state.color.clarity = value; break;
            case EditorParameterKind::Dehaze: state.color.dehaze = value; break;
            case EditorParameterKind::Vignette: state.color.vignette = value; break;
            case EditorParameterKind::Grain: state.color.grain = value; break;
            case EditorParameterKind::GrainSize: state.color.grainSize = value; break;
            case EditorParameterKind::None: break;
        }
        if (kind == EditorParameterKind::AutoStrength ||
            kind == EditorParameterKind::AutoLuminance || kind == EditorParameterKind::AutoColor) {
            auto& automatic = state.autoOptimize;
            automatic.intent = fasticc::AutoOptimizeIntent{
                automatic.enabled,
                automatic.strength, automatic.colorStrength, automatic.luminanceStrength};
            automatic.intentValid = true;
        }
        editorParameterScrubChanged_ = true;
        UpdateEditorControlTexts();
        if (HWND labelControl = EditorControlForParameter(kind)) {
            InvalidateRect(labelControl, nullptr, FALSE);
        }
        if (refresh) RefreshEditSessionPreview();
    }

    HWND EditorControlForParameter(EditorParameterKind kind) const noexcept {
        switch (kind) {
            case EditorParameterKind::AutoStrength: return editorAutoStrengthButton_;
            case EditorParameterKind::AutoLuminance: return editorAutoLuminanceButton_;
            case EditorParameterKind::AutoColor: return editorAutoColorButton_;
            case EditorParameterKind::Exposure: return editorColorExposureButton_;
            case EditorParameterKind::Contrast: return editorColorContrastButton_;
            case EditorParameterKind::Highlights: return editorColorHighlightsButton_;
            case EditorParameterKind::Shadows: return editorColorShadowsButton_;
            case EditorParameterKind::Temperature: return editorColorTemperatureButton_;
            case EditorParameterKind::Tint: return editorColorTintButton_;
            case EditorParameterKind::Vibrance: return editorColorVibranceButton_;
            case EditorParameterKind::Saturation: return editorColorSaturationButton_;
            case EditorParameterKind::Hue: return editorColorHueButton_;
            case EditorParameterKind::HslSaturation: return editorColorHslSaturationButton_;
            case EditorParameterKind::Lightness: return editorColorLightnessButton_;
            case EditorParameterKind::Texture: return editorEffectsTextureButton_;
            case EditorParameterKind::Clarity: return editorEffectsClarityButton_;
            case EditorParameterKind::Dehaze: return editorEffectsDehazeButton_;
            case EditorParameterKind::Vignette: return editorEffectsVignetteButton_;
            case EditorParameterKind::Grain: return editorEffectsGrainButton_;
            case EditorParameterKind::GrainSize: return editorEffectsGrainSizeButton_;
            case EditorParameterKind::None: default: return nullptr;
        }
    }

    std::wstring EditorParameterValueText(EditorParameterKind kind, bool caption = false) const {
        const float value = EditorParameterValue(kind);
        if (kind == EditorParameterKind::Exposure) {
            const float snapped = std::fabs(value) < 0.005f ? 0.0f : value;
            const long long hundredths = std::llround(static_cast<double>(snapped) * 100.0);
            if (hundredths == 0) return L"0.0";
            wchar_t buffer[32]{};
            if (hundredths % 10 == 0) {
                std::swprintf(buffer, std::size(buffer), L"%.1f", static_cast<double>(hundredths) / 100.0);
            } else {
                std::swprintf(buffer, std::size(buffer), L"%.2f", static_cast<double>(hundredths) / 100.0);
            }
            return (caption && hundredths > 0 ? L"+" : L"") + std::wstring(buffer);
        }
        const auto hundredths = std::llround(static_cast<double>(value) * 100.0);
        const bool signedCaption = caption && hundredths > 0 &&
            kind != EditorParameterKind::AutoStrength && kind != EditorParameterKind::AutoLuminance &&
            kind != EditorParameterKind::AutoColor && kind != EditorParameterKind::Grain;
        wchar_t buffer[32]{};
        const wchar_t* format = hundredths % 100 == 0 ? L"%.0f" :
            (hundredths % 10 == 0 ? L"%.1f" : L"%.2f");
        std::swprintf(buffer, std::size(buffer), format, static_cast<double>(hundredths) / 100.0);
        return (signedCaption ? L"+" : L"") + std::wstring(buffer);
    }

    void UpdateEditorControlTexts() {
        if (!editWorkspaceRuntime_.Active()) return;
        editorCardResetFeedback_ = fasticc::EditorCardId::None;
        std::wstring autoOptimizeReason;
        const bool autoOptimizeEligible = CurrentAutoOptimizeEligible(&autoOptimizeReason);
        const auto& state = CurrentEditSessionState();
        const bool autoOptEnabled = state.autoOptimize.enabled;
        UpdateTooltipText(editorToolAutoButton_, editorAutoOptimizeTooltipText_,
            autoOptimizeEligible ? (autoOptEnabled ? L"自动优化：已开启；点击查看参数" : L"自动优化：仅支持 JPG/PNG 且不超过 30MP") : autoOptimizeReason);
        SetControlTextIfChanged(editorAutoToggleButton_, autoOptEnabled ? L"自动优化：已开启 ✓" : L"点击开启自动优化");
        UpdateTooltipText(editorAutoToggleButton_, editorAutoToggleTooltipText_, autoOptEnabled ? L"点击关闭自动优化" : L"点击开启自动优化（先行应用后叠加其他修改）");
        SetControlTextIfChanged(editorColorInvertButton_, state.color.invert ? L"反相 ✓" : L"反相");
        for (std::size_t i = 1; i < kEditorParameterCount; ++i) {
            const auto kind = static_cast<EditorParameterKind>(i);
            SetControlTextIfChanged(EditorControlForParameter(kind),
                std::wstring(EditorParameterLabel(kind)) + L" " + EditorParameterValueText(kind, true));
            SyncEditorParameterWidgets(kind);
        }
        if (editorAutoToggleButton_) InvalidateRect(editorAutoToggleButton_, nullptr, FALSE);
        if (editorToolAutoButton_) InvalidateRect(editorToolAutoButton_, nullptr, FALSE);
        if (editorCropFlipHorizontalButton_) InvalidateRect(editorCropFlipHorizontalButton_, nullptr, FALSE);
        if (editorCropFlipVerticalButton_) InvalidateRect(editorCropFlipVerticalButton_, nullptr, FALSE);
        if (editorSaveButton_) InvalidateRect(editorSaveButton_, nullptr, FALSE);
        if (editorSaveCopyButton_) InvalidateRect(editorSaveCopyButton_, nullptr, FALSE);
        if (editorUndoButton_) InvalidateRect(editorUndoButton_, nullptr, FALSE);
        if (editorRedoButton_) InvalidateRect(editorRedoButton_, nullptr, FALSE);
        if (chromaBackgroundTransparentButton_) InvalidateRect(chromaBackgroundTransparentButton_, nullptr, FALSE);
        if (chromaBackgroundColorButton_) InvalidateRect(chromaBackgroundColorButton_, nullptr, FALSE);
        UpdateEditorTransformControlTexts(preserveFocusedTransformEditDuringSync_);
        for (HWND button : {transformTabCropButton_, transformTabFixedSizeButton_, transformTabExpandButton_,
                transformUnitButton_, transformPresetButton_, transformSwapOrientationButton_,
                transformResizeLockButton_, transformFitContainButton_, transformFitCoverButton_,
                transformExpandBgTransparentButton_, transformExpandBgWhiteButton_, transformExpandBgColorButton_,
                transformApplyButton_}) {
            if (button) InvalidateRect(button, nullptr, FALSE);
        }
    }

    bool EditorScreenPointToOriginal(int x, int y, fasticc::RedactPoint& point) const {
        if (!editWorkspaceRuntime_.Active()) return false;
        const auto rendered = EditorEraserPointFromScreen(x, y);
        if (!rendered) return false;
        const auto original=EditorAnnotationUnproject(*rendered);
        if (!original) return false;
        point=*original;
        return true;
    }

    // Resize handles may be visually separated into padding or outside the
    // source. Only a hit/captured resize uses the unconstrained inverse.
    bool EditorResizePointerToOriginal(int x, int y, fasticc::RedactPoint& point) const {
        const auto d = DestinationRect();
        if (!(d.right > d.left && d.bottom > d.top)) return false;
        const auto q = EditorAnnotationProjection().UnprojectResizePointer(
            (static_cast<double>(x) - d.left) / (d.right - d.left),
            (static_cast<double>(y) - d.top) / (d.bottom - d.top));
        if (!q || std::fabs(q->x) > (std::numeric_limits<float>::max)() ||
            std::fabs(q->y) > (std::numeric_limits<float>::max)()) return false;
        point = {static_cast<float>(q->x), static_cast<float>(q->y)};
        return true;
    }

    const fasticc::AnnotationObject* EditorAnnotationById(std::uint64_t id) const {
        if (id == 0u) return nullptr;
        for (const auto& object : CurrentEditSessionState().annotation.objects) {
            if (object.id == id) return &object;
        }
        return nullptr;
    }

    fasticc::AnnotationObject* MutableEditorAnnotationById(std::uint64_t id) {
        if (!EditorAnnotationById(id)) return nullptr;
        for (auto& object : editWorkspaceRuntime_.Session().State().annotation.objects) {
            if (object.id == id) return &object;
        }
        return nullptr;
    }

    fasticc::annotation_geometry::Bounds EditorAnnotationObjectBounds(
            const fasticc::AnnotationObject& object) const noexcept {
        using namespace fasticc::annotation_geometry;
        auto b=PointBounds(object.points);
        if (object.tool==fasticc::RedactToolKind::Brush) {
            const auto size=EditorAnnotationSourcePixels();
            const float r=fasticc::annotation_raster::BrushRadius(object.brushRadius,size.w,size.h);
            b=ExpandBounds(b,r/static_cast<float>(std::max(2u,size.w)-1u),
                r/static_cast<float>(std::max(2u,size.h)-1u));
        }
        return b;
    }

    std::vector<fasticc::annotation_geometry::ScreenResizeHandle> EditorAnnotationResizeHandles(
            const fasticc::AnnotationObject& object) const {
        using namespace fasticc::annotation_geometry;
        const auto map=EditorAnnotationProjection();
        if (!editorAnnotationMoveMode_ || !IsErasableAnnotationObject(object) || !map.valid) return {};
        const auto centerline=PointBounds(object.points);
        const bool dot=object.tool==fasticc::RedactToolKind::Brush &&
            centerline.Width()==0 && centerline.Height()==0;
        const bool horizontal=dot||centerline.Width()>0,vertical=dot||centerline.Height()>0;
        const auto bounds=EditorAnnotationObjectBounds(object);
        const auto d=DestinationRect();
        const auto v=ImageViewportRect();
        const float inset=UiF(5.0f);
        const Bounds canvas{std::max(d.left,static_cast<float>(v.left)),std::max(d.top,static_cast<float>(v.top)),
            std::min(d.right,static_cast<float>(v.right)),std::min(d.bottom,static_cast<float>(v.bottom))};
        if (canvas.Width()<=2*inset || canvas.Height()<=2*inset) return {};
        const Bounds safe{canvas.left+inset,canvas.top+inset,canvas.right-inset,canvas.bottom-inset};
        const float cu=(bounds.left+bounds.right)*.5f,cv=(bounds.top+bounds.bottom)*.5f;
        const fasticc::RedactPoint points[]{{bounds.left,bounds.top},{cu,bounds.top},
            {bounds.right,bounds.top},{bounds.right,cv},{bounds.right,bounds.bottom},
            {cu,bounds.bottom},{bounds.left,bounds.bottom},{bounds.left,cv}};
        const unsigned directions[]{Left|Top,Top,Right|Top,Right,Right|Bottom,Bottom,Left|Bottom,Left};
        std::vector<ScreenResizeHandle> handles;
        for (std::size_t i=0;i<8u;++i) {
            const auto dir=directions[i];
            if ((!horizontal&&(dir&(Left|Right)))||(!vertical&&(dir&(Top|Bottom)))) continue;
            if (!map.IsVisibleSource(points[i].u,points[i].v)) continue;
            const auto q=EditorAnnotationSourceToScreen(points[i]);
            if (q.x<canvas.left||q.x>canvas.right||q.y<canvas.top||q.y>canvas.bottom) continue;
            handles.push_back({dir,std::clamp(q.x,safe.left,safe.right),std::clamp(q.y,safe.top,safe.bottom)});
        }
        if (handles.empty()) return {};
        if (handles.size()==1u) return handles;
        const auto separated=SeparateResizeHandles(handles,safe,UiF(14.0f));
        if (!separated.empty()) return separated;
        // A tiny or partially clipped object must not expose overlapping targets.
        // Keep distinct visible directions; omit only handles which collide.
        std::vector<ScreenResizeHandle> distinct;
        for (const auto& h:handles) {
            if (std::none_of(distinct.begin(),distinct.end(),[&](const auto& q){
                    return std::hypot(h.x-q.x,h.y-q.y)<UiF(14.0f);})) distinct.push_back(h);
        }
        return distinct;
    }

    unsigned EditorAnnotationResizeHit(int x, int y) const {
        const auto* selected = EditorAnnotationById(editorAnnotationSelectedId_);
        return selected ? fasticc::annotation_geometry::HitResizeHandle(
            EditorAnnotationResizeHandles(*selected), static_cast<float>(x), static_cast<float>(y), UiF(6.0f)) : 0u;
    }

    LPCWSTR EditorAnnotationResizeCursor(unsigned handle) const {
        using namespace fasticc::annotation_geometry;
        if (handle != 0u && !CurrentEditSessionState().crop.IsIdentity()) {
            const auto* selected=EditorAnnotationById(editorAnnotationSelectedId_);
            if (selected) {
                const auto handles=EditorAnnotationResizeHandles(*selected);
                const unsigned opposite=((handle&Left)?static_cast<unsigned>(Right):0u)|((handle&Right)?static_cast<unsigned>(Left):0u)|
                    ((handle&Top)?static_cast<unsigned>(Bottom):0u)|((handle&Bottom)?static_cast<unsigned>(Top):0u);
                const auto a=std::find_if(handles.begin(),handles.end(),[handle](const auto& h){return h.direction==handle;});
                const auto b=std::find_if(handles.begin(),handles.end(),[opposite](const auto& h){return h.direction==opposite;});
                if (a!=handles.end() && b!=handles.end()) {
                    const float dx=a->x-b->x,dy=a->y-b->y;
                    if (std::fabs(dy)<0.414214f*std::fabs(dx)) return IDC_SIZEWE;
                    if (std::fabs(dx)<0.414214f*std::fabs(dy)) return IDC_SIZENS;
                    return dx*dy>=0.0f?IDC_SIZENWSE:IDC_SIZENESW;
                }
            }
        }
        if (handle == (Left|Top) || handle == (Right|Bottom)) return IDC_SIZENWSE;
        if (handle == (Right|Top) || handle == (Left|Bottom)) return IDC_SIZENESW;
        if (handle & (Left|Right)) return IDC_SIZEWE;
        if (handle & (Top|Bottom)) return IDC_SIZENS;
        return IDC_SIZEALL;
    }

    std::uint64_t HitTestEditorAnnotation(const fasticc::RedactPoint& point) const {
        const auto& objects=CurrentEditSessionState().annotation.objects;
        const auto size=EditorAnnotationSourcePixels();
        const std::vector<fasticc::RedactPoint> path{point};
        for (auto it=objects.rbegin();it!=objects.rend();++it) {
            if (IsErasableAnnotationObject(*it) &&
                fasticc::annotation_raster::EraseStrokeHits(EditorRasterShape(it->tool),it->points,
                    size.w,size.h,it->brushRadius,it->erasures,path,0.75f)) return it->id;
        }
        return 0u;
    }

    bool BeginEditorAnnotationMove(int x, int y) {
        if (!editorAnnotationMoveMode_ || !CanEditAnnotationObjects()) return false;
        const auto handle = EditorAnnotationResizeHit(x, y);
        fasticc::RedactPoint point{};
        if (!(handle ? EditorResizePointerToOriginal(x, y, point) : EditorScreenPointToOriginal(x, y, point))) return true;
        editorAnnotationResizeHandle_ = handle;
        if (editorAnnotationResizeHandle_ == 0u)
            editorAnnotationSelectedId_ = HitTestEditorAnnotation(point);
        editorAnnotationMoveStartPoints_.clear();
        editorAnnotationMoveActive_ = false;
        editorAnnotationMoveChanged_ = false;
        if (auto* object = EditorAnnotationById(editorAnnotationSelectedId_)) {
            editorAnnotationMoveStartPoint_ = point;
            editorAnnotationMoveStartPoints_ = object->points;
            editorAnnotationMoveStartRadius_ = object->brushRadius;
            editorAnnotationMoveActive_ = true;
            BeginPointerInteraction(fasticc::PointerInteractionOwner::EditorAnnotationMove);
            SetCursor(LoadCursorW(nullptr, EditorAnnotationResizeCursor(editorAnnotationResizeHandle_)));
        } else {
            SetCursor(LoadCursorW(nullptr, IDC_HAND));
        }
        UpdateToolbarState();
        InvalidateToolbarPanel();
        InvalidateImageViewport();
        return true;
    }

    void UpdateEditorAnnotationMove(int x, int y) {
        if (!editorAnnotationMoveActive_) return;
        if (!CanEditAnnotationObjects()) { CancelEditorAnnotationMove(); return; }
        fasticc::RedactPoint point{};
        if (!(editorAnnotationResizeHandle_ ? EditorResizePointerToOriginal(x, y, point) :
            EditorScreenPointToOriginal(x, y, point))) return;
        const auto* object = EditorAnnotationById(editorAnnotationSelectedId_);
        if (!object || object->points.size() != editorAnnotationMoveStartPoints_.size()) return;
        const float du = point.u - editorAnnotationMoveStartPoint_.u;
        const float dv = point.v - editorAnnotationMoveStartPoint_.v;
        std::vector<fasticc::RedactPoint> next;
        const auto size=EditorAnnotationSourcePixels();
        const float w=static_cast<float>(std::max(2u,size.w)-1u);
        const float h=static_cast<float>(std::max(2u,size.h)-1u);
        const float shortEdge=static_cast<float>(std::max(1u,std::min(size.w,size.h)));
        const float normalized = std::isfinite(object->brushRadius) ? std::clamp(object->brushRadius, 0.0f, 0.25f) : 0.025f;
        const float radius = object->tool == fasticc::RedactToolKind::Brush ? std::max(0.5f, normalized * shortEdge) : 0.0f;
        float nextRadius=editorAnnotationMoveStartRadius_;
        if (editorAnnotationResizeHandle_ != 0u) {
            using namespace fasticc::annotation_geometry;
            const auto from = PointBounds(editorAnnotationMoveStartPoints_);
            if (object->tool == fasticc::RedactToolKind::Brush && from.Width()==0.0f && from.Height()==0.0f) {
                next=editorAnnotationMoveStartPoints_;
                nextRadius=ResizeDotRadius(from.left,from.top,w,h,shortEdge,editorAnnotationMoveStartRadius_,
                    editorAnnotationResizeHandle_,du,dv);
            } else {
                const auto to = ResizeBoundsWithPadding(from, editorAnnotationResizeHandle_, du, dv,
                    radius / w, radius / h, 1.0f / w, 1.0f / h);
                if (from.left == to.left && from.top == to.top && from.right == to.right && from.bottom == to.bottom)
                    next = editorAnnotationMoveStartPoints_;
                else Resize(editorAnnotationMoveStartPoints_, next, from, to);
            }
        } else {
            fasticc::annotation_geometry::TranslateWithRadius(editorAnnotationMoveStartPoints_, next, du, dv, radius / w, radius / h);
        }
        const auto same = [](const auto& a, const auto& b) { return a.u == b.u && a.v == b.v; };
        editorAnnotationMoveChanged_ = nextRadius!=editorAnnotationMoveStartRadius_ ||
            !std::equal(next.begin(), next.end(), editorAnnotationMoveStartPoints_.begin(), same);
        if (nextRadius==object->brushRadius && std::equal(next.begin(), next.end(), object->points.begin(), same)) return;
        if (auto* writable=MutableEditorAnnotationById(editorAnnotationSelectedId_)) {
            writable->points = std::move(next);
            writable->brushRadius = nextRadius;
        }
        RefreshEditSessionPreview();
    }

    void ConfirmEditorAnnotationMove() {
        if (!editorAnnotationMoveActive_) return;
        if (!CanEditAnnotationObjects()) { CancelEditorAnnotationMove(); return; }
        editorAnnotationMoveActive_ = false;
        const bool changed = editorAnnotationMoveChanged_;
        const bool resized = editorAnnotationResizeHandle_ != 0u;
        editorAnnotationResizeHandle_ = 0u;
        editorAnnotationMoveChanged_ = false;
        if (GetCapture() == hwnd_) ReleaseCapture();
        SetCursor(LoadCursorW(nullptr, editorAnnotationMoveMode_ ? IDC_HAND : IDC_CROSS));
        if (changed) {
            ++editWorkspaceRuntime_.Session().State().annotation.revision;
            editWorkspaceRuntime_.Session().Checkpoint(resized ? L"缩放批注对象" : L"移动批注对象");
            RefreshEditSessionPreview();
            dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
            UpdateToolbarState();
            UpdateTitle();
        }
        editorAnnotationMoveStartPoints_.clear();
    }

    void CancelEditorAnnotationMove() {
        editorAnnotationResizeHandle_ = 0u;
        if (!editorAnnotationMoveActive_) return;
        editorAnnotationMoveActive_ = false;
        const bool changed = editorAnnotationMoveChanged_;
        editorAnnotationMoveChanged_ = false;
        if (changed) {
            if (auto* object = MutableEditorAnnotationById(editorAnnotationSelectedId_);
                object && object->points.size() == editorAnnotationMoveStartPoints_.size()) {
                object->points = editorAnnotationMoveStartPoints_;
                object->brushRadius = editorAnnotationMoveStartRadius_;
            }
        }
        editorAnnotationMoveStartPoints_.clear();
        if (GetCapture() == hwnd_) ReleaseCapture();
        SetCursor(LoadCursorW(nullptr, editorAnnotationMoveMode_ ? IDC_HAND : IDC_CROSS));
        RefreshEditSessionPreview();
    }

    void SetEditorAnnotationEffect(fasticc::RedactEffectKind effect) {
        if (editorAnnotationEraserMode_ || (FullEditorVisible() && !CurrentOperationGate().CanMutateImage().allowed) ||
            (editorAnnotationMoveMode_ && !CanEditAnnotationObjects())) return;
        if (editorAnnotationMoveActive_) CancelEditorAnnotationMove();
        const auto* selected = editorAnnotationMoveMode_ && editWorkspaceRuntime_.Active() &&
            editActiveTool_ == fasticc::EditTool::Annotation ? EditorAnnotationById(editorAnnotationSelectedId_) : nullptr;
        if (!selected) redactEffect_ = effect;
        if (selected) {
            if (selected->effect != effect) {
                MutableEditorAnnotationById(editorAnnotationSelectedId_)->effect = effect;
                ++editWorkspaceRuntime_.Session().State().annotation.revision;
                editWorkspaceRuntime_.Session().Checkpoint(L"修改批注对象");
                dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
                RefreshEditSessionPreview();
                UpdateToolbarState();
                UpdateTitle();
            }
        }
        UpdateRedactControlText();
        InvalidateToolbarPanel();
    }

    std::shared_ptr<fasticc::InteractionPreviewInput> PrepareEditorInteractionInput(
        const fasticc::EditSessionState& snapshot) {
        const auto original = editWorkspaceRuntime_.OriginalPreview();
        const bool globalColourOnly = !snapshot.renderBaseState && !EditStateRequestsRestore(snapshot) &&
            !snapshot.mask.alpha && snapshot.mask.chromaOperations.empty() && !snapshot.matte.enabled &&
            snapshot.crop.IsIdentity() && snapshot.annotation.Empty() &&
            snapshot.color.texture == 0.0f && snapshot.color.clarity == 0.0f &&
            snapshot.color.dehaze == 0.0f && snapshot.color.grain == 0.0f && snapshot.color.vignette == 0.0f;
        const bool disabled = ControlledGuiValidationMode() &&
            GetEnvironmentVariableW(L"QIEWER_TEST_DISABLE_EDIT_LOD", nullptr, 0u) != 0u;
        if (!original || !original->width || !original->height || !globalColourOnly || disabled ||
            !editWorkspaceRuntime_.CurrentPreviewInteraction()) return {};
        const RECT viewport = ImageViewportRect();
        const auto vw = static_cast<UINT>(std::max<LONG>(1, viewport.right - viewport.left));
        const auto vh = static_cast<UINT>(std::max<LONG>(1, viewport.bottom - viewport.top));
        fasticc::PreviewRegion region{0u, 0u, original->width, original->height};
        UINT edge = 0u;
        if (fitMode_) {
            const double scale = std::min(1.0, std::min(
                static_cast<double>(vw) / original->width, static_cast<double>(vh) / original->height));
            edge = static_cast<UINT>(std::max(1.0, std::ceil(std::max(original->width, original->height) * scale)));
        } else {
            const auto destination = DestinationRect();
            const double dw = destination.right - destination.left, dh = destination.bottom - destination.top;
            if (dw <= 0.0 || dh <= 0.0) return {};
            const auto bound = [](double value, UINT extent, bool upper) {
                return static_cast<UINT>(std::clamp(upper ? std::ceil(value) : std::floor(value), 0.0,
                    static_cast<double>(extent)));
            };
            region.x = bound((viewport.left - destination.left) * original->width / dw, original->width, false);
            region.y = bound((viewport.top - destination.top) * original->height / dh, original->height, false);
            UINT right = bound((viewport.right - destination.left) * original->width / dw, original->width, true);
            UINT bottom = bound((viewport.bottom - destination.top) * original->height / dh, original->height, true);
            if (right <= region.x || bottom <= region.y) return {};
            // Keep one source neighbour for display interpolation at the clip edge.
            if (region.x) --region.x;
            if (region.y) --region.y;
            if (right < original->width) ++right;
            if (bottom < original->height) ++bottom;
            region.width = right - region.x;
            region.height = bottom - region.y;
            edge = std::min(std::max(region.width, region.height), std::max(vw, vh));
        }
        edge = std::min(edge, fasticc::kMaximumInteractivePreviewEdge);
        auto input = editWorkspaceRuntime_.InteractionInput();
        if (!input || input->source != original || !(input->region == region) || input->maximumEdge != edge) {
            input = std::make_shared<fasticc::InteractionPreviewInput>(original, region, edge);
            editWorkspaceRuntime_.SetInteractionInput(input);
        }
        return input;
    }

    static bool SamePreviewDestination(const D2D1_RECT_F& a, const D2D1_RECT_F& b) noexcept {
        return std::fabs(a.left - b.left) < 0.01f && std::fabs(a.top - b.top) < 0.01f &&
            std::fabs(a.right - b.right) < 0.01f && std::fabs(a.bottom - b.bottom) < 0.01f;
    }

    void ToggleEditorParameterExpanded(EditorParameterKind kind) {
        if (kind == EditorParameterKind::None || !EditorParameterInputAllowed()) return;
        const auto control = EditorControlForParameter(kind);
        if (!control || !IsWindowVisible(control)) return;
        ScopedEditorLayoutRedraw redraw(this, false, FullEditorVisible());
        auto& widget = editorParameterWidgets_[static_cast<std::size_t>(kind)];
        widget.expanded = !widget.expanded;
        LayoutToolbarButtons();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    static fasticc::numeric_scrub::NumericScrubStepSpec EditorParameterScrubSpec(EditorParameterKind kind) noexcept {
        fasticc::numeric_scrub::NumericScrubStepSpec spec{};
        switch (kind) {
            case EditorParameterKind::Exposure:
                spec.minValue = -5.0;
                spec.maxValue = 5.0;
                spec.defaultValue = 0.0;
                spec.normalStep = 0.05;
                spec.normalPixelsPerStepDip = 3.0;
                spec.shiftStep = 0.5;
                spec.shiftPixelsPerStepDip = 14.0;
                spec.ctrlStep = 0.01;
                spec.ctrlPixelsPerStepDip = 6.0;
                break;
            case EditorParameterKind::Hue:
                spec.minValue = -180.0;
                spec.maxValue = 180.0;
                spec.defaultValue = 0.0;
                spec.normalStep = 1.0;
                spec.normalPixelsPerStepDip = 2.0;
                spec.shiftStep = 10.0;
                spec.shiftPixelsPerStepDip = 10.0;
                spec.ctrlStep = 1.0;
                spec.ctrlPixelsPerStepDip = 10.0;
                break;
            case EditorParameterKind::GrainSize:
                spec.minValue = static_cast<double>(fasticc::kGrainSizeMinimum);
                spec.maxValue = static_cast<double>(fasticc::kGrainSizeMaximum);
                spec.defaultValue = static_cast<double>(fasticc::kGrainSizeDefault);
                spec.normalStep = 1.0;
                spec.normalPixelsPerStepDip = 3.0;
                spec.shiftStep = 5.0;
                spec.shiftPixelsPerStepDip = 12.0;
                spec.ctrlStep = 1.0;
                spec.ctrlPixelsPerStepDip = 12.0;
                break;
            case EditorParameterKind::AutoStrength:
            case EditorParameterKind::AutoLuminance:
            case EditorParameterKind::AutoColor:
            case EditorParameterKind::Grain:
                spec.minValue = 0.0;
                spec.maxValue = 100.0;
                spec.defaultValue = kind == EditorParameterKind::Grain ? 0.0
                    : (kind == EditorParameterKind::AutoStrength ? 80.0 : 100.0);
                spec.normalStep = 1.0;
                spec.normalPixelsPerStepDip = 3.0;
                spec.shiftStep = 10.0;
                spec.shiftPixelsPerStepDip = 14.0;
                spec.ctrlStep = 1.0;
                spec.ctrlPixelsPerStepDip = 12.0;
                break;
            default:
                spec.minValue = -100.0;
                spec.maxValue = 100.0;
                spec.defaultValue = 0.0;
                spec.normalStep = 1.0;
                spec.normalPixelsPerStepDip = 3.0;
                spec.shiftStep = 10.0;
                spec.shiftPixelsPerStepDip = 12.0;
                spec.ctrlStep = 1.0;
                spec.ctrlPixelsPerStepDip = 12.0;
                break;
        }
        return spec;
    }

    void AttachEditorParameterNumericScrub(HWND edit, EditorParameterKind kind) {
        if (!edit || kind == EditorParameterKind::None) return;
        fasticc::numeric_scrub::NumericScrubCallbacks cb;
        cb.unfocusTarget = hwnd_;
        cb.forwardWheelToParent = true;
        cb.canInteract = [this, edit] {
            return EditorParameterInputAllowed() && IsWindowEnabled(edit) != FALSE;
        };
        cb.getSpec = [kind] { return EditorParameterScrubSpec(kind); };
        cb.getValue = [this, kind] { return static_cast<double>(EditorParameterValue(kind)); };
        cb.onBeginScrub = [this, kind] {
            BeginEditorParameterScrubSession(kind, false);
        };
        cb.onScrubValue = [this, edit, kind](double val, fasticc::numeric_scrub::ScrubModifier) {
            if (editorParameterScrubKind_ != kind) return;
            SetEditorParameterValue(kind, static_cast<float>(val), false);
            editorParameterPreviewDirty_ = true;
            RedrawWindow(edit, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
            QueueEditorParameterPreview();
        };
        cb.onEndScrub = [this, kind](bool commit, bool changed, double startValue) {
            if (editorParameterScrubKind_ != kind) return;
            if (!commit && changed) {
                editorParameterScrubKind_ = EditorParameterKind::None;
                KillTimer(hwnd_, kEditorParameterPreviewTimerId);
                editorParameterPreviewTimerArmed_ = false;
                editorParameterPreviewDirty_ = false;
                editWorkspaceRuntime_.EndPreviewInteraction();
                editorParameterScrubChanged_ = false;
                SetEditorParameterValue(kind, static_cast<float>(startValue), false);
                editorParameterScrubChanged_ = false;
                RefreshEditSessionPreview();
                return;
            }
            EndEditorParameterScrub(false);
        };
        cb.onReset = [this, kind] {
            ResetEditorParameter(EditorControlForParameter(kind));
        };
        fasticc::numeric_scrub::AttachNumericScrubEdit(edit, std::move(cb));
    }

    void BeginEditorParameterScrubSession(EditorParameterKind kind, bool expandSlider = false) {
        if (kind == EditorParameterKind::None || !EditorParameterInputAllowed()) return;
        if (editorParameterWidgets_[static_cast<std::size_t>(kind)].valueDraftDirty)
            CommitEditorParameterInput(kind);
        if (expandSlider) ExpandEditorParameterSlider(kind);
        editorParameterScrubKind_ = kind;
        editorParameterScrubStartValue_ = EditorParameterValue(kind);
        editorParameterScrubChanged_ = false;
        editWorkspaceRuntime_.CancelRestoreRequest();
        const auto epoch = editWorkspaceRuntime_.BeginPreviewInteraction();
        if (auto input = PrepareEditorInteractionInput(CurrentEditSessionState())) {
            // Prewarm once at mouse-down on the existing serial executor. If a
            // parameter replaces this pending closure, its render resolves the
            // same retained input. New parameters cannot cancel preparation.
            editWorkspaceRuntime_.StartLatestPreviewWorker([this, input, epoch] {
                input->Resolve([this, epoch] {
                    return shuttingDown_.load(std::memory_order_acquire) ||
                        !editWorkspaceRuntime_.IsPreviewInteractionCurrent(epoch);
                });
            });
        }
    }

    void BeginEditorParameterScrub(HWND control, int /*x*/, bool capturePointer = true) {
        const EditorParameterKind kind = EditorParameterForControl(control);
        if (kind == EditorParameterKind::None || !EditorParameterInputAllowed()) return;
        BeginEditorParameterScrubSession(kind, !capturePointer);
    }

    void EndEditorParameterScrub(bool releaseCapture = true, bool /*toggleOnClick*/ = false) {
        if (editorParameterScrubKind_ == EditorParameterKind::None) return;
        const auto inputStarted = fasticc::QueryPerformanceTicks();
        const EditorParameterKind kind = editorParameterScrubKind_;
        editorParameterScrubKind_ = EditorParameterKind::None;
        if (releaseCapture && GetCapture()) ReleaseCapture();
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        KillTimer(hwnd_, kEditorParameterPreviewTimerId);
        editorParameterPreviewTimerArmed_ = false;
        editorParameterPreviewDirty_ = false;
        editWorkspaceRuntime_.EndPreviewInteraction();
        if (editorParameterScrubChanged_) {
            editWorkspaceRuntime_.Session().Checkpoint(EditorParameterHistoryLabel(kind));
            RefreshEditSessionPreview();
            dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
            UpdateToolbarState();
            UpdateTitle();
        }
        editorParameterScrubChanged_ = false;
        if (fasticc::VerboseDiagnosticsEnabled()) fasticc::AppendDiagnosticLogVerbose(L"AUTO_OPT_PROFILE",
            L"stage=parameter-settled state=" + std::to_wstring(editWorkspaceRuntime_.Session().StateVersion()) +
            L" document=" + std::to_wstring(editWorkspaceRuntime_.Document().Id().value) +
            L" context=" + std::to_wstring(editWorkspaceRuntime_.ContextEpoch()) +
            L" qpc=" + std::to_wstring(inputStarted) +
            L" handlerMs=" + std::to_wstring(1000.0 * static_cast<double>(
                fasticc::QueryPerformanceTicks() - inputStarted) /
                static_cast<double>(qpcFrequency_.QuadPart > 0 ? qpcFrequency_.QuadPart : 1)));
    }

    void ResetEditorParameter(HWND control) {
        const EditorParameterKind kind = EditorParameterForControl(control);
        if (kind == EditorParameterKind::None || !EditorParameterInputAllowed()) return;
        float reset = 0.0f;
        if (kind == EditorParameterKind::GrainSize) reset = fasticc::kGrainSizeDefault;
        else if (kind == EditorParameterKind::AutoStrength) reset = 80.0f;
        else if (kind == EditorParameterKind::AutoLuminance || kind == EditorParameterKind::AutoColor) reset = 100.0f;
        editorParameterScrubChanged_ = false;
        SetEditorParameterValue(kind, reset, false);
        if (editorParameterScrubChanged_) {
            editWorkspaceRuntime_.Session().Checkpoint(EditorParameterHistoryLabel(kind, true));
            RefreshEditSessionPreview();
            dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
            editorParameterScrubChanged_ = false;
            UpdateToolbarState();
            UpdateTitle();
        }
    }

    void BeginPdfZoomScrub(int x) {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive() || !currentImage_ || !bitmap_) return;
        if (zoomAnimating_) FinishSmoothZoomImmediately();
        pdfRuntime_.SetZoomScrubbing(true);
        pdfRuntime_.SetZoomScrubStartX(x);
        pdfRuntime_.SetZoomScrubStartScale(CurrentScale() / FitScale());
        pdfZoomScrubAnchor_ = PdfZoomCursor();
        pdfZoomScrubSpreadAnchor_.reset();
        SetCapture(pdfZoomRatioButton_);
        SetCursor(LoadCursorW(nullptr, IDC_SIZEWE));
    }

    void UpdatePdfZoomScrub(int x) {
        if (!pdfRuntime_.ZoomScrubbing() || !pdfRuntime_.DocumentActive() || !currentImage_ || !bitmap_) return;
        const float dx = static_cast<float>(x - pdfRuntime_.ZoomScrubStartX());
        if (dx == 0.0f && pdfRuntime_.Spread()) return;
        const float sign = dx >= 0.0f ? 1.0f : -1.0f;
        const float magnitude = std::abs(dx);
        const float v = 0.003f * magnitude + 0.00005f * magnitude * magnitude;
        const float multiplier = pdfRuntime_.ZoomScrubStartScale() * std::exp(sign * std::min(v, 12.0f));
        if (PdfSpreadVisible()) {
            ZoomFromPdfSpread(multiplier, pdfZoomScrubAnchor_);
            return;
        }
        if (multiplier <= 1.0f) {
            ResetPdfZoomToFit();
            return;
        }
        pdfRuntime_.ClearPagePlacement();
        if (pdfZoomScrubSpreadAnchor_ && pdfZoomScrubSpreadAnchor_->first == pdfRuntime_.PageIndex()) {
            auto placement = pdfZoomScrubSpreadAnchor_->second;
            placement.fitMultiplier = std::min(multiplier, std::max(1.0f, 32.0f / FitScale()));
            ApplyPdfPagePlacement(placement);
            UpdateToolbarState();
            InvalidateImageViewport();
            return;
        }
        pdfRuntime_.SetSpread(false);
        pdfRuntime_.SetWheelRemainder(0);
        const float fit = FitScale();
        const float targetScale = std::min(fit * multiplier, std::max(fit, 32.0f));

        actualZoom_ = targetScale;
        zoomTarget_ = targetScale;
        pdfRuntime_.SetZoom(targetScale);
        fitMode_ = false;
        pdfRuntime_.SetFit(false);
        ClampPan();
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void EndPdfZoomScrub(bool releaseCapture = true) {
        if (!pdfRuntime_.ZoomScrubbing()) return;
        pdfRuntime_.SetZoomScrubbing(false);
        pdfZoomScrubSpreadAnchor_.reset();
        if (releaseCapture && GetCapture() == pdfZoomRatioButton_) ReleaseCapture();
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        UpdateToolbarState();
        MaybeUpgradePdfPreviewForZoom();
    }

    void ResetPdfZoomToFit() {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive()) return;
        SetPdfFitTransform();
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void SetPdfFitTransform() {
        if (zoomAnimating_) {
            StopSmoothZoomTicker();
            KillTimer(hwnd_, kZoomDetailDebounceTimerId);
            zoomAnimating_ = zoomEaseInOut_ = false;
            ResumeSpeculativePrefetchAfterViewportInteraction();
        }
        pdfRuntime_.ClearPagePlacement();
        if (pdfRuntime_.Spread() && pdfSpreadButton_) InvalidateRect(pdfSpreadButton_, nullptr, FALSE);
        pdfRuntime_.SetSpread(false);
        pdfRuntime_.SetFit(true);
        pdfRuntime_.SetZoom(1.0f);
        fitMode_ = true;
        actualZoom_ = zoomTarget_ = 1.0f;
        panX_ = panY_ = 0.0f;
        ClearPdfRegionTile(true);
        pdfNeighborTextures_ = {};
        ResetOverscrollRuntime(false);
    }

    const fasticc::EditSessionState& CurrentEditSessionState() const noexcept {
        return editWorkspaceRuntime_.Session().State();
    }

    static bool EditStateRequestsRestore(const fasticc::EditSessionState& state) {
        const bool enabled = state.autoOptimize.intentValid
            ? state.autoOptimize.intent.enabled : state.autoOptimize.enabled;
        return (enabled && state.autoOptimize.planValid &&
            state.autoOptimize.plan.restoreEngineActive) ||
            (state.renderBaseState && EditStateRequestsRestore(*state.renderBaseState));
    }

    static bool CanonicalRestoreInput(const fasticc::EditSessionState& state) {
        const bool enabled = state.autoOptimize.intentValid
            ? state.autoOptimize.intent.enabled : state.autoOptimize.enabled;
        return !state.renderBaseState && state.mask.chromaOperations.empty() &&
            enabled && state.autoOptimize.planValid &&
            state.autoOptimize.plan.restoreEngineActive;
    }

    fasticc::RestoreArtifactKey CurrentRestoreArtifactKey() const noexcept {
        // Existing document and source-preview lifetime are separate key fields.
        // SDK components are canonical; slider strengths only affect composition.
        return fasticc::RestoreArtifactCache::MakeKey(
            editWorkspaceRuntime_.Document().Id().value, editWorkspaceRuntime_.ContextEpoch(),
            fasticc::kRestoreArtifactEngineVersion, 1.0f, 1.0f, 1.0f);
    }

    bool PresentEditRegionPreview(const std::shared_ptr<DecodedImage>& image,
        fasticc::PreviewRegion region, const D2D1_RECT_F& destination) {
        if (!renderTarget_ || !bitmap_ || !image || image->displayPixels.empty()) return false;
        ID2D1Bitmap* prepared = nullptr;
        const auto properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (FAILED(renderTarget_->CreateBitmap(D2D1::SizeU(image->width, image->height),
                image->displayPixels.data(), image->width * 4u, properties, &prepared))) return false;
        SafeRelease(editRegionBitmap_);
        editRegionBitmap_ = prepared;
        editRegionImage_ = image;
        editRegionSource_ = region;
        editRegionDestination_ = destination;
        InvalidateImageViewport();
        return true;
    }

    void StoreEditSessionGpuFrame(const std::wstring& gpuKey) {
        if (!bitmap_ || !currentImage_) return;
        if (!normalTiledPresentation_.Valid()) {
            fasticc::GpuFrameEntry entry{};
            entry.bitmap = bitmap_;
            entry.bitmap->AddRef();
            entry.width = currentImage_->width;
            entry.height = currentImage_->height;
            entry.bytes = static_cast<std::size_t>(entry.width) * entry.height * 4u;
            entry.payloadBinding = currentImage_;
            entry.displayProxy = currentImage_->displayProxy;
            entry.sourceWidth = currentImage_->sourceWidth;
            entry.sourceHeight = currentImage_->sourceHeight;
            entry.maximumDecodedEdge = currentImage_->maximumDecodedEdge;
            entry.fromPsdPreview = currentImage_->fromPsdPreview;
            entry.fromRawPreview = currentImage_->fromRawPreview;
            entry.usedEmbeddedIcc = currentImage_->usedEmbeddedIcc;
            entry.ignoredBrokenIcc = currentImage_->ignoredBrokenIcc;
            entry.displayPrepared = !currentImage_->displayPixels.empty() ||
                currentImage_->displayColor.state == fasticc::ColorState::DisplayPrepared;
            imageCache_.StoreGpuFrame(LogicalCacheKey(gpuKey), entry,
                [](ID2D1Bitmap* value) { SafeRelease(value); });
        }
        imageCache_.SetCurrentCachePath(LogicalCacheKey(gpuKey));
    }

    bool PresentEditSessionPreview(std::shared_ptr<DecodedImage> preview,
        const std::wstring& gpuKey, bool cacheable) {
        if (!preview) return false;
        if (preview->displayPixels.empty() && !RefreshDisplayPixels(*preview)) {
            preview->displayPixels = preview->srgbPixels;
        }
        editWorkspaceRuntime_.RecalculateRenderedPreviewCacheBytes();
        fasticc::GpuFrameEntry resident{};
        const bool reused = cacheable &&
            imageCache_.TouchGpuFrame(LogicalCacheKey(gpuKey), resident) && resident.bitmap &&
            resident.payloadBinding.lock() && fasticc::MatchesGpuFramePayload(resident, preview);
        ID2D1Bitmap* preparedBitmap = nullptr;
        D2dTiledPresentation preparedTiles;
        if (reused) {
            resident.bitmap->AddRef();
            preparedBitmap = resident.bitmap;
        } else if (FAILED(PrepareD2dPresentation(preview, &preparedBitmap, preparedTiles)) || !preparedBitmap) {
            SafeRelease(preparedBitmap);
            // LastGood remains a complete CPU/GPU pair. Failed uploads cannot
            // publish pixels for which no drawable resource exists.
            return false;
        }
        const std::uint32_t prevPreviewW = currentImage_ ? currentImage_->width : 0u;
        const std::uint32_t prevPreviewH = currentImage_ ? currentImage_->height : 0u;
        editorCanvasScrubProjectionActive_ = false;
        editorCanvasPresentedImage_.reset();
        ReleaseCurrentImagePresentation();
        currentImage_ = std::move(preview);
        currentImageMatchesSource_ = false;
        bitmap_ = preparedBitmap;
        normalTiledPresentation_ = std::move(preparedTiles);
        currentBitmapPayload_ = currentImage_;
        if (editWorkspaceRuntime_.Session().Active() && editActiveTool_!=fasticc::EditTool::CropTransform) {
            annotationProjectionContext_=editWorkspaceRuntime_.ContextEpoch();
            annotationProjectionCrop_=CurrentEditSessionState().crop;
            annotationProjectionBase_=CurrentEditSessionState().renderBaseState;
        }
        if (ConfirmedCropAwaitingPreview()) {
            pendingConfirmedCropVersion_ = pendingConfirmedCropContext_ = 0u;
            StopSmoothZoomTicker();
            zoomAnimating_ = zoomEaseInOut_ = false;
            fitMode_ = true;
            actualZoom_ = zoomTarget_ = 1.0f;
            panX_ = panY_ = 0.0f;
        }
        if (cacheable && bitmap_ && !reused) StoreEditSessionGpuFrame(gpuKey);
        else if (cacheable && bitmap_) imageCache_.SetCurrentCachePath(LogicalCacheKey(gpuKey));
        KeepCanvasExpansionFit();
        if (editActiveTool_ == fasticc::EditTool::CropTransform) {
            if (preservePendingCropOverlayOnce_ && currentImage_ && prevPreviewW && prevPreviewH) {
                preservePendingCropOverlayOnce_ = false;
                if (cropHasSelection_ && (prevPreviewW != currentImage_->width || prevPreviewH != currentImage_->height)) {
                    const float sx = static_cast<float>(currentImage_->width) / prevPreviewW;
                    const float sy = static_cast<float>(currentImage_->height) / prevPreviewH;
                    cropRectImage_ = D2D1::RectF(cropRectImage_.left * sx, cropRectImage_.top * sy,
                        cropRectImage_.right * sx, cropRectImage_.bottom * sy);
                }
                UpdateCropDimensionsDisplay();
            } else {
                preservePendingCropOverlayOnce_ = false;
                RestoreEditorCropOverlayFromState();
            }
        } else {
            preservePendingCropOverlayOnce_ = false;
        }
        if (pendingRotationVisualDirection_ != 0 &&
            SamePath(pendingRotationVisualPath_, editWorkspaceRuntime_.SourcePath()))
            StartRotationVisualAnimation(pendingRotationVisualDirection_ > 0);
        RefreshEditInspectionAfterMutation();
        InvalidateImageViewport();
        return true;
    }

    void HandleRestorePreviewTerminal(std::uint64_t generation) {
        if (pendingRestorePreviewToken_.generation != generation) return;
        editWorkspaceRuntime_.CompleteRestoreRequest(pendingRestorePreviewToken_);
        pendingRestorePreviewToken_ = {};
        lastRestorePreviewStatus_ = fasticc::RestoreSdkRunStatus::Failed;
        if (editorCanvasScrubProjectionActive_) {
            editorCanvasScrubProjectionActive_ = false;
            InvalidateImageViewport();
        }
        if (IsChromaMode() && chromaSessionUsesDocument_ && !chromaWorkingImage_) {
            chromaBusy_ = false;
            UpdateToolbarState();
        }
        ShowToast(L"自动优化后台结果未能交付；可再次调整或重试。", fasticc::UiToastKind::WarningOrError);
    }

    void HandleRestorePreviewReady(std::unique_ptr<RestorePreviewAsyncResult> result) {
        if (!result) return;
        const ULONGLONG readyStartedAt = GetTickCount64();
        // A failed execution without pixels may settle the current request
        // and report its error even when an exception prevented the final
        // file query. Pixel/cache commits still require verified source data.
        const bool terminalFailure = !result->image &&
            result->execution.restoreStatus == fasticc::RestoreSdkRunStatus::Failed;
        bool current = (result->sourceVerified || terminalFailure) &&
            editWorkspaceRuntime_.CanCommitRestore(result->token, result->sourcePath) &&
            editWorkspaceRuntime_.IsPreviewCurrent(result->previewGeneration, result->contextEpoch,
                result->sourceIdentity, result->documentId, result->stateVersion);
        if (result->annotationGestureDraftPreview)
            current = current && redactGestureActive_ && NeedsEditorAnnotationGesturePreview() &&
                editorAnnotationGesturePreviewActive_ && redactGestureStartVersion_==result->stateVersion;
        const bool interactive = result->interactionEpoch != 0u;
        if (interactive) current = result->sourceVerified &&
            editWorkspaceRuntime_.CanCommitInteractivePreview(result->token, result->interactionEpoch,
                result->sourcePath, result->sourceIdentity, result->documentId, result->contextEpoch);
        // Older complete frames may still be useful during the same gesture.
        // Failures must belong to the exact active request; a superseded render
        // can return no pixels simply because its work was cancelled.
        if (!result->image) current = current &&
            result->execution.restoreStatus != fasticc::RestoreSdkRunStatus::Cancelled &&
            editWorkspaceRuntime_.CanCommitRestore(result->token, result->sourcePath);
        bool viewMismatch = current && result->monitorProfile != monitorProfilePath_;
        current = current && !viewMismatch;
        if (result->interactiveEdge != 0u) {
            const RECT viewport = ImageViewportRect();
            const bool viewportMatches = (result->regionPreview ?
                (!fitMode_ && SamePreviewDestination(result->viewDestination, DestinationRect())) : fitMode_) &&
                result->viewportWidth == static_cast<UINT>(std::max<LONG>(1, viewport.right - viewport.left)) &&
                result->viewportHeight == static_cast<UINT>(std::max<LONG>(1, viewport.bottom - viewport.top));
            viewMismatch = viewMismatch || (current && !viewportMatches);
            current = current && viewportMatches;
        }
        if (current && result->sourceIdentity.valid) {
            const auto known = CachedFolderIdentity(result->sourcePath);
            current = !known.valid || SameFileIdentity(result->sourceIdentity, known);
        }
        if (fasticc::VerboseDiagnosticsEnabled()) {
            const auto imageBytes = [](const auto& image) -> std::uint64_t {
                return image ? static_cast<std::uint64_t>(image->srgbPixels.size()) : 0u;
            };
            fasticc::AppendDiagnosticLogVerbose(
                L"AUTO_OPT_PROFILE",
                L"stage=restore-ready route=edit-workspace"
                L" request=" + std::to_wstring(result->token.requestId) +
                L" state=" + std::to_wstring(result->stateVersion) +
                L" document=" + std::to_wstring(result->documentId.value) +
                L" context=" + std::to_wstring(result->contextEpoch) +
                L" readyMs=" + std::to_wstring(GetTickCount64() - readyStartedAt) +
                L" restoreMs=" + std::to_wstring(result->execution.restoreDiagnostics.totalMs) +
                L" status=" + std::to_wstring(static_cast<unsigned int>(result->execution.restoreStatus)) +
                L" degraded=" + std::to_wstring(result->execution.restoreDegraded ? 1 : 0) +
                L" artifactEligible=" + std::to_wstring(result->execution.restoreArtifactEligible ? 1 : 0) +
                L" current=" + std::to_wstring(current ? 1 : 0) +
                L" sourceVerified=" + std::to_wstring(result->sourceVerified ? 1 : 0) +
                L" imageBytes=" + std::to_wstring(imageBytes(result->image)) +
                L" luminanceBytes=" + std::to_wstring(imageBytes(result->execution.restoreLuminance)) +
                L" colorBytes=" + std::to_wstring(imageBytes(result->execution.restoreColor)));
        }
        if (editWorkspaceRuntime_.CompleteRestoreRequest(result->token) &&
            pendingRestorePreviewToken_.generation == result->token.generation) {
            pendingRestorePreviewToken_ = {};
        }
        if (!current) {
            if (viewMismatch && !shuttingDown_.load(std::memory_order_acquire)) RefreshEditSessionPreview();
            return;
        }
        lastRestorePreviewStatus_ = result->execution.restoreStatus;
        const bool preparingQuickChroma = result->chromaInputEdge != 0u &&
            IsChromaMode() && chromaSessionUsesDocument_ && !chromaWorkingImage_;
        if (preparingQuickChroma) chromaBusy_ = false;
        if (!result->image) {
            if (editorCanvasScrubProjectionActive_) {
                editorCanvasScrubProjectionActive_ = false;
                InvalidateImageViewport();
            }
            if (preparingQuickChroma) UpdateToolbarState();
            if (!result->error.empty() &&
                result->execution.restoreStatus != fasticc::RestoreSdkRunStatus::Cancelled) {
                fasticc::AppendDiagnosticLog(L"EDIT_PREVIEW", L"failed request=" +
                    std::to_wstring(result->token.requestId) + L" error=" + result->error);
                ShowToast(result->error, fasticc::UiToastKind::WarningOrError);
            }
            return;
        }
        const bool successfulExecution = !interactive && !result->execution.restoreDegraded &&
            result->execution.restoreStatus == fasticc::RestoreSdkRunStatus::Success;
        const bool transientDraft = result->canvasDraftPreview || result->annotationGestureDraftPreview;
        const bool cacheable = successfulExecution && !transientDraft && result->chromaInputEdge == 0u;
        if (successfulExecution && !transientDraft && result->execution.restoreArtifactEligible) {
            const auto ref = restoreArtifactCache_.Store(result->artifactKey,
                result->execution.restoreLuminance, result->execution.restoreColor);
            if (ref.Valid()) editWorkspaceRuntime_.Session().AttachRestoreRuntimeMetadata(
                ref, result->execution.restoreDiagnostics);
        }
        if (result->prepareMaskInput && editWorkspaceRuntime_.Active() &&
            editActiveTool_ == fasticc::EditTool::Mask) {
            chromaSessionBaseline_ = std::move(result->maskBaseline);
            chromaWorkingImage_ = std::move(result->maskWorking);
            chromaSessionOriginal_ = chromaWorkingImage_;
            // Refresh the native control state when the asynchronous inputs
            // become available, just as the standalone Chroma path does.
            UpdateChromaControlTexts();
            UpdateToolbarState();
        }
        if (cacheable) {
            editWorkspaceRuntime_.StoreRenderedPreview(result->previewKey, result->image);
            editWorkspaceRuntime_.StoreColorTogglePreview(
                result->sessionSnapshot, result->renderOptions, result->effectiveCmyk,
                result->image, &fasticc::PersistentEquivalent);
        }
        const ULONGLONG presentStartedAt = GetTickCount64();
        const bool presented = result->regionPreview
            ? PresentEditRegionPreview(result->image, result->sourceRegion, result->viewDestination)
            : PresentEditSessionPreview(std::move(result->image), result->gpuKey, cacheable);
        if (presented && !result->regionPreview && !result->annotationGestureDraftPreview)
            RecordCanvasPresentedFrame(result->sessionSnapshot, result->renderOptions);
        else if (!presented && result->canvasDraftPreview && editorCanvasScrubProjectionActive_) {
            editorCanvasScrubProjectionActive_ = false;
            InvalidateImageViewport();
        }
        if (presented && !transientDraft) {
            ClearPendingSolidRedactOverlaysThrough(result->stateVersion);
        } else if (presented && result->annotationGestureDraftPreview && !result->regionPreview && currentImage_) {
            lastPresentedAnnotationGesturePreview_.valid = true;
            lastPresentedAnnotationGesturePreview_.eligibleForCache =
                !result->execution.restoreDegraded &&
                result->execution.restoreStatus == fasticc::RestoreSdkRunStatus::Success &&
                result->sourceVerified && result->chromaInputEdge == 0u;
            lastPresentedAnnotationGesturePreview_.image = currentImage_;
            lastPresentedAnnotationGesturePreview_.snapshot = result->sessionSnapshot;
            lastPresentedAnnotationGesturePreview_.renderOptions = result->renderOptions;
            lastPresentedAnnotationGesturePreview_.documentId = result->documentId;
            lastPresentedAnnotationGesturePreview_.contextEpoch = result->contextEpoch;
            lastPresentedAnnotationGesturePreview_.sourceIdentity = result->sourceIdentity;
            lastPresentedAnnotationGesturePreview_.monitorProfile = result->monitorProfile;
            lastPresentedAnnotationGesturePreview_.effectiveCmyk = result->effectiveCmyk;
            lastPresentedAnnotationGesturePreview_.artifactKey = result->artifactKey;
            lastPresentedAnnotationGesturePreview_.restoreArtifactEligible =
                result->execution.restoreArtifactEligible;
            lastPresentedAnnotationGesturePreview_.restoreLuminance = result->execution.restoreLuminance;
            lastPresentedAnnotationGesturePreview_.restoreColor = result->execution.restoreColor;
            lastPresentedAnnotationGesturePreview_.restoreDiagnostics = result->execution.restoreDiagnostics;
        }
        if (preparingQuickChroma) {
            if (presented && successfulExecution) {
                chromaSessionBaseline_ = result->maskBaseline ? std::move(result->maskBaseline) : currentImage_;
                chromaWorkingImage_ = result->maskWorking ? std::move(result->maskWorking) : currentImage_;
                chromaSessionOriginal_ = chromaWorkingImage_;
            }
            UpdateChromaControlTexts();
            UpdateToolbarState();
        }
        if (presented) editWorkspaceRuntime_.MarkPreviewPresented(result->token);
        const auto& presentedImage = result->regionPreview ? editRegionImage_ : currentImage_;
        fasticc::AppendDiagnosticLogVerbose(L"AUTO_OPT_PROFILE",
            L"stage=preview-present request=" + std::to_wstring(result->token.requestId) +
            L" queuedQpc=" + std::to_wstring(result->queuedQpc) +
            L" image=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(presentedImage.get())) +
            L" width=" + std::to_wstring(presentedImage ? presentedImage->width : 0u) +
            L" height=" + std::to_wstring(presentedImage ? presentedImage->height : 0u) +
            L" state=" + std::to_wstring(result->stateVersion) +
            L" document=" + std::to_wstring(result->documentId.value) +
            L" context=" + std::to_wstring(result->contextEpoch) +
            L" roi=" + std::to_wstring(result->regionPreview ? 1 : 0) +
            L" interactive=" + std::to_wstring(interactive ? 1 : 0) +
            L" inputWidth=" + std::to_wstring(result->inputWidth) +
            L" inputHeight=" + std::to_wstring(result->inputHeight) +
            L" renderMs=" + std::to_wstring(result->renderMs) +
            L" iccMs=" + std::to_wstring(result->iccMs) +
            L" presentMs=" + std::to_wstring(GetTickCount64() - presentStartedAt) +
            L" totalMs=" + std::to_wstring(GetTickCount64() - result->queuedAt) +
            L" presented=" + std::to_wstring(presented ? 1 : 0));
        if (result->execution.restoreDegraded) ShowToast(result->error.empty()
            ? L"自动优化暂不可用，当前显示源图预览；保存优化结果前请重试。" : result->error,
            fasticc::UiToastKind::WarningOrError);
    }

    void DrainRestorePreviewCompletions() {
        while (auto result = editWorkspacePreparedMailbox_.TakeOldest())
            HandleEditWorkspacePrepared(result.release());
        while (auto result = restorePreviewMailbox_.TakeOldest()) {
            HandleRestorePreviewReady(std::move(result));
        }
        const auto terminal = restorePreviewTerminalGeneration_.exchange(0u, std::memory_order_acq_rel);
        if (terminal) HandleRestorePreviewTerminal(terminal);
        editWorkspaceRuntime_.ReapFinishedRecipePreviewWorkers();
    }

    void CloseEditPreviewMailboxes() {
        // Retain results under the existing Viewer owner until all producers
        // have joined. Repeated WM_CLOSE/DESTROY/destructor calls are harmless.
        auto previews = restorePreviewMailbox_.CloseAndTake();
        retiredEditPreviews_.merge(previews);
        auto preparations = editWorkspacePreparedMailbox_.CloseAndTake();
        retiredEditPreparations_.merge(preparations);
    }

    bool StartRestorePreview(const fasticc::EditSessionState& snapshot,
        fasticc::EditSessionRenderOptions options,
        const fasticc::RenderedPreviewCacheKey& previewKey, const std::wstring& gpuKey,
        bool prepareMaskInput = false, bool canvasDraftPreview = false, bool annotationGestureDraftPreview = false) {
        auto result = std::make_unique<RestorePreviewAsyncResult>();
        result->canvasDraftPreview = canvasDraftPreview;
        result->annotationGestureDraftPreview = annotationGestureDraftPreview;
        const bool transientDraft = canvasDraftPreview || annotationGestureDraftPreview;
        result->queuedAt = GetTickCount64();
        result->queuedQpc = fasticc::QueryPerformanceTicks();
        result->interactionEpoch = transientDraft ? 0u : editWorkspaceRuntime_.CurrentPreviewInteraction();
        result->prepareMaskInput = prepareMaskInput;
        if (IsChromaMode() && chromaSessionUsesDocument_ && !chromaWorkingImage_)
            result->chromaInputEdge = std::max<UINT>(1u, CurrentInteractiveProxyEdge());
        result->contextEpoch = editWorkspaceRuntime_.ContextEpoch();
        result->token = editWorkspaceRuntime_.BeginRestoreRequest(result->contextEpoch);
        result->previewGeneration = editWorkspaceRuntime_.NextPreviewGeneration();
        result->stateVersion = editWorkspaceRuntime_.Session().StateVersion();
        result->documentId = editWorkspaceRuntime_.Document().Id();
        result->sourceIdentity = editWorkspaceRuntime_.SourceIdentity();
        result->sourcePath = editWorkspaceRuntime_.SourcePath();
        result->monitorProfile = monitorProfilePath_;
        result->previewKey = previewKey;
        result->gpuKey = gpuKey;
        result->artifactKey = CurrentRestoreArtifactKey();
        result->sessionSnapshot = snapshot;
        result->renderOptions = options;
        const auto origColorPreview = editWorkspaceRuntime_.OriginalPreview();
        const bool origColorCmyk = origColorPreview && origColorPreview->sourceCmyk;
        result->effectiveCmyk = snapshot.convertToCmyk
            ? true : (snapshot.convertToRgb ? false : origColorCmyk);
        const auto original = editWorkspaceRuntime_.OriginalPreview();
        const auto interactionInput = transientDraft ? nullptr : PrepareEditorInteractionInput(snapshot);
        if (interactionInput) {
            const RECT viewport = ImageViewportRect();
            result->viewportWidth = static_cast<UINT>(std::max<LONG>(1, viewport.right - viewport.left));
            result->viewportHeight = static_cast<UINT>(std::max<LONG>(1, viewport.bottom - viewport.top));
            result->interactiveEdge = interactionInput->maximumEdge;
            result->regionPreview = !fitMode_;
            result->sourceRegion = interactionInput->region;
            result->viewDestination = DestinationRect();
        }
        const auto token = result->token;
        const auto interactionEpoch = result->interactionEpoch;
        const bool restoreMiss = EditStateRequestsRestore(snapshot) && !options.restoreLuminance;
        const DWORD controlledDelay = ControlledGuiValidationMode()
            ? controlledRestoreDelayMs_.load(std::memory_order_acquire) : 0u;
        const bool controlledExecutionFailure = ControlledGuiValidationMode() &&
            controlledRestoreExecutionFailure_.load(std::memory_order_acquire);
        pendingRestorePreviewToken_ = token;
        fasticc::AppendDiagnosticLogVerbose(L"AUTO_OPT_PROFILE",
            L"stage=preview-queue request=" + std::to_wstring(token.requestId) +
            L" state=" + std::to_wstring(result->stateVersion) +
            L" document=" + std::to_wstring(result->documentId.value) +
            L" context=" + std::to_wstring(result->contextEpoch) +
            L" interactive=" + std::to_wstring(interactionEpoch != 0u ? 1 : 0));
        try {
            editWorkspaceRuntime_.StartLatestPreviewWorker(
                [this, original, interactionInput, snapshot, options, result = std::move(result), token, interactionEpoch, controlledDelay, controlledExecutionFailure]() mutable {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    const auto cancelled = [this, token, interactionEpoch]() {
                        return shuttingDown_.load(std::memory_order_acquire) ||
                            !editWorkspaceRuntime_.IsPreviewWorkCurrent(token, interactionEpoch);
                    };
                    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                    IWICImagingFactory* factory = nullptr;
                    if (SUCCEEDED(com)) CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                        CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
                    try {
                        if (controlledExecutionFailure) throw std::bad_alloc{};
                        const auto before = result->sourcePath.empty() ? FileIdentityRecord{} :
                            QueryFileIdentity(result->sourcePath, fasticc::FileIdentityQuerySite::DecodeBefore);
                        if (controlledDelay != 0u) {
                            const ULONGLONG deadline = GetTickCount64() + controlledDelay;
                            while (GetTickCount64() < deadline && !cancelled()) Sleep(5u);
                        }
                        const ULONGLONG renderStartedAt = GetTickCount64();
                        std::shared_ptr<const DecodedImage> renderInput = original;
                        if (interactionInput) {
                            renderInput = interactionInput->Resolve([this, interactionEpoch] {
                                return shuttingDown_.load(std::memory_order_acquire) ||
                                    !editWorkspaceRuntime_.IsPreviewInteractionCurrent(interactionEpoch);
                            });
                        }
                        if (cancelled()) renderInput.reset();
                        result->inputWidth = renderInput ? renderInput->width : 0u;
                        result->inputHeight = renderInput ? renderInput->height : 0u;
                        result->image = renderInput ? fasticc::RenderEditSession(*renderInput, snapshot, options,
                            cancelled, &result->error, &restoreExecutionService_, &result->execution) : nullptr;
                        if (result->image && snapshot.convertToCmyk && !cancelled()) {
                            const HRESULT cmykHr = ApplySessionCmykConversionToRenderedImage(
                                factory, *result->image, cancelled);
                            if (FAILED(cmykHr)) {
                                result->image.reset();
                                result->execution.restoreStatus = cancelled()
                                    ? fasticc::RestoreSdkRunStatus::Cancelled
                                    : fasticc::RestoreSdkRunStatus::Failed;
                                if (result->error.empty() && !cancelled()) {
                                    result->error = L"无法转换为 CMYK，未找到可用配置文件或色彩转换失败。";
                                }
                            }
                        } else if (result->image && snapshot.convertToRgb && !cancelled()) {
                            result->image->sourceCmyk = false;
                        }
                        if (result->image && result->chromaInputEdge != 0u) {
                            if (result->execution.restoreDegraded) result->image.reset();
                            else if (std::max(result->image->width, result->image->height) > result->chromaInputEdge)
                                result->image = fasticc::BuildPreviewProxy(*result->image,
                                    result->chromaInputEdge, cancelled, false);
                            if (result->image && !result->prepareMaskInput && snapshot.matte.enabled && original) {
                                // Re-entering Quick Chroma on an already-matted session must still
                                // sample transparent pixels rather than the baked background colour.
                                auto baselineState = snapshot;
                                auto workingState = snapshot;
                                fasticc::ClearSessionMasks(baselineState);
                                workingState.matte = {};
                                auto maskOptions = options;
                                if (result->execution.restoreArtifactEligible) {
                                    maskOptions.restoreLuminance = result->execution.restoreLuminance;
                                    maskOptions.restoreColor = result->execution.restoreColor;
                                }
                                fasticc::EditSessionRenderResult maskExecution{};
                                auto maskWorking = fasticc::RenderEditSession(*original,
                                    workingState, maskOptions, cancelled, &result->error,
                                    &restoreExecutionService_, &maskExecution);
                                auto maskBaseline = (maskWorking && !maskExecution.restoreDegraded)
                                    ? fasticc::RenderEditSession(*original, baselineState, maskOptions,
                                        cancelled, &result->error, &restoreExecutionService_, &maskExecution)
                                    : nullptr;
                                if (maskWorking && maskBaseline && !maskExecution.restoreDegraded) {
                                    if (std::max(maskWorking->width, maskWorking->height) > result->chromaInputEdge) {
                                        maskWorking = fasticc::BuildPreviewProxy(*maskWorking,
                                            result->chromaInputEdge, cancelled, false);
                                    }
                                    if (std::max(maskBaseline->width, maskBaseline->height) > result->chromaInputEdge) {
                                        maskBaseline = fasticc::BuildPreviewProxy(*maskBaseline,
                                            result->chromaInputEdge, cancelled, false);
                                    }
                                    result->maskWorking = std::move(maskWorking);
                                    result->maskBaseline = std::move(maskBaseline);
                                }
                            }
                        }
                        result->renderMs = GetTickCount64() - renderStartedAt;
                        if (result->image && result->prepareMaskInput) {
                            // Mask sampling needs the pre-crop/pre-annotation input,
                            // including Restore in prior semantic groups. Keep every
                            // SDK miss on this existing owner-qualified worker.
                            auto baselineState = snapshot;
                            auto workingState = snapshot;
                            fasticc::ClearSessionMasks(baselineState);
                            baselineState.crop = {};
                            baselineState.annotation = {};
                            workingState.crop = {};
                            workingState.annotation = {};
                            workingState.matte = {};
                            auto maskOptions = options;
                            maskOptions.applyCropTransform = false;
                            maskOptions.applyAnnotations = false;
                            if (result->execution.restoreArtifactEligible) {
                                maskOptions.restoreLuminance = result->execution.restoreLuminance;
                                maskOptions.restoreColor = result->execution.restoreColor;
                            }
                            fasticc::EditSessionRenderResult maskExecution{};
                            result->maskBaseline = fasticc::RenderEditSession(*original,
                                baselineState, maskOptions, cancelled, &result->error,
                                &restoreExecutionService_, &maskExecution);
                            if (result->maskBaseline && !maskExecution.restoreDegraded) {
                                result->maskWorking = fasticc::RenderEditSession(*original,
                                    workingState, maskOptions, cancelled, &result->error,
                                    &restoreExecutionService_, &maskExecution);
                            }
                            if (!result->maskBaseline || !result->maskWorking ||
                                maskExecution.restoreDegraded) {
                                result->image.reset();
                                result->execution.restoreStatus = cancelled()
                                    ? fasticc::RestoreSdkRunStatus::Cancelled
                                    : (maskExecution.restoreStatus != fasticc::RestoreSdkRunStatus::Success
                                        ? maskExecution.restoreStatus : fasticc::RestoreSdkRunStatus::Failed);
                                if (result->error.empty() && !cancelled())
                                    result->error = L"无法准备抠像输入，请重新选择抠像工具后重试。";
                            }
                        }
                        if (result->image && !cancelled()) {
                            const ULONGLONG iccStartedAt = GetTickCount64();
                            const HRESULT displayHr = ConvertSrgbPixelsForMonitor(factory,
                                result->image->width, result->image->height, result->image->srgbPixels,
                                result->monitorProfile, result->image->displayPixels, cancelled,
                                &result->image->displayColor);
                            if (FAILED(displayHr) && !cancelled()) {
                                result->image->displayPixels = result->image->srgbPixels;
                                result->image->displayColor = {fasticc::ColorState::DisplayPrepared,
                                    fasticc::ColorEncoding::SRGB, {fasticc::ColorProfileKind::StandardSRGB, "sRGB"}};
                            }
                            result->iccMs = GetTickCount64() - iccStartedAt;
                        }
                        const auto after = result->sourcePath.empty() ? FileIdentityRecord{} :
                            QueryFileIdentity(result->sourcePath, fasticc::FileIdentityQuerySite::DecodeAfter);
                        result->sourceVerified = result->sourcePath.empty() ||
                            (before.valid && after.valid && result->sourceIdentity.valid &&
                             SameFileIdentity(before, result->sourceIdentity) && SameFileIdentity(before, after));
                    } catch (...) {
                        result->image.reset();
                        result->maskBaseline.reset();
                        result->maskWorking.reset();
                        result->execution.restoreStatus = fasticc::RestoreSdkRunStatus::Failed;
                        result->error = L"编辑预览后台执行失败。";
                    }
                    if (!result->image && cancelled()) {
                        result->execution.restoreStatus = fasticc::RestoreSdkRunStatus::Cancelled;
                        result->error.clear();
                    }
                    SafeRelease(factory);
                    ClearWorkerColorContextCache();
                    if (SUCCEEDED(com)) CoUninitialize();
                    const auto publication = restorePreviewMailbox_.PublishRetained(std::move(result),
                        [this](std::uintptr_t id) {
                            return !controlledRestorePostFailure_.load(std::memory_order_acquire) &&
                                PostMessageW(hwnd_, kMessageRestorePreviewReady,
                                    static_cast<WPARAM>(id), 0) != FALSE;
                        });
                    if (publication.id && !publication.posted &&
                        !controlledRestorePostFailure_.load(std::memory_order_acquire)) {
                        SignalUiTerminalMessage(kMessageRestorePreviewReady,
                            static_cast<WPARAM>(publication.id), 0);
                    }
                    if (!publication.id && !shuttingDown_.load(std::memory_order_acquire)) {
                        auto previous = restorePreviewTerminalGeneration_.load(std::memory_order_acquire);
                        while (previous < token.generation &&
                            !restorePreviewTerminalGeneration_.compare_exchange_weak(
                                previous, token.generation, std::memory_order_acq_rel)) {}
                        PostMessageW(hwnd_, kMessageRestorePreviewReady, 0,
                            static_cast<LPARAM>(token.generation));
                    }
                });
            if (restoreMiss) ++restorePreviewMisses_;
            return true;
        } catch (...) {
            editWorkspaceRuntime_.CompleteRestoreRequest(token);
            pendingRestorePreviewToken_ = {};
            ShowToast(L"无法启动自动优化后台任务。", fasticc::UiToastKind::WarningOrError);
            return false;
        }
    }

    bool CanTakeOverLastPresentedAnnotationGesturePreview(
        const fasticc::EditSessionState& snapshot,
        const fasticc::EditSessionRenderOptions& options) const noexcept {
        const auto& draft = lastPresentedAnnotationGesturePreview_;
        if (!draft.valid || !draft.eligibleForCache || !draft.image) return false;
        if (currentImage_.get() != draft.image.get() || !bitmap_ ||
            currentBitmapPayload_.lock().get() != currentImage_.get()) {
            return false;
        }
        if (draft.documentId != editWorkspaceRuntime_.Document().Id() ||
            draft.contextEpoch != editWorkspaceRuntime_.ContextEpoch() ||
            draft.monitorProfile != monitorProfilePath_ ||
            draft.effectiveCmyk != CurrentImageEffectiveCmyk()) {
            return false;
        }
        if (editWorkspaceRuntime_.SourceIdentity().valid &&
            (!draft.sourceIdentity.valid ||
                !SameFileIdentity(draft.sourceIdentity, editWorkspaceRuntime_.SourceIdentity()))) {
            return false;
        }
        if (draft.renderOptions.produceDisplayPixels != options.produceDisplayPixels ||
            draft.renderOptions.applyCropTransform != options.applyCropTransform ||
            draft.renderOptions.applyAnnotations != options.applyAnnotations ||
            draft.renderOptions.boundedCanvasDraftPreview != options.boundedCanvasDraftPreview) {
            return false;
        }
        return fasticc::PersistentEquivalent(draft.snapshot, snapshot);
    }

    bool RefreshEditSessionPreview(bool annotationGestureDraftPreview = false) {
        if (!annotationGestureDraftPreview) {
            editorAnnotationGesturePreviewActive_ = false;
            editorAnnotationGesturePreviewRestore_ = false;
        }
        DrainRestorePreviewCompletions();
        if (!editWorkspaceRuntime_.Session().Active() || !editWorkspaceRuntime_.OriginalPreview()) return false;
        const ULONGLONG refreshStartedAt = GetTickCount64();
        auto snapshot = CurrentEditSessionState();
        if (annotationGestureDraftPreview) {
            if (!redactGestureActive_ || !NeedsEditorAnnotationGesturePreview() ||
                editWorkspaceRuntime_.Session().StateVersion()!=redactGestureStartVersion_ ||
                !BuildEditorAnnotationGesturePreviewState(snapshot.annotation)) {
                RetireEditorAnnotationGesturePreview();
                return false;
            }
            editorAnnotationGesturePreviewActive_ = true;
        }
        const bool canvasDraftPreview = editWorkspaceRuntime_.Active() &&
            editActiveTool_ == fasticc::EditTool::CropTransform && editorCanvasTransformDraft_.has_value() &&
            editWorkspaceRuntime_.Session().IsCanvasTransformDraftCurrent(*editorCanvasTransformDraft_);
        if (canvasDraftPreview) snapshot.crop = editorCanvasTransformDraft_->crop;
        const bool transientDraft = canvasDraftPreview || annotationGestureDraftPreview;
        fasticc::EditSessionRenderOptions options{};
        options.produceDisplayPixels = false;
        options.applyCropTransform = editActiveTool_ != fasticc::EditTool::CropTransform || editorTransformPreviewActive_;
        options.applyAnnotations = true;
        options.boundedCanvasDraftPreview = canvasDraftPreview;
        const auto previewKey = editWorkspaceRuntime_.MakePreviewKey(options);
        const auto gpuKey = editWorkspaceRuntime_.MakeGpuPreviewKey(options);
        const bool prepareMaskInput = editWorkspaceRuntime_.Active() &&
            editActiveTool_ == fasticc::EditTool::Mask && !chromaWorkingImage_;
        const bool prepareQuickChroma = IsChromaMode() && chromaSessionUsesDocument_ && !chromaWorkingImage_;
        if (!transientDraft && !prepareMaskInput && !prepareQuickChroma &&
            CanTakeOverLastPresentedAnnotationGesturePreview(snapshot, options)) {
            auto takenOver = std::move(lastPresentedAnnotationGesturePreview_);
            lastPresentedAnnotationGesturePreview_ = {};
            editWorkspaceRuntime_.CancelPreviewRequest();
            pendingRestorePreviewToken_ = {};
            lastRestorePreviewStatus_ = fasticc::RestoreSdkRunStatus::Success;
            if (takenOver.restoreArtifactEligible && CanonicalRestoreInput(snapshot)) {
                const auto ref = restoreArtifactCache_.Store(takenOver.artifactKey,
                    takenOver.restoreLuminance, takenOver.restoreColor);
                if (ref.Valid()) {
                    editWorkspaceRuntime_.Session().AttachRestoreRuntimeMetadata(
                        ref, takenOver.restoreDiagnostics);
                }
            }
            editWorkspaceRuntime_.StoreRenderedPreview(previewKey, currentImage_);
            editWorkspaceRuntime_.StoreColorTogglePreview(
                snapshot, options, CurrentImageEffectiveCmyk(),
                currentImage_, &fasticc::PersistentEquivalent);
            StoreEditSessionGpuFrame(gpuKey);
            ClearPendingSolidRedactOverlaysThrough(editWorkspaceRuntime_.Session().StateVersion());
            RefreshEditInspectionAfterMutation();
            InvalidateImageViewport();
            return true;
        }
        if (!transientDraft) lastPresentedAnnotationGesturePreview_ = {};
        auto cachedPreview = (transientDraft || prepareMaskInput || prepareQuickChroma)
            ? nullptr : editWorkspaceRuntime_.LookupRenderedPreview(previewKey);
        if (!cachedPreview && !transientDraft && !prepareMaskInput && !prepareQuickChroma) {
            if (auto cachedColor = editWorkspaceRuntime_.LookupColorTogglePreview(
                    snapshot, options, CurrentImageEffectiveCmyk(), &fasticc::PersistentEquivalent)) {
                editWorkspaceRuntime_.StoreRenderedPreview(previewKey, cachedColor);
                cachedPreview = std::move(cachedColor);
            }
        }
        if (auto preview = std::move(cachedPreview)) {
            editWorkspaceRuntime_.CancelPreviewRequest();
            pendingRestorePreviewToken_ = {};
            const ULONGLONG presentStartedAt = GetTickCount64();
            const bool presented = PresentEditSessionPreview(std::move(preview), gpuKey, true);
            if (presented) RecordCanvasPresentedFrame(snapshot, options);
            if (presented && !transientDraft) {
                ClearPendingSolidRedactOverlaysThrough(editWorkspaceRuntime_.Session().StateVersion());
            }
            if (fasticc::VerboseDiagnosticsEnabled()) {
                fasticc::AppendDiagnosticLogVerbose(
                    L"AUTO_OPT_PROFILE",
                    L"stage=interactive-compose route=edit-workspace mode=rendered-cache"
                    L" refreshMs=" + std::to_wstring(GetTickCount64() - refreshStartedAt) +
                    L" presentMs=" + std::to_wstring(GetTickCount64() - presentStartedAt) +
                    L" status=cache-hit degraded=0 artifactEligible=0 cacheable=1"
                    L" image=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(currentImage_.get())) +
                    L" presented=" + std::to_wstring(presented ? 1 : 0));
            }
            return presented;
        }
        if (CanonicalRestoreInput(snapshot)) {
            if (const auto artifact = restoreArtifactCache_.Find(CurrentRestoreArtifactKey())) {
                options.restoreLuminance = artifact->luminance;
                options.restoreColor = artifact->color;
                if (!transientDraft) editWorkspaceRuntime_.Session().AttachRestoreRuntimeMetadata(
                    artifact->ref, snapshot.autoOptimize.restoreDiagnostics);
            }
        }
        if (prepareMaskInput || (EditStateRequestsRestore(snapshot) && !options.restoreLuminance)) {
            if (!editWorkspaceRuntime_.SourcePath().empty() && !editWorkspaceRuntime_.SourceIdentity().valid) {
                ShowToast(L"无法确认源文件身份；请重新加载后再执行自动优化。", fasticc::UiToastKind::WarningOrError);
                return false;
            }
            // Keep the last complete presentation while the owner-qualified miss runs.
            const bool started = StartRestorePreview(snapshot, options, previewKey, gpuKey, prepareMaskInput, canvasDraftPreview, annotationGestureDraftPreview);
            if (fasticc::VerboseDiagnosticsEnabled()) {
                fasticc::AppendDiagnosticLogVerbose(
                    L"AUTO_OPT_PROFILE",
                    L"stage=interactive-compose route=edit-workspace mode=async-dispatch"
                    L" refreshMs=" + std::to_wstring(GetTickCount64() - refreshStartedAt) +
                    L" status=pending degraded=0 artifactEligible=0 cacheable=0"
                    L" started=" + std::to_wstring(started ? 1 : 0));
            }
            return started;
        }
        // Ordinary renders and Restore artifact compositions use the same
        // owner-qualified bounded lane as SDK misses. The UI only snapshots
        // state and presents an accepted complete result.
        return StartRestorePreview(snapshot, options, previewKey, gpuKey, prepareMaskInput, canvasDraftPreview, annotationGestureDraftPreview);
    }

    bool EnsureEditorAutoOptimizePlan() {
        if (!editWorkspaceRuntime_.Active() || !editWorkspaceRuntime_.OriginalPreview()) return false;
        std::wstring reason;
        if (!CurrentAutoOptimizeEligible(&reason)) {
            ShowToast(reason);
            return false;
        }
        auto& autoState = editWorkspaceRuntime_.Session().State().autoOptimize;
        if (autoState.planValid) {
            autoState.enabled = true;
            return true;
        }
        BeginOverlayLease(fasticc::OverlayLeaseKind::PsdEditPrepare, 1u, L"正在分析自动优化…");
        if (hwnd_ && IsWindow(hwnd_)) {
            RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOCHILDREN);
        }
        const ULONGLONG autoOptimizePlanStartedAt = GetTickCount64();
        fasticc::AutoOptimizePlan plan{};
        if (!fasticc::BuildAutoOptimizePlan(*editWorkspaceRuntime_.OriginalPreview(), plan)) {
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PsdEditPrepare);
            ShowToast(L"当前图片无法生成自动优化参数", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        autoState.plan = plan;
        autoState.planValid = true;
        autoState.enabled = true;
        autoState.intent = fasticc::AutoOptimizeIntent{true, 0.80f, 1.0f, 1.0f};
        autoState.intentValid = true;
        autoState.restoreArtifact = plan.restoreArtifact;
        autoState.restoreDiagnostics = plan.restoreDiagnostics;
        if (fasticc::VerboseDiagnosticsEnabled()) {
            const auto& original = *editWorkspaceRuntime_.OriginalPreview();
            const std::uint64_t sourceBytes = static_cast<std::uint64_t>(original.srgbPixels.size()) +
                static_cast<std::uint64_t>(original.displayPixels.size());
            fasticc::AppendDiagnosticLogVerbose(
                L"AUTO_OPT_PROFILE",
                L"stage=restore-plan route=edit-workspace"
                L" sourceBytes=" + std::to_wstring(sourceBytes) +
                L" planMs=" + std::to_wstring(GetTickCount64() - autoOptimizePlanStartedAt) +
                L" restoreMs=" + std::to_wstring(autoState.restoreDiagnostics.totalMs) +
                L" backend=" + std::wstring(autoState.restoreDiagnostics.backend.begin(),
                    autoState.restoreDiagnostics.backend.end()));
        }
        autoState.strength = 0.80f;
        autoState.luminanceStrength = 1.0f;
        autoState.colorStrength = 1.0f;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PsdEditPrepare);
        editWorkspaceRuntime_.Session().Checkpoint(L"自动优化");
        dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        return true;
    }

    static void ApplyFlipToNormalizedCrop(
        float& left, float& top, float& right, float& bottom, float& rotationDegrees,
        bool flipHorizontal, bool flipVertical) noexcept {
        if (flipHorizontal) {
            const float newLeft = 1.0f - right;
            const float newRight = 1.0f - left;
            left = newLeft;
            right = newRight;
            rotationDegrees = -rotationDegrees;
        }
        if (flipVertical) {
            const float newTop = 1.0f - bottom;
            const float newBottom = 1.0f - top;
            top = newTop;
            bottom = newBottom;
            rotationDegrees = -rotationDegrees;
        }
    }

    void MirrorPendingCropSelection(bool horizontal) {
        if (!cropHasSelection_ || !currentImage_) return;
        const float imgW = static_cast<float>(currentImage_->width);
        const float imgH = static_cast<float>(currentImage_->height);
        D2D1_RECT_F r = NormalizeRect(cropRectImage_);
        if (horizontal) {
            cropRectImage_ = D2D1::RectF(imgW - r.right, r.top, imgW - r.left, r.bottom);
        } else {
            cropRectImage_ = D2D1::RectF(r.left, imgH - r.bottom, r.right, imgH - r.top);
        }
        cropRotationDegrees_ = -cropRotationDegrees_;
        UpdateCropDimensionsDisplay();
    }

    // Only the crop tool stages orientation. Browse flip keeps its existing
    // immediate Session command. The draft is a value, not a second owner.
    const fasticc::CropTransformState& EditorCropOrientation() const noexcept {
        if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform &&
            editorTransformSubMode_ == fasticc::CropTransformSubMode::Crop && editorCanvasTransformDraft_ &&
            editWorkspaceRuntime_.Session().IsCanvasTransformDraftCurrent(*editorCanvasTransformDraft_)) {
            return editorCanvasTransformDraft_->crop;
        }
        return CurrentEditSessionState().crop;
    }

    bool SetEditorCropDraftFlips(bool horizontal, bool vertical) {
        if (!CropOverlayInteractive() || !editWorkspaceRuntime_.Active() ||
            !CurrentOperationGate().CanMutateImage().allowed) return false;
        auto& session = editWorkspaceRuntime_.Session();
        if (editorCanvasTransformDraft_ && !session.IsCanvasTransformDraftCurrent(*editorCanvasTransformDraft_)) {
            DiscardEditorCanvasTransformDraft();
            RestoreEditorCropOverlayFromState();
            RefreshEditSessionPreview();
            ShowToast(L"裁剪调整已过期，请重新输入", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        const auto previous = EditorCropOrientation();
        if (previous.flipHorizontal == horizontal && previous.flipVertical == vertical) return true;
        if (!editorCanvasTransformDraft_) editorCanvasTransformDraft_ = session.BeginCanvasTransformDraft();
        if (!editorCanvasTransformDraft_) return false;
        editorCanvasTransformDraft_->crop.flipHorizontal = horizontal;
        editorCanvasTransformDraft_->crop.flipVertical = vertical;
        if (previous.flipHorizontal != horizontal) MirrorPendingCropSelection(true);
        if (previous.flipVertical != vertical) MirrorPendingCropSelection(false);
        if (fasticc::CropStateEqual(editorCanvasTransformDraft_->crop, CurrentEditSessionState().crop))
            editorCanvasTransformDraft_.reset();
        // Retire older orientation renders before presenting the new one.
        editWorkspaceRuntime_.CancelRestoreRequest();
        pendingRestorePreviewToken_ = {};
        preservePendingCropOverlayOnce_ = true;
        RefreshEditSessionPreview();
        UpdateEditorControlTexts();
        UpdateToolbarState();
        InvalidateImageViewport();
        return true;
    }

    void ToggleEditorCropFlip(bool horizontal) {
        const auto crop = EditorCropOrientation();
        SetEditorCropDraftFlips(horizontal ? !crop.flipHorizontal : crop.flipHorizontal,
            horizontal ? crop.flipVertical : !crop.flipVertical);
    }

    void ResetEditorCropDraft(bool showNeutralSelection = true) {
        if (!CropOverlayInteractive() || !CurrentOperationGate().CanMutateImage().allowed) return;
        DiscardEditorCanvasTransformDraft();
        cropAspectSelection_ = CropAspectPreset::Free;
        RestoreEditorCropOverlayFromState();
        // A neutral full-image selection does not change committed history.
        if (showNeutralSelection && !cropHasSelection_ && currentImage_) {
            cropRectImage_ = D2D1::RectF(0.0f, 0.0f,
                static_cast<float>(currentImage_->width), static_cast<float>(currentImage_->height));
            cropHasSelection_ = true;
        }
        preservePendingCropOverlayOnce_ = true;
        RefreshEditSessionPreview();
        UpdateEditorControlTexts();
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void RestoreEditorCropOverlayFromState() {
        ClearCropDoubleClickRestore();
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::CropTransform || !currentImage_) return;
        const auto& crop = CurrentEditSessionState().crop;
        const auto close = [](float a, float b) { return std::fabs(a - b) <= 1e-6f; };
        const bool hasSubCrop = crop.enabled &&
            (!close(crop.left, 0.0f) || !close(crop.top, 0.0f) ||
             !close(crop.right, 1.0f) || !close(crop.bottom, 1.0f) ||
             !close(crop.rotationDegrees, 0.0f));
        if (hasSubCrop) {
            float l = crop.left;
            float t = crop.top;
            float r = crop.right;
            float b = crop.bottom;
            float degrees = crop.rotationDegrees;
            ApplyFlipToNormalizedCrop(l, t, r, b, degrees, crop.flipHorizontal, crop.flipVertical);
            cropRotationDegrees_ = degrees;
            cropRectImage_ = D2D1::RectF(
                l * currentImage_->width,
                t * currentImage_->height,
                r * currentImage_->width,
                b * currentImage_->height);
            cropHasSelection_ = true;
        } else {
            cropRotationDegrees_ = 0.0f;
            cropRectImage_ = D2D1::RectF();
            cropHasSelection_ = false;
        }
        cropDragMode_ = CropDragMode::None;
        UpdateCropDimensionsDisplay();
    }

    bool ConfirmEditorCrop() {
        ClearCropDoubleClickRestore();
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::CropTransform || !currentImage_ ||
            !CurrentOperationGate().CanMutateImage().allowed) return false;
        if (editorTransformPreviewActive_) {
            editorTransformPreviewActive_ = false;
            RefreshEditSessionPreview();
            RestoreEditorCropOverlayFromState();
            UpdateToolbarState();
            InvalidateImageViewport();
            return false;
        }
        auto& session = editWorkspaceRuntime_.Session();
        if (editorCanvasTransformDraft_ && !session.IsCanvasTransformDraftCurrent(*editorCanvasTransformDraft_)) {
            ResetEditorCropDraft();
            ShowToast(L"裁剪调整已过期，请重新输入", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        if (!cropHasSelection_ && !editorCanvasTransformDraft_ && quickEditAction_ != QuickEditAction::Crop) return false;
        const auto& current = CurrentEditSessionState().crop;
        auto next = EditorCropOverlayProposal();
        if (cropHasSelection_) {
            const auto source = EditorTransformGroupSourceDimensions();
            const auto proposal = fasticc::ProjectCanvasCropDraft(source, next,
                next.left, next.top, next.right, next.bottom, next.rotationDegrees, 1.0);
            if (!proposal) {
                ShowToast(L"裁剪区域无效或输出尺寸超过安全限制", fasticc::UiToastKind::WarningOrError);
                return false;
            }
            next = *proposal;
        }

        const auto cropOutputDimensions = CropSelectionLogicalDimensions();
        const bool changed = !fasticc::CropStateEqual(current, next);
        if (changed) {
            auto draft = editorCanvasTransformDraft_ ? editorCanvasTransformDraft_ : session.BeginCanvasTransformDraft();
            if (!draft) return false;
            draft->crop = next;
            if (!session.CommitCanvasTransformDraft(*draft, L"裁剪") &&
                !fasticc::CropStateEqual(next, CurrentEditSessionState().crop)) {
                ShowToast(L"裁剪参数无效或已过期", fasticc::UiToastKind::WarningOrError);
                return false;
            }
            dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        }
        DiscardEditorCanvasTransformDraft();
        preservePendingCropOverlayOnce_ = false;
        const bool keepFullEditorCropContext = FullEditorVisible();
        const bool quickCrop = quickEditAction_ == QuickEditAction::Crop;
        cropDragMode_ = CropDragMode::None;
        if (GetCapture() == hwnd_) ReleaseCapture();
        editActiveTool_ = keepFullEditorCropContext
            ? fasticc::EditTool::CropTransform : fasticc::EditTool::None;
        pendingConfirmedCropVersion_ = editWorkspaceRuntime_.Session().StateVersion();
        pendingConfirmedCropContext_ = editWorkspaceRuntime_.ContextEpoch();
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        RefreshEditSessionPreview();
        UpdateEditorControlTexts();
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
        if (keepFullEditorCropContext && cropOutputDimensions.width && cropOutputDimensions.height) {
            ShowToast(L"裁剪已确认 · " + std::to_wstring(cropOutputDimensions.width) + L" × " +
                std::to_wstring(cropOutputDimensions.height) + L" px", fasticc::UiToastKind::Status);
        }
        if (quickCrop) {
            if (!editWorkspaceRuntime_.Session().HasUnsavedChanges()) {
                quickEditAction_ = QuickEditAction::None;
                BeginEditWorkspaceExitAnimation();
            } else if (changed) {
                QueueQuickEditSaveAndExit(QuickEditAction::Crop);
            } else {
                // An unchanged crop must not silently save a pre-existing dirty Session.
                quickEditAction_ = QuickEditAction::None;
                RequestExitEditWorkspace();
            }
        }
        return true;
    }

    void CancelEditorCrop(bool requestExit = true, bool restoreDefaultTool = true) {
        if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::CropTransform) return;
        const bool quickCrop = editorPresentation_ == EditorPresentation::QuickOverlay;
        DiscardEditorCanvasTransformDraft();
        RebaseCanvasTransformView(false, false);
        cropDragMode_ = CropDragMode::None;
        if (GetCapture() == hwnd_) ReleaseCapture();
        RestoreEditorCropOverlayFromState();
        quickEditAction_ = QuickEditAction::None;
        if (!restoreDefaultTool) {
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            return;
        }
        ScopedEditorLayoutRedraw redraw(this, !FullEditorVisible(), FullEditorVisible() && !quickCrop);
        editActiveTool_ = (FullEditorVisible() && !quickCrop) ? fasticc::EditTool::ColorAdjustment : fasticc::EditTool::None;
        if (quickCrop) {
            pendingEditWorkspaceRequestPath_.clear();
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            // Direct-C cancel is an exit transaction, not an editor-tool switch.
            // Do not render a fresh edit preview (which marks the presentation
            // non-source) immediately before restoring the browse snapshot.
        } else {
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            RefreshEditSessionPreview();
            UpdateEditorControlTexts();
            LayoutToolbarButtons();
            UpdateToolbarState();
            UpdateTitle();
            InvalidateImageViewport();
        }
        if (quickCrop && requestExit) RequestExitEditWorkspace();
        if (quickCrop && requestExit && editWorkspaceRuntime_.Active() && editWorkspaceRuntime_.Session().HasUnsavedChanges()) RefreshEditSessionPreview();
        if (quickCrop) {
            LayoutToolbarButtons();
            UpdateToolbarState();
            InvalidateImageViewport();
        }
    }

    void InitializeEditorMaskTool() {
        if (!editWorkspaceRuntime_.Active() || !editWorkspaceRuntime_.OriginalPreview()) return;
        EnsureChromaControls();
        // Both callers immediately refresh through the owner-qualified preview
        // lane. An empty working image requests pre-crop/pre-annotation Mask
        // inputs there, including ordinary (non-Restore) sessions. Do not run
        // two full-resolution compositions on the input/UI thread.
        chromaSessionBaseline_.reset();
        chromaWorkingImage_.reset();
        chromaSessionOriginal_.reset();
        chromaSessionChanged_ = false;
        chromaBusy_ = false;
        chromaCommitPending_ = false;
        chromaToolMode_ = ChromaToolMode::Global;
        chromaParametersVisible_ = false;
        chromaCombineMode_ = ChromaCombineMode::Add;
        chromaLastCombineMode_ = ChromaCombineMode::Add;
        chromaSample_ = {};
        chromaDistanceCache_.reset();
        chromaPreviewSource_.reset();
        chromaPreviewDistanceCache_.reset();
        chromaPendingPreview_.reset();
        SafeRelease(chromaPreviewBitmap_);
        UpdateChromaControlTexts();
    }

    static void BeginChromaStateGroup(
        fasticc::EditSessionState& state, bool inputBeforeCropAndAnnotations) {
        fasticc::EditSessionState inputState = state;
        const auto outputMatte = state.matte;
        inputState.matte = {};
        const auto outputCrop = inputBeforeCropAndAnnotations ? state.crop : fasticc::CropTransformState{};
        const auto outputAnnotations = inputBeforeCropAndAnnotations ? state.annotation : fasticc::AnnotationState{};
        if (inputBeforeCropAndAnnotations) {
            inputState.crop = {};
            inputState.annotation = {};
        }
        state = {};
        state.renderBaseState = std::make_shared<const fasticc::EditSessionState>(std::move(inputState));
        state.matte = outputMatte;
        state.crop = outputCrop;
        state.annotation = outputAnnotations;
    }

    enum class EditorToolExitReason { UserSwitch, Escape, WorkspaceExit, Save, Shutdown };

    bool HasEditorTransientAction() const {
        if (editActiveTool_ == fasticc::EditTool::CropTransform) {
            if (IsEditorCanvasTransformDraftMode()) {
                const auto proposal = ProjectCurrentEditorCanvasTransform();
                return editorCanvasTransformDraft_.has_value() ||
                    (proposal && !fasticc::CropStateEqual(*proposal, CurrentEditSessionState().crop));
            }
            if (editorTransformPreviewActive_) return false;
            if (editorCanvasTransformDraft_) return true;
            if (!currentImage_) return false;
            if (!cropHasSelection_) return false;
            return !fasticc::CropStateEqual(CurrentEditSessionState().crop, EditorCropOverlayProposal());
        }
        if (editActiveTool_ == fasticc::EditTool::Mask) return HasPendingChromaAction();
        if (editActiveTool_ == fasticc::EditTool::Annotation)
            return editorAnnotationMoveActive_ || redactGestureActive_ || redactRightLoopTracking_ || redactBrushSizeScrubbing_;
        return false;
    }


    void CancelEditorTransientAction() {
        if (editActiveTool_ == fasticc::EditTool::CropTransform) {
            CancelEditorCrop(false, false);
        } else if (editActiveTool_ == fasticc::EditTool::Mask) {
            if (HasPendingChromaAction()) CancelPendingChromaAction();
            ClearChromaParameterPreviewQueue();
            ++chromaGeneration_;
            chromaBusy_ = false;
            chromaCommitPending_ = false;
            chromaPendingPreview_.reset();
            SafeRelease(chromaPreviewBitmap_);
            chromaWorkingImage_.reset();
            chromaSessionBaseline_.reset();
            chromaSessionOriginal_.reset();
            chromaSample_ = {};
            chromaDistanceCache_.reset();
            chromaPreviewSource_.reset();
            chromaPreviewDistanceCache_.reset();
        } else if (editActiveTool_ == fasticc::EditTool::Annotation) {
            CancelEditorAnnotationMove();
            EndRedactBrushSizeScrub();
            editorAnnotationMoveMode_ = false;
            editorAnnotationEraserMode_ = false;
            redactBrushPreviewValid_ = false;
            editorAnnotationSelectedId_ = 0u;
            editorAnnotationMoveStartPoints_.clear();
            ClearRedactGesture(false);
            redactRightLoopTracking_ = false;
        }
    }

    void DeactivateEditorTool(EditorToolExitReason reason) {
        if (editActiveTool_ == fasticc::EditTool::None) return;
        editorToolScrollOffsets_[static_cast<std::size_t>(editActiveTool_)] = editorInspectorScrollOffset_;
        if (FullEditorVisible()) editorToolInspectorVisible_[static_cast<std::size_t>(editActiveTool_)] = editorInspectorVisible_;
        CancelEditorTransientAction();
        CancelTransformInstantApply();
        editActiveTool_ = fasticc::EditTool::None;
        if (reason != EditorToolExitReason::Save) quickEditAction_ = QuickEditAction::None;
    }

    void SelectEditTool(fasticc::EditTool tool) {
        if (!editWorkspaceRuntime_.Active() || tool == editActiveTool_ ||
            (QuickResizeInspectorVisible() && tool != fasticc::EditTool::CropTransform)) return;
        for (std::size_t i = 1; i < kEditorParameterCount; ++i) {
            if (editorParameterWidgets_[i].valueDraftDirty) {
                CommitEditorParameterInput(static_cast<EditorParameterKind>(i));
            }
        }
        EndEditorParameterScrub();
        editWorkspaceRuntime_.CancelRestoreRequest();
        if (tool == fasticc::EditTool::AutoOptimize) {
            std::wstring reason;
            if (!CurrentAutoOptimizeEligible(&reason)) {
                quickEditAction_ = QuickEditAction::None;
                ShowToast(reason);
                UpdateEditorControlTexts();
                UpdateToolbarState();
                return;
            }
        }
        const bool keepQuickAction =
            quickEditAction_ != QuickEditAction::None && tool == fasticc::EditTool::CropTransform;
        if (!keepQuickAction) quickEditAction_ = QuickEditAction::None;
        if (!keepQuickAction && !FullEditorVisible()) BeginToolbarContentTransition();
        const fasticc::EditTool previousTool = editActiveTool_;
        const bool hadTransientAction = HasEditorTransientAction();
        const bool hadAnnotationOverlay = previousTool == fasticc::EditTool::Annotation &&
            (editorAnnotationSelectedId_ != 0u || redactBrushPreviewValid_ ||
             editorAnnotationMoveMode_ || editorAnnotationEraserMode_);
        const bool cropIsIdentity = CurrentEditSessionState().crop.IsIdentity();
        bool autoOptimizePlanChanged = false;
        const QuickEditAction quickAction = quickEditAction_;
        {
            // Snapshot the clean outgoing inspector BEFORE DeactivateEditorTool or
            // tool initialization touches any native child HWND, and keep the
            // redraw barrier active until the final layout commits atomically.
            ScopedEditorLayoutRedraw redraw(this, !FullEditorVisible(), FullEditorVisible());
            DeactivateEditorTool(keepQuickAction ? EditorToolExitReason::Save : EditorToolExitReason::UserSwitch);
            quickEditAction_ = quickAction;
            editActiveTool_ = tool;
            editorInspectorScrollOffset_ = editorToolScrollOffsets_[static_cast<std::size_t>(tool)];
            if (EditorInspectorSurfaceVisible()) {
                RECT client{}; GetClientRect(hwnd_, &client);
                editorInspectorVisible_ = tool != fasticc::EditTool::None &&
                    (!FullEditorVisible() || editorToolInspectorVisible_[static_cast<std::size_t>(tool)]);
            }
            SetHoveredButton(nullptr);
            if (tool == fasticc::EditTool::AutoOptimize) {
                if (CurrentEditSessionState().autoOptimize.enabled) {
                    const bool hadPlan = CurrentEditSessionState().autoOptimize.planValid;
                    EnsureEditorAutoOptimizePlan();
                    autoOptimizePlanChanged = !hadPlan && CurrentEditSessionState().autoOptimize.planValid;
                }
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            } else if (tool == fasticc::EditTool::CropTransform) {
                if (EditorInspectorSurfaceVisible()) EnsureCustomCropControls();
                if (QuickResizeInspectorVisible()) EnsureEditorPaneScrollBars();
                cropAspectSelection_ = CropAspectPreset::Free;
                editorTransformSubMode_ = QuickResizeInspectorVisible()
                    ? fasticc::CropTransformSubMode::FixedSize : fasticc::CropTransformSubMode::Crop;
                editorTransformPreviewActive_ = QuickResizeInspectorVisible();
                SyncTransformDraftFromSession(true);
                if (QuickResizeInspectorVisible()) {
                    RebaseCanvasTransformView(true, true);
                    SetCursor(LoadCursorW(nullptr, IDC_ARROW));
                } else {
                    RestoreEditorCropOverlayFromState();
                    SetCursor(LoadCursorW(nullptr, IDC_CROSS));
                }
            } else if (tool == fasticc::EditTool::Mask) {
                InitializeEditorMaskTool();
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            } else if (tool == fasticc::EditTool::Annotation) {
                EnsureRedactControls();
                editorAnnotationMoveMode_ = false;
                editorAnnotationEraserMode_ = false;
                editorAnnotationSelectedId_ = 0u;
                SetCursor(LoadCursorW(nullptr, IDC_CROSS));
            } else {
                SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            }
            const bool cropModeChanged = (previousTool == fasticc::EditTool::CropTransform) !=
                (tool == fasticc::EditTool::CropTransform);
            const bool maskModeChanged = (previousTool == fasticc::EditTool::Mask) !=
                (tool == fasticc::EditTool::Mask);
            const bool needsPreviewRefresh = !FullEditorVisible() || hadTransientAction ||
                maskModeChanged || autoOptimizePlanChanged || (cropModeChanged && !cropIsIdentity);
            const bool needsViewportInvalidation = !FullEditorVisible() || needsPreviewRefresh ||
                cropModeChanged || maskModeChanged || hadAnnotationOverlay ||
                (previousTool == fasticc::EditTool::Annotation && normalRectVisualActive_);
            if (needsPreviewRefresh) RefreshEditSessionPreview();
            UpdateEditorControlTexts();
            LayoutToolbarButtons();
            UpdateToolbarState();
            UpdateCropDimensionsDisplay();
            UpdateTitle();
            if (FullEditorVisible()) {
                if (needsViewportInvalidation) InvalidateImageViewport();
            } else {
                InvalidateRect(hwnd_, nullptr, FALSE);
                for (HWND control : {editorToolAutoButton_, editorToolColorButton_, editorToolCropButton_,
                        editorToolMaskButton_, editorToolAnnotationButton_}) {
                    if (control) RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE);
                }
            }
        }
        if (FullEditorVisible()) {
            const auto railButton = [this](fasticc::EditTool t) -> HWND {
                switch (t) {
                    case fasticc::EditTool::AutoOptimize: return editorToolAutoButton_;
                    case fasticc::EditTool::ColorAdjustment: return editorToolColorButton_;
                    case fasticc::EditTool::CropTransform: return editorToolCropButton_;
                    case fasticc::EditTool::Mask: return editorToolMaskButton_;
                    case fasticc::EditTool::Annotation: return editorToolAnnotationButton_;
                    default: return nullptr;
                }
            };
            HWND previousButton = railButton(previousTool);
            HWND currentButton = railButton(tool);
            if (previousButton && IsWindowVisible(previousButton)) {
                RedrawWindow(previousButton, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            }
            if (currentButton && currentButton != previousButton && IsWindowVisible(currentButton)) {
                RedrawWindow(currentButton, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
            }
        }
    }

    void ClearEditBrowseFrameSnapshot() {
        editBrowseImageBeforeWorkspace_.reset();
        SafeRelease(editBrowseBitmapBeforeWorkspace_);
        SafeRelease(editBrowseRenderTargetBeforeWorkspace_);
        editBrowseCurrentImageMatchesSource_ = false;
        editBrowseDisplayedSourceIdentity_ = {};
        editBrowseDisplayedSourceIdentityPath_.clear();
        editBrowseFitModeBeforeWorkspace_ = true;
        editBrowsePendingDefaultViewBeforeWorkspace_ = false;
        editBrowseActualZoomBeforeWorkspace_ = 1.0f;
        editBrowseZoomTargetBeforeWorkspace_ = 1.0f;
        editBrowsePanXBeforeWorkspace_ = 0.0f;
        editBrowsePanYBeforeWorkspace_ = 0.0f;
        editBrowseFrameRestoredForExit_ = false;
        editBrowseReloadAfterExit_ = false;
    }

    void CaptureEditBrowseFrameSnapshot(bool matchesSource) {
        ClearEditBrowseFrameSnapshot();
        editBrowseImageBeforeWorkspace_ = currentImage_;
        editBrowseCurrentImageMatchesSource_ = matchesSource;
        editBrowseDisplayedSourceIdentity_ = displayedSourceIdentity_;
        editBrowseDisplayedSourceIdentityPath_ = displayedSourceIdentityPath_;
        editBrowseFitModeBeforeWorkspace_ = fitMode_;
        editBrowsePendingDefaultViewBeforeWorkspace_ = pendingDefaultView_;
        editBrowseActualZoomBeforeWorkspace_ = actualZoom_;
        editBrowseZoomTargetBeforeWorkspace_ = zoomTarget_;
        editBrowsePanXBeforeWorkspace_ = panX_;
        editBrowsePanYBeforeWorkspace_ = panY_;
        if (bitmap_) {
            bitmap_->AddRef();
            editBrowseBitmapBeforeWorkspace_ = bitmap_;
        }
        if (renderTarget_) {
            renderTarget_->AddRef();
            editBrowseRenderTargetBeforeWorkspace_ = renderTarget_;
        }
    }

    bool RestoreEditBrowseFrameForExit() {
        if (editBrowseFrameRestoredForExit_) return true;
        if (!editBrowseImageBeforeWorkspace_) return false;
        ID2D1Bitmap* replacement = nullptr;
        if (editBrowseBitmapBeforeWorkspace_ &&
            editBrowseRenderTargetBeforeWorkspace_ == renderTarget_) {
            editBrowseBitmapBeforeWorkspace_->AddRef();
            replacement = editBrowseBitmapBeforeWorkspace_;
        } else {
            CreateBitmapForImage(*editBrowseImageBeforeWorkspace_, &replacement);
        }
        if (!replacement) {
            // Keep the snapshot alive so LeaveEditWorkspaceNow can take its rare
            // correctness fallback instead of falsely marking a failed restore done.
            return false;
        }
        currentImage_ = editBrowseImageBeforeWorkspace_;
        currentImageMatchesSource_ = editBrowseCurrentImageMatchesSource_;
        displayedSourceIdentity_ = editBrowseDisplayedSourceIdentity_;
        displayedSourceIdentityPath_ = editBrowseDisplayedSourceIdentityPath_;
        ReleaseCurrentImagePresentation();
        bitmap_ = replacement;
        BeginImagePresentationEpoch(L"editor-exit-restore");
        fitMode_ = editBrowseFitModeBeforeWorkspace_;
        pendingDefaultView_ = editBrowsePendingDefaultViewBeforeWorkspace_;
        actualZoom_ = editBrowseActualZoomBeforeWorkspace_;
        zoomTarget_ = editBrowseZoomTargetBeforeWorkspace_;
        panX_ = editBrowsePanXBeforeWorkspace_;
        panY_ = editBrowsePanYBeforeWorkspace_;
        editBrowseFrameRestoredForExit_ = true;
        InvalidateImageViewport();
        return true;
    }

    void CancelEditWorkspacePreparation() {
        if (!editWorkspaceRuntime_.PrepareBusy()) return;
        editWorkspaceRuntime_.CancelPrepare();
    }

    void InvalidateSourceReplacementCommitAuthority(const wchar_t* reason = nullptr) {
        {
            std::lock_guard<std::mutex> lock(embeddedThumbnailPresentationMutex_);
            ++contentMutationRevision_;
            embeddedThumbnailPresentation_ = {};
        }
        pendingExternalEditRequestPath_.clear();
        pendingExternalEditIdentity_ = {};
        // Pending/queued source-quality work may still finish for cache purposes,
        // but it no longer owns the visible document after a user mutation.
        imageLoad_.ClearPendingFullUpgrade();
        imageLoad_.AdvanceUpgradeEpoch();
        viewerPipeline_.Cancel(fasticc::ViewerPipelineLane::Upgrade);
        imageLoad_.CancelQueuedUpgrade();
        if (imageLoad_.UpgradeWorkerJoinable()) {
            CancelSynchronousIo(imageLoad_.UpgradeWorkerNativeHandle());
        }
        if (reason && fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"ASYNC_AUTH",
                L"invalidate source replacement authority revision=" +
                    std::to_wstring(contentMutationRevision_) + L" reason=" + reason);
        }
    }

    void InvalidateForegroundCommitAuthorityForDiskUndo() {
        // A one-shot save may already have queued/restarted LoadCurrent() for the
        // just-written pixels when the user presses Ctrl+Z. Restoring the disk
        // checkpoint must supersede that foreground request, otherwise its late
        // completion can repaint the cropped/optimized result after Undo.
        CancelPendingForegroundPresentation();
        viewerPipeline_.Cancel(fasticc::ViewerPipelineLane::Foreground);
        imageLoad_.InvalidateForeground();
        CancelForegroundDecoderSynchronousIo();
        CancelPendingFullResolutionCommit();
    }

    UINT RasterViewportDecodeEdge() const {
        const RECT viewport = ImageFitViewportRect();
        const auto edge = std::max<LONG>(1, std::max(viewport.right - viewport.left, viewport.bottom - viewport.top));
        // Bound ordinary pixels to actual display demand, including existing 25% headroom.
        // The older interactive-preview cap cannot cover a 4K physical viewport.
        return static_cast<UINT>(std::ceil(static_cast<double>(edge) * 1.25));
    }

    void CancelBrowseQualityWorkForEdit() {
        // Editing freezes the already-verified presented source. Any pending
        // same-source browse/detail promotion becomes obsolete and must not
        // replace the editable basis after the workspace has started.
        CancelPendingForegroundPresentation();
        viewerPipeline_.Cancel(fasticc::ViewerPipelineLane::Foreground);
        viewerPipeline_.Cancel(fasticc::ViewerPipelineLane::Upgrade);
        imageLoad_.CancelForegroundForCurrentGeneration();
        imageLoad_.AdvanceUpgradeEpoch();
        imageLoad_.CancelQueuedUpgrade();
        imageLoad_.ClearRawActualSizeUpgrade();
        CancelForegroundDecoderSynchronousIo();
        if (imageLoad_.UpgradeWorkerJoinable()) {
            CancelSynchronousIo(imageLoad_.UpgradeWorkerNativeHandle());
        }
        CancelPendingFullResolutionCommit();
        zoomDetailUpgradeInFlight_ = false;
        zoomDetailUpgradeGeneration_ = 0u;
        zoomDetailUpgradePath_.clear();
        detailUpgradeBlocksPrefetch_.store(false, std::memory_order_release);
        imageCache_.NotifyPrefetchWorkers();
    }

    bool QueueQuickEditSaveAndExit(QuickEditAction action) {
        if (!editWorkspaceRuntime_.Active() || quickEditAction_ != action ||
            !editWorkspaceRuntime_.Session().HasUnsavedChanges()) return false;
        if (!QueueInteractiveEditorSave(fasticc::EditCommitRequest::OneShotOverwrite())) {
            editCommitCoordinator_.Reset();
            if (action != QuickEditAction::Resize) quickEditAction_ = QuickEditAction::None;
            return false;
        }
        return true;
    }

    bool EditCommitMatches(const RecipeSaveAsyncResult& result) const {
        return result.editSessionSave && editCommitCoordinator_.Matches(
            result.editCommitId, result.generation, result.recipeRevision,
            result.sourcePath, result.sourceFileIdentity);
    }

    void TryResumePendingEditWorkspaceRequest() {
        if (pendingEditWorkspaceRequestPath_.empty() || editWorkspaceRuntime_.Active() ||
            folderBrowse_.InitialPathResolvePending()) return;
        const std::wstring current = FullPath(CurrentSourcePath());
        if (current.empty() || !SamePath(current, pendingEditWorkspaceRequestPath_)) {
            pendingEditWorkspaceRequestPath_.clear();
            quickEditAction_ = QuickEditAction::None;
            return;
        }
        if (!CurrentOperationGate().CanEnterEdit().allowed) return;
        pendingEditWorkspaceRequestPath_.clear();
        const QuickEditAction requested = quickEditAction_;
        if (requested == QuickEditAction::Resize && !QuickResizeCleanBaseline()) {
            quickEditAction_ = QuickEditAction::None;
            ShowToast(L"请先处理已有编辑，再进入快速缩放变换");
            return;
        }
        if (!EnterEditWorkspace(requested != QuickEditAction::None)) {
            // The pending load completed but another workspace precondition can
            // still reject entry. Do not leave a one-shot C marker armed for
            // a later unrelated edit entry.
            quickEditAction_ = QuickEditAction::None;
            return;
        }
        if (requested == QuickEditAction::Crop || requested == QuickEditAction::Resize) {
            SelectEditTool(fasticc::EditTool::CropTransform);
        }
    }

    void EnterQuickCrop() {
        if (CaptureControlledInputAction(L"Crop")) return;
        if (editWorkspaceRuntime_.Active() || workspaceMode_ != WorkspaceMode::Normal ||
            IsCompareVisualMode() || SequenceActive() || CurrentBrowseContentIsModel()) return;
        const std::wstring source = CurrentSourcePath();
        if (source.empty() || IsPsdExtension(source) || IsAiExtension(source)) return;
        quickEditAction_ = QuickEditAction::Crop;
        quickCropWheelRemainder_ = 0;
        if (EnterEditWorkspace(true)) {
            SelectEditTool(fasticc::EditTool::CropTransform);
        } else if (pendingEditWorkspaceRequestPath_.empty()) {
            quickEditAction_ = QuickEditAction::None;
        }
    }

    bool QuickResizeCleanBaseline() const {
        return !dirty_ && editWorkspaceRuntime_.Recipe().Empty() &&
            (!editWorkspaceRuntime_.Session().Active() || !editWorkspaceRuntime_.Session().HasUnsavedChanges());
    }

    void EnterQuickResize() {
        if (CaptureControlledInputAction(L"Resize")) return;
        if (editWorkspaceRuntime_.Active() || workspaceMode_ != WorkspaceMode::Normal ||
            IsCompareVisualMode() || SequenceActive() || CurrentBrowseContentIsModel()) return;
        const std::wstring source = CurrentSourcePath();
        if (source.empty() || IsPsdExtension(source) || IsAiExtension(source)) return;
        // A one-shot resize may discard its own edits on Escape, never a
        // previously dirty Session or legacy recipe.
        if (!QuickResizeCleanBaseline()) {
            ShowToast(L"请先处理已有编辑，再进入快速缩放变换");
            return;
        }
        quickEditAction_ = QuickEditAction::Resize;
        if (EnterEditWorkspace(true)) {
            SelectEditTool(fasticc::EditTool::CropTransform);
        } else if (pendingEditWorkspaceRequestPath_.empty()) {
            quickEditAction_ = QuickEditAction::None;
        }
    }

    void CancelQuickResize() {
        if (!QuickResizeInspectorVisible() || !CurrentOperationGate().CanMutateImage().allowed) return;
        // Entry required a clean baseline. A failed one-shot save leaves only
        // this tool's edits; exiting restores the captured browse frame.
        DiscardEditorCanvasTransformDraft();
        BeginEditWorkspaceExitAnimation();
    }

    bool CurrentAutoOptimizeEligible(std::wstring* reason = nullptr) const {
        auto reject = [reason](std::wstring message) {
            if (reason) *reason = std::move(message);
            return false;
        };

        const std::wstring source = CurrentSourcePath();
        if (source.empty()) return reject(L"当前没有可自动优化的图片");

        std::wstring extension;
        try { extension = ToLower(std::filesystem::path(source).extension().wstring()); }
        catch (...) { return reject(L"自动优化仅支持 JPG/PNG 图片"); }
        const bool jpeg = fasticc::IsJpegFamilyExtension(extension);
        const bool png = extension == L".png";
        if (!jpeg && !png) return reject(L"自动优化仅支持 JPG/PNG 图片");

        std::uint32_t width = 0u;
        std::uint32_t height = 0u;
        if (editWorkspaceRuntime_.Active()) {
            width = editWorkspaceRuntime_.Session().SourceWidth();
            height = editWorkspaceRuntime_.Session().SourceHeight();
        }
        if ((width == 0u || height == 0u) && currentImage_) {
            width = currentImage_->sourceWidth;
            height = currentImage_->sourceHeight;
            if (width == 0u || height == 0u) {
                const bool boundedProxy = currentImage_->displayProxy || currentImage_->progressiveDraft ||
                    currentImage_->maximumDecodedEdge != 0u;
                if (boundedProxy) return reject(L"图片原始尺寸仍在确认，暂不能自动优化");
                width = currentImage_->width;
                height = currentImage_->height;
            }
        }
        if (width == 0u || height == 0u) return reject(L"图片尺寸尚未就绪，暂不能自动优化");

        const std::uint64_t pixels = static_cast<std::uint64_t>(width) * height;
        if (pixels > kAutoOptimizeMaximumPixels) {
            std::wostringstream message;
            message << L"自动优化仅支持 30MP 以内的 JPG/PNG 图片（当前 "
                    << std::fixed << std::setprecision(1)
                    << (static_cast<long double>(pixels) / 1000000.0L) << L"MP）";
            return reject(message.str());
        }
        if (reason) reason->clear();
        return true;
    }

    void DestroyEditWorkspaceEntryHandoffCover() noexcept {
        if (editWorkspaceEntryHandoffCover_) {
            if (IsWindow(editWorkspaceEntryHandoffCover_)) DestroyWindow(editWorkspaceEntryHandoffCover_);
            editWorkspaceEntryHandoffCover_ = nullptr;
        }
    }

    void BeginEditWorkspacePresentationBarrier() {
        ++editWorkspacePresentationEpoch_;
        if (editWorkspacePresentationEpoch_ == 0u) ++editWorkspacePresentationEpoch_;
        editWorkspacePresentationReady_ = false;
        DestroyEditWorkspaceEntryHandoffCover();
        // Capture the complete browse frame BEFORE hiding browse buttons or
        // creating editor child HWNDs so no intermediate gap or chaotic toolbar
        // frame can reach DWM during entry.
        if (editorPresentation_ == EditorPresentation::FullEditor) {
            RECT client{};
            if (hwnd_ && IsWindow(hwnd_) && GetClientRect(hwnd_, &client)) {
                editWorkspaceEntryHandoffCover_ = ShowEditorInspectorHandoffCover(client);
            }
            editorLayoutRedrawBarrierActive_ = true;
            const auto targetPresentation = editorPresentation_;
            editorPresentation_ = EditorPresentation::Browse;
            CaptureToolbarAnimationSnapshot();
            editorPresentation_ = targetPresentation;
        }
    }

    void CommitEditWorkspacePresentationBarrier() {
        if (!editWorkspaceRuntime_.Active() || editWorkspacePresentationReady_) {
            editorLayoutRedrawBarrierActive_ = false;
            DestroyEditWorkspaceEntryHandoffCover();
            return;
        }

        editorLayoutRedrawBarrierActive_ = true;
        if (hwnd_ && IsWindow(hwnd_)) SendMessageW(hwnd_, WM_SETREDRAW, FALSE, 0);
        editWorkspacePresentationReady_ = true;

        if (!FullEditorVisible()) {
            editorLayoutRedrawBarrierActive_ = false;
            SetToolbarAutoHideStateImmediate(false, false);
            editWorkspaceEnterVisualActive_ = false;
            LayoutToolbarButtons(); UpdateToolbarState(); UpdateTitle();
            if (hwnd_ && IsWindow(hwnd_)) {
                SendMessageW(hwnd_, WM_SETREDRAW, TRUE, 0);
                RedrawWindow(hwnd_, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
            }
            DestroyEditWorkspaceEntryHandoffCover();
            return;
        }

        fitMode_ = true; panX_ = 0.0f; panY_ = 0.0f;
        StartNormalRectVisualAnimation(editWorkspaceEnterSourceRect_, 280u);

        // Reset toolbar auto-hide state directly instead of calling
        // SetToolbarAutoHideStateImmediate(), which would run a redundant
        // premature LayoutToolbarButtons() + per-control RDW_UPDATENOW.
        CancelToolbarAutoHideIdleTimer();
        ReleaseToolbarAnimationSnapshot();
        toolbarAutoHideAnimating_ = false;
        toolbarAutoHideStartProgress_ = 0.0f;
        toolbarAutoHideTarget_ = 0.0f;
        toolbarAutoHideProgress_ = 0.0f;
        toolbarAnimationControls_.clear();

        editWorkspaceEnterVisualActive_ = false;
        editWorkspaceEnterVisualStartedAt_ = 0u;
        LayoutEditorToolRailForVisualTick();
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();

        editorLayoutRedrawBarrierActive_ = false;
        if (usingFlipModelPipeline_) SyncD2dCanvasRegion();
        if (hwnd_ && IsWindow(hwnd_)) {
            SendMessageW(hwnd_, WM_SETREDRAW, TRUE, 0);
            RedrawWindow(hwnd_, nullptr, nullptr,
                RDW_INVALIDATE | RDW_UPDATENOW | RDW_ALLCHILDREN);
        }
        if (editWorkspaceEntryHandoffCover_) {
            GdiFlush();
            if (usingFlipModelPipeline_) DwmFlush();
            DwmFlush();
            DestroyEditWorkspaceEntryHandoffCover();
        }
        RefreshUiFeedbackTicker();
    }

    bool EnterEditWorkspace(bool quickOverlay = false) {
        if (editWorkspaceRuntime_.Active()) {
            if (!quickOverlay && !FullEditorVisible()) return PromoteQuickEditor();
            return true;
        }
        if (editWorkspaceRuntime_.PrepareBusy()) return false;
        if (CurrentBrowseContentIsModel()) return false;
        const std::wstring editSource = CurrentSourcePath();
        const bool structuredDocument = !editSource.empty() &&
            (IsPsdExtension(editSource) || IsAiExtension(editSource));
        const fasticc::OperationGateDecision editGate = CurrentOperationGate().CanEnterEdit();
        if (!editGate.allowed) {
            if (!structuredDocument && editGate.block == fasticc::OperationGateBlock::ImageNotEditable) {
                const std::wstring pendingPath = FullPath(editSource);
                if (!pendingPath.empty() && currentImage_ && bitmap_) {
                    pendingEditWorkspaceRequestPath_ = pendingPath;
                    ShowToast(L"正在完成当前图片，加载完成后自动进入编辑");
                }
            }
            return false;
        }
        pendingEditWorkspaceRequestPath_.clear();
        // PSD/PSB and AI use embedded workspaces but share the same entry gate.
        if (IsPsdExtension(editSource)) {
            EnterPsdQuickEdit();
            return PsdQuickEditActive();
        }
        if (IsAiExtension(editSource)) {
            EnterAiElementEdit();
            return AiElementEditActive();
        }
        CancelBrowseQualityWorkForEdit();
        const std::wstring source = CurrentSourcePath();
        const std::shared_ptr<DecodedImage> sourceImage = currentImage_;
        const bool transientSource = source.empty() && !transientSourceDisplayName_.empty();
        if ((!transientSource && source.empty()) || !sourceImage) return false;

        const bool reusingExistingSession = editWorkspaceRuntime_.Session().Active() &&
            (source.empty() ? editWorkspaceRuntime_.SourcePath().empty() :
                SamePath(editWorkspaceRuntime_.SourcePath(), source));
        if (!reusingExistingSession && (dirty_ || !editWorkspaceRuntime_.Recipe().Empty())) {
            ShowToast(L"请先保存或撤回当前旧式编辑，再进入编辑工作区");
            return false;
        }

        const FileIdentityRecord workspaceIdentity = source.empty() ? FileIdentityRecord{} :
            (displayedSourceIdentity_.valid && SamePath(displayedSourceIdentityPath_, source)
                ? displayedSourceIdentity_ : CachedFolderIdentity(source));
        if ((!source.empty() && !workspaceIdentity.valid) ||
            !editWorkspaceRuntime_.BeginWorkspace(sourceImage, source, workspaceIdentity)) {
            ShowToast(L"无法确认编辑来源版本，已保留当前编辑与历史", fasticc::UiToastKind::WarningOrError);
            return false;
        }

        // Keep the last complete browse presentation visible until every editor
        // surface has final content/geometry.  The barrier is committed only after
        // native child controls and D2D chrome are ready for the same frame.
        editWorkspaceEnterSourceRect_ = CurrentNormalRectVisual(DestinationRect());
        editFileDetailsVisible_ = false;
        editSourceDpi_ = ReadImageFileDpi(wicFactory_, source);
        editorTransformDefaultOpaqueWhite_ = !HasMeaningfulAlpha(*sourceImage);
        editorTransformUnit_ = TransformSizeUnit::Pixels;
        editorTransformSubMode_ = fasticc::CropTransformSubMode::Crop;
        editorTransformResizeFitMode_ = fasticc::CanvasResizeFitMode::Contain;
        editorTransformResizeLocked_ = true;
        editorTransformPreviewActive_ = false;
        editorCanvasLogicalView_ = false;
        editorCanvasTransformDraft_.reset();
        editorPresentation_ = quickOverlay ? EditorPresentation::QuickOverlay : EditorPresentation::FullEditor;
        editorInspectorVisible_ = !quickOverlay;
        RECT editorClient{};
        GetClientRect(hwnd_, &editorClient);
        editorHistoryVisible_ = editorClient.bottom - editorClient.top >= UiF(720.0f);
        editorHistoryAutoCollapsed_ = !editorHistoryVisible_;
        editorHistoryManualOverride_ = false;
        editorHistogramExpanded_ = false;
        editorHistogramImage_.reset();
        editorClippingOverlayImage_.reset();
        editorInspectorScrollOffset_ = editorToolScrollOffsets_[static_cast<std::size_t>(fasticc::EditTool::ColorAdjustment)];
        BeginEditWorkspacePresentationBarrier();

        // Edit entry is a UI state transition, not an image reload. Preserve the
        // already-present browse frame and expose editor controls immediately.
        CaptureEditBrowseFrameSnapshot(currentImageMatchesSource_);
        editHistoryScrollOffset_ = 0.0f;
        editActiveTool_ = quickOverlay ? fasticc::EditTool::None : fasticc::EditTool::ColorAdjustment;

        currentImageMatchesSource_ = false;
        dirty_ = reusingExistingSession ? editWorkspaceRuntime_.Session().HasUnsavedChanges() : false;
        editWorkspaceExitVisualActive_ = false;
        editWorkspaceExitVisualStartedAt_ = 0u;
        editWorkspaceEnterVisualActive_ = false;
        editWorkspaceEnterVisualStartedAt_ = 0u;

        // Build and lay out every edit surface before frame zero. Starting the
        // animation clock before child HWND creation/layout made the left rail
        // appear in staggered holes, especially on direct-C entry.
        EnsureEditorWorkspaceControls();
        SyncTransformDraftFromSession();
        LayoutToolbarButtons();
        UpdateToolbarState();

        CommitEditWorkspacePresentationBarrier();
        // A bounded working proxy is only an optional background upgrade. Until it
        // arrives the editor continues to display and accept input on the frame that
        // was already on screen, eliminating the previous click -> blank/wait gap.
        const UINT maxEdge = std::max(sourceImage->width, sourceImage->height);
        if (maxEdge <= 2048u || shuttingDown_.load(std::memory_order_acquire)) return true;
        const UINT previewEdge = 2048u;
        const std::wstring monitorProfile = monitorProfilePath_;
        const FileIdentityRecord sourceIdentity = editWorkspaceRuntime_.SourceIdentity();
        const fasticc::UiAsyncTicket ticket = editWorkspaceRuntime_.BeginPrepare(source);
        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back(
                [this, source, sourceImage, previewEdge, monitorProfile, sourceIdentity, ticket]() {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Interactive);
                    const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                    IWICImagingFactory* factory = nullptr;
                    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                        IID_PPV_ARGS(&factory));
                    const auto cancelled = [this, ticket]() {
                        return shuttingDown_.load(std::memory_order_acquire) ||
                            ticket.cancellation.IsCancelled();
                    };
                    bool handedOff = false;
                    try {
                        auto result = std::unique_ptr<EditWorkspacePreparedResult>(
                            new (std::nothrow) EditWorkspacePreparedResult());
                        if (result) {
                            result->ticket = ticket;
                            result->path = source;
                            result->monitorProfile = monitorProfile;
                            result->sourceWidth = sourceImage->sourceWidth ? sourceImage->sourceWidth : sourceImage->width;
                            result->sourceHeight = sourceImage->sourceHeight ? sourceImage->sourceHeight : sourceImage->height;
                            result->preview = fasticc::BuildPreviewProxy(
                                *sourceImage, previewEdge, cancelled, false);
                            if (result->preview && !cancelled()) {
                                std::vector<BYTE> managed;
                                if (factory && !monitorProfile.empty() && SUCCEEDED(ConvertSrgbPixelsForMonitor(
                                        factory, result->preview->width, result->preview->height,
                                        result->preview->srgbPixels, monitorProfile, managed, cancelled,
                                        &result->preview->displayColor))) {
                                    result->preview->displayPixels = std::move(managed);
                                }
                                if (result->preview->displayPixels.empty()) {
                                    result->preview->displayPixels = result->preview->srgbPixels;
                                    result->preview->displayColor = {fasticc::ColorState::DisplayPrepared,
                                        fasticc::ColorEncoding::SRGB, {fasticc::ColorProfileKind::StandardSRGB, "sRGB"}};
                                }
                            }
                            if (!cancelled()) result->identity = QueryFileIdentity(
                                source, fasticc::FileIdentityQuerySite::DecodeAfter);
                            if (!cancelled() && result->preview && sourceIdentity.valid &&
                                SameFileIdentity(sourceIdentity, result->identity) &&
                                editWorkspaceRuntime_.DeliverPrepareIfCurrent(
                                    ticket, [this, &result]() {
                                        const auto publication = editWorkspacePreparedMailbox_.PublishRetained(
                                            std::move(result), [this](std::uintptr_t id) {
                                                return hwnd_ && PostMessageW(hwnd_, kMessageEditWorkspacePrepared,
                                                    static_cast<WPARAM>(id), 0) != FALSE;
                                            });
                                        return publication.id != 0u;
                                    })) {
                                handedOff = true;
                            }
                        }
                    } catch (...) {
                        handedOff = false;
                    }
                    SafeRelease(factory);
                    ClearWorkerColorContextCache();
                    if (SUCCEEDED(com)) CoUninitialize();
                    if (!handedOff && !cancelled() && editWorkspaceRuntime_.CanCommitPrepare(ticket)) {
                        SignalUiTerminalMessage(
                            kMessageEditWorkspacePrepareTerminal,
                            static_cast<WPARAM>(ticket.generation), 0);
                    }
                });
        } catch (...) {
            // Proxy optimization is optional. Never roll the already-live editor
            // back merely because a helper thread could not be created.
            editWorkspaceRuntime_.CancelPrepare();
        }
        return true;
    }

    void HandleEditWorkspacePrepareTerminal(std::uint64_t generation) {
        if (!editWorkspaceRuntime_.CompletePrepareGeneration(generation)) return;
        RefreshUiFeedbackTicker();
    }

    void HandleEditWorkspacePrepared(EditWorkspacePreparedResult* rawResult) {
        std::unique_ptr<EditWorkspacePreparedResult> result(rawResult);
        if (!result) return;
        if (!editWorkspaceRuntime_.CanCommitPrepare(result->ticket)) return;
        editWorkspaceRuntime_.CancelPrepare();
        if (!editWorkspaceRuntime_.Active() || workspaceMode_ != WorkspaceMode::Normal ||
            !SamePath(result->path, editWorkspaceRuntime_.SourcePath()) || !result->preview ||
            result->monitorProfile != monitorProfilePath_) return;
        if (!result->identity.valid ||
            !SameFileIdentity(result->identity, editWorkspaceRuntime_.SourceIdentity())) return;
        // Never replace the rendering basis underneath an edit that has already
        // started. The proxy is a transparent optimization, not a state transition.
        if (editWorkspaceRuntime_.Session().HasUnsavedChanges() ||
            (editActiveTool_ != fasticc::EditTool::None && editActiveTool_ != fasticc::EditTool::ColorAdjustment)) return;
        ID2D1Bitmap* preparedBitmap = nullptr;
        if (FAILED(CreateBitmapForImage(*result->preview, &preparedBitmap)) || !preparedBitmap) {
            SafeRelease(preparedBitmap);
            return;
        }
        const std::shared_ptr<DecodedImage> previousImage = currentImage_;
        const float widthRatio = previousImage && result->preview->width > 0u
            ? static_cast<float>(previousImage->width) / static_cast<float>(result->preview->width)
            : 1.0f;
        editWorkspaceRuntime_.SetOriginalPreview(result->preview);
        RefreshEditInspectionAfterMutation();
        imageCache_.EraseGpuFramesIf(
            [](const LogicalPathKey& key, const fasticc::GpuFrameEntry&) {
                return fasticc::EditWorkspaceRuntime::IsGpuPreviewKey(key.DisplayPath());
            },
            [](ID2D1Bitmap* b) { SafeRelease(b); });
        currentImage_ = result->preview;
        currentImageMatchesSource_ = false;
        ReleaseCurrentImagePresentation();
        bitmap_ = preparedBitmap;
        if (!fitMode_ && !editorCanvasLogicalView_) {
            // Switching the transparent 2048 working proxy must not change the
            // user's apparent zoom. Scale the zoom exactly as normal detail->proxy
            // demotion does elsewhere in the viewer.
            actualZoom_ = std::clamp(actualZoom_ * widthRatio, 0.01f, 64.0f);
            zoomTarget_ = std::clamp(zoomTarget_ * widthRatio, 0.01f, 64.0f);
            ClampPan();
        }
        InvalidateImageViewport();
    }

    void LeaveEditWorkspaceNow() {
        if (!editWorkspaceRuntime_.Active()) return;
        if (editorSaveFeedbackButton_ != saveButton_) ClearEditorSaveFeedback();
        editorCardResetFeedback_ = fasticc::EditorCardId::None;
        EndEditorParameterScrub();
        DestroyEditWorkspaceEntryHandoffCover();
        editorLayoutRedrawBarrierActive_ = false;
        const bool runQueuedCommitUndo = editCommitCoordinator_.ShouldRunUndoAfterWorkspaceExit();
        CancelEditWorkspacePreparation();
        DeactivateEditorTool(EditorToolExitReason::WorkspaceExit);
        const bool reloadAfterExit = editBrowseReloadAfterExit_;
        const bool browseFrameRestored = !reloadAfterExit &&
            (editBrowseFrameRestoredForExit_ || RestoreEditBrowseFrameForExit());
        editWorkspaceEnterVisualActive_ = false;
        editWorkspaceEnterVisualStartedAt_ = 0u;
        editWorkspaceExitVisualActive_ = false;
        editWorkspaceExitVisualStartedAt_ = 0u;
        editHistoryScrollOffset_ = 0.0f;
        CancelTransformInstantApply();
        editActiveTool_ = fasticc::EditTool::None;
        editFileDetailsVisible_ = false;
        editSourceDpi_ = 72u;
        editorTransformDefaultOpaqueWhite_ = true;
        editorTransformUnit_ = TransformSizeUnit::Pixels;
        editorTransformSubMode_ = fasticc::CropTransformSubMode::Crop;
        editorTransformResizeFitMode_ = fasticc::CanvasResizeFitMode::Contain;
        editorTransformLastLayoutNeedsFitChoice_ = false;
        editorTransformPreviewActive_ = false;
        editorCanvasLogicalView_ = false;
        editorCanvasTransformDraft_.reset();
        editWorkspacePresentationReady_ = false;
        quickEditAction_ = QuickEditAction::None;
        editorPresentation_ = EditorPresentation::Browse;
        editorInspectorVisible_ = false;
        editorHistoryVisible_ = true;
        // An explicit workspace exit owns the user intent. A deferred entry request
        // from an earlier not-ready frame must never survive and reopen/block the
        // next edit command after returning to browse mode.
        pendingEditWorkspaceRequestPath_.clear();
        if (!runQueuedCommitUndo) editCommitCoordinator_.Reset();
        ClearEditInspectionBitmaps(true);
        editWorkspaceRuntime_.Session().Reset();
        const std::wstring originalDiskPath = editWorkspaceRuntime_.ResetWorkspace();
        imageCache_.EraseGpuFramesIf(
            [](const LogicalPathKey& key, const fasticc::GpuFrameEntry&) {
                return fasticc::EditWorkspaceRuntime::IsGpuPreviewKey(key.DisplayPath());
            },
            [](ID2D1Bitmap* b) { SafeRelease(b); });
        if (!originalDiskPath.empty()) DeleteUndoBackupFile(originalDiskPath);
        dirty_ = false;
        cropHasSelection_ = false;
        cropDragMode_ = CropDragMode::None;
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        ClearEditBrowseFrameSnapshot();
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        if (runQueuedCommitUndo) {
            const std::size_t undoCountBefore = undoStack_.size();
            editCommitCoordinator_.Reset();
            UndoLastEdit();
            if (undoStack_.size() < undoCountBefore) {
                // UndoLastEdit restored both the exact pre-edit file checkpoint and
                // its presentation. Do not race it with a cropped-source reload.
                editBrowseReloadAfterExit_ = false;
                InvalidateRect(hwnd_, nullptr, FALSE);
                return;
            }
        }
        if (reloadAfterExit || !browseFrameRestored) {
            // Normal entry/exit is still zero-I/O. Reload is reserved for the
            // exceptional cases where the saved pixels changed geometry (crop) or
            // the retained D2D frame could not be recreated safely.
            LoadCurrent();
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void BeginEditWorkspaceExitAnimation() {
        EndEditorParameterScrub();
        if (!editWorkspaceRuntime_.Active() || editWorkspaceRuntime_.SaveBusy() || editWorkspaceExitVisualActive_) return;
        ClearEditorSaveFeedback();
        editorCardResetFeedback_ = fasticc::EditorCardId::None;
        if (!FullEditorVisible()) {
            if (settings_.toolbarAutoHideEnabled) SetToolbarAutoHideStateImmediate(true, false);
            LeaveEditWorkspaceNow();
            ArmToolbarRevealAfterEditorExit();
            return;
        }
        CancelEditWorkspacePreparation();
        const auto editorImageRect = CurrentNormalRectVisual(DestinationRect());
        const ULONGLONG editTransitionStart = UiMotionNowMs();
        editWorkspaceEnterVisualActive_ = false;
        editWorkspaceEnterVisualStartedAt_ = 0u;
        editWorkspaceExitVisualActive_ = settings_.uiAnimations;
        editWorkspaceExitVisualStartedAt_ = editWorkspaceExitVisualActive_ ? editTransitionStart : 0u;
        SetToolbarAutoHideTarget(true, settings_.uiAnimations);
        if (toolbarAutoHideAnimating_) {
            toolbarAutoHideStartedAt_ = editTransitionStart;
            toolbarAutoHideDurationMs_ = kEditWorkspaceExitVisualDurationMs;
        }
        LayoutEditorToolRailForVisualTick();
        LayoutToolbarButtons();
        InvalidateToolbarPanel();

        // Visual retract begins on the Esc/click frame. Tool cleanup follows and
        // must not create a stationary pause before the chrome starts moving.
        DeactivateEditorTool(EditorToolExitReason::WorkspaceExit);
        editActiveTool_ = fasticc::EditTool::None;
        if (editBrowseReloadAfterExit_) {
            // A saved crop changes source geometry, so the pre-edit browse frame is
            // intentionally stale. Exit logically now and let the normal loader
            // refresh only this rare post-save case.
            const bool toolbarContentTransition = BeginToolbarContentTransition();
            if (!toolbarContentTransition && settings_.toolbarAutoHideEnabled) {
                SetToolbarAutoHideStateImmediate(true, false);
            }
            LeaveEditWorkspaceNow();
            if (!toolbarContentTransition) {
                SetToolbarAutoHideStateImmediate(true, false);
                if (!settings_.toolbarAutoHideEnabled) {
                    SetToolbarAutoHideTarget(false, true);
                } else {
                    ArmToolbarRevealAfterEditorExit();
                }
            }
            return;
        }
        // Restore pixels through the existing retained browse-frame authority.
        // The presentation switches to the browse opening before interpolation,
        // so the same image rect animation expands back to its original camera.
        RestoreEditBrowseFrameForExit();
        editorPresentation_ = EditorPresentation::Browse;
        StartNormalRectVisualAnimation(editorImageRect, kEditWorkspaceExitVisualDurationMs);
        if (!settings_.uiAnimations) {
            SetToolbarAutoHideStateImmediate(true, false);
            LeaveEditWorkspaceNow();
            if (!settings_.toolbarAutoHideEnabled) {
                SetToolbarAutoHideTarget(false, true);
            } else {
                ArmToolbarRevealAfterEditorExit();
            }
            return;
        }
        UpdateToolbarState();
        LayoutEditorToolRailForVisualTick();
        LayoutToolbarButtons();
        RefreshUiFeedbackTicker();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void RequestExitEditWorkspace() {
        EndEditorParameterScrub();
        if (PsdQuickEditActive()) {
            qiewer::psdedit::RequestClose(psdQuickEditWindow_);
            return;
        }
        if (AiElementEditActive()) {
            qiewer::aiedit::RequestClose(aiElementEditWindow_);
            return;
        }
        if (!editWorkspaceRuntime_.Active() || editWorkspaceRuntime_.SaveBusy() || editWorkspaceExitVisualActive_) return;
        if (editActiveTool_ == fasticc::EditTool::CropTransform && HasEditorTransientAction()) {
            if (IsEditorCanvasTransformDraftMode()) ResetEditorCanvasTransformState();
            else ResetEditorCropDraft();
        }
        if (!editWorkspaceRuntime_.Session().HasUnsavedChanges()) {
            BeginEditWorkspaceExitAnimation();
            return;
        }
        constexpr int kEditSave = 2251;
        constexpr int kEditDiscard = 2252;
        constexpr int kEditCancel = 2253;
        int selected = kEditCancel;
        BOOL rememberForSession = FALSE;
        if (ControlledGuiValidationMode() && controlledEditExitChoice_ != 0) {
            selected = controlledEditExitChoice_;
        } else if (sessionUnsavedEditsDefault_ == SessionUnsavedEditsDefault::Save) {
            selected = kEditSave;
        } else if (sessionUnsavedEditsDefault_ == SessionUnsavedEditsDefault::Discard) {
            selected = kEditDiscard;
        } else {
            const TASKDIALOG_BUTTON buttons[] = {
                {kEditSave, L"保存"}, {kEditDiscard, L"放弃修改"}, {kEditCancel, L"取消"}
            };
            const std::wstring summary = CurrentUnsavedEditsPromptSummary();
            TASKDIALOGCONFIG config{};
            config.cbSize = sizeof(config);
            config.hwndParent = hwnd_;
            config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
            config.pszWindowTitle = L"Qiewer";
            config.pszMainInstruction = L"退出编辑工作区？";
            config.pszContent = summary.c_str();
            config.cButtons = static_cast<UINT>(std::size(buttons));
            config.pButtons = buttons;
            config.nDefaultButton = kEditSave;
            config.pszVerificationText = L"程序退出前不再提醒";
            if (ControlledGuiValidationMode() && controlledUnsavedEditsPrompt_) {
                int mapped = IDCANCEL;
                if (SUCCEEDED(controlledUnsavedEditsPrompt_(mapped, rememberForSession))) {
                    selected = mapped == IDYES ? kEditSave : (mapped == IDNO ? kEditDiscard : kEditCancel);
                }
            } else {
                TaskDialogIndirect(&config, &selected, nullptr, &rememberForSession);
            }
        }
        if (selected == kEditDiscard) {
            if (rememberForSession) sessionUnsavedEditsDefault_ = SessionUnsavedEditsDefault::Discard;
            BeginEditWorkspaceExitAnimation();
        } else if (selected == kEditSave) {
            if (rememberForSession) sessionUnsavedEditsDefault_ = SessionUnsavedEditsDefault::Save;
            QueueInteractiveEditorSave(fasticc::EditCommitRequest::InteractiveSave());
        }
    }

    bool PrepareEditorHistoryNavigation(bool stopAfterAnnotationGestureCancel = false) {
        if (!editWorkspaceRuntime_.Session().Active()) return false;
        EndEditorParameterScrub();
        if (editActiveTool_ == fasticc::EditTool::CropTransform && HasEditorTransientAction()) {
            if (IsEditorCanvasTransformDraftMode()) ResetEditorCanvasTransformState();
            else ResetEditorCropDraft();
            return false;
        }
        bool annotationGestureCancelled = false;
        if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::Annotation) {
            CancelEditorAnnotationMove();
            EndRedactBrushSizeScrub();
            if (redactGestureActive_) {
                ClearRedactGesture(false);
                annotationGestureCancelled = true;
            }
            if (redactRightLoopTracking_) {
                redactRightLoopTracking_ = false;
                redactRightLoopTrail_.clear();
                EndPointerInteraction();
            }
        }
        // Undo/Redo in the Full/Quick Annotation editor first retires the
        // uncommitted stroke snapshot. Keep the next history node for the next
        // explicit Undo/Redo, matching the modal Redact key route.
        if (stopAfterAnnotationGestureCancel && annotationGestureCancelled) return false;
        if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::Mask &&
            HasPendingChromaAction()) {
            // Match Chroma's existing Undo semantics: the first history action
            // cancels only the sample, including any in-flight completion.
            CancelPendingChromaAction();
            return false;
        }
        return true;
    }

    void RefreshEditSessionAfterHistoryNavigation() {
        if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::Mask) {
            // History may change colour, geometry or a Chroma group. Retire
            // the old working inputs; the existing preview worker prepares
            // replacements for this exact Session state and request token.
            CancelEditorTransientAction();
        }
        pendingSolidRedactOverlays_.clear();
        dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        preservePendingCropOverlayOnce_ = false;
        CancelTransformInstantApply();
        if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform) {
            SyncTransformDraftFromSession(true);
            RestoreEditorCropOverlayFromState();
        }
        RefreshEditSessionPreview();
        UpdateEditorControlTexts();
        SyncTransformLayoutIfNeeded();
        UpdateToolbarState();
        UpdateTitle();
    }

    void UndoEditSessionState() {
        if (!PrepareEditorHistoryNavigation(true) || !editWorkspaceRuntime_.Session().Undo()) return;
        RefreshEditSessionAfterHistoryNavigation();
    }

    void RedoEditSessionState() {
        if (!PrepareEditorHistoryNavigation(true) || !editWorkspaceRuntime_.Session().Redo()) return;
        RefreshEditSessionAfterHistoryNavigation();
    }

    void ClearCropDoubleClickRestore() {
        cropDoubleClickRestoreValid_ = false;
        cropFirstClickCreatedWholeSelection_ = false;
        cropDoubleClickRestoreTick_ = 0;
        cropDoubleClickRestoreScreenPoint_ = {};
        cropDoubleClickRestoreRect_ = D2D1::RectF();
        cropDoubleClickRestoreRotationDegrees_ = 0.0f;
        cropDoubleClickRestoreAspectSelection_ = CropAspectPreset::Free;
    }

    void HandleCropEscape() {
        if (!CropOverlayInteractive()) return;
        ClearCropDoubleClickRestore();
        if (cropDragMode_ != CropDragMode::None) {
            cropHasSelection_ = cropStartHadSelection_;
            cropRectImage_ = cropStartRect_;
            cropRotationDegrees_ = cropStartRotationDegrees_;
            cropAspectSelection_ = cropStartAspectSelection_;
            cropDragMode_ = CropDragMode::None;
            if (pointerInteractionOwner_ == fasticc::PointerInteractionOwner::CropDrag) {
                EndPointerInteraction();
            } else if (GetCapture() == hwnd_) {
                ReleaseCapture();
            }
            UpdateCropCursor(lastMouse_.x, lastMouse_.y);
            UpdateToolbarState();
            UpdateCropDimensionsDisplay();
            InvalidateImageViewport();
            return;
        }
        if (cropHasSelection_) {
            // First Esc returns to the empty crop canvas. A second Esc exits the
            // mode, matching the user's mental model of cancelling the current box
            // before cancelling the tool itself.
            cropHasSelection_ = false;
            cropRectImage_ = D2D1::RectF();
            cropRotationDegrees_ = 0.0f;
            cropStartRotationDegrees_ = 0.0f;
            cropStartHadSelection_ = false;
            SetCursor(LoadCursorW(nullptr, IDC_CROSS));
            UpdateToolbarState();
            UpdateCropDimensionsDisplay();
            InvalidateImageViewport();
            if (!FullEditorVisible()) {
                ActivateModeGuidance();
            }
            return;
        }
        CancelCropMode();
    }

    void CancelCropMode(bool invalidate = true) {
        ClearCropDoubleClickRestore();
        if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform) {
            const bool hadDraft = editorCanvasTransformDraft_.has_value();
            DiscardEditorCanvasTransformDraft();
            cropDragMode_ = CropDragMode::None;
            if (GetCapture() == hwnd_) ReleaseCapture();
            RestoreEditorCropOverlayFromState();
            if (hadDraft) RefreshEditSessionPreview();
            SetCursor(LoadCursorW(nullptr, IDC_CROSS));
            if (invalidate) InvalidateImageViewport();
            return;
        }
        if (workspaceMode_ == WorkspaceMode::Crop) SetWorkspaceMode(WorkspaceMode::Normal);
        cropHasSelection_ = false;
        cropDragMode_ = CropDragMode::None;
        cropRotationDegrees_ = 0.0f;
        cropStartRotationDegrees_ = 0.0f;
        cropStartHadSelection_ = false;
        cropAspectSelection_ = CropAspectPreset::Free;
        if (GetCapture() == hwnd_) {
            ReleaseCapture();
        }
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateCropDimensionsDisplay();
        if (invalidate) {
            InvalidateImageViewport();
        }
    }

    D2D1_RECT_F CropRectToScreen(const D2D1_RECT_F& imageRect) const {
        if (!currentImage_) return D2D1::RectF();
        const D2D1_RECT_F destination = DestinationRect();
        const float scaleX = (destination.right - destination.left) / currentImage_->width;
        const float scaleY = (destination.bottom - destination.top) / currentImage_->height;
        return D2D1::RectF(
            destination.left + imageRect.left * scaleX,
            destination.top + imageRect.top * scaleY,
            destination.left + imageRect.right * scaleX,
            destination.top + imageRect.bottom * scaleY);
    }

    D2D1_RECT_F CropRectToScreen() const {
        return CropRectToScreen(cropRectImage_);
    }

    bool IsPointInsideCropSelectionScreen(
        int x, int y, const D2D1_RECT_F& imageRect, float /*rotationDegrees*/) const {
        // The crop frame stays horizontal/vertical upright on screen.
        const D2D1_RECT_F r = CropRectToScreen(imageRect);
        return IsPointInsideRect(r, static_cast<float>(x), static_cast<float>(y));
    }

    static D2D1_POINT_2F RotateCropPoint(D2D1_POINT_2F point, D2D1_POINT_2F center, float degrees) {
        constexpr float kPi = 3.14159265358979323846f;
        const float radians = degrees * kPi / 180.0f;
        const float c = std::cos(radians);
        const float sn = std::sin(radians);
        const float dx = point.x - center.x;
        const float dy = point.y - center.y;
        return D2D1::Point2F(center.x + dx * c - dy * sn, center.y + dx * sn + dy * c);
    }

    std::array<D2D1_POINT_2F, 4> CropScreenCorners() const {
        const D2D1_RECT_F r = CropRectToScreen();
        return {{
            D2D1::Point2F(r.left, r.top), D2D1::Point2F(r.right, r.top),
            D2D1::Point2F(r.right, r.bottom), D2D1::Point2F(r.left, r.bottom)}};
    }

    std::array<D2D1_POINT_2F, 4> CropImageCornersFor(float degrees, const D2D1_RECT_F& rect) const {
        const D2D1_POINT_2F c = D2D1::Point2F((rect.left + rect.right) * 0.5f, (rect.top + rect.bottom) * 0.5f);
        std::array<D2D1_POINT_2F, 4> points{{
            D2D1::Point2F(rect.left, rect.top), D2D1::Point2F(rect.right, rect.top),
            D2D1::Point2F(rect.right, rect.bottom), D2D1::Point2F(rect.left, rect.bottom)}};
        for (auto& point : points) point = RotateCropPoint(point, c, degrees);
        return points;
    }

    bool CropRotationFitsImage(float degrees, const D2D1_RECT_F& rect) const {
        if (!currentImage_) return false;
        const auto corners = CropImageCornersFor(degrees, rect);
        const float width = static_cast<float>(currentImage_->width);
        const float height = static_cast<float>(currentImage_->height);
        constexpr float kTolerance = 0.75f;
        for (const auto& p : corners) {
            if (p.x < -kTolerance || p.y < -kTolerance ||
                p.x > width + kTolerance || p.y > height + kTolerance) return false;
        }
        return true;
    }

    D2D1_RECT_F CropRectFittedToRotation(float degrees, const D2D1_RECT_F& baseRect) const {
        D2D1_RECT_F base = NormalizeRect(baseRect);
        if (!currentImage_ || CropRotationFitsImage(degrees, base)) return base;
        const float cx = (base.left + base.right) * 0.5f;
        const float cy = (base.top + base.bottom) * 0.5f;
        const float halfW = std::max(1.0f, (base.right - base.left) * 0.5f);
        const float halfH = std::max(1.0f, (base.bottom - base.top) * 0.5f);
        float low = 0.0f;
        float high = 1.0f;
        D2D1_RECT_F best = D2D1::RectF(cx - 1.0f, cy - 1.0f, cx + 1.0f, cy + 1.0f);
        for (int iteration = 0; iteration < 28; ++iteration) {
            const float scale = (low + high) * 0.5f;
            const D2D1_RECT_F candidate = D2D1::RectF(
                cx - halfW * scale, cy - halfH * scale,
                cx + halfW * scale, cy + halfH * scale);
            if (CropRotationFitsImage(degrees, candidate)) {
                low = scale;
                best = candidate;
            } else {
                high = scale;
            }
        }
        return best;
    }

    void ScaleCropRectToFitRotation() {
        if (!currentImage_ || !cropHasSelection_ || CropRotationFitsImage(cropRotationDegrees_, cropRectImage_)) return;
        cropRectImage_ = CropRectFittedToRotation(cropRotationDegrees_, cropRectImage_);
    }

    D2D1_POINT_2F ScreenToCropLocalImagePoint(float x, float y) const {
        // The crop frame stays horizontal/vertical upright on screen, so screen
        // handles map directly to upright cropRectImage_ coordinates.
        return ScreenToImagePoint(x, y);
    }

    void ReleaseCropRotateCursors() noexcept {
        for (HCURSOR& cursor : cropRotateCursors_) {
            if (cursor) {
                DestroyCursor(cursor);
                cursor = nullptr;
            }
        }
        cropRotateCursorDpi_ = 0u;
    }

    static HCURSOR CreateCropRotateCursor(int cornerIndex, int sizePx) {
        if (sizePx < 16 || sizePx > 96) return nullptr;
        BITMAPV5HEADER bi{};
        bi.bV5Size = sizeof(BITMAPV5HEADER);
        bi.bV5Width = sizePx;
        bi.bV5Height = -sizePx;
        bi.bV5Planes = 1;
        bi.bV5BitCount = 32;
        bi.bV5Compression = BI_BITFIELDS;
        bi.bV5RedMask = 0x00FF0000u;
        bi.bV5GreenMask = 0x0000FF00u;
        bi.bV5BlueMask = 0x000000FFu;
        bi.bV5AlphaMask = 0xFF000000u;

        void* bits = nullptr;
        HDC screenDc = GetDC(nullptr);
        HBITMAP colorBmp = screenDc ? CreateDIBSection(screenDc, reinterpret_cast<BITMAPINFO*>(&bi),
            DIB_RGB_COLORS, &bits, nullptr, 0) : nullptr;
        if (screenDc) ReleaseDC(nullptr, screenDc);
        if (!colorBmp || !bits) {
            if (colorBmp) DeleteObject(colorBmp);
            return nullptr;
        }

        const float half = static_cast<float>(sizePx) * 0.5f;
        const float s = static_cast<float>(sizePx) / 28.0f;
        constexpr float kPi = 3.14159265358979323846f;
        // Canonical cornerIndex == 0 (Top-Left): curved double-headed arrow
        // wrapping outside the top-left corner, arrowheads pointing down and right.
        const float arcCx = 4.0f * s;
        const float arcCy = 4.0f * s;
        const float arcR = 9.2f * s;
        const float theta0 = 190.0f * kPi / 180.0f;
        const float theta1 = 260.0f * kPi / 180.0f;
        const float strokeHalf = 1.15f * s;
        const float outlineW = 1.35f * s;

        struct Vec2 { float x; float y; };
        const auto sdTriangle = [](Vec2 p, Vec2 a, Vec2 b, Vec2 c) noexcept -> float {
            const auto edge = [&](Vec2 u, Vec2 v) noexcept {
                const Vec2 e{v.x - u.x, v.y - u.y};
                const Vec2 w{p.x - u.x, p.y - u.y};
                const float denom = std::max(1e-6f, e.x * e.x + e.y * e.y);
                const float t = std::clamp((w.x * e.x + w.y * e.y) / denom, 0.0f, 1.0f);
                const float dx = w.x - e.x * t;
                const float dy = w.y - e.y * t;
                return std::pair<float, float>{dx * dx + dy * dy, w.x * e.y - w.y * e.x};
            };
            const auto e0 = edge(a, b);
            const auto e1 = edge(b, c);
            const auto e2 = edge(c, a);
            const float minDistSq = std::min({e0.first, e1.first, e2.first});
            const bool inside = (e0.second >= 0.0f && e1.second >= 0.0f && e2.second >= 0.0f) ||
                                (e0.second <= 0.0f && e1.second <= 0.0f && e2.second <= 0.0f);
            return (inside ? -1.0f : 1.0f) * std::sqrt(minDistSq);
        };
        const auto makeArrow = [&](float angle, float dirSign) noexcept -> std::array<Vec2, 3> {
            const Vec2 base{arcCx + arcR * std::cos(angle), arcCy + arcR * std::sin(angle)};
            const Vec2 tan{-std::sin(angle) * dirSign, std::cos(angle) * dirSign};
            const Vec2 norm{-tan.y, tan.x};
            const float tipLen = 4.4f * s;
            const float backLen = 0.7f * s;
            const float wingW = 3.2f * s;
            return {{
                Vec2{base.x + tan.x * tipLen, base.y + tan.y * tipLen},
                Vec2{base.x - tan.x * backLen + norm.x * wingW, base.y - tan.y * backLen + norm.y * wingW},
                Vec2{base.x - tan.x * backLen - norm.x * wingW, base.y - tan.y * backLen - norm.y * wingW}
            }};
        };
        const auto arrow0 = makeArrow(theta0, -1.0f);
        const auto arrow1 = makeArrow(theta1, +1.0f);
        const Vec2 arcP0{arcCx + arcR * std::cos(theta0), arcCy + arcR * std::sin(theta0)};
        const Vec2 arcP1{arcCx + arcR * std::cos(theta1), arcCy + arcR * std::sin(theta1)};

        auto* pixels = static_cast<DWORD*>(bits);
        for (int y = 0; y < sizePx; ++y) {
            for (int x = 0; x < sizePx; ++x) {
                const float rx = (static_cast<float>(x) + 0.5f) - half;
                const float ry = (static_cast<float>(y) + 0.5f) - half;
                // Rotate pixel back by -cornerIndex * 90 deg into canonical Top-Left space.
                float ux = rx;
                float uy = ry;
                switch (cornerIndex & 3) {
                    case 1: ux = ry;  uy = -rx; break; // Top-Right
                    case 2: ux = -rx; uy = -ry; break; // Bottom-Right
                    case 3: ux = -ry; uy = rx;  break; // Bottom-Left
                    default: break;                    // Top-Left
                }
                const float dx = ux - arcCx;
                const float dy = uy - arcCy;
                float ang = std::atan2(dy, dx);
                if (ang < 0.0f) ang += 2.0f * kPi;
                float dArc = 0.0f;
                if (ang >= theta0 && ang <= theta1) {
                    dArc = std::fabs(std::sqrt(dx * dx + dy * dy) - arcR) - strokeHalf;
                } else {
                    const float d0 = std::hypot(ux - arcP0.x, uy - arcP0.y);
                    const float d1 = std::hypot(ux - arcP1.x, uy - arcP1.y);
                    dArc = std::min(d0, d1) - strokeHalf;
                }
                const Vec2 pt{ux, uy};
                const float dTri0 = sdTriangle(pt, arrow0[0], arrow0[1], arrow0[2]);
                const float dTri1 = sdTriangle(pt, arrow1[0], arrow1[1], arrow1[2]);
                const float dShape = std::min({dArc, dTri0, dTri1});

                const float whiteAlpha = std::clamp(0.5f - (dShape - outlineW), 0.0f, 1.0f);
                if (whiteAlpha <= 0.001f) {
                    pixels[static_cast<std::size_t>(y) * sizePx + x] = 0u;
                    continue;
                }
                const float darkAlpha = std::clamp(0.5f - dShape, 0.0f, 1.0f);
                // High-contrast dark core (#161616) inside crisp white halo (#FFFFFF).
                const float gray = 255.0f * (1.0f - darkAlpha) + 22.0f * darkAlpha;
                const BYTE a = static_cast<BYTE>(std::clamp<int>(static_cast<int>(std::lround(whiteAlpha * 255.0f)), 0, 255));
                const BYTE c = static_cast<BYTE>(std::clamp<int>(static_cast<int>(std::lround(gray * whiteAlpha)), 0, 255));
                pixels[static_cast<std::size_t>(y) * sizePx + x] =
                    (static_cast<DWORD>(a) << 24) |
                    (static_cast<DWORD>(c) << 16) |
                    (static_cast<DWORD>(c) << 8) |
                    static_cast<DWORD>(c);
            }
        }

        const int maskStride = ((sizePx + 31) / 32) * 4;
        std::vector<BYTE> maskBits(static_cast<std::size_t>(maskStride) * static_cast<std::size_t>(sizePx), 0u);
        HBITMAP maskBmp = CreateBitmap(sizePx, sizePx, 1, 1, maskBits.data());
        HCURSOR cursor = nullptr;
        if (maskBmp) {
            ICONINFO info{};
            info.fIcon = FALSE;
            info.xHotspot = static_cast<DWORD>(sizePx / 2);
            info.yHotspot = static_cast<DWORD>(sizePx / 2);
            info.hbmMask = maskBmp;
            info.hbmColor = colorBmp;
            cursor = CreateIconIndirect(&info);
            DeleteObject(maskBmp);
        }
        DeleteObject(colorBmp);
        return cursor;
    }

    HCURSOR GetCropRotateCursor(CropDragMode mode) {
        const UINT effectiveDpi = currentDpi_ == 0u ? 96u : currentDpi_;
        if (cropRotateCursorDpi_ != effectiveDpi) {
            ReleaseCropRotateCursors();
            const int sizePx = std::clamp(Ui(28), 24, 64);
            for (int i = 0; i < 4; ++i) {
                cropRotateCursors_[static_cast<std::size_t>(i)] = CreateCropRotateCursor(i, sizePx);
            }
            cropRotateCursorDpi_ = effectiveDpi;
        }
        std::size_t idx = 0u;
        switch (mode) {
            case CropDragMode::RotateTopLeft: idx = 0u; break;
            case CropDragMode::RotateTopRight: idx = 1u; break;
            case CropDragMode::RotateBottomRight: idx = 2u; break;
            case CropDragMode::RotateBottomLeft: idx = 3u; break;
            default: return LoadCursorW(nullptr, IDC_HAND);
        }
        return cropRotateCursors_[idx] ? cropRotateCursors_[idx] : LoadCursorW(nullptr, IDC_HAND);
    }

    CropDragMode HitTestCrop(int x, int y) const {
        if (!cropHasSelection_) return CropDragMode::Create;
        const D2D1_RECT_F rect = CropRectToScreen();
        const float px = static_cast<float>(x);
        const float py = static_cast<float>(y);
        const float resizeMargin = UiF(9.0f);
        const bool nearLeft = std::fabs(px - rect.left) <= resizeMargin;
        const bool nearRight = std::fabs(px - rect.right) <= resizeMargin;
        const bool nearTop = std::fabs(py - rect.top) <= resizeMargin;
        const bool nearBottom = std::fabs(py - rect.bottom) <= resizeMargin;
        const bool withinX = px >= rect.left - resizeMargin && px <= rect.right + resizeMargin;
        const bool withinY = py >= rect.top - resizeMargin && py <= rect.bottom + resizeMargin;
        if (nearLeft && nearTop) return CropDragMode::TopLeft;
        if (nearRight && nearTop) return CropDragMode::TopRight;
        if (nearLeft && nearBottom) return CropDragMode::BottomLeft;
        if (nearRight && nearBottom) return CropDragMode::BottomRight;
        if (nearLeft && withinY) return CropDragMode::Left;
        if (nearRight && withinY) return CropDragMode::Right;
        if (nearTop && withinX) return CropDragMode::Top;
        if (nearBottom && withinX) return CropDragMode::Bottom;
        if (px >= rect.left && px <= rect.right && py >= rect.top && py <= rect.bottom) return CropDragMode::Move;

        // Anywhere outside the crop box triggers rotation; pick the quadrant
        // relative to the crop center so the curved rotation cursor always wraps
        // naturally around the selection frame.
        const float cx = (rect.left + rect.right) * 0.5f;
        const float cy = (rect.top + rect.bottom) * 0.5f;
        if (px < cx && py < cy) return CropDragMode::RotateTopLeft;
        if (px >= cx && py < cy) return CropDragMode::RotateTopRight;
        if (px >= cx && py >= cy) return CropDragMode::RotateBottomRight;
        return CropDragMode::RotateBottomLeft;
    }

    void UpdateCropCursor(int x, int y) {
        const CropDragMode mode = cropDragMode_ != CropDragMode::None ? cropDragMode_ : HitTestCrop(x, y);
        if (IsCropRotateDragMode(mode)) {
            SetCursor(GetCropRotateCursor(mode));
            return;
        }
        LPCWSTR cursor = IDC_CROSS;
        switch (mode) {
            case CropDragMode::Move: cursor = IDC_SIZEALL; break;
            case CropDragMode::Left:
            case CropDragMode::Right: cursor = IDC_SIZEWE; break;
            case CropDragMode::Top:
            case CropDragMode::Bottom: cursor = IDC_SIZENS; break;
            case CropDragMode::TopLeft:
            case CropDragMode::BottomRight: cursor = IDC_SIZENWSE; break;
            case CropDragMode::TopRight:
            case CropDragMode::BottomLeft: cursor = IDC_SIZENESW; break;
            default: cursor = IDC_CROSS; break;
        }
        SetCursor(LoadCursorW(nullptr, cursor));
    }

    void ResetPendingEditorCropSelection() {
        if (!CropOverlayInteractive() || !CurrentOperationGate().CanMutateImage().allowed) return;
        DiscardEditorCanvasTransformDraft();
        cropDragMode_ = CropDragMode::None;
        editorTransformPreviewActive_ = false;
        SelectWholeEditorCropImage();
        preservePendingCropOverlayOnce_ = true;
        RefreshEditSessionPreview();
    }

    bool HasAppliedEditorCrop() const noexcept {
        if (!editWorkspaceRuntime_.Active()) return false;
        const auto& c = CurrentEditSessionState().crop;
        return c.enabled && (c.left != 0.0f || c.top != 0.0f || c.right != 1.0f ||
            c.bottom != 1.0f || c.rotationDegrees != 0.0f || c.scale != 1.0);
    }

    void ClearAppliedEditorCrop() {
        if (!HasAppliedEditorCrop() || editActiveTool_ != fasticc::EditTool::CropTransform ||
            !CurrentOperationGate().CanMutateImage().allowed) return;
        auto& session = editWorkspaceRuntime_.Session();
        auto draft = session.BeginCanvasTransformDraft();
        if (!draft) return;
        // Only the crop operation is cleared; whole-image orientation, resize,
        // expand, DPI and their independent settings remain intact.
        draft->crop.ClearSelection();
        if (!session.CommitCanvasTransformDraft(*draft, L"清除已应用裁剪")) return;
        DiscardEditorCanvasTransformDraft();
        dirty_ = session.HasUnsavedChanges();
        editorTransformPreviewActive_ = false;
        RebaseCanvasTransformView(false, false);
        RefreshEditSessionPreview();
        SelectWholeEditorCropImage();
        UpdateEditorControlTexts();
        UpdateTitle();
    }

    void SelectWholeEditorCropImage() {
        ClearCropDoubleClickRestore();
        if (!currentImage_) return;
        cropRectImage_ = D2D1::RectF(0.0f, 0.0f,
            static_cast<float>(currentImage_->width), static_cast<float>(currentImage_->height));
        cropHasSelection_ = true;
        cropRotationDegrees_ = 0.0f;
        cropAspectSelection_ = CropAspectPreset::Original;
        UpdateCropDimensionsDisplay();
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void BeginCropDrag(int x, int y) {
        ClearCropDoubleClickRestore();
        cropDragStartScreen_ = POINT{x, y};
        cropDragMoved_ = false;
        cropStartHadSelection_ = cropHasSelection_;
        cropDragMode_ = HitTestCrop(x, y);
        cropStartRect_ = cropRectImage_;
        cropStartRotationDegrees_ = cropRotationDegrees_;
        cropStartAspectSelection_ = cropAspectSelection_;
        if (IsCropRotateDragMode(cropDragMode_)) {
            const D2D1_RECT_F r = CropRectToScreen();
            const float cx = (r.left + r.right) * 0.5f;
            const float cy = (r.top + r.bottom) * 0.5f;
            cropRotateStartMouseRadians_ = std::atan2(static_cast<float>(y) - cy, static_cast<float>(x) - cx);
        } else {
            cropStartMouseImage_ = cropDragMode_ == CropDragMode::Move
                ? ScreenToImagePoint(static_cast<float>(x), static_cast<float>(y))
                : ScreenToCropLocalImagePoint(static_cast<float>(x), static_cast<float>(y));
            cropAnchorImage_ = cropStartMouseImage_;
        }
        if (cropDragMode_ == CropDragMode::Create) {
            cropRotationDegrees_ = 0.0f;
            if (!editWorkspaceRuntime_.Active() || editActiveTool_ != fasticc::EditTool::CropTransform)
                cropStartRotationDegrees_ = 0.0f;
            cropHasSelection_ = true;
            cropRectImage_ = D2D1::RectF(cropAnchorImage_.x, cropAnchorImage_.y,
                cropAnchorImage_.x, cropAnchorImage_.y);
        }
        lastMouse_.x = x;
        lastMouse_.y = y;
        BeginPointerInteraction(fasticc::PointerInteractionOwner::CropDrag);
    }

    void ClampCropRect(D2D1_RECT_F& rect) const {
        if (!currentImage_) return;
        rect = NormalizeRect(rect);
        const float width = rect.right - rect.left;
        const float height = rect.bottom - rect.top;
        if (rect.left < 0.0f) { rect.left = 0.0f; rect.right = std::min(static_cast<float>(currentImage_->width), width); }
        if (rect.top < 0.0f) { rect.top = 0.0f; rect.bottom = std::min(static_cast<float>(currentImage_->height), height); }
        if (rect.right > currentImage_->width) { rect.right = static_cast<float>(currentImage_->width); rect.left = std::max(0.0f, rect.right - width); }
        if (rect.bottom > currentImage_->height) { rect.bottom = static_cast<float>(currentImage_->height); rect.top = std::max(0.0f, rect.bottom - height); }
        rect.left = std::clamp(rect.left, 0.0f, static_cast<float>(currentImage_->width));
        rect.right = std::clamp(rect.right, 0.0f, static_cast<float>(currentImage_->width));
        rect.top = std::clamp(rect.top, 0.0f, static_cast<float>(currentImage_->height));
        rect.bottom = std::clamp(rect.bottom, 0.0f, static_cast<float>(currentImage_->height));
    }

    void ClampAspectCropRect(D2D1_RECT_F& rect, double aspect) const {
        if (!currentImage_ || !std::isfinite(aspect) || aspect <= 0.0) return;
        rect = NormalizeRect(rect);
        float width = std::max(2.0f, rect.right - rect.left);
        float height = width / static_cast<float>(aspect);
        if (height < 2.0f) { height = 2.0f; width = height * static_cast<float>(aspect); }
        const float imageWidth = static_cast<float>(currentImage_->width);
        const float imageHeight = static_cast<float>(currentImage_->height);
        if (width > imageWidth) { width = imageWidth; height = width / static_cast<float>(aspect); }
        if (height > imageHeight) { height = imageHeight; width = height * static_cast<float>(aspect); }
        const float centerX = (rect.left + rect.right) * 0.5f;
        const float centerY = (rect.top + rect.bottom) * 0.5f;
        rect.left = centerX - width * 0.5f; rect.right = rect.left + width;
        rect.top = centerY - height * 0.5f; rect.bottom = rect.top + height;
        if (rect.left < 0.0f) { rect.right -= rect.left; rect.left = 0.0f; }
        if (rect.top < 0.0f) { rect.bottom -= rect.top; rect.top = 0.0f; }
        if (rect.right > imageWidth) { const float d = rect.right - imageWidth; rect.left -= d; rect.right = imageWidth; }
        if (rect.bottom > imageHeight) { const float d = rect.bottom - imageHeight; rect.top -= d; rect.bottom = imageHeight; }
        rect.left = std::max(0.0f, rect.left); rect.top = std::max(0.0f, rect.top);
    }

    void MakeAspectFromAnchor(D2D1_POINT_2F anchor, D2D1_POINT_2F cursor,
        double aspect, D2D1_RECT_F& rect) const {
        float dx = cursor.x - anchor.x;
        float dy = cursor.y - anchor.y;
        const float signX = dx < 0.0f ? -1.0f : 1.0f;
        const float signY = dy < 0.0f ? -1.0f : 1.0f;
        float width = std::fabs(dx);
        float height = std::fabs(dy);
        if (width / static_cast<float>(aspect) >= height) height = width / static_cast<float>(aspect);
        else width = height * static_cast<float>(aspect);
        rect = D2D1::RectF(anchor.x, anchor.y, anchor.x + signX * width, anchor.y + signY * height);
        ClampAspectCropRect(rect, aspect);
    }

    void MakeSquareFromAnchor(D2D1_POINT_2F anchor, D2D1_POINT_2F cursor, D2D1_RECT_F& rect) const {
        float dx = cursor.x - anchor.x;
        float dy = cursor.y - anchor.y;
        const float side = std::max(std::fabs(dx), std::fabs(dy));
        dx = dx < 0.0f ? -side : side;
        dy = dy < 0.0f ? -side : side;
        rect = D2D1::RectF(anchor.x, anchor.y, anchor.x + dx, anchor.y + dy);
        ClampCropRect(rect);
    }

    void UpdateCropDrag(int x, int y, bool shiftHeld) {
        if (!currentImage_) return;
        if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform && !cropDragMoved_) {
            cropDragMoved_ = std::abs(x - cropDragStartScreen_.x) >= std::max(1, GetSystemMetrics(SM_CXDRAG)) ||
                std::abs(y - cropDragStartScreen_.y) >= std::max(1, GetSystemMetrics(SM_CYDRAG));
            if (!cropDragMoved_) return;
        }
        lastMouse_.x = x; lastMouse_.y = y;
        if (IsCropRotateDragMode(cropDragMode_)) {
            const D2D1_RECT_F r = CropRectToScreen();
            const float cx = (r.left + r.right) * 0.5f;
            const float cy = (r.top + r.bottom) * 0.5f;
            constexpr float kPi = 3.14159265358979323846f;
            const float mouseAngle = std::atan2(static_cast<float>(y) - cy, static_cast<float>(x) - cx);
            // Canvas renders rotated by -cropRotationDegrees_, so dragging
            // clockwise (+mouseDelta) decrements degrees and rotates the canvas
            // clockwise 1:1 with the pointer while keeping the crop frame upright.
            float degrees = cropStartRotationDegrees_ - (mouseAngle - cropRotateStartMouseRadians_) * 180.0f / kPi;
            while (degrees > 180.0f) degrees -= 360.0f;
            while (degrees < -180.0f) degrees += 360.0f;
            if (shiftHeld) degrees = std::round(degrees / 15.0f) * 15.0f;
            const D2D1_RECT_F fitted = CropRectFittedToRotation(degrees, cropStartRect_);
            if ((fitted.right - fitted.left) >= 2.0f && (fitted.bottom - fitted.top) >= 2.0f) {
                cropRectImage_ = fitted;
                cropRotationDegrees_ = degrees;
            }
            UpdateCropDimensionsDisplay();
            InvalidateMouseDrivenViewport();
            return;
        }

        const D2D1_POINT_2F point = cropDragMode_ == CropDragMode::Move
            ? ScreenToImagePoint(static_cast<float>(x), static_cast<float>(y))
            : ScreenToCropLocalImagePoint(static_cast<float>(x), static_cast<float>(y));
        D2D1_RECT_F rect = cropStartRect_;
        const double activeAspect = ActiveCropAspect();
        const bool locked = activeAspect > 0.0;
        if (cropDragMode_ == CropDragMode::Create) {
            if (locked) MakeAspectFromAnchor(cropAnchorImage_, point, activeAspect, rect);
            else if (shiftHeld) MakeSquareFromAnchor(cropAnchorImage_, point, rect);
            else { rect = NormalizeRect(D2D1::RectF(cropAnchorImage_.x, cropAnchorImage_.y, point.x, point.y)); ClampCropRect(rect); }
        } else if (cropDragMode_ == CropDragMode::Move) {
            const float dx = point.x - cropStartMouseImage_.x;
            const float dy = point.y - cropStartMouseImage_.y;
            rect.left += dx; rect.right += dx; rect.top += dy; rect.bottom += dy;
            ClampCropRect(rect);
            if (!CropRotationFitsImage(cropRotationDegrees_, rect)) {
                // Clamp the translation against rotated corners instead of resizing.
                const auto corners = CropImageCornersFor(cropRotationDegrees_, rect);
                float minX = corners[0].x, maxX = corners[0].x, minY = corners[0].y, maxY = corners[0].y;
                for (const auto& c : corners) { minX = std::min(minX,c.x); maxX=std::max(maxX,c.x); minY=std::min(minY,c.y); maxY=std::max(maxY,c.y); }
                float tx = 0.0f, ty = 0.0f;
                if (minX < 0.0f) tx = -minX;
                else if (maxX > currentImage_->width) tx = static_cast<float>(currentImage_->width) - maxX;
                if (minY < 0.0f) ty = -minY;
                else if (maxY > currentImage_->height) ty = static_cast<float>(currentImage_->height) - maxY;
                rect.left += tx; rect.right += tx; rect.top += ty; rect.bottom += ty;
            }
        } else if (locked) {
            D2D1_POINT_2F anchor{};
            switch (cropDragMode_) {
                case CropDragMode::TopLeft: anchor = D2D1::Point2F(cropStartRect_.right, cropStartRect_.bottom); break;
                case CropDragMode::TopRight: anchor = D2D1::Point2F(cropStartRect_.left, cropStartRect_.bottom); break;
                case CropDragMode::BottomLeft: anchor = D2D1::Point2F(cropStartRect_.right, cropStartRect_.top); break;
                case CropDragMode::BottomRight: anchor = D2D1::Point2F(cropStartRect_.left, cropStartRect_.top); break;
                default: break;
            }
            if (cropDragMode_ == CropDragMode::TopLeft || cropDragMode_ == CropDragMode::TopRight ||
                cropDragMode_ == CropDragMode::BottomLeft || cropDragMode_ == CropDragMode::BottomRight) {
                MakeAspectFromAnchor(anchor, point, activeAspect, rect);
            } else if (cropDragMode_ == CropDragMode::Left || cropDragMode_ == CropDragMode::Right) {
                const float fixedX = cropDragMode_ == CropDragMode::Left ? cropStartRect_.right : cropStartRect_.left;
                const float width = std::max(2.0f, std::fabs(point.x - fixedX));
                const float height = width / static_cast<float>(activeAspect);
                const float centerY = (cropStartRect_.top + cropStartRect_.bottom) * 0.5f;
                rect = cropDragMode_ == CropDragMode::Left
                    ? D2D1::RectF(fixedX - width, centerY - height * 0.5f, fixedX, centerY + height * 0.5f)
                    : D2D1::RectF(fixedX, centerY - height * 0.5f, fixedX + width, centerY + height * 0.5f);
                ClampAspectCropRect(rect, activeAspect);
            } else {
                const float fixedY = cropDragMode_ == CropDragMode::Top ? cropStartRect_.bottom : cropStartRect_.top;
                const float height = std::max(2.0f, std::fabs(point.y - fixedY));
                const float width = height * static_cast<float>(activeAspect);
                const float centerX = (cropStartRect_.left + cropStartRect_.right) * 0.5f;
                rect = cropDragMode_ == CropDragMode::Top
                    ? D2D1::RectF(centerX - width * 0.5f, fixedY - height, centerX + width * 0.5f, fixedY)
                    : D2D1::RectF(centerX - width * 0.5f, fixedY, centerX + width * 0.5f, fixedY + height);
                ClampAspectCropRect(rect, activeAspect);
            }
        } else {
            if (cropDragMode_ == CropDragMode::Left || cropDragMode_ == CropDragMode::TopLeft || cropDragMode_ == CropDragMode::BottomLeft) rect.left = point.x;
            if (cropDragMode_ == CropDragMode::Right || cropDragMode_ == CropDragMode::TopRight || cropDragMode_ == CropDragMode::BottomRight) rect.right = point.x;
            if (cropDragMode_ == CropDragMode::Top || cropDragMode_ == CropDragMode::TopLeft || cropDragMode_ == CropDragMode::TopRight) rect.top = point.y;
            if (cropDragMode_ == CropDragMode::Bottom || cropDragMode_ == CropDragMode::BottomLeft || cropDragMode_ == CropDragMode::BottomRight) rect.bottom = point.y;
            rect = NormalizeRect(rect); ClampCropRect(rect);
        }
        rect = NormalizeRect(rect);
        if (std::fabs(cropRotationDegrees_) <= 0.001f || CropRotationFitsImage(cropRotationDegrees_, rect)) {
            cropRectImage_ = rect;
        }
        UpdateCropDimensionsDisplay();
        InvalidateMouseDrivenViewport();
    }

    std::shared_ptr<DecodedImage> MakeRotatedImage(bool clockwise) const {
        if (!currentImage_) {
            return nullptr;
        }
        auto result = std::make_shared<DecodedImage>();
        result->width = currentImage_->height;
        result->height = currentImage_->width;
        result->srgbPixels.resize(static_cast<size_t>(result->width) * result->height * 4u);

        for (UINT y = 0; y < result->height; ++y) {
            for (UINT x = 0; x < result->width; ++x) {
                UINT sourceX = 0;
                UINT sourceY = 0;
                if (clockwise) {
                    sourceX = y;
                    sourceY = currentImage_->height - 1u - x;
                } else {
                    sourceX = currentImage_->width - 1u - y;
                    sourceY = x;
                }
                const BYTE* source = currentImage_->srgbPixels.data() +
                    (static_cast<size_t>(sourceY) * currentImage_->width + sourceX) * 4u;
                BYTE* destination = result->srgbPixels.data() +
                    (static_cast<size_t>(y) * result->width + x) * 4u;
                memcpy(destination, source, 4u);
            }
        }
        return result;
    }

    std::shared_ptr<DecodedImage> MakeFlippedImage(bool horizontal) const {
        if (!currentImage_ || currentImage_->width == 0u || currentImage_->height == 0u) {
            return nullptr;
        }
        const auto& pixels = currentImage_->srgbPixels.empty()
            ? currentImage_->displayPixels : currentImage_->srgbPixels;
        const std::size_t expected = static_cast<std::size_t>(currentImage_->width) *
            currentImage_->height * 4u;
        if (pixels.size() < expected) return nullptr;

        auto result = std::make_shared<DecodedImage>();
        result->width = currentImage_->width;
        result->height = currentImage_->height;
        result->sourceWidth = currentImage_->sourceWidth;
        result->sourceHeight = currentImage_->sourceHeight;
        result->usedEmbeddedIcc = currentImage_->usedEmbeddedIcc;
        result->ignoredBrokenIcc = currentImage_->ignoredBrokenIcc;
        result->fromRawPreview = currentImage_->fromRawPreview;
        result->fromPsdPreview = currentImage_->fromPsdPreview;
        result->sequenceProxy = currentImage_->sequenceProxy;
        result->displayProxy = currentImage_->displayProxy;
        result->srgbPixels.resize(expected);
        for (UINT y = 0u; y < result->height; ++y) {
            const UINT sourceY = horizontal ? y : result->height - 1u - y;
            for (UINT x = 0u; x < result->width; ++x) {
                const UINT sourceX = horizontal ? result->width - 1u - x : x;
                const BYTE* source = pixels.data() +
                    (static_cast<std::size_t>(sourceY) * result->width + sourceX) * 4u;
                BYTE* destination = result->srgbPixels.data() +
                    (static_cast<std::size_t>(y) * result->width + x) * 4u;
                memcpy(destination, source, 4u);
            }
        }
        return result;
    }

    bool RefreshDisplayPixels(DecodedImage& image) {
        const std::size_t expected =
            static_cast<std::size_t>(image.width) * image.height * 4u;
        if (image.width == 0 || image.height == 0 || image.srgbPixels.size() < expected) {
            return false;
        }

        const HRESULT displayHr = ConvertSrgbPixelsForMonitor(
            wicFactory_, image.width, image.height, image.srgbPixels,
            monitorProfilePath_, image.displayPixels, {}, &image.displayColor);
        const bool converted = displayHr == S_OK && image.displayPixels.size() >= expected;
        if (FAILED(displayHr)) {
            image.displayPixels = image.srgbPixels;
            image.displayColor = {fasticc::ColorState::DisplayPrepared,
                fasticc::ColorEncoding::SRGB, {fasticc::ColorProfileKind::StandardSRGB, "sRGB"}};
        }

        // Edits create a new sRGB image state. Drop any old per-frame monitor
        // conversion; decoded animations rebuild all managed frames off-thread,
        // while this synchronous edit path keeps the lazy fallback available.
        image.animationDisplayFrames.clear();
        const auto cacheOwner = animationDisplayCacheOwner_.lock();
        if (cacheOwner.get() == &image) {
            animationDisplayCacheOwner_.reset();
            animationDisplayFrameCache_.clear();
            animationDisplayFrameLru_.clear();
        }
        return converted || displayHr == S_FALSE;
    }

    bool GetContainerFormatForPath(
        const std::wstring& path,
        GUID& container,
        IWICImagingFactory* factoryOverride = nullptr) {
        IWICImagingFactory* factory = factoryOverride ? factoryOverride : wicFactory_;
        if (!factory) return false;
        IWICBitmapDecoder* decoder = nullptr;
        HRESULT hr = factory->CreateDecoderFromFilename(
            path.c_str(),
            nullptr,
            GENERIC_READ,
            WICDecodeMetadataCacheOnDemand,
            &decoder);
        if (SUCCEEDED(hr)) {
            hr = decoder->GetContainerFormat(&container);
        }
        SafeRelease(decoder);
        if (SUCCEEDED(hr)) {
            return true;
        }

        const std::wstring extension = ToLower(std::filesystem::path(path).extension().wstring());
        if (fasticc::IsJpegFamilyExtension(extension)) {
            container = GUID_ContainerFormatJpeg;
        } else if (extension == L".png") {
            container = GUID_ContainerFormatPng;
        } else if (extension == L".bmp" || extension == L".dib" || extension == L".rle") {
            container = GUID_ContainerFormatBmp;
        } else if (extension == L".tif" || extension == L".tiff") {
            container = GUID_ContainerFormatTiff;
        } else if (extension == L".wdp" || extension == L".jxr" || extension == L".hdp") {
            container = GUID_ContainerFormatWmp;
        } else {
            return false;
        }
        return true;
    }

    static HRESULT ReadBatchFrameIccProfile(
        IWICImagingFactory* factory,
        IWICBitmapFrameDecode* frame,
        std::vector<BYTE>& profile,
        bool& profileWasPresent) noexcept {
        profile.clear();
        profileWasPresent = false;
        if (!factory || !frame) return E_INVALIDARG;
        UINT count = 0u;
        const HRESULT countHr = frame->GetColorContexts(0u, nullptr, &count);
        if (FAILED(countHr) || count == 0u) return S_OK;
        std::array<Microsoft::WRL::ComPtr<IWICColorContext>, 16> owners;
        std::array<IWICColorContext*, 16> contexts{};
        if (count > contexts.size()) return S_FALSE;
        for (UINT index = 0; index < count; ++index) {
            const HRESULT hr = factory->CreateColorContext(owners[index].GetAddressOf());
            if (FAILED(hr)) return hr;
            contexts[index] = owners[index].Get();
        }
        UINT actual = 0u;
        const HRESULT hr = frame->GetColorContexts(count, contexts.data(), &actual);
        if (FAILED(hr)) return hr;
        for (UINT index = 0u; index < (std::min)(count, actual); ++index) {
            IWICColorContext* context = contexts[index];
            WICColorContextType type = WICColorContextUninitialized;
            if (FAILED(context->GetType(&type)) || type != WICColorContextProfile) continue;
            profileWasPresent = true;
            UINT bytes = 0u;
            if (FAILED(context->GetProfileBytes(0u, nullptr, &bytes)) ||
                bytes < 128u || bytes > fasticc::kMaximumIccProfileBytes) continue;
            std::vector<BYTE> candidate;
            try { candidate.resize(bytes); }
            catch (...) { return E_OUTOFMEMORY; }
            if (FAILED(context->GetProfileBytes(bytes, candidate.data(), &bytes)) ||
                bytes > candidate.size()) continue;
            candidate.resize(bytes);
            if (!ValidateIccProfile(candidate)) continue;
            profile = std::move(candidate);
            return S_OK;
        }
        return profileWasPresent ? S_FALSE : S_OK;
    }

    static HRESULT CopyBatchNativePixels(
        IWICBitmapSource* source,
        UINT width,
        UINT height,
        UINT bytesPerPixel,
        std::vector<BYTE>& pixels,
        const fasticc::BatchConversionCancellationProbe& shouldCancel) {
        pixels.clear();
        const std::uint64_t stride64 = static_cast<std::uint64_t>(width) * bytesPerPixel;
        const std::uint64_t bytes64 = stride64 * height;
        if (!source || width == 0u || height == 0u || width > INT_MAX || height > INT_MAX ||
            bytesPerPixel == 0u ||
            stride64 > UINT_MAX || bytes64 > UINT_MAX || bytes64 > SIZE_MAX) {
            return E_INVALIDARG;
        }
        try { pixels.resize(static_cast<std::size_t>(bytes64)); }
        catch (...) { return E_OUTOFMEMORY; }
        constexpr UINT kRowsPerChunk = 64u;
        for (UINT y = 0u; y < height; y += kRowsPerChunk) {
            if (shouldCancel && shouldCancel()) {
                pixels.clear();
                return HRESULT_FROM_WIN32(ERROR_CANCELLED);
            }
            const UINT rows = (std::min)(kRowsPerChunk, height - y);
            const UINT chunkBytes = static_cast<UINT>(stride64 * rows);
            WICRect rect{0, static_cast<INT>(y), static_cast<INT>(width), static_cast<INT>(rows)};
            const HRESULT hr = source->CopyPixels(&rect, static_cast<UINT>(stride64),
                chunkBytes, pixels.data() + static_cast<std::size_t>(stride64) * y);
            if (FAILED(hr)) {
                pixels.clear();
                return hr;
            }
        }
        return S_OK;
    }

    static HRESULT DecodeBatchNativeColorInput(
        IWICImagingFactory* factory,
        const std::wstring& path,
        const fasticc::BatchConversionCancellationProbe& shouldCancel,
        BatchNativeColorInput& output) {
        output = BatchNativeColorInput{};
        if (!factory || path.empty()) return E_INVALIDARG;
        if (shouldCancel && shouldCancel()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);

        Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
        Microsoft::WRL::ComPtr<IWICBitmapSource> oriented;
        HRESULT hr = factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf());
        GUID sourceContainer{};
        if (SUCCEEDED(hr)) hr = decoder->GetContainerFormat(&sourceContainer);
        if (FAILED(hr)) return hr;
        if (sourceContainer == GUID_ContainerFormatPng) {
            if (HasAnimatedPngControlChunk(path)) return S_FALSE;
        } else if (sourceContainer != GUID_ContainerFormatJpeg &&
                   sourceContainer != GUID_ContainerFormatTiff &&
                   sourceContainer != GUID_ContainerFormatBmp) {
            return S_FALSE;
        }
        UINT frameCount = 0u;
        hr = decoder->GetFrameCount(&frameCount);
        if (FAILED(hr)) return hr;
        if (frameCount != 1u) return S_FALSE;
        hr = decoder->GetFrame(0u, frame.GetAddressOf());
        WICPixelFormatGUID sourceFormat{};
        if (SUCCEEDED(hr)) hr = frame->GetPixelFormat(&sourceFormat);
        if (FAILED(hr)) return hr;
        BatchNativeColorInput candidate{};
        candidate.model = BatchColorModelForPixelFormat(sourceFormat);
        if (candidate.model == BatchNativeColorModel::Unsupported) return S_FALSE;
        bool profilePresent = false;
        hr = ReadBatchFrameIccProfile(factory, frame.Get(), candidate.iccProfile, profilePresent);
        if (hr != S_OK) return hr;
        if ((candidate.iccProfile.empty() && candidate.model == BatchNativeColorModel::Rgb) ||
            (!candidate.iccProfile.empty() &&
                BatchColorModelForIcc(candidate.iccProfile) != candidate.model)) {
            return S_FALSE;
        }

        hr = fasticc::CreateOrientedSource(factory, frame.Get(), oriented.GetAddressOf());
        if (SUCCEEDED(hr)) hr = oriented->GetSize(&candidate.width, &candidate.height);
        if (FAILED(hr)) return hr;
        if (candidate.width == 0u || candidate.height == 0u ||
            candidate.width > INT_MAX || candidate.height > INT_MAX) return S_FALSE;

        if (candidate.model == BatchNativeColorModel::Cmyk) {
            candidate.pixelFormat = GUID_WICPixelFormat32bppCMYK;
            candidate.bytesPerPixel = 4u;
            std::vector<BYTE> alpha;
            hr = CopyCanonicalCmyk8(oriented.Get(), candidate.width, candidate.height,
                candidate.pixels, alpha, shouldCancel);
            if (FAILED(hr)) return hr;
            if (std::any_of(alpha.begin(), alpha.end(), [](BYTE value) { return value != 255u; })) {
                return S_FALSE;
            }
        } else {
            WICPixelFormatGUID orientedFormat{};
            hr = oriented->GetPixelFormat(&orientedFormat);
            if (FAILED(hr)) return hr;
            if (BatchColorModelForPixelFormat(orientedFormat) != candidate.model) return S_FALSE;
            candidate.pixelFormat = candidate.model == BatchNativeColorModel::Gray
                ? GUID_WICPixelFormat8bppGray
                : (orientedFormat == GUID_WICPixelFormat24bppBGR ||
                    orientedFormat == GUID_WICPixelFormat32bppBGR ||
                    orientedFormat == GUID_WICPixelFormat48bppRGB
                        ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA);
            candidate.hasAlpha = candidate.pixelFormat == GUID_WICPixelFormat32bppBGRA;
            candidate.bytesPerPixel = candidate.model == BatchNativeColorModel::Gray ? 1u
                : (candidate.hasAlpha ? 4u : 3u);
            Microsoft::WRL::ComPtr<IWICFormatConverter> converter;
            IWICBitmapSource* pixels = oriented.Get();
            if (orientedFormat != candidate.pixelFormat) {
                hr = factory->CreateFormatConverter(converter.GetAddressOf());
                if (SUCCEEDED(hr)) hr = converter->Initialize(pixels, candidate.pixelFormat,
                    WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
                if (FAILED(hr)) return hr;
                pixels = converter.Get();
            }
            hr = CopyBatchNativePixels(pixels, candidate.width, candidate.height,
                candidate.bytesPerPixel, candidate.pixels, shouldCancel);
            if (FAILED(hr)) return hr;
            if (candidate.hasAlpha) {
                for (std::size_t offset = 3u; offset < candidate.pixels.size(); offset += 4u) {
                    if (candidate.pixels[offset] != 255u) {
                        candidate.meaningfulAlpha = true;
                        break;
                    }
                }
            }
        }
        output = std::move(candidate);
        return S_OK;
    }

    static HRESULT ResizeBatchNativeColorInput(
        const BatchNativeColorInput& source,
        UINT targetWidth,
        UINT targetHeight,
        const fasticc::BatchConversionCancellationProbe& shouldCancel,
        BatchNativeColorInput& output) {
        output = BatchNativeColorInput{};
        if (source.width == 0u || source.height == 0u || targetWidth == 0u || targetHeight == 0u ||
            source.bytesPerPixel == 0u) return E_INVALIDARG;
        if (targetWidth == source.width && targetHeight == source.height) {
            try { output = source; }
            catch (...) { return E_OUTOFMEMORY; }
            return S_OK;
        }
        const std::uint64_t stride64 = static_cast<std::uint64_t>(targetWidth) * source.bytesPerPixel;
        const std::uint64_t bytes64 = stride64 * targetHeight;
        const std::uint64_t sourceBytes64 = static_cast<std::uint64_t>(source.width) *
            source.height * source.bytesPerPixel;
        if (stride64 > UINT_MAX || bytes64 > UINT_MAX || bytes64 > SIZE_MAX ||
            sourceBytes64 > source.pixels.size()) return E_OUTOFMEMORY;
        try {
            output.iccProfile = source.iccProfile;
            output.pixels.resize(static_cast<std::size_t>(bytes64));
        } catch (...) {
            output = BatchNativeColorInput{};
            return E_OUTOFMEMORY;
        }

        output.width = targetWidth;
        output.height = targetHeight;
        output.bytesPerPixel = source.bytesPerPixel;
        output.pixelFormat = source.pixelFormat;
        output.model = source.model;
        output.hasAlpha = source.hasAlpha;
        output.meaningfulAlpha = false;
        const UINT channels = source.bytesPerPixel;
        const bool straightAlpha = IsEqualGUID(source.pixelFormat, GUID_WICPixelFormat32bppBGRA);
        constexpr UINT kRowsPerChunk = 32u;
        for (UINT y = 0u; y < targetHeight; ++y) {
            if ((y % kRowsPerChunk) == 0u && shouldCancel && shouldCancel()) {
                output = BatchNativeColorInput{};
                return HRESULT_FROM_WIN32(ERROR_CANCELLED);
            }
            const double sourceY = ((static_cast<double>(y) + 0.5) * source.height / targetHeight) - 0.5;
            const double clampedY = (std::max)(0.0, (std::min)(sourceY, static_cast<double>(source.height - 1u)));
            const UINT y0 = static_cast<UINT>(clampedY);
            const UINT y1 = (std::min)(y0 + 1u, source.height - 1u);
            const double fy = clampedY - y0;
            for (UINT x = 0u; x < targetWidth; ++x) {
                const double sourceX = ((static_cast<double>(x) + 0.5) * source.width / targetWidth) - 0.5;
                const double clampedX = (std::max)(0.0, (std::min)(sourceX, static_cast<double>(source.width - 1u)));
                const UINT x0 = static_cast<UINT>(clampedX);
                const UINT x1 = (std::min)(x0 + 1u, source.width - 1u);
                const double fx = clampedX - x0;
                const std::size_t sampleOffsets[4] = {
                    (static_cast<std::size_t>(y0) * source.width + x0) * channels,
                    (static_cast<std::size_t>(y0) * source.width + x1) * channels,
                    (static_cast<std::size_t>(y1) * source.width + x0) * channels,
                    (static_cast<std::size_t>(y1) * source.width + x1) * channels,
                };
                const double weights[4] = {
                    (1.0 - fx) * (1.0 - fy), fx * (1.0 - fy),
                    (1.0 - fx) * fy, fx * fy,
                };
                const std::size_t destination = (static_cast<std::size_t>(y) * targetWidth + x) * channels;
                double values[4]{};
                for (UINT sample = 0u; sample < 4u; ++sample) {
                    const double alpha = straightAlpha
                        ? source.pixels[sampleOffsets[sample] + 3u] / 255.0 : 1.0;
                    for (UINT channel = 0u; channel < channels; ++channel) {
                        double component = source.pixels[sampleOffsets[sample] + channel];
                        if (channel < 3u) component *= alpha;
                        values[channel] += component * weights[sample];
                    }
                }
                for (UINT channel = 0u; channel < channels; ++channel) {
                    double value = values[channel];
                    if (straightAlpha && channel < 3u)
                        value = values[3] > 0.0 ? value * 255.0 / values[3] : 0.0;
                    output.pixels[destination + channel] = static_cast<BYTE>(std::clamp(
                        static_cast<int>(std::lround(value)), 0, 255));
                }
                if (output.hasAlpha && output.pixels[destination + 3u] != 255u)
                    output.meaningfulAlpha = true;
            }
        }
        if (IsEqualGUID(source.pixelFormat, GUID_WICPixelFormat32bppBGR)) {
            for (std::size_t offset = 3u; offset < output.pixels.size(); offset += 4u)
                output.pixels[offset] = 255u;
        }
        return S_OK;
    }

    static bool VerifyEncodedImageFile(
        const std::wstring& path,
        UINT expectedWidth,
        UINT expectedHeight,
        bool requireMeaningfulAlpha,
        const GUID* expectedContainer,
        IWICImagingFactory* factory,
        bool dimensionsAfterExifOrientation = false,
        const fasticc::BatchConversionCancellationProbe& shouldCancel = {},
        const BatchNativeColorInput* expectedNative = nullptr,
        bool verifyNormalizedSrgbColor = true) noexcept {
        if (!factory || path.empty() || (shouldCancel && shouldCancel())) return false;
        IWICBitmapDecoder* decoder = nullptr;
        IWICBitmapFrameDecode* frame = nullptr;
        IWICFormatConverter* converter = nullptr;
        HRESULT hr = factory->CreateDecoderFromFilename(
            path.c_str(), nullptr, GENERIC_READ,
            WICDecodeMetadataCacheOnLoad, &decoder);
        if (SUCCEEDED(hr) && expectedContainer) {
            GUID actualContainer{};
            hr = decoder->GetContainerFormat(&actualContainer);
            if (SUCCEEDED(hr) && !IsEqualGUID(actualContainer, *expectedContainer)) hr = E_FAIL;
        }
        UINT frameCount = 0u;
        if (SUCCEEDED(hr)) hr = decoder->GetFrameCount(&frameCount);
        if (SUCCEEDED(hr) && frameCount == 0u) hr = WINCODEC_ERR_BADIMAGE;
        if (SUCCEEDED(hr)) hr = decoder->GetFrame(0u, &frame);
        UINT width = 0u;
        UINT height = 0u;
        if (SUCCEEDED(hr) && frame) hr = frame->GetSize(&width, &height);
        if (SUCCEEDED(hr) && dimensionsAfterExifOrientation && ReadExifOrientation(frame) >= 5u) {
            std::swap(width, height);
        }
        if (SUCCEEDED(hr) && ((expectedWidth != 0u && width != expectedWidth) ||
                              (expectedHeight != 0u && height != expectedHeight))) {
            hr = E_FAIL;
        }
        if (SUCCEEDED(hr) && frame && (expectedNative || verifyNormalizedSrgbColor)) {
            WICPixelFormatGUID outputFormat{};
            hr = frame->GetPixelFormat(&outputFormat);
            if (SUCCEEDED(hr) && expectedNative) {
                if (BatchColorModelForPixelFormat(outputFormat) != expectedNative->model) {
                    hr = E_FAIL;
                } else if (!expectedNative->iccProfile.empty()) {
                    std::vector<BYTE> actualProfile;
                    bool profilePresent = false;
                    hr = ReadBatchFrameIccProfile(factory, frame, actualProfile, profilePresent);
                    if (SUCCEEDED(hr) &&
                        (hr != S_OK || !profilePresent || actualProfile != expectedNative->iccProfile)) {
                        hr = E_FAIL;
                    }
                }
            } else if (SUCCEEDED(hr) && verifyNormalizedSrgbColor) {
                if (IsWicCmykPixelFormat(outputFormat)) {
                    hr = E_FAIL;
                } else {
                    std::vector<BYTE> actualProfile;
                    bool profilePresent = false;
                    hr = ReadBatchFrameIccProfile(factory, frame, actualProfile, profilePresent);
                    if (SUCCEEDED(hr) &&
                        (hr != S_OK ||
                         (profilePresent && !actualProfile.empty() &&
                          BatchColorModelForIcc(actualProfile) != BatchNativeColorModel::Rgb))) {
                        hr = E_FAIL;
                    }
                }
            }
        }
        if (SUCCEEDED(hr) && requireMeaningfulAlpha) {
            if (width == 0u || height == 0u ||
                width > static_cast<UINT>(std::numeric_limits<INT>::max()) ||
                height > static_cast<UINT>(std::numeric_limits<INT>::max()) ||
                width > UINT_MAX / 4u) {
                hr = E_FAIL;
            } else {
                hr = factory->CreateFormatConverter(&converter);
                if (SUCCEEDED(hr) && converter) {
                    hr = converter->Initialize(
                        frame, GUID_WICPixelFormat32bppPBGRA,
                        WICBitmapDitherTypeNone, nullptr, 0.0,
                        WICBitmapPaletteTypeCustom);
                }
                std::vector<BYTE> row;
                if (SUCCEEDED(hr)) {
                    try { row.resize(static_cast<std::size_t>(width) * 4u); }
                    catch (...) { hr = E_OUTOFMEMORY; }
                }
                bool foundAlpha = false;
                for (UINT y = 0u; SUCCEEDED(hr) && !foundAlpha && y < height; ++y) {
                    if (shouldCancel && shouldCancel()) {
                        hr = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                        break;
                    }
                    WICRect rect{0, static_cast<INT>(y), static_cast<INT>(width), 1};
                    hr = converter->CopyPixels(
                        &rect, width * 4u, width * 4u, row.data());
                    if (FAILED(hr)) break;
                    for (UINT x = 0u; x < width; ++x) {
                        if (row[static_cast<std::size_t>(x) * 4u + 3u] < 255u) {
                            foundAlpha = true;
                            break;
                        }
                    }
                }
                if (SUCCEEDED(hr) && !foundAlpha) hr = E_FAIL;
            }
        }
        SafeRelease(converter);
        SafeRelease(frame);
        SafeRelease(decoder);
        return SUCCEEDED(hr) && width > 0u && height > 0u;
    }

    static bool ResolveSaveFormatContainer(fasticc::SaveFormat format, GUID& container) noexcept {
        switch (format) {
            case fasticc::SaveFormat::Jpeg:
                container = GUID_ContainerFormatJpeg;
                return true;
            case fasticc::SaveFormat::Png:
                container = GUID_ContainerFormatPng;
                return true;
            case fasticc::SaveFormat::Gif:
                container = GUID_ContainerFormatGif;
                return true;
            case fasticc::SaveFormat::Tiff:
                container = GUID_ContainerFormatTiff;
                return true;
            case fasticc::SaveFormat::Bmp:
                container = GUID_ContainerFormatBmp;
                return true;
            default:
                return false;
        }
    }

    static bool ContainerRequiresAlphaVerification(const GUID& container) noexcept {
        return IsEqualGUID(container, GUID_ContainerFormatPng) ||
            IsEqualGUID(container, GUID_ContainerFormatTiff);
    }

    static bool ReadSourceColorProfileForSave(
        IWICImagingFactory* factory,
        const std::wstring& path,
        BatchNativeColorModel& outModel,
        std::vector<BYTE>& outIccProfile) {
        outModel = BatchNativeColorModel::Unsupported;
        outIccProfile.clear();
        if (path.empty() || IsRawExtension(path)) return false;
        if (IsPsdExtension(path)) {
            std::vector<BYTE> psdBytes;
            if (!ReadBinaryFile(path, psdBytes)) return false;
            std::vector<BYTE> icc;
            if (fasticc::ExtractPsdDocumentIccProfile(psdBytes, icc) && ValidateIccProfile(icc)) {
                outModel = BatchColorModelForIcc(icc);
                outIccProfile = std::move(icc);
                return outModel != BatchNativeColorModel::Unsupported;
            }
            return false;
        }
        if (!factory) return false;
        Microsoft::WRL::ComPtr<IWICBitmapDecoder> decoder;
        Microsoft::WRL::ComPtr<IWICBitmapFrameDecode> frame;
        if (FAILED(factory->CreateDecoderFromFilename(
                path.c_str(), nullptr, GENERIC_READ,
                WICDecodeMetadataCacheOnDemand, decoder.GetAddressOf())) || !decoder) {
            return false;
        }
        if (FAILED(decoder->GetFrame(0u, frame.GetAddressOf())) || !frame) return false;
        WICPixelFormatGUID sourceFormat{};
        if (FAILED(frame->GetPixelFormat(&sourceFormat))) return false;
        outModel = BatchColorModelForPixelFormat(sourceFormat);
        if (outModel == BatchNativeColorModel::Unsupported) return false;
        bool profilePresent = false;
        std::vector<BYTE> icc;
        if (ReadBatchFrameIccProfile(factory, frame.Get(), icc, profilePresent) == S_OK &&
            !icc.empty() && BatchColorModelForIcc(icc) == outModel) {
            outIccProfile = std::move(icc);
        }
        return true;
    }

    static HRESULT ConvertRenderedSrgbToNativeColorInput(
        IWICImagingFactory* factory,
        const DecodedImage& rendered,
        BatchNativeColorModel targetModel,
        const std::vector<BYTE>& preferredIccProfile,
        const std::function<bool()>& shouldCancel,
        BatchNativeColorInput& output) {
        output = BatchNativeColorInput{};
        const std::uint64_t pixelCount64 = static_cast<std::uint64_t>(rendered.width) * rendered.height;
        const std::uint64_t stride64 = static_cast<std::uint64_t>(rendered.width) * 4ull;
        const std::uint64_t bytes64 = stride64 * rendered.height;
        if (!factory || rendered.width == 0u || rendered.height == 0u ||
            stride64 > UINT_MAX || bytes64 > UINT_MAX || bytes64 > SIZE_MAX ||
            rendered.srgbPixels.size() < static_cast<std::size_t>(bytes64)) {
            return E_INVALIDARG;
        }
        if (shouldCancel && shouldCancel()) return HRESULT_FROM_WIN32(ERROR_CANCELLED);

        const std::size_t pixelCount = static_cast<std::size_t>(pixelCount64);
        if (targetModel == BatchNativeColorModel::Cmyk) {
            const std::vector<BYTE>* cmykProfile =
                (!preferredIccProfile.empty() && IccProfileIsCmyk(preferredIccProfile))
                    ? &preferredIccProfile : SafeDefaultCmykProfile();
            if (!cmykProfile || cmykProfile->empty()) {
                return WINCODEC_ERR_NOTINITIALIZED;
            }
            // Rendered working pixels are premultiplied sRGB BGRA. Matte any
            // transparency onto white to produce straight opaque sRGB BGRA.
            std::vector<BYTE> opaqueBgra;
            try { opaqueBgra.resize(static_cast<std::size_t>(bytes64)); }
            catch (...) { return E_OUTOFMEMORY; }
            for (std::size_t i = 0; i < pixelCount; ++i) {
                const std::size_t off = i * 4u;
                const UINT alpha = rendered.srgbPixels[off + 3u];
                if (alpha == 255u) {
                    opaqueBgra[off + 0u] = rendered.srgbPixels[off + 0u];
                    opaqueBgra[off + 1u] = rendered.srgbPixels[off + 1u];
                    opaqueBgra[off + 2u] = rendered.srgbPixels[off + 2u];
                } else {
                    const UINT bg = 255u - alpha;
                    opaqueBgra[off + 0u] = static_cast<BYTE>((std::min)(255u, static_cast<UINT>(rendered.srgbPixels[off + 0u]) + bg));
                    opaqueBgra[off + 1u] = static_cast<BYTE>((std::min)(255u, static_cast<UINT>(rendered.srgbPixels[off + 1u]) + bg));
                    opaqueBgra[off + 2u] = static_cast<BYTE>((std::min)(255u, static_cast<UINT>(rendered.srgbPixels[off + 2u]) + bg));
                }
                opaqueBgra[off + 3u] = 255u;
            }
            IWICColorContext* srgbContext = nullptr;
            IWICColorContext* cmykContext = nullptr;
            IWICBitmapSource* sourceBitmap = nullptr;
            HRESULT hr = AcquireWorkerSrgbContext(factory, &srgbContext);
            if (SUCCEEDED(hr)) {
                hr = CreateValidatedIccContextFromBytes(factory, *cmykProfile, &cmykContext);
            }
            if (SUCCEEDED(hr)) {
                hr = fasticc::CreateReadOnlyMemoryBitmapSource(
                    rendered.width, rendered.height, GUID_WICPixelFormat32bppBGRA,
                    static_cast<UINT>(stride64), static_cast<UINT>(bytes64),
                    opaqueBgra.data(), &sourceBitmap);
            }
            if (SUCCEEDED(hr)) {
                hr = ConvertColorContextParallel(
                    factory, sourceBitmap, srgbContext, cmykContext,
                    GUID_WICPixelFormat32bppCMYK, rendered.width, rendered.height,
                    output.pixels, shouldCancel);
            }
            SafeRelease(sourceBitmap);
            SafeRelease(cmykContext);
            SafeRelease(srgbContext);
            if (FAILED(hr)) {
                output = BatchNativeColorInput{};
                return hr;
            }
            output.width = rendered.width;
            output.height = rendered.height;
            output.bytesPerPixel = 4u;
            output.pixelFormat = GUID_WICPixelFormat32bppCMYK;
            output.model = BatchNativeColorModel::Cmyk;
            output.hasAlpha = false;
            output.meaningfulAlpha = false;
            output.iccProfile = *cmykProfile;
            return S_OK;
        }

        if (targetModel == BatchNativeColorModel::Rgb) {
            if (preferredIccProfile.empty() || !IccProfileIsRgb(preferredIccProfile)) {
                return E_INVALIDARG;
            }
            std::vector<BYTE> straightBgra;
            try { straightBgra.resize(static_cast<std::size_t>(bytes64)); }
            catch (...) { return E_OUTOFMEMORY; }
            bool meaningfulAlpha = false;
            for (std::size_t i = 0; i < pixelCount; ++i) {
                const std::size_t off = i * 4u;
                const UINT alpha = rendered.srgbPixels[off + 3u];
                if (alpha == 255u) {
                    straightBgra[off + 0u] = rendered.srgbPixels[off + 0u];
                    straightBgra[off + 1u] = rendered.srgbPixels[off + 1u];
                    straightBgra[off + 2u] = rendered.srgbPixels[off + 2u];
                    straightBgra[off + 3u] = 255u;
                } else {
                    meaningfulAlpha = true;
                    if (alpha == 0u) {
                        straightBgra[off + 0u] = 0u;
                        straightBgra[off + 1u] = 0u;
                        straightBgra[off + 2u] = 0u;
                    } else {
                        straightBgra[off + 0u] = static_cast<BYTE>((std::min)(255u, (static_cast<UINT>(rendered.srgbPixels[off + 0u]) * 255u + alpha / 2u) / alpha));
                        straightBgra[off + 1u] = static_cast<BYTE>((std::min)(255u, (static_cast<UINT>(rendered.srgbPixels[off + 1u]) * 255u + alpha / 2u) / alpha));
                        straightBgra[off + 2u] = static_cast<BYTE>((std::min)(255u, (static_cast<UINT>(rendered.srgbPixels[off + 2u]) * 255u + alpha / 2u) / alpha));
                    }
                    straightBgra[off + 3u] = static_cast<BYTE>(alpha);
                }
            }
            IWICColorContext* srgbContext = nullptr;
            IWICColorContext* targetContext = nullptr;
            IWICBitmapSource* sourceBitmap = nullptr;
            HRESULT hr = AcquireWorkerSrgbContext(factory, &srgbContext);
            if (SUCCEEDED(hr)) {
                hr = CreateValidatedIccContextFromBytes(factory, preferredIccProfile, &targetContext);
            }
            if (SUCCEEDED(hr)) {
                hr = fasticc::CreateReadOnlyMemoryBitmapSource(
                    rendered.width, rendered.height, GUID_WICPixelFormat32bppBGRA,
                    static_cast<UINT>(stride64), static_cast<UINT>(bytes64),
                    straightBgra.data(), &sourceBitmap);
            }
            if (SUCCEEDED(hr)) {
                hr = ConvertColorContextParallel(
                    factory, sourceBitmap, srgbContext, targetContext,
                    GUID_WICPixelFormat32bppBGRA, rendered.width, rendered.height,
                    output.pixels, shouldCancel);
            }
            SafeRelease(sourceBitmap);
            SafeRelease(targetContext);
            SafeRelease(srgbContext);
            if (FAILED(hr)) {
                output = BatchNativeColorInput{};
                return hr;
            }
            if (meaningfulAlpha && output.pixels.size() == straightBgra.size()) {
                for (std::size_t i = 0; i < pixelCount; ++i) {
                    output.pixels[i * 4u + 3u] = straightBgra[i * 4u + 3u];
                }
            }
            output.width = rendered.width;
            output.height = rendered.height;
            output.bytesPerPixel = 4u;
            output.pixelFormat = GUID_WICPixelFormat32bppBGRA;
            output.model = BatchNativeColorModel::Rgb;
            output.hasAlpha = true;
            output.meaningfulAlpha = meaningfulAlpha;
            output.iccProfile = preferredIccProfile;
            return S_OK;
        }
        return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
    }

    static HRESULT ApplySessionCmykConversionToRenderedImage(
        IWICImagingFactory* factory,
        DecodedImage& image,
        const std::function<bool()>& shouldCancel) {
        struct ComScope {
            bool uninit = false;
            ~ComScope() { if (uninit) CoUninitialize(); }
        } comScope{};
        Microsoft::WRL::ComPtr<IWICImagingFactory> ownedFactory;
        if (!factory) {
            const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            if (SUCCEEDED(com)) comScope.uninit = true;
            if (SUCCEEDED(com) || com == RPC_E_CHANGED_MODE) {
                CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                    IID_PPV_ARGS(ownedFactory.GetAddressOf()));
            }
            factory = ownedFactory.Get();
        }
        if (!factory) return E_FAIL;

        BatchNativeColorInput cmykNative{};
        HRESULT hr = ConvertRenderedSrgbToNativeColorInput(
            factory, image, BatchNativeColorModel::Cmyk, {}, shouldCancel, cmykNative);
        if (FAILED(hr)) return hr;

        std::vector<BYTE> convertedSrgb;
        hr = ConvertEmbeddedIccCmykToSrgb(
            factory, cmykNative.width, cmykNative.height,
            cmykNative.pixels, {}, cmykNative.iccProfile, convertedSrgb, shouldCancel);
        if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
            IWICColorContext* cmykContext = nullptr;
            hr = CreateValidatedIccContextFromBytes(factory, cmykNative.iccProfile, &cmykContext);
            if (SUCCEEDED(hr) && cmykContext) {
                hr = ConvertCmykWithWicContextToSrgb(
                    factory, cmykNative.width, cmykNative.height,
                    cmykNative.pixels, {}, cmykContext, convertedSrgb, shouldCancel);
            } else if (SUCCEEDED(hr)) {
                hr = E_FAIL;
            }
            SafeRelease(cmykContext);
        }
        const std::size_t expectedBytes = static_cast<std::size_t>(cmykNative.width) * cmykNative.height * 4u;
        if (FAILED(hr) || convertedSrgb.size() != expectedBytes) {
            return FAILED(hr) ? hr : E_FAIL;
        }
        image.srgbPixels = std::move(convertedSrgb);
        image.displayPixels.clear();
        image.sourceCmyk = true;
        return S_OK;
    }

    static bool PreparePreserveSourceNativeColorInput(
        IWICImagingFactory* factory,
        const DecodedImage& image,
        const std::wstring& sourcePath,
        const GUID& container,
        bool ignoredBrokenIcc,
        const std::function<bool()>& shouldCancel,
        BatchNativeColorInput& outNative,
        bool& outUseNative,
        std::wstring* errorMessage = nullptr,
        bool forceTargetCmyk = false,
        bool forceTargetRgb = false) {
        outNative = BatchNativeColorInput{};
        outUseNative = false;
        if (forceTargetRgb) {
            return true;
        }
        if (forceTargetCmyk) {
            if (!BatchNativeFormatSupportedByTarget(container, BatchNativeColorModel::Cmyk, false)) {
                if (errorMessage) {
                    *errorMessage = L"当前文件格式不支持 CMYK 编码；请使用“保存副本”并选择 JPG 或 TIFF 格式保存。";
                }
                return false;
            }
            const HRESULT hr = ConvertRenderedSrgbToNativeColorInput(
                factory, image, BatchNativeColorModel::Cmyk, {}, shouldCancel, outNative);
            if (FAILED(hr)) {
                if (errorMessage) {
                    *errorMessage = hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)
                        ? L"保存任务已取消。"
                        : L"无法转换为 CMYK 色彩空间进行编码，原文件未被替换。";
                }
                return false;
            }
            outUseNative = true;
            return true;
        }
        BatchNativeColorModel sourceModel = BatchNativeColorModel::Unsupported;
        std::vector<BYTE> sourceIcc;
        ReadSourceColorProfileForSave(factory, sourcePath, sourceModel, sourceIcc);
        if (sourceModel == BatchNativeColorModel::Unsupported && image.sourceCmyk) {
            sourceModel = BatchNativeColorModel::Cmyk;
        }
        if (sourceModel == BatchNativeColorModel::Cmyk &&
            BatchNativeFormatSupportedByTarget(container, BatchNativeColorModel::Cmyk, false)) {
            const HRESULT hr = ConvertRenderedSrgbToNativeColorInput(
                factory, image, BatchNativeColorModel::Cmyk,
                ignoredBrokenIcc ? std::vector<BYTE>{} : sourceIcc,
                shouldCancel, outNative);
            if (FAILED(hr)) {
                if (errorMessage) {
                    *errorMessage = hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)
                        ? L"保存任务已取消。"
                        : L"无法保持原图 CMYK 色彩空间进行编码，原文件未被替换。";
                }
                return false;
            }
            outUseNative = true;
            return true;
        }
        if (!ignoredBrokenIcc &&
            sourceModel == BatchNativeColorModel::Rgb && !sourceIcc.empty() &&
            !IsEqualGUID(container, GUID_ContainerFormatPng) &&
            BatchNativeFormatSupportedByTarget(container, BatchNativeColorModel::Rgb, HasMeaningfulAlpha(image))) {
            BatchNativeColorInput rgbCandidate{};
            const HRESULT hr = ConvertRenderedSrgbToNativeColorInput(
                factory, image, BatchNativeColorModel::Rgb, sourceIcc, shouldCancel, rgbCandidate);
            if (hr == HRESULT_FROM_WIN32(ERROR_CANCELLED)) {
                if (errorMessage) *errorMessage = L"保存任务已取消。";
                return false;
            }
            if (SUCCEEDED(hr)) {
                outNative = std::move(rgbCandidate);
                outUseNative = true;
            }
        }
        return true;
    }

    static HRESULT EncodeImageToFile(
        const std::wstring& path,
        const GUID& container,
        const DecodedImage& image,
        int jpegQuality = 95,
        const std::wstring& metadataSource = {},
        IWICImagingFactory* factory = nullptr,
        bool preservePngColorSemantics = false,
        unsigned int densityDpi = 0u,
        FileIdentityRecord* encodedIdentity = nullptr,
        const BatchNativeColorInput* nativeColorInput = nullptr,
        const wchar_t** failedStage = nullptr) {
        if (failedStage) *failedStage = nullptr;
        if (encodedIdentity) *encodedIdentity = {};
        if (!factory) {
            return E_FAIL;
        }
        IStream* fileStream = nullptr;
        HANDLE identityHandle = INVALID_HANDLE_VALUE;
        IWICStream* stream = nullptr;
        IWICBitmapEncoder* encoder = nullptr;
        IWICBitmapFrameEncode* frame = nullptr;
        IPropertyBag2* properties = nullptr;
        IWICBitmap* sourceBitmap = nullptr;
        IWICFormatConverter* converter = nullptr;
        IWICPalette* gifPalette = nullptr;
        IWICBitmapDecoder* metadataDecoder = nullptr;
        IWICBitmapFrameDecode* metadataFrame = nullptr;
        IWICMetadataBlockReader* metadataReader = nullptr;
        IWICMetadataBlockWriter* metadataWriter = nullptr;
        IWICMetadataQueryWriter* metadataQueryWriter = nullptr;
        IWICColorContext* outputColorContext = nullptr;
        IWICColorContext* nativeColorContext = nullptr;
        std::vector<BYTE> encodedPixels;
        const wchar_t* encodeStage = L"create-stream";
        const UINT encodeWidth = nativeColorInput ? nativeColorInput->width : image.width;
        const UINT encodeHeight = nativeColorInput ? nativeColorInput->height : image.height;
        const std::vector<BYTE>* pixelsForEncoding = nativeColorInput
            ? &nativeColorInput->pixels : &image.srgbPixels;
        if (nativeColorInput && (nativeColorInput->width == 0u || nativeColorInput->height == 0u ||
            nativeColorInput->bytesPerPixel == 0u ||
            BatchColorModelForPixelFormat(nativeColorInput->pixelFormat) != nativeColorInput->model ||
            !BatchNativeFormatSupportedByTarget(container, nativeColorInput->model,
                nativeColorInput->meaningfulAlpha))) {
            return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
        }
        // Opaque JPEGs/BMPs are common cases. Avoid copying the complete
        // full-resolution BGRA buffer unless alpha actually needs flattening.
        const bool jpeg = IsEqualGUID(container, GUID_ContainerFormatJpeg);
        bool metadataCopied = false;
        const bool bmp = IsEqualGUID(container, GUID_ContainerFormatBmp);
        const bool gif = IsEqualGUID(container, GUID_ContainerFormatGif);
        const bool outputNeedsAlpha = nativeColorInput
            ? nativeColorInput->meaningfulAlpha : HasMeaningfulAlpha(image);
        if ((jpeg || bmp) && outputNeedsAlpha) {
            if (nativeColorInput &&
                (nativeColorInput->bytesPerPixel != 4u ||
                 !IsEqualGUID(nativeColorInput->pixelFormat, GUID_WICPixelFormat32bppBGRA))) {
                return WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
            }
            encodedPixels = *pixelsForEncoding;
            // Native RGB pixels are straight BGRA. The ordinary sRGB path
            // supplies premultiplied BGRA. Matte in each input's own space.
            const bool straightAlpha = nativeColorInput != nullptr;
            for (std::size_t offset = 0; offset + 3 < encodedPixels.size(); offset += 4) {
                const UINT alpha = encodedPixels[offset + 3];
                if (alpha == 255u) continue;
                const UINT background = 255u - alpha;
                for (std::size_t channel = 0u; channel < 3u; ++channel) {
                    const UINT value = encodedPixels[offset + channel];
                    const UINT foreground = straightAlpha ? (value * alpha + 127u) / 255u : value;
                    encodedPixels[offset + channel] =
                        static_cast<BYTE>((std::min)(255u, foreground + background));
                }
                encodedPixels[offset + 3] = 255u;
            }
            pixelsForEncoding = &encodedPixels;
        }

        HRESULT hr = factory->CreateStream(&stream);
        if (SUCCEEDED(hr)) {
            encodeStage = L"create-file-stream";
            hr = SHCreateStreamOnFileEx(path.c_str(),
                STGM_READWRITE | STGM_SHARE_DENY_WRITE | STGM_FAILIFTHERE,
                FILE_ATTRIBUTE_NORMAL, TRUE, nullptr, &fileStream);
            if (SUCCEEDED(hr)) {
                encodeStage = L"pin-creator-identity";
                // Acquire while the creating stream pins the name. This handle
                // follows the same object after releasing encoder write access.
                identityHandle = CreateFileW(path.c_str(), FILE_READ_ATTRIBUTES,
                    FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                    FILE_ATTRIBUTE_NORMAL, nullptr);
                if (identityHandle == INVALID_HANDLE_VALUE) hr = HRESULT_FROM_WIN32(GetLastError());
            }
            if (SUCCEEDED(hr)) {
                encodeStage = L"initialize-stream";
                hr = stream->InitializeFromIStream(fileStream);
            }
        }
        if (SUCCEEDED(hr)) {
            encodeStage = L"create-encoder";
            hr = factory->CreateEncoder(container, nullptr, &encoder);
        }
        if (SUCCEEDED(hr)) {
            encodeStage = L"initialize-encoder";
            hr = encoder->Initialize(stream, WICBitmapEncoderNoCache);
        }
        if (SUCCEEDED(hr)) {
            encodeStage = L"create-frame";
            hr = encoder->CreateNewFrame(&frame, &properties);
        }

        if (SUCCEEDED(hr) && IsEqualGUID(container, GUID_ContainerFormatJpeg) && properties) {
            PROPBAG2 option{};
            option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
            VARIANT value;
            VariantInit(&value);
            value.vt = VT_R4;
            value.fltVal = static_cast<float>(std::clamp(jpegQuality, 1, 100)) / 100.0f;
            properties->Write(1, &option, &value);
            VariantClear(&value);
        }
        if (SUCCEEDED(hr) && IsEqualGUID(container, GUID_ContainerFormatPng) && properties) {
            // WIC's adaptive PNG filter selects the best predictor per scanline.
            // This is storage optimization only; it never changes image pixels.
            PROPBAG2 option{};
            option.pstrName = const_cast<LPOLESTR>(L"FilterOption");
            VARIANT value;
            VariantInit(&value);
            value.vt = VT_UI1;
            value.bVal = static_cast<BYTE>(WICPngFilterAdaptive);
            properties->Write(1, &option, &value);
            VariantClear(&value);
        }

        if (SUCCEEDED(hr)) {
            encodeStage = L"initialize-frame";
            hr = frame->Initialize(properties);
        }
        if (SUCCEEDED(hr)) {
            encodeStage = L"set-size";
            hr = frame->SetSize(encodeWidth, encodeHeight);
        }
        if (SUCCEEDED(hr) && densityDpi > 0u) {
            const double dpi = static_cast<double>(densityDpi);
            hr = frame->SetResolution(dpi, dpi);
        }

        WICPixelFormatGUID targetFormat = nativeColorInput
            ? (jpeg && nativeColorInput->model == BatchNativeColorModel::Rgb
                ? GUID_WICPixelFormat24bppBGR : nativeColorInput->pixelFormat)
            : (gif
                ? GUID_WICPixelFormat8bppIndexed
                : ((jpeg || bmp ||
                    ((IsEqualGUID(container, GUID_ContainerFormatPng) ||
                      IsEqualGUID(container, GUID_ContainerFormatTiff)) && !outputNeedsAlpha))
                        ? GUID_WICPixelFormat24bppBGR : GUID_WICPixelFormat32bppBGRA));
        const WICPixelFormatGUID requestedTargetFormat = targetFormat;
        if (SUCCEEDED(hr)) {
            encodeStage = L"set-pixel-format";
            hr = frame->SetPixelFormat(&targetFormat);
        }
        if (SUCCEEDED(hr) && nativeColorInput &&
            BatchColorModelForPixelFormat(targetFormat) != nativeColorInput->model) {
            hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
        }
        if (SUCCEEDED(hr) && IsEqualGUID(container, GUID_ContainerFormatPng) &&
            !IsEqualGUID(targetFormat, requestedTargetFormat)) {
            // Qiewer perceptual PNG stays Truecolor by contract. Never let a
            // codec silently negotiate this path down to an indexed/palette PNG.
            hr = WINCODEC_ERR_UNSUPPORTEDPIXELFORMAT;
        }

        // Preserve EXIF, GPS, ICC and other container metadata when the source
        // decoder and destination encoder both expose WIC metadata blocks.
        // Metadata copy is best-effort and must never make a valid image save fail.
        if (SUCCEEDED(hr) && fasticc::policy::kPreserveExif && !metadataSource.empty()) {
            HRESULT metadataHr = factory->CreateDecoderFromFilename(
                metadataSource.c_str(),
                nullptr,
                GENERIC_READ,
                WICDecodeMetadataCacheOnDemand,
                &metadataDecoder);
            if (SUCCEEDED(metadataHr) && metadataDecoder) {
                metadataHr = metadataDecoder->GetFrame(0, &metadataFrame);
            }
            if (SUCCEEDED(metadataHr) && metadataFrame) {
                metadataHr = metadataFrame->QueryInterface(IID_PPV_ARGS(&metadataReader));
            }
            if (SUCCEEDED(metadataHr) && metadataReader) {
                metadataHr = frame->QueryInterface(IID_PPV_ARGS(&metadataWriter));
            }
            if (SUCCEEDED(metadataHr) && metadataWriter) {
                const HRESULT metadataCopyHr = metadataWriter->InitializeFromBlockReader(metadataReader);
                metadataCopied = SUCCEEDED(metadataCopyHr);

                const HRESULT metadataQueryWriterHr = frame->GetMetadataQueryWriter(&metadataQueryWriter);
                if (SUCCEEDED(metadataQueryWriterHr) && metadataQueryWriter) {
                    if (nativeColorInput) {
                        // Preserve non-color metadata from the source, but let the
                        // original ICC bytes be written through WIC's color-context
                        // path. This prevents stale/duplicate PNG ICC and gamma chunks.
                        if (!nativeColorInput->iccProfile.empty()) {
                            metadataQueryWriter->RemoveMetadataByName(L"/iCCP");
                            metadataQueryWriter->RemoveMetadataByName(L"/sRGB/RenderingIntent");
                            metadataQueryWriter->RemoveMetadataByName(L"/gAMA");
                            metadataQueryWriter->RemoveMetadataByName(L"/cHRM");
                            metadataQueryWriter->RemoveMetadataByName(L"/ifd/{ushort=34675}");
                            metadataQueryWriter->RemoveMetadataByName(L"/app1/ifd/{ushort=34675}");
                        }
                        // The copied EXIF orientation describes the input raster,
                        // while native pixels have already been normalized.
                        PROPVARIANT orientation{};
                        orientation.vt = VT_UI2;
                        orientation.uiVal = 1u;
                        metadataQueryWriter->SetMetadataByName(L"/app1/ifd/{ushort=274}", &orientation);
                        metadataQueryWriter->SetMetadataByName(L"/ifd/{ushort=274}", &orientation);
                    } else if (!(preservePngColorSemantics &&
                        IsEqualGUID(container, GUID_ContainerFormatPng))) {
                        // Normal edited saves are normalized to sRGB. PNG
                        // storage-only compression instead keeps the source tags.
                        metadataQueryWriter->RemoveMetadataByName(L"/iCCP");
                        metadataQueryWriter->RemoveMetadataByName(L"/ifd/{ushort=34675}");
                        metadataQueryWriter->RemoveMetadataByName(L"/app1/ifd/{ushort=34675}");

                        const auto normalizeExifColorSpace = [&](const wchar_t* queryPath) {
                            PROPVARIANT existing{};
                            PropVariantInit(&existing);
                            if (SUCCEEDED(metadataQueryWriter->GetMetadataByName(queryPath, &existing))) {
                                PropVariantClear(&existing);
                                PROPVARIANT srgbTag{};
                                srgbTag.vt = VT_UI2;
                                srgbTag.uiVal = 1u;
                                if (FAILED(metadataQueryWriter->SetMetadataByName(queryPath, &srgbTag))) {
                                    metadataQueryWriter->RemoveMetadataByName(queryPath);
                                }
                            }
                        };
                        normalizeExifColorSpace(L"/app1/ifd/exif/{ushort=40961}");
                        normalizeExifColorSpace(L"/ifd/exif/{ushort=40961}");

                        PROPVARIANT orientation{};
                        orientation.vt = VT_UI2;
                        orientation.uiVal = 1;
                        metadataQueryWriter->SetMetadataByName(L"/app1/ifd/{ushort=274}", &orientation);
                        metadataQueryWriter->SetMetadataByName(L"/ifd/{ushort=274}", &orientation);

                        if (IsEqualGUID(container, GUID_ContainerFormatPng)) {
                            PROPVARIANT intent{};
                            intent.vt = VT_UI1;
                            intent.bVal = 0;
                            metadataQueryWriter->SetMetadataByName(L"/sRGB/RenderingIntent", &intent);
                        }
                    }
                }
            }
        }

        // Lossy/edited PNG candidates are encoded from Qiewer's sRGB pixel
        // plane. Tag that fact explicitly even when custom compression strips
        // source metadata. Do not use SetColorContexts on PNG: the WIC PNG
        // encoder path is intentionally kept free of the known WritePixels
        // failure triggered by that call.
        if (SUCCEEDED(hr) && !nativeColorInput && IsEqualGUID(container, GUID_ContainerFormatPng) &&
            !preservePngColorSemantics) {
            if (!metadataQueryWriter) {
                frame->GetMetadataQueryWriter(&metadataQueryWriter);
            }
            if (metadataQueryWriter) {
                // These PNG chunks describe the source color space or depend on
                // its original indexed/color-type semantics. The candidate pixels
                // are now canonical sRGB Truecolor, so retaining stale copies can
                // create contradictory color interpretation or invalid palette-only
                // metadata. WIC exposes these exact PNG metadata query paths.
                metadataQueryWriter->RemoveMetadataByName(L"/iCCP");
                metadataQueryWriter->RemoveMetadataByName(L"/gAMA");
                metadataQueryWriter->RemoveMetadataByName(L"/cHRM");
                metadataQueryWriter->RemoveMetadataByName(L"/hIST");
                metadataQueryWriter->RemoveMetadataByName(L"/bKGD");
                PROPVARIANT intent{};
                intent.vt = VT_UI1;
                intent.bVal = 0u;
                metadataQueryWriter->SetMetadataByName(L"/sRGB/RenderingIntent", &intent);
            }
        }

        if (SUCCEEDED(hr) && densityDpi > 0u) {
            if (!metadataQueryWriter) {
                frame->GetMetadataQueryWriter(&metadataQueryWriter);
            }
            if (metadataQueryWriter) {
                if (IsEqualGUID(container, GUID_ContainerFormatPng)) {
                    metadataQueryWriter->RemoveMetadataByName(L"/pHYs");
                } else if (jpeg || IsEqualGUID(container, GUID_ContainerFormatTiff)) {
                    const wchar_t* prefix = jpeg ? L"/app1/ifd/" : L"/ifd/";
                    PROPVARIANT resVar{};
                    resVar.vt = VT_UI8;
                    resVar.uhVal.LowPart = densityDpi;
                    resVar.uhVal.HighPart = 1u;
                    metadataQueryWriter->SetMetadataByName((std::wstring(prefix) + L"{ushort=282}").c_str(), &resVar);
                    metadataQueryWriter->SetMetadataByName((std::wstring(prefix) + L"{ushort=283}").c_str(), &resVar);
                    PROPVARIANT unitVar{};
                    unitVar.vt = VT_UI2;
                    unitVar.uiVal = 2u;
                    metadataQueryWriter->SetMetadataByName((std::wstring(prefix) + L"{ushort=296}").c_str(), &unitVar);
                }
            }
            const double dpi = static_cast<double>(densityDpi);
            frame->SetResolution(dpi, dpi);
        }

        if (SUCCEEDED(hr) && nativeColorInput && !nativeColorInput->iccProfile.empty()) {
            hr = CreateValidatedIccContextFromBytes(factory, nativeColorInput->iccProfile,
                &nativeColorContext);
            if (SUCCEEDED(hr) && nativeColorContext) {
                IWICColorContext* contexts[] = {nativeColorContext};
                hr = frame->SetColorContexts(1u, contexts);
            }
        } else if (SUCCEEDED(hr) && !nativeColorInput && fasticc::policy::kPreserveIcc &&
            !IsEqualGUID(container, GUID_ContainerFormatPng) && !gif && !bmp &&
            SUCCEEDED(CreateSrgbContext(factory, &outputColorContext)) && outputColorContext) {
            IWICColorContext* contexts[] = {outputColorContext};
            // Best effort: not every WIC encoder accepts a color context.
            frame->SetColorContexts(1u, contexts);
        }

        if (SUCCEEDED(hr)) {
            encodeStage = L"create-source-bitmap";
            const UINT sourceBytesPerPixel = nativeColorInput ? nativeColorInput->bytesPerPixel : 4u;
            const std::uint64_t sourceStride64 = static_cast<std::uint64_t>(encodeWidth) *
                sourceBytesPerPixel;
            const std::uint64_t sourceBytes64 = sourceStride64 * encodeHeight;
            if (!pixelsForEncoding || pixelsForEncoding->empty() ||
                sourceStride64 > UINT_MAX || sourceBytes64 > UINT_MAX ||
                sourceBytes64 > pixelsForEncoding->size()) {
                hr = E_INVALIDARG;
            } else {
                hr = factory->CreateBitmapFromMemory(
                    encodeWidth,
                    encodeHeight,
                    nativeColorInput ? nativeColorInput->pixelFormat : GUID_WICPixelFormat32bppPBGRA,
                    static_cast<UINT>(sourceStride64),
                    static_cast<UINT>(sourceBytes64),
                    const_cast<BYTE*>(pixelsForEncoding->data()),
                    &sourceBitmap);
            }
        }
        const bool needsConverter = !nativeColorInput || nativeColorInput->pixelFormat != targetFormat;
        if (SUCCEEDED(hr) && gif && IsEqualGUID(targetFormat, GUID_WICPixelFormat8bppIndexed)) {
            encodeStage = L"create-gif-palette";
            hr = factory->CreatePalette(&gifPalette);
            if (SUCCEEDED(hr) && gifPalette) {
                hr = gifPalette->InitializeFromBitmap(
                    sourceBitmap, 256u, outputNeedsAlpha ? TRUE : FALSE);
            }
            if (SUCCEEDED(hr) && gifPalette) {
                hr = frame->SetPalette(gifPalette);
            }
        }
        if (SUCCEEDED(hr) && needsConverter) {
            encodeStage = L"create-format-converter";
            hr = factory->CreateFormatConverter(&converter);
        }
        if (SUCCEEDED(hr) && needsConverter) {
            encodeStage = L"initialize-format-converter";
            hr = converter->Initialize(
                sourceBitmap,
                targetFormat,
                gifPalette ? WICBitmapDitherTypeErrorDiffusion : WICBitmapDitherTypeNone,
                gifPalette,
                (gifPalette && outputNeedsAlpha) ? 50.0 : 0.0,
                gifPalette ? WICBitmapPaletteTypeCustom : WICBitmapPaletteTypeMedianCut);
        }
        if (SUCCEEDED(hr)) {
            encodeStage = L"write-pixels";
            hr = frame->WriteSource(needsConverter
                ? static_cast<IWICBitmapSource*>(converter) : sourceBitmap, nullptr);
        }
        if (SUCCEEDED(hr)) {
            encodeStage = L"commit-frame";
            hr = frame->Commit();
        }
        if (SUCCEEDED(hr)) {
            encodeStage = L"commit-encoder";
            hr = encoder->Commit();
        }

        if (SUCCEEDED(hr)) {
            encodeStage = L"commit-file-stream";
            hr = fileStream->Commit(STGC_DEFAULT);
        }
        // The metadata interfaces QI the output frame and retain its stream.
        // Release those aliases before reopening the exact stage for ICC
        // normalization; retaining them keeps the encoder's deny-write share
        // alive even after releasing `frame`. Keep the creator identity handle
        // pinned throughout, and keep all normalization/publication checks.
        SafeRelease(metadataQueryWriter);
        SafeRelease(metadataWriter);
        SafeRelease(frame);
        SafeRelease(encoder);
        SafeRelease(stream);
        SafeRelease(fileStream);

        // WIC block copying can retain JPEG APP2 ICC chunks even when the query
        // writer cannot address them. Since the encoded pixels above are sRGB,
        // remove those chunks after commit without touching EXIF/XMP/IPTC or the
        // compressed scan. An untagged JPEG is interpreted as sRGB by Windows.
        FileIdentityRecord stripIdentity{};
        if (identityHandle != INVALID_HANDLE_VALUE)
            stripIdentity = fasticc::QueryFileHandleIdentity(identityHandle);
        if (SUCCEEDED(hr) && !nativeColorInput && IsEqualGUID(container, GUID_ContainerFormatJpeg) &&
            !StripAllJpegIccBlocksFileInPlace(path, &stripIdentity)) {
            encodeStage = L"normalize-jpeg-icc";
            hr = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        }
        if (SUCCEEDED(hr) && jpeg &&
            FAILED(fasticc::NormalizeEditedJpegMetadata(path, encodeWidth, encodeHeight,
                densityDpi, metadataCopied && fasticc::IsJpegFamilyExtension(metadataSource)))) {
            encodeStage = L"normalize-jpeg-metadata";
            hr = HRESULT_FROM_WIN32(ERROR_WRITE_FAULT);
        }

        SafeRelease(outputColorContext);
        SafeRelease(nativeColorContext);
        SafeRelease(metadataQueryWriter);
        SafeRelease(metadataWriter);
        SafeRelease(metadataReader);
        SafeRelease(metadataFrame);
        SafeRelease(metadataDecoder);
        SafeRelease(gifPalette);
        SafeRelease(converter);
        SafeRelease(sourceBitmap);
        SafeRelease(properties);
        SafeRelease(frame);
        SafeRelease(encoder);
        SafeRelease(stream);
        if (identityHandle != INVALID_HANDLE_VALUE) {
            const FileIdentityRecord owned = fasticc::QueryFileHandleIdentity(identityHandle);
            if (encodedIdentity) *encodedIdentity = owned;
            CloseHandle(identityHandle);
        }
        if (FAILED(hr)) {
            if (failedStage) *failedStage = encodeStage;
            wchar_t code[32]{};
            swprintf_s(code, L"0x%08X", static_cast<unsigned>(hr));
            fasticc::AppendDiagnosticLog(L"IMAGE_ENCODE", std::wstring(L"stage=") + encodeStage +
                L" hr=" + code + L" path=" + path);
        }
        return hr;
    }

    static std::wstring BuildSiblingTemporaryPath(
        const std::wstring& original,
        const wchar_t* extension) {
        std::filesystem::path parent = std::filesystem::path(original).parent_path();
        const std::wstring leaf = L".qiewer_" + CreateUniqueTempToken() +
            (extension ? extension : L".tmp");
        return (parent / leaf).wstring();
    }

    bool ReplaceOriginalFile(
        const std::wstring& original,
        const std::wstring& temporary,
        bool preserveTimes,
        std::wstring* errorMessage = nullptr,
        const FileIdentityRecord* expectedIdentity = nullptr,
        FileIdentityRecord* committedIdentity = nullptr,
        const FileIdentityRecord* expectedStaged = nullptr,
        bool* replacementMetadataRejected = nullptr) {
        if (replacementMetadataRejected) *replacementMetadataRejected = false;
        if (!expectedStaged || !expectedStaged->valid || !expectedStaged->hasStableFileId) {
            if (errorMessage) *errorMessage = L"缺少编码创建者的暂存身份，未覆盖源文件。";
            return false;
        }
        FileCommitActivity commitActivity(activeFileCommitCount_, fileCommitActivityRevision_, shuttingDown_, fileCommitAdmissionMutex_);
        if (!commitActivity.Allowed()) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, *expectedStaged);
            if (errorMessage) *errorMessage = L"关闭中，禁止开始新的原件提交。";
            return false;
        }
        const fasticc::FileCommitPublishResult result =
            fasticc::FileCommitTransaction::ReplaceSource(
                original, temporary, expectedIdentity, preserveTimes, expectedStaged);
        if (!result.committed) {
            if (replacementMetadataRejected) {
                *replacementMetadataRejected = result.stage == L"stage-metadata" &&
                    !result.publicationUnknown && result.recoveryPath.empty();
            }
            fasticc::AppendDiagnosticLog(L"FILE_RECOVERY",
                L"replace-source stage=" + (result.stage.empty() ? std::wstring(L"unknown") : result.stage) +
                L" Windows=" + std::to_wstring(result.errorCode));
            if (result.recoveryPath.empty() && expectedStaged)
                fasticc::FileCommitTransaction::DeleteOwnedFile(temporary,
                    result.retainedStagedIdentity.valid ? result.retainedStagedIdentity : *expectedStaged);
            if (errorMessage) {
                *errorMessage = result.error;
            } else {
                const std::wstring message = result.error.empty()
                    ? L"无法覆盖源文件。" : result.error;
                ShowCenteredMessageBox(hwnd_, message.c_str(), L"Qiewer", MB_OK | MB_ICONERROR);
            }
            return false;
        }
        if (!result.error.empty() || !result.recoveryPath.empty()) {
            fasticc::AppendDiagnosticLog(L"FILE_RECOVERY", result.error + L" " + result.recoveryPath);
            if (errorMessage) *errorMessage = result.error + L" " + result.recoveryPath;
        } else if (expectedIdentity) {
            RecordCleanUndoPublication(original, *expectedIdentity, result.committedIdentity);
        }
        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, original.c_str(), nullptr);
        if (committedIdentity) *committedIdentity = result.committedIdentity;
        return true;
    }

    bool SaveImageOverPath(
        const DecodedImage& image,
        const std::wstring& original,
        bool ignoredBrokenIcc,
        std::wstring* errorMessage,
        IWICImagingFactory* factoryOverride = nullptr,
        const fasticc::AppSettings* settingsOverride = nullptr,
        const std::function<bool()>& shouldCancel = {},
        const FileIdentityRecord* expectedIdentity = nullptr,
        const std::function<bool()>& beginCommit = {},
        FileIdentityRecord* committedIdentity = nullptr,
        unsigned int densityDpi = 0u,
        bool forceTargetCmyk = false,
        bool forceTargetRgb = false,
        bool* replacementMetadataRejected = nullptr) {
        if (replacementMetadataRejected) *replacementMetadataRejected = false;
        if (!factoryOverride) factoryOverride = wicFactory_;
        const fasticc::AppSettings& saveSettings = settingsOverride ? *settingsOverride : settings_;
        if (original.empty()) return false;
        GUID container{};
        if (!GetContainerFormatForPath(original, container, factoryOverride)) {
            if (errorMessage) *errorMessage = L"此格式没有可用的写入编码器，无法直接覆盖源文件。";
            return false;
        }
        BatchNativeColorInput nativeColor{};
        bool useNativeColor = false;
        if (!PreparePreserveSourceNativeColorInput(
                factoryOverride, image, original, container, ignoredBrokenIcc,
                shouldCancel, nativeColor, useNativeColor, errorMessage, forceTargetCmyk, forceTargetRgb)) {
            return false;
        }
        const std::wstring temporary = BuildSiblingTemporaryPath(original, L".tmp");
        FileIdentityRecord stagedIdentity{};
        const HRESULT hr = EncodeImageToFile(
            temporary,
            container,
            image,
            std::clamp(saveSettings.cropJpegQuality, 60, 100),
            ignoredBrokenIcc ? std::wstring{} : original,
            factoryOverride, false, densityDpi, &stagedIdentity,
            useNativeColor ? &nativeColor : nullptr);
        if (FAILED(hr)) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            wchar_t message[192]{};
            swprintf_s(message, L"编码临时文件失败：0x%08X", static_cast<unsigned>(hr));
            if (errorMessage) *errorMessage = message;
            return false;
        }
        const bool expectSavedAlpha =
            ContainerRequiresAlphaVerification(container) &&
            !(useNativeColor && nativeColor.model == BatchNativeColorModel::Cmyk) &&
            HasMeaningfulAlpha(image);
        if (!VerifySavedImageFile(temporary, image.width, image.height, expectSavedAlpha, &container,
                factoryOverride, false, !useNativeColor,
                useNativeColor ? &nativeColor : nullptr, shouldCancel)) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            if (errorMessage) *errorMessage = L"临时保存文件重新解码校验失败，原文件未被替换。";
            return false;
        }
        if (ControlledGuiValidationMode() && controlledPreparedFileHook_)
            controlledPreparedFileHook_(temporary);
        if (shouldCancel && shouldCancel()) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            if (errorMessage) *errorMessage = L"保存任务已被更新版本替代。";
            return false;
        }
        if (beginCommit && !beginCommit()) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            if (errorMessage) *errorMessage = L"保存请求在提交前已取消。";
            return false;
        }
        return ReplaceOriginalFile(
            original, temporary, fasticc::policy::kPreserveFileTimesOnRotate,
            errorMessage, expectedIdentity, committedIdentity, &stagedIdentity,
            replacementMetadataRejected);
    }

    bool SaveImageOverOriginal(
        const DecodedImage& image,
        const FileIdentityRecord* expectedIdentity = nullptr,
        FileIdentityRecord* committedIdentity = nullptr) {
        if (files_.empty() || currentIndex_ >= files_.size()) {
            return false;
        }
        const std::wstring original = files_[currentIndex_];
        GUID container{};
        if (!GetContainerFormatForPath(original, container)) {
            ShowCenteredMessageBox(
                hwnd_,
                L"此格式没有可用的写入编码器，无法直接覆盖源文件。",
                L"Qiewer",
                MB_OK | MB_ICONWARNING);
            return false;
        }
        const bool ignoredBrokenIcc = currentImage_ && currentImage_->ignoredBrokenIcc;
        BatchNativeColorInput nativeColor{};
        bool useNativeColor = false;
        std::wstring nativeError;
        if (!PreparePreserveSourceNativeColorInput(
                wicFactory_, image, original, container, ignoredBrokenIcc,
                {}, nativeColor, useNativeColor, &nativeError)) {
            ShowCenteredMessageBox(hwnd_,
                nativeError.empty() ? L"无法保持原图色彩空间，原文件未被替换。" : nativeError.c_str(),
                L"Qiewer", MB_OK | MB_ICONERROR);
            return false;
        }
        const std::wstring temporary = BuildSiblingTemporaryPath(original, L".tmp");
        FileIdentityRecord stagedIdentity{};
        const HRESULT hr = EncodeImageToFile(
            temporary,
            container,
            image,
            std::clamp(settings_.cropJpegQuality, 60, 100),
            ignoredBrokenIcc ? std::wstring{} : original, wicFactory_, false, 0u, &stagedIdentity,
            useNativeColor ? &nativeColor : nullptr);
        if (FAILED(hr)) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            wchar_t message[160]{};
            swprintf_s(message, L"保存失败：0x%08X", static_cast<unsigned>(hr));
            ShowCenteredMessageBox(hwnd_, message, L"Qiewer", MB_OK | MB_ICONERROR);
            return false;
        }
        const bool expectSavedAlpha =
            ContainerRequiresAlphaVerification(container) &&
            !(useNativeColor && nativeColor.model == BatchNativeColorModel::Cmyk) &&
            HasMeaningfulAlpha(image);
        if (!VerifySavedImageFile(temporary, image.width, image.height, expectSavedAlpha, &container,
                wicFactory_, false, !useNativeColor,
                useNativeColor ? &nativeColor : nullptr)) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            ShowCenteredMessageBox(hwnd_, L"临时保存文件校验失败，原文件未被替换。",
                L"Qiewer", MB_OK | MB_ICONERROR);
            return false;
        }
        return ReplaceOriginalFile(
            original, temporary, fasticc::policy::kPreserveFileTimesOnRotate,
            nullptr, expectedIdentity, committedIdentity, &stagedIdentity);
    }

    void ApplyEditedImage(
        const std::shared_ptr<DecodedImage>& image,
        EditOutputKind outputKind = EditOutputKind::General) {
        if (!image || files_.empty() || currentIndex_ >= files_.size()) {
            return;
        }
        InvalidateSourceReplacementCommitAuthority(L"ApplyEditedImage");
        StopGifAnimation();
        image->usedEmbeddedIcc = false;
        image->ignoredBrokenIcc = false;
        image->animationSrgbFrames.clear();
        image->animationDisplayFrames.clear();
        image->animationDelaysMs.clear();
        currentAnimationFrame_ = 0;
        currentImage_ = image;
        currentImageMatchesSource_ = false;
        dirty_ = true;
        editOutputKind_ = outputKind;
        editWorkspaceRuntime_.ClearRecipeSourceImage();
        editWorkspaceRuntime_.ClearRecipe();
        diskBaselineImage_.reset();
        ReleaseCurrentImagePresentation();
        RecreateD2DBitmap();
        ApplyConfiguredInitialView();
        CancelCropMode(false);
        UpdateTitle();
        UpdateToolbarState();
        QueueAdjacentPrefetch();
        InvalidateImageViewport();
    }

    UINT CurrentInteractiveProxyEdge() const {
        if (!currentImage_) return fasticc::kMaximumInteractivePreviewEdge;
        const RECT viewport = ImageViewportRect();
        const UINT width = static_cast<UINT>(std::max<LONG>(1, viewport.right - viewport.left));
        const UINT height = static_cast<UINT>(std::max<LONG>(1, viewport.bottom - viewport.top));
        const auto outputDimensions = ResolveDisplayedOutputDimensions();
        UINT sourceWidth = outputDimensions.first;
        UINT sourceHeight = outputDimensions.second;
        return fasticc::ResolvePreviewProxyEdge(
            sourceWidth, sourceHeight, width, height,
            fasticc::kMaximumInteractivePreviewEdge);
    }

    std::shared_ptr<DecodedImage> MakeRecipeSourceDescriptor(const DecodedImage& source) const {
        auto descriptor = std::make_shared<DecodedImage>();
        descriptor->width = source.width;
        descriptor->height = source.height;
        descriptor->sourceWidth = source.sourceWidth;
        descriptor->sourceHeight = source.sourceHeight;
        descriptor->maximumDecodedEdge = source.maximumDecodedEdge;
        descriptor->outputWidth = source.outputWidth;
        descriptor->outputHeight = source.outputHeight;
        descriptor->editPreview = source.editPreview;
        descriptor->recipeRevision = source.recipeRevision;
        descriptor->usedEmbeddedIcc = source.usedEmbeddedIcc;
        descriptor->ignoredBrokenIcc = source.ignoredBrokenIcc;
        descriptor->fromRawPreview = source.fromRawPreview;
        descriptor->fromPsdPreview = source.fromPsdPreview;
        descriptor->sequenceProxy = source.sequenceProxy;
        descriptor->displayProxy = source.displayProxy;
        return descriptor;
    }

    bool RecipeSourceCanReloadFromDisk() const {
        const std::wstring path = CurrentSourcePath();
        if (path.empty() || IsRawExtension(path)) return false;
        const DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0u;
    }

    bool EnsureRecipeSource() {
        if (editWorkspaceRuntime_.RecipeSourceImage()) return true;
        if (!currentImage_) return false;
        try {
            editWorkspaceRuntime_.SetRecipeSourceImage(RecipeSourceCanReloadFromDisk()
                ? MakeRecipeSourceDescriptor(*currentImage_)
                : currentImage_);
        } catch (...) {
            editWorkspaceRuntime_.ClearRecipeSourceImage();
            return false;
        }
        editWorkspaceRuntime_.ClearRecipe();
        return true;
    }

    // Quick raster edits use the same DocumentSession as the full edit
    // workspace. A transient clipboard image is allowed to enter on the first
    // real edit intent even though its URI and FileIdentityRecord are empty;
    // that session remains memory-only and can never become a disk overwrite.
    // Existing dirty/recipe file state is deliberately not reinterpreted from
    // current pixels: direct disk transactions retain their own identity and
    // rollback contract, while every new unsaved mutation enters this session
    // before changing pixels.
    // EnterEditWorkspace() recognizes this exact source/path pair and promotes
    // it without resetting history or dirty state.
    bool EnsureQuickRasterEditSession() {
        const std::wstring source = CurrentSourcePath();
        const bool transientSource = source.empty() && !transientSourceDisplayName_.empty();
        if ((!transientSource && source.empty()) || !currentImage_ || editWorkspaceRuntime_.Active()) return false;
        if (editWorkspaceRuntime_.Session().Active()) {
            return SamePath(editWorkspaceRuntime_.SourcePath(), source);
        }
        if (!source.empty() && (dirty_ || !editWorkspaceRuntime_.Recipe().Empty() ||
            editWorkspaceRuntime_.RecipeSourceImage())) return false;

        // A Quick Session must inherit the identity of the pixels actually
        // presented to the user. A fresh folder/disk lookup could authorize
        // writing over an externally replaced source using stale pixels.
        if (!source.empty() &&
            (!displayedSourceIdentity_.valid ||
             !SamePath(displayedSourceIdentityPath_, source))) return false;
        const FileIdentityRecord identity =
            source.empty() ? FileIdentityRecord{} : displayedSourceIdentity_;
        InvalidateSourceReplacementCommitAuthority(L"EnsureQuickRasterEditSession");
        if (hwnd_) KillTimer(hwnd_, kBrowseSettleTimerId);
        navigationTapSettlePending_ = false;
        if ((!source.empty() && !identity.valid) ||
            !editWorkspaceRuntime_.EnsureRasterEditSession(currentImage_, source, identity)) return false;
        return editWorkspaceRuntime_.Session().Active() &&
            SamePath(editWorkspaceRuntime_.SourcePath(), source);
    }

    void CompactLatestUndoSourceForInteractiveEdit(
        const std::shared_ptr<DecodedImage>& original,
        const std::shared_ptr<DecodedImage>& boundedPreview) {
        if (!original || !boundedPreview || original == boundedPreview ||
            !boundedPreview->displayProxy || IsRawExtension(CurrentSourcePath()) ||
            undoStack_.empty()) return;
        EditSnapshot& snapshot = undoStack_.back();
        if (snapshot.image != original ||
            !snapshot.recipe.Empty() || !snapshot.backupPath.empty() ||
            !snapshot.replacementPath.empty()) return;
        snapshot.image = boundedPreview;
        if (diskBaselineImage_ == original) diskBaselineImage_ = boundedPreview;
    }

    bool BoundCurrentImageForInteractiveEdit() {
        if (!currentImage_) return false;
        const UINT previewEdge = std::max<UINT>(1u, CurrentInteractiveProxyEdge());
        if (std::max(currentImage_->width, currentImage_->height) <= previewEdge) return true;
        auto proxy = fasticc::BuildPreviewProxy(*currentImage_, previewEdge);
        if (!proxy) return false;
        if (!RefreshDisplayPixels(*proxy)) proxy->displayPixels = proxy->srgbPixels;
        currentImage_ = std::move(proxy);
        currentImageMatchesSource_ = false;
        return true;
    }


    void ToggleCurrentImageColorMode() {
        if (!CanToggleImageColorModeFromBadge()) return;
        const bool targetCmyk = !CurrentImageEffectiveCmyk();
        fasticc::EditSessionRenderOptions colorCacheOptions{};
        colorCacheOptions.applyCropTransform =
            editActiveTool_ != fasticc::EditTool::CropTransform || editorTransformPreviewActive_;
        colorCacheOptions.applyAnnotations = true;
        const fasticc::EditSessionState currentStateForCache = editWorkspaceRuntime_.Session().Active()
            ? CurrentEditSessionState()
            : fasticc::EditSessionState{};
        const bool alreadyCachedTarget = editWorkspaceRuntime_.LookupColorTogglePreview(
            currentStateForCache, colorCacheOptions, targetCmyk, &fasticc::PersistentEquivalent) != nullptr;
        if (targetCmyk && !alreadyCachedTarget) {
            const std::vector<BYTE>* targetProfile = SafeDefaultCmykProfile();
            if (!targetProfile || targetProfile->empty()) {
                ShowToast(L"未找到可用的 CMYK 色彩配置文件，无法转换为 CMYK", fasticc::UiToastKind::WarningOrError);
                return;
            }
            auto testImage = (std::max(currentImage_->width, currentImage_->height) > 256u)
                ? fasticc::BuildPreviewProxy(*currentImage_, 256u)
                : std::make_shared<DecodedImage>(*currentImage_);
            if (!testImage || FAILED(ApplySessionCmykConversionToRenderedImage(wicFactory_, *testImage, {}))) {
                ShowToast(L"无法转换为 CMYK，未修改当前图片", fasticc::UiToastKind::WarningOrError);
                return;
            }
        }
        const std::wstring sourcePath = CurrentSourcePath();
        const bool hadActiveSession = editWorkspaceRuntime_.Session().Active();
        if (!hadActiveSession &&
            (dirty_ || !editWorkspaceRuntime_.Recipe().Empty() ||
             editWorkspaceRuntime_.RecipeSourceImage()) &&
            !EnsureQuickRasterEditSession()) {
            ShowToast(L"当前编辑仍有未保存状态，请先保存或撤销后再转换颜色模式");
            return;
        }
        if (!editWorkspaceRuntime_.Session().Active() && !EnsureQuickRasterEditSession()) return;
        if (!editWorkspaceRuntime_.Session().Active() ||
            !SamePath(editWorkspaceRuntime_.SourcePath(), sourcePath)) return;

        InvalidateSourceReplacementCommitAuthority(L"ToggleCurrentImageColorMode");
        CancelPendingFullUpgrade();
        if (currentImage_ && !pendingRestorePreviewToken_.Valid() &&
            currentImage_->sourceCmyk == !targetCmyk) {
            editWorkspaceRuntime_.StoreColorTogglePreview(
                CurrentEditSessionState(), colorCacheOptions,
                !targetCmyk, currentImage_, &fasticc::PersistentEquivalent);
        }
        const auto original = editWorkspaceRuntime_.OriginalPreview();
        const bool originalCmyk = original && original->sourceCmyk;
        auto& state = editWorkspaceRuntime_.Session().State();
        if (targetCmyk) {
            state.convertToRgb = false;
            state.convertToCmyk = !originalCmyk;
        } else {
            state.convertToCmyk = false;
            state.convertToRgb = originalCmyk;
        }
        editWorkspaceRuntime_.Session().Checkpoint(
            targetCmyk ? L"转换为 CMYK" : L"转换为 RGB");
        dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        RefreshEditSessionPreview();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateCurrentImageInfoArea();
        if (dirty_) {
            ShowToast(targetCmyk ? L"已转换为 CMYK（尚未保存）" : L"已转换为 RGB（尚未保存）");
        } else {
            ShowToast(targetCmyk ? L"已恢复为 CMYK" : L"已恢复为 RGB");
        }
    }

    void RotateCurrent(bool clockwise) {
        if (!CurrentOperationGate().CanMutateImage().allowed || files_.empty() ||
            currentIndex_ >= files_.size()) return;
        const std::wstring rotateSourcePath = CurrentSourcePath();
        const std::wstring rotateOverwriteBlockReason =
            CurrentSaveOverwriteBlockReason(rotateSourcePath);
        const bool rotateCanOverwrite = rotateOverwriteBlockReason.empty();
        const bool hadActiveSession = editWorkspaceRuntime_.Session().Active();
        if (!hadActiveSession &&
            (dirty_ || !editWorkspaceRuntime_.Recipe().Empty() ||
             editWorkspaceRuntime_.RecipeSourceImage()) &&
            !EnsureQuickRasterEditSession()) {
            ShowToast(L"当前编辑仍有未保存状态，请先保存或撤销后再旋转");
            return;
        }
        if (!editWorkspaceRuntime_.Session().Active() && !EnsureQuickRasterEditSession()) return;
        if (!editWorkspaceRuntime_.Session().Active() ||
            !SamePath(editWorkspaceRuntime_.SourcePath(), rotateSourcePath)) return;

        // Browse rotation updates only the Quick DocumentSession. The save
        // worker owns disk publication and the corresponding Undo boundary.
        InvalidateSourceReplacementCommitAuthority(L"RotateCurrent");
        auto& crop = editWorkspaceRuntime_.Session().State().crop;
        crop.RotateQuarterTurn(clockwise);
        editWorkspaceRuntime_.Session().Checkpoint(clockwise ? L"顺时针旋转" : L"逆时针旋转");
        dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        pendingRotationVisualDirection_ = clockwise ? 1 : -1;
        pendingRotationVisualPath_ = rotateSourcePath;
        RefreshEditSessionPreview();
        UpdateToolbarState();
        UpdateTitle();
        if (!hadActiveSession && !rotateCanOverwrite && dirty_) {
            ShowToast(rotateOverwriteBlockReason + L" 旋转已保留为未保存修改", fasticc::UiToastKind::WarningOrError);
        }
    }

    void FlipCurrent(bool horizontal) {
        if (editWorkspaceRuntime_.Active() && CropOverlayInteractive()) {
            ToggleEditorCropFlip(horizontal);
            return;
        }
        if (!CurrentOperationGate().CanMutateImage().allowed ||
            (!files_.empty() && currentIndex_ >= files_.size())) return;

        if (!editWorkspaceRuntime_.Session().Active() && !EnsureQuickRasterEditSession()) return;
        if (!editWorkspaceRuntime_.Session().Active() ||
            !SamePath(editWorkspaceRuntime_.SourcePath(), CurrentSourcePath())) return;
        InvalidateSourceReplacementCommitAuthority(L"FlipCurrent");
        if (horizontal) {
            editWorkspaceRuntime_.Session().State().crop.flipHorizontal =
                !CurrentEditSessionState().crop.flipHorizontal;
        } else {
            editWorkspaceRuntime_.Session().State().crop.flipVertical =
                !CurrentEditSessionState().crop.flipVertical;
        }
        if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::CropTransform) {
            MirrorPendingCropSelection(horizontal);
            preservePendingCropOverlayOnce_ = true;
        }
        editWorkspaceRuntime_.Session().Checkpoint(horizontal ? L"水平翻转" : L"垂直翻转");
        dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        RefreshEditSessionPreview();
        StartFlipVisualAnimation(horizontal);
        UpdateToolbarState();
        if (editorCropFlipHorizontalButton_) InvalidateRect(editorCropFlipHorizontalButton_, nullptr, FALSE);
        if (editorCropFlipVerticalButton_) InvalidateRect(editorCropFlipVerticalButton_, nullptr, FALSE);
        UpdateTitle();
        InvalidateImageViewport();
    }

    void ConfirmCrop() {
        CancelCropMode(true);
    }

    void UpdateChromaControlTexts() {
        if (!IsChromaMode()) return;
        SetControlTextIfChanged(chromaExitButton_, L"退出");
        SetControlTextIfChanged(chromaFinishButton_, L"完成");
        SetControlTextIfChanged(chromaCancelSampleButton_, L"撤销");
        SetControlTextIfChanged(chromaApplySampleButton_, L"应用");
        SetControlTextIfChanged(chromaToleranceScrubButton_, L"容差");
        SetControlTextIfChanged(chromaConnectivityScrubButton_, L"连通限制");
        if (chromaToleranceEdit_ && GetFocus() != chromaToleranceEdit_) {
            SetControlTextIfChanged(chromaToleranceEdit_, std::to_wstring(chromaTolerance_));
        }
        if (chromaConnectivityEdit_ && GetFocus() != chromaConnectivityEdit_) {
            SetControlTextIfChanged(chromaConnectivityEdit_, std::to_wstring(chromaConnectivityStrictness_));
        }
        SetControlTextIfChanged(chromaBackgroundTransparentButton_, L"透明");
        SetControlTextIfChanged(chromaBackgroundColorButton_, L"颜色");
        for (HWND control : {chromaExitButton_, chromaFinishButton_, chromaCancelSampleButton_, chromaApplySampleButton_, chromaGlobalButton_, chromaLocalButton_,
                chromaAddButton_, chromaSubtractButton_, chromaParametersButton_, chromaToleranceScrubButton_, chromaConnectivityScrubButton_,
                chromaSwatchButton_, chromaBackgroundTransparentButton_, chromaBackgroundColorButton_}) {
            if (control) InvalidateRect(control, nullptr, FALSE);
        }
        if (!editorLayoutRedrawBarrierActive_) LayoutToolbarButtons();
    }

    RECT ChromaParameterTrackRect(const RECT& bounds, bool connectivity) const noexcept {
        const int label = FullEditorVisible() ? Ui(70) : Ui(connectivity ? 70 : 46);
        const auto span = fasticc::BuildParameterTrackSpan(
            static_cast<int>(bounds.right - bounds.left), label, Ui(6), Ui(7), Ui(28));
        if (span.right <= span.left || bounds.bottom <= bounds.top) return {};
        return RECT{bounds.left + span.left, bounds.top, bounds.left + span.right, bounds.bottom};
    }

    void PaintLinearParameterTrack(HDC dc, const RECT& track, int value, int minimum, int maximum,
        bool enabled, bool hovered, bool pressed, COLORREF base) {
        if (track.right <= track.left || track.bottom <= track.top || maximum <= minimum) return;
        const int cy = (track.top + track.bottom) / 2;
        const int half = std::max(1, Ui(1));
        const int thumbRadius = std::max(4, Ui(5));
        const int x = track.left + static_cast<int>(std::lround(
            static_cast<double>(track.right - track.left) * (std::clamp(value, minimum, maximum) - minimum) / (maximum - minimum)));
        using namespace qiewer::editorshell;
        PaintSmoothRoundRect(dc, RECT{track.left, cy - half, track.right, cy + half + 1},
            static_cast<float>(half), base, true, ToColorRef(fasticc::UiPalette::kProgressTrack), false, 0);
        if (x > track.left) {
            PaintSmoothRoundRect(dc, RECT{track.left, cy - half, x, cy + half + 1},
                static_cast<float>(half), base, true, enabled ? kBrandAccent : kTextDisabled, false, 0);
        }
        if (enabled && (hovered || pressed)) {
            PaintSmoothCircle(dc, static_cast<float>(x), static_cast<float>(cy), static_cast<float>(thumbRadius + Ui(2)),
                pressed ? kBrandPressedFill : kBrandHoverFill, false, 0, 0.0f);
        }
        PaintSmoothCircle(dc, static_cast<float>(x), static_cast<float>(cy), static_cast<float>(thumbRadius),
            enabled ? (pressed ? kPrimarySubmitPress : kBrandAccent) : kTextDisabled,
            true, enabled ? kPrimarySubmit : kTextDisabled, 1.0f);
    }

    bool ChromaParameterGestureActive(HWND control) const noexcept {
        if (!control || GetCapture() != control) return false;
        if (control == chromaToleranceScrubButton_ || control == chromaConnectivityScrubButton_) {
            return GetPropW(control, L"QiewerChromaTrackStart") != nullptr;
        }
        return fasticc::numeric_scrub::IsNumericScrubDragging(control);
    }

    bool CanAdjustChromaParameter(HWND control) const noexcept {
        if (!control || !IsChromaMode() || chromaCommitPending_) return false;
        if ((control == chromaConnectivityScrubButton_ || control == chromaConnectivityEdit_) &&
            chromaToolMode_ != ChromaToolMode::Local) return false;
        // The existing busy gate still covers every other command. Only the
        // parameter already owning capture may continue during a proxy preview.
        return !chromaBusy_ || (chromaSample_.valid && ChromaParameterGestureActive(control));
    }

    void ClearChromaParameterPreviewQueue() noexcept {
        chromaParameterPreviewQueued_ = false;
        KillTimer(hwnd_, kChromaToleranceDebounceTimerId);
    }

    void FlushChromaParameterPreview() {
        if (!chromaParameterPreviewQueued_ || !IsChromaMode() || !chromaSample_.valid || chromaCommitPending_) {
            ClearChromaParameterPreviewQueue();
            return;
        }
        if (chromaBusy_) return; // retain newest parameter values until the one worker is idle
        ClearChromaParameterPreviewQueue();
        StartChromaPreview(chromaSeedX_, chromaSeedY_, false, true);
    }

    void QueueChromaParameterPreview() {
        if (!IsChromaMode() || !chromaSample_.valid || chromaCommitPending_ || chromaParameterPreviewQueued_) return;
        chromaParameterPreviewQueued_ = true;
        // Throttle instead of restarting on every mouse move. The existing
        // owner-completion drain also flushes a queued value if SetTimer fails.
        if (SetTimer(hwnd_, kChromaToleranceDebounceTimerId, 70u, nullptr) == 0u) {
            FlushChromaParameterPreview();
        }
    }

    // Track and numeric edits use the same parameter values and preview lane.
    // Neither gesture commits to document history; Apply remains authoritative.
    bool HandleChromaParameterTrack(HWND control, UINT message, WPARAM wParam, LPARAM lParam, LRESULT& result) {
        const bool connectivity = control == chromaConnectivityScrubButton_;
        constexpr wchar_t startProp[] = L"QiewerChromaTrackStart";
        const auto start = reinterpret_cast<INT_PTR>(GetPropW(control, startProp));
        RECT bounds{};
        GetClientRect(control, &bounds);
        const RECT track = ChromaParameterTrackRect(bounds, connectivity);
        const bool usable = CanAdjustChromaParameter(control) && IsWindowEnabled(control) && IsWindowVisible(control);
        const auto set = [&](int v, bool preview) {
            if (connectivity) SetChromaConnectivityValue(v, preview);
            else SetChromaToleranceValue(v, preview);
        };
        const auto update = [&](int x) {
            if (usable && track.right > track.left) {
                set(static_cast<int>(std::lround(100.0 * std::clamp(
                    static_cast<double>(x - track.left) / (track.right - track.left), 0.0, 1.0))), true);
            }
        };
        const auto finish = [&](bool cancel, bool release) {
            RemovePropW(control, startProp);
            // Capture may already belong to another HWND on WM_CAPTURECHANGED.
            // Roll back the value even when a proxy request is still busy.
            if (start != 0 && cancel && IsChromaMode() && !chromaCommitPending_) {
                set(static_cast<int>(start - 1), true);
            }
            if (release && GetCapture() == control) ReleaseCapture();
            if (chromaBusy_) SetControlEnabledIfChanged(control, false);
            InvalidateRect(control, nullptr, FALSE);
        };
        if (message == WM_NCDESTROY) { RemovePropW(control, startProp); return false; }
        if (message == WM_CAPTURECHANGED && start) { finish(true, false); return false; }
        if (message == WM_CANCELMODE && start) { finish(true, true); result = 0; return true; }
        if ((message == WM_SHOWWINDOW || message == WM_ENABLE) && !wParam && start) {
            finish(true, true); return false;
        }
        if (message == WM_KEYDOWN && wParam == VK_ESCAPE && start) { finish(true, true); result = 0; return true; }
        if (message == WM_LBUTTONDOWN || message == WM_LBUTTONDBLCLK) {
            const POINT point{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
            RECT hit = track;
            if (track.right > track.left) InflateRect(&hit, Ui(5), 0);
            if (usable && track.right > track.left && PtInRect(&hit, point)) {
                if (message == WM_LBUTTONDBLCLK) {
                    set(connectivity ? 50 : 30, true);
                } else {
                    SetFocus(control);
                    const int value = connectivity ? chromaConnectivityStrictness_ : chromaTolerance_;
                    if (SetPropW(control, startProp, reinterpret_cast<HANDLE>(static_cast<INT_PTR>(value + 1)))) {
                        SetCapture(control);
                        if (GetCapture() == control) {
                            update(point.x);
                        } else RemovePropW(control, startProp);
                    }
                }
            }
            result = 0; return true;
        }
        if (message == WM_MOUSEMOVE && start && GetCapture() == control) {
            update(GET_X_LPARAM(lParam)); result = 0; return true;
        }
        if (message == WM_LBUTTONUP) {
            if (start) { update(GET_X_LPARAM(lParam)); finish(false, true); }
            result = 0; return true;
        }
        const bool numericKey = wParam == VK_LEFT || wParam == VK_RIGHT || wParam == VK_HOME || wParam == VK_END;
        if ((message == WM_KEYDOWN || message == WM_KEYUP) && numericKey && usable &&
            track.right > track.left && !(GetKeyState(VK_CONTROL) & 0x8000) && !(GetKeyState(VK_MENU) & 0x8000)) {
            if (message == WM_KEYDOWN && !start) {
                const int current = connectivity ? chromaConnectivityStrictness_ : chromaTolerance_;
                set(wParam == VK_HOME ? 0 : wParam == VK_END ? 100 : current + (wParam == VK_LEFT ? -1 : 1), true);
            }
            result = 0; return true;
        }
        if (message == WM_SETCURSOR && usable && track.right > track.left) {
            POINT point{};
            GetCursorPos(&point); ScreenToClient(control, &point);
            RECT hit = track; InflateRect(&hit, Ui(5), 0);
            SetCursor(LoadCursorW(nullptr, PtInRect(&hit, point) ? IDC_SIZEWE : IDC_ARROW));
            result = TRUE; return true;
        }
        return false;
    }

    void SetChromaToleranceValue(int value, bool rebuildPreview = true) {
        value = std::clamp(value, 0, 100);
        SetControlTextIfChanged(chromaToleranceScrubButton_, L"容差");
        if (value == chromaTolerance_) return;
        chromaTolerance_ = value;
        if (chromaToleranceScrubButton_) InvalidateRect(chromaToleranceScrubButton_, nullptr, FALSE);
        SetControlTextIfChanged(chromaToleranceEdit_, std::to_wstring(value));
        if (rebuildPreview) QueueChromaParameterPreview();
    }

    void ReadChromaTolerance(bool normalizeText) {
        if (!IsChromaMode() || !chromaToleranceEdit_) return;
        wchar_t buffer[32]{};
        GetWindowTextW(chromaToleranceEdit_, buffer, static_cast<int>(std::size(buffer)));
        wchar_t* end = nullptr;
        const long parsed = wcstol(buffer, &end, 10);
        if (end != buffer) {
            SetChromaToleranceValue(static_cast<int>(std::clamp<long>(parsed, 0, 100)));
        }
        if (normalizeText) {
            SetControlTextIfChanged(chromaToleranceEdit_, std::to_wstring(chromaTolerance_));
        }
    }

    void SetChromaConnectivityValue(int value, bool rebuildPreview = true) {
        value = std::clamp(value, 0, 100);
        SetControlTextIfChanged(chromaConnectivityScrubButton_, L"连通限制");
        if (value == chromaConnectivityStrictness_) return;
        chromaConnectivityStrictness_ = value;
        if (chromaConnectivityScrubButton_) InvalidateRect(chromaConnectivityScrubButton_, nullptr, FALSE);
        SetControlTextIfChanged(chromaConnectivityEdit_, std::to_wstring(value));
        if (rebuildPreview && chromaToolMode_ == ChromaToolMode::Local) QueueChromaParameterPreview();
    }

    void ReadChromaConnectivity(bool normalizeText) {
        if (!IsChromaMode() || !chromaConnectivityEdit_) return;
        wchar_t buffer[32]{};
        GetWindowTextW(chromaConnectivityEdit_, buffer, static_cast<int>(std::size(buffer)));
        wchar_t* end = nullptr;
        const long parsed = wcstol(buffer, &end, 10);
        if (end != buffer) SetChromaConnectivityValue(static_cast<int>(std::clamp<long>(parsed, 0, 100)));
        if (normalizeText) SetControlTextIfChanged(chromaConnectivityEdit_, std::to_wstring(chromaConnectivityStrictness_));
    }

    void AttachChromaNumericScrub(HWND edit, UINT cid) {
        if (!edit) return;
        fasticc::numeric_scrub::NumericScrubCallbacks cb;
        cb.unfocusTarget = hwnd_;
        cb.forwardWheelToParent = true;
        if (cid == kEditChromaTolerance) {
            cb.canInteract = [this, edit] {
                return CanAdjustChromaParameter(edit) && IsWindowEnabled(edit) != FALSE;
            };
            cb.getSpec = [] {
                fasticc::numeric_scrub::NumericScrubStepSpec spec{};
                spec.minValue = 0.0;
                spec.maxValue = 100.0;
                spec.defaultValue = 30.0;
                spec.normalStep = 1.0;
                spec.normalPixelsPerStepDip = 3.0;
                spec.shiftStep = 5.0;
                spec.shiftPixelsPerStepDip = 12.0;
                spec.ctrlStep = 1.0;
                spec.ctrlPixelsPerStepDip = 12.0;
                return spec;
            };
            cb.getValue = [this] { return static_cast<double>(chromaTolerance_); };
            cb.onScrubValue = [this, edit](double val, fasticc::numeric_scrub::ScrubModifier) {
                SetChromaToleranceValue(static_cast<int>(std::lround(val)), true);
                RedrawWindow(edit, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
            };
            cb.onEndScrub = [this, edit](bool commit, bool changed, double startValue) {
                if (changed && !commit && IsChromaMode() && !chromaCommitPending_) {
                    SetChromaToleranceValue(static_cast<int>(std::lround(startValue)), true);
                }
                if (chromaBusy_) SetControlEnabledIfChanged(edit, false);
            };
            cb.onReset = [this] {
                SetChromaToleranceValue(30, true);
            };
        } else {
            cb.canInteract = [this, edit] {
                return CanAdjustChromaParameter(edit) && IsWindowEnabled(edit) != FALSE;
            };
            cb.getSpec = [] {
                fasticc::numeric_scrub::NumericScrubStepSpec spec{};
                spec.minValue = 0.0;
                spec.maxValue = 100.0;
                spec.defaultValue = 50.0;
                spec.normalStep = 1.0;
                spec.normalPixelsPerStepDip = 3.0;
                spec.shiftStep = 5.0;
                spec.shiftPixelsPerStepDip = 12.0;
                spec.ctrlStep = 1.0;
                spec.ctrlPixelsPerStepDip = 12.0;
                return spec;
            };
            cb.getValue = [this] { return static_cast<double>(chromaConnectivityStrictness_); };
            cb.onScrubValue = [this, edit](double val, fasticc::numeric_scrub::ScrubModifier) {
                SetChromaConnectivityValue(static_cast<int>(std::lround(val)), true);
                RedrawWindow(edit, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
            };
            cb.onEndScrub = [this, edit](bool commit, bool changed, double startValue) {
                if (changed && !commit && IsChromaMode() && !chromaCommitPending_) {
                    SetChromaConnectivityValue(static_cast<int>(std::lround(startValue)), true);
                }
                if (chromaBusy_) SetControlEnabledIfChanged(edit, false);
            };
            cb.onReset = [this] {
                SetChromaConnectivityValue(50, true);
            };
        }
        fasticc::numeric_scrub::AttachNumericScrubEdit(edit, std::move(cb));
    }

    bool CanChromaRestore() const noexcept {
        if (editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::Mask) {
            return fasticc::HasSessionMasks(CurrentEditSessionState());
        }
        return workspaceMode_ == WorkspaceMode::Chroma && chromaSessionChanged_;
    }

    void NormalizeChromaCombineMode() {
        if (chromaCombineMode_ == ChromaCombineMode::Subtract && !CanChromaRestore()) {
            chromaCombineMode_ = ChromaCombineMode::Add;
            if (chromaLastCombineMode_ == ChromaCombineMode::Subtract) {
                chromaLastCombineMode_ = ChromaCombineMode::Add;
            }
            if (chromaAddButton_) InvalidateRect(chromaAddButton_, nullptr, FALSE);
            if (chromaSubtractButton_) InvalidateRect(chromaSubtractButton_, nullptr, FALSE);
        }
    }

    bool HasPendingChromaAction() const noexcept {
        return IsChromaMode() && chromaSample_.valid;
    }

    void UndoChromaSessionStep() {
        if (!IsChromaMode()) return;
        if (HasPendingChromaAction()) {
            CancelPendingChromaAction();
            return;
        }
        if (!chromaSessionUsesDocument_ || !editWorkspaceRuntime_.Session().Active()) {
            ShowToast(L"当前抠像会话没有可撤销步骤");
            return;
        }
        // Chroma owns only the history created after tool entry. Do not let a
        // modal Ctrl+Z cross into edits that existed before Chroma was opened.
        if (editWorkspaceRuntime_.Session().CurrentHistoryNodeId() ==
            chromaSessionHistoryStartNodeId_) {
            ShowToast(L"当前抠像会话没有可撤销步骤");
            return;
        }
        UndoEditSessionState();
        const bool backAtEntry = editWorkspaceRuntime_.Session().CurrentHistoryNodeId() ==
            chromaSessionHistoryStartNodeId_;
        chromaSessionChanged_ = !backAtEntry;
        if (backAtEntry) chromaMatteChanged_ = false;
        NormalizeChromaCombineMode();
        UpdateChromaControlTexts();
        UpdateToolbarState();
    }

    void CancelPendingChromaAction() {
        CancelChromaSample();
    }

    void ConfirmPendingChromaAction() {
        ConfirmChromaSample();
    }


    void SetChromaToolMode(ChromaToolMode mode) {
        if (!IsChromaMode() || chromaBusy_) return;
        if (HasPendingChromaAction()) {
            ShowToast(L"请先应用或撤销当前预览");
            return;
        }
        const bool turnOff = chromaToolMode_ == mode;
        if (turnOff) {
            chromaToolMode_ = ChromaToolMode::None;
            chromaCombineMode_ = ChromaCombineMode::Replace;
        } else {
            chromaToolMode_ = mode;
            chromaCombineMode_ = chromaLastCombineMode_;
            NormalizeChromaCombineMode();
        }
        UpdateChromaControlTexts();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    void SetChromaCombineMode(ChromaCombineMode mode) {
        if (!IsChromaMode() || chromaBusy_ || chromaToolMode_ == ChromaToolMode::None) return;
        if (mode == ChromaCombineMode::Subtract && !CanChromaRestore()) return;
        if (HasPendingChromaAction()) {
            ShowToast(L"请先应用或撤销当前预览");
            return;
        }
        chromaCombineMode_ = chromaCombineMode_ == mode ? ChromaCombineMode::Replace : mode;
        chromaLastCombineMode_ = chromaCombineMode_;
        settings_.chromaLastCombineMode = static_cast<int>(chromaLastCombineMode_);
        UpdateChromaControlTexts();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    bool CanEditChromaBackground() {
        if (!IsChromaMode()) return false;
        if (!editWorkspaceRuntime_.Session().Active() ||
            !SamePath(editWorkspaceRuntime_.SourcePath(), CurrentSourcePath())) return false;
        if (chromaBusy_ || HasPendingChromaAction()) {
            ShowToast(L"请先应用或撤销当前抠像预览，再设置背景。", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        return true;
    }

    void ApplyChromaBackgroundState(const fasticc::MatteBackgroundState& next) {
        if (!IsChromaMode() || !editWorkspaceRuntime_.Session().Active() ||
            !SamePath(editWorkspaceRuntime_.SourcePath(), CurrentSourcePath()) ||
            chromaBusy_ || HasPendingChromaAction()) return;
        const fasticc::MatteBackgroundState current = CurrentEditSessionState().matte;
        if (fasticc::MatteBackgroundEqual(current, next)) return;
        editWorkspaceRuntime_.Session().State().matte = next;
        editWorkspaceRuntime_.Session().Checkpoint(next.enabled ? L"设置抠像背景颜色" : L"设置抠像背景透明");
        dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        chromaMatteChanged_ = true;
        RefreshEditSessionPreview();
        UpdateChromaControlTexts();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    void SetChromaBackgroundTransparent() {
        if (!CanEditChromaBackground()) return;
        fasticc::MatteBackgroundState next = CurrentEditSessionState().matte;
        if (!next.enabled) return;
        // Preserve next.rgb so reopening 颜色 restores the user's last custom colour.
        next.enabled = false;
        ApplyChromaBackgroundState(next);
    }

    void OpenChromaBackgroundColorPicker() {
        if (!CanEditChromaBackground() || !chromaBackgroundColorButton_) return;
        if (popupToggleGuard_.ConsumePendingSuppress(chromaBackgroundColorButton_)) return;
        const fasticc::MatteBackgroundState current = CurrentEditSessionState().matte;
        RECT buttonRect{};
        GetWindowRect(chromaBackgroundColorButton_, &buttonRect);
        const POINT anchor{buttonRect.left, buttonRect.bottom};

        // When a matte colour is already baked into bitmap_, prepare a transient
        // un-matted preview bitmap so live HSL dragging updates the canvas smoothly.
        bool createdTempPreview = false;
        if (current.enabled && !chromaPreviewBitmap_ && editWorkspaceRuntime_.OriginalPreview()) {
            auto unmatted = CurrentEditSessionState();
            unmatted.matte = {};
            fasticc::EditSessionRenderOptions opts{};
            opts.produceDisplayPixels = false;
            opts.applyCropTransform = editActiveTool_ != fasticc::EditTool::CropTransform;
            opts.applyAnnotations = true;
            if (CanonicalRestoreInput(unmatted)) {
                if (const auto artifact = restoreArtifactCache_.Find(CurrentRestoreArtifactKey())) {
                    opts.restoreLuminance = artifact->luminance;
                    opts.restoreColor = artifact->color;
                }
            }
            if (!EditStateRequestsRestore(unmatted) || opts.restoreLuminance) {
                auto rendered = fasticc::RenderEditSession(
                    *editWorkspaceRuntime_.OriginalPreview(), unmatted, opts, {}, nullptr, &restoreExecutionService_);
                if (rendered && unmatted.convertToCmyk &&
                    FAILED(ApplySessionCmykConversionToRenderedImage(wicFactory_, *rendered, {}))) {
                    rendered.reset();
                }
                if (rendered && RefreshDisplayPixels(*rendered) &&
                    SUCCEEDED(CreateBitmapForImage(*rendered, &chromaPreviewBitmap_))) {
                    createdTempPreview = true;
                }
            }
        }

        std::uint32_t chosenRgb = current.rgb;
        const bool applied = fasticc::ShowHslColorPicker(
            hwnd_, instance_, anchor, current.rgb, &chosenRgb,
            [this](std::uint32_t previewRgb) {
                chromaPickerPreviewActive_ = true;
                chromaPickerPreviewRgb_ = previewRgb;
                if (chromaBackgroundTransparentButton_) InvalidateRect(chromaBackgroundTransparentButton_, nullptr, FALSE);
                if (chromaBackgroundColorButton_) InvalidateRect(chromaBackgroundColorButton_, nullptr, FALSE);
                InvalidateImageViewport();
                if (hwnd_ && IsWindow(hwnd_)) UpdateWindow(hwnd_);
            },
            chromaBackgroundColorButton_);
        popupToggleGuard_.OnModalPopupDismissed(chromaBackgroundColorButton_, applied);

        chromaPickerPreviewActive_ = false;
        if (createdTempPreview) SafeRelease(chromaPreviewBitmap_);
        if (shuttingDown_.load(std::memory_order_acquire)) return;
        if (applied) {
            fasticc::MatteBackgroundState next{};
            next.enabled = true;
            next.rgb = chosenRgb;
            ApplyChromaBackgroundState(next);
        } else {
            if (chromaBackgroundTransparentButton_) InvalidateRect(chromaBackgroundTransparentButton_, nullptr, FALSE);
            if (chromaBackgroundColorButton_) InvalidateRect(chromaBackgroundColorButton_, nullptr, FALSE);
            InvalidateImageViewport();
        }
    }
    void ClearChromaPendingPreview() {
        ClearChromaParameterPreviewQueue();
        ++chromaGeneration_;
        chromaBusy_ = false;
        chromaCommitPending_ = false;
        chromaPendingPreview_.reset();
        SafeRelease(chromaPreviewBitmap_);
    }

    void EnterChromaMode() {
        EnsureChromaControls();
        if (!CurrentOperationGate().CanMutateImage().allowed) return;
        const std::shared_ptr<DecodedImage> preEditImage = currentImage_;
        const std::wstring chromaSource = CurrentSourcePath();
        const bool existingChromaSession = editWorkspaceRuntime_.Session().Active() &&
            SamePath(editWorkspaceRuntime_.SourcePath(), chromaSource);
        chromaSessionUsesDocument_ = existingChromaSession || EnsureQuickRasterEditSession();
        chromaSessionHistoryStartNodeId_ = chromaSessionUsesDocument_
            ? editWorkspaceRuntime_.Session().CurrentHistoryNodeId() : 0u;
        if (!chromaSessionUsesDocument_) {
            ShowToast(CurrentSourcePath().empty()
                ? L"当前剪贴板图片无法建立编辑会话"
                : L"当前图片无法建立编辑会话，请先保存或撤销后再开始抠像");
            return;
        }

        // The displayed LastGood may precede an in-flight quick edit. Prepare
        // the exact current Session through its existing serial preview lane;
        // sampling stays unavailable until that qualified result is presented.
        editWorkspaceRuntime_.CancelRestoreRequest();
        chromaSessionOriginal_ = preEditImage;
        chromaSessionBaseline_.reset();
        chromaWorkingImage_.reset();
        chromaSessionChanged_ = false;
        chromaParametersVisible_ = false;
        ExitColorSamplerForExclusiveWorkspace();
        SetWorkspaceMode(WorkspaceMode::Chroma);
        chromaBusy_ = true;
        chromaCommitPending_ = false;
        // Once preparation completes, 全图同色 + 移除 starts preview-only. Only
        // 应用 may commit that preview.
        chromaToolMode_ = ChromaToolMode::Global;
        chromaParametersVisible_ = false;
        chromaCombineMode_ = ChromaCombineMode::Add;
        chromaLastCombineMode_ = ChromaCombineMode::Add;
        chromaMatteChanged_ = false;
        chromaSample_ = {};
        chromaDistanceCache_.reset();
        chromaPreviewSource_.reset();
        chromaPreviewDistanceCache_.reset();
        chromaPendingPreview_.reset();
        SafeRelease(chromaPreviewBitmap_);
        if (!RefreshEditSessionPreview()) {
            chromaBusy_ = false;
            ShowToast(L"无法准备抠像输入，请重新进入抠像后重试。", fasticc::UiToastKind::WarningOrError);
        }
        UpdateChromaControlTexts();
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));
        InvalidateImageViewport();
        ActivateModeGuidance();
    }

    void ExitChromaModeDiscard() {
        if (!IsChromaMode()) return;
        ClearChromaPendingPreview();
        chromaSample_ = {};
        chromaDistanceCache_.reset();
        chromaPreviewSource_.reset();
        chromaPreviewDistanceCache_.reset();
        chromaToolMode_ = ChromaToolMode::None;
        chromaParametersVisible_ = false;
        chromaCombineMode_ = ChromaCombineMode::Replace;
        if (chromaSessionUsesDocument_) {
            if (editWorkspaceRuntime_.Session().Active() &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != chromaSessionHistoryStartNodeId_) {
                editWorkspaceRuntime_.Session().JumpToHistoryNode(chromaSessionHistoryStartNodeId_);
            }
            dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        }
        if (workspaceMode_ == WorkspaceMode::Chroma) SetWorkspaceMode(WorkspaceMode::Normal);
        if (chromaSessionUsesDocument_) RefreshEditSessionPreview();
        chromaSessionChanged_ = false;
        chromaMatteChanged_ = false;
        chromaPickerPreviewActive_ = false;
        chromaWorkingImage_.reset();
        chromaSessionOriginal_.reset();
        chromaSessionBaseline_.reset();
        chromaSessionUsesDocument_ = false;
        chromaSessionHistoryStartNodeId_ = 0u;
        redactSessionUsesDocument_ = false;
        redactSessionHistoryStartNodeId_ = 0u;
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    void FinishChromaMode() {
        if (!IsChromaMode()) return;
        if (HasPendingChromaAction()) return;
        ClearChromaPendingPreview();
        if (chromaSessionUsesDocument_) {
            if (!chromaSessionChanged_ && !chromaMatteChanged_ && editWorkspaceRuntime_.Session().Active() &&
                editWorkspaceRuntime_.Session().CurrentHistoryNodeId() != chromaSessionHistoryStartNodeId_) {
                editWorkspaceRuntime_.Session().JumpToHistoryNode(chromaSessionHistoryStartNodeId_);
            }
            dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        }
        if (workspaceMode_ == WorkspaceMode::Chroma) SetWorkspaceMode(WorkspaceMode::Normal);
        if (chromaSessionUsesDocument_) RefreshEditSessionPreview();
        chromaToolMode_ = ChromaToolMode::None;
        chromaParametersVisible_ = false;
        chromaCombineMode_ = ChromaCombineMode::Replace;
        chromaSample_ = {};
        chromaDistanceCache_.reset();
        chromaPreviewSource_.reset();
        chromaPreviewDistanceCache_.reset();
        chromaWorkingImage_.reset();
        chromaSessionOriginal_.reset();
        chromaSessionBaseline_.reset();
        chromaSessionChanged_ = false;
        chromaMatteChanged_ = false;
        chromaPickerPreviewActive_ = false;
        chromaSessionUsesDocument_ = false;
        chromaSessionHistoryStartNodeId_ = 0u;
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    void CancelChromaSample() {
        if (!IsChromaMode()) return;
        // 撤销 means exactly that: discard only the pending sample/preview.
        // Keep the selected Global/Local tool and 移除/恢复 polarity ready for the
        // next click instead of silently leaving the tool.
        ClearChromaPendingPreview();
        chromaSample_ = {};
        chromaDistanceCache_.reset();
        chromaPreviewSource_.reset();
        chromaPreviewDistanceCache_.reset();
        UpdateChromaControlTexts();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    void ConfirmChromaSample() {
        if (!IsChromaMode() || chromaBusy_ || !chromaSample_.valid || !chromaPendingPreview_ ||
            !chromaWorkingImage_) return;
        if (!chromaSessionUsesDocument_ || !editWorkspaceRuntime_.Session().Active() ||
            !SamePath(editWorkspaceRuntime_.SourcePath(), CurrentSourcePath())) return;

        // Interactive tolerance dragging uses a fast proxy. Confirmation runs the
        // high-quality bounded (<=2560) edge decontamination pass before the
        // operation is committed. Full-resolution replay is still deferred to save.
        StartChromaPreview(chromaSeedX_, chromaSeedY_, false, false, true);
    }

    void StartChromaPreviewWorker() {
        chromaPreviewThread_ = std::thread([this]() {
            fasticc::PrepareCurrentThreadCrashDiagnostics();
            fasticc::ScopedTaskPriority taskPriority(fasticc::TaskPriority::Interactive);
            for (;;) {
                std::unique_ptr<ChromaAsyncResult> result;
                {
                    std::unique_lock<std::mutex> lock(chromaPreviewMutex_);
                    chromaPreviewCondition_.wait(lock, [this]() {
                        return stopChromaPreviewWorker_ || chromaPreviewPending_ != nullptr;
                    });
                    if (stopChromaPreviewWorker_) break;
                    result = std::move(chromaPreviewPending_);
                }
                if (!result) continue;
                const std::uint64_t generation = result->generation;
                const auto cancelled = [this, generation]() {
                    return shuttingDown_.load(std::memory_order_acquire) ||
                        chromaGeneration_.load(std::memory_order_acquire) != generation;
                };
                try {
                    fasticc::ChromaKeyOptions options;
                    options.tolerance = result->tolerance;
                    options.edgeRadius = 2;
                    options.connectivityStrictness = result->connectivityStrictness;
                    options.seedX = result->seedX;
                    options.seedY = result->seedY;
                    options.hasSeed = true;
                    options.fastPreview = result->fastPreview;
                    if (result->fastPreview && !result->commit) {
                        if (!result->previewSource) {
                            result->previewSource = fasticc::BuildChromaKeyPreviewProxy(
                                *result->source, fasticc::kMaximumInteractivePreviewEdge, cancelled);
                        }
                        if (result->previewSource && !cancelled()) {
                            const double sx = static_cast<double>(result->previewSource->width) /
                                result->source->width;
                            const double sy = static_cast<double>(result->previewSource->height) /
                                result->source->height;
                            options.seedX = std::min<std::uint32_t>(result->previewSource->width - 1u,
                                static_cast<std::uint32_t>(std::llround(result->seedX * sx)));
                            options.seedY = std::min<std::uint32_t>(result->previewSource->height - 1u,
                                static_cast<std::uint32_t>(std::llround(result->seedY * sy)));
                            options.edgeRadius = 1;
                            if (!result->previewDistanceCache ||
                                !fasticc::ChromaKeyDistanceCacheMatches(
                                    *result->previewDistanceCache, *result->previewSource, result->sample)) {
                                result->previewDistanceCache = fasticc::BuildChromaKeyDistanceCache(
                                    *result->previewSource, result->sample, &result->error, cancelled);
                            }
                            if (result->previewDistanceCache && !cancelled()) {
                                result->preview = fasticc::ApplyChromaKey(
                                    *result->previewSource, result->sample, result->selectionMode, options,
                                    &result->error, cancelled, result->previewDistanceCache.get());
                            }
                        }
                    } else if (result->combineMode == fasticc::ChromaKeyCombineMode::Subtract) {
                        if (result->baseline && !cancelled()) {
                            result->preview = fasticc::RestoreChromaKeySelection(
                                *result->source, *result->baseline, result->sample,
                                result->selectionMode, options, &result->error, cancelled);
                        }
                    } else {
                        if (!result->distanceCache ||
                            !fasticc::ChromaKeyDistanceCacheMatches(
                                *result->distanceCache, *result->source, result->sample)) {
                            result->distanceCache = fasticc::BuildChromaKeyDistanceCache(
                                *result->source, result->sample, &result->error, cancelled);
                        }
                        if (result->distanceCache && !cancelled()) {
                            result->preview = fasticc::ApplyChromaKey(
                                *result->source, result->sample, result->selectionMode, options,
                                &result->error, cancelled, result->distanceCache.get());
                        }
                    }
                } catch (const std::bad_alloc&) {
                    result->preview.reset();
                    try {
                        result->error = result->commit
                            ? L"内存不足，无法生成最终抠像结果。"
                            : L"内存不足，无法生成抠像预览。";
                    } catch (...) {}
                } catch (...) {
                    result->preview.reset();
                    try {
                        result->error = result->commit
                            ? L"生成最终抠像结果时发生异常。"
                            : L"生成抠像预览时发生异常。";
                    } catch (...) {}
                }
                {
                    std::lock_guard<std::mutex> lock(chromaPreviewMutex_);
                    if (stopChromaPreviewWorker_ || cancelled()) continue;
                    chromaPreviewCompletion_ = std::move(result);
                }
                if (hwnd_ && !(ControlledGuiValidationMode() &&
                        GetEnvironmentVariableW(L"QIEWER_TEST_FAIL_CHROMA_COMPLETION_POST", nullptr, 0u)))
                    PostMessageW(hwnd_, kMessageChromaReady, 0, 0);
            }
        });
    }

    bool EnsureChromaPreviewWorkerStarted() {
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        std::lock_guard<std::mutex> startLock(workerStartMutex_);
        ReapFinishedThread(chromaPreviewThread_);
        if (chromaPreviewThread_.joinable()) return true;
        try {
            {
                std::lock_guard<std::mutex> lock(chromaPreviewMutex_);
                stopChromaPreviewWorker_ = false;
            }
            StartChromaPreviewWorker();
            return chromaPreviewThread_.joinable();
        } catch (...) {
            return false;
        }
    }

    void RequestChromaPreviewWorkerStop() {
        {
            std::lock_guard<std::mutex> lock(chromaPreviewMutex_);
            stopChromaPreviewWorker_ = true;
            chromaPreviewPending_.reset();
            chromaPreviewCompletion_.reset();
        }
        chromaPreviewCondition_.notify_all();
        if (chromaPreviewThread_.joinable()) {
            CancelSynchronousIo(chromaPreviewThread_.native_handle());
        }
    }

    void StopChromaPreviewWorker() {
        RequestChromaPreviewWorkerStop();
        if (chromaPreviewThread_.joinable()) chromaPreviewThread_.join();
    }

    void StartChromaPreview(
        std::uint32_t seedX,
        std::uint32_t seedY,
        bool resample = true,
        bool fastPreview = false,
        bool commit = false) {
        if (!IsChromaMode() || !chromaWorkingImage_ || chromaToolMode_ == ChromaToolMode::None) return;
        if (seedX >= chromaWorkingImage_->width || seedY >= chromaWorkingImage_->height) return;
        NormalizeChromaCombineMode();
        fasticc::ChromaKeySample sample = chromaSample_;
        const std::shared_ptr<DecodedImage> sampleSource =
            chromaCombineMode_ == ChromaCombineMode::Subtract && chromaSessionBaseline_
                ? chromaSessionBaseline_
                : chromaWorkingImage_;
        if (resample || !sample.valid) {
            sample = fasticc::SampleChromaColor(*sampleSource, seedX, seedY);
            chromaDistanceCache_.reset();
            chromaPreviewSource_.reset();
            chromaPreviewDistanceCache_.reset();
        }
        if (!sample.valid) return;
        if (chromaDistanceCache_ &&
            !fasticc::ChromaKeyDistanceCacheMatches(*chromaDistanceCache_, *chromaWorkingImage_, sample)) {
            chromaDistanceCache_.reset();
        }

        if (!ArmOwnerCompletionTimer() || !EnsureChromaPreviewWorkerStarted()) {
            ShowToast(L"无法启动抠像处理", fasticc::UiToastKind::WarningOrError);
            return;
        }
        std::unique_ptr<ChromaAsyncResult> result;
        try {
            result = std::make_unique<ChromaAsyncResult>();
            result->path = CurrentSourcePath();
        } catch (...) {
            ShowToast(L"无法分配抠像处理任务", fasticc::UiToastKind::WarningOrError);
            return;
        }

        const auto source = chromaWorkingImage_;
        const ChromaToolMode toolMode = chromaToolMode_;
        const ChromaCombineMode combineMode = chromaCombineMode_;
        ClearChromaParameterPreviewQueue(); // this request snapshots the newest values
        result->generation = ++chromaGeneration_;
        result->source = source;
        result->baseline = chromaSessionBaseline_ ? chromaSessionBaseline_ : source;
        result->sample = sample;
        result->selectionMode = toolMode == ChromaToolMode::Local
            ? fasticc::ChromaKeySelectionMode::Local
            : fasticc::ChromaKeySelectionMode::Global;
        result->combineMode = combineMode == ChromaCombineMode::Subtract
            ? fasticc::ChromaKeyCombineMode::Subtract
            : fasticc::ChromaKeyCombineMode::Add;
        result->tolerance = chromaTolerance_;
        result->connectivityStrictness = chromaConnectivityStrictness_;
        result->seedX = seedX;
        result->seedY = seedY;
        result->fastPreview = fastPreview;
        result->commit = commit;
        result->distanceCache = combineMode == ChromaCombineMode::Subtract ? nullptr : chromaDistanceCache_;
        result->previewSource = chromaPreviewSource_;
        result->previewDistanceCache = chromaPreviewDistanceCache_;

        chromaSample_ = sample;
        chromaSeedX_ = seedX;
        chromaSeedY_ = seedY;
        chromaBusy_ = true;
        chromaCommitPending_ = commit;
        UpdateChromaControlTexts();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();

        // Publishing only the latest result means rapid tolerance dragging cannot
        // create an ever-growing tail of obsolete CPU workers.
        {
            std::lock_guard<std::mutex> lock(chromaPreviewMutex_);
            chromaPreviewCompletion_.reset();
            chromaPreviewPending_ = std::move(result);
        }
        chromaPreviewCondition_.notify_one();
    }

    void DrainChromaCompletion() {
        std::unique_ptr<ChromaAsyncResult> result;
        {
            std::lock_guard<std::mutex> lock(chromaPreviewMutex_);
            result = std::move(chromaPreviewCompletion_);
        }
        if (result) {
            HandleChromaReady(result.release());
            if (chromaParameterPreviewQueued_) FlushChromaParameterPreview();
        }
    }

    void HandleChromaReady(ChromaAsyncResult* rawResult) {
        std::unique_ptr<ChromaAsyncResult> result(rawResult);
        if (!result || result->generation != chromaGeneration_.load() || !IsChromaMode() ||
            result->source != chromaWorkingImage_ || !SamePath(result->path, CurrentSourcePath())) {
            return;
        }
        chromaBusy_ = false;
        chromaCommitPending_ = false;
        if (result->combineMode == fasticc::ChromaKeyCombineMode::Add && result->distanceCache &&
            fasticc::ChromaKeyDistanceCacheMatches(*result->distanceCache, *chromaWorkingImage_, result->sample)) {
            chromaDistanceCache_ = result->distanceCache;
        }
        if (result->previewSource && result->previewDistanceCache &&
            fasticc::ChromaKeyDistanceCacheMatches(
                *result->previewDistanceCache, *result->previewSource, result->sample)) {
            chromaPreviewSource_ = result->previewSource;
            chromaPreviewDistanceCache_ = result->previewDistanceCache;
        }
        const bool supersededParameterPreview = !result->commit && chromaParameterPreviewQueued_ &&
            (result->tolerance != chromaTolerance_ || result->connectivityStrictness != chromaConnectivityStrictness_);
        if (supersededParameterPreview) {
            // Keep LastGood (and reusable source/distance caches), not an obsolete
            // preview. The existing owner-completion drain starts the newest request.
            UpdateChromaControlTexts();
            UpdateToolbarState();
            UpdateTitle();
            InvalidateImageViewport();
            return;
        }
        if (!result->preview) {
            if (!result->error.empty() && result->error.find(L"取消") == std::wstring::npos) {
                ShowCenteredMessageBox(hwnd_, result->error.c_str(), L"Qiewer", MB_OK | MB_ICONWARNING);
            }
            // Keep the current sample and last valid preview so the user can
            // reduce tolerance or retry instead of losing the whole operation.
            UpdateChromaControlTexts();
            UpdateToolbarState();
            UpdateTitle();
            InvalidateImageViewport();
            return;
        }
        const std::wstring chromaSource = CurrentSourcePath();
        const bool chromaSessionOwnsCurrentSource = editWorkspaceRuntime_.Session().Active() &&
            SamePath(editWorkspaceRuntime_.SourcePath(), chromaSource);
        if (result->commit &&
            ((editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::Mask) ||
             (chromaSessionUsesDocument_ && chromaSessionOwnsCurrentSource) ||
             (editWorkspaceRuntime_.Active() && chromaSessionOwnsCurrentSource))) {
            auto& sessionState = editWorkspaceRuntime_.Session().State();
            // Freeze this group's exact input state once. Later Add/Subtract
            // operations share the same recipe baseline, including RGB edge
            // treatment, and saves replay it from the immutable original.
            if (!chromaSessionChanged_) {
                BeginChromaStateGroup(sessionState,
                    editWorkspaceRuntime_.Active() && editActiveTool_ == fasticc::EditTool::Mask);
            }
            fasticc::MaskState nextMask = sessionState.mask;
            fasticc::EditOperation chromaOperation;
            chromaOperation.kind = fasticc::EditOperationKind::ChromaKey;
            chromaOperation.chromaSample = result->sample;
            chromaOperation.chromaMode = result->selectionMode;
            chromaOperation.chromaCombineMode = result->combineMode;
            chromaOperation.tolerance = result->tolerance;
            chromaOperation.edgeRadius = 2;
            chromaOperation.connectivityStrictness = result->connectivityStrictness;
            chromaOperation.seedU = result->source && result->source->width > 1u
                ? static_cast<float>(result->seedX) / static_cast<float>(result->source->width - 1u)
                : 0.0f;
            chromaOperation.seedV = result->source && result->source->height > 1u
                ? static_cast<float>(result->seedY) / static_cast<float>(result->source->height - 1u)
                : 0.0f;
            nextMask.AppendChromaOperation(std::move(chromaOperation));
            sessionState.mask = std::move(nextMask);
            const bool localSelection =
                result->selectionMode == fasticc::ChromaKeySelectionMode::Local;
            const wchar_t* historyLabel = result->combineMode == fasticc::ChromaKeyCombineMode::Subtract
                ? (localSelection ? L"恢复相连抠像区域" : L"恢复全图抠像区域")
                : (localSelection ? L"添加相连抠像区域" : L"添加全图抠像区域");
            editWorkspaceRuntime_.Session().Checkpoint(historyLabel);
            dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
            chromaWorkingImage_ = result->preview;
            chromaSessionChanged_ = true;
            chromaPendingPreview_.reset();
            chromaCommitPending_ = false;
            chromaBusy_ = false;
            chromaSample_ = {};
            chromaDistanceCache_.reset();
            chromaPreviewSource_.reset();
            chromaPreviewDistanceCache_.reset();
            SafeRelease(chromaPreviewBitmap_);
            RefreshEditSessionPreview();
            UpdateChromaControlTexts();
            UpdateToolbarState();
            UpdateTitle();
            InvalidateImageViewport();
            return;
        }
        if (result->commit) {
            // A terminal commit without the current Session/source guard is
            // stale or was produced after entry failed. Never fall through to
            // a legacy recipe writer.
            UpdateChromaControlTexts();
            UpdateToolbarState();
            UpdateTitle();
            InvalidateImageViewport();
            return;
        }
        if (!RefreshDisplayPixels(*result->preview)) {
            UpdateChromaControlTexts();
            UpdateToolbarState();
            UpdateTitle();
            InvalidateImageViewport();
            return;
        }
        chromaPendingPreview_ = result->preview;
        SafeRelease(chromaPreviewBitmap_);
        if (FAILED(CreateBitmapForImage(*chromaPendingPreview_, &chromaPreviewBitmap_))) {
            chromaPendingPreview_.reset();
            }
        UpdateChromaControlTexts();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    void ResetEditSession() {
        CancelTransformInstantApply();
        editorCanvasTransformDraft_.reset();
        editorCanvasLogicalView_ = false;
        EndEditorParameterScrub();
        DisarmInvertToggle();
        DisarmFlipToggle();
        ClearChromaParameterPreviewQueue();
        ++chromaGeneration_;
        if (workspaceMode_ == WorkspaceMode::Chroma) SetWorkspaceMode(WorkspaceMode::Normal);
        chromaBusy_ = false;
        chromaCommitPending_ = false;
        chromaSessionChanged_ = false;
        chromaMatteChanged_ = false;
        chromaPickerPreviewActive_ = false;
        chromaToolMode_ = ChromaToolMode::None;
        chromaParametersVisible_ = false;
        chromaCombineMode_ = ChromaCombineMode::Replace;
        chromaSample_ = {};
        chromaDistanceCache_.reset();
        chromaPreviewSource_.reset();
        chromaPreviewDistanceCache_.reset();
        chromaWorkingImage_.reset();
        chromaSessionOriginal_.reset();
        chromaSessionBaseline_.reset();
        chromaPendingPreview_.reset();
        SafeRelease(chromaPreviewBitmap_);
        editWorkspaceRuntime_.CancelRestoreRequest();
        AdvanceRecipePreviewGeneration();
        ++clipboardGeneration_;
        clipboardCopyBusy_ = false;
        dirty_ = false;
        currentImageMatchesSource_ = false;
        editWorkspaceRuntime_.ClearRecipeSourceImage();
        editWorkspaceRuntime_.ClearRecipe();
        if (!editWorkspaceRuntime_.Active()) {
            const std::wstring originalDiskPath = editWorkspaceRuntime_.ResetWorkspace();
            if (!originalDiskPath.empty()) DeleteUndoBackupFile(originalDiskPath);
            editCommitCoordinator_.Reset();
        }
        RetainDiskUndoOnSourceChange();
        // These are owner-drawn child windows. Resetting the edit state changes
        // their active appearance, but invalidating the main client does not
        // repaint the child toolbar button. Hover used to be the accidental
        // redraw trigger after navigating away from an optimized image.
        if (autoOptimizeButton_) InvalidateRect(autoOptimizeButton_, nullptr, FALSE);
    }

    std::wstring CurrentSourcePath() const {
        if (workspaceMode_ == WorkspaceMode::CompressionCompare && !compareSession_.PanePath()[0].empty()) {
            return compareSession_.PanePath()[0];
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            const std::size_t originalIndex = CompareRoleIndex(CompareRole::Original);
            if (compareSession_.PaneSourceKind()[originalIndex] == ImageLoadSourceKind::Clipboard) return {};
            return compareSession_.PanePath()[originalIndex];
        }
        if (pdfRuntime_.DocumentActive() && !pdfRuntime_.Document().path.empty()) {
            return pdfRuntime_.Document().path;
        }
        if (!files_.empty() && currentIndex_ < files_.size()) return files_[currentIndex_];
        return {};
    }

    FileIdentityRecord OwnedCheckpointIdentity(const std::wstring& backup) {
        std::lock_guard<std::mutex> lock(checkpointIdentityMutex_);
        const auto found = checkpointIdentities_.find(backup);
        return found == checkpointIdentities_.end() ? FileIdentityRecord{} : found->second.checkpointIdentity;
    }

    void RecordCleanUndoPublication(const std::wstring& path,
        const FileIdentityRecord& before, const FileIdentityRecord& committed) {
        if (!committed.valid || !committed.hasStableFileId) return;
        std::lock_guard<std::mutex> lock(checkpointIdentityMutex_);
        for (auto& entry : checkpointIdentities_) {
            auto& ownership = entry.second;
            if ((SamePath(ownership.sourcePath, path) &&
                    SameFileIdentity(ownership.sourceIdentity, before)) ||
                (SamePath(ownership.committedPath, path) &&
                    SameFileIdentity(ownership.committedIdentity, before))) {
                ownership.committedPath = path;
                ownership.committedIdentity = committed;
                // Publication is a physical fact, not acceptance by the UI owner.
                // A later stale/undelivered result cannot authorize close cleanup.
                ownership.acceptedForClose = false;
            }
        }
    }

    void AcceptUndoPublicationForClose(const std::wstring& backup, const std::wstring& path,
        const FileIdentityRecord& committed) {
        if (!committed.valid || !committed.hasStableFileId) return;
        std::lock_guard<std::mutex> lock(checkpointIdentityMutex_);
        const auto accepted = checkpointIdentities_.find(backup);
        if (accepted == checkpointIdentities_.end() ||
            !SamePath(accepted->second.committedPath, path) ||
            !SameFileIdentity(accepted->second.committedIdentity, committed)) return;
        accepted->second.ordinaryUndo = true;
        for (auto& entry : checkpointIdentities_) {
            auto& ownership = entry.second;
            if (ownership.ordinaryUndo && SamePath(ownership.committedPath, path) &&
                SameFileIdentity(ownership.committedIdentity, committed)) {
                ownership.acceptedForClose = true;
            }
        }
    }

    bool IsUndoCheckpointAcceptedForClose(const std::wstring& backup) {
        if (backup.empty()) return false;
        std::lock_guard<std::mutex> lock(checkpointIdentityMutex_);
        const auto found = checkpointIdentities_.find(backup);
        return found != checkpointIdentities_.end() && found->second.acceptedForClose;
    }

    void RetireAcceptedUndoCheckpointsOnClose() {
        // Called only after all file-operation producers have joined. This map
        // also retains accepted ordinary checkpoints evicted from UI history.
        std::vector<std::pair<std::wstring, UndoCheckpointOwnership>> candidates;
        {
            std::lock_guard<std::mutex> lock(checkpointIdentityMutex_);
            for (const auto& entry : checkpointIdentities_)
                if (entry.second.acceptedForClose) candidates.push_back(entry);
        }
        for (const auto& entry : candidates) {
            const auto& ownership = entry.second;
            const bool retired = ownership.committedSplitOutputs.empty()
                ? fasticc::FileCommitTransaction::RetireCommittedUndoCheckpoint(
                    entry.first, ownership.checkpointIdentity,
                    ownership.committedPath, ownership.committedIdentity)
                : fasticc::FileCommitTransaction::RetireCommittedUndoCheckpoint(
                    entry.first, ownership.checkpointIdentity, ownership.committedSplitOutputs);
            // A retired session checkpoint must not be turned into a new recovery
            // note when the live UI history is cleared immediately afterwards.
            for (auto& record : deletedAssetUndoStack_) {
                if (!record.sessionUndoOnly) continue;
                const auto owned = std::find_if(record.backupIdentities.begin(), record.backupIdentities.end(),
                    [&](const auto& backup) { return backup.first == entry.first &&
                        SameFileIdentity(backup.second, ownership.checkpointIdentity); });
                if (owned == record.backupIdentities.end()) continue;
                if (retired) {
                    record.files.erase(std::remove_if(record.files.begin(), record.files.end(),
                        [&](const auto& file) { return file.second == entry.first; }), record.files.end());
                    record.backupIdentities.erase(owned);
                    if (record.files.empty()) record = {};
                } else {
                    record.recoveryRequired = true;
                    record.containsUncertain = true;
                }
            }
            if (retired) {
                std::lock_guard<std::mutex> lock(checkpointIdentityMutex_);
                checkpointIdentities_.erase(entry.first);
            } else {
                fasticc::AppendDiagnosticLog(L"FILE_RECOVERY",
                    L"close cleanup retained checkpoint=" + entry.first);
            }
        }
    }

    bool AcceptSplitUndoForClose(const DeletedAssetUndoRecord& record,
        const std::vector<std::pair<std::wstring, FileIdentityRecord>>& outputs) {
        if (record.files.size() != 1u || record.backupIdentities.size() != 1u || outputs.empty() ||
            record.containsUncertain || record.unresolvedRecovery) return false;
        for (const auto& output : outputs)
            if (output.first.empty() || !output.second.valid || !output.second.hasStableFileId) return false;
        try {
            std::lock_guard<std::mutex> lock(checkpointIdentityMutex_);
            const auto found = checkpointIdentities_.find(record.files.front().second);
            if (found == checkpointIdentities_.end() || found->second.sourcePath != record.files.front().first ||
                record.backupIdentities.front().first != record.files.front().second ||
                !SameFileIdentity(found->second.checkpointIdentity, record.backupIdentities.front().second)) return false;
            found->second.committedSplitOutputs = outputs;
            found->second.acceptedForClose = true;
            return true;
        } catch (...) { return false; }
    }

    void RevokeDeletedUndoCloseAcceptance(const DeletedAssetUndoRecord& record) {
        if (record.source != DeletedAssetUndoSource::Checkpoint) return;
        std::lock_guard<std::mutex> lock(checkpointIdentityMutex_);
        for (const auto& backup : record.backupIdentities) {
            const auto found = checkpointIdentities_.find(backup.first);
            if (found != checkpointIdentities_.end() && SameFileIdentity(found->second.checkpointIdentity, backup.second))
                found->second.acceptedForClose = false;
        }
    }

    void DeleteUndoBackupFile(const std::wstring& backup) {
        const auto owned = OwnedCheckpointIdentity(backup);
        if (fasticc::FileCommitTransaction::DeleteUndoCheckpoint(backup, owned)) {
            std::lock_guard<std::mutex> lock(checkpointIdentityMutex_);
            checkpointIdentities_.erase(backup);
        }
    }

    std::wstring CreateUndoBackup(
        const std::wstring& source,
        FileIdentityRecord* sourceIdentityAfterBackup = nullptr,
        const FileIdentityRecord* expectedIdentityBeforeBackup = nullptr,
        const std::function<bool()>& shouldCancel = {},
        std::wstring* failure = nullptr) {
        if (sourceIdentityAfterBackup) *sourceIdentityAfterBackup = {};
        if (failure) failure->clear();
        const std::filesystem::path fallbackRoot =
            std::filesystem::path(fasticc::SettingsFilePath()).parent_path() / L"Undo";
        const fasticc::FileCommitBackupResult result =
            fasticc::FileCommitTransaction::CreateUndoCheckpoint(
                source, fallbackRoot.wstring(), expectedIdentityBeforeBackup, shouldCancel);
        if (!result.Succeeded()) {
            const std::wstring diagnostic = result.error + L" [stage=" + result.stage +
                L", Windows=" + std::to_wstring(result.errorCode) + L"]";
            if (failure) *failure = diagnostic;
            fasticc::AppendDiagnosticLog(L"FILE_RECOVERY", diagnostic);
            for (const auto& attempt : result.attempts) {
                fasticc::AppendDiagnosticLog(L"FILE_RECOVERY",
                    std::wstring(attempt.fallback ? L"fallback" : L"sibling/source") +
                    L" stage=" + attempt.stage + L" Windows=" + std::to_wstring(attempt.errorCode));
            }
            return {};
        }
        if (sourceIdentityAfterBackup) *sourceIdentityAfterBackup = result.sourceIdentity;
        if (result.Succeeded()) {
            std::lock_guard<std::mutex> lock(checkpointIdentityMutex_);
            UndoCheckpointOwnership ownership;
            ownership.checkpointIdentity = result.checkpointIdentity;
            ownership.sourceIdentity = result.sourceIdentity;
            ownership.sourcePath = source;
            checkpointIdentities_[result.backupPath] = std::move(ownership);
        }
        return result.backupPath;
    }


    static void DeleteDeletedAssetUndoRecord(DeletedAssetUndoRecord& record) {
        if (record.source == DeletedAssetUndoSource::NativeRecycle) {
            // Ordinary deletions belong to Windows Recycle Bin and own zero
            // physical backup copies or .qiewer_undo files. Evicting history
            // or closing the window never deletes items from Recycle Bin.
            if (record.containsUncertain || record.unresolvedRecovery) {
                for (const auto& member : record.nativeRecycleMembers) {
                    if (!member.restored) {
                        fasticc::AppendDiagnosticLog(L"FILE_RECOVERY",
                            L"native recycle record retired without full restore; original=" +
                            member.originalPath + L"; recycle=" + member.recycleFilePath);
                    }
                }
            }
            record = {};
            return;
        }
        const bool confirmedRestored = !record.recoveryRequired && !record.files.empty() &&
            std::all_of(record.files.begin(), record.files.end(), [&](const auto& entry) {
                const auto restored = std::find_if(record.restoredIdentities.begin(), record.restoredIdentities.end(),
                    [&](const auto& item) { return item.first == entry.first; });
                return restored != record.restoredIdentities.end() &&
                    SameFileIdentity(restored->second, QueryFileIdentity(entry.first));
            });
        if (record.unresolvedRecovery || !confirmedRestored) {
            // A cancelled, stale, ambiguous, or undelivered operation still
            // owns every independent checkpoint. Keep the copies and leave an
            // ordinary recovery note beside each one; the note is diagnostic,
            // never authority to delete or replay a pathname.
            const bool sessionCheckpoint = record.sessionUndoOnly && !record.recoveryRequired &&
                !record.containsUncertain && !record.unresolvedRecovery;
            if (!sessionCheckpoint) for (const auto& entry : record.files) {
                if (entry.second.empty()) continue;
                std::wstring note = L"Qiewer retained delete recovery\r\nOriginal=" + entry.first +
                    L"\r\nBackup=" + entry.second + L"\r\n";
                for (const auto& path : record.recoveryPaths)
                    note += L"RetainedObject=" + path + L"\r\n";
                if (record.unresolvedRecovery)
                    note += L"Unresolved=true\r\n";
                std::vector<std::uint8_t> bytes(2u + note.size() * sizeof(wchar_t));
                bytes[0] = 0xffu;
                bytes[1] = 0xfeu;
                std::memcpy(bytes.data() + 2u, note.data(), note.size() * sizeof(wchar_t));
                const std::wstring notePath = entry.second + L".recovery.txt";
                HANDLE noteFile = CreateFileW(notePath.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                    nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_WRITE_THROUGH, nullptr);
                if (noteFile != INVALID_HANDLE_VALUE) {
                    DWORD written = 0u;
                    if (WriteFile(noteFile, bytes.data(), static_cast<DWORD>(bytes.size()), &written, nullptr) &&
                        written == bytes.size()) (void)FlushFileBuffers(noteFile);
                    CloseHandle(noteFile);
                }
                fasticc::AppendDiagnosticLog(L"DELETE_RECOVERY", note);
            }
            for (const auto& entry : record.files) {
                if (!entry.second.empty())
                    fasticc::AppendDiagnosticLog(L"FILE_RECOVERY",
                        L"unresolved Undo retained checkpoint=" + entry.second +
                        L"; original=" + entry.first);
            }
        } else {
            for (const auto& entry : record.files) {
                const auto owned = std::find_if(record.backupIdentities.begin(),
                    record.backupIdentities.end(),
                    [&](const auto& item) { return item.first == entry.second; });
                if (owned != record.backupIdentities.end()) {
                    if (!fasticc::FileCommitTransaction::DeleteUndoCheckpoint(entry.second, owned->second)) {
                        fasticc::AppendDiagnosticLog(L"FILE_RECOVERY",
                            L"checkpoint cleanup refused or failed=" + entry.second);
                    }
                } else if (!entry.second.empty()) {
                    fasticc::AppendDiagnosticLog(L"FILE_RECOVERY",
                        L"checkpoint identity unavailable; retained=" + entry.second);
                }
            }
        }
        record.files.clear();
        record.backupIdentities.clear();
        record.restoredIdentities.clear();
        record.nativeRecycleMembers.clear();
        record.browseRestoreContext = {};
        record.unresolvedRecovery = false;
        record.displayPath.clear();
        record.wasCurrentNormalPhoto = false;
        record.fromThumbnailSelection = false;
        record.thumbnailDirectory.clear();
        record.recoveryRequired = false;
        record.containsUncertain = false;
        record.recoveryPaths.clear();
        record.actionSequence = 0u;
        record.sessionUndoOnly = false;
        record.source = DeletedAssetUndoSource::Checkpoint;
    }

    static void RestoreDeletedAssetUndoMembers(
        DeletedAssetUndoAsyncResult& result,
        const std::function<bool()>& cancelled,
        const fasticc::FileCommitTransaction::ControlledRestoreInvokeHook& controlledNativeHook = {}) {
        result.restoredThisPass.clear();
        const auto setFailure = [&](DWORD error) {
            if (result.error == ERROR_SUCCESS) result.error = error;
            result.record.containsUncertain = true;
        };
        if (result.record.source == DeletedAssetUndoSource::NativeRecycle) {
            for (auto& member : result.record.nativeRecycleMembers) {
                if (cancelled()) {
                    setFailure(ERROR_CANCELLED);
                    break;
                }
                if (member.restored || member.permanentlyUnavailable) continue;
                fasticc::FileCommitNativeRecycleItem item{};
                item.originalPath = member.originalPath;
                item.originalIdentity = member.originalIdentity;
                item.recycleItemIdList = member.recycleItemIdList;
                item.recycleFilePath = member.recycleFilePath;
                item.recycleIdentity = member.recycleIdentity;
                item.recycleDisplayName = member.recycleDisplayName;
                const fasticc::FileCommitNativeRestoreResult restoreRes =
                    (ControlledGuiValidationMode() && controlledNativeHook)
                    ? fasticc::FileCommitTransaction::RestoreNativeRecycledSourceForControlledTest(
                        item, controlledNativeHook, cancelled)
                    : fasticc::FileCommitTransaction::RestoreNativeRecycledSource(
                        item, nullptr, cancelled);
                if (restoreRes.restored) {
                    member.restored = true;
                    member.lastErrorCode = ERROR_SUCCESS;
                    member.lastError.clear();
                    result.record.restoredIdentities.emplace_back(
                        member.originalPath, restoreRes.restoredIdentity);
                    result.restoredThisPass.emplace_back(
                        member.originalPath, restoreRes.restoredIdentity);
                } else {
                    const DWORD code = restoreRes.errorCode != ERROR_SUCCESS
                        ? restoreRes.errorCode : ERROR_GEN_FAILURE;
                    member.lastErrorCode = code;
                    member.lastError = restoreRes.error;
                    if (code == ERROR_FILE_NOT_FOUND || code == ERROR_INVALID_DATA) {
                        member.permanentlyUnavailable = true;
                    }
                    setFailure(code);
                }
            }
            const bool allRestored = !result.record.nativeRecycleMembers.empty() &&
                std::all_of(
                    result.record.nativeRecycleMembers.begin(),
                    result.record.nativeRecycleMembers.end(),
                    [](const NativeRecycleUndoMember& member) { return member.restored; });
            result.success = result.error == ERROR_SUCCESS && allRestored;
            result.record.unresolvedRecovery = !allRestored;
            if (result.success) result.record.containsUncertain = false;
            return;
        }
        for (const auto& entry : result.record.files) {
            if (cancelled()) {
                setFailure(ERROR_CANCELLED);
                break;
            }
            const auto alreadyRestored = std::find_if(
                result.record.restoredIdentities.begin(), result.record.restoredIdentities.end(),
                [&](const auto& item) { return item.first == entry.first; });
            if (alreadyRestored != result.record.restoredIdentities.end()) {
                if (!SameFileIdentity(alreadyRestored->second,
                        QueryFileIdentity(entry.first, false))) {
                    setFailure(ERROR_INVALID_DATA);
                }
                continue;
            }
            if (entry.first.empty() || entry.second.empty() ||
                GetFileAttributesW(entry.second.c_str()) == INVALID_FILE_ATTRIBUTES) {
                setFailure(ERROR_FILE_NOT_FOUND);
                continue;
            }
            if (GetFileAttributesW(entry.first.c_str()) != INVALID_FILE_ATTRIBUTES) {
                // A later external occupant blocks only this member; other
                // missing destinations remain eligible for independent restore.
                setFailure(ERROR_ALREADY_EXISTS);
                continue;
            }
            const std::filesystem::path parent = std::filesystem::path(entry.first).parent_path();
            if (!parent.empty() && GetFileAttributesW(parent.c_str()) == INVALID_FILE_ATTRIBUTES) {
                setFailure(ERROR_PATH_NOT_FOUND);
                continue;
            }
            const auto owned = std::find_if(result.record.backupIdentities.begin(),
                result.record.backupIdentities.end(),
                [&](const auto& item) { return item.first == entry.second; });
            if (owned == result.record.backupIdentities.end() ||
                !owned->second.valid || !owned->second.hasStableFileId) {
                setFailure(ERROR_INVALID_DATA);
                continue;
            }
            const auto published = result.record.discoveredRecovery
                ? fasticc::FileCommitTransaction::RestoreRecoveredCheckpoint(
                    *result.record.discoveredRecovery, owned->second)
                : fasticc::FileCommitTransaction::RestoreCheckpointNew(
                    entry.second, entry.first, owned->second);
            if (!published.committed || !published.committedIdentity.valid ||
                !published.committedIdentity.hasStableFileId) {
                if (!published.recoveryPath.empty())
                    result.record.recoveryPaths.push_back(published.recoveryPath);
                setFailure(published.errorCode != ERROR_SUCCESS
                    ? published.errorCode : ERROR_GEN_FAILURE);
                continue;
            }
            const FileIdentityRecord afterPublish = QueryFileIdentity(entry.first, false);
            if (!SameFileIdentity(published.committedIdentity, afterPublish)) {
                // The publication already happened, but a post-publish identity
                // change is not proof that this worker owns the visible object.
                setFailure(ERROR_INVALID_DATA);
                continue;
            }
            result.record.restoredIdentities.emplace_back(entry.first, afterPublish);
            result.restoredThisPass.emplace_back(entry.first, afterPublish);
            result.record.unresolvedRecovery = true;
        }
        result.success = result.error == ERROR_SUCCESS &&
            result.record.restoredIdentities.size() == result.record.files.size();
        if (!result.success) result.record.containsUncertain = true;
    }

    static void PreserveDeleteRecoveryOnPartialRecycle(
        DeletedAssetUndoRecord& record, std::wstring& error) {
        if (record.source == DeletedAssetUndoSource::NativeRecycle) {
            for (const auto& member : record.nativeRecycleMembers) {
                if (member.restored) continue;
                fasticc::AppendDiagnosticLog(L"FILE_RECOVERY",
                    L"native recycle retain original=" + member.originalPath +
                    L"; recycle=" + member.recycleFilePath);
            }
            return;
        }
        // Pathname existence cannot prove the authorized object survived a
        // source-removal attempt. Unknown/partial results retain checkpoints.
        if (record.files.empty()) return;
        record.unresolvedRecovery = true;
        error += L"\n\n原图处置结果未确认；独立备份已保留供人工恢复：";
        for (const auto& entry : record.files) {
            if (entry.second.empty()) continue;
            error += L"\n" + entry.second;
            fasticc::AppendDiagnosticLog(L"FILE_RECOVERY",
                L"original=" + entry.first + L"; checkpoint=" + entry.second);
        }
    }

    void ClearDeletedAssetUndoHistory() {
        for (DeletedAssetUndoRecord& record : deletedAssetUndoStack_) {
            DeleteDeletedAssetUndoRecord(record);
        }
        deletedAssetUndoStack_.clear();
    }

    bool PrepareDeletedAssetUndoRecord(
        const std::vector<std::wstring>& paths,
        const std::wstring& displayPath,
        bool wasCurrentNormalPhoto,
        DeletedAssetUndoRecord& record,
        const FileIdentityRecord* expectedDisplayIdentity = nullptr,
        std::vector<std::pair<std::wstring, FileIdentityRecord>>* identitiesAfterBackup = nullptr,
        const std::function<bool()>& shouldCancel = {},
        const std::vector<std::pair<std::wstring, FileIdentityRecord>>* capturedMembers = nullptr,
        std::wstring* failure = nullptr) {
        if (failure) failure->clear();
        const auto memberFailure = [&](const std::wstring& path, const std::wstring& detail) {
            if (failure) *failure = L"成员 " + std::to_wstring(
                static_cast<std::size_t>(std::find(paths.begin(), paths.end(), path) - paths.begin()) + 1u) +
                L"（" + std::filesystem::path(path).filename().wstring() + L"）：" + detail;
        };
        record = {};
        record.displayPath = displayPath;
        record.wasCurrentNormalPhoto = wasCurrentNormalPhoto;
        record.files.reserve(paths.size());
        std::vector<FileIdentityRecord> selectedObjects;
        for (const std::wstring& original : paths) {
            if (original.empty() || GetFileAttributesW(original.c_str()) == INVALID_FILE_ATTRIBUTES ||
                (shouldCancel && shouldCancel())) {
                memberFailure(original, L"源不存在、不可访问或准备已取消。");
                DeleteDeletedAssetUndoRecord(record);
                return false;
            }
            const FileIdentityRecord* expected = expectedDisplayIdentity &&
                SamePath(original, displayPath) ? expectedDisplayIdentity : nullptr;
            if (capturedMembers) {
                const auto member = std::find_if(capturedMembers->begin(), capturedMembers->end(),
                    [&](const auto& item) { return SamePath(item.first, original); });
                if (member == capturedMembers->end() || !member->second.valid ||
                    !member->second.hasStableFileId ||
                    (expected && !SameFileIdentity(*expected, member->second))) {
                    memberFailure(original, L"捕获的源成员身份缺失或已变化。");
                    DeleteDeletedAssetUndoRecord(record);
                    return false;
                }
                expected = &member->second;
            }
            const FileIdentityRecord selected = expected ? *expected : QueryFileIdentity(original, false);
            if (!selected.valid || !selected.hasStableFileId) {
                memberFailure(original, L"无法确认稳定的源成员身份。");
                DeleteDeletedAssetUndoRecord(record);
                return false;
            }
            if (std::any_of(selectedObjects.begin(), selectedObjects.end(),
                    [&](const auto& prior) { return prior.volumeSerialNumber == selected.volumeSerialNumber &&
                        prior.fileIndex == selected.fileIndex; })) continue;
            selectedObjects.push_back(selected);
            FileIdentityRecord afterBackup{};
            std::wstring backupFailure;
            const std::wstring backup = CreateUndoBackup(original, &afterBackup, expected,
                shouldCancel, &backupFailure);
            if (backup.empty()) {
                memberFailure(original, backupFailure);
                DeleteDeletedAssetUndoRecord(record);
                return false;
            }
            record.files.emplace_back(original, backup);
            const FileIdentityRecord backupIdentity = OwnedCheckpointIdentity(backup);
            if (!backupIdentity.valid || !backupIdentity.hasStableFileId) {
                memberFailure(original, L"撤销副本身份不可用，原文件保留。");
                DeleteDeletedAssetUndoRecord(record);
                return false;
            }
            record.backupIdentities.emplace_back(backup, backupIdentity);
            if (identitiesAfterBackup) identitiesAfterBackup->emplace_back(original, afterBackup);
        }
        if (record.files.empty()) {
            DeleteDeletedAssetUndoRecord(record);
            return false;
        }
        return true;
    }

    void PushDeletedAssetUndoRecord(DeletedAssetUndoRecord&& record) {
        if (!record.HasRestorableMembers() && record.files.empty()) return;
        // Delivery ends in-flight retention, but bounded UI history eviction
        // still cannot discharge an un-restored physical checkpoint. Cleanup
        // requires verified restoration; durable mappings remain discoverable.
        record.recoveryRequired = record.containsUncertain;
        record.actionSequence = ++undoActionSequence_;
        deletedAssetUndoStack_.push_back(std::move(record));
        const std::size_t limit = static_cast<std::size_t>(fasticc::runtime::kUndoSteps);
        while (deletedAssetUndoStack_.size() > limit) {
            DeleteDeletedAssetUndoRecord(deletedAssetUndoStack_.front());
            deletedAssetUndoStack_.pop_front();
        }
        // A new destructive action starts a new history branch just like an
        // ordinary edit command. Never leave a redo entry that predates deletion.
        ClearSnapshotDeque(redoStack_);
    }

    bool UndoLastDeletedAsset() {
        DrainDeletedAssetUndoChannel(false);
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        if (deletedAssetUndoBusy_ || deletedAssetUndoStack_.empty()) return false;
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动删除撤销结果通知", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        ResetDeleteVisualState();
        DeletedAssetUndoRecord record = std::move(deletedAssetUndoStack_.back());
        deletedAssetUndoStack_.pop_back();
        if (record.source == DeletedAssetUndoSource::NativeRecycle && !record.HasRestorableMembers()) {
            if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
            ShowToast(L"回收站中的文件已不存在，无法撤销删除", fasticc::UiToastKind::WarningOrError);
            UpdateToolbarState();
            InvalidateImageViewport();
            return false;
        }
        // A restore in flight owns recovery again. Its old successful-removal
        // receipt can no longer authorize normal-close consumption.
        RevokeDeletedUndoCloseAcceptance(record);
        // Until the async result is delivered, retain every checkpoint. A
        // stale, cancelled or undelivered completion may already have
        // published one or more restored files and must keep those pairs
        // available for the existing recovery-note path.
        record.recoveryRequired = true;
        const bool isNativeRecycle = record.source == DeletedAssetUndoSource::NativeRecycle;
        const auto controlledHook = ControlledGuiValidationMode()
            ? controlledNativeRestoreHook_
            : fasticc::FileCommitTransaction::ControlledRestoreInvokeHook{};
        auto pendingRecord = std::make_shared<DeletedAssetUndoRecord>(std::move(record));
        deletedAssetUndoBusy_ = true;
        const std::uint64_t generation = ++deletedAssetUndoGeneration_;
        BeginOverlayLease(fasticc::OverlayLeaseKind::UndoRestore, generation,
            isNativeRecycle ? L"正在从回收站恢复图片…" : L"正在恢复删除的图片…");
        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back(
                [this, generation, pendingRecord, controlledHook]() mutable {
                    std::unique_ptr<DeletedAssetUndoAsyncResult> result;
                    bool restoreAttempted = false;
                    const auto preserveUndeliverableUndo = [this, generation](
                        DeletedAssetUndoRecord& rec, bool attempted) {
                        if (rec.source == DeletedAssetUndoSource::Checkpoint) {
                            std::wstring diagnostic;
                            PreserveDeleteRecoveryOnPartialRecycle(rec, diagnostic);
                        }
                        if (!shuttingDown_.load(std::memory_order_acquire) &&
                            deletedAssetUndoGeneration_.load(std::memory_order_acquire) == generation) {
                            if (rec.HasRestorableMembers() || !rec.files.empty()) {
                                rec.recoveryRequired = true;
                                if (attempted) rec.containsUncertain = true;
                                std::lock_guard<std::mutex> lock(deletedAssetUndoFallbackMutex_);
                                deletedAssetUndoFallbackRecord_.emplace(std::move(rec));
                                deletedAssetUndoFallbackGeneration_ = generation;
                                deletedAssetUndoFallbackAttemptedRestore_ = attempted;
                            }
                            deletedAssetUndoTerminalFailure_.store(generation, std::memory_order_release);
                        }
                    };
                    try {
                        fasticc::PrepareCurrentThreadCrashDiagnostics();
                        fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Background);
                        if (ControlledGuiValidationMode() &&
                            controlledThrowDeletedAssetUndoBeforeRestore_.load(std::memory_order_acquire)) {
                            throw std::runtime_error("controlled undo pre-restore exception");
                        }
                        result = std::make_unique<DeletedAssetUndoAsyncResult>();
                        result->generation = generation;
                        result->record = std::move(*pendingRecord);
                        result->record.recoveryRequired = true;
                        FileCommitActivity commitActivity(
                            activeFileCommitCount_, fileCommitActivityRevision_, shuttingDown_, fileCommitAdmissionMutex_);
                        auto cancelled = [this, generation]() {
                            return shuttingDown_.load(std::memory_order_acquire) ||
                                deletedAssetUndoGeneration_.load(std::memory_order_acquire) != generation;
                        };
                        if (!commitActivity.Allowed() || cancelled()) {
                            result->error = ERROR_CANCELLED;
                            result->record.containsUncertain = true;
                        } else {
                            restoreAttempted = true;
                            RestoreDeletedAssetUndoMembers(*result, cancelled, controlledHook);
                        }
                        // Partial success retains remaining records; no path-based rollback.
                        const HWND owner = hwnd_;
                        const bool admissionAllowed = !(ControlledGuiValidationMode() &&
                            controlledFailDeletedAssetUndoAdmission_.load(std::memory_order_acquire));
                        const auto publication = admissionAllowed
                            ? deletedAssetUndoMailbox_.PublishRetained(std::move(result),
                                [this, owner](std::uintptr_t id) {
                                    return ControlledN09PostAllowed() && owner && PostMessageW(
                                        owner, kMessageDeletedAssetUndoReady, 0, static_cast<LPARAM>(id));
                                })
                            : fasticc::UiPayloadMailbox<DeletedAssetUndoAsyncResult>::PublishResult{};
                        if (publication.id == 0u) {
                            if (result) preserveUndeliverableUndo(result->record, restoreAttempted);
                            else if (pendingRecord) preserveUndeliverableUndo(*pendingRecord, restoreAttempted);
                        }
                    } catch (...) {
                        if (result) preserveUndeliverableUndo(result->record, restoreAttempted);
                        else if (pendingRecord) preserveUndeliverableUndo(*pendingRecord, restoreAttempted);
                    }
                });
        } catch (...) {
            deletedAssetUndoBusy_ = false;
            CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::UndoRestore, generation);
            if (pendingRecord && (pendingRecord->HasRestorableMembers() || !pendingRecord->files.empty())) {
                deletedAssetUndoStack_.push_back(std::move(*pendingRecord));
            }
            if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
            ShowToast(L"无法启动删除撤销任务", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        UpdateToolbarState();
        InvalidateImageViewport();
        return true;
    }

    void ApplyNativeUndoThumbnailRestore(
        const DeletedAssetUndoRecord& record,
        const std::vector<std::pair<std::wstring, FileIdentityRecord>>& restoredThisPass,
        const std::wstring& preferredTarget) {
        if (restoredThisPass.empty() || !record.browseRestoreContext.valid) return;
        const std::wstring committedThumbDir = ThumbnailCommittedDirectory();
        if (committedThumbDir.empty() || !SamePath(committedThumbDir, record.browseRestoreContext.folderPath)) return;
        for (const auto& [restoredPath, identity] : restoredThisPass) {
            (void)identity;
            if (restoredPath.empty()) continue;
            const auto key = LogicalCacheKey(restoredPath);
            const bool alreadyListed = std::any_of(
                normalThumbnailBrowseFiles_.begin(), normalThumbnailBrowseFiles_.end(),
                [&](const std::wstring& existing) { return LogicalCacheKey(existing) == key; });
            if (!alreadyListed) {
                const std::size_t insertIdx = ComputeBrowseRestoreInsertIndex(
                    normalThumbnailBrowseFiles_, restoredPath, &record.browseRestoreContext,
                    std::nullopt, false);
                normalThumbnailBrowseFiles_.insert(
                    normalThumbnailBrowseFiles_.begin() + static_cast<std::ptrdiff_t>(insertIdx),
                    restoredPath);
            }
        }
        InvalidateNormalThumbnailBrowserCandidateCache();
        if (!preferredTarget.empty() && normalThumbnailBrowserState_.visible) {
            const auto candidates = ThumbnailInputCandidates();
            const auto targetKey = LogicalCacheKey(preferredTarget);
            for (std::size_t i = 0u; i < candidates.size(); ++i) {
                if (LogicalCacheKey(candidates[i]) == targetKey) {
                    normalThumbnailSelection_.clear();
                    normalThumbnailSelection_.push_back(candidates[i]);
                    normalThumbnailSelectionAnchor_ = i;
                    break;
                }
            }
        }
    }

    void HandleDeletedAssetUndoReady(DeletedAssetUndoAsyncResult* rawResult) {
        std::unique_ptr<DeletedAssetUndoAsyncResult> result(rawResult);
        if (!result) return;
        if (result->generation != deletedAssetUndoGeneration_.load()) {
            std::wstring diagnostic;
            PreserveDeleteRecoveryOnPartialRecycle(result->record, diagnostic);
            DeleteDeletedAssetUndoRecord(result->record);
            return;
        }
        std::uint64_t expectedFallback = result->generation;
        deletedAssetUndoTerminalFailure_.compare_exchange_strong(expectedFallback, 0u, std::memory_order_acq_rel);
        {
            std::lock_guard<std::mutex> lock(deletedAssetUndoFallbackMutex_);
            if (deletedAssetUndoFallbackGeneration_ == result->generation) {
                deletedAssetUndoFallbackRecord_.reset();
                deletedAssetUndoFallbackGeneration_ = 0u;
                deletedAssetUndoFallbackAttemptedRestore_ = false;
            }
        }
        deletedAssetUndoBusy_ = false;
        ResetDeleteVisualState();
        CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::UndoRestore, result->generation);

        if (result->record.source == DeletedAssetUndoSource::NativeRecycle) {
            std::vector<std::wstring> restoredPaths;
            restoredPaths.reserve(result->restoredThisPass.size());
            for (const auto& entry : result->restoredThisPass) {
                SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, entry.first.c_str(), nullptr);
                restoredPaths.push_back(entry.first);
            }
            if (!restoredPaths.empty()) {
                InvalidateCachedPaths(restoredPaths, false);
            }
            const bool anyRestored = !result->restoredThisPass.empty();
            std::wstring restoreTarget = result->record.displayPath;
            if (anyRestored && std::none_of(result->restoredThisPass.begin(), result->restoredThisPass.end(),
                    [&](const auto& item) { return SamePath(item.first, restoreTarget); })) {
                restoreTarget = result->restoredThisPass.front().first;
            }
            if (anyRestored) {
                ApplyNativeUndoThumbnailRestore(result->record, result->restoredThisPass, restoreTarget);
                const std::wstring activeFolder = ActiveBrowseDirectoryPath();
                const std::wstring restoreFolder = result->record.browseRestoreContext.valid
                    ? result->record.browseRestoreContext.folderPath
                    : std::filesystem::path(restoreTarget).parent_path().wstring();
                const bool sameFolder = !activeFolder.empty() && !restoreFolder.empty() &&
                    SamePath(activeFolder, restoreFolder);
                const bool sameMode = workspaceMode_ == WorkspaceMode::Normal &&
                    !folderBrowse_.InitialPathResolvePending();
                if (sameFolder && sameMode) {
                    const std::wstring currentPath = CurrentSourcePath();
                    const std::wstring anchorPath = currentPath.empty() ? restoreTarget : currentPath;
                    const bool reconciled = ApplyVerifiedBrowseChange(
                        anchorPath, {}, result->restoredThisPass, restoreTarget,
                        &result->record.browseRestoreContext, false);
                    if (reconciled && !dirty_ && CanReplaceCurrentSource() &&
                        (!normalThumbnailBrowserState_.visible || result->record.wasCurrentNormalPhoto ||
                         result->record.fromThumbnailSelection)) {
                        ResetDeleteVisualState();
                        ResetEditSession();
                        LoadCurrent();
                    } else if (!reconciled && !dirty_ && CanReplaceCurrentSource() &&
                               !restoreTarget.empty()) {
                        if (const auto existingIdx = NavigationIndexForPath(restoreTarget)) {
                            currentIndex_ = *existingIdx;
                            if (!normalThumbnailBrowserState_.visible ||
                                result->record.wasCurrentNormalPhoto ||
                                result->record.fromThumbnailSelection) {
                                ResetDeleteVisualState();
                                ResetEditSession();
                                LoadCurrent();
                            }
                        }
                        folderBrowse_.SetPendingFolderPath(restoreTarget);
                        folderBrowse_.SetFolderRefreshInProgress(true);
                        const std::uint64_t undoScanGen = folderBrowse_.NextScanGeneration();
                        QueueFolderScan(restoreTarget, undoScanGen, true, true);
                    }
                }
            }

            if (result->success) {
                DeleteDeletedAssetUndoRecord(result->record);
                ClearSnapshotDeque(redoStack_);
                ShowToast(L"已撤销删除", fasticc::UiToastKind::ActionSuccess);
            } else {
                const DWORD err = result->error;
                const bool hasRemaining = result->record.HasRestorableMembers();
                if (hasRemaining) {
                    result->record.recoveryRequired = true;
                    deletedAssetUndoStack_.push_back(std::move(result->record));
                } else {
                    DeleteDeletedAssetUndoRecord(result->record);
                }
                if (!shuttingDown_.load()) {
                    std::wstring toastMessage;
                    if (anyRestored) {
                        if (err == ERROR_ALREADY_EXISTS) {
                            toastMessage = L"部分删除已撤销 · 原位置已有同名文件";
                        } else if (err == ERROR_FILE_NOT_FOUND || err == ERROR_INVALID_DATA) {
                            toastMessage = L"部分删除已撤销 · 回收站中部分文件已不存在";
                        } else {
                            toastMessage = L"部分删除已撤销";
                        }
                    } else if (err == ERROR_FILE_NOT_FOUND || err == ERROR_INVALID_DATA) {
                        toastMessage = L"回收站中的文件已不存在，无法撤销删除";
                    } else if (err == ERROR_ALREADY_EXISTS) {
                        toastMessage = L"原位置已有同名文件，无法恢复";
                    } else if (err == ERROR_PATH_NOT_FOUND) {
                        toastMessage = L"原文件夹已不存在，无法撤销删除";
                    } else if (err == ERROR_CANCELLED) {
                        toastMessage = L"已取消删除撤销";
                    } else {
                        toastMessage = L"无法从回收站恢复删除的文件";
                    }
                    ShowToast(toastMessage, fasticc::UiToastKind::WarningOrError);
                }
            }
            UpdateToolbarState();
            InvalidateImageViewport();
            return;
        }

        if (result->success) {
            for (const auto& item : result->record.restoredIdentities) {
                if (!SameFileIdentity(item.second, QueryFileIdentity(item.first))) {
                    result->success = false;
                    result->error = ERROR_INVALID_DATA;
                    break;
                }
            }
        }
        if (!result->success) {
            const bool partial = !result->record.restoredIdentities.empty();
            const bool displayWasRestored = std::any_of(
                result->record.restoredIdentities.begin(), result->record.restoredIdentities.end(),
                [&](const auto& entry) {
                    return entry.first == result->record.displayPath &&
                        SameFileIdentity(entry.second, QueryFileIdentity(entry.first, false));
                });
            std::vector<std::wstring> partialRestoredPaths;
            for (const auto& entry : result->record.restoredIdentities) {
                if (SameFileIdentity(entry.second, QueryFileIdentity(entry.first, false))) {
                    SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, entry.first.c_str(), nullptr);
                    partialRestoredPaths.push_back(entry.first);
                }
            }
            InvalidateCachedPaths(partialRestoredPaths, false);
            std::wstring refreshTarget = result->record.wasCurrentNormalPhoto
                ? result->record.displayPath : CurrentSourcePath();
            if (displayWasRestored) refreshTarget = result->record.displayPath;
            if (refreshTarget.empty()) refreshTarget = result->record.displayPath;
            result->record.recoveryRequired = true;
            result->record.containsUncertain = true;
            result->record.unresolvedRecovery = true;
            if (!result->record.files.empty())
                deletedAssetUndoStack_.push_back(std::move(result->record));
            if (partial && !refreshTarget.empty() && !shuttingDown_.load()) {
                folderBrowse_.SetPendingFolderPath(refreshTarget);
                folderBrowse_.SetFolderRefreshInProgress(true);
                const std::uint64_t undoScanGen = folderBrowse_.NextScanGeneration();
                BeginOverlayLease(fasticc::OverlayLeaseKind::FolderRefresh, undoScanGen,
                    L"正在恢复删除的图片…");
                QueueFolderScan(refreshTarget, undoScanGen, true, true);
            }
            if (!shuttingDown_.load()) {
                std::wstring message;
                if (result->error == ERROR_ALREADY_EXISTS) {
                    message = L"原位置已经出现新的同名文件，本次删除撤销未恢复文件。";
                } else if (result->error == ERROR_PATH_NOT_FOUND) {
                    message = L"原文件夹已经不存在，本次删除撤销未恢复文件。";
                } else if (result->error == ERROR_FILE_NOT_FOUND) {
                    message = L"删除撤销点已经不可用，本次撤销未恢复文件。";
                } else {
                    message = L"无法恢复删除的文件。错误代码：" +
                        std::to_wstring(static_cast<unsigned long>(result->error));
                }
                if (partial) message += L"\n部分成员已恢复，剩余备份保留供重试。";
                ShowCenteredMessageBox(hwnd_, message.c_str(), L"Qiewer", MB_OK | MB_ICONWARNING);
            }
            UpdateToolbarState();
            InvalidateImageViewport();
            return;
        }
        const bool partial = result->record.restoredIdentities.size() < result->record.files.size();
        const bool displayWasRestored = std::any_of(
            result->record.restoredIdentities.begin(), result->record.restoredIdentities.end(),
            [&](const auto& entry) { return entry.first == result->record.displayPath; });
        std::vector<std::wstring> restoredPaths;
        restoredPaths.reserve(result->record.restoredIdentities.size());
        for (const auto& entry : result->record.restoredIdentities) {
            SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, entry.first.c_str(), nullptr);
            restoredPaths.push_back(entry.first);
        }
        InvalidateCachedPaths(restoredPaths, false);
        std::wstring refreshTarget = result->record.wasCurrentNormalPhoto
            ? result->record.displayPath : CurrentSourcePath();
        if (displayWasRestored) refreshTarget = result->record.displayPath;
        if (refreshTarget.empty()) refreshTarget = result->record.displayPath;
        result->record.unresolvedRecovery = false; // all published IDs verified
        result->record.recoveryRequired = false;
        if (result->record.discoveredRecovery) {
            // Explicit restart recovery keeps its independent evidence; only
            // the validated transaction may discharge its mapping/journal.
            result->record.files.clear();
            result->record.backupIdentities.clear();
        }
        const auto restoredVersions = result->record.restoredIdentities;
        const auto restoreContext = result->record.browseRestoreContext;
        DeleteDeletedAssetUndoRecord(result->record);
        ClearSnapshotDeque(redoStack_);
        const auto currentPath = CurrentSourcePath();
        const bool reconciled = !partial && !dirty_ && CanReplaceCurrentSource() &&
            ApplyVerifiedBrowseChange(
                currentPath.empty() ? refreshTarget : currentPath, {}, restoredVersions, refreshTarget,
                restoreContext.valid ? &restoreContext : nullptr, false);
        if (reconciled) {
            ResetEditSession();
            LoadCurrent();
        } else if (!refreshTarget.empty()) {
            folderBrowse_.SetPendingFolderPath(refreshTarget);
            folderBrowse_.SetFolderRefreshInProgress(true);
            const std::uint64_t undoScanGen = folderBrowse_.NextScanGeneration();
            BeginOverlayLease(fasticc::OverlayLeaseKind::FolderRefresh, undoScanGen, L"正在恢复删除的图片…");
            QueueFolderScan(refreshTarget, undoScanGen, true, true);
        }
        if (partial && !shuttingDown_.load()) {
            std::wstring message = L"部分删除撤销已完成；其余成员仍保留在撤销历史中。";
            if (result->error == ERROR_ALREADY_EXISTS)
                message += L"\n部分原位置已有新的同名文件。";
            else if (result->error == ERROR_PATH_NOT_FOUND)
                message += L"\n部分原文件夹已经不存在。";
            else if (result->error == ERROR_FILE_NOT_FOUND)
                message += L"\n部分删除撤销点已经不可用。";
            ShowCenteredMessageBox(hwnd_, message.c_str(), L"部分删除撤销", MB_OK | MB_ICONWARNING);
        } else if (!partial) {
            ShowToast(L"已撤销删除", fasticc::UiToastKind::ActionSuccess);
        }
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void DeleteSnapshotBackup(EditSnapshot& snapshot) {
        if (!snapshot.backupPath.empty()) {
            // UI-history retirement cannot discharge recovery. Normal close
            // separately consumes only clean publications accepted by this owner.
            fasticc::AppendDiagnosticLog(L"FILE_RECOVERY", L"checkpoint retained=" + snapshot.backupPath);
            snapshot.backupPath.clear();
            snapshot.originalPath.clear();
        }
        snapshot.replacementPath.clear();
        snapshot.removeReplacementOnUndo = false;
        snapshot.originalRemovedByCommit = false;
        snapshot.committedIdentity = {};
        snapshot.committedFingerprint = 0u;
        snapshot.hasCommittedFingerprint = false;
    }

    void ClearSnapshotDeque(std::deque<EditSnapshot>& snapshots) {
        for (EditSnapshot& snapshot : snapshots) {
            DeleteSnapshotBackup(snapshot);
        }
        snapshots.clear();
    }

    void ClearEditHistory() {
        DisarmFlipToggle();
        ClearSnapshotDeque(undoStack_);
        ClearSnapshotDeque(redoStack_);
        ClearSnapshotDeque(inactiveDiskUndo_);
    }

    void RetainDiskUndoOnSourceChange() {
        DisarmFlipToggle();
        ClearSnapshotDeque(redoStack_);
        // Move only confirmed in-place saves. A preview, a conversion or an
        // unacknowledged publication must never follow a different document.
        for (auto& step : undoStack_) {
            if (step.imageMatchesSource && !step.dirty && step.recipe.Empty() &&
                !step.originalPath.empty() && step.replacementPath.empty() &&
                !step.removeReplacementOnUndo && !step.originalRemovedByCommit &&
                step.committedIdentity.hasStableFileId && step.backupIdentity.hasStableFileId &&
                IsUndoCheckpointAcceptedForClose(step.backupPath)) {
                inactiveDiskUndo_.push_back(std::move(step));
            } else {
                DeleteSnapshotBackup(step);
            }
        }
        undoStack_.clear();
    }

    bool ResumeDiskUndoForDisplayedSource(std::uint64_t deleteSequence) {
        if (inactiveDiskUndo_.empty() || !undoStack_.empty() ||
            workspaceMode_ != WorkspaceMode::Normal || editWorkspaceRuntime_.Active() ||
            dirty_ || !CurrentRasterMatchesNavigationTarget()) return true;
        const auto& path = displayedSourceIdentityPath_;
        const auto step = std::find_if(inactiveDiskUndo_.rbegin(), inactiveDiskUndo_.rend(),
            [&](const EditSnapshot& candidate) {
                return SamePath(candidate.originalPath, path) &&
                    fasticc::MatchesStableFileIdentity(candidate.committedIdentity, displayedSourceIdentity_);
            });
        if (step == inactiveDiskUndo_.rend() || deleteSequence > step->actionSequence) return true;
        // Cached frames can predate a replacement while away. Revalidate on
        // explicit Undo, never with a synchronous file probe on every tap.
        if (!fasticc::MatchesStableFileIdentity(step->committedIdentity,
                QueryFileIdentity(path, fasticc::FileIdentityQuerySite::WriteBoundary))) {
            ShowToast(L"文件版本已变化或暂时无法读取，未执行撤销", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        undoStack_.push_back(std::move(*step));
        inactiveDiskUndo_.erase(std::prev(step.base()));
        return true;
    }

    static size_t SnapshotImageBytes(const EditSnapshot& snapshot) {
        std::unordered_set<const DecodedImage*> seen;
        size_t total = 0;
        const auto add = [&](const std::shared_ptr<DecodedImage>& image) {
            if (image && seen.insert(image.get()).second) total += DecodedImageByteSize(image);
        };
        add(snapshot.image);
        // recipeSource is one immutable shared bounded baseline, not a
        // per-undo pixel copy. Counting it in every snapshot would defeat the
        // recipe model and trim history far too aggressively.
        return total;
    }

    size_t EditHistoryByteLimit() const {
        constexpr size_t minimum = 32u * 1024u * 1024u;
        constexpr size_t maximum = 256u * 1024u * 1024u;
        return std::clamp(MaximumCpuCacheBytes() / 2u, minimum, maximum);
    }

    std::uint64_t EditBackupByteLimit() const {
        constexpr std::uint64_t minimum = 256ull * 1024ull * 1024ull;
        constexpr std::uint64_t maximum = 2ull * 1024ull * 1024ull * 1024ull;
        return std::clamp<std::uint64_t>(MaximumCpuCacheBytes(), minimum, maximum);
    }

    size_t EditHistoryByteSize() const {
        size_t total = 0;
        for (const EditSnapshot& snapshot : undoStack_) total += SnapshotImageBytes(snapshot);
        for (const EditSnapshot& snapshot : inactiveDiskUndo_) total += SnapshotImageBytes(snapshot);
        for (const EditSnapshot& snapshot : redoStack_) total += SnapshotImageBytes(snapshot);
        return total;
    }

    std::uint64_t EditHistoryBackupByteSize() const {
        std::uint64_t total = 0;
        const auto add = [&](const EditSnapshot& snapshot) {
            if (snapshot.backupPath.empty()) return;
            const FileIdentityRecord identity = QueryFileIdentity(snapshot.backupPath);
            if (!identity.valid || total > std::numeric_limits<std::uint64_t>::max() - identity.fileSize) {
                total = std::numeric_limits<std::uint64_t>::max();
            } else {
                total += identity.fileSize;
            }
        };
        for (const EditSnapshot& snapshot : undoStack_) add(snapshot);
        for (const EditSnapshot& snapshot : inactiveDiskUndo_) add(snapshot);
        for (const EditSnapshot& snapshot : redoStack_) add(snapshot);
        return total;
    }

    static bool SnapshotHasDiskCheckpoint(const EditSnapshot& snapshot) noexcept {
        return !snapshot.backupPath.empty() ||
            (snapshot.removeReplacementOnUndo && !snapshot.replacementPath.empty());
    }

    bool EraseOldestHistorySnapshotWithoutDiskCheckpoint(
        std::deque<EditSnapshot>& snapshots) {
        for (auto iterator = snapshots.begin(); iterator != snapshots.end(); ++iterator) {
            if (SnapshotHasDiskCheckpoint(*iterator)) continue;
            DeleteSnapshotBackup(*iterator);
            snapshots.erase(iterator);
            return true;
        }
        return false;
    }

    bool EraseOldestHistorySnapshotAllowingDiskCheckpoint(
        std::deque<EditSnapshot>& snapshots) {
        if (snapshots.empty()) return false;
        DeleteSnapshotBackup(snapshots.front());
        snapshots.pop_front();
        return true;
    }

    void TrimEditHistoryToBudget() {
        const size_t byteLimit = EditHistoryByteLimit();
        const std::uint64_t backupLimit = EditBackupByteLimit();
        const auto count = [&] { return undoStack_.size() + inactiveDiskUndo_.size() + redoStack_.size(); };
        while (count() > 1u && (count() > static_cast<size_t>(fasticc::runtime::kUndoSteps) ||
                EditHistoryByteSize() > byteLimit || EditHistoryBackupByteSize() > backupLimit)) {
            if (!inactiveDiskUndo_.empty()) {
                const auto oldest = std::min_element(inactiveDiskUndo_.begin(), inactiveDiskUndo_.end(),
                    [](const auto& a, const auto& b) { return a.actionSequence < b.actionSequence; });
                DeleteSnapshotBackup(*oldest);
                inactiveDiskUndo_.erase(oldest);
                continue;
            }
            // A disk checkpoint is the only thing that can restore a file after a
            // destructive save. Drop ordinary in-memory steps first. If every
            // remaining step is a disk checkpoint, discard only the oldest one and
            // always keep at least the newest checkpoint alive.
            if (EraseOldestHistorySnapshotWithoutDiskCheckpoint(undoStack_) ||
                EraseOldestHistorySnapshotWithoutDiskCheckpoint(redoStack_)) {
                continue;
            }
            if (undoStack_.size() + redoStack_.size() <= 1u) break;
            if (undoStack_.size() > 1u) {
                EraseOldestHistorySnapshotAllowingDiskCheckpoint(undoStack_);
            } else if (!redoStack_.empty()) {
                EraseOldestHistorySnapshotAllowingDiskCheckpoint(redoStack_);
            } else {
                break;
            }
        }
    }

    void AttachBackupToLatestUndo(const std::wstring& backup, const std::wstring& original) {
        if (backup.empty() || original.empty()) return;
        if (undoStack_.empty()) {
            // An edit command normally creates the snapshot before it mutates
            // the image. Do not keep an unreferenced disk backup if a caller
            // violated that contract.
            DeleteUndoBackupFile(backup);
            return;
        }
        DeleteSnapshotBackup(undoStack_.back());
        undoStack_.back().backupPath = backup;
        undoStack_.back().backupIdentity = OwnedCheckpointIdentity(backup);
        undoStack_.back().originalPath = original;
        undoStack_.back().committedIdentity = QueryFileIdentity(original);
        undoStack_.back().hasCommittedFingerprint = QueryFileQuickFingerprint(
            original, undoStack_.back().committedFingerprint);
        AcceptUndoPublicationForClose(backup, original, undoStack_.back().committedIdentity);
        TrimEditHistoryToBudget();
    }


    std::shared_ptr<DecodedImage> CurrentDiskBaselineImage() const {
        // Undo/redo position is not the same thing as disk state. Keep the last
        // successfully committed/loaded pixels separately so a later save after
        // stepping backward through history still pairs its disk backup with the
        // exact file that is being replaced.
        return diskBaselineImage_ ? diskBaselineImage_ : currentImage_;
    }

    void InstallDiskCommitUndoBoundary(
        const std::shared_ptr<DecodedImage>& preCommitImage,
        const std::wstring& backup,
        const std::wstring& original,
        const std::wstring& replacement = {},
        bool removeReplacementOnUndo = false,
        bool originalRemovedByCommit = false,
        const FileIdentityRecord* committedIdentity = nullptr,
        bool acceptForClose = true) {
        const bool replacementOnlyUndo = removeReplacementOnUndo &&
            !replacement.empty() && !originalRemovedByCommit;
        const bool hasDiskUndo = !backup.empty() ||
            (removeReplacementOnUndo && !replacement.empty());
        if (!preCommitImage || original.empty() || !hasDiskUndo) {
            if (!backup.empty()) DeleteUndoBackupFile(backup);
            return;
        }

        // Preserve the complete edit history. Prefer attaching the disk checkpoint
        // to the snapshot that already represents the pre-save source state. This
        // lets intermediate Ctrl+Z steps remain purely in-memory; only the step
        // that crosses the save boundary restores the original disk file.
        EditSnapshot* target = nullptr;
        for (auto iterator = undoStack_.rbegin(); iterator != undoStack_.rend(); ++iterator) {
            if (iterator->image.get() == preCommitImage.get() && iterator->backupPath.empty() &&
                iterator->replacementPath.empty()) {
                target = &*iterator;
                break;
            }
        }
        if (!target) {
            EditSnapshot snapshot;
            snapshot.actionSequence = ++undoActionSequence_;
            snapshot.image = preCommitImage;
            snapshot.dirty = false;
            snapshot.imageMatchesSource = true;
            snapshot.outputKind = EditOutputKind::General;
            snapshot.recipeSource.reset();
            snapshot.recipe = fasticc::EditRecipe{};
            undoStack_.push_back(std::move(snapshot));
            target = &undoStack_.back();
        }

        if (replacementOnlyUndo && !backup.empty()) {
            // The source survived the commit. Undo only removes Qiewer's generated
            // replacement and must not overwrite the surviving source with a stale
            // backup checkpoint.
            DeleteUndoBackupFile(backup);
            target->backupPath.clear();
        } else {
            target->backupPath = backup;
            target->backupIdentity = OwnedCheckpointIdentity(backup);
        }
        target->originalPath = original;
        target->replacementPath = replacement;
        target->removeReplacementOnUndo = removeReplacementOnUndo;
        target->originalRemovedByCommit = originalRemovedByCommit;
        const std::wstring guardPath = !replacement.empty() ? replacement : original;
        target->committedIdentity = committedIdentity ? *committedIdentity : QueryFileIdentity(
            guardPath, fasticc::FileIdentityQuerySite::WriteBoundary);
        target->hasCommittedFingerprint = QueryFileQuickFingerprint(
            guardPath, target->committedFingerprint);
        if (acceptForClose && !originalRemovedByCommit && replacement.empty())
            AcceptUndoPublicationForClose(backup, guardPath, target->committedIdentity);
        TrimEditHistoryToBudget();
    }

    void PushUndoSnapshot() {
        if (!currentImage_) return;
        EditSnapshot snapshot;
        snapshot.actionSequence = ++undoActionSequence_;
        snapshot.image = currentImage_;
        snapshot.dirty = dirty_;
        snapshot.imageMatchesSource = currentImageMatchesSource_;
        snapshot.outputKind = editOutputKind_;
        snapshot.recipeSource = editWorkspaceRuntime_.RecipeSourceImage();
        snapshot.recipe = editWorkspaceRuntime_.Recipe();
        undoStack_.push_back(std::move(snapshot));
        const std::size_t limit = static_cast<std::size_t>(fasticc::runtime::kUndoSteps);
        while (undoStack_.size() > limit) {
            if (!EraseOldestHistorySnapshotWithoutDiskCheckpoint(undoStack_)) {
                EraseOldestHistorySnapshotAllowingDiskCheckpoint(undoStack_);
            }
        }
        ClearSnapshotDeque(redoStack_);
        TrimEditHistoryToBudget();
    }

    bool DiscardLatestUndoSnapshotIfImage(const std::shared_ptr<DecodedImage>& expected) {
        if (undoStack_.empty() || undoStack_.back().image != expected) return false;
        DeleteSnapshotBackup(undoStack_.back());
        undoStack_.pop_back();
        return true;
    }

    bool RollbackLatestUndoSnapshotIfImage(
        const std::shared_ptr<DecodedImage>& expected,
        bool cancelCrop = true) {
        if (undoStack_.empty() || undoStack_.back().image != expected) return false;
        EditSnapshot snapshot = std::move(undoStack_.back());
        undoStack_.pop_back();
        RestoreSnapshot(snapshot, cancelCrop);
        return true;
    }

    void RestoreSnapshot(const EditSnapshot& snapshot, bool cancelCrop = true) {
        if (!snapshot.image) return;
        InvalidateSourceReplacementCommitAuthority(L"RestoreSnapshot");
        currentImage_ = snapshot.image;
        dirty_ = snapshot.dirty;
        currentImageMatchesSource_ = snapshot.imageMatchesSource;
        editOutputKind_ = snapshot.outputKind;
        editWorkspaceRuntime_.SetRecipeSourceImage(snapshot.recipeSource);
        editWorkspaceRuntime_.ReplaceRecipe(snapshot.recipe);
        ReleaseCurrentImagePresentation();
        // Snapshot display pixels may have been built for a previous monitor
        // profile. Keep history in sRGB and color-convert only when it becomes
        // visible again.
        if (currentImage_ && !currentImage_->srgbPixels.empty()) {
            RefreshDisplayPixels(*currentImage_);
        }
        RecreateD2DBitmap();
        if (cancelCrop) CancelCropMode(false);
        UpdateToolbarState();
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    bool RetireCleanQuickRasterSessionForLegacyHistory() {
        if (!editWorkspaceRuntime_.Session().Active() || editWorkspaceRuntime_.Active() ||
            editWorkspaceRuntime_.Session().HasUnsavedChanges()) {
            return false;
        }
        const std::wstring originalDiskPath = editWorkspaceRuntime_.ResetWorkspace();
        if (!originalDiskPath.empty()) DeleteUndoBackupFile(originalDiskPath);
        return true;
    }

    void UndoLastEdit() {
        if (CaptureControlledInputAction(L"Undo")) return;
        if (pdfRuntime_.DocumentActive()) {
            if (pdfRuntime_.HasUnsavedColorChange() && !pdfRuntime_.ColorConvertBusy()) {
                if (pdfRuntime_.CanSwapToAlternateColorVariant(pdfRuntime_.SourceImageColorMode()) &&
                    SwapPdfToCachedColorVariant(true)) {
                    return;
                }
                DiscardPdfColorConversionAndReload(true);
            }
            return;
        }
        const bool quickSessionActive =
            editWorkspaceRuntime_.Session().Active() && !editWorkspaceRuntime_.Active();
        if (quickSessionActive && editWorkspaceRuntime_.Session().CanUndo()) {
            UndoEditSessionState();
            return;
        }
        const std::uint64_t deleteSequence = deletedAssetUndoStack_.empty()
            ? 0u : deletedAssetUndoStack_.back().actionSequence;
        if (!ResumeDiskUndoForDisplayedSource(deleteSequence)) return;
        if (quickSessionActive) {
            // A clean quick Session at its first node no longer owns Undo. Hand
            // control back to an older disk/delete boundary instead of swallowing
            // Ctrl+Z forever. Retiring the exhausted Session prevents its redo
            // branch from being replayed on top of a restored older disk state.
            const bool hasOlderLegacyUndo = !undoStack_.empty() || !deletedAssetUndoStack_.empty();
            if (!hasOlderLegacyUndo || !RetireCleanQuickRasterSessionForLegacyHistory()) return;
        }
        DisarmInvertToggle();
        DisarmFlipToggle();
        const std::uint64_t editSequence = undoStack_.empty() ? 0u : undoStack_.back().actionSequence;
        if (deleteSequence > editSequence) {
            UndoLastDeletedAsset();
            return;
        }
        if (undoStack_.empty()) return;
        EditSnapshot snapshot = std::move(undoStack_.back());
        undoStack_.pop_back();

        EditSnapshot redo;
        redo.image = currentImage_;
        redo.dirty = dirty_;
        redo.imageMatchesSource = currentImageMatchesSource_;
        redo.outputKind = editOutputKind_;
        redo.recipeSource = editWorkspaceRuntime_.RecipeSourceImage();
        redo.recipe = editWorkspaceRuntime_.Recipe();

        const bool hasBackup = !snapshot.backupPath.empty() && !snapshot.originalPath.empty();
        const bool hasReplacement = snapshot.removeReplacementOnUndo &&
            !snapshot.replacementPath.empty() && !snapshot.originalPath.empty();
        std::wstring restoredDiskPath;
        if (hasBackup || hasReplacement) {
            FileCommitActivity commitActivity(activeFileCommitCount_, fileCommitActivityRevision_, shuttingDown_, fileCommitAdmissionMutex_);
            if (!commitActivity.Allowed()) {
                undoStack_.push_back(std::move(snapshot));
                return;
            }
            const std::wstring guardPath = hasReplacement
                ? snapshot.replacementPath : snapshot.originalPath;
            if (hasBackup && !snapshot.originalRemovedByCommit &&
                !snapshot.committedIdentity.valid) {
                undoStack_.push_back(std::move(snapshot));
                ShowCenteredMessageBox(
                    hwnd_, L"缺少原文件提交版本身份，无法安全覆盖恢复；撤销备份已保留。",
                    L"Qiewer", MB_OK | MB_ICONWARNING);
                return;
            }
            bool externalChange = snapshot.committedIdentity.valid &&
                !SameFileIdentity(snapshot.committedIdentity, QueryFileIdentity(
                    guardPath, fasticc::FileIdentityQuerySite::WriteBoundary));
            if (!externalChange && snapshot.hasCommittedFingerprint) {
                std::uint64_t currentFingerprint = 0u;
                externalChange = !QueryFileQuickFingerprint(guardPath, currentFingerprint) ||
                    currentFingerprint != snapshot.committedFingerprint;
            }
            if (externalChange) {
                undoStack_.push_back(std::move(snapshot));
                ShowCenteredMessageBox(
                    hwnd_,
                    L"文件在保存后又被其他程序修改或替换。为避免覆盖外部修改，本次撤销已取消。",
                    L"Qiewer", MB_OK | MB_ICONWARNING);
                return;
            }
            if (snapshot.originalRemovedByCommit &&
                GetFileAttributesW(snapshot.originalPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                undoStack_.push_back(std::move(snapshot));
                ShowCenteredMessageBox(
                    hwnd_,
                    L"原文件位置已经出现新的文件。为避免覆盖它，本次撤销已取消。",
                    L"Qiewer", MB_OK | MB_ICONWARNING);
                return;
            }
            bool restored = true;
            const bool restoreBackup = hasBackup &&
                (!hasReplacement || snapshot.originalRemovedByCommit);
            if (restoreBackup) {
                // Always restore through a fresh sibling file on the destination
                // volume. Never let a cross-volume fallback truncate the existing
                // original. The checkpoint is retained until the publish succeeds.
                const std::wstring restoreStage =
                    BuildSiblingTemporaryPath(snapshot.originalPath, L".undo");
                // RestoreCheckpointNew copies the actual checkpoint HANDLE;
                // reopening backupPath through CopyFileW reintroduced a path
                // race even while another handle appeared protected.
                const fasticc::FileCommitPublishResult prepared =
                    fasticc::FileCommitTransaction::RestoreCheckpointNew(
                        snapshot.backupPath, restoreStage, snapshot.backupIdentity);
                restored = prepared.committed &&
                    prepared.committedIdentity.valid &&
                    prepared.committedIdentity.hasStableFileId;
                DWORD error = prepared.errorCode;
                if (restored) {
                    const fasticc::FileCommitPublishResult published =
                        snapshot.originalRemovedByCommit
                            ? fasticc::FileCommitTransaction::PublishNew(
                                restoreStage, snapshot.originalPath, &prepared.committedIdentity)
                            : fasticc::FileCommitTransaction::ReplaceSource(
                                snapshot.originalPath, restoreStage,
                                &snapshot.committedIdentity, false, &prepared.committedIdentity);
                    restored = published.committed;
                    if (!restored) {
                        error = published.errorCode != ERROR_SUCCESS
                            ? published.errorCode : ERROR_GEN_FAILURE;
                    }
                }
                if (!restored) SetLastError(error);

            } else if (!hasReplacement &&
                GetFileAttributesW(snapshot.originalPath.c_str()) == INVALID_FILE_ATTRIBUTES) {
                restored = false;
                SetLastError(ERROR_FILE_NOT_FOUND);
            }
            if (!restored) {
                const DWORD error = GetLastError();
                undoStack_.push_back(std::move(snapshot));
                wchar_t message[192]{};
                swprintf_s(
                    message,
                    L"无法恢复原文件，撤销已取消。错误代码：%lu",
                    static_cast<unsigned long>(error));
                ShowCenteredMessageBox(hwnd_, message, L"Qiewer", MB_OK | MB_ICONERROR);
                return;
            }

            bool replacementRemoved = true;
            if (hasReplacement && !SamePath(snapshot.replacementPath, snapshot.originalPath) &&
                GetFileAttributesW(snapshot.replacementPath.c_str()) != INVALID_FILE_ATTRIBUTES) {
                InvalidateForegroundCommitAuthorityForDiskUndo();
                replacementRemoved = fasticc::FileCommitTransaction::DeleteOwnedFile(
                    snapshot.replacementPath, snapshot.committedIdentity);
            }
            if (!replacementRemoved && !restoreBackup) {
                // Retained-source Undo has no other disk effect. Keep its exact
                // output ownership until deletion really succeeds, so a busy
                // decoder or third-party handle cannot consume the only retry.
                undoStack_.push_back(std::move(snapshot));
                ShowToast(L"生成文件暂时被占用，撤销未完成；原文件和撤销记录已保留，请稍后重试", fasticc::UiToastKind::WarningOrError);
                return;
            }
            SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, snapshot.originalPath.c_str(), nullptr);
            if (hasReplacement && replacementRemoved) {
                SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, snapshot.replacementPath.c_str(), nullptr);
            }
            InvalidateCachedPath(snapshot.originalPath);
            if (!snapshot.replacementPath.empty()) InvalidateCachedPath(snapshot.replacementPath);

            if (!snapshot.replacementPath.empty()) {
                const std::vector<std::wstring> removed = replacementRemoved
                    ? std::vector<std::wstring>{snapshot.replacementPath} : std::vector<std::wstring>{};
                const auto restoredIdentity = QueryFileIdentity(snapshot.originalPath);
                if (!ApplyVerifiedBrowseChange(snapshot.replacementPath, removed,
                        {{snapshot.originalPath, restoredIdentity}}, snapshot.originalPath)) {
                    for (std::wstring& file : files_) {
                        if (SamePath(file, snapshot.replacementPath)) file = snapshot.originalPath;
                    }
                    folderBrowse_.SetPendingFolderPath(snapshot.originalPath);
                    QueueFolderScan(snapshot.originalPath, folderBrowse_.NextScanGeneration());
                }
            }
            // The original on-disk file now corresponds to the snapshot being
            // restored. Keep this independent of the current undo/redo cursor.
            diskBaselineImage_ = snapshot.image;
            // Redo restores the edited in-memory state, but deliberately leaves
            // disk untouched until the user explicitly saves again.
            redo.dirty = true;
            redo.imageMatchesSource = false;
            restoredDiskPath = snapshot.originalPath;
            DeleteUndoBackupFile(snapshot.backupPath);
            DeleteSnapshotBackup(snapshot);
            if (!replacementRemoved) {
                ShowToast(L"原文件已恢复，但转换后的文件正被占用，未能删除", fasticc::UiToastKind::WarningOrError);
            }
        }
        redoStack_.push_back(std::move(redo));
        TrimEditHistoryToBudget();
        if (hasBackup || hasReplacement) {
            InvalidateForegroundCommitAuthorityForDiskUndo();
            CancelForegroundLoadOverlays();
            normalRectVisualActive_ = false;
            // A very early edit may have started before any adequate browse
            // frame existed, or the viewport may have grown while away. Keep
            // the last presentation until the restored source can replace it.
            if (snapshot.imageMatchesSource && !snapshot.dirty && snapshot.recipe.Empty() &&
                SamePath(restoredDiskPath, CurrentSourcePath()) && !RasterReadyForViewport(snapshot.image)) {
                InvalidateSourceReplacementCommitAuthority(L"DiskUndoReload");
                currentImageMatchesSource_ = false;
                dirty_ = false;
                editOutputKind_ = snapshot.outputKind;
                editWorkspaceRuntime_.ClearRecipeSourceImage();
                editWorkspaceRuntime_.ClearRecipe();
                LoadCurrent();
                return;
            }
        }
        RestoreSnapshot(snapshot);
        if (!restoredDiskPath.empty()) {
            const FileIdentityRecord restoredIdentity = QueryFileIdentity(restoredDiskPath);
            if (restoredIdentity.valid) {
                displayedSourceIdentity_ = restoredIdentity;
                displayedSourceIdentityPath_ = restoredDiskPath;
            }
            RefreshCurrentImageFileInfo();
        }
    }

    void RedoLastEdit() {
        if (CaptureControlledInputAction(L"Redo")) return;
        if (editWorkspaceRuntime_.Session().Active() && !editWorkspaceRuntime_.Active()) {
            if (editWorkspaceRuntime_.Session().CanRedo()) {
                RedoEditSessionState();
                return;
            }
            // Symmetric boundary: an exhausted clean quick Session must not hide
            // an older ordinary redo record.
            if (redoStack_.empty() || !RetireCleanQuickRasterSessionForLegacyHistory()) return;
        }
        DisarmInvertToggle();
        DisarmFlipToggle();
        if (redoStack_.empty()) return;
        EditSnapshot undo;
        undo.actionSequence = ++undoActionSequence_;
        undo.image = currentImage_;
        undo.dirty = dirty_;
        undo.imageMatchesSource = currentImageMatchesSource_;
        undo.outputKind = editOutputKind_;
        undo.recipeSource = editWorkspaceRuntime_.RecipeSourceImage();
        undo.recipe = editWorkspaceRuntime_.Recipe();
        undoStack_.push_back(std::move(undo));
        EditSnapshot snapshot = std::move(redoStack_.back());
        redoStack_.pop_back();
        RestoreSnapshot(snapshot);
        TrimEditHistoryToBudget();
    }

    bool VerifySavedImageFile(
        const std::wstring& path,
        UINT expectedWidth = 0,
        UINT expectedHeight = 0,
        bool requireMeaningfulAlpha = false,
        const GUID* expectedContainer = nullptr,
        IWICImagingFactory* factoryOverride = nullptr,
        bool dimensionsAfterExifOrientation = false,
        bool verifyNormalizedSrgbColor = true,
        const BatchNativeColorInput* expectedNative = nullptr,
        const fasticc::BatchConversionCancellationProbe& shouldCancel = {}) {
        return VerifyEncodedImageFile(
            path,
            expectedWidth,
            expectedHeight,
            requireMeaningfulAlpha,
            expectedContainer,
            factoryOverride ? factoryOverride : wicFactory_,
            dimensionsAfterExifOrientation,
            shouldCancel,
            expectedNative,
            verifyNormalizedSrgbColor);
    }

    std::vector<std::wstring> PhotoAssetPaths(const std::wstring& displayPath,
        std::vector<std::pair<std::wstring, FileIdentityRecord>>* capturedMembers = nullptr,
        bool allowChangedVersions = false) const {
        std::vector<std::wstring> paths;
        if (capturedMembers) capturedMembers->clear();
        if (displayPath.empty()) return paths;
        paths.push_back(displayPath);
        if (capturedMembers) capturedMembers->emplace_back(displayPath, QueryFileIdentity(displayPath));
        if (settings_.rawJpegGroupBrowse && workspaceMode_ == WorkspaceMode::Normal) {
            // A browse group never expands the user's current-member operation.
            // Keep the full-scan identity requirement before admitting that one
            // source. Manual deletion may review a changed version explicitly;
            // continuations retain the original strict snapshot requirement.
            if (!folderBrowse_.HasFullScanIdentityAuthority()) return {};
            const auto fingerprint = folderBrowse_.FindFolderFingerprint(LogicalCacheKey(displayPath));
            if (!fingerprint || !fingerprint->identity.valid ||
                fingerprint->source != fasticc::FolderFingerprintSource::FullScan ||
                (!allowChangedVersions &&
                 !SameFileIdentity(fingerprint->identity, QueryFileIdentity(displayPath)))) return {};
            if (capturedMembers) capturedMembers->front().second = fingerprint->identity;
            return paths;
        }
        // Deletion must use the exact path equivalence that paired this asset
        // during scanning. If the directory policy changed or is unknown,
        // never guess which RAW companion the user authorized deleting.
        const auto directory = std::filesystem::path(displayPath).parent_path();
        const auto currentPolicy = fasticc::QueryFolderPathCasePolicy(directory.wstring());
        if (currentPolicy == fasticc::PathCasePolicy::Unknown) {
            for (const auto& asset : photoAssets_) {
                if (asset.displayPath == displayPath && !asset.rawPath.empty() &&
                    asset.rawPath != displayPath) return {};
            }
            return paths;
        }
        const auto key = fasticc::MakeLogicalPathKey(
            displayPath, fasticc::FullPath(L"."), currentPolicy);
        if (key.empty()) return paths;
        for (const auto& asset : photoAssets_) {
            if (asset.displayPath == displayPath && !asset.rawPath.empty() && asset.rawPath != displayPath &&
                asset.casePolicy != currentPolicy) return {};
            if (asset.casePolicy != currentPolicy || !(asset.displayKey == key)) continue;
            if (!asset.rawPath.empty()) {
                const auto rawKey = fasticc::MakeLogicalPathKey(
                    asset.rawPath, fasticc::FullPath(L"."), currentPolicy);
                if (!rawKey.empty() && !(rawKey == key)) {
                    if (!asset.displayIdentity.valid || !asset.rawIdentity.valid ||
                        (!allowChangedVersions &&
                         (!SameFileIdentity(asset.displayIdentity, QueryFileIdentity(displayPath)) ||
                          !SameFileIdentity(asset.rawIdentity, QueryFileIdentity(asset.rawPath))))) return {};
                    paths.push_back(asset.rawPath);
                    if (capturedMembers) {
                        capturedMembers->front().second = asset.displayIdentity;
                        capturedMembers->emplace_back(asset.rawPath, asset.rawIdentity);
                    }
                }
            }
            break;
        }
        return paths;
    }

    bool ConfirmDeleteSourceVersions(
        const std::wstring& displayPath, int comparePane, CompareRole compareRole,
        std::vector<std::pair<std::wstring, FileIdentityRecord>>& capturedMembers,
        bool& sourceChangeConfirmed) {
        sourceChangeConfirmed = false;
        if (capturedMembers.empty()) return false;
        auto baselineMembers = capturedMembers;
        // The accepted image/pane version is the open-time reference. Never
        // refresh that presentation authority merely to authorize deletion.
        FileIdentityRecord openedIdentity{};
        const auto roleIndex = CompareRoleIndex(compareRole);
        if (comparePane >= 0 &&
            SamePath(compareSession_.PanePath()[roleIndex], displayPath)) {
            openedIdentity = compareSession_.PaneIdentity()[roleIndex];
        } else if (SamePath(displayedSourceIdentityPath_, displayPath)) {
            openedIdentity = displayedSourceIdentity_;
        } else {
            openedIdentity = CachedFolderIdentity(displayPath);
        }
        for (auto& member : baselineMembers) {
            if (SamePath(member.first, displayPath)) {
                // An unknown reference must be reviewed as well; a new stat
                // cannot establish that it is the image the user opened.
                member.second = openedIdentity;
                break;
            }
        }
        std::vector<std::pair<std::wstring, FileIdentityRecord>> currentMembers;
        currentMembers.reserve(baselineMembers.size());
        std::wstring changedFiles;
        for (const auto& member : baselineMembers) {
            const auto current = QueryFileIdentity(
                member.first, fasticc::FileIdentityQuerySite::WriteBoundary, false);
            if (!current.valid || !current.hasStableFileId) {
                ShowToast(L"文件不存在、被占用或无法确认身份，未执行删除", fasticc::UiToastKind::WarningOrError);
                return false;
            }
            if (!SameFileIdentity(member.second, current)) {
                if (!changedFiles.empty()) changedFiles += L"\n";
                changedFiles += member.first;
            }
            currentMembers.emplace_back(member.first, current);
        }
        if (!changedFiles.empty()) {
            const std::wstring message =
                L"以下文件自打开或目录扫描后已被修改或替换，当前显示可能不是磁盘上的最新内容：\n\n" +
                changedFiles +
                L"\n\n是否将磁盘上的当前文件移入回收站？\n"
                L"继续删除不会把当前未保存的编辑写入这些文件。";
            if (ShowCenteredMessageBox(hwnd_, message.c_str(), L"文件已变化",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) != IDYES) return false;
        }
        // A replacement while the prompt was open is a new, unapproved
        // version. Let the user retry rather than silently adopt it.
        for (const auto& member : currentMembers) {
            if (!SameFileIdentity(member.second, QueryFileIdentity(
                    member.first, fasticc::FileIdentityQuerySite::WriteBoundary, false))) {
                ShowToast(L"文件在确认期间再次变化，已取消删除，请重试", fasticc::UiToastKind::WarningOrError);
                return false;
            }
        }
        capturedMembers = std::move(currentMembers);
        sourceChangeConfirmed = !changedFiles.empty();
        return true;
    }

    static bool MovePathsToRecycleBinWithOwner(
        const std::vector<std::wstring>& paths,
        HWND owner,
        const std::vector<FileIdentityRecord>* expectedVersions = nullptr) {
        // Pathnames alone are not deletion consent. Every caller supplies the
        // version it already reviewed/checkpointed, including save/convert.
        if (paths.empty() || !expectedVersions || expectedVersions->size() != paths.size()) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return false;
        }
        for (std::size_t i = 0u; i < paths.size(); ++i) {
            if (!(*expectedVersions)[i].valid || !SameFileIdentity((*expectedVersions)[i],
                    QueryFileIdentity(paths[i], fasticc::FileIdentityQuerySite::WriteBoundary, false))) {
                SetLastError(ERROR_INVALID_DATA);
                return false;
            }
        }
        for (std::size_t i = 0u; i < paths.size(); ++i) {
            const auto recycled = fasticc::FileCommitTransaction::RecycleNativeSource(
                paths[i], &(*expectedVersions)[i], owner);
            if (!recycled.error.empty()) fasticc::AppendDiagnosticLog(L"FILE_RECOVERY", recycled.error);
            if (!recycled.recycled) {
                SetLastError(recycled.errorCode ? recycled.errorCode : ERROR_FUNCTION_FAILED);
                return false;
            }
        }
        return true;
    }

    bool MovePathsToRecycleBin(const std::vector<std::wstring>& paths,
        const std::vector<FileIdentityRecord>* expectedVersions = nullptr) {
        return MovePathsToRecycleBinWithOwner(paths, hwnd_, expectedVersions);
    }

    static bool RecordSuccessfulRecycle(
        DeletePhotoAsyncResult& result,
        const std::wstring& effectPath,
        const fasticc::FileCommitRecycleResult& recycled,
        const FileIdentityRecord& originalIdentity = {}) {
        if (!recycled.recycled) return false;
        result.paths.push_back(effectPath);
        if (result.undoRecord.source == DeletedAssetUndoSource::NativeRecycle) {
            const bool hasStableIdentity =
                recycled.nativeRecycleFileIdentity.valid &&
                recycled.nativeRecycleFileIdentity.hasStableFileId;
            const bool hasHandleToBinItem =
                (!recycled.nativeRecycleFilePath.empty() && hasStableIdentity) ||
                !recycled.nativeRecycleItemIdList.empty();
            if (hasHandleToBinItem) {
                NativeRecycleUndoMember member{};
                member.originalPath = effectPath;
                member.originalIdentity = originalIdentity;
                member.recycleItemIdList = recycled.nativeRecycleItemIdList;
                member.recycleFilePath = recycled.nativeRecycleFilePath;
                member.recycleIdentity = recycled.nativeRecycleFileIdentity;
                member.recycleDisplayName = recycled.nativeRecycleItemDisplayName;
                result.undoRecord.nativeRecycleMembers.push_back(std::move(member));
            } else {
                result.unrecoverableRecycleNotes.push_back(effectPath);
                fasticc::AppendDiagnosticLog(L"FILE_RECOVERY",
                    L"recycled without restorable Recycle Bin identity/PIDL: " + effectPath);
            }
            if (!recycled.error.empty()) {
                result.undoRecord.containsUncertain = true;
                result.undoRecord.recoveryRequired = true;
                if (!result.error.empty()) result.error += L"\n";
                result.error += recycled.error;
                fasticc::AppendDiagnosticLog(L"FILE_RECOVERY", recycled.error);
            }
            return recycled.error.empty();
        }
        if (recycled.error.empty()) return true;
        // The disk effect happened, but durable finalization still needs
        // attention. Keep both the actual effect and its recovery diagnostic.
        result.undoRecord.containsUncertain = true;
        result.undoRecord.recoveryRequired = true;
        if (!result.error.empty()) result.error += L"\n";
        result.error += recycled.error;
        fasticc::AppendDiagnosticLog(L"FILE_RECOVERY", recycled.error);
        return false;
    }

    std::optional<std::size_t> ImageIndexAfterDeletion(const std::vector<std::wstring>& candidates,
        const std::wstring& deletedPath, const std::wstring& preferredPath) const {
        const auto deletedKey = LogicalCacheKey(deletedPath);
        const auto preferredKey = LogicalCacheKey(preferredPath);
        std::optional<std::size_t> firstImage;
        for (std::size_t index = 0u; index < candidates.size(); ++index) {
            const auto& candidate = candidates[index];
            if (BrowseContentKindForPath(candidate) != BrowseContentKind::Image2D) continue;
            const auto key = LogicalCacheKey(candidate);
            if (key == deletedKey) continue;
            if (key == preferredKey) return index;
            if (!firstImage) firstImage = index;
        }
        return firstImage;
    }

    std::wstring ExistingNeighborForPath(const std::wstring& deletingPath,
                                         const std::vector<std::wstring>& deletingMembers) const {
        const auto eligible = [&](const std::wstring& path) {
            return BrowseContentKindForPath(path) == BrowseContentKind::Image2D &&
                std::find(deletingMembers.begin(), deletingMembers.end(), path) == deletingMembers.end();
        };
        const auto deletingKey = LogicalCacheKey(deletingPath);
        const auto origin = std::find_if(files_.begin(), files_.end(), [&](const auto& path) {
            return LogicalCacheKey(path) == deletingKey;
        });
        if (origin != files_.end()) {
            const auto next = std::find_if(std::next(origin), files_.end(), eligible);
            if (next != files_.end()) return *next;
        }
        const auto previous = std::find_if(std::make_reverse_iterator(origin), files_.rend(), eligible);
        return previous == files_.rend() ? std::wstring{} : *previous;
    }

    DeletedBrowseRestoreContext CaptureDeletedBrowseRestoreContext(
        const std::wstring& displayPath,
        const std::vector<std::wstring>& deletingPaths) const {
        DeletedBrowseRestoreContext ctx;
        ctx.displayedPath = displayPath;
        ctx.folderPath = !displayPath.empty()
            ? std::filesystem::path(displayPath).parent_path().wstring()
            : ActiveBrowseDirectoryPath();
        ctx.explicitInputSource = folderBrowse_.HasExplicitInputSource();
        ctx.pathCasePolicy = folderBrowse_.CompleteFolderProjectionPolicy();
        ctx.sortMode = fasticc::BrowseSortMode::FollowExplorer;
        const auto deletingKey = LogicalCacheKey(displayPath);
        std::unordered_set<LogicalPathKey> deletingKeys;
        deletingKeys.reserve(deletingPaths.size() + 1u);
        for (const auto& p : deletingPaths) {
            const auto key = LogicalCacheKey(p);
            if (!key.empty()) deletingKeys.insert(key);
        }
        std::optional<std::size_t> pos;
        for (std::size_t i = 0u; i < files_.size(); ++i) {
            const auto key = LogicalCacheKey(files_[i]);
            if (key == deletingKey) {
                pos = i;
                ctx.previousIndex = i;
            }
            if (deletingKeys.count(key) != 0u) {
                ctx.sequenceCandidates.emplace_back(
                    files_[i], sequenceSession_.CandidateAvailable(i) ? 1u : 0u);
            }
        }
        if (pos) {
            for (std::size_t i = *pos; i > 0u; --i) {
                if (deletingKeys.count(LogicalCacheKey(files_[i - 1u])) == 0u) {
                    ctx.previousNeighborPath = files_[i - 1u];
                    break;
                }
            }
            for (std::size_t i = *pos + 1u; i < files_.size(); ++i) {
                if (deletingKeys.count(LogicalCacheKey(files_[i])) == 0u) {
                    ctx.nextNeighborPath = files_[i];
                    break;
                }
            }
        }
        ctx.valid = !ctx.folderPath.empty();
        return ctx;
    }

    // Zero-disk-I/O planner for interactive ordinary delete. Captures asset
    // grouping, baseline open/scan identities and pairing case policy strictly
    // from existing UI owners; the worker verifies disk versions off-thread.
    bool CaptureOrdinaryDeletePlan(
        const std::wstring& displayPath,
        int comparePane,
        CompareRole compareRole,
        std::vector<std::wstring>& outPaths,
        std::vector<std::pair<std::wstring, FileIdentityRecord>>& outBaselineMembers,
        fasticc::PathCasePolicy& outExpectedPairPolicy,
        std::wstring& outPairDirectory,
        std::wstring& outFailReason) const {
        outPaths.clear();
        outBaselineMembers.clear();
        outExpectedPairPolicy = fasticc::PathCasePolicy::Unknown;
        outPairDirectory.clear();
        outFailReason.clear();
        if (displayPath.empty()) return false;

        FileIdentityRecord openedIdentity{};
        const auto roleIndex = CompareRoleIndex(compareRole);
        if (comparePane >= 0 &&
            SamePath(compareSession_.PanePath()[roleIndex], displayPath)) {
            openedIdentity = compareSession_.PaneIdentity()[roleIndex];
        } else if (SamePath(displayedSourceIdentityPath_, displayPath)) {
            openedIdentity = displayedSourceIdentity_;
        } else {
            openedIdentity = CachedFolderIdentity(displayPath);
        }

        if (settings_.rawJpegGroupBrowse && workspaceMode_ == WorkspaceMode::Normal) {
            if (!folderBrowse_.HasFullScanIdentityAuthority()) {
                outFailReason = L"照片配对快照已过时或身份未确认，已取消删除";
                return false;
            }
            const auto fingerprint = folderBrowse_.FindFolderFingerprint(LogicalCacheKey(displayPath));
            if (!fingerprint || !fingerprint->identity.valid ||
                fingerprint->source != fasticc::FolderFingerprintSource::FullScan) {
                outFailReason = L"照片配对快照已过时或身份未确认，已取消删除";
                return false;
            }
            outPaths.push_back(displayPath);
            outBaselineMembers.emplace_back(
                displayPath, openedIdentity.valid ? openedIdentity : fingerprint->identity);
            return true;
        }

        outPaths.push_back(displayPath);
        outBaselineMembers.emplace_back(displayPath, openedIdentity);

        const auto projectionPolicy = folderBrowse_.CompleteFolderProjectionPolicy();
        const auto displayKey = LogicalCacheKey(displayPath);
        for (const auto& asset : photoAssets_) {
            if (asset.displayPath != displayPath && asset.displayKey != displayKey) continue;
            if (!asset.rawPath.empty() && asset.rawPath != displayPath) {
                if (asset.casePolicy == fasticc::PathCasePolicy::Unknown ||
                    (projectionPolicy != fasticc::PathCasePolicy::Unknown &&
                     asset.casePolicy != projectionPolicy) ||
                    !asset.displayIdentity.valid || !asset.rawIdentity.valid) {
                    outPaths.clear();
                    outBaselineMembers.clear();
                    outFailReason = L"照片配对快照已过时或身份未确认，已取消删除";
                    return false;
                }
                const auto rawKey = fasticc::MakeLogicalPathKey(
                    asset.rawPath, L"", asset.casePolicy);
                const auto assetKey = fasticc::MakeLogicalPathKey(
                    displayPath, L"", asset.casePolicy);
                if (!rawKey.empty() && !(rawKey == assetKey)) {
                    outExpectedPairPolicy = asset.casePolicy;
                    outPairDirectory = std::filesystem::path(displayPath).parent_path().wstring();
                    outBaselineMembers.front().second =
                        openedIdentity.valid ? openedIdentity : asset.displayIdentity;
                    outPaths.push_back(asset.rawPath);
                    outBaselineMembers.emplace_back(asset.rawPath, asset.rawIdentity);
                }
            }
            break;
        }
        return !outPaths.empty();
    }

    void RefreshFolderAfterImageDeletion(const DeletePhotoAsyncResult& result) {
        BeginDeleteReplacement(result.displayPath, result.deleteDirection);
        if (folderBrowse_.HasExplicitInputSource()) {
            const DeletedBrowseRestoreContext emptyCtx = result.undoRecord.HasAnyRecordContent()
                ? result.undoRecord.browseRestoreContext
                : CaptureDeletedBrowseRestoreContext(result.displayPath, result.paths);
            files_.erase(std::remove_if(files_.begin(), files_.end(), [&](const auto& path) {
                return std::find(result.paths.begin(), result.paths.end(), path) != result.paths.end();
            }), files_.end());
            if (files_.empty()) {
                lastEmptyBrowseFolderPath_ = emptyCtx.folderPath;
                lastEmptyBrowseExplicitSource_ = true;
                lastEmptyBrowseCasePolicy_ = fasticc::PathCasePolicy::Unknown;
                folderBrowse_.ClearExplicitInputSource();
            } else {
                lastEmptyBrowseFolderPath_.clear();
                lastEmptyBrowseExplicitSource_ = false;
                folderBrowse_.InstallExplicitInputSource(files_);
            }
            RebuildNavigationIndex();
            folderBrowse_.ClearRawJpegGroupProjection();
            sequenceSession_.ResetCandidateFlags(files_.size());
            InvalidateNormalThumbnailBrowserCandidateCache();
            CancelThumbnailDimensionProbes();
            PruneThumbnailInputSelection();
            const auto replacement = ImageIndexAfterDeletion(files_, result.displayPath, result.neighbor);
            currentIndex_ = replacement.value_or(files_.size());
            if (!replacement) {
                deleteVisualState_ = DeleteVisualState::NoReplacement;
                StartDeleteExitAnimation(true);
            }
            ResetEditSession();
            LoadCurrent();
            return;
        }
        const std::wstring& scanTarget = result.neighbor.empty() ? result.displayPath : result.neighbor;
        if (result.success && LogicalCacheKey(CurrentSourcePath()) == LogicalCacheKey(result.displayPath) &&
            ApplyVerifiedBrowseChange(result.displayPath, result.paths, {}, scanTarget, nullptr, true)) {
            if (files_.empty()) {
                deleteVisualState_ = DeleteVisualState::NoReplacement;
                StartDeleteExitAnimation(true);
            }
            ResetEditSession();
            LoadCurrent();
            return;
        }
        folderBrowse_.SetPendingFolderPath(scanTarget);
        folderBrowse_.SetFolderRefreshInProgress(true);
        const auto generation = folderBrowse_.NextScanGeneration();
        BeginOverlayLease(fasticc::OverlayLeaseKind::FolderRefresh, generation, L"正在刷新文件夹…");
        QueueFolderScan(scanTarget, generation, false, true,
            fasticc::PostDeleteBrowseSelection{result.displayPath, result.deleteDirection});
    }

    bool DeletePhotoAsset(
        std::wstring displayPath,
        bool confirm,
        int comparePane = -1,
        CompareRole compareRole = CompareRole::Original,
        bool fromThumbnailSelection = false,
        const FileIdentityRecord* expectedIdentity = nullptr,
        const std::vector<std::pair<std::wstring, FileIdentityRecord>>* requestedMembers = nullptr,
        const SplitExportAsyncResult* splitExport = nullptr,
        bool sourceChangeConfirmed = false,
        bool preflightVerified = false) {
        DrainDeletePhotoChannel(false);
        if (shuttingDown_.load(std::memory_order_acquire)) return false;
        // Product capability is checked before dirty/tool/OCR/Undo handling.
        // A refusal owns presentation only, never a save or delete request.
        if (!splitExport && !fasticc::OperationGate::NativeRecycleAvailable()) {
            pendingThumbnailDeletePresentation_.reset();
            ShowToast(fasticc::OperationGate::NativeRecycleUnavailableReason());
            return false;
        }
        if (splitExport && (FAILED(splitExport->result) || !splitExport->removeSourceAfterExport ||
            splitExport->outputs.empty() || splitExport->outputs.size() != splitExport->outputIdentities.size() ||
            !SamePath(splitExport->sourcePath, displayPath) || !SamePath(displayPath, CurrentSourcePath()) ||
            !expectedIdentity || !SameFileIdentity(*expectedIdentity, splitExport->sourceIdentity) ||
            !requestedMembers || requestedMembers->size() != 1u || comparePane >= 0 || fromThumbnailSelection)) return false;
        if (!preflightVerified && !sourceChangeConfirmed && expectedIdentity && (!expectedIdentity->valid ||
            !SameFileIdentity(*expectedIdentity, QueryFileIdentity(displayPath)))) {
            ShowToast(L"文件已被其他程序替换，已取消保存后的删除", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        FileIdentityRecord deletionIdentity = expectedIdentity ? *expectedIdentity : FileIdentityRecord{};
        if (displayPath.empty()) {
            pendingThumbnailDeletePresentation_.reset();
            return false;
        }
        // Delete uses the same OperationGate as menu/button/keyboard entry. The
        // gate owns all async publication/load conditions that can make source
        // destruction unsafe; no input surface may maintain a private copy.
        const fasticc::OperationGateDecision deleteGate = splitExport
            ? CurrentOperationGate().CanRemoveSplitSource() : CurrentOperationGate().CanDelete();
        if (!deleteGate.allowed) {
            pendingThumbnailDeletePresentation_.reset();
            ShowToast(OperationGateReason(deleteGate.block));
            return false;
        }
        std::vector<std::pair<std::wstring, FileIdentityRecord>> capturedMembers;
        std::vector<std::wstring> paths;
        fasticc::PathCasePolicy expectedPairPolicy = fasticc::PathCasePolicy::Unknown;
        std::wstring pairDirectory;
        bool asyncVersionVerifyNeeded = false;
        if (requestedMembers) {
            capturedMembers = *requestedMembers;
            if (!sourceChangeConfirmed && !preflightVerified) {
                for (const auto& member : capturedMembers) {
                    if (!member.second.valid || !SameFileIdentity(member.second, QueryFileIdentity(member.first))) {
                        ShowToast(L"源文件集合已发生变化，已取消保存后的删除", fasticc::UiToastKind::WarningOrError);
                        return false;
                    }
                    paths.push_back(member.first);
                }
            } else {
                for (const auto& member : capturedMembers) paths.push_back(member.first);
                const auto displayIt = std::find_if(capturedMembers.begin(), capturedMembers.end(),
                    [&](const auto& member) { return SamePath(member.first, displayPath); });
                if (displayIt != capturedMembers.end()) deletionIdentity = displayIt->second;
            }
            if (std::none_of(paths.begin(), paths.end(), [&](const auto& member) {
                    return SamePath(member, displayPath); })) return false;
        } else {
            std::wstring planError;
            if (!CaptureOrdinaryDeletePlan(
                    displayPath, comparePane, compareRole, paths, capturedMembers,
                    expectedPairPolicy, pairDirectory, planError)) {
                pendingThumbnailDeletePresentation_.reset();
                ShowToast(planError.empty() ? L"照片配对快照已过时或身份未确认，已取消删除" : planError,
                    fasticc::UiToastKind::WarningOrError);
                return false;
            }
            asyncVersionVerifyNeeded = !splitExport && !expectedIdentity &&
                !sourceChangeConfirmed && !preflightVerified;
        }
        if (paths.empty()) {
            ShowToast(L"照片配对快照已过时或身份未确认，已取消删除", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        const bool presentationMatches = pendingThumbnailDeletePresentation_ &&
            SamePath(pendingThumbnailDeletePresentation_->path, displayPath);
        if (presentationMatches) {
            fromThumbnailSelection = true;
        } else if (!fromThumbnailSelection) {
            pendingThumbnailDeletePresentation_.reset();
        }
        const bool deletingCurrentNormalPhoto = workspaceMode_ == WorkspaceMode::Normal &&
            SamePath(displayPath, CurrentSourcePath());

        // When dirty edits or a confirmation dialog are present on an unverified
        // interactive delete (outside the synchronous controlled-input sink),
        // inspect disk versions on the background worker BEFORE showing the
        // dirty-save or delete prompt or mutating UI/OCR state.
        const bool preflightOnly = !controlledInputCapture_ && asyncVersionVerifyNeeded &&
            ((deletingCurrentNormalPhoto && dirty_) || (confirm && settings_.confirmDelete));

        if (!preflightOnly && deletingCurrentNormalPhoto && dirty_ && !splitExport && !sourceChangeConfirmed) {
            if (IsChromaMode()) {
                if (HasPendingChromaAction()) CancelPendingChromaAction();
                FinishChromaMode();
            }
            if (settings_.autoSaveEdits) {
                if (IsCompareVisualMode()) ToggleCompareMode();
                const fasticc::ViewerSaveRequest saveRequest{
                    false, MakePostCommitAction(
                        fasticc::EditCommitPostActionKind::DeleteSource, displayPath, -1, &capturedMembers)};
                if (!SaveCurrentEdits(saveRequest)) {
                    pendingThumbnailDeletePresentation_.reset();
                    return false;
                }
                if (recipeSave_.PendingCount() > 0u) ShowToast(L"保存完成后将移入回收站");
                return true;
            }
            const std::wstring promptMessage = CurrentUnsavedEditsPromptSummary() +
                L"\n\n是：保存后继续\n否：放弃修改\n取消：留在当前图片";
            const int choice = ShowCenteredMessageBox(
                hwnd_,
                promptMessage.c_str(),
                L"Qiewer",
                MB_YESNOCANCEL | MB_ICONWARNING | MB_DEFBUTTON1);
            if (choice == IDCANCEL || choice == 0) {
                pendingThumbnailDeletePresentation_.reset();
                return false;
            }
            if (choice == IDYES) {
                if (IsCompareVisualMode()) ToggleCompareMode();
                const fasticc::ViewerSaveRequest saveRequest{
                    true, MakePostCommitAction(
                        fasticc::EditCommitPostActionKind::DeleteSource, displayPath, -1, &capturedMembers)};
                if (!SaveCurrentEdits(saveRequest)) {
                    pendingThumbnailDeletePresentation_.reset();
                    return false;
                }
                if (recipeSave_.PendingCount() > 0u) ShowToast(L"保存完成后将移入回收站");
                return true;
            }
            if (choice == IDNO) {
                dirty_ = false;
            }
        }
        const auto thumbnailTarget = fromThumbnailSelection ? ThumbnailInputDeleteTarget() : std::nullopt;
        const auto presentation = (!preflightOnly && fromThumbnailSelection && presentationMatches)
            ? std::exchange(pendingThumbnailDeletePresentation_, std::nullopt)
            : (preflightOnly ? std::optional<ThumbnailDeletePresentation>{} : (pendingThumbnailDeletePresentation_.reset(), std::nullopt));
        const std::wstring thumbnailDirectory = presentation ? presentation->directory :
            fromThumbnailSelection ? ThumbnailCommittedDirectory() : std::wstring{};
        const std::wstring thumbnailNeighbor = presentation ? presentation->neighbor : thumbnailTarget ? thumbnailTarget->neighbor : std::wstring{};
        const std::uint64_t thumbnailCandidateRevision = presentation ? presentation->candidateRevision : normalThumbnailCandidateRevision_;
        if (!preflightOnly && CaptureControlledInputAction(L"Delete")) {
            controlledInputDeleteTarget_ = displayPath;
            return true;
        }
        if (!preflightOnly && deletingCurrentNormalPhoto) CancelOcr();
        if (!preflightOnly && confirm && settings_.confirmDelete && !sourceChangeConfirmed) {
            std::wstring message = paths.size() > 1u
                ? L"确定将以下 JPG/RAW 配对文件一起移入回收站吗？\n"
                : L"确定将此文件移入回收站吗？\n";
            for (const auto& path : paths) message += L"\n" + std::filesystem::path(path).filename().wstring();
            if (ShowCenteredMessageBox(hwnd_, message.c_str(), L"删除图片", MB_YESNO | MB_ICONWARNING) != IDYES) return false;
        }

        const std::wstring neighbor = splitExport ? splitExport->outputs.front() : ExistingNeighborForPath(displayPath, paths);
        const auto splitRemoval = splitExport ? std::make_shared<SplitExportAsyncResult>(*splitExport) : nullptr;
        int deleteDirection = 1;
        if (!neighbor.empty()) {
            std::size_t deletingIndex = files_.size();
            std::size_t neighborIndex = files_.size();
            for (std::size_t i = 0; i < files_.size(); ++i) {
                if (SamePath(files_[i], displayPath)) deletingIndex = i;
                if (SamePath(files_[i], neighbor)) neighborIndex = i;
            }
            if (deletingIndex < files_.size() && neighborIndex < files_.size() &&
                neighborIndex < deletingIndex) {
                deleteDirection = -1;
            }
        }
        const DeletedBrowseRestoreContext browseRestoreContext = splitExport
            ? DeletedBrowseRestoreContext{}
            : CaptureDeletedBrowseRestoreContext(displayPath, paths);
        const auto controlledRecycleHook = (!splitExport && ControlledGuiValidationMode())
            ? controlledNativeRecycleHook_
            : ControlledNativeRecycleHook{};

        if (!ArmOwnerCompletionTimer()) {
            pendingThumbnailDeletePresentation_.reset();
            ShowToast(L"无法启动删除结果通知", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        deletePhotoBusy_ = true;
        const std::uint64_t generation = ++deletePhotoGeneration_;
        BeginOverlayLease(fasticc::OverlayLeaseKind::UserSaveAction, generation,
            splitRemoval ? L"正在准备可撤销删除…"
                         : (preflightOnly ? L"正在检查文件状态…" : L"正在移入回收站…"));
        const bool fromComparePane = comparePane >= 0;
        if (!preflightOnly && !splitRemoval && deletingCurrentNormalPhoto &&
            !fromComparePane && !neighbor.empty() &&
            workspaceMode_ == WorkspaceMode::Normal && !folderBrowse_.FolderScanPending()) {
            EnqueuePrefetchCandidates({neighbor}, false, ForegroundPreviewEdge(), false, false);
        }
        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back(
                [this, generation, paths, capturedMembers, displayPath, neighbor, deleteDirection,
                 deletingCurrentNormalPhoto, fromComparePane, comparePane, compareRole,
                 fromThumbnailSelection, thumbnailDirectory, thumbnailNeighbor, thumbnailCandidateRevision,
                 deletionIdentity, splitRemoval, expectedPairPolicy, pairDirectory,
                 asyncVersionVerifyNeeded, preflightOnly, sourceChangeConfirmed, confirm,
                 browseRestoreContext, controlledRecycleHook]() mutable {
                    std::unique_ptr<DeletePhotoAsyncResult> result;
                    bool sourceRemovalAttempted = false;
                    const auto cancelled = [this, generation]() {
                        return shuttingDown_.load(std::memory_order_acquire) ||
                            deletePhotoGeneration_.load(std::memory_order_acquire) != generation;
                    };
                    const auto publishDeleteTerminalFailure = [&](bool removalAttempted) {
                        if (removalAttempted) {
                            if (result) {
                                if (result->undoRecord.source == DeletedAssetUndoSource::Checkpoint) {
                                    std::wstring diagnostic;
                                    PreserveDeleteRecoveryOnPartialRecycle(result->undoRecord, diagnostic);
                                }
                                if (!cancelled() && (result->undoRecord.HasRestorableMembers() ||
                                        !result->undoRecord.files.empty() || !result->paths.empty())) {
                                    result->undoRecord.recoveryRequired = true;
                                    result->undoRecord.containsUncertain = true;
                                    std::lock_guard<std::mutex> lock(deletePhotoFallbackMutex_);
                                    deletePhotoFallbackUndoRecord_.emplace(std::move(result->undoRecord));
                                    deletePhotoFallbackRecycledPaths_ = std::move(result->paths);
                                    deletePhotoFallbackGeneration_ = generation;
                                    deletePhotoFallbackDeletingCurrent_ = deletingCurrentNormalPhoto;
                                } else {
                                    DeleteDeletedAssetUndoRecord(result->undoRecord);
                                }
                            }
                            if (!cancelled()) {
                                deletePhotoTerminalStage_.store(
                                    static_cast<std::uint8_t>(DeletePhotoTerminalStage::CommitAttemptedOrUncertain),
                                    std::memory_order_release);
                                deletePhotoTerminalFailure_.store(generation, std::memory_order_release);
                            }
                        } else {
                            if (result) {
                                DeleteDeletedAssetUndoRecord(result->undoRecord);
                            }
                            if (!cancelled()) {
                                deletePhotoTerminalStage_.store(
                                    static_cast<std::uint8_t>(DeletePhotoTerminalStage::PreflightOrBeforeCommit),
                                    std::memory_order_release);
                                deletePhotoTerminalFailure_.store(generation, std::memory_order_release);
                            }
                        }
                    };
                    try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority priority(
                        deletingCurrentNormalPhoto ? fasticc::TaskPriority::Interactive
                                                   : fasticc::TaskPriority::Background);
                    if (ControlledGuiValidationMode() &&
                        controlledThrowDeletePhotoPreflight_.load(std::memory_order_acquire)) {
                        throw std::runtime_error("controlled delete preflight exception");
                    }
                    result = std::make_unique<DeletePhotoAsyncResult>();
                    result->generation = generation;
                    result->splitSourceRemoval = splitRemoval != nullptr;
                    if (splitRemoval) {
                        result->splitLoadGeneration = splitRemoval->loadGeneration;
                        result->splitContentRevision = splitRemoval->contentRevision;
                        result->splitSourceIdentity = splitRemoval->sourceIdentity;
                        result->splitFirstOutputIdentity = splitRemoval->outputIdentities.front();
                        result->splitFolderProjection = std::move(splitRemoval->folderProjection);
                        result->splitOutputVersions.reserve(splitRemoval->outputs.size());
                        for (std::size_t i = 0u; i < splitRemoval->outputs.size(); ++i)
                            result->splitOutputVersions.emplace_back(splitRemoval->outputs[i], splitRemoval->outputIdentities[i]);
                    }
                    result->paths.clear();
                    result->displayPath = displayPath;
                    result->neighbor = neighbor;
                    result->deleteDirection = deleteDirection;
                    result->deletingCurrentNormalPhoto = deletingCurrentNormalPhoto;
                    result->fromComparePane = fromComparePane;
                    result->comparePane = comparePane;
                    result->compareRole = compareRole;
                    result->fromThumbnailSelection = fromThumbnailSelection;
                    result->thumbnailDirectory = thumbnailDirectory;
                    result->thumbnailNeighbor = thumbnailNeighbor;
                    result->thumbnailCandidateRevision = thumbnailCandidateRevision;
                    result->preflightConfirmFlag = confirm;
                    if (cancelled()) return;

                    if (splitRemoval) {
                        struct ProtectedSplitOutputs {
                            std::vector<HANDLE> handles;
                            ~ProtectedSplitOutputs() { for (HANDLE file : handles) CloseHandle(file); }
                        } protectedOutputs;
                        bool outputsValid = true;
                        protectedOutputs.handles.reserve(splitRemoval->outputs.size());
                        for (std::size_t i = 0u; i < splitRemoval->outputs.size(); ++i) {
                            HANDLE file = CreateFileW(splitRemoval->outputs[i].c_str(), FILE_READ_ATTRIBUTES,
                                FILE_SHARE_READ, nullptr, OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
                            if (file == INVALID_HANDLE_VALUE) { outputsValid = false; break; }
                            protectedOutputs.handles.push_back(file);
                            if (!SameFileIdentity(splitRemoval->outputIdentities[i], fasticc::QueryFileHandleIdentity(file))) {
                                outputsValid = false;
                                break;
                            }
                        }
                        std::vector<std::pair<std::wstring, FileIdentityRecord>> identitiesAfterBackup;
                        if (!outputsValid) {
                            result->error = L"切片已变化或被占用，原图已保留。";
                        } else if (!PrepareDeletedAssetUndoRecord(
                                paths, displayPath, deletingCurrentNormalPhoto, result->undoRecord,
                                deletionIdentity.valid ? &deletionIdentity : nullptr, &identitiesAfterBackup,
                                cancelled, &capturedMembers, &result->error)) {
                            result->error = L"无法创建删除撤销点，因此没有删除图片。\n" + result->error;
                        } else if (cancelled()) {
                            DeleteDeletedAssetUndoRecord(result->undoRecord);
                            return;
                        } else if (std::any_of(identitiesAfterBackup.begin(), identitiesAfterBackup.end(),
                                [](const auto& entry) { return !SameFileIdentity(entry.second,
                                    QueryFileIdentity(entry.first)); })) {
                            DeleteDeletedAssetUndoRecord(result->undoRecord);
                            result->error = L"图片在建立撤销点后发生变化，已取消删除。";
                        } else {
                            DeletedAssetUndoRecord pending = std::move(result->undoRecord);
                            result->undoRecord = {};
                            result->undoRecord.source = DeletedAssetUndoSource::Checkpoint;
                            result->undoRecord.recoveryRequired = true;
                            result->undoRecord.displayPath = displayPath;
                            result->undoRecord.wasCurrentNormalPhoto = deletingCurrentNormalPhoto;
                            result->undoRecord.files = pending.files;
                            result->undoRecord.backupIdentities = std::move(pending.backupIdentities);
                            result->undoRecord.recoveryPaths = std::move(pending.recoveryPaths);
                            pending.files.clear();
                            bool completed = true;
                            FileCommitActivity commitActivity(
                                activeFileCommitCount_, fileCommitActivityRevision_, shuttingDown_, fileCommitAdmissionMutex_);
                            if (!commitActivity.Allowed() || cancelled()) {
                                result->error = L"关闭中，未启动图片回收；原文件保留。";
                                completed = false;
                            } else {
                                sourceRemovalAttempted = true;
                                result->sourceRemovalAttempted = true;
                                for (std::size_t member = 0; member < identitiesAfterBackup.size(); ++member) {
                                    if (cancelled()) {
                                        completed = false;
                                        result->error = L"删除任务已取消；撤销备份已保留。";
                                        break;
                                    }
                                    const auto& expected = identitiesAfterBackup[member];
                                    result->paths.push_back(expected.first);
                                    if (!fasticc::FileCommitTransaction::DeleteOwnedFile(expected.first, expected.second)) {
                                        result->paths.pop_back();
                                        result->error = L"原图移除失败，原图和撤销备份均保留。";
                                        completed = false;
                                    }
                                    break;
                                }
                            }
                            if (!completed) result->undoRecord.recoveryRequired = true;
                            DeleteDeletedAssetUndoRecord(pending);
                            result->success = completed;
                        }
                    } else {
                        // Ordinary deletion path: ZERO checkpoint copies, ZERO
                        // .qiewer_undo / .map files. Verify disk identities off
                        // the UI thread, then recycle directly via Windows Recycle Bin.
                        std::vector<std::pair<std::wstring, FileIdentityRecord>> verifiedMembers;
                        bool preflightReady = true;
                        if (expectedPairPolicy != fasticc::PathCasePolicy::Unknown &&
                            !pairDirectory.empty()) {
                            const auto currentPolicy = fasticc::QueryFolderPathCasePolicy(pairDirectory);
                            if (currentPolicy != expectedPairPolicy) {
                                result->error = L"照片配对快照已过时或身份未确认，已取消删除";
                                preflightReady = false;
                            }
                        }
                        if (preflightReady) {
                            verifiedMembers.reserve(capturedMembers.size());
                            std::wstring changedFiles;
                            for (const auto& member : capturedMembers) {
                                const auto current = QueryFileIdentity(
                                    member.first, fasticc::FileIdentityQuerySite::WriteBoundary, false);
                                if (!current.valid || !current.hasStableFileId) {
                                    result->error = L"文件不存在、被占用或无法确认身份，未执行删除";
                                    preflightReady = false;
                                    break;
                                }
                                if (asyncVersionVerifyNeeded && !SameFileIdentity(member.second, current)) {
                                    if (!changedFiles.empty()) changedFiles += L"\n";
                                    changedFiles += member.first;
                                } else if (!asyncVersionVerifyNeeded && !SameFileIdentity(member.second, current)) {
                                    result->error = L"文件在确认期间再次变化，已取消删除，请重试";
                                    preflightReady = false;
                                    break;
                                }
                                verifiedMembers.emplace_back(member.first, current);
                            }
                            if (preflightReady && !changedFiles.empty()) {
                                result->needsChangedSourceConfirmation = true;
                                result->changedFilesList = std::move(changedFiles);
                                result->preflightMembers = std::move(verifiedMembers);
                                preflightReady = false;
                            } else if (preflightReady && preflightOnly) {
                                result->needsPreflightDirtyOrConfirm = true;
                                result->preflightMembers = std::move(verifiedMembers);
                                preflightReady = false;
                            }
                        }

                        if (preflightReady) {
                            result->undoRecord.source = DeletedAssetUndoSource::NativeRecycle;
                            result->undoRecord.displayPath = displayPath;
                            result->undoRecord.wasCurrentNormalPhoto = deletingCurrentNormalPhoto;
                            result->undoRecord.fromThumbnailSelection = fromThumbnailSelection;
                            result->undoRecord.thumbnailDirectory = thumbnailDirectory;
                            result->undoRecord.browseRestoreContext = browseRestoreContext;
                            bool completed = true;
                            FileCommitActivity commitActivity(
                                activeFileCommitCount_, fileCommitActivityRevision_, shuttingDown_, fileCommitAdmissionMutex_);
                            if (!commitActivity.Allowed() || cancelled()) {
                                result->error = L"关闭中，未启动图片回收；原文件保留。";
                                completed = false;
                            } else {
                                sourceRemovalAttempted = true;
                                result->sourceRemovalAttempted = true;
                                for (const auto& expected : verifiedMembers) {
                                    if (cancelled()) {
                                        completed = false;
                                        result->error = L"删除任务已取消。";
                                        break;
                                    }
                                    const auto recycled =
                                        (ControlledGuiValidationMode() && controlledRecycleHook)
                                        ? controlledRecycleHook(expected.first, &expected.second, cancelled)
                                        : fasticc::FileCommitTransaction::RecycleNativeSource(
                                            expected.first, &expected.second, nullptr, cancelled);
                                    if (recycled.recycled) {
                                        if (!RecordSuccessfulRecycle(
                                                *result, expected.first, recycled, expected.second)) {
                                            completed = false;
                                        }
                                    } else {
                                        result->undoRecord.containsUncertain = true;
                                        result->error = recycled.error.empty()
                                            ? L"部分成员未能移入回收站。" : recycled.error;
                                        completed = false;
                                        break;
                                    }
                                }
                            }
                            if (!completed) result->undoRecord.recoveryRequired = true;
                            result->success = completed;
                        }
                    }

                    if (cancelled()) {
                        std::wstring recoveryDiagnostic;
                        if (sourceRemovalAttempted) {
                            PreserveDeleteRecoveryOnPartialRecycle(
                                result->undoRecord, recoveryDiagnostic);
                        }
                        DeleteDeletedAssetUndoRecord(result->undoRecord);
                        return;
                    }
                    const HWND owner = hwnd_;
                    const bool admissionAllowed = !(ControlledGuiValidationMode() &&
                        controlledFailDeletePhotoAdmission_.load(std::memory_order_acquire));
                    const auto publication = admissionAllowed
                        ? deletePhotoMailbox_.PublishRetained(std::move(result),
                            [this, owner](std::uintptr_t id) {
                                return ControlledN09PostAllowed() && owner && PostMessageW(
                                    owner, kMessageDeletePhotoReady, 0, static_cast<LPARAM>(id));
                            })
                        : fasticc::UiPayloadMailbox<DeletePhotoAsyncResult>::PublishResult{};
                    if (publication.id == 0u) {
                        publishDeleteTerminalFailure(sourceRemovalAttempted);
                    }
                    } catch (...) {
                        publishDeleteTerminalFailure(sourceRemovalAttempted);
                    }
                });
        } catch (...) {
            deletePhotoBusy_ = false;
            CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::UserSaveAction, generation);
            if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
            ShowToast(L"无法启动删除任务", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        if (!preflightOnly && deletingCurrentNormalPhoto) BeginDeleteAcceptedPulse(displayPath);
        UpdateToolbarState();
        InvalidateImageViewport();
        return true;
    }

    void HandleDeletePhotoReady(DeletePhotoAsyncResult* rawResult) {
        std::unique_ptr<DeletePhotoAsyncResult> result(rawResult);
        if (!result || result->generation != deletePhotoGeneration_.load()) {
            if (result) {
                if (result->sourceRemovalAttempted) {
                    std::wstring diagnostic;
                    PreserveDeleteRecoveryOnPartialRecycle(result->undoRecord, diagnostic);
                    DeleteDeletedAssetUndoRecord(result->undoRecord);
                } else DeleteDeletedAssetUndoRecord(result->undoRecord);
            }
            return;
        }
        std::uint64_t expectedFallback = result->generation;
        deletePhotoTerminalFailure_.compare_exchange_strong(expectedFallback, 0u, std::memory_order_acq_rel);
        {
            std::lock_guard<std::mutex> lock(deletePhotoFallbackMutex_);
            if (deletePhotoFallbackGeneration_ == result->generation) {
                deletePhotoFallbackUndoRecord_.reset();
                deletePhotoFallbackRecycledPaths_.clear();
                deletePhotoFallbackGeneration_ = 0u;
                deletePhotoFallbackDeletingCurrent_ = false;
            }
        }
        deletePhotoBusy_ = false;
        CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::UserSaveAction, result->generation);

        if (result->needsChangedSourceConfirmation) {
            DeleteDeletedAssetUndoRecord(result->undoRecord);
            if (result->deletingCurrentNormalPhoto) ResetDeleteVisualState();
            UpdateToolbarState();
            InvalidateImageViewport();
            if (shuttingDown_.load() || result->preflightMembers.empty()) return;
            const std::wstring message =
                L"以下文件自打开或目录扫描后已被修改或替换，当前显示可能不是磁盘上的最新内容：\n\n" +
                result->changedFilesList +
                L"\n\n是否将磁盘上的当前文件移入回收站？\n"
                L"继续删除不会把当前未保存的编辑写入这些文件。";
            if (ShowCenteredMessageBox(hwnd_, message.c_str(), L"文件已变化",
                    MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2) == IDYES) {
                DeletePhotoAsset(
                    result->displayPath, false, result->comparePane, result->compareRole,
                    result->fromThumbnailSelection, &result->preflightMembers.front().second,
                    &result->preflightMembers, nullptr, true);
            } else {
                pendingThumbnailDeletePresentation_.reset();
            }
            return;
        }

        if (result->needsPreflightDirtyOrConfirm) {
            DeleteDeletedAssetUndoRecord(result->undoRecord);
            UpdateToolbarState();
            InvalidateImageViewport();
            if (!shuttingDown_.load() && !result->preflightMembers.empty()) {
                DeletePhotoAsset(
                    result->displayPath, result->preflightConfirmFlag, result->comparePane, result->compareRole,
                    result->fromThumbnailSelection, &result->preflightMembers.front().second,
                    &result->preflightMembers, nullptr, false, true);
            }
            return;
        }

        if (!result->success && result->paths.empty()) {
            if (result->deletingCurrentNormalPhoto) ResetDeleteVisualState();
            if (result->sourceRemovalAttempted) {
                PreserveDeleteRecoveryOnPartialRecycle(result->undoRecord, result->error);
            }
            if (result->undoRecord.HasAnyRecordContent() && !result->undoRecord.files.empty()) {
                // Keep checkpoint reachable for retry when Split/recovery owns backups.
                result->undoRecord.recoveryRequired = true;
                result->undoRecord.containsUncertain = true;
                PushDeletedAssetUndoRecord(std::move(result->undoRecord));
            } else {
                DeleteDeletedAssetUndoRecord(result->undoRecord);
            }
            if (!shuttingDown_.load()) {
                if (result->splitSourceRemoval) {
                    ShowCenteredMessageBox(
                        hwnd_, result->error.empty() ? L"删除失败。" : result->error.c_str(),
                        L"Qiewer", MB_OK | MB_ICONERROR);
                } else {
                    ShowToast(result->error.empty() ? L"未能移入回收站" : result->error,
                        fasticc::UiToastKind::WarningOrError);
                }
            }
            UpdateToolbarState();
            InvalidateImageViewport();
            return;
        }

        // The display member is the exact first asset selected by the folder
        // owner. Do not use case-folded SamePath here: a successful companion
        // delete must not make an unchanged display appear deleted.
        const bool displayWasRecycled = std::find(
            result->paths.begin(), result->paths.end(), result->displayPath) != result->paths.end();
        const std::wstring currentPath = CurrentSourcePath();
        const bool originalNormalViewMoved = result->deletingCurrentNormalPhoto &&
            (workspaceMode_ != WorkspaceMode::Normal ||
             LogicalCacheKey(currentPath) != LogicalCacheKey(result->displayPath));
        result->deletingCurrentNormalPhoto = result->deletingCurrentNormalPhoto &&
            displayWasRecycled && !originalNormalViewMoved;
        if (result->splitSourceRemoval && result->success && displayWasRecycled) {
            result->undoRecord.sessionUndoOnly = AcceptSplitUndoForClose(result->undoRecord, result->splitOutputVersions);
        }
        const bool recordedUndo = result->undoRecord.HasRestorableMembers();
        PushDeletedAssetUndoRecord(std::move(result->undoRecord));
        if (!result->success && !shuttingDown_.load()) {
            if (result->splitSourceRemoval) {
                ShowCenteredMessageBox(hwnd_, result->error.c_str(), L"部分删除完成", MB_OK | MB_ICONWARNING);
            } else {
                ShowToast(result->error.empty() ? L"部分文件未能移入回收站" : result->error,
                    fasticc::UiToastKind::WarningOrError);
            }
        }
        if (displayWasRecycled) ApplyThumbnailDeletionSelection(*result);
        for (const auto& path : result->paths) {
            SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, path.c_str(), nullptr);
        }
        InvalidateCachedPaths(result->paths, false);

        if (result->splitSourceRemoval) {
            // The disk effect and Undo remain valid even if the user has
            // navigated meanwhile; only the originating view may auto-jump.
            if (result->success && displayWasRecycled && !shuttingDown_.load() &&
                result->splitLoadGeneration == imageLoad_.CurrentGeneration() &&
                result->splitContentRevision == contentMutationRevision_ &&
                !folderBrowse_.InitialPathResolvePending() &&
                SamePath(displayedSourceIdentityPath_, result->displayPath) &&
                SameFileIdentity(displayedSourceIdentity_, result->splitSourceIdentity) &&
                CurrentOperationGate().CanReplaceSource().allowed &&
                SamePath(CurrentSourcePath(), result->displayPath) &&
                SameFileIdentity(result->splitFirstOutputIdentity, QueryFileIdentity(result->neighbor))) {
                ResetDeleteVisualState();
                // This explicit target must not be filtered by a retained
                // explicit-input list or replaced with an ordinary neighbor.
                dirty_ = false;
                if (!ApplySplitFolderMutation(result->displayPath, result->splitOutputVersions,
                        result->splitFolderProjection.get(), true))
                    OpenPath(result->neighbor);
            }
            ShowToast(L"切片已保存，原图已移除；关闭前可用 Ctrl+Z 恢复原图", fasticc::UiToastKind::Undoable);
            UpdateToolbarState();
            InvalidateImageViewport();
            return;
        }

        if (result->success && !result->paths.empty() && !shuttingDown_.load()) {
            const bool unrecoverable = !result->unrecoverableRecycleNotes.empty() || !recordedUndo;
            std::wstring message = result->paths.size() == 1u
                ? L"已移入回收站：" + std::filesystem::path(result->paths.front()).filename().wstring()
                : L"已将 " + std::to_wstring(result->paths.size()) + L" 个文件移入回收站";
            if (unrecoverable) {
                message += L"（未取得回收站恢复标识，无法应用内撤销）";
                ShowToast(message, fasticc::UiToastKind::WarningOrError);
            } else {
                if (!deletedAssetUndoBusy_ && workspaceMode_ == WorkspaceMode::Normal &&
                    (!editWorkspaceRuntime_.Session().Active() || !editWorkspaceRuntime_.Session().CanUndo())) {
                    const std::wstring shortcut = ModeGuidanceBoundAction(
                        fasticc::ShortcutAction::Undo, fasticc::ShortcutContext::Normal);
                    if (!shortcut.empty()) {
                        message += ThumbnailInputActive() ? L" · 返回看图后按 " : L" · 按 ";
                        message += shortcut + L" 撤销";
                    }
                }
                ShowToast(message, fasticc::UiToastKind::Undoable);
            }
        }

        if (result->fromComparePane) {
            if (!displayWasRecycled) {
                InvalidateVisibleComparePanes();
                UpdateToolbarState();
                return;
            }
            if (result->compareRole == CompareRole::Original) {
                CancelAutoCompareTransfer();
                compareSession_.ClearAllPendingLoadsAndInvalidate();
                SetWorkspaceMode(WorkspaceMode::Normal);
                ClearComparePanes();
                        currentImage_.reset();
                currentImageMatchesSource_ = false;
                ReleaseCurrentImagePresentation();
                LayoutToolbarButtons();
                UpdateToolbarState();
                UpdateTitle();
                RefreshFolderAfterImageDeletion(*result);
                InvalidateImageViewport();
                return;
            }
                ClearCompareRoleContent(result->compareRole);
            InvalidateVisibleComparePanes();
            UpdateToolbarState();
            return;
        }

        if (result->deletingCurrentNormalPhoto) {
            RefreshFolderAfterImageDeletion(*result);
            UpdateToolbarState();
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else if (result->fromThumbnailSelection) {
            UpdateToolbarState();
            InvalidateImageViewport();
        } else if (!originalNormalViewMoved && displayWasRecycled && !result->neighbor.empty()) {
            if (!result->success || !ApplyVerifiedBrowseChange(currentPath, result->paths, {}, currentPath)) {
                folderBrowse_.SetPendingFolderPath(result->neighbor);
                QueueFolderScan(result->neighbor, folderBrowse_.NextScanGeneration());
            }
        } else if (originalNormalViewMoved && displayWasRecycled && workspaceMode_ == WorkspaceMode::Normal &&
            !currentPath.empty() && !folderBrowse_.FolderScanPending() &&
            SamePath(std::filesystem::path(currentPath).parent_path().wstring(),
                std::filesystem::path(result->displayPath).parent_path().wstring())) {
            if (!result->success || !ApplyVerifiedBrowseChange(currentPath, result->paths, {}, currentPath)) {
                folderBrowse_.SetPendingFolderPath(currentPath);
                QueueFolderScan(currentPath, folderBrowse_.NextScanGeneration());
            }
        }
    }

    bool MovePathToRecycleBin(const std::wstring& path, const FileIdentityRecord& expectedIdentity) {
        const std::vector<FileIdentityRecord> expectedVersions{expectedIdentity};
        return MovePathsToRecycleBin(std::vector<std::wstring>{path}, &expectedVersions);
    }

    bool SaveImageToChosenPath(
        const DecodedImage& image,
        const std::wstring& path,
        const GUID& container,
        const std::wstring& metadataSource,
        std::wstring* errorMessage = nullptr,
        IWICImagingFactory* factoryOverride = nullptr,
        const fasticc::AppSettings* settingsOverride = nullptr,
        const std::function<bool()>& shouldCancel = std::function<bool()>(),
        const FileIdentityRecord* replacementIdentity = nullptr,
        int jpegQualityOverride = -1,
        bool preservePngColorSemantics = false,
        unsigned int densityDpi = 0u,
        const std::function<bool()>& beginCommit = {},
        FileIdentityRecord* committedIdentity = nullptr,
        const BatchNativeColorInput* nativeColorInput = nullptr) {
        if (!factoryOverride) factoryOverride = wicFactory_;
        const fasticc::AppSettings& saveSettings = settingsOverride ? *settingsOverride : settings_;
        if (path.empty()) return false;

        // Encode beside the destination and publish with a non-replacing move.
        // BuildUniqueEditedPath is only a naming hint; another process may create
        // that name before our encode finishes, so never DeleteFileW(path).
        const std::wstring temporary = BuildSiblingTemporaryPath(path, L".save");
        FileIdentityRecord stagedIdentity{};
        const HRESULT hr = EncodeImageToFile(
            temporary, container, image,
            jpegQualityOverride >= 0 ? jpegQualityOverride : saveSettings.cropJpegQuality,
            metadataSource, factoryOverride, preservePngColorSemantics, densityDpi, &stagedIdentity,
            nativeColorInput);
        if (FAILED(hr)) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            wchar_t message[192]{};
            swprintf_s(message, L"保存失败：0x%08X", static_cast<unsigned>(hr));
            if (errorMessage) *errorMessage = message;
            else ShowCenteredMessageBox(hwnd_, message, L"Qiewer", MB_OK | MB_ICONERROR);
            return false;
        }
        const UINT expectedWidth = nativeColorInput ? nativeColorInput->width : image.width;
        const UINT expectedHeight = nativeColorInput ? nativeColorInput->height : image.height;
        const bool expectSavedAlpha = ContainerRequiresAlphaVerification(container) &&
            !(nativeColorInput && nativeColorInput->model == BatchNativeColorModel::Cmyk) &&
            (nativeColorInput ? nativeColorInput->meaningfulAlpha : HasMeaningfulAlpha(image));
        if (!VerifySavedImageFile(
                temporary, expectedWidth, expectedHeight, expectSavedAlpha,
                &container, factoryOverride, false,
                nativeColorInput == nullptr && !preservePngColorSemantics,
                nativeColorInput, shouldCancel)) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            if (errorMessage) *errorMessage = L"保存文件重新解码校验失败，原文件未做任何处理。";
            else ShowCenteredMessageBox(hwnd_, L"保存文件校验失败，原文件未做任何处理。",
                L"Qiewer", MB_OK | MB_ICONERROR);
            return false;
        }
        if (ControlledGuiValidationMode() && controlledPreparedFileHook_)
            controlledPreparedFileHook_(temporary);
        if (shouldCancel && shouldCancel()) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            if (errorMessage) *errorMessage = L"保存任务已被更新版本替代。";
            return false;
        }

        if (beginCommit && !beginCommit()) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            if (errorMessage) *errorMessage = L"保存请求在提交前已取消。";
            return false;
        }
        FileCommitActivity commitActivity(activeFileCommitCount_, fileCommitActivityRevision_, shuttingDown_, fileCommitAdmissionMutex_);
        if (!commitActivity.Allowed()) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            if (errorMessage) *errorMessage = L"关闭中，禁止新写盘提交。";
            return false;
        }
        const fasticc::FileCommitPublishResult publish = replacementIdentity
            ? fasticc::FileCommitTransaction::ReplaceSource(path, temporary, replacementIdentity, false, &stagedIdentity)
            : fasticc::FileCommitTransaction::PublishNew(temporary, path, &stagedIdentity);
        if (!publish.committed) {
            if (replacementIdentity) {
                fasticc::AppendDiagnosticLog(L"FILE_RECOVERY",
                    L"replace-source stage=" + (publish.stage.empty() ? std::wstring(L"unknown") : publish.stage) +
                    L" Windows=" + std::to_wstring(publish.errorCode));
            }
            if (publish.recoveryPath.empty())
                fasticc::FileCommitTransaction::DeleteOwnedFile(temporary,
                    publish.retainedStagedIdentity.valid ? publish.retainedStagedIdentity : stagedIdentity);
            const std::wstring message = publish.error.empty()
                ? L"无法发布保存文件。" : publish.error;
            if (errorMessage) *errorMessage = message;
            else ShowCenteredMessageBox(hwnd_, message.c_str(), L"Qiewer", MB_OK | MB_ICONERROR);
            return false;
        }
        if (!publish.error.empty() || !publish.recoveryPath.empty()) {
            fasticc::AppendDiagnosticLog(L"FILE_RECOVERY", publish.error + L" " + publish.recoveryPath);
            if (errorMessage) *errorMessage = publish.error + L" " + publish.recoveryPath;
        }
        SHChangeNotify(replacementIdentity ? SHCNE_UPDATEITEM : SHCNE_CREATE,
            SHCNF_PATHW, path.c_str(), nullptr);
        if (committedIdentity) *committedIdentity = publish.committedIdentity;
        return true;
    }

    void RememberCurrentPathForNextSession() {
        const std::wstring path = CurrentSourcePath();
        if (path.empty()) return;
        settings_.lastViewedPath = path;
        // This immediate close-time write also commits any pending debounced
        // geometry/strength changes, so cancel the timer first and avoid a second
        // identical atomic INI replacement from WM_DESTROY.
        KillTimer(hwnd_, kSettingsDebounceTimerId);
        settingsSavePending_ = false;
        fasticc::SaveSettings(settings_);
    }

    bool EnsureRecipeSaveWorker() {
        if (shuttingDown_.load()) return false;
        std::lock_guard<std::mutex> startLock(workerStartMutex_);
        if (recipeSave_.WorkerJoinable() &&
            WaitForSingleObject(recipeSave_.WorkerNativeHandle(), 0u) == WAIT_OBJECT_0) {
            recipeSave_.JoinWorker();
        }
        if (recipeSave_.WorkerJoinable()) return true;
        try {
            StartRecipeSaveWorker();
        } catch (...) {
            return false;
        }
        return recipeSave_.WorkerJoinable();
    }

    static int PureJpegLosslessQuarterTurnsForSave(const RecipeSaveAsyncResult& result) noexcept {
        if (!fasticc::IsJpegFamilyExtension(result.sourcePath) ||
            IsRawExtension(result.sourcePath) || IsPsdExtension(result.sourcePath)) {
            return 0;
        }
        if (!result.renderSourcePath.empty() &&
            !SamePath(result.renderSourcePath, result.sourcePath)) {
            return 0;
        }
        if (!result.recipeSource ||
            result.recipeSource->IsAnimated() || HasMeaningfulAlpha(*result.recipeSource)) {
            return 0;
        }
        if (!result.overwriteRequested) {
            if (result.copyOptions.explicitChoice) {
                if (result.copyOptions.format != fasticc::SaveFormat::Jpeg) return 0;
                if (result.recipeSource->sourceCmyk &&
                    result.copyOptions.colorSpace == fasticc::SaveCopyColorSpace::Rgb) {
                    return 0;
                }
            } else {
                const fasticc::SaveFormat defaultFmt = fasticc::ResolveDefaultCopyFormat(
                    fasticc::SaveFormatFromExtension(result.sourcePath), false,
                    result.saveSettings.saveOpaqueAsJpeg,
                    result.saveSettings.editDefaultSaveFormat, false);
                if (defaultFmt != fasticc::SaveFormat::Jpeg) return 0;
            }
        }
        if (!result.editSessionSave) return 0;
        const auto& state = result.editSessionState;
        if (state.convertToCmyk || state.convertToRgb || state.renderBaseState || state.autoOptimize.enabled ||
            !state.color.IsIdentity() || !state.mask.IsIdentity() || state.matte.enabled) {
            return 0;
        }
        for (const auto& item : state.annotation.objects) {
            if (item.enabled && !item.points.empty()) return 0;
        }
        const auto& crop = state.crop;
        if (crop.enabled || crop.flipHorizontal || crop.flipVertical ||
            crop.HasResize() || crop.HasExpand() || crop.outputDpi != 0u ||
            std::fabs(crop.rotationDegrees) > 1e-4f ||
            std::fabs(crop.scale - 1.0) > 1e-4) {
            return 0;
        }
        return ((crop.quarterTurns % 4) + 4) % 4;
    }

    bool RenderRecipeSavePayload(
        RecipeSaveAsyncResult& result,
        IWICImagingFactory* saveFactory,
        const std::function<bool()>& cancelled) {
        std::shared_ptr<DecodedImage> renderSource = result.recipeSource;
        const std::wstring renderPath = result.renderSourcePath.empty()
            ? result.sourcePath : result.renderSourcePath;
        if (!IsRawExtension(renderPath)) {
            const UINT sourceWidth = (!result.recipeSource || result.recipeSource->sourceWidth == 0u)
                ? (result.recipeSource ? result.recipeSource->width : 0u) : result.recipeSource->sourceWidth;
            const UINT sourceHeight = (!result.recipeSource || result.recipeSource->sourceHeight == 0u)
                ? (result.recipeSource ? result.recipeSource->height : 0u) : result.recipeSource->sourceHeight;
            std::wstring memoryReason;
            const double planes = IsPsdExtension(renderPath) ? 6.0 : 3.4;
            if (!HeavyImageOperationWithinBudget(
                    sourceWidth, sourceHeight, planes, &memoryReason)) {
                result.error = memoryReason;
            } else if (!saveFactory) {
                result.error = L"后台保存无法创建完整质量解码器。";
            } else {
                std::shared_ptr<DecodedImage> fullSource;
                const HRESULT decodeHr = DecodePath(
                    saveFactory, renderPath, L"", fullSource,
                    0u, false, false, cancelled);
                if (FAILED(decodeHr) || !fullSource || fullSource->displayProxy) {
                    result.error = L"无法重新取得完整分辨率源图；为避免低分辨率覆盖，保存已取消。";
                } else {
                    renderSource = std::move(fullSource);
                }
            }
        }
        if (result.error.empty() && renderSource) {
            if (result.editSessionSave) {
                fasticc::EditSessionRenderOptions renderOptions{};
                renderOptions.produceDisplayPixels = false;
                renderOptions.applyCropTransform = true;
                renderOptions.applyAnnotations = true;
                fasticc::EditSessionRenderResult execution{};
                result.rendered = fasticc::RenderEditSession(
                    *renderSource, result.editSessionState, renderOptions, cancelled, &result.error,
                    &restoreExecutionService_, &execution);
                if (execution.restoreRequested && (execution.restoreDegraded ||
                    execution.restoreStatus != fasticc::RestoreSdkRunStatus::Success)) {
                    result.rendered.reset();
                    if (result.error.empty()) result.error =
                        L"自动优化未成功完成；完整质量保存已取消，请恢复 SDK 后重试。";
                }
                if (result.rendered && result.editSessionState.convertToCmyk) {
                    result.rendered->sourceCmyk = true;
                } else if (result.rendered && result.editSessionState.convertToRgb) {
                    result.rendered->sourceCmyk = false;
                }
            } else {
                fasticc::AutoOptimizeComponentsResult execution{};
                result.rendered = fasticc::ApplyEditRecipe(
                    *renderSource, result.recipe, cancelled, &result.error,
                    &restoreExecutionService_, &execution);
                if (execution.requested && !execution.Succeeded()) {
                    result.rendered.reset();
                    if (result.error.empty()) result.error =
                        L"自动优化未成功完成；完整质量保存已取消，请恢复 SDK 后重试。";
                }
            }
        }
        return static_cast<bool>(result.rendered);
    }

    enum class LosslessJpegStageResult {
        Committed,
        FallbackToFullEncode,
        FailedAfterBeginCommit,
        Aborted
    };

    LosslessJpegStageResult TryStageAndCommitLosslessJpegRotation(
        const std::wstring& source,
        const std::wstring& targetPath,
        bool overwriteSource,
        const DecodedImage& sourceImage,
        int quarterTurns,
        bool ignoredBrokenIcc,
        IWICImagingFactory* factoryOverride,
        const FileIdentityRecord* expectedIdentity,
        const std::function<bool()>& shouldCancel,
        const std::function<bool()>& beginCommit,
        FileIdentityRecord* committedIdentity,
        std::wstring* errorMessage) {
        const std::wstring temporary = BuildSiblingTemporaryPath(targetPath, L".jpg");
        FileIdentityRecord stagedIdentity{};
        const HRESULT hr = fasticc::RotateJpegLosslesslyQuarterTurns(
            source, temporary, quarterTurns, &stagedIdentity);
        if (hr != S_OK) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            return LosslessJpegStageResult::FallbackToFullEncode;
        }
        if (ignoredBrokenIcc &&
            !StripAllJpegIccBlocksFileInPlace(temporary, &stagedIdentity, &stagedIdentity)) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            return LosslessJpegStageResult::FallbackToFullEncode;
        }
        UINT expectedWidth = sourceImage.sourceWidth ? sourceImage.sourceWidth : sourceImage.width;
        UINT expectedHeight = sourceImage.sourceHeight ? sourceImage.sourceHeight : sourceImage.height;
        if ((quarterTurns & 1) != 0) std::swap(expectedWidth, expectedHeight);
        if (!VerifySavedImageFile(temporary, expectedWidth, expectedHeight, false,
                &GUID_ContainerFormatJpeg, factoryOverride, true, false)) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            return LosslessJpegStageResult::FallbackToFullEncode;
        }
        if (ControlledGuiValidationMode() && controlledPreparedFileHook_) {
            controlledPreparedFileHook_(temporary);
        }
        if (shouldCancel && shouldCancel()) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            if (errorMessage) *errorMessage = L"保存任务已被更新版本替代。";
            return LosslessJpegStageResult::Aborted;
        }
        if (beginCommit && !beginCommit()) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            if (errorMessage) *errorMessage = L"保存请求在提交前已取消。";
            return LosslessJpegStageResult::Aborted;
        }
        if (overwriteSource) {
            return ReplaceOriginalFile(
                targetPath, temporary, fasticc::policy::kPreserveFileTimesOnRotate,
                errorMessage, expectedIdentity, committedIdentity, &stagedIdentity)
                ? LosslessJpegStageResult::Committed
                : LosslessJpegStageResult::FailedAfterBeginCommit;
        }
        FileCommitActivity commitActivity(activeFileCommitCount_, fileCommitActivityRevision_, shuttingDown_, fileCommitAdmissionMutex_);
        if (!commitActivity.Allowed()) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(temporary, stagedIdentity);
            if (errorMessage) *errorMessage = L"关闭中，禁止新写盘提交。";
            return LosslessJpegStageResult::FailedAfterBeginCommit;
        }
        const fasticc::FileCommitPublishResult publish =
            fasticc::FileCommitTransaction::PublishNew(temporary, targetPath, &stagedIdentity);
        if (!publish.committed) {
            if (publish.recoveryPath.empty()) {
                fasticc::FileCommitTransaction::DeleteOwnedFile(
                    temporary, publish.retainedStagedIdentity.valid ? publish.retainedStagedIdentity : stagedIdentity);
            }
            if (errorMessage) {
                *errorMessage = publish.error.empty() ? L"无法发布保存文件。" : publish.error;
            }
            return LosslessJpegStageResult::FailedAfterBeginCommit;
        }
        if (!publish.error.empty() || !publish.recoveryPath.empty()) {
            fasticc::AppendDiagnosticLog(L"FILE_RECOVERY", publish.error + L" " + publish.recoveryPath);
            if (errorMessage) *errorMessage = publish.error + L" " + publish.recoveryPath;
        }
        SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, targetPath.c_str(), nullptr);
        if (committedIdentity) *committedIdentity = publish.committedIdentity;
        return LosslessJpegStageResult::Committed;
    }

    void StartRecipeSaveWorker() {
        recipeSave_.StartWorker([this]() {
            fasticc::PrepareCurrentThreadCrashDiagnostics();
            const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            IWICImagingFactory* saveFactory = nullptr;
            const HRESULT factoryHr = CoCreateInstance(
                CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(&saveFactory));
            for (;;) {
                std::unique_ptr<RecipeSaveAsyncResult> result = recipeSave_.WaitTakeNext();
                if (!result) break;

                fasticc::ScopedTaskPriority taskPriority(fasticc::TaskPriority::Background);
                const auto cancelled = [this, token = result->latestGenerationToken,
                                            generation = result->generation]() {
                    return shuttingDown_.load() ||
                        (token && token->load(std::memory_order_acquire) != generation);
                };
                const int losslessTurns = PureJpegLosslessQuarterTurnsForSave(*result);
                // Serialize full-resolution operations without an uninterruptible
                // mutex wait. During close, a worker waiting behind compression
                // must be able to abandon the queue instead of making the UI wait
                // forever in join().
                auto heavyOperationLock = AcquireHeavyOperation(fasticc::HeavyAdmissionLane::RecipeSave, cancelled);
                try {
                    if (heavyOperationLock.owns_lock() && !cancelled()) {
                        MarkControlledHeavyBusiness(fasticc::HeavyAdmissionLane::RecipeSave, false);
                        if (losslessTurns == 0) {
                            RenderRecipeSavePayload(
                                *result, SUCCEEDED(factoryHr) ? saveFactory : nullptr, cancelled);
                        }
                    } else {
                        result->error = L"保存任务已被更新版本替代。";
                    }
                    if ((result->rendered || losslessTurns != 0) && result->error.empty() && !cancelled()) {
                        if (FAILED(factoryHr) || !saveFactory) {
                            result->error = L"后台保存无法创建 WIC 编码器。";
                        } else {
                            result->diskSaveAttempted = true;
                            result->diskSaved = SaveRenderedRecipeResult(
                                *result, result->outputPath, saveFactory, &result->saveSettings, cancelled);
                            if (!result->diskSaved && result->error.empty()) {
                                result->error = L"完整质量结果已生成，但后台写入或校验输出文件失败。";
                            }
                        }
                    }
                } catch (const std::bad_alloc&) {
                    result->error = L"内存不足，无法生成或保存完整质量结果。";
                } catch (...) {
                    result->error = L"后台生成或保存完整质量结果时发生异常。";
                }

                RecipeSaveAsyncResult* completion = result.get();
                const auto publication = recipeSaveMailbox_.PublishRetained(std::move(result),
                    [this, completion](std::uintptr_t id) {
                        const bool posted = PostMessageW(hwnd_, kMessageRecipeSaveReady,
                            static_cast<WPARAM>(id), 0) != FALSE;
                        completion->completionUndelivered = !posted;
                        return posted;
                    });
                if (!publication.id) {
                    if (!recipeSave_.RecordUndeliveredResult(result) && result) {
                        const auto retired = recipeSave_.AccountCompletion(result->sourcePath, result->generation,
                            result->recipeRevision, fasticc::RecipeSaveTerminalKind::Undelivered);
                        recipeFallbackRetiredAction_.store(retired.retiredPostActionAuthority,
                            std::memory_order_release);
                        recipeFallbackTerminalPending_.store(true, std::memory_order_release);
                        if (result->diskSaved && !result->backupPath.empty()) {
                            fasticc::AppendDiagnosticLog(L"RECIPE_COMMITTED_CHECKPOINT",
                                L"undelivered source=" + result->sourcePath + L" backup=" + result->backupPath);
                        } else if (!result->backupPath.empty()) RetireUncommittedRecipeCheckpoint(*result);
                    }
                }
            }
            SafeRelease(saveFactory);
            if (SUCCEEDED(comHr)) CoUninitialize();
        });
    }

    void RequestRecipeSaveWorkerStop() {
        recipeSave_.RequestWorkerStop();
        if (recipeSave_.WorkerJoinable()) CancelSynchronousIo(recipeSave_.WorkerNativeHandle());
    }

    void StopRecipeSaveWorker() {
        RequestRecipeSaveWorkerStop();
        recipeSave_.JoinWorker();
        auto pending = recipeSaveMailbox_.CloseAndTake();
        for (auto& entry : pending) RetireRecipeSaveOnClose(std::move(entry.second));
        DrainUndeliveredRecipeSaves(true);
    }

    void RetireUncommittedRecipeCheckpoint(RecipeSaveAsyncResult& result) {
        if (result.backupPath.empty()) return;
        // Only an unchanged source proves that failed preparation/commit has
        // left no recovery obligation. An uncertain source keeps its durable map.
        if (SameFileIdentity(result.sourceFileIdentity, QueryFileIdentity(result.sourcePath))) {
            DeleteUndoBackupFile(result.backupPath);
            result.backupPath.clear();
        } else {
            result.warning = L"恢复备份保留在：" + result.backupPath;
            fasticc::AppendDiagnosticLog(L"FILE_RECOVERY", L"unsettled recipe source=" +
                result.sourcePath + L" checkpoint=" + result.backupPath);
        }
    }

    void RetireRecipeSaveOnClose(std::unique_ptr<RecipeSaveAsyncResult> result) {
        if (!result) return;
        recipeSave_.AccountCompletion(result->sourcePath, result->generation,
            result->recipeRevision, fasticc::RecipeSaveTerminalKind::Undelivered);
        recipeSave_.TakePostAction(result->sourcePath, result->generation, result->recipeRevision, result->sourceFileIdentity.logicalPathKey);
        if (result->diskSaved && !result->backupPath.empty()) {
            fasticc::AppendDiagnosticLog(L"RECIPE_COMMITTED_CHECKPOINT",
                L"closing source=" + result->sourcePath + L" backup=" + result->backupPath);
        } else if (!result->backupPath.empty()) RetireUncommittedRecipeCheckpoint(*result);
    }

    void DrainDeletePhotoChannel(bool closing) {
        while (auto result = deletePhotoMailbox_.TakeOldest()) {
            if (!closing) HandleDeletePhotoReady(result.release());
            else {
                std::wstring diagnostic;
                if (result->sourceRemovalAttempted) PreserveDeleteRecoveryOnPartialRecycle(result->undoRecord, diagnostic);
                else DeleteDeletedAssetUndoRecord(result->undoRecord);
            }
        }
        const auto failedGen = deletePhotoTerminalFailure_.exchange(0u, std::memory_order_acq_rel);
        if (failedGen != 0u) {
            const auto stage = static_cast<DeletePhotoTerminalStage>(
                deletePhotoTerminalStage_.exchange(0u, std::memory_order_acq_rel));
            std::optional<DeletedAssetUndoRecord> fallbackRecord;
            std::vector<std::wstring> fallbackPaths;
            {
                std::lock_guard<std::mutex> lock(deletePhotoFallbackMutex_);
                if (deletePhotoFallbackGeneration_ == failedGen) {
                    fallbackRecord = std::move(deletePhotoFallbackUndoRecord_);
                    fallbackPaths = std::move(deletePhotoFallbackRecycledPaths_);
                    deletePhotoFallbackUndoRecord_.reset();
                    deletePhotoFallbackRecycledPaths_.clear();
                    deletePhotoFallbackGeneration_ = 0u;
                    deletePhotoFallbackDeletingCurrent_ = false;
                }
            }
            if (!closing && !shuttingDown_.load(std::memory_order_acquire) &&
                failedGen == deletePhotoGeneration_.load(std::memory_order_acquire)) {
                deletePhotoBusy_ = false;
                CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::UserSaveAction, failedGen);
                ResetDeleteVisualState();
                pendingThumbnailDeletePresentation_.reset();
                if (stage == DeletePhotoTerminalStage::PreflightOrBeforeCommit) {
                    ShowToast(L"删除任务在执行前中断，原文件未修改", fasticc::UiToastKind::WarningOrError);
                } else {
                    if (fallbackRecord && (fallbackRecord->HasRestorableMembers() || !fallbackRecord->files.empty())) {
                        PushDeletedAssetUndoRecord(std::move(*fallbackRecord));
                        fallbackRecord.reset();
                    }
                    if (!fallbackPaths.empty()) {
                        for (const auto& recycledPath : fallbackPaths) {
                            SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, recycledPath.c_str(), nullptr);
                        }
                        InvalidateCachedPaths(fallbackPaths, false);
                    }
                    if (workspaceMode_ == WorkspaceMode::Normal &&
                        !ActiveBrowseDirectoryPath().empty() &&
                        !folderBrowse_.HasExplicitInputSource()) {
                        const std::wstring refreshAnchor = CurrentSourcePath().empty()
                            ? ActiveBrowseDirectoryPath() : CurrentSourcePath();
                        QueueFolderScan(refreshAnchor, folderBrowse_.NextScanGeneration(), true, true);
                    }
                    ShowToast(L"删除结果未能完整投递，部分文件可能已移入回收站或保留恢复备份，请检查当前目录/回收站",
                        fasticc::UiToastKind::WarningOrError);
                }
                UpdateToolbarState();
                InvalidateImageViewport();
            } else if (fallbackRecord) {
                std::wstring diagnostic;
                PreserveDeleteRecoveryOnPartialRecycle(*fallbackRecord, diagnostic);
                DeleteDeletedAssetUndoRecord(*fallbackRecord);
            }
        }
    }

    void DrainDeletedAssetUndoChannel(bool closing) {
        while (auto result = deletedAssetUndoMailbox_.TakeOldest()) {
            if (!closing) HandleDeletedAssetUndoReady(result.release());
            else { std::wstring diagnostic; PreserveDeleteRecoveryOnPartialRecycle(result->record, diagnostic); }
        }
        const auto failedGen = deletedAssetUndoTerminalFailure_.exchange(0u, std::memory_order_acq_rel);
        if (failedGen != 0u) {
            std::optional<DeletedAssetUndoRecord> fallbackRecord;
            bool attemptedRestore = false;
            {
                std::lock_guard<std::mutex> lock(deletedAssetUndoFallbackMutex_);
                if (deletedAssetUndoFallbackGeneration_ == failedGen) {
                    fallbackRecord = std::move(deletedAssetUndoFallbackRecord_);
                    attemptedRestore = deletedAssetUndoFallbackAttemptedRestore_;
                    deletedAssetUndoFallbackRecord_.reset();
                    deletedAssetUndoFallbackGeneration_ = 0u;
                    deletedAssetUndoFallbackAttemptedRestore_ = false;
                }
            }
            if (!closing && !shuttingDown_.load(std::memory_order_acquire) &&
                failedGen == deletedAssetUndoGeneration_.load(std::memory_order_acquire)) {
                deletedAssetUndoBusy_ = false;
                ResetDeleteVisualState();
                CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::UndoRestore, failedGen);
                if (fallbackRecord && (fallbackRecord->HasRestorableMembers() || !fallbackRecord->files.empty())) {
                    fallbackRecord->recoveryRequired = true;
                    deletedAssetUndoStack_.push_back(std::move(*fallbackRecord));
                    ShowToast(
                        attemptedRestore
                            ? L"撤销删除结果未能完整投递，部分文件可能已恢复，剩余项已保留可按 Ctrl+Z 重试"
                            : L"撤销删除任务未能执行，记录已保留，可按 Ctrl+Z 重试",
                        fasticc::UiToastKind::WarningOrError);
                } else {
                    ShowToast(L"撤销删除结果未能完整投递，请检查当前目录或回收站",
                        fasticc::UiToastKind::WarningOrError);
                }
                UpdateToolbarState();
                InvalidateImageViewport();
            } else if (fallbackRecord) {
                std::wstring diagnostic;
                PreserveDeleteRecoveryOnPartialRecycle(*fallbackRecord, diagnostic);
                DeleteDeletedAssetUndoRecord(*fallbackRecord);
            }
        }
    }

    void DrainUndeliveredRecipeSaves(bool closing) {
        if (drainingUndeliveredRecipeSaves_) return;
        drainingUndeliveredRecipeSaves_ = true;
        if (recipeFallbackTerminalPending_.exchange(false, std::memory_order_acq_rel)) {
            const auto authority = recipeFallbackRetiredAction_.exchange(0u, std::memory_order_acq_rel);
            if (authority && postCommitActionAuthority_.Matches(authority)) CancelPostCommitActionAuthority();
            if (const auto drain = recipeSave_.TakeDrainPostActionIfDrained(recipeSave_.PendingCount()))
                RetirePostCommitActionAuthority(drain->authority);
            if (!closing) UpdateAggregateRecipeSaveOverlay(recipeSave_.PendingCount());
        }
        DrainDeletePhotoChannel(closing);
        DrainDeletedAssetUndoChannel(closing);
        while (auto result = recipeSaveMailbox_.TakeOldest()) {
            if (closing) RetireRecipeSaveOnClose(std::move(result));
            else {
                const bool delivered = !result->completionUndelivered;
                HandleRecipeSaveReady(result.release(), delivered);
            }
        }
        auto results = recipeSave_.TakeUndeliveredResults();
        for (auto& result : results) {
            if (!result) continue;
            if (!closing) {
                HandleRecipeSaveReady(result.release(), false);
            } else {
                RetireRecipeSaveOnClose(std::move(result));
            }
        }
        drainingUndeliveredRecipeSaves_ = false;
    }

    void CancelPendingRecipeSavesForShutdown() {
        // Every active save checks a per-source generation token before the final
        // atomic commit. Invalidate running work and drop queued work atomically in
        // the owner so pending-save accounting cannot retain cancelled queue entries.
        recipeSave_.CancelGenerationsAndDropQueued();
        heavyDiskIoMutex_.NotifyCancel();
        if (recipeSave_.WorkerJoinable()) {
            CancelSynchronousIo(recipeSave_.WorkerNativeHandle());
        }
    }

    // UI admission failures must not escape through the Win32 event handler.
    // A failed reservation/publication leaves the prior admitted save intact.
    std::optional<RecipeSaveSubmissionAuthority> TryPrepareRecipeSaveAdmission(
        const std::wstring& source,
        std::uint64_t revision,
        const fasticc::LogicalPathKey& knownKey) {
        try {
            return recipeSave_.BeginSubmission(source, revision, knownKey);
        } catch (...) {
            return std::nullopt;
        }
    }

    bool TryPublishRecipeSaveAdmission(
        std::unique_ptr<RecipeSaveAsyncResult> result,
        const fasticc::RecipeSavePostActionRegistration* action) {
        try {
            return recipeSave_.EnqueueLatest(
                std::move(result),
                [](const std::wstring& left, const std::wstring& right) { return SamePath(left, right); },
                fasticc::RecipeSaveAdmissionFault::None,
                action);
        } catch (...) {
            return false;
        }
    }

    bool QueueRecipeSaveSnapshot(
        const std::wstring& source,
        const std::shared_ptr<DecodedImage>& recipeSource,
        const std::shared_ptr<DecodedImage>& undoPreview,
        const fasticc::EditRecipe& recipe,
        bool cropOutput,
        bool notifyUser,
        bool overwriteRequested,
        const FileIdentityRecord& sourceFileIdentity,
        RecipeSaveSubmissionAuthority* queuedAuthority = nullptr,
        const fasticc::EditCommitPostAction& postAction = {},
        const fasticc::SaveCopyOptions& copyOptions = {}) {
        if (!recipeSource || recipe.Empty() || source.empty()) return false;
        if ((hwnd_ && !ArmOwnerCompletionTimer()) || !EnsureRecipeSaveWorker()) {
            ShowToast(L"无法启动后台保存任务", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        if (const auto existing = recipeSave_.CurrentSubmissionAuthority(
                source, recipe.revision, sourceFileIdentity.logicalPathKey)) {
            if (queuedAuthority) *queuedAuthority = *existing;
            if (hwnd_) ArmOwnerCompletionTimer();
            if (postAction.kind == fasticc::EditCommitPostActionKind::None) return true;
            const std::uint64_t authority = postCommitActionAuthority_.Begin();
            BindPendingThumbnailDeletePresentationAuthority(postAction, authority, source);
            if (recipeSave_.AttachPostActionToLatest(
                    source, recipe.revision, postAction, authority, sourceFileIdentity.logicalPathKey)) {
                return true;
            }
            CancelPostCommitActionAuthority();
            return false;
        }

        auto result = std::make_unique<RecipeSaveAsyncResult>();
        result->recipeRevision = recipe.revision;
        result->sourcePath = source;
        result->undoPreview = undoPreview;
        result->sourceFileIdentity = sourceFileIdentity;
        result->recipeSource = recipeSource;
        result->recipe = recipe;
        result->saveSettings = settings_;
        result->notifyUser = notifyUser;
        result->cropOutput = cropOutput;
        result->overwriteRequested = overwriteRequested;
        result->copyOptions = copyOptions;
        result->saveSettings.overwriteOriginal = overwriteRequested;
        const auto previousPostActionAuthority = recipeSave_.PendingPostActionAuthority(
            source, sourceFileIdentity.logicalPathKey);
        auto preparedAuthority = TryPrepareRecipeSaveAdmission(
            source, recipe.revision, sourceFileIdentity.logicalPathKey);
        if (!preparedAuthority) {
            ShowToast(L"无法准备后台保存任务，已保留原有保存请求", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        fasticc::RecipeSaveSubmissionAuthority& authority = *preparedAuthority;
        const auto cancelReservation = [&](const RecipeSaveSubmissionAuthority*) {
            recipeSave_.CancelSubmission(source, authority.generation, recipe.revision);
        };
        std::unique_ptr<const RecipeSaveSubmissionAuthority, decltype(cancelReservation)>
            reservation(&authority, cancelReservation);
        result->generation = authority.generation;
        result->latestGenerationToken = authority.token;
        result->sourceToken.sourcePath = source;
        result->sourceToken.sourceIdentity = sourceFileIdentity;
        result->sourceToken.sessionRevision = recipe.revision;
        result->sourceToken.submissionGeneration = authority.generation;
        const std::uint64_t postActionAuthority =
            postAction.kind == fasticc::EditCommitPostActionKind::None
                ? 0u : postCommitActionAuthority_.Reserve();
        fasticc::RecipeSavePostActionRegistration actionRegistration;
        if (postActionAuthority != 0u) {
            actionRegistration = {authority.generation, recipe.revision, postActionAuthority, postAction};
        }
        if (!TryPublishRecipeSaveAdmission(
                std::move(result), postActionAuthority ? &actionRegistration : nullptr)) {
            return false;
        }
        reservation.release();
        if (postActionAuthority != 0u) {
            postCommitActionAuthority_.Activate(postActionAuthority);
            BindPendingThumbnailDeletePresentationAuthority(postAction, postActionAuthority, source);
        }
        if (previousPostActionAuthority) {
            RetirePostCommitActionAuthority(*previousPostActionAuthority);
        }
        if (queuedAuthority) *queuedAuthority = std::move(authority);
        if (hwnd_) ArmOwnerCompletionTimer();
        UpdateAggregateRecipeSaveOverlay(recipeSave_.PendingCount(), L"正在后台生成完整质量保存结果…");
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    bool QueueEditCommit(
        const fasticc::EditCommitRequest& request,
        fasticc::RecipeSaveSubmissionAuthority* queuedAuthority = nullptr) {
        ClearEditorSaveFeedback();
        const fasticc::OperationGateDecision commitDecision = CurrentOperationGate().CanCommit();
        if (!commitDecision.allowed) {
            if (commitDecision.block == fasticc::OperationGateBlock::EditorTransientAction) {
                ShowToast(OperationGateReason(commitDecision.block));
            }
            return false;
        }
        if ((hwnd_ && !ArmOwnerCompletionTimer()) || !EnsureRecipeSaveWorker()) {
            ShowToast(L"无法启动后台保存任务", fasticc::UiToastKind::WarningOrError);
            return false;
        }

        // Every edit commit submits one immutable EditSession snapshot.  Callers
        // choose semantics with EditCommitRequest; no UI route may compose save,
        // exit and disk-Undo behavior from independent booleans anymore.
        const fasticc::EditSessionState state = CurrentEditSessionState();
        const fasticc::DocumentSession::DocumentSessionSnapshot sessionSnapshot =
            editWorkspaceRuntime_.Session().CaptureSnapshot();
        if (!sessionSnapshot.IsValid()) {
            ShowToast(L"无法捕获当前编辑历史，保存已取消", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        const std::uint64_t revision = sessionSnapshot.revision;
        // Never upgrade an existing edit to an identity queried after editing
        // began. The worker verifies the frozen identity at its write boundary.
        const FileIdentityRecord identity = editWorkspaceRuntime_.SourceIdentity();
        if (!identity.valid) {
            ShowToast(L"无法确认原文件状态，保存已取消", fasticc::UiToastKind::WarningOrError);
            return false;
        }

        const bool overwriteRequested = request.writeMode == fasticc::EditCommitWriteMode::OverwriteOriginal;
        const bool safeOverwrite = overwriteRequested && CurrentSaveCanOverwrite(editWorkspaceRuntime_.SourcePath());
        if (overwriteRequested &&
            request.overwriteRule == fasticc::EditCommitOverwriteRule::RequireSafeOverwrite &&
            !safeOverwrite) {
            ShowToast(CurrentSaveOverwriteBlockReason(editWorkspaceRuntime_.SourcePath()) + L" 已保留在编辑模式",
                fasticc::UiToastKind::WarningOrError);
            return false;
        }

        auto result = std::make_unique<RecipeSaveAsyncResult>();
        result->recipeRevision = revision;
        result->editSessionSave = true;
        result->editSessionState = state;
        result->editSessionSnapshot = sessionSnapshot;
        result->sourcePath = editWorkspaceRuntime_.SourcePath();
        result->renderSourcePath = editWorkspaceRuntime_.OriginalDiskPath();
        result->recipeSource = editWorkspaceRuntime_.OriginalPreview();
        result->undoPreview = CurrentDiskBaselineImage();
        // A completed Fit/Native upgrade may deliberately leave the small
        // first frame in diskBaselineImage_. Keep the verified pre-edit frame
        // for Undo instead of freezing that thumbnail as the restored canvas.
        if (safeOverwrite && request.undoPolicy == fasticc::EditCommitUndoPolicy::InstallDiskBoundary &&
            editBrowseCurrentImageMatchesSource_ && !RasterReadyForViewport(result->undoPreview) &&
            RasterReadyForViewport(editBrowseImageBeforeWorkspace_) &&
            SamePath(editBrowseDisplayedSourceIdentityPath_, result->sourcePath) &&
            fasticc::MatchesStableFileIdentity(identity, editBrowseDisplayedSourceIdentity_)) {
            result->undoPreview = editBrowseImageBeforeWorkspace_;
        }
        fasticc::EditSessionRenderOptions previewOptions{};
        previewOptions.produceDisplayPixels = true;
        previewOptions.applyCropTransform = true;
        previewOptions.applyAnnotations = true;
        if (auto cachedPreview = editWorkspaceRuntime_.LookupRenderedPreview(
                editWorkspaceRuntime_.MakePreviewKey(previewOptions))) {
            result->pendingPreview = std::move(cachedPreview);
        }
        if (result->pendingPreview && result->pendingPreview->displayPixels.empty()) {
            RefreshDisplayPixels(*result->pendingPreview);
        }
        result->sourceFileIdentity = identity;
        result->saveSettings = settings_;
        result->notifyUser = request.notifyUser;
        result->cropOutput = state.crop.enabled;
        result->overwriteRequested = safeOverwrite;
        result->copyOptions = request.copyOptions;
        result->saveSettings.overwriteOriginal = safeOverwrite;
        result->editCommitRequest = request;

        const std::wstring submissionSource = result->sourcePath;
        const auto previousPostActionAuthority = recipeSave_.PendingPostActionAuthority(
            submissionSource, identity.logicalPathKey);
        auto preparedAuthority = TryPrepareRecipeSaveAdmission(
            submissionSource, revision, identity.logicalPathKey);
        if (!preparedAuthority) {
            ShowToast(L"无法准备后台保存任务，当前编辑仍已保留", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        fasticc::RecipeSaveSubmissionAuthority& authority = *preparedAuthority;
        const auto cancelReservation = [&](const RecipeSaveSubmissionAuthority*) {
            recipeSave_.CancelSubmission(submissionSource, authority.generation, revision);
        };
        std::unique_ptr<const RecipeSaveSubmissionAuthority, decltype(cancelReservation)>
            reservation(&authority, cancelReservation);
        fasticc::EditCommitTicket ticket;
        try {
            ticket = editCommitCoordinator_.Prepare(
                request, result->sourcePath, identity, revision, authority.generation);
        } catch (...) {
            ShowToast(L"无法准备编辑提交事务，当前编辑仍已保留", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        if (!ticket.Valid()) {
            ShowToast(L"无法建立编辑提交事务，保存已取消", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        result->editCommitId = ticket.id;
        result->sourceToken = ticket.source;
        result->generation = authority.generation;
        result->latestGenerationToken = authority.token;
        const std::uint64_t postActionAuthority =
            request.postAction.kind == fasticc::EditCommitPostActionKind::None
                ? 0u : postCommitActionAuthority_.Reserve();
        fasticc::RecipeSavePostActionRegistration actionRegistration;
        if (postActionAuthority != 0u) {
            actionRegistration = {authority.generation, revision, postActionAuthority, request.postAction};
        }
        if (!TryPublishRecipeSaveAdmission(
                std::move(result), postActionAuthority ? &actionRegistration : nullptr)) {
            return false;
        }
        reservation.release();
        editCommitCoordinator_.PublishPrepared(std::move(ticket));
        if (postActionAuthority != 0u) {
            postCommitActionAuthority_.Activate(postActionAuthority);
            BindPendingThumbnailDeletePresentationAuthority(
                request.postAction, postActionAuthority, submissionSource);
        }
        if (previousPostActionAuthority) {
            RetirePostCommitActionAuthority(*previousPostActionAuthority);
        }
        if (queuedAuthority) *queuedAuthority = std::move(authority);
        if (hwnd_) ArmOwnerCompletionTimer();
        editWorkspaceRuntime_.MarkSaveQueued();
        UpdateAggregateRecipeSaveOverlay(recipeSave_.PendingCount(), safeOverwrite
            ? L"正在生成完整质量并保存…" : L"正在生成完整质量副本…");
        UpdateToolbarState();
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    bool QueueRecipeSave(
        bool notifyUser,
        bool overwriteRequested,
        const FileIdentityRecord& sourceFileIdentity,
        const fasticc::EditCommitPostAction& postAction = {},
        const fasticc::SaveCopyOptions& copyOptions = {}) {
        if (!editWorkspaceRuntime_.RecipeSourceImage() || editWorkspaceRuntime_.Recipe().Empty() || !sourceFileIdentity.valid) return false;
        return QueueRecipeSaveSnapshot(
            CurrentSourcePath(),
            editWorkspaceRuntime_.RecipeSourceImage(),
            CurrentDiskBaselineImage(),
            editWorkspaceRuntime_.Recipe(),
            editOutputKind_ == EditOutputKind::Crop,
            notifyUser,
            overwriteRequested,
            sourceFileIdentity, nullptr, postAction, copyOptions);
    }

    // All failed save kinds retry through the same atomic owner handoff.
    // A legacy recipe and a detached DocumentSession differ in payload, not
    // in how the pending request replaces its retained failure record.
    bool QueueFailedRecipeSaveSnapshot(const FailedRecipeSaveSnapshot& snapshot) {
        if (snapshot.sourcePath.empty() || !snapshot.sourceFileIdentity.valid ||
            !snapshot.recipeSource ||
            (!snapshot.editSessionSave && snapshot.recipe.Empty())) {
            return false;
        }
        if ((hwnd_ && !ArmOwnerCompletionTimer()) || !EnsureRecipeSaveWorker()) {
            ShowToast(L"无法启动后台保存任务", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        try {
            auto result = std::make_unique<RecipeSaveAsyncResult>();
            result->notifyUser = false;
            if (!snapshot.hasSaveSettings) {
                result->saveSettings = settings_;
            }
            if (!recipeSave_.EnqueueFailedSessionRetry(
                    snapshot,
                    std::move(result),
                    [](const std::wstring& left, const std::wstring& right) { return SamePath(left, right); })) {
                return false;
            }
        } catch (...) {
            // Admission owns the rollback. Never let an allocation failure in
            // a retry escape the UI callback or discard its retained snapshot.
            ShowToast(L"无法准备后台重试，失败编辑快照仍已保留", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        RetireSupersededPostActionForSource(
            snapshot.sourcePath, snapshot.sourceFileIdentity.logicalPathKey);
        if (hwnd_) ArmOwnerCompletionTimer();
        UpdateAggregateRecipeSaveOverlay(recipeSave_.PendingCount(), L"正在后台重试保存…");
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
        return true;
    }

    void RetryFailedRecipeSaves() {
        if (!recipeSave_.HasFailedSaves()) return;
        const std::vector<FailedRecipeSaveSnapshot> retries = recipeSave_.FailedSaveSnapshots();
        for (const FailedRecipeSaveSnapshot& snapshot : retries) {
            QueueFailedRecipeSaveSnapshot(snapshot);
        }
    }

    bool SaveRenderedRecipeResult(
        RecipeSaveAsyncResult& result,
        std::wstring& outputPath,
        IWICImagingFactory* factoryOverride = nullptr,
        const fasticc::AppSettings* settingsOverride = nullptr,
        const std::function<bool()>& shouldCancel = {}) {
        outputPath.clear();
        const int losslessQuarterTurns = PureJpegLosslessQuarterTurnsForSave(result);
        if ((!result.rendered && losslessQuarterTurns == 0) || result.sourcePath.empty()) return false;
        const std::wstring& source = result.sourcePath;
        const fasticc::AppSettings& saveSettings = settingsOverride
            ? *settingsOverride : result.saveSettings;

        // The worker must remain anchored to the exact file that produced the
        // displayed pixels, not merely to whatever happens to exist when the
        // asynchronous save starts. This closes the edit-confirm -> queue race
        // with Photoshop/Illustrator/other external writers.
        const FileIdentityRecord currentSourceIdentity = QueryFileIdentity(
            source, fasticc::FileIdentityQuerySite::WriteBoundary);
        if (!result.sourceToken.MatchesSubmission(
                result.generation, result.recipeRevision, source) ||
            !result.sourceToken.MatchesFile(source, currentSourceIdentity)) {
            result.error = L"原文件在当前画面加载后已被其他程序修改或替换，本次后台保存已取消。";
            return false;
        }
        FileIdentityRecord expectedFileIdentity = result.sourceFileIdentity;

        fasticc::SaveSourceKind kind = fasticc::SaveSourceKind::StaticRaster;
        if (IsRawExtension(source)) kind = fasticc::SaveSourceKind::RawPreview;
        else if (IsPsdExtension(source)) kind = fasticc::SaveSourceKind::PsdPreview;
        else if (result.rendered && result.rendered->IsAnimated()) kind = fasticc::SaveSourceKind::AnimatedImage;

        const bool alpha = result.rendered
            ? HasMeaningfulAlpha(*result.rendered)
            : (result.recipeSource ? HasMeaningfulAlpha(*result.recipeSource) : false);
        const fasticc::SavePolicyDecision decision = fasticc::ResolveSavePolicy({
            kind,
            result.overwriteRequested,
            IsEditableExtension(source),
            IsAlphaCapableEditableExtension(source),
            alpha,
            fasticc::policy::kSavePreviewBesideSource,
            saveSettings.saveOpaqueAsJpeg,
            fasticc::SaveFormatFromExtension(source),
            saveSettings.editDefaultSaveFormat});

        bool saved = false;
        bool commitStarted = false;
        const auto beginCommit = [&]() {
            DelayControlledSourceCommit();
            if (shouldCancel && shouldCancel()) return false;
            if (!recipeSave_.MarkReadyToCommit(source, result.generation, result.recipeRevision)) return false;
            commitStarted = recipeSave_.TryBeginCommit(source, result.generation, result.recipeRevision) ==
                fasticc::RecipeSaveCommitDecision::Started;
            return commitStarted;
        };
        const bool ignoredBrokenIcc = result.recipeSource ? result.recipeSource->ignoredBrokenIcc : false;
        const unsigned int outputDpi = result.editSessionSave ? result.editSessionState.crop.outputDpi : 0u;
        IWICImagingFactory* activeFactory = factoryOverride ? factoryOverride : wicFactory_;
        if (decision.overwriteSource) {
            FileIdentityRecord backupIdentity{};
            result.backupPath = CreateUndoBackup(
                source, &backupIdentity, &expectedFileIdentity, shouldCancel);
            if (result.backupPath.empty()) {
                result.error = L"无法建立覆盖保存的撤销备份；为避免保存后无法撤销，本次保存已取消。";
                return false;
            }
            if (!backupIdentity.valid) {
                RetireUncommittedRecipeCheckpoint(result);
                result.error = L"原文件在建立撤销备份后发生变化，本次保存已取消。";
                return false;
            }
            expectedFileIdentity = backupIdentity;
            const bool forceTargetCmyk = result.editSessionSave && result.editSessionState.convertToCmyk;
            const bool forceTargetRgb = result.editSessionSave && result.editSessionState.convertToRgb;
            LosslessJpegStageResult losslessOutcome = LosslessJpegStageResult::FallbackToFullEncode;
            if (losslessQuarterTurns != 0) {
                losslessOutcome = TryStageAndCommitLosslessJpegRotation(
                    source, source, true, *result.recipeSource, losslessQuarterTurns, ignoredBrokenIcc,
                    activeFactory, &expectedFileIdentity, shouldCancel, beginCommit,
                    &result.committedIdentity, &result.error);
                if (losslessOutcome == LosslessJpegStageResult::Committed) {
                    saved = true;
                } else if (losslessOutcome == LosslessJpegStageResult::FallbackToFullEncode) {
                    if (!result.rendered) {
                        RenderRecipeSavePayload(result, activeFactory, shouldCancel);
                    }
                    if (result.rendered && !(shouldCancel && shouldCancel())) {
                        saved = SaveImageOverPath(
                            *result.rendered, source, ignoredBrokenIcc,
                            &result.error, activeFactory, &saveSettings, shouldCancel,
                            &expectedFileIdentity, beginCommit, &result.committedIdentity, outputDpi,
                            forceTargetCmyk, forceTargetRgb, &result.replacementMetadataRejected);
                        if (saved) {
                            result.warning = L"JPEG 无损旋转不可用，已使用完整质量重编码保存";
                        }
                    }
                }
            } else if (result.rendered) {
                saved = SaveImageOverPath(
                    *result.rendered, source, ignoredBrokenIcc,
                    &result.error, activeFactory, &saveSettings, shouldCancel,
                    &expectedFileIdentity, beginCommit, &result.committedIdentity, outputDpi,
                    forceTargetCmyk, forceTargetRgb, &result.replacementMetadataRejected);
            }
            if (saved) {
                outputPath = source;
            } else {
                RetireUncommittedRecipeCheckpoint(result);
            }
        } else {
            const auto& explicitPath = result.copyOptions.explicitOutputPath;
            const std::filesystem::path folder = std::filesystem::path(explicitPath.empty() ? source : explicitPath).parent_path();
            std::error_code error;
            if (explicitPath.empty()) std::filesystem::create_directories(folder, error);
            else if (!std::filesystem::is_directory(folder, error)) {
                result.error = L"指定保存目录不可用：" + folder.wstring();
                return false;
            }
            if (error) {
                result.error = L"无法访问保存目录：" + folder.wstring();
                return false;
            }

            const bool explicitCopy = result.copyOptions.explicitChoice && !result.overwriteRequested;
            fasticc::SaveFormat targetFormat = explicitCopy
                ? result.copyOptions.format : decision.format;
            if (fasticc::FindSaveCopyFormatInfo(targetFormat) == nullptr) {
                targetFormat = alpha ? fasticc::SaveFormat::Png : fasticc::SaveFormat::Jpeg;
            }
            const wchar_t* extension = fasticc::SaveFormatExtension(targetFormat);
            GUID container = GUID_ContainerFormatJpeg;
            if (!ResolveSaveFormatContainer(targetFormat, container)) {
                result.error = L"所选输出格式不受支持。";
                return false;
            }
            const int effectiveJpegQuality = explicitCopy
                ? std::clamp(result.copyOptions.jpegQuality, 60, 100)
                : std::clamp(saveSettings.cropJpegQuality, 60, 100);
            const bool formatConversion = !explicitCopy && decision.formatConversion;
            const wchar_t* defaultCopySuffix =
                (kind == fasticc::SaveSourceKind::RawPreview || kind == fasticc::SaveSourceKind::PsdPreview)
                    ? L"_preview"
                    : ((kind == fasticc::SaveSourceKind::AnimatedImage || kind == fasticc::SaveSourceKind::SequenceFrame)
                        ? L"_frame" : L"_edited");
            const wchar_t* suffix = formatConversion
                ? L""
                : (result.cropOutput ? L"_crop"
                    : (explicitCopy
                        ? defaultCopySuffix
                        : (decision.suffix.empty() ? L"_edited" : decision.suffix.c_str())));
            if (explicitCopy && !result.copyOptions.explicitOutputPath.empty()) {
                outputPath = result.copyOptions.explicitOutputPath;
            } else if (explicitCopy && !result.copyOptions.customBaseName.empty()) {
                outputPath = BuildUniquePathForBaseName(
                    folder.wstring(), result.copyOptions.customBaseName, extension, source);
            } else {
                outputPath = BuildUniqueEditedPath(folder.wstring(), source, suffix, extension);
            }
            const bool containerSupportsMetadata =
                !IsEqualGUID(container, GUID_ContainerFormatGif) &&
                !IsEqualGUID(container, GUID_ContainerFormatBmp);
            const std::wstring metadataSource =
                (kind == fasticc::SaveSourceKind::StaticRaster && containerSupportsMetadata && !ignoredBrokenIcc)
                    ? source : std::wstring{};
            const bool destructiveConversion = formatConversion &&
                result.overwriteRequested && saveSettings.replaceSourceAfterFormatChange;
            if (destructiveConversion && fasticc::OperationGate::NativeRecycleAvailable()) {
                FileIdentityRecord backupIdentity{};
                result.backupPath = CreateUndoBackup(
                    source, &backupIdentity, &expectedFileIdentity, shouldCancel);
                if (result.backupPath.empty()) {
                    // The new PNG/JPEG may still be exported, but without a safe
                    // checkpoint the original source is never recycled.
                    result.warning = L"无法建立撤销备份，因此原文件已保留";
                } else if (backupIdentity.valid) {
                    expectedFileIdentity = backupIdentity;
                }
            }
            const bool sessionConvertedCmyk = result.editSessionSave && result.editSessionState.convertToCmyk;
            const bool sessionConvertedRgb = result.editSessionSave && result.editSessionState.convertToRgb;
            const bool wantCmykCopy = ((explicitCopy && result.copyOptions.colorSpace == fasticc::SaveCopyColorSpace::Cmyk) ||
                (!explicitCopy && sessionConvertedCmyk)) &&
                !sessionConvertedRgb &&
                fasticc::SaveFormatSupportsCmyk(targetFormat);
            if (losslessQuarterTurns != 0 && targetFormat == fasticc::SaveFormat::Jpeg && !wantCmykCopy) {
                const LosslessJpegStageResult losslessOutcome = TryStageAndCommitLosslessJpegRotation(
                    source, outputPath, false, *result.recipeSource, losslessQuarterTurns, ignoredBrokenIcc,
                    activeFactory, nullptr, shouldCancel, beginCommit,
                    &result.committedIdentity, &result.error);
                if (losslessOutcome == LosslessJpegStageResult::Committed) {
                    saved = true;
                } else if (losslessOutcome == LosslessJpegStageResult::FallbackToFullEncode) {
                    if (!result.rendered) {
                        RenderRecipeSavePayload(result, activeFactory, shouldCancel);
                    }
                    if (result.rendered && !(shouldCancel && shouldCancel())) {
                        saved = SaveImageToChosenPath(
                            *result.rendered, outputPath, container, metadataSource, &result.error,
                            activeFactory, &saveSettings, shouldCancel, nullptr, effectiveJpegQuality,
                            false, outputDpi, beginCommit, &result.committedIdentity);
                        if (saved && result.warning.empty()) {
                            result.warning = L"JPEG 无损旋转不可用，已使用完整质量重编码保存";
                        }
                    }
                }
            } else {
                if (!result.rendered) {
                    RenderRecipeSavePayload(result, activeFactory, shouldCancel);
                }
                if (result.rendered && !(shouldCancel && shouldCancel())) {
                    BatchNativeColorInput cmykNative{};
                    const BatchNativeColorInput* nativePtr = nullptr;
                    if (wantCmykCopy) {
                        BatchNativeColorModel srcModel = BatchNativeColorModel::Unsupported;
                        std::vector<BYTE> srcIcc;
                        ReadSourceColorProfileForSave(activeFactory, source, srcModel, srcIcc);
                        const HRESULT cmykHr = ConvertRenderedSrgbToNativeColorInput(
                            activeFactory, *result.rendered, BatchNativeColorModel::Cmyk,
                            ignoredBrokenIcc ? std::vector<BYTE>{} : srcIcc,
                            shouldCancel, cmykNative);
                        if (FAILED(cmykHr)) {
                            result.error = cmykHr == HRESULT_FROM_WIN32(ERROR_CANCELLED)
                                ? L"保存任务已取消。"
                                : L"无法转换为 CMYK 色彩空间，保存副本已取消。";
                            saved = false;
                        } else {
                            nativePtr = &cmykNative;
                        }
                    }
                    if (result.error.empty()) {
                        saved = SaveImageToChosenPath(
                            *result.rendered, outputPath, container, metadataSource, &result.error,
                            activeFactory, &saveSettings, shouldCancel, nullptr, effectiveJpegQuality,
                            false, outputDpi, beginCommit, &result.committedIdentity, nativePtr);
                    }
                }
            }
            if (saved && destructiveConversion && !fasticc::OperationGate::NativeRecycleAvailable()) {
                result.warning = L"新文件已保存，原文件已保留：" + outputPath + L"\n" +
                    fasticc::OperationGate::NativeRecycleUnavailableReason();
            }
            if (saved && decision.formatConversion && result.overwriteRequested &&
                saveSettings.replaceSourceAfterFormatChange && !result.backupPath.empty() &&
                fasticc::OperationGate::NativeRecycleAvailable() &&
                !(shouldCancel && shouldCancel())) {
                if (!SameFileIdentity(expectedFileIdentity, QueryFileIdentity(
                        source, fasticc::FileIdentityQuerySite::WriteBoundary))) {
                    result.warning = L"新文件已保存，但原文件随后发生变化，因此未移入回收站";
                } else {
                    FileCommitActivity commitActivity(activeFileCommitCount_, fileCommitActivityRevision_, shuttingDown_, fileCommitAdmissionMutex_);
                    if (commitActivity.Allowed() && MovePathToRecycleBin(source, expectedFileIdentity)) {
                        result.sourceRecycledAfterConversion = true;
                        SHChangeNotify(SHCNE_DELETE, SHCNF_PATHW, source.c_str(), nullptr);
                    } else {
                        result.warning = L"格式转换结果已保存；原文件未能移入回收站，原文件或撤销备份已保留";
                    }
                }
                if (!result.sourceRecycledAfterConversion && result.warning.empty()) {
                    result.warning = L"格式转换结果已保存；原文件未能移入回收站，原文件或撤销备份已保留";
                }
            }
            if (!saved && !result.backupPath.empty()) {
                RetireUncommittedRecipeCheckpoint(result);
            }
        }
        if (commitStarted) recipeSave_.CompleteCommit(source, result.generation, result.recipeRevision, saved);
        return saved;
    }

    void HandleRecipeSaveReady(RecipeSaveAsyncResult* rawResult, bool delivered = true) {
        if (!rawResult) return;
        if (ControlledGuiValidationMode() && controlledRestoreCaptureSave_) {
            controlledRestoreSaveResult_.reset(rawResult);
            return;
        }
        const bool saved = rawResult->diskSaveAttempted && rawResult->diskSaved;
        HandleRecipeSaveReadyResult(rawResult, delivered);
        const unsigned int remaining = recipeSave_.PendingCount();
        if (delivered && saved && !recipeSave_.HasFailedSaves()) {
            ExecuteRecipeDrainPostActionIfReady(remaining);
        } else if (const auto drain = recipeSave_.TakeDrainPostActionIfDrained(remaining)) {
            RetirePostCommitActionAuthority(drain->authority);
        }
    }

    bool TryRestoreFailedDetachedEditSession(
        const FailedRecipeSaveSnapshot& snapshot,
        const FileIdentityRecord& currentIdentity) {
        if (!snapshot.editSessionSave || snapshot.sourcePath.empty() || !snapshot.recipeSource ||
            editWorkspaceRuntime_.Session().Active() || dirty_ ||
            !editWorkspaceRuntime_.Recipe().Empty() ||
            !SamePath(CurrentSourcePath(), snapshot.sourcePath)) {
            return false;
        }
        if (!snapshot.editSessionSnapshot.IsValid()) {
            saveStatusWarning_ = L"无法完整恢复上次编辑历史，已保留失败快照";
            ShowToast(L"无法完整恢复编辑历史，已保留失败快照", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        if (!fasticc::MatchesStableFileIdentity(
                snapshot.sourceFileIdentity, currentIdentity)) {
            saveStatusWarning_ = L"原文件版本变化或无法校验，已保留上次保存失败快照";
            ShowToast(L"原文件版本变化或无法校验，已保留失败快照", fasticc::UiToastKind::WarningOrError);
            return false;
        }
        if (!editWorkspaceRuntime_.EnsureRasterEditSession(
                snapshot.recipeSource, snapshot.sourcePath, currentIdentity)) {
            return false;
        }
        if (!editWorkspaceRuntime_.Session().RestoreSnapshot(snapshot.editSessionSnapshot)) {
            editWorkspaceRuntime_.ResetWorkspace();
            dirty_ = false;
            saveStatusWarning_ = L"无法完整恢复上次编辑历史，已保留失败快照";
            ShowToast(L"无法完整恢复编辑历史，已保留失败快照", fasticc::UiToastKind::WarningOrError);
            UpdateToolbarState();
            UpdateTitle();
            return false;
        }
        dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        // An immediate detached failure has no retained failureId. It cannot
        // delete a newer stored failure by path alone; only the exact owner
        // record may be consumed after successful history restoration.
        if (snapshot.failureId != 0u) {
            recipeSave_.EraseFailedSaveIfId(
                snapshot.sourcePath, snapshot.sourceFileIdentity.logicalPathKey, snapshot.failureId);
        }
        if (snapshot.previewImage) {
            PresentEditSessionPreview(snapshot.previewImage, L"", false);
        }
        RefreshEditSessionPreview();
        saveStatusWarning_ = L"上次后台保存失败，已恢复未保存编辑";
        ShowToast(L"上次后台保存失败，已恢复未保存编辑", fasticc::UiToastKind::WarningOrError);
        UpdateEditorControlTexts();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImagePresentation();
        return true;
    }

    void HandleRecipeSaveReadyResult(RecipeSaveAsyncResult* rawResult, bool delivered,
        const std::function<void(const std::vector<std::pair<std::wstring, FileIdentityRecord>>&)>& controlledDelete = {}) {
        std::unique_ptr<RecipeSaveAsyncResult> result(rawResult);
        if (!result) return;
        const auto matchesActiveSession = [&] {
            return editWorkspaceRuntime_.Session().Active() && EditCommitMatches(*result) &&
                SamePath(editWorkspaceRuntime_.SourcePath(), result->sourcePath) &&
                fasticc::MatchesStableFileIdentity(
                    result->sourceFileIdentity, editWorkspaceRuntime_.SourceIdentity());
        };
        const fasticc::RecipeSaveCompletionAccounting completion = recipeSave_.AccountCompletion(
            result->sourcePath, result->generation, result->recipeRevision);
        const unsigned int remaining = completion.remaining;
        const bool isLatestForSource = completion.latestForSource;
        UpdateAggregateRecipeSaveOverlay(remaining);
        if (!completion.accounted) return;
        std::optional<fasticc::RecipeSavePostActionRegistration> postAction =
            recipeSave_.TakePostAction(result->sourcePath, result->generation, result->recipeRevision, result->sourceFileIdentity.logicalPathKey);
        const bool committedFileMatches = !result->diskSaved ||
            (result->committedIdentity.valid && SameFileIdentity(result->committedIdentity,
                QueryFileIdentity(result->outputPath)));
        if (!delivered || !isLatestForSource || !committedFileMatches) {
            if (postAction && postCommitActionAuthority_.Matches(postAction->authority))
                CancelPostCommitActionAuthority();
            postAction.reset();
        }
        if (postAction && postAction->action.kind == fasticc::EditCommitPostActionKind::DeleteSource &&
            (postAction->action.sourceViewGeneration == 0u ||
             postAction->action.sourceViewGeneration != imageLoad_.CurrentGeneration() ||
             !SamePath(CurrentSourcePath(), result->sourcePath) ||
             (result->editSessionSave
                ? editWorkspaceRuntime_.Session().Revision() != result->recipeRevision
                : editWorkspaceRuntime_.Recipe().revision != result->recipeRevision))) {
            RetirePostCommitActionAuthority(postAction->authority);
            postAction.reset();
        }
        // A superseded request may already have acquired commit ownership. Its
        // disk result and checkpoint must settle even if its UI projection is stale.
        if (!isLatestForSource || !committedFileMatches) {
            if (result->diskSaved) {
                InvalidateCachedPath(result->sourcePath);
                if (!result->outputPath.empty()) InvalidateCachedPath(result->outputPath);
                PreserveCommittedRecipeCheckpoint(*result);
            } else if (!result->backupPath.empty()) {
                RetireUncommittedRecipeCheckpoint(*result);
            }
            if (matchesActiveSession()) {
                editWorkspaceRuntime_.MarkSaveFailed();
                editCommitCoordinator_.Reset();
                if (result->editCommitRequest.presentation == fasticc::EditCommitPresentation::OneShot &&
                    quickEditAction_ != QuickEditAction::Resize) {
                    quickEditAction_ = QuickEditAction::None;
                }
                if (!committedFileMatches) {
                    ShowToast(L"保存结果已被修改或替换，当前编辑已保留", fasticc::UiToastKind::WarningOrError);
                }
                UpdateToolbarState();
            }
            UpdateTitle();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }

        const bool saved = result->diskSaveAttempted && result->diskSaved;
        if (result->editSessionSave && ControlledGuiValidationMode()) {
            fasticc::AppendDiagnosticLog(
                L"EDIT_SESSION_SAVE",
                L"attempted=" + std::to_wstring(result->diskSaveAttempted ? 1 : 0) +
                L" saved=" + std::to_wstring(result->diskSaved ? 1 : 0) +
                L" output=" + result->outputPath + L" error=" + result->error);
        }
        const std::wstring output = result->outputPath;
        if (!result->warning.empty() && !result->editSessionSave) {
            saveStatusWarning_ = result->warning;
        }

        // EditSession saves are state snapshots, not legacy EditRecipe jobs. When the
        // session is still attached to this source, errors keep the live EditSession
        // untouched; when detached (user navigated away), retain the failed snapshot
        // in FailedSaves without polluting any other open image.
        if (result->editSessionSave && !saved) {
            const bool samePathSession = editWorkspaceRuntime_.Session().Active() &&
                SamePath(editWorkspaceRuntime_.SourcePath(), result->sourcePath);
            const bool commitMatches = matchesActiveSession();
            const bool sameSession = commitMatches;
            const bool commitUndoRequested = commitMatches && editCommitCoordinator_.UndoRequested();
            if (postAction && postCommitActionAuthority_.Matches(postAction->authority)) {
                CancelPostCommitActionAuthority();
            }
            if (commitMatches) editCommitCoordinator_.Reset();
            if (sameSession) {
                const bool offerQuickCropCopy = delivered && !shuttingDown_.load() &&
                    !commitUndoRequested && result->replacementMetadataRejected &&
                    result->overwriteRequested && result->cropOutput &&
                    result->editCommitRequest.presentation == fasticc::EditCommitPresentation::OneShot &&
                    quickEditAction_ == QuickEditAction::Crop;
                if (!result->warning.empty()) saveStatusWarning_ = result->warning;
                editWorkspaceRuntime_.MarkSaveFailed();
                if (result->editCommitRequest.presentation == fasticc::EditCommitPresentation::OneShot &&
                    quickEditAction_ != QuickEditAction::Resize) {
                    quickEditAction_ = QuickEditAction::None;
                }
                saveStatusWarning_ = L"编辑工作区保存失败，原文件未被替换";
                const std::wstring detail = result->error.empty()
                    ? L"完整质量保存失败；当前 EditSession、Undo/Redo 和原文件均保持不变。"
                    : result->error + L"\n\n当前 EditSession、Undo/Redo 和原文件均保持不变。";
                if (offerQuickCropCopy) {
                    const auto viewGeneration = imageLoad_.CurrentGeneration();
                    const auto contextEpoch = editWorkspaceRuntime_.ContextEpoch();
                    const bool copyChosen = ConfirmQuickCropCopyAfterReplacementRefusal(
                        result->sourcePath, result->error);
                    // The dialog can dispatch messages. Never submit a different
                    // Session or a newer crop on behalf of this failed request.
                    if (copyChosen && editWorkspaceRuntime_.Active() &&
                        viewGeneration == imageLoad_.CurrentGeneration() &&
                        contextEpoch == editWorkspaceRuntime_.ContextEpoch() &&
                        editWorkspaceRuntime_.Session().Revision() == result->recipeRevision &&
                        SamePath(editWorkspaceRuntime_.SourcePath(), result->sourcePath) &&
                        fasticc::MatchesStableFileIdentity(result->sourceFileIdentity,
                            editWorkspaceRuntime_.SourceIdentity()) && PromoteQuickEditor()) {
                        // Copy uses the existing non-replacing publication path.
                        // Keep the full editor open so its Session/history survives.
                        if (PromptAndQueueEditSaveCopy()) {
                            saveStatusWarning_.clear();
                            UpdateTitle();
                        }
                    }
                } else {
                    ShowCenteredMessageBox(hwnd_,
                        (result->sourcePath + L"\n\n" + detail).c_str(),
                        L"Qiewer", MB_OK | MB_ICONERROR);
                }
                if (commitUndoRequested && editWorkspaceRuntime_.Active()) {
                    // No disk boundary exists because publication failed.  The same
                    // Ctrl+Z intent falls back to the live EditSession exactly once.
                    UndoEditSessionState();
                }
            } else {
                FailedRecipeSaveSnapshot failedSnapshot;
                failedSnapshot.sourcePath = result->sourcePath;
                failedSnapshot.recipeSource = result->recipeSource;
                failedSnapshot.undoPreview = result->undoPreview;
                failedSnapshot.sourceFileIdentity = result->sourceFileIdentity;
                failedSnapshot.cropOutput = result->cropOutput;
                failedSnapshot.overwriteRequested = result->overwriteRequested;
                failedSnapshot.copyOptions = result->copyOptions;
                failedSnapshot.editSessionSave = true;
                failedSnapshot.renderSourcePath = result->renderSourcePath;
                failedSnapshot.editSessionState = result->editSessionState;
                failedSnapshot.editCommitRequest = result->editCommitRequest;
                failedSnapshot.previewImage =
                    result->pendingPreview ? result->pendingPreview : result->undoPreview;
                failedSnapshot.lastError = result->error;
                failedSnapshot.sessionRevision = result->recipeRevision;
                failedSnapshot.saveSettings = result->saveSettings;
                failedSnapshot.hasSaveSettings = true;
                failedSnapshot.sourceToken = result->sourceToken;
                failedSnapshot.editSessionSnapshot = result->editSessionSnapshot;
                const bool viewedSourceMatches = !samePathSession &&
                    SamePath(CurrentSourcePath(), result->sourcePath) &&
                    !editWorkspaceRuntime_.Session().Active() &&
                    !dirty_ && editWorkspaceRuntime_.Recipe().Empty();
                if (viewedSourceMatches) {
                    if (!TryRestoreFailedDetachedEditSession(
                            failedSnapshot,
                            QueryFileIdentity(result->sourcePath, fasticc::FileIdentityQuerySite::WriteBoundary))) {
                        recipeSave_.StoreFailedSave(std::move(failedSnapshot));
                    }
                } else {
                    recipeSave_.StoreFailedSave(std::move(failedSnapshot));
                    ShowToast(
                        L"后台保存失败，已保留未保存编辑：" +
                        std::filesystem::path(result->sourcePath).filename().wstring(),
                        fasticc::UiToastKind::WarningOrError);
                }
            }
            UpdateEditorControlTexts();
            UpdateToolbarState();
            UpdateTitle();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        if (!saved) {
            if (postAction && postCommitActionAuthority_.Matches(postAction->authority)) {
                CancelPostCommitActionAuthority();
            }
            FailedRecipeSaveSnapshot failedSnapshot;
            failedSnapshot.sourcePath = result->sourcePath;
            failedSnapshot.recipeSource = result->recipeSource;
            failedSnapshot.undoPreview = result->undoPreview;
            failedSnapshot.recipe = result->recipe;
            failedSnapshot.sourceFileIdentity = result->sourceFileIdentity;
            failedSnapshot.cropOutput = result->cropOutput;
            failedSnapshot.overwriteRequested = result->overwriteRequested;
            failedSnapshot.copyOptions = result->copyOptions;
            failedSnapshot.lastError = result->error;
            failedSnapshot.sessionRevision = result->recipeRevision;
            failedSnapshot.saveSettings = result->saveSettings;
            failedSnapshot.hasSaveSettings = true;
            failedSnapshot.sourceToken = result->sourceToken;
            recipeSave_.StoreFailedSave(std::move(failedSnapshot));
            saveStatusWarning_ = L"后台保存失败，编辑任务已保留，可重试";
            const std::wstring detail = result->error.empty()
                ? L"后台保存失败，原文件未被替换；编辑任务已保留，可在退出时重试。"
                : result->error + L"\n\n原文件未被替换；编辑任务已保留，可在退出时重试。";
            const std::wstring message = result->sourcePath + L"\n\n" + detail;
            ShowCenteredMessageBox(hwnd_, message.c_str(), L"Qiewer", MB_OK | MB_ICONERROR);
            UpdateTitle();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }

        if (!result->editSessionSave && delivered && isLatestForSource && committedFileMatches &&
            result->warning.empty() && result->overwriteRequested && SamePath(output, result->sourcePath)) {
            // The owner accepted the exact successful save even if navigation
            // has already moved its UI history to a different source.
            AcceptUndoPublicationForClose(result->backupPath, result->sourcePath, result->committedIdentity);
        }

        if (result->editSessionSave) {
            InvalidateCachedPath(result->sourcePath);
            if (!output.empty()) InvalidateCachedPath(output);
            const std::wstring browseTarget = CurrentSourcePath();
            if (delivered && isLatestForSource && committedFileMatches &&
                result->committedIdentity.valid && !output.empty() && !browseTarget.empty() &&
                LogicalCacheKey(std::filesystem::path(output).parent_path().wstring()) ==
                    LogicalCacheKey(std::filesystem::path(browseTarget).parent_path().wstring())) {
                ApplyVerifiedBrowseChange(
                    browseTarget, {}, {{output, result->committedIdentity}}, browseTarget);
                ApplyVerifiedThumbnailSave(output, result->committedIdentity, result->rendered.get());
            }
            result->rendered.reset();

            const bool samePathSession = editWorkspaceRuntime_.Session().Active() &&
                SamePath(editWorkspaceRuntime_.SourcePath(), result->sourcePath);
            const bool commitMatches = matchesActiveSession();
            const bool sameSession = commitMatches;
            const fasticc::EditCommitRequest commitRequest = result->editCommitRequest;
            const bool wroteBackToSource = SamePath(output, result->sourcePath);
            const auto completionViewGeneration = imageLoad_.CurrentGeneration();
            const bool revisitedCurrentSource = !samePathSession &&
                SamePath(CurrentSourcePath(), result->sourcePath) &&
                !editWorkspaceRuntime_.Session().Active() &&
                !dirty_ && editWorkspaceRuntime_.Recipe().Empty();
            if (sameSession) {
                if (!result->warning.empty()) saveStatusWarning_ = result->warning;
                editWorkspaceRuntime_.MarkSaveComplete();
                editWorkspaceRuntime_.Session().MarkSavedState(result->editSessionState, result->recipeRevision);
                dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
                if (result->overwriteRequested) {
                    if (commitRequest.undoPolicy == fasticc::EditCommitUndoPolicy::InstallDiskBoundary) {
                        InstallDiskCommitUndoBoundary(
                            result->undoPreview ? result->undoPreview : result->recipeSource,
                            result->backupPath, result->sourcePath, {}, false, false, &result->committedIdentity,
                            delivered && commitMatches && result->warning.empty());
                        if (commitMatches) editCommitCoordinator_.MarkDiskUndoBoundaryInstalled();
                        result->backupPath.clear();
                        diskBaselineImage_ = currentImage_;
                    } else if (editWorkspaceRuntime_.AdoptOriginalDiskPath(result->backupPath)) {
                        if (delivered && commitMatches && result->warning.empty())
                            AcceptUndoPublicationForClose(result->backupPath,
                                result->sourcePath, result->committedIdentity);
                        result->backupPath.clear();
                    }
                    if (wroteBackToSource) {
                        FileIdentityRecord committed = result->committedIdentity;
                        committed.logicalPathKey = result->sourceFileIdentity.logicalPathKey;
                        editWorkspaceRuntime_.SetSourceIdentity(std::move(committed));
                        displayedSourceIdentity_ = editWorkspaceRuntime_.SourceIdentity();
                        displayedSourceIdentityPath_ = result->sourcePath;
                    }
                    RefreshCurrentImageFileInfo();
                }
                if (wroteBackToSource && editWorkspaceRuntime_.Active()) {
                    if (result->cropOutput) {
                        // Prefer the completed crop preview over a pre-crop browse snapshot.
                        // The loader still verifies the committed source and upgrades quality.
                        if (ConfirmedCropAwaitingPreview() && result->pendingPreview) {
                            PresentEditSessionPreview(result->pendingPreview,L"",false);
                        }
                        if (!ConfirmedCropAwaitingPreview()) {
                            fitMode_=true;actualZoom_=zoomTarget_=1.0f;panX_=panY_=0.0f;
                        }
                        editBrowseReloadAfterExit_ = true;
                    } else {
                        CaptureEditBrowseFrameSnapshot(true);
                    }
                }
            } else {
                if (delivered && isLatestForSource && committedFileMatches &&
                    result->error.empty() && result->overwriteRequested &&
                    SamePath(output, result->sourcePath) && !revisitedCurrentSource) {
                    AcceptUndoPublicationForClose(
                        result->backupPath, result->sourcePath, result->committedIdentity);
                }
                if (revisitedCurrentSource) {
                    RefreshCurrentImageFileInfo();
                    const auto before = imageLoad_.CurrentGeneration();
                    ResetEditSession();
                    LoadCurrent();
                    if (postAction && postAction->action.kind == fasticc::EditCommitPostActionKind::DeleteSource &&
                        postAction->action.sourceViewGeneration == before &&
                        imageLoad_.CurrentGeneration() == before + 1u &&
                        postCommitActionAuthority_.Matches(postAction->authority) &&
                        SamePath(CurrentSourcePath(), result->sourcePath) &&
                        fasticc::MatchesStableFileIdentity(
                            result->committedIdentity,
                            QueryFileIdentity(result->sourcePath, fasticc::FileIdentityQuerySite::WriteBoundary))) {
                        postAction->action.sourceViewGeneration = imageLoad_.CurrentGeneration();
                    }
                }
            }

            PreserveCommittedRecipeCheckpoint(*result);
            HWND saveFeedback = nullptr;
            if (result->notifyUser && !output.empty()) {
                if (!result->copyOptions.explicitOutputPath.empty()) lastEditCopyOutputPath_ = output;
                if (result->warning.empty()) {
                    ShowActionToast(L"已保存 " + std::filesystem::path(output).filename().wstring());
                    if (sameSession && commitMatches && FullEditorVisible() && toastActive_) {
                        saveFeedback = result->overwriteRequested ? editorSaveButton_ : editorSaveCopyButton_;
                    }
                } else {
                    ShowToast(result->warning, fasticc::UiToastKind::WarningOrError);
                }
            }
            UpdateEditorControlTexts();
            UpdateTitle();
            InvalidateRect(hwnd_, nullptr, FALSE);

            if (commitMatches && commitRequest.presentation == fasticc::EditCommitPresentation::OneShot) {
                quickEditAction_ = QuickEditAction::None;
            }
            const bool exitAfterSave = commitMatches && sameSession &&
                editWorkspaceRuntime_.Active() &&
                commitRequest.exitPolicy == fasticc::EditCommitExitPolicy::ExitOnSuccess;
            if (exitAfterSave) {
                // Auto-exit belongs to the exact immutable submitted snapshot.
                // SaveBusy gates all known mutation routes; retain this revision
                // check as the final authority if a future input path is added.
                const bool submittedStateStillCurrent =
                    editWorkspaceRuntime_.Session().Revision() == result->recipeRevision &&
                    !editWorkspaceRuntime_.Session().HasUnsavedChanges();
                if (submittedStateStillCurrent) {
                    BeginEditWorkspaceExitAnimation();
                    if (saveFeedback) saveFeedback = saveButton_;
                } else {
                    editCommitCoordinator_.Reset();
                    ShowToast(L"保存完成；检测到新的编辑，已保留在编辑模式");
                    saveFeedback = nullptr;
                }
            } else if (commitMatches) {
                editCommitCoordinator_.Reset();
            }
            // Project enabled controls after the exact commit owner has settled.
            UpdateToolbarState();
            if (saveFeedback && toastActive_) {
                editorSaveFeedbackButton_ = saveFeedback;
                editorSaveFeedbackSource_ = CurrentSourcePath();
                InvalidateRect(saveFeedback, nullptr, FALSE);
            }
            if (postAction) {
                if (commitMatches) {
                    ExecutePostCommitActionIfCurrent(
                        postAction->action, postAction->authority, result->sourceToken,
                        result->generation, result->recipeRevision, result->sourcePath, output,
                        &result->committedIdentity, controlledDelete);
                } else {
                    RetirePostCommitActionAuthority(postAction->authority);
                }
            }
            // A quick Session's transforms were based on the previous disk
            // version. After overwrite, start the next edit from the published
            // pixels and keep the existing disk Undo checkpoint intact.
            if (commitMatches && wroteBackToSource &&
                completionViewGeneration == imageLoad_.CurrentGeneration() &&
                SamePath(CurrentSourcePath(), result->sourcePath) &&
                RetireCleanQuickRasterSessionForLegacyHistory()) {
                LoadCurrent();
            }
            return;
        }

                InvalidateCachedPath(result->sourcePath);
        if (!output.empty()) InvalidateCachedPath(output);
        const bool stillCurrentSource = SamePath(CurrentSourcePath(), result->sourcePath);
        const bool convertedPath = !output.empty() && !SamePath(output, result->sourcePath);
        const bool adoptSavedSource = stillCurrentSource && !editWorkspaceRuntime_.Session().Active() &&
            editWorkspaceRuntime_.Recipe().revision == result->recipeRevision;
        const auto reloadSavedSource = [&]() {
            const auto before = imageLoad_.CurrentGeneration();
            LoadCurrent();
            // Only this exact owner's single refresh may transfer the view
            // generation after preprojection currentness has been proven.
            if (postAction && postAction->action.kind == fasticc::EditCommitPostActionKind::DeleteSource &&
                postAction->action.sourceViewGeneration == before &&
                imageLoad_.CurrentGeneration() == before + 1u &&
                postCommitActionAuthority_.Matches(postAction->authority) &&
                SamePath(CurrentSourcePath(), result->sourcePath) &&
                SameFileIdentity(result->committedIdentity, QueryFileIdentity(result->sourcePath)))
                postAction->action.sourceViewGeneration = imageLoad_.CurrentGeneration();
        };
        // Disk commit is complete; free the potentially hundreds-of-MiB full
        // render before starting any UI reload or folder scan.
        result->rendered.reset();
        if (stillCurrentSource) RefreshCurrentImageFileInfo();
        const bool reconciledConversion = convertedPath && (adoptSavedSource || !stillCurrentSource) &&
            ApplyVerifiedBrowseChange(result->sourcePath,
                result->sourceRecycledAfterConversion ? std::vector<std::wstring>{result->sourcePath}
                    : std::vector<std::wstring>{},
                {{output, result->committedIdentity}}, adoptSavedSource ? output : CurrentSourcePath());
        if (convertedPath && adoptSavedSource && !reconciledConversion) {
            for (std::wstring& file : files_) {
                if (SamePath(file, result->sourcePath)) file = output;
            }
        }
        if (adoptSavedSource) {
            dirty_ = false;
            // An overwrite/replace is a disk-commit boundary. Preserve exactly
            // one pre-commit snapshot so Ctrl+Z restores both the pixels and the
            // original file instead of clearing history after a crop/save.
            if (result->overwriteRequested) {
                InstallDiskCommitUndoBoundary(
                    result->undoPreview ? result->undoPreview : result->recipeSource,
                    result->backupPath,
                    result->sourcePath,
                    convertedPath ? output : std::wstring{},
                    convertedPath,
                    convertedPath && result->sourceRecycledAfterConversion, &result->committedIdentity,
                    delivered && result->warning.empty());
                result->backupPath.clear();
                diskBaselineImage_ = currentImage_;
            } else {
                // Save-as-copy does not own/delete the exported copy. Keep the
                // in-memory undo/redo chain so the user can continue stepping back
                // through the edits that produced the exported copy.
            }
            // Never pin the worker's full-resolution render in the UI after save.
            // The visible bounded preview is enough until the normal browser
            // pipeline refreshes it from disk; releasing the full render here is
            // critical for 40–100 MP images.
            editWorkspaceRuntime_.ClearRecipeSourceImage();
            editWorkspaceRuntime_.ClearRecipe();
            currentImageMatchesSource_ = false;
            editOutputKind_ = EditOutputKind::General;
            if (convertedPath) {
                if (!result->overwriteRequested) diskBaselineImage_ = currentImage_;
                if (reconciledConversion) {
                    reloadSavedSource();
                } else {
                    folderBrowse_.SetPendingFolderPath(output);
                    const uint64_t scanGeneration = folderBrowse_.NextScanGeneration();
                    QueueFolderScan(output, scanGeneration);
                }
            } else {
                reloadSavedSource();
            }
        } else if (stillCurrentSource && !editWorkspaceRuntime_.Session().Active() &&
            !dirty_ && editWorkspaceRuntime_.Recipe().Empty()) {
            // The user may have navigated away and back while this source was
            // saving. Editing is disabled while its save is pending; now that the
            // disk commit is complete, reload so the visible pixels cannot remain
            // stale relative to the newly saved file.
            ResetEditSession();
            reloadSavedSource();
        }

        PreserveCommittedRecipeCheckpoint(*result);
        if (result->notifyUser && !output.empty()) {
            if (!result->copyOptions.explicitOutputPath.empty()) lastEditCopyOutputPath_ = output;
            if (result->warning.empty()) ShowActionToast(L"已保存 " + std::filesystem::path(output).filename().wstring());
            else ShowToast(result->warning, fasticc::UiToastKind::WarningOrError);
        }
        UpdateToolbarState();
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);

        if (postAction) {
            ExecutePostCommitActionIfCurrent(
                postAction->action, postAction->authority, result->sourceToken,
                result->generation, result->recipeRevision, result->sourcePath, output,
                &result->committedIdentity, controlledDelete);
        }

    }

    void PreserveCommittedRecipeCheckpoint(RecipeSaveAsyncResult& result) {
        if (result.backupPath.empty()) return;
        if (SamePath(CurrentSourcePath(), result.sourcePath) &&
                !editWorkspaceRuntime_.Session().Active() && result.committedIdentity.valid &&
                SameFileIdentity(result.committedIdentity, QueryFileIdentity(result.outputPath))) {
            const bool converted = !result.outputPath.empty() && !SamePath(result.outputPath, result.sourcePath);
            InstallDiskCommitUndoBoundary(result.undoPreview ? result.undoPreview : result.recipeSource,
                result.backupPath, result.sourcePath, converted ? result.outputPath : std::wstring{},
                converted, converted && result.sourceRecycledAfterConversion, &result.committedIdentity, false);
        } else if (IsUndoCheckpointAcceptedForClose(result.backupPath)) {
            fasticc::AppendDiagnosticLog(L"RECIPE_COMMITTED_CHECKPOINT",
                L"accepted-for-close source=" + result.sourcePath + L" backup=" + result.backupPath);
        } else {
            saveStatusWarning_ = L"保存已提交；恢复备份保留在：" + result.backupPath;
            fasticc::AppendDiagnosticLog(L"RECIPE_COMMITTED_CHECKPOINT",
                L"source=" + result.sourcePath + L" backup=" + result.backupPath);
        }
        result.backupPath.clear();
    }
