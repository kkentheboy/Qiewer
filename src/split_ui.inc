    bool IsSplitMode() const noexcept {
        return workspaceMode_ == WorkspaceMode::Split;
    }

    fasticc::SplitImageView SplitSourceView() const noexcept {
        if (!splitSourceImage_ || splitSourceImage_->width == 0u || splitSourceImage_->height == 0u) return {};
        const auto& pixels = splitSourceImage_->srgbPixels.empty()
            ? splitSourceImage_->displayPixels : splitSourceImage_->srgbPixels;
        const std::uint64_t required = static_cast<std::uint64_t>(splitSourceImage_->width) *
            splitSourceImage_->height * 4ull;
        if (required > pixels.size() || splitSourceImage_->width > std::numeric_limits<UINT>::max() / 4u) return {};
        return fasticc::SplitImageView{
            splitSourceImage_->width,
            splitSourceImage_->height,
            splitSourceImage_->width * 4u,
            pixels.data()};
    }

    D2D1_POINT_2F SplitScreenToSource(float x, float y) const noexcept {
        const auto& detection = splitSession_.Detection();
        const D2D1_RECT_F destination = DestinationRect();
        const auto point = fasticc::SplitScreenToSource(
            fasticc::SplitGeometryRectF{destination.left, destination.top, destination.right, destination.bottom},
            fasticc::SplitSourceSize{detection.sourceWidth, detection.sourceHeight},
            fasticc::SplitGeometryPointF{x, y});
        return D2D1::Point2F(point.x, point.y);
    }

    D2D1_POINT_2F SplitSourceToScreen(float x, float y) const noexcept {
        const auto& detection = splitSession_.Detection();
        const D2D1_RECT_F destination = DestinationRect();
        const auto point = fasticc::SplitSourceToScreen(
            fasticc::SplitGeometryRectF{destination.left, destination.top, destination.right, destination.bottom},
            fasticc::SplitSourceSize{detection.sourceWidth, detection.sourceHeight},
            fasticc::SplitGeometryPointF{x, y});
        return D2D1::Point2F(point.x, point.y);
    }

    bool SplitPointInsideImage(int x, int y) const noexcept {
        if (!IsSplitMode() || splitPreparing_ || !splitSourceImage_) return false;
        if (ToolbarPanelContainsPoint(x, y)) return false;
        return IsPointInsideRect(DestinationRect(), static_cast<float>(x), static_cast<float>(y));
    }

    bool ClearSplitHoverFeedback(bool invalidate = true) noexcept {
        if (splitInteractionState_ == SplitInteractionState::DraggingBoundary) return false;
        const bool hadHover = splitHoverBoundary_.has_value() || splitCandidateVisible_ ||
            splitLensBitmap_ != nullptr ||
            splitInteractionState_ == SplitInteractionState::HoverCandidate ||
            splitInteractionState_ == SplitInteractionState::HoverBoundary ||
            SplitPointInsideImage(splitLastMouse_.x, splitLastMouse_.y);
        splitHoverBoundary_.reset();
        splitCandidateVisible_ = false;
        SafeRelease(splitLensBitmap_);
        if (splitInteractionState_ == SplitInteractionState::HoverCandidate ||
            splitInteractionState_ == SplitInteractionState::HoverBoundary) {
            splitInteractionState_ = SplitInteractionState::Idle;
        }
        if (splitInteractionState_ == SplitInteractionState::Idle) {
            splitLastMouse_ = POINT{-1, -1};
        }
        if (hadHover && invalidate) {
            InvalidateMouseDrivenViewport();
        }
        return hadHover;
    }

    std::optional<std::size_t> HitTestSplitBoundary(int x, int y) const {
        if (!SplitPointInsideImage(x, y)) return std::nullopt;
        const D2D1_RECT_F destination = DestinationRect();
        const float hit = UiF(20.0f);
        float bestDistance = std::numeric_limits<float>::max();
        std::optional<std::size_t> best;
        const auto& boundaries = splitSession_.Boundaries();
        for (std::size_t index = 0; index < boundaries.size(); ++index) {
            const auto& boundary = boundaries[index];
            float distance = std::numeric_limits<float>::max();
            if (boundary.orientation == fasticc::SplitOrientation::Horizontal &&
                x >= destination.left - hit && x <= destination.right + hit) {
                const float startScreen = SplitSourceToScreen(0.0f, static_cast<float>(boundary.start)).y;
                const float endScreen = SplitSourceToScreen(0.0f, static_cast<float>(boundary.end)).y;
                const float low = std::min(startScreen, endScreen);
                const float high = std::max(startScreen, endScreen);
                if (static_cast<float>(y) < low) distance = low - static_cast<float>(y);
                else if (static_cast<float>(y) > high) distance = static_cast<float>(y) - high;
                else distance = 0.0f;
            } else if (boundary.orientation == fasticc::SplitOrientation::Vertical &&
                       y >= destination.top - hit && y <= destination.bottom + hit) {
                const float startScreen = SplitSourceToScreen(static_cast<float>(boundary.start), 0.0f).x;
                const float endScreen = SplitSourceToScreen(static_cast<float>(boundary.end), 0.0f).x;
                const float low = std::min(startScreen, endScreen);
                const float high = std::max(startScreen, endScreen);
                if (static_cast<float>(x) < low) distance = low - static_cast<float>(x);
                else if (static_cast<float>(x) > high) distance = static_cast<float>(x) - high;
                else distance = 0.0f;
            }
            if (distance <= hit && distance < bestDistance) {
                bestDistance = distance;
                best = index;
            }
        }
        return best;
    }

    fasticc::SplitOrientation ResolveSplitCandidateOrientation(int x, int y) {
        if (splitSession_.Detection().kind == fasticc::SplitLayoutKind::LongImage) {
            splitCandidateOrientation_ = fasticc::SplitOrientation::Horizontal;
            splitCandidateOrientationInitialized_ = true;
            return splitCandidateOrientation_;
        }
        if (splitSession_.Detection().kind == fasticc::SplitLayoutKind::WideImage) {
            splitCandidateOrientation_ = fasticc::SplitOrientation::Vertical;
            splitCandidateOrientationInitialized_ = true;
            return splitCandidateOrientation_;
        }
        const D2D1_RECT_F destination = DestinationRect();
        const float width = std::max(1.0f, destination.right - destination.left);
        const float height = std::max(1.0f, destination.bottom - destination.top);
        const float u = std::clamp((static_cast<float>(x) - destination.left) / width, 0.0f, 1.0f);
        const float v = std::clamp((static_cast<float>(y) - destination.top) / height, 0.0f, 1.0f);
        const float dx = std::min(u, 1.0f - u);
        const float dy = std::min(v, 1.0f - v);
        if (!splitCandidateOrientationInitialized_) {
            splitCandidateOrientation_ = dx < dy
                ? fasticc::SplitOrientation::Vertical
                : fasticc::SplitOrientation::Horizontal;
            splitCandidateOrientationInitialized_ = true;
        } else if (splitCandidateOrientation_ == fasticc::SplitOrientation::Horizontal) {
            if (dx < dy * 0.90f) splitCandidateOrientation_ = fasticc::SplitOrientation::Vertical;
        } else if (dy < dx * 0.90f) {
            splitCandidateOrientation_ = fasticc::SplitOrientation::Horizontal;
        }
        return splitCandidateOrientation_;
    }

    void UpdateSplitLensBitmap(int sourceX, int sourceY) {
        SafeRelease(splitLensBitmap_);
        if (!renderTarget_ || !splitSourceImage_) return;
        const fasticc::SplitImageView view = SplitSourceView();
        if (!view.Valid()) return;
        constexpr int kLensSourceWidth = 180;
        constexpr int kLensSourceHeight = 120;
        const int cropWidth = std::min<int>(kLensSourceWidth, static_cast<int>(view.width));
        const int cropHeight = std::min<int>(kLensSourceHeight, static_cast<int>(view.height));
        const int left = std::clamp(sourceX - cropWidth / 2, 0, static_cast<int>(view.width) - cropWidth);
        const int top = std::clamp(sourceY - cropHeight / 2, 0, static_cast<int>(view.height) - cropHeight);
        std::vector<BYTE> pixels(static_cast<std::size_t>(cropWidth) * cropHeight * 4u);
        for (int row = 0; row < cropHeight; ++row) {
            const BYTE* source = view.bgra + static_cast<std::size_t>(top + row) * view.stride +
                static_cast<std::size_t>(left) * 4u;
            BYTE* destination = pixels.data() + static_cast<std::size_t>(row) * cropWidth * 4u;
            std::memcpy(destination, source, static_cast<std::size_t>(cropWidth) * 4u);
        }
        if (blackWhitePreview_) {
            std::vector<BYTE> gray;
            if (fasticc::ConvertPremultipliedBgraToOklchGray(
                    pixels, static_cast<UINT>(cropWidth), static_cast<UINT>(cropHeight), gray)) {
                pixels.swap(gray);
            }
        }
        const D2D1_BITMAP_PROPERTIES properties = D2D1::BitmapProperties(
            D2D1::PixelFormat(DXGI_FORMAT_B8G8R8A8_UNORM, D2D1_ALPHA_MODE_PREMULTIPLIED), 96.0f, 96.0f);
        if (FAILED(renderTarget_->CreateBitmap(
                D2D1::SizeU(static_cast<UINT>(cropWidth), static_cast<UINT>(cropHeight)),
                pixels.data(), static_cast<UINT>(cropWidth * 4), properties, &splitLensBitmap_))) {
            SafeRelease(splitLensBitmap_);
        }
        splitLensSourceRect_ = fasticc::SplitRect{left, top, left + cropWidth, top + cropHeight};
        splitLensAnchorX_ = sourceX;
        splitLensAnchorY_ = sourceY;
    }

    static constexpr ULONGLONG kSplitBoundaryFeedbackDurationMs = 160u;

    static bool SameSplitFeedbackBoundary(
        const fasticc::SplitBoundary& left,
        const fasticc::SplitBoundary& right) noexcept {
        return left.orientation == right.orientation && left.type == right.type &&
            left.start == right.start && left.end == right.end;
    }

    bool SplitBoundaryFeedbackLineExists() const noexcept {
        if (!splitBoundaryFeedback_) return false;
        const auto& boundaries = splitSession_.Boundaries();
        return std::any_of(boundaries.begin(), boundaries.end(), [&](const auto& boundary) {
            return SameSplitFeedbackBoundary(boundary, *splitBoundaryFeedback_);
        });
    }

    bool SplitBoundaryFeedbackActive(ULONGLONG now) const noexcept {
        return settings_.uiAnimations && IsSplitMode() && !splitPreparing_ && !splitExporting_ &&
            splitSourceImage_ && splitBoundaryFeedback_ && splitBoundaryFeedbackStartedAt_ != 0u &&
            now >= splitBoundaryFeedbackStartedAt_ &&
            now - splitBoundaryFeedbackStartedAt_ < kSplitBoundaryFeedbackDurationMs &&
            SplitBoundaryFeedbackLineExists();
    }

    float SplitBoundaryFeedbackExtraWidth(
        const fasticc::SplitBoundary& boundary,
        ULONGLONG now) const noexcept {
        if (!splitBoundaryFeedback_ ||
            !SameSplitFeedbackBoundary(boundary, *splitBoundaryFeedback_) ||
            !SplitBoundaryFeedbackActive(now)) return 0.0f;
        const float elapsed = static_cast<float>(now - splitBoundaryFeedbackStartedAt_);
        const float progress = std::clamp(
            elapsed / static_cast<float>(kSplitBoundaryFeedbackDurationMs), 0.0f, 1.0f);
        return UiF(1.0f) * (1.0f - EaseOutCubic(progress));
    }

    void InvalidateSplitBoundaryFeedbackLine(const fasticc::SplitBoundary& boundary) {
        if (!hwnd_ || !splitSourceImage_) return;
        const D2D1_RECT_F destination = DestinationRect();
        const float pad = UiF(5.0f);
        D2D1_RECT_F dirty{};
        if (boundary.orientation == fasticc::SplitOrientation::Horizontal) {
            const float y = SplitSourceToScreen(0.0f, static_cast<float>(boundary.Center())).y;
            dirty = D2D1::RectF(destination.left, y - pad, destination.right, y + pad);
        } else {
            const float x = SplitSourceToScreen(static_cast<float>(boundary.Center()), 0.0f).x;
            dirty = D2D1::RectF(x - pad, destination.top, x + pad, destination.bottom);
        }
        RECT requested{
            static_cast<LONG>(std::floor(dirty.left)),
            static_cast<LONG>(std::floor(dirty.top)),
            static_cast<LONG>(std::ceil(dirty.right)),
            static_cast<LONG>(std::ceil(dirty.bottom))};
        RECT viewport = ImagePresentationInvalidationRect();
        RECT clipped{};
        if (IntersectRect(&clipped, &requested, &viewport) && !IsRectEmpty(&clipped)) {
            InvalidateRect(hwnd_, &clipped, FALSE);
        }
    }

    void ClearSplitBoundaryFeedback() {
        if (splitBoundaryFeedback_) InvalidateSplitBoundaryFeedbackLine(*splitBoundaryFeedback_);
        splitBoundaryFeedback_.reset();
        splitBoundaryFeedbackStartedAt_ = 0u;
    }

    void StartSplitBoundaryFeedback(const fasticc::SplitBoundary& boundary) {
        ClearSplitBoundaryFeedback();
        if (!settings_.uiAnimations || !IsSplitMode() || splitPreparing_ || splitExporting_ ||
            !splitSourceImage_) return;
        splitBoundaryFeedback_ = boundary;
        splitBoundaryFeedbackStartedAt_ = UiMotionNowMs();
        RefreshUiFeedbackTicker();
    }

    void AdvanceSplitBoundaryFeedback(ULONGLONG now) {
        if (!splitBoundaryFeedback_) return;
        if (!settings_.uiAnimations || !IsSplitMode() || splitPreparing_ || splitExporting_ ||
            !splitSourceImage_ || now < splitBoundaryFeedbackStartedAt_ ||
            now - splitBoundaryFeedbackStartedAt_ >= kSplitBoundaryFeedbackDurationMs ||
            !SplitBoundaryFeedbackLineExists()) {
            ClearSplitBoundaryFeedback();
            return;
        }
        InvalidateSplitBoundaryFeedbackLine(*splitBoundaryFeedback_);
    }

    void UpdateSplitHover(int x, int y) {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_ || !splitSourceImage_) return;
        splitLastMouse_ = POINT{x, y};
        const auto hit = HitTestSplitBoundary(x, y);
        if (hit) {
            splitHoverBoundary_ = hit;
            splitCandidateVisible_ = false;
            if (splitInteractionState_ != SplitInteractionState::DraggingBoundary) {
                splitInteractionState_ = SplitInteractionState::HoverBoundary;
            }
            const auto& boundary = splitSession_.Boundaries()[*hit];
            const auto screenPoint = SplitScreenToSource(static_cast<float>(x), static_cast<float>(y));
            const int sourceX = boundary.orientation == fasticc::SplitOrientation::Vertical
                ? boundary.Center() : static_cast<int>(std::lround(screenPoint.x));
            const int sourceY = boundary.orientation == fasticc::SplitOrientation::Horizontal
                ? boundary.Center() : static_cast<int>(std::lround(screenPoint.y));
            UpdateSplitLensBitmap(sourceX, sourceY);
        } else if (SplitPointInsideImage(x, y)) {
            splitHoverBoundary_.reset();
            splitCandidateVisible_ = true;
            if (splitInteractionState_ != SplitInteractionState::PendingClick &&
                splitInteractionState_ != SplitInteractionState::Panning &&
                splitInteractionState_ != SplitInteractionState::DraggingBoundary) {
                splitInteractionState_ = SplitInteractionState::HoverCandidate;
            }
            const auto orientation = ResolveSplitCandidateOrientation(x, y);
            const auto point = SplitScreenToSource(static_cast<float>(x), static_cast<float>(y));
            splitCandidateAnchor_ = orientation == fasticc::SplitOrientation::Horizontal
                ? static_cast<int>(std::lround(point.y)) : static_cast<int>(std::lround(point.x));
            UpdateSplitLensBitmap(static_cast<int>(std::lround(point.x)), static_cast<int>(std::lround(point.y)));
        } else {
            ClearSplitHoverFeedback(false);
        }
        InvalidateMouseDrivenViewport();
    }

    bool HandleSplitLeftButtonDown(int x, int y) {
        if (!IsSplitMode()) return false;
        if (splitPreparing_ || splitExporting_ || !splitSourceImage_) return true;
        const auto hit = HitTestSplitBoundary(x, y);
        if (hit) {
            ClearSplitBoundaryFeedback();
            splitSession_.SelectBoundary(*hit);
            splitPendingDown_ = POINT{x, y};
            splitBoundaryDragStarted_ = false;
            splitHoverBoundary_ = hit;
            splitDragBoundaryIndex_ = hit;
            splitDragBefore_ = splitSession_.Boundaries()[*hit];
            splitDragPreview_ = splitDragBefore_;
            const auto point = SplitScreenToSource(static_cast<float>(x), static_cast<float>(y));
            const int pointerCoordinate = splitDragBefore_.orientation == fasticc::SplitOrientation::Horizontal
                ? static_cast<int>(std::lround(point.y)) : static_cast<int>(std::lround(point.x));
            splitDragPointerOffset_ = pointerCoordinate - (splitDragBefore_.start + splitDragBefore_.end) / 2;
            splitInteractionState_ = SplitInteractionState::DraggingBoundary;
            splitCandidateVisible_ = false;
            BeginPointerInteraction(fasticc::PointerInteractionOwner::SplitDrag);
            return true;
        }
        splitSession_.ClearSelection();
        InvalidateImageViewport();
        if (!SplitPointInsideImage(x, y)) return true;
        splitPendingDown_ = POINT{x, y};
        splitLastMouse_ = splitPendingDown_;
        const auto point = SplitScreenToSource(static_cast<float>(x), static_cast<float>(y));
        splitCandidateOrientation_ = ResolveSplitCandidateOrientation(x, y);
        splitCandidateAnchor_ = splitCandidateOrientation_ == fasticc::SplitOrientation::Horizontal
            ? static_cast<int>(std::lround(point.y)) : static_cast<int>(std::lround(point.x));
        splitInteractionState_ = SplitInteractionState::PendingClick;
        BeginPointerInteraction(fasticc::PointerInteractionOwner::SplitDrag);
        return true;
    }

    bool HandleSplitMouseMove(int x, int y) {
        if (!IsSplitMode()) return false;
        if (splitPreparing_ || splitExporting_ || !splitSourceImage_) return true;
        if (splitInteractionState_ == SplitInteractionState::DraggingBoundary && splitDragBoundaryIndex_) {
            splitLastMouse_ = POINT{x, y};
            if (!splitBoundaryDragStarted_) {
                if (std::abs(x - splitPendingDown_.x) < GetSystemMetrics(SM_CXDRAG) &&
                    std::abs(y - splitPendingDown_.y) < GetSystemMetrics(SM_CYDRAG)) return true;
                splitBoundaryDragStarted_ = true;
            }
            const auto point = SplitScreenToSource(static_cast<float>(x), static_cast<float>(y));
            const int pointerCoordinate = splitDragBefore_.orientation == fasticc::SplitOrientation::Horizontal
                ? static_cast<int>(std::lround(point.y)) : static_cast<int>(std::lround(point.x));
            const int extent = splitDragBefore_.orientation == fasticc::SplitOrientation::Horizontal
                ? static_cast<int>(splitSourceImage_->height) : static_cast<int>(splitSourceImage_->width);
            const int originalCenter = (splitDragBefore_.start + splitDragBefore_.end) / 2;
            const int halfBefore = originalCenter - splitDragBefore_.start;
            const int halfAfter = splitDragBefore_.end - originalCenter;
            const int coordinate = std::clamp(pointerCoordinate - splitDragPointerOffset_,
                1 + halfBefore, std::max(1 + halfBefore, extent - 1 - halfAfter));
            const int delta = coordinate - originalCenter;
            splitDragPreview_ = splitDragBefore_;
            splitDragPreview_.start = splitDragBefore_.start + delta;
            splitDragPreview_.end = splitDragBefore_.end + delta;
            UpdateSplitLensBitmap(static_cast<int>(std::lround(point.x)), static_cast<int>(std::lround(point.y)));
            InvalidateMouseDrivenViewport();
            return true;
        }
        if (splitInteractionState_ == SplitInteractionState::PendingClick) {
            const int dx = x - splitPendingDown_.x;
            const int dy = y - splitPendingDown_.y;
            const int threshold = Ui(8);
            if (!fitMode_ && dx * dx + dy * dy > threshold * threshold) {
                splitInteractionState_ = SplitInteractionState::Panning;
                splitCandidateVisible_ = false;
                splitLastMouse_ = POINT{x, y};
                SetCursor(LoadCursorW(nullptr, IDC_SIZEALL));
            } else if (fitMode_) {
                const auto point = SplitScreenToSource(static_cast<float>(x), static_cast<float>(y));
                splitCandidateAnchor_ = splitCandidateOrientation_ == fasticc::SplitOrientation::Horizontal
                    ? static_cast<int>(std::lround(point.y)) : static_cast<int>(std::lround(point.x));
                UpdateSplitLensBitmap(static_cast<int>(std::lround(point.x)), static_cast<int>(std::lround(point.y)));
                InvalidateMouseDrivenViewport();
            }
            return true;
        }
        if (splitInteractionState_ == SplitInteractionState::Panning) {
            if (!fitMode_) {
                const POINT current{x, y};
                panX_ += static_cast<float>(current.x - splitLastMouse_.x);
                panY_ += static_cast<float>(current.y - splitLastMouse_.y);
                splitLastMouse_ = current;
                ClampPan();
                InvalidateMouseDrivenViewport();
            }
            return true;
        }
        UpdateSplitHover(x, y);
        return true;
    }

    bool HandleSplitLeftButtonUp(int x, int y) {
        if (!IsSplitMode()) return false;
        if (splitPreparing_ || splitExporting_ || !splitSourceImage_) return true;
        if (splitInteractionState_ == SplitInteractionState::DraggingBoundary && splitDragBoundaryIndex_) {
            // Keep the guide exactly where the user released it. Nearby pixel
            // structure is resolved only for the exported cut, so the UI never
            // appears to pull the line away from the pointer.
            HandleSplitMouseMove(x, y);
            if (splitBoundaryDragStarted_) {
                splitSession_.CommitDraggedBoundary(
                    *splitDragBoundaryIndex_, splitDragBefore_, splitDragPreview_);
            }
            splitDragBoundaryIndex_.reset();
            splitInteractionState_ = SplitInteractionState::Idle;
            EndPointerInteraction();
            SyncSplitControlsAfterSessionChange();
            UpdateSplitHover(x, y);
            return true;
        }
        if (splitInteractionState_ == SplitInteractionState::PendingClick) {
            const int dx = x - splitPendingDown_.x;
            const int dy = y - splitPendingDown_.y;
            const int threshold = Ui(8);
            if ((fitMode_ || dx * dx + dy * dy <= threshold * threshold) && SplitPointInsideImage(x, y)) {
                const auto point = SplitScreenToSource(static_cast<float>(x), static_cast<float>(y));
                const auto orientation = ResolveSplitCandidateOrientation(x, y);
                const int coordinate = orientation == fasticc::SplitOrientation::Horizontal
                    ? static_cast<int>(std::lround(point.y)) : static_cast<int>(std::lround(point.x));
                const auto before = splitSession_.Boundaries();
                const bool accepted = splitSession_.AddBoundary(fasticc::SplitBoundary{
                    orientation, fasticc::SplitBoundaryType::DirectCut, coordinate, coordinate});
                if (accepted && splitSession_.Boundaries().size() > before.size()) {
                    const auto& after = splitSession_.Boundaries();
                    const auto added = std::find_if(after.begin(), after.end(), [&](const auto& boundary) {
                        if (boundary.orientation != orientation || std::abs(boundary.Center() - coordinate) > 1) return false;
                        return std::none_of(before.begin(), before.end(), [&](const auto& previous) {
                            return previous.orientation == orientation &&
                                std::abs(previous.Center() - boundary.Center()) <= 1;
                        });
                    });
                    if (added != after.end()) StartSplitBoundaryFeedback(*added);
                }
                SyncSplitControlsAfterSessionChange();
            }
            splitInteractionState_ = SplitInteractionState::Idle;
            EndPointerInteraction();
            UpdateSplitHover(x, y);
            return true;
        }
        if (splitInteractionState_ == SplitInteractionState::Panning) {
            splitInteractionState_ = SplitInteractionState::Idle;
            EndPointerInteraction();
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            UpdateSplitHover(x, y);
            return true;
        }
        return true;
    }

    bool HandleSplitDoubleClick(int x, int y) {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_) return IsSplitMode();
        const auto hit = HitTestSplitBoundary(x, y);
        if (hit && splitSession_.SelectBoundary(*hit)) {
            ClearSplitBoundaryFeedback();
            if (splitSession_.DeleteSelectedBoundary()) {
                splitHoverBoundary_.reset();
                SyncSplitControlsAfterSessionChange();
            }
        }
        return true;
    }

    void ShowSplitBoundaryContextMenu(int screenX, int screenY) {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_ || !splitSourceImage_) return;
        POINT screenPoint{screenX, screenY};
        if (screenX == -1 && screenY == -1) {
            if (!GetCursorPos(&screenPoint)) return;
        }
        POINT clientPoint = screenPoint;
        if (!ScreenToClient(hwnd_, &clientPoint)) return;
        const auto hit = screenX == -1 && screenY == -1
            ? splitSession_.SelectedBoundary() : HitTestSplitBoundary(clientPoint.x, clientPoint.y);
        if (!hit) return;
        splitSession_.SelectBoundary(*hit);
        InvalidateImageViewport();

        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        constexpr UINT kDeleteSplitBoundary = 1u;
        AppendMenuW(menu, MF_STRING, kDeleteSplitBoundary, L"删除切线");
        SetForegroundWindow(hwnd_);
        const UINT command = TrackPopupMenu(
            menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
            screenPoint.x, screenPoint.y, 0, hwnd_, nullptr);
        DestroyMenu(menu);
        if (command == kDeleteSplitBoundary) {
            ClearSplitBoundaryFeedback();
            if (splitSession_.DeleteSelectedBoundary()) {
                splitHoverBoundary_.reset();
                splitControlEditPending_ = false;
                SyncSplitControlsAfterSessionChange(true);
            }
        }
    }

    void HandleSplitCaptureChanged() {
        if (!IsSplitMode()) return;
        ClearSplitBoundaryFeedback();
        if (splitInteractionState_ == SplitInteractionState::DraggingBoundary) {
            splitDragBoundaryIndex_.reset();
        }
        splitInteractionState_ = SplitInteractionState::Idle;
        splitCandidateVisible_ = false;
    }

    void DrawSplitBoundary(const fasticc::SplitBoundary& boundary, const D2D1_RECT_F& destination,
        ID2D1SolidColorBrush* lineBrush, ID2D1SolidColorBrush* bandBrush, float width = 1.5f) {
        if (!lineBrush) return;
        if (boundary.orientation == fasticc::SplitOrientation::Horizontal) {
            const float start = SplitSourceToScreen(0.0f, static_cast<float>(boundary.start)).y;
            const float end = SplitSourceToScreen(0.0f, static_cast<float>(boundary.end)).y;
            if (boundary.type == fasticc::SplitBoundaryType::SeparatorBand && bandBrush) {
                renderTarget_->FillRectangle(D2D1::RectF(destination.left, start, destination.right, end), bandBrush);
                renderTarget_->DrawLine(D2D1::Point2F(destination.left, start), D2D1::Point2F(destination.right, start), lineBrush, width);
                renderTarget_->DrawLine(D2D1::Point2F(destination.left, end), D2D1::Point2F(destination.right, end), lineBrush, width);
            } else {
                renderTarget_->DrawLine(D2D1::Point2F(destination.left, start), D2D1::Point2F(destination.right, start), lineBrush, width);
            }
        } else {
            const float start = SplitSourceToScreen(static_cast<float>(boundary.start), 0.0f).x;
            const float end = SplitSourceToScreen(static_cast<float>(boundary.end), 0.0f).x;
            if (boundary.type == fasticc::SplitBoundaryType::SeparatorBand && bandBrush) {
                renderTarget_->FillRectangle(D2D1::RectF(start, destination.top, end, destination.bottom), bandBrush);
                renderTarget_->DrawLine(D2D1::Point2F(start, destination.top), D2D1::Point2F(start, destination.bottom), lineBrush, width);
                renderTarget_->DrawLine(D2D1::Point2F(end, destination.top), D2D1::Point2F(end, destination.bottom), lineBrush, width);
            } else {
                renderTarget_->DrawLine(D2D1::Point2F(start, destination.top), D2D1::Point2F(start, destination.bottom), lineBrush, width);
            }
        }
    }

    void DrawSplitOverlay(const D2D1_RECT_F& destination) {
        if (!renderTarget_ || !IsSplitMode() || splitPreparing_ || !splitSourceImage_) return;
        ID2D1SolidColorBrush* line = GetCachedSolidColorBrush(D2D1::ColorF(0.98f, 0.32f, 0.12f, 0.92f));
        ID2D1SolidColorBrush* hover = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 0.75f, 0.10f, 1.0f));
        ID2D1SolidColorBrush* band = GetCachedSolidColorBrush(D2D1::ColorF(0.98f, 0.32f, 0.12f, 0.17f));
        ID2D1SolidColorBrush* candidate = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kPrimarySubmit.Rf(), fasticc::UiPalette::kPrimarySubmit.Gf(), fasticc::UiPalette::kPrimarySubmit.Bf(), 0.88f));
        ID2D1SolidColorBrush* numberBg = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kSurfaceCard.Rf(), fasticc::UiPalette::kSurfaceCard.Gf(), fasticc::UiPalette::kSurfaceCard.Bf(), 0.95f));
        ID2D1SolidColorBrush* numberText = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kTextPrimary.Rf(), fasticc::UiPalette::kTextPrimary.Gf(), fasticc::UiPalette::kTextPrimary.Bf(), 1.0f));
        ID2D1SolidColorBrush* invalidRectBrush = GetCachedSolidColorBrush(D2D1::ColorF(0.92f, 0.08f, 0.08f, 0.94f));
        ID2D1SolidColorBrush* invalidNumberBg = GetCachedSolidColorBrush(D2D1::ColorF(fasticc::UiPalette::kFeedbackError.Rf(), fasticc::UiPalette::kFeedbackError.Gf(), fasticc::UiPalette::kFeedbackError.Bf(), 1.0f));
        ID2D1SolidColorBrush* invalidNumberText = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 1.0f));
        ID2D1SolidColorBrush* invalidRectFill = GetCachedSolidColorBrush(D2D1::ColorF(0.92f, 0.08f, 0.08f, 0.16f));
        ID2D1SolidColorBrush* lensBg = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f));
        ID2D1SolidColorBrush* lensBorder = GetCachedSolidColorBrush(D2D1::ColorF(0.12f, 0.12f, 0.12f, 0.72f));

        const auto& boundaries = splitSession_.Boundaries();
        const ULONGLONG splitFeedbackNow = splitBoundaryFeedbackStartedAt_ != 0u
            ? UiMotionNowMs() : 0u;
        for (std::size_t index = 0; index < boundaries.size(); ++index) {
            if (splitInteractionState_ == SplitInteractionState::DraggingBoundary &&
                splitDragBoundaryIndex_ && *splitDragBoundaryIndex_ == index) continue;
            const bool selected = splitSession_.SelectedBoundary() == index;
            const bool highlighted = selected || (splitHoverBoundary_ && *splitHoverBoundary_ == index);
            const float baseWidth = selected ? UiF(3.2f) : (highlighted ? UiF(2.2f) : UiF(1.5f));
            DrawSplitBoundary(boundaries[index], destination, highlighted && hover ? hover : line, band,
                baseWidth + SplitBoundaryFeedbackExtraWidth(boundaries[index], splitFeedbackNow));
        }
        if (splitInteractionState_ == SplitInteractionState::DraggingBoundary && splitDragBoundaryIndex_) {
            DrawSplitBoundary(splitDragPreview_, destination, hover ? hover : line, band, UiF(2.2f));
        } else if (splitCandidateVisible_ && candidate) {
            fasticc::SplitBoundary preview;
            preview.orientation = splitCandidateOrientation_;
            preview.type = fasticc::SplitBoundaryType::DirectCut;
            preview.start = preview.end = splitCandidateAnchor_;
            DrawSplitBoundary(preview, destination, candidate, nullptr, UiF(1.2f));
        }

        if ((splitCandidateVisible_ || splitHoverBoundary_.has_value() ||
             splitInteractionState_ == SplitInteractionState::DraggingBoundary ||
             splitInteractionState_ == SplitInteractionState::PendingClick) &&
            SplitPointInsideImage(splitLastMouse_.x, splitLastMouse_.y) &&
            splitInteractionState_ != SplitInteractionState::Panning) {
            ID2D1SolidColorBrush* pointerOuterStroke = GetCachedSolidColorBrush(
                D2D1::ColorF(0.18f, 0.12f, 0.08f, 0.94f));
            ID2D1SolidColorBrush* pointerInnerStroke = GetCachedSolidColorBrush(
                D2D1::ColorF(1.0f, 0.96f, 0.84f, 0.98f));
            const D2D1_ELLIPSE pointer = D2D1::Ellipse(
                D2D1::Point2F(static_cast<float>(splitLastMouse_.x), static_cast<float>(splitLastMouse_.y)),
                UiF(6.0f), UiF(6.0f));
            if (pointerOuterStroke) renderTarget_->DrawEllipse(pointer, pointerOuterStroke, UiF(2.4f));
            if (pointerInnerStroke) renderTarget_->DrawEllipse(pointer, pointerInnerStroke, UiF(1.0f));
            SafeRelease(pointerInnerStroke);
            SafeRelease(pointerOuterStroke);
        }

        const auto rects = splitSession_.PreviewRects();
        const auto invalidRectIndices = UnsafeSplitExportRectIndices(1);
        if (timelineTextFormat_ && numberBg && numberText) {
            for (std::size_t index = 0; index < rects.size(); ++index) {
                const auto& rect = rects[index];
                const bool invalid = std::find(invalidRectIndices.begin(), invalidRectIndices.end(), index) !=
                    invalidRectIndices.end();
                const D2D1_POINT_2F topLeft = SplitSourceToScreen(static_cast<float>(rect.left), static_cast<float>(rect.top));
                const D2D1_POINT_2F bottomRight = SplitSourceToScreen(static_cast<float>(rect.right), static_cast<float>(rect.bottom));
                const D2D1_RECT_F screenRect = D2D1::RectF(topLeft.x, topLeft.y, bottomRight.x, bottomRight.y);
                if (invalid && invalidRectFill && invalidRectBrush) {
                    renderTarget_->FillRectangle(screenRect, invalidRectFill);
                    renderTarget_->DrawRectangle(screenRect, invalidRectBrush, UiF(2.0f));
                }
                const std::wstring label = std::wstring(index + 1u < 10u ? L"0" : L"") + std::to_wstring(index + 1u);
                const float badgeW = std::max(UiF(28.0f), std::ceil(MeasureSingleLineTextWidth(label)) + UiF(12.0f));
                const float badgeH = UiF(24.0f);
                const float inset = UiF(6.0f);
                if (screenRect.right - screenRect.left < badgeW + inset * 2.0f ||
                    screenRect.bottom - screenRect.top < badgeH + inset * 2.0f) continue;
                const D2D1_RECT_F badge = D2D1::RectF(screenRect.left + inset, screenRect.top + inset,
                    screenRect.left + inset + badgeW, screenRect.top + inset + badgeH);
                const bool errorBadge = invalid && invalidNumberBg && invalidNumberText;
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(badge, UiF(5.0f), UiF(5.0f)),
                    errorBadge ? invalidNumberBg : numberBg);
                DrawThumbnailText(label, badge, errorBadge ? invalidNumberText : numberText, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
        }

        if (splitLensBitmap_) {
            const RECT viewport = ImageViewportRect();
            const float viewportWidth = static_cast<float>(viewport.right - viewport.left);
            const float desiredLensWidth = std::clamp(
                viewportWidth * 0.28f, UiF(260.0f), UiF(420.0f));
            const D2D1_SIZE_F bitmapSize = splitLensBitmap_->GetSize();
            const float aspect = bitmapSize.width > 0.0f ? bitmapSize.height / bitmapSize.width : 0.66f;
            const D2D1_POINT_2F focus = SplitSourceToScreen(
                static_cast<float>(splitLensAnchorX_), static_cast<float>(splitLensAnchorY_));
            const fasticc::SplitLensLayout lensLayout = fasticc::PlaceSplitLensCard(
                fasticc::SplitGeometryRectF{
                    static_cast<float>(viewport.left), static_cast<float>(viewport.top),
                    static_cast<float>(viewport.right), static_cast<float>(viewport.bottom)},
                fasticc::SplitGeometryPointF{
                    static_cast<float>(splitLastMouse_.x), static_cast<float>(splitLastMouse_.y)},
                fasticc::SplitGeometryPointF{focus.x, focus.y},
                desiredLensWidth,
                aspect,
                UiF(96.0f),
                UiF(14.0f),
                UiF(4.0f),
                UiF(10.0f),
                UiF(24.0f),
                splitLensCorner_);
            const D2D1_RECT_F card = D2D1::RectF(
                lensLayout.card.left, lensLayout.card.top,
                lensLayout.card.right, lensLayout.card.bottom);
            const D2D1_RECT_F imageRect = D2D1::RectF(
                lensLayout.image.left, lensLayout.image.top,
                lensLayout.image.right, lensLayout.image.bottom);
            if (lensLayout.valid) {
                splitLensCorner_ = lensLayout.corner;
                if (lensBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(card, UiF(8.0f), UiF(8.0f)), lensBg);
                renderTarget_->DrawBitmap(splitLensBitmap_, imageRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
                if (lensBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(card, UiF(8.0f), UiF(8.0f)), lensBorder, UiF(1.0f));
            }
            if (lensLayout.valid && hover) {
                const auto sourceToLensX = [&](int sourceX) {
                    const float u = static_cast<float>(sourceX - splitLensSourceRect_.left) /
                        std::max(1, splitLensSourceRect_.right - splitLensSourceRect_.left);
                    return imageRect.left + u * (imageRect.right - imageRect.left);
                };
                const auto sourceToLensY = [&](int sourceY) {
                    const float v = static_cast<float>(sourceY - splitLensSourceRect_.top) /
                        std::max(1, splitLensSourceRect_.bottom - splitLensSourceRect_.top);
                    return imageRect.top + v * (imageRect.bottom - imageRect.top);
                };
                std::optional<fasticc::SplitBoundary> activeBoundary;
                if (splitInteractionState_ == SplitInteractionState::DraggingBoundary && splitDragBoundaryIndex_) {
                    activeBoundary = splitDragPreview_;
                } else if (splitHoverBoundary_ && *splitHoverBoundary_ < splitSession_.Boundaries().size()) {
                    activeBoundary = splitSession_.Boundaries()[*splitHoverBoundary_];
                }
                if (activeBoundary) {
                    const auto& boundary = *activeBoundary;
                    if (boundary.orientation == fasticc::SplitOrientation::Vertical) {
                        const float start = sourceToLensX(boundary.start);
                        const float end = sourceToLensX(boundary.end);
                        if (boundary.type == fasticc::SplitBoundaryType::SeparatorBand && band) {
                            renderTarget_->FillRectangle(D2D1::RectF(std::min(start, end), imageRect.top,
                                std::max(start, end), imageRect.bottom), band);
                            renderTarget_->DrawLine(D2D1::Point2F(start, imageRect.top), D2D1::Point2F(start, imageRect.bottom), hover, UiF(1.2f));
                            renderTarget_->DrawLine(D2D1::Point2F(end, imageRect.top), D2D1::Point2F(end, imageRect.bottom), hover, UiF(1.2f));
                        } else {
                            renderTarget_->DrawLine(D2D1::Point2F(start, imageRect.top), D2D1::Point2F(start, imageRect.bottom), hover, UiF(1.2f));
                        }
                    } else {
                        const float start = sourceToLensY(boundary.start);
                        const float end = sourceToLensY(boundary.end);
                        if (boundary.type == fasticc::SplitBoundaryType::SeparatorBand && band) {
                            renderTarget_->FillRectangle(D2D1::RectF(imageRect.left, std::min(start, end),
                                imageRect.right, std::max(start, end)), band);
                            renderTarget_->DrawLine(D2D1::Point2F(imageRect.left, start), D2D1::Point2F(imageRect.right, start), hover, UiF(1.2f));
                            renderTarget_->DrawLine(D2D1::Point2F(imageRect.left, end), D2D1::Point2F(imageRect.right, end), hover, UiF(1.2f));
                        } else {
                            renderTarget_->DrawLine(D2D1::Point2F(imageRect.left, start), D2D1::Point2F(imageRect.right, start), hover, UiF(1.2f));
                        }
                    }
                } else if (splitCandidateVisible_) {
                    if (splitCandidateOrientation_ == fasticc::SplitOrientation::Vertical) {
                        const float x = sourceToLensX(splitCandidateAnchor_);
                        renderTarget_->DrawLine(D2D1::Point2F(x, imageRect.top), D2D1::Point2F(x, imageRect.bottom), hover, UiF(1.2f));
                    } else {
                        const float y = sourceToLensY(splitCandidateAnchor_);
                        renderTarget_->DrawLine(D2D1::Point2F(imageRect.left, y), D2D1::Point2F(imageRect.right, y), hover, UiF(1.2f));
                    }
                }
            }
        }

        SafeRelease(lensBorder);
        SafeRelease(lensBg);
        SafeRelease(invalidNumberText);
        SafeRelease(invalidNumberBg);
        SafeRelease(invalidRectFill);
        SafeRelease(invalidRectBrush);
        SafeRelease(numberText);
        SafeRelease(numberBg);
        SafeRelease(candidate);
        SafeRelease(band);
        SafeRelease(hover);
        SafeRelease(line);
    }

    std::optional<int> ReadSplitDimension(HWND edit) const {
        if (!edit) return std::nullopt;
        wchar_t buffer[16]{};
        GetWindowTextW(edit, buffer, static_cast<int>(std::size(buffer)));
        if (buffer[0] < L'1' || buffer[0] > L'8' || buffer[1] != L'\0') return std::nullopt;
        return static_cast<int>(buffer[0] - L'0');
    }

    bool SplitRedetectNeeded() const {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_) return false;
        wchar_t rowsText[16]{};
        wchar_t colsText[16]{};
        if (splitRowsEdit_) GetWindowTextW(splitRowsEdit_, rowsText, static_cast<int>(std::size(rowsText)));
        if (splitColsEdit_) GetWindowTextW(splitColsEdit_, colsText, static_cast<int>(std::size(colsText)));
        const bool rowsEmpty = rowsText[0] == L'\0';
        const bool colsEmpty = colsText[0] == L'\0';
        if (rowsEmpty && colsEmpty) {
            return true;
        }
        const auto rows = ReadSplitDimension(splitRowsEdit_);
        const auto cols = ReadSplitDimension(splitColsEdit_);
        if (!rows || !cols) return false;
        return *rows != splitSession_.Detection().rows || *cols != splitSession_.Detection().cols;
    }

    void SyncSplitControlsAfterSessionChange(bool force = false) {
        if (!IsSplitMode()) return;
        splitUpdatingControls_ = true;
        const auto& detection = splitSession_.Detection();
        if (force || !splitControlEditPending_) {
            SetControlTextIfChanged(splitRowsEdit_, std::to_wstring(detection.rows));
            SetControlTextIfChanged(splitColsEdit_, std::to_wstring(detection.cols));
            splitControlEditPending_ = false;
        }
        const wchar_t* modeLabel = detection.kind == fasticc::SplitLayoutKind::Grid
            ? L"宫格" : (detection.kind == fasticc::SplitLayoutKind::WideImage ? L"横图" : L"长图");
        SetControlTextIfChanged(splitModeLabel_, modeLabel);
        splitUpdatingControls_ = false;
        const bool redetectVisibilityChanged = SetControlVisibleIfChanged(
            splitRedetectButton_, startupControlsVisible_ && SplitRedetectNeeded());
        UpdateToolbarState();
        if (redetectVisibilityChanged) LayoutToolbarButtons();
        InvalidateImageViewport();
    }

    static LRESULT CALLBACK SplitDimensionEditSubclassProc(HWND edit, UINT message,
        WPARAM wParam, LPARAM lParam, UINT_PTR subclass, DWORD_PTR owner) {
        auto* app = reinterpret_cast<ViewerApp*>(owner);
        TrackEditImeComposition(edit, message);
        const HWND tabTarget = edit == app->splitRowsEdit_ ? app->splitColsEdit_ : app->splitRowsEdit_;
        const bool canSwitchSplitDimension = tabTarget && IsWindowVisible(tabTarget) &&
            IsWindowEnabled(tabTarget) && !EditImeComposing(edit);
        if (message == WM_KEYDOWN && !EditImeComposing(edit)) {
            if (wParam == VK_RETURN) {
                app->RequestSplitRedetect();
                return 0;
            }
            if (wParam == VK_ESCAPE) {
                if (app->IsSplitMode()) {
                    app->SyncSplitControlsAfterSessionChange(true);
                    SetFocus(app->hwnd_);
                }
                return 0;
            }
            if (wParam == VK_TAB &&
                (GetKeyState(VK_CONTROL) & 0x8000) == 0 &&
                (GetKeyState(VK_MENU) & 0x8000) == 0) {
                if (canSwitchSplitDimension) {
                    SetFocus(tabTarget);
                    SendMessageW(tabTarget, EM_SETSEL, 0, -1);
                    return 0;
                }
                // The main viewer is not a dialog: default EDIT handling alone
                // cannot guarantee Tab traversal if the other dimension is hidden.
                // Prefer the next enabled tab-stop control, and let native
                // handling take over only when there is no valid destination.
                const HWND parent = GetParent(edit);
                const HWND next = parent ? GetNextDlgTabItem(
                    parent, edit, (GetKeyState(VK_SHIFT) & 0x8000) != 0) : nullptr;
                if (next && next != edit && IsWindowVisible(next) && IsWindowEnabled(next)) {
                    SetFocus(next);
                    return 0;
                }
                return DefSubclassProc(edit, message, wParam, lParam);
            }
            if (wParam == 'A' &&
                (GetKeyState(VK_CONTROL) & 0x8000) != 0 &&
                (GetKeyState(VK_MENU) & 0x8000) == 0) {
                SendMessageW(edit, EM_SETSEL, 0, -1);
                return 0;
            }
        }
        if (message == WM_CHAR && !EditImeComposing(edit) &&
            (wParam == 1 || wParam == VK_RETURN || wParam == VK_ESCAPE ||
             (wParam == VK_TAB && canSwitchSplitDimension))) {
            return 0;
        }
        if (message == WM_GETDLGCODE &&
            (wParam == VK_RETURN || wParam == VK_ESCAPE ||
             (wParam == VK_TAB && canSwitchSplitDimension))) {
            return DefSubclassProc(edit, message, wParam, lParam) | DLGC_WANTALLKEYS;
        }
        if (message == WM_NCDESTROY) {
            RemoveWindowSubclass(edit, SplitDimensionEditSubclassProc, subclass);
        }
        const LRESULT result = DefSubclassProc(edit, message, wParam, lParam);
        if (message == WM_SETFOCUS || message == WM_LBUTTONDOWN) {
            app->splitSession_.ClearSelection();
            app->ClearSplitHoverFeedback(false);
            app->InvalidateImageViewport();
        } else if (message == WM_MOUSEMOVE) {
            app->ClearSplitHoverFeedback(true);
        }
        return result;
    }

    bool SplitDimensionFocused() const noexcept {
        const HWND focused = GetFocus();
        return IsSplitMode() && focused && (focused == splitRowsEdit_ || focused == splitColsEdit_);
    }

    void EnsureSplitControls() {
        if (splitConfirmButton_) return;
        splitLongButton_ = CreateOwnerButton(L"长图", kButtonSplitLong, 48);
        splitWideButton_ = CreateOwnerButton(L"横图", kButtonSplitWide, 48);
        splitGridButton_ = CreateOwnerButton(L"宫格", kButtonSplitGrid, 48);
        splitUndoButton_ = CreateOwnerButton(L"撤销", kButtonSplitUndo, 50);
        splitRedetectButton_ = CreateOwnerButton(L"重新识别", kButtonSplitRedetect, 76);
        splitCancelButton_ = CreateOwnerButton(L"取消", kButtonSplitCancel, 50);
        splitConfirmButton_ = CreateOwnerButton(L"导出", kButtonSplitConfirm, 78);
        splitRowsEdit_ = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_TABSTOP | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
            0, 0, Ui(42), Ui(qiewer::editorshell::kInputHeight - 2), hwnd_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditSplitRows)), instance_, nullptr);
        splitColsEdit_ = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_TABSTOP | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
            0, 0, Ui(42), Ui(qiewer::editorshell::kInputHeight - 2), hwnd_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditSplitCols)), instance_, nullptr);
        splitMultiplyLabel_ = CreateWindowExW(0, L"STATIC", L"×", WS_CHILD | SS_CENTER | SS_CENTERIMAGE,
            0, 0, Ui(18), Ui(24), hwnd_, nullptr, instance_, nullptr);
        splitModeLabel_ = CreateWindowExW(0, L"STATIC", L"长图", WS_CHILD | SS_LEFT | SS_CENTERIMAGE,
            0, 0, Ui(42), Ui(24), hwnd_, nullptr, instance_, nullptr);
        const auto attachSplitScrub = [this](HWND edit) {
            fasticc::numeric_scrub::NumericScrubCallbacks cb;
            cb.unfocusTarget = hwnd_;
            cb.forwardWheelToParent = false;
            cb.canInteract = [this, edit] {
                return IsSplitMode() && !splitPreparing_ && !splitExporting_ && IsWindowEnabled(edit) != FALSE;
            };
            cb.getSpec = [] {
                fasticc::numeric_scrub::NumericScrubStepSpec spec{};
                spec.minValue = 1.0;
                spec.maxValue = 32.0;
                spec.defaultValue = 2.0;
                spec.normalStep = 1.0;
                spec.normalPixelsPerStepDip = 8.0;
                spec.shiftStep = 5.0;
                spec.shiftPixelsPerStepDip = 16.0;
                spec.ctrlStep = 1.0;
                spec.ctrlPixelsPerStepDip = 16.0;
                return spec;
            };
            cb.getValue = [this, edit] {
                return static_cast<double>(ReadSplitDimension(edit).value_or(2));
            };
            cb.onScrubValue = [this, edit](double val, fasticc::numeric_scrub::ScrubModifier) {
                const int dim = std::clamp(static_cast<int>(std::lround(val)), 1, 32);
                splitUpdatingControls_ = true;
                SetControlTextIfChanged(edit, std::to_wstring(dim));
                splitUpdatingControls_ = false;
                splitControlEditPending_ = true;
                RedrawWindow(edit, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
            };
            cb.onEndScrub = [this, edit](bool commit, bool changed, double startValue) {
                if (!changed) return;
                if (!commit) {
                    const int restore = std::clamp(static_cast<int>(std::lround(startValue)), 1, 32);
                    splitUpdatingControls_ = true;
                    SetControlTextIfChanged(edit, std::to_wstring(restore));
                    splitUpdatingControls_ = false;
                    splitControlEditPending_ = false;
                    UpdateToolbarState();
                    return;
                }
                if (IsSplitMode()) {
                    RequestSplitRedetect();
                }
            };
            cb.onCommitRequested = [this] { RequestSplitRedetect(); };
            cb.onReset = [this, edit] {
                if (!IsSplitMode() || splitPreparing_ || splitExporting_) return;
                splitUpdatingControls_ = true;
                SetControlTextIfChanged(edit, L"2");
                splitUpdatingControls_ = false;
                splitControlEditPending_ = true;
                RequestSplitRedetect();
            };
            fasticc::numeric_scrub::AttachNumericScrubEdit(edit, std::move(cb));
        };
        if (splitRowsEdit_) {
            SendMessageW(splitRowsEdit_, EM_SETLIMITTEXT, 16, 0);
            SetWindowSubclass(splitRowsEdit_, SplitDimensionEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
            SendMessageW(splitRowsEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"行"));
            fasticc::MakeEditControlVerticallyCentered(splitRowsEdit_, true, 2);
            fasticc::SetCenteredEditCombinedBoxMember(splitRowsEdit_, true);
            attachSplitScrub(splitRowsEdit_);
        }
        if (splitColsEdit_) {
            SendMessageW(splitColsEdit_, EM_SETLIMITTEXT, 16, 0);
            SetWindowSubclass(splitColsEdit_, SplitDimensionEditSubclassProc, 1, reinterpret_cast<DWORD_PTR>(this));
            SendMessageW(splitColsEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"列"));
            fasticc::MakeEditControlVerticallyCentered(splitColsEdit_, true, 2);
            fasticc::SetCenteredEditCombinedBoxMember(splitColsEdit_, true);
            attachSplitScrub(splitColsEdit_);
        }
        ApplyToolbarFonts();
        AddToolbarTooltip(splitLongButton_, L"切换为长图模式并重新识别横向切线");
        AddToolbarTooltip(splitWideButton_, L"切换为横图模式并重新识别竖向切线");
        AddToolbarTooltip(splitGridButton_, L"切换为宫格模式；切线按 2 × 2 手动等分，可修改行列");
        AddToolbarTooltip(splitRowsEdit_, L"当前识别的行数；修改后可按填写的行 × 列重新识别");
        AddToolbarTooltip(splitColsEdit_, L"当前识别的列数；修改后可按填写的行 × 列重新识别");
        AddToolbarTooltip(splitRedetectButton_, L"按照填写的行 × 列重新生成手动等分切线");
        AddToolbarTooltip(splitUndoButton_, L"撤销上一次切线新增、删除、移动或重新识别（Ctrl+Z）");
        AddToolbarTooltip(splitCancelButton_, L"取消切割图片并返回浏览（Esc）");
        AddToolbarTooltip(splitConfirmButton_, L"按编号顺序导出切片；输出阶段四边统一安全内缩 1px（Enter）");
    }

    void SetSplitLayoutMode(fasticc::SplitLayoutKind mode) {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_ || !splitSourceImage_) return;
        const auto currentMode = splitSession_.Detection().kind;
        if (mode == currentMode) return;
        splitUpdatingControls_ = true;
        if (mode == fasticc::SplitLayoutKind::Grid) {
            const int rows = currentMode == fasticc::SplitLayoutKind::Grid
                ? std::max(2, splitSession_.Detection().rows) : 2;
            const int cols = currentMode == fasticc::SplitLayoutKind::Grid
                ? std::max(2, splitSession_.Detection().cols) : 2;
            SetWindowTextW(splitRowsEdit_, std::to_wstring(rows).c_str());
            SetWindowTextW(splitColsEdit_, std::to_wstring(cols).c_str());
            splitUpdatingControls_ = false;
            splitControlEditPending_ = false;
            QueueSplitDetection(rows, cols, false, false, true);
        } else {
            SetWindowTextW(splitRowsEdit_, L"");
            SetWindowTextW(splitColsEdit_, L"");
            splitUpdatingControls_ = false;
            splitControlEditPending_ = false;
            QueueSplitDetection(0, 0,
                mode == fasticc::SplitLayoutKind::LongImage,
                mode == fasticc::SplitLayoutKind::WideImage,
                true);
        }
    }

    static void RecordSplitTerminal(std::atomic<std::uint64_t>& slot, std::uint64_t requestId) noexcept {
        auto previous = slot.load();
        while (previous < requestId && !slot.compare_exchange_weak(previous, requestId)) {}
    }

    void DrainSplitCompletions(bool closing) {
        if (closing) StopOwnerCompletionTimer();
        if (splitDrainingCompletions_) return;
        splitDrainingCompletions_ = true;
        struct DrainGuard { bool& active; ~DrainGuard() { active = false; } } drainGuard{splitDrainingCompletions_};
        if (closing) {
            splitDetectionRequest_ = splitExportRequest_ = 0u;
            splitPreparing_ = splitExporting_ = false;
            CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::SliceExport, splitGeneration_.load());
        }
        while (auto result = splitDetectionMailbox_.TakeOldest()) {
            if (!closing) HandleSplitReady(result.release());
        }
        while (auto result = splitExportMailbox_.TakeOldest()) {
            if (!closing) HandleSplitExportReady(result.release());
            else fasticc::AppendDiagnosticLog(L"SPLIT_TERMINAL", L"closing-output-preserved count=" + std::to_wstring(result->outputs.size()));
        }
        const auto detection = splitDetectionTerminal_.exchange(0u);
        const auto exporting = splitExportTerminal_.exchange(0u);
        const bool retireDetection = detection != 0u && detection == splitDetectionRequest_;
        const bool retireExport = exporting != 0u && exporting == splitExportRequest_;
        if (retireDetection) { splitDetectionRequest_ = 0u; splitPreparing_ = false; }
        if (retireExport) { splitExportRequest_ = 0u; splitExporting_ = false; }
        if (retireDetection || retireExport) {
            CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::SliceExport, splitGeneration_.load());
            if (!closing) {
                ShowToast(L"切割任务的结果无法接收，已保留原图和已发布的切片", fasticc::UiToastKind::WarningOrError);
                UpdateToolbarState();
            }
        }
    }

    void QueueSplitDetection(int forcedRows = 0, int forcedCols = 0,
        bool forceLong = false, bool forceWide = false, bool redetect = false) {
        if (!IsSplitMode() || splitExporting_) return;
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动切割识别任务：界面结果通道不可用。", fasticc::UiToastKind::WarningOrError);
            UpdateToolbarState();
            return;
        }
        ClearSplitBoundaryFeedback();
        splitSession_.ClearSelection();
        splitHoverBoundary_.reset();
        const std::uint64_t requestId = splitDetectionRequest_ = ++splitRequestSequence_;
        const std::uint64_t generation = ++splitGeneration_;
        const std::uint64_t loadGeneration = imageLoad_.CurrentGeneration();
        const std::wstring path = CurrentSourcePath();
        const std::shared_ptr<DecodedImage> current = splitSourceImage_
            ? splitSourceImage_ : currentImage_;
        const bool needFullDecode = !redetect && current && !path.empty() &&
            (current->displayProxy || current->fromRawPreview || current->fromPsdPreview);
        splitPreparing_ = true;
        BeginOverlayLease(fasticc::OverlayLeaseKind::SliceExport, generation, L"正在识别切割结构…");
        UpdateToolbarState();
        InvalidateImageViewport();
        ReapAuxiliaryThreads();
        try {
            auto pending = std::make_unique<SplitAsyncResult>();
            pending->path = path;
            auxiliaryThreads_.emplace_back([this, requestId, generation, loadGeneration, path, current,
                    needFullDecode, forcedRows, forcedCols, forceLong, forceWide, redetect,
                    result = std::move(pending)]() mutable {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                result->generation = generation;
                result->requestId = requestId;
                result->loadGeneration = loadGeneration;
                result->redetect = redetect;
                const auto cancelled = [this, generation, loadGeneration]() {
                    return shuttingDown_.load() || generation != splitGeneration_.load() ||
                        loadGeneration != imageLoad_.CurrentGeneration();
                };
                std::shared_ptr<DecodedImage> source = current;
                HRESULT com = S_FALSE;
                IWICImagingFactory* factory = nullptr;
                try {
                    if (needFullDecode && !cancelled()) {
                        com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                        result->result = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
                        if (SUCCEEDED(result->result) && factory) {
                            result->result = DecodePath(factory, path, L"", source, 0u, false, false, cancelled);
                        }
                    } else {
                        result->result = source ? S_OK : E_FAIL;
                    }
                    if (SUCCEEDED(result->result) && source && !cancelled()) {
                        if (source->displayProxy && needFullDecode) {
                            result->error = L"当前格式只能提供预览分辨率，无法进入精确切割图片。";
                            result->result = E_FAIL;
                        } else {
                            const auto& pixels = source->srgbPixels.empty() ? source->displayPixels : source->srgbPixels;
                            const std::uint64_t required = static_cast<std::uint64_t>(source->width) * source->height * 4ull;
                            if (source->width == 0u || source->height == 0u || required > pixels.size()) {
                                result->result = E_FAIL;
                                result->error = L"当前图片像素数据不可用。";
                            } else {
                                const fasticc::SplitImageView view{source->width, source->height, source->width * 4u, pixels.data()};
                                if (forceLong) result->detection = fasticc::DetectLongImageSplit(view);
                                else if (forceWide) result->detection = fasticc::DetectWideImageSplit(view);
                                else if (forcedRows > 0 && forcedCols > 0) result->detection = fasticc::DetectForcedGridSplit(view, forcedRows, forcedCols);
                                else result->detection = fasticc::DetectSplitLayout(view);
                                result->image = source;
                                result->result = S_OK;
                            }
                        }
                    }
                } catch (...) {
                    result->result = E_FAIL;
                    result->error = L"切割识别发生内部错误。";
                    result->image.reset();
                }
                ClearWorkerColorContextCache();
                SafeRelease(factory);
                if (SUCCEEDED(com)) CoUninitialize();
                if (cancelled()) result->result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                const auto publication = splitDetectionMailbox_.PublishRetained(std::move(result), [this](std::uintptr_t id) {
                    return !(ControlledGuiValidationMode() && controlledSplitPostFailure_.load()) &&
                        PostMessageW(hwnd_, kMessageSplitReady, 0, static_cast<LPARAM>(id)) != FALSE;
                });
                if (publication.id == 0u) RecordSplitTerminal(splitDetectionTerminal_, requestId);
            });
        } catch (...) {
            ++splitGeneration_;
            splitPreparing_ = false;
            splitDetectionRequest_ = 0u;
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::SliceExport);
            ShowToast(L"无法启动切割识别任务", fasticc::UiToastKind::WarningOrError);
            UpdateToolbarState();
            if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
        }
    }

    bool SplitSourceHasVerifiablePixelDimensions(std::wstring* reason = nullptr) const {
        if (!HasExtension(CurrentSourcePath(), {L".svg"})) return true;
        if (reason) {
            *reason = L"SVG 当前仅提供 Windows Shell 栅格预览，无法核实原矢量的像素尺寸，不能进行精确切割。请先另存为所需分辨率的 PNG 后再切割。";
        }
        return false;
    }

    void EnterSplitMode() {
        if (workspaceMode_ != WorkspaceMode::Normal) return;
        std::wstring sourceReason;
        if (!SplitSourceHasVerifiablePixelDimensions(&sourceReason)) {
            ShowToast(sourceReason);
            return;
        }
        std::wstring reason;
        if (!OperationAvailable(kOperationSplit, &reason)) {
            if (!reason.empty()) ShowToast(reason);
            return;
        }
        EnsureSplitControls();
        ClearSplitBoundaryFeedback();
        ExitColorSamplerForExclusiveWorkspace();
        SetWorkspaceMode(WorkspaceMode::Split);
        splitSourceImage_.reset();
        splitSession_.Reset({});
        splitInteractionState_ = SplitInteractionState::Idle;
        splitHoverBoundary_.reset();
        splitDragBoundaryIndex_.reset();
        splitCandidateVisible_ = false;
        splitCandidateOrientationInitialized_ = false;
        splitLensCorner_ = fasticc::SplitLensCorner::TopRight;
        splitControlEditPending_ = false;
        SafeRelease(splitLensBitmap_);
        LayoutToolbarButtons();
        QueueSplitDetection();
    }

    void HandleSplitReady(SplitAsyncResult* rawResult) {
        std::unique_ptr<SplitAsyncResult> result(rawResult);
        if (!result || result->requestId == 0u || result->requestId != splitDetectionRequest_) return;
        splitDetectionRequest_ = 0u;
        splitPreparing_ = false;
        CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::SliceExport, result->generation);
        if (shuttingDown_.load() || !IsSplitMode() || result->generation != splitGeneration_.load() ||
            result->loadGeneration != imageLoad_.CurrentGeneration() || !SamePath(result->path, CurrentSourcePath())) return;
        if (FAILED(result->result) || !result->image) {
            const std::wstring message = result->error.empty() ? L"无法识别当前图片的切割结构。" : result->error;
            ShowCenteredMessageBox(hwnd_, message.c_str(), L"切割图片", MB_OK | MB_ICONWARNING);
            CancelSplitMode();
            return;
        }
        ClearSplitBoundaryFeedback();
        splitSourceImage_ = std::move(result->image);
        if (result->redetect) splitSession_.ReplaceDetection(result->detection, true);
        else splitSession_.Reset(result->detection);
        splitHoverBoundary_.reset();
        splitControlEditPending_ = false;
        SyncSplitControlsAfterSessionChange(true);
        ActivateModeGuidance();
        LayoutToolbarButtons();
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void CancelSplitMode() {
        if (!IsSplitMode()) return;
        ClearSplitBoundaryFeedback();
        ++splitGeneration_;
        splitDetectionRequest_ = 0u;
        splitExportRequest_ = 0u;
        splitPreparing_ = false;
        splitExporting_ = false;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::SliceExport);
        EndPointerInteraction();
        splitSourceImage_.reset();
        splitSession_.Reset({});
        splitInteractionState_ = SplitInteractionState::Idle;
        splitHoverBoundary_.reset();
        splitDragBoundaryIndex_.reset();
        splitCandidateVisible_ = false;
        splitControlEditPending_ = false;
        SafeRelease(splitLensBitmap_);
        SetWorkspaceMode(WorkspaceMode::Normal);
        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    void RequestSplitRedetect() {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_ || !splitSourceImage_) return;
        wchar_t rowsText[16]{};
        wchar_t colsText[16]{};
        GetWindowTextW(splitRowsEdit_, rowsText, static_cast<int>(std::size(rowsText)));
        GetWindowTextW(splitColsEdit_, colsText, static_cast<int>(std::size(colsText)));
        const bool automatic = rowsText[0] == L'\0' && colsText[0] == L'\0';
        const auto rows = ReadSplitDimension(splitRowsEdit_);
        const auto cols = ReadSplitDimension(splitColsEdit_);
        if (!automatic) {
            if (!rows || !cols) {
                ShowToast(L"行和列需要同时填写 1～8 的数字");
                return;
            }
            if (*rows == splitSession_.Detection().rows && *cols == splitSession_.Detection().cols) return;
        }
        if (splitSession_.ManualEdited()) {
            constexpr int kSplitRedetectConfirm = 2287;
            constexpr int kSplitRedetectCancel = 2288;
            const TASKDIALOG_BUTTON buttons[] = {
                {kSplitRedetectConfirm, L"重新识别"},
                {kSplitRedetectCancel, L"保留当前调整"}
            };
            TASKDIALOGCONFIG config{};
            config.cbSize = sizeof(config);
            config.hwndParent = hwnd_;
            config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
            config.pszWindowTitle = L"Qiewer";
            config.pszMainInstruction = L"重新识别切线？";
            config.pszContent = L"重新识别会清除当前手动调整。";
            config.cButtons = static_cast<UINT>(std::size(buttons));
            config.pButtons = buttons;
            config.nDefaultButton = kSplitRedetectCancel;
            int pressed = kSplitRedetectCancel;
            if (FAILED(TaskDialogIndirect(&config, &pressed, nullptr, nullptr)) ||
                pressed != kSplitRedetectConfirm) return;
        }
        splitControlEditPending_ = false;
        if (automatic) {
            const auto mode = splitSession_.Detection().kind;
            QueueSplitDetection(0, 0,
                mode == fasticc::SplitLayoutKind::LongImage,
                mode == fasticc::SplitLayoutKind::WideImage,
                true);
            return;
        }
        QueueSplitDetection(*rows, *cols, false, false, true);
    }

    void UndoSplitEdit() {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_) return;
        if (splitSession_.CanUndo()) ClearSplitBoundaryFeedback();
        if (splitSession_.Undo()) {
            splitControlEditPending_ = false;
            splitHoverBoundary_.reset();
            SyncSplitControlsAfterSessionChange(true);
        }
    }

    std::optional<std::size_t> SplitDeleteBoundaryTarget() const {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_) return std::nullopt;
        if (splitHoverBoundary_) {
            const auto hit = HitTestSplitBoundary(splitLastMouse_.x, splitLastMouse_.y);
            if (hit == splitHoverBoundary_) return hit;
        }
        return splitSession_.SelectedBoundary();
    }

    void DeleteSplitBoundary() {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_) return;
        const auto target = SplitDeleteBoundaryTarget();
        if (target) {
            ClearSplitBoundaryFeedback();
            if (splitSession_.DeleteBoundary(*target)) {
                splitHoverBoundary_.reset();
                splitControlEditPending_ = false;
                SyncSplitControlsAfterSessionChange(true);
            }
        }
    }

    std::wstring SplitOutputExtension(const std::wstring& sourcePath) const {
        const std::wstring extension = ToLower(std::filesystem::path(sourcePath).extension().wstring());
        if (extension == L".jpg" || extension == L".jpeg" || extension == L".jpe" || extension == L".jfif") return L".jpg";
        if (extension == L".png") return L".png";
        if (extension == L".bmp" || extension == L".dib" || extension == L".rle") return L".bmp";
        if (extension == L".tif" || extension == L".tiff") return L".tif";
        return L".png";
    }

    GUID SplitOutputContainer(const std::wstring& extension) const noexcept {
        if (extension == L".jpg") return GUID_ContainerFormatJpeg;
        if (extension == L".bmp") return GUID_ContainerFormatBmp;
        if (extension == L".tif") return GUID_ContainerFormatTiff;
        return GUID_ContainerFormatPng;
    }

    std::wstring BuildSplitOutputPath(const std::wstring& sourcePath, std::size_t index, const std::wstring& extension) const {
        const std::filesystem::path source(sourcePath);
        const std::wstring ordinal = std::wstring(index + 1u < 10u ? L"0" : L"") + std::to_wstring(index + 1u);
        const std::wstring base = source.stem().wstring() + L"_" + ordinal;
        std::filesystem::path candidate = source.parent_path() / (base + extension);
        for (unsigned int suffix = 1u; suffix < 10000u; ++suffix) {
            std::error_code existsError;
            const bool exists = std::filesystem::exists(candidate, existsError);
            if (existsError) return {};
            if (!exists) return candidate.wstring();
            candidate = source.parent_path() / (base + L"_" + std::to_wstring(suffix + 1u) + extension);
        }
        return {};
    }

    std::vector<std::size_t> UnsafeSplitExportRectIndices(int safetyInset = 1) const {
        std::vector<std::size_t> invalid;
        const auto rects = splitSession_.PreviewRects();
        const int required = std::max(0, safetyInset) * 2;
        for (std::size_t index = 0; index < rects.size(); ++index) {
            if (rects[index].Width() <= required || rects[index].Height() <= required) {
                invalid.push_back(index);
            }
        }
        return invalid;
    }

    bool SplitExportGeometryValid(int safetyInset = 1) const {
        const auto previewRects = splitSession_.PreviewRects();
        return !previewRects.empty() && UnsafeSplitExportRectIndices(safetyInset).empty();
    }

    enum class SplitExportChoice { Cancel, KeepSource, RemoveSource };

    SplitExportChoice ChooseSplitExportSource(const std::wstring& sourcePath) {
        constexpr int keep = 2291;
        constexpr int remove = 2292;
        const TASKDIALOG_BUTTON buttons[] = {
            {remove, L"不保留原图并切割"},
            {keep, L"保留原图并切割"}
        };
        const std::wstring content = L"原图：" + std::filesystem::path(sourcePath).filename().wstring() +
            L"\n\n选择后才开始生成切片。关闭或取消不会生成文件。"
            L"\n不保留原图：全部切片保存成功后移除原图，并打开第一张切片。"
            L"可在本次程序关闭前用 Ctrl+Z 恢复原图；不移入 Windows 回收站。";
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.hwndParent = hwnd_;
        config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
        config.dwCommonButtons = TDCBF_CANCEL_BUTTON;
        config.pszWindowTitle = L"切割图片";
        config.pszMainInstruction = L"切割后是否保留原图？";
        config.pszContent = content.c_str();
        config.cButtons = static_cast<UINT>(std::size(buttons));
        config.pButtons = buttons;
        config.nDefaultButton = keep;
        struct ControlledDialogCallbackState {
            ViewerApp* app;
            int action;
            bool actionPosted = false;
            const wchar_t* keepText = nullptr;
            const wchar_t* removeText = nullptr;
        } callbackState{this, controlledSplitDialogAction_, false,
            buttons[1].pszButtonText, buttons[0].pszButtonText};
        // Controlled tests operate the real native dialog, never replace its
        // returned choice or run export before the dialog has closed.
        if (ControlledGuiValidationMode() && controlledSplitDialogAction_ != 0) {
            controlledSplitDialogCreated_ = false;
            controlledSplitDialogLastResult_ = -1;
            config.dwFlags |= TDF_CALLBACK_TIMER;
            config.lpCallbackData = reinterpret_cast<LONG_PTR>(&callbackState);
            config.pfCallback = [](HWND dialog, UINT notification, WPARAM, LPARAM, LONG_PTR action)->HRESULT {
                auto* state = reinterpret_cast<ControlledDialogCallbackState*>(action);
                if (notification == TDN_CREATED) {
                    if (state && state->app) state->app->controlledSplitDialogCreated_ = true;
                } else if (notification == TDN_TIMER && state && state->app && !state->actionPosted) {
                    RECT keepRect{};
                    RECT removeRect{};
                    HWND keepButton = GetDlgItem(dialog, 2291);
                    HWND removeButton = GetDlgItem(dialog, 2292);
                    // Comctl32 can expose ID=0 Button windows while retaining
                    // logical IDs for TDM_CLICK_BUTTON. Resolve their visible
                    // geometry from this dialog's existing button captions.
                    if (!keepButton || !removeButton) {
                        struct ButtonLookup {
                            const wchar_t* keepText;
                            const wchar_t* removeText;
                            HWND keep = nullptr;
                            HWND remove = nullptr;
                        } lookup{state->keepText, state->removeText};
                        EnumChildWindows(dialog, [](HWND child, LPARAM data) -> BOOL {
                            auto* found = reinterpret_cast<ButtonLookup*>(data);
                            wchar_t className[64]{}, text[128]{};
                            GetClassNameW(child, className, static_cast<int>(std::size(className)));
                            if (wcscmp(className, L"Button") != 0) return TRUE;
                            GetWindowTextW(child, text, static_cast<int>(std::size(text)));
                            if (wcscmp(text, found->keepText) == 0) found->keep = child;
                            if (wcscmp(text, found->removeText) == 0) found->remove = child;
                            return TRUE;
                        }, reinterpret_cast<LPARAM>(&lookup));
                        if (!keepButton) keepButton = lookup.keep;
                        if (!removeButton) removeButton = lookup.remove;
                    }
                    const bool keepRectValid = keepButton && GetWindowRect(keepButton, &keepRect);
                    const bool removeRectValid = removeButton && GetWindowRect(removeButton, &removeRect);
                    if (keepRectValid && removeRectValid) {
                        state->app->controlledSplitDialogKeepButtonRight_ =
                            (keepRect.left + keepRect.right) > (removeRect.left + removeRect.right);
                    }
                    if (state->action == 1) {
                        const auto describe = [](const wchar_t* name, HWND button) {
                            std::wstring detail = std::wstring(name) + L"{present=" +
                                (button && IsWindow(button) ? L"1" : L"0") + L" id=" +
                                std::to_wstring(button ? GetDlgCtrlID(button) : -1) + L" visible=" +
                                (button && IsWindowVisible(button) ? L"1" : L"0");
                            wchar_t className[64]{};
                            wchar_t text[256]{};
                            if (button) {
                                GetClassNameW(button, className, static_cast<int>(std::size(className)));
                                GetWindowTextW(button, text, static_cast<int>(std::size(text)));
                            }
                            detail += L" class=" + std::wstring(className) + L" text=" + text;
                            RECT rect{};
                            if (button && GetWindowRect(button, &rect)) {
                                detail += L" rect=" + std::to_wstring(rect.left) + L"," +
                                    std::to_wstring(rect.top) + L"," + std::to_wstring(rect.right) + L"," +
                                    std::to_wstring(rect.bottom);
                            } else {
                                detail += L" rect=invalid";
                            }
                            return detail + L"}";
                        };
                        std::wstring layout = L"action=keep dialogVisible=" +
                            std::wstring(IsWindowVisible(dialog) ? L"1" : L"0") + L" " +
                            describe(L"keep2291", keepButton) + L" " + describe(L"remove2292", removeButton);
                        const auto enumerateButtons = [&](auto&& self, HWND parent) -> void {
                            for (HWND child = GetWindow(parent, GW_CHILD); child;
                                    child = GetWindow(child, GW_HWNDNEXT)) {
                                wchar_t className[64]{};
                                GetClassNameW(child, className, static_cast<int>(std::size(className)));
                                if (wcscmp(className, L"Button") == 0) {
                                    wchar_t text[256]{};
                                    GetWindowTextW(child, text, static_cast<int>(std::size(text)));
                                    RECT rect{};
                                    const bool rectValid = GetWindowRect(child, &rect) != FALSE;
                                    layout += L" childButton{id=" + std::to_wstring(GetDlgCtrlID(child)) +
                                        L" visible=" + std::wstring(IsWindowVisible(child) ? L"1" : L"0") +
                                        L" text=" + text + L" rect=" + (rectValid
                                            ? std::to_wstring(rect.left) + L"," + std::to_wstring(rect.top) + L"," +
                                                std::to_wstring(rect.right) + L"," + std::to_wstring(rect.bottom)
                                            : std::wstring(L"invalid")) + L"}";
                                }
                                self(self, child);
                            }
                        };
                        enumerateButtons(enumerateButtons, dialog);
                        state->app->controlledSplitDialogKeepButtonRight_ = keepRectValid && removeRectValid &&
                            (keepRect.left + keepRect.right) > (removeRect.left + removeRect.right);
                        layout += L" keepRectValid=" + std::wstring(keepRectValid ? L"1" : L"0") +
                            L" removeRectValid=" + (removeRectValid ? L"1" : L"0") +
                            L" keepRight=" + (state->app->controlledSplitDialogKeepButtonRight_ ? L"1" : L"0");
                        fasticc::AppendDiagnosticLog(L"SPLIT_DIALOG_LAYOUT", layout);
                    }
                    state->actionPosted = true;
                    if (state->action == 3) {
                        PostMessageW(dialog, WM_SYSCOMMAND, SC_CLOSE, 0);
                    } else if (state->action == 4) {
                        HWND focus = GetFocus();
                        if (!focus || (focus != dialog && !IsChild(dialog, focus)))
                            focus = keepButton;
                        if (focus) {
                            PostMessageW(focus, WM_KEYDOWN, VK_ESCAPE, 0x00010001);
                            PostMessageW(focus, WM_KEYUP, VK_ESCAPE, static_cast<LPARAM>(0xC0010001));
                        }
                    } else {
                        PostMessageW(dialog, TDM_CLICK_BUTTON,
                            state->action == 2 ? 2292u : 2291u, 0);
                    }
                }
                return S_OK;
            };
        }
        int pressed = IDCANCEL;
        const HRESULT dialogResult = TaskDialogIndirect(&config, &pressed, nullptr, nullptr);
        if (ControlledGuiValidationMode() && controlledSplitDialogAction_ != 0)
            controlledSplitDialogLastResult_ = FAILED(dialogResult) ? -1 : pressed;
        if (FAILED(dialogResult)) return SplitExportChoice::Cancel;
        if (pressed == keep) return SplitExportChoice::KeepSource;
        if (pressed == remove) return SplitExportChoice::RemoveSource;
        return SplitExportChoice::Cancel;
    }

    void ConfirmSplitExport() {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_ || !splitSourceImage_) return;
        const std::wstring sourcePath = CurrentSourcePath();
        if (sourcePath.empty()) {
            ShowCenteredMessageBox(hwnd_, L"剪贴板图片没有源目录。请先保存为文件，再使用切割图片。",
                L"切割图片", MB_OK | MB_ICONINFORMATION);
            return;
        }
        // The session geometry is the WYSIWYG authority. Automatic long-image
        // separator resolution belongs to detection/session construction; Confirm
        // must never reinterpret user-adjusted cuts into a different geometry.
        const auto previewRects = splitSession_.PreviewRects();
        const auto invalidRects = UnsafeSplitExportRectIndices(1);
        const auto exportRects = splitSession_.ExportRects(1);
        if (previewRects.empty() || !invalidRects.empty() || exportRects.size() != previewRects.size()) {
            std::wstring message = L"安全内缩 1px 后存在无效切片";
            if (!invalidRects.empty()) {
                message += L"：";
                for (std::size_t i = 0; i < invalidRects.size(); ++i) {
                    if (i != 0u) message += L"、";
                    const std::size_t number = invalidRects[i] + 1u;
                    if (number < 10u) message += L"0";
                    message += std::to_wstring(number);
                }
            }
            message += L"。请调整已标红的切片/切线后重试。";
            ShowCenteredMessageBox(hwnd_, message.c_str(), L"切割图片", MB_OK | MB_ICONWARNING);
            return;
        }
        const auto sourceGeneration = splitGeneration_.load();
        const auto sourceLoadGeneration = imageLoad_.CurrentGeneration();
        const auto sourceRevision = contentMutationRevision_;
        const auto choice = ChooseSplitExportSource(sourcePath);
        if (choice == SplitExportChoice::Cancel) return;
        // TaskDialog pumps messages. A choice cannot authorize a changed source,
        // different geometry, a new load, shutdown or another pending operation.
        if (shuttingDown_.load() || !IsSplitMode() || splitPreparing_ || splitExporting_ ||
            sourceGeneration != splitGeneration_.load() || sourceLoadGeneration != imageLoad_.CurrentGeneration() ||
            sourceRevision != contentMutationRevision_ || !SamePath(sourcePath, CurrentSourcePath())) return;
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动切片导出任务：界面结果通道不可用。");
            UpdateToolbarState();
            return;
        }
        const std::shared_ptr<DecodedImage> source = splitSourceImage_;
        const auto sourceIdentity = displayedSourceIdentity_.valid && SamePath(displayedSourceIdentityPath_, sourcePath)
            ? displayedSourceIdentity_ : FileIdentityRecord{};
        const auto loadGeneration = imageLoad_.CurrentGeneration();
        const auto contentRevision = contentMutationRevision_;
        const auto requestId = splitExportRequest_ = ++splitRequestSequence_;
        const std::uint64_t generation = ++splitGeneration_;
        splitExporting_ = true;
        BeginOverlayLease(fasticc::OverlayLeaseKind::SliceExport, generation, L"正在导出切片…");
        UpdateToolbarState();
        InvalidateImageViewport();
        ReapAuxiliaryThreads();
        try {
            auto pending = std::make_unique<SplitExportAsyncResult>();
            pending->sourcePath = sourcePath;
            pending->removeSourceAfterExport = choice == SplitExportChoice::RemoveSource;
            pending->sourceIdentity = sourceIdentity;
            pending->outputs.reserve(exportRects.size());
            pending->outputIdentities.reserve(exportRects.size());
            if (!folderBrowse_.HasExplicitInputSource() && !folderBrowse_.FolderScanPending() &&
                !folderBrowse_.InitialPathResolvePending() && currentIndex_ < files_.size() &&
                folderBrowse_.CompleteFolderProjectionPolicy() != fasticc::PathCasePolicy::Unknown) {
                try {
                    pending->folderProjection = std::make_shared<SplitFolderProjection>();
                    pending->folderProjection->scanGeneration = folderBrowse_.CurrentScanGeneration();
                    pending->folderProjection->files = files_;
                    if (pending->removeSourceAfterExport)
                        pending->folderProjection->files.erase(pending->folderProjection->files.begin() + currentIndex_);
                } catch (const std::bad_alloc&) {
                    pending->folderProjection.reset();
                }
            }
            auxiliaryThreads_.emplace_back([this, requestId, generation, loadGeneration, contentRevision,
                    sourcePath, source, exportRects,
                    result = std::move(pending)]() mutable {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                result->generation = generation;
                result->requestId = requestId;
                result->loadGeneration = loadGeneration;
                result->contentRevision = contentRevision;
                const auto cancelled = [this, generation]() {
                    return shuttingDown_.load() || generation != splitGeneration_.load();
                };
                const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                IWICImagingFactory* factory = nullptr;
                try {
                    result->result = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
                    if (SUCCEEDED(result->result) && factory && source && !cancelled()) {
                        const auto& pixels = source->srgbPixels.empty() ? source->displayPixels : source->srgbPixels;
                        const std::wstring extension = SplitOutputExtension(sourcePath);
                        const GUID container = SplitOutputContainer(extension);
                        result->result = S_OK;
                        for (std::size_t index = 0; index < exportRects.size() && !cancelled(); ++index) {
                            const auto& rect = exportRects[index];
                            const fasticc::SplitImageView exportView{
                                source->width, source->height, source->width * 4u, pixels.data()};
                            if (fasticc::IsSolidBlackOrWhiteSplitRect(exportView, rect)) {
                                ++result->skippedBlank;
                                continue;
                            }
                            auto slice = std::make_shared<DecodedImage>();
                            slice->width = static_cast<UINT>(rect.Width());
                            slice->height = static_cast<UINT>(rect.Height());
                            slice->sourceWidth = slice->width;
                            slice->sourceHeight = slice->height;
                            const std::uint64_t bytes = static_cast<std::uint64_t>(slice->width) * slice->height * 4ull;
                            if (bytes > SIZE_MAX) { result->result = E_OUTOFMEMORY; break; }
                            try { slice->srgbPixels.resize(static_cast<std::size_t>(bytes)); }
                            catch (...) { result->result = E_OUTOFMEMORY; break; }
                            for (UINT row = 0u; row < slice->height; ++row) {
                                const BYTE* sourceRow = pixels.data() +
                                    (static_cast<std::size_t>(rect.top) + row) * source->width * 4u +
                                    static_cast<std::size_t>(rect.left) * 4u;
                                BYTE* destinationRow = slice->srgbPixels.data() + static_cast<std::size_t>(row) * slice->width * 4u;
                                std::memcpy(destinationRow, sourceRow, static_cast<std::size_t>(slice->width) * 4u);
                            }
                            std::wstring outputPath = BuildSplitOutputPath(sourcePath, index, extension);
                            std::wstring publicationError;
                            FileIdentityRecord publishedIdentity{};
                            if (outputPath.empty() || !SaveImageToChosenPath(*slice,
                                    outputPath, container, {}, &publicationError, factory,
                                    nullptr, cancelled, nullptr, 100, false, 0u, {}, &publishedIdentity)) {
                                result->result = E_FAIL;
                                result->error = L"第 " + std::to_wstring(index + 1u) +
                                    L" 张切片未发布。" + (outputPath.empty()
                                        ? L"无法取得可用输出名称。" : publicationError);
                                break;
                            }
                            result->outputs.push_back(std::move(outputPath));
                            result->outputIdentities.push_back(publishedIdentity);
                            if (ControlledGuiValidationMode() && controlledSplitExportFailAfter_.load() >= 0 &&
                                result->outputs.size() >= static_cast<std::size_t>(controlledSplitExportFailAfter_.load())) {
                                result->result = E_FAIL;
                                result->error = L"受控测试：部分发布后失败。";
                                break;
                            }
                        }
                    }
                } catch (...) {
                    result->result = E_FAIL;
                    result->error = L"切片导出发生内部错误。";
                }
                if (SUCCEEDED(result->result) && result->folderProjection && !result->outputs.empty() && !cancelled()) {
                    try {
                        auto& projection = *result->folderProjection;
                        projection.files.insert(projection.files.end(), result->outputs.begin(), result->outputs.end());
                        fasticc::SortImagePathsNaturally(projection.files);
                        projection.sequenceCandidates = fasticc::IndexFolderSequenceCandidates(projection.files, cancelled);
                    } catch (...) {
                        // Optional browse preparation cannot change the export's disk result.
                        result->folderProjection.reset();
                    }
                }
                if (cancelled()) result->result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                SafeRelease(factory);
                if (SUCCEEDED(com)) CoUninitialize();
                const auto publication = splitExportMailbox_.PublishRetained(std::move(result), [this](std::uintptr_t id) {
                    return !(ControlledGuiValidationMode() && controlledSplitPostFailure_.load()) &&
                        PostMessageW(hwnd_, kMessageSplitExportReady, 0, static_cast<LPARAM>(id)) != FALSE;
                });
                if (publication.id == 0u) {
                    // Published slices remain user files even if transport allocation fails.
                    try {
                        fasticc::AppendDiagnosticLog(L"SPLIT_TERMINAL", L"mailbox-admission-failed published=" +
                            std::to_wstring(result ? result->outputs.size() : 0u));
                    } catch (...) {}
                    RecordSplitTerminal(splitExportTerminal_, requestId);
                }
            });
        } catch (...) {
            ++splitGeneration_;
            splitExporting_ = false;
            splitExportRequest_ = 0u;
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::SliceExport);
            ShowToast(L"无法启动切片导出任务", fasticc::UiToastKind::WarningOrError);
            UpdateToolbarState();
            if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
        }
    }

    fasticc::FileCommitRecycleResult RecycleSplitSource(const std::wstring& sourcePath,
        const FileIdentityRecord& sourceIdentity,
        const fasticc::FileCommitTransaction::RecoverableRecycleCallback& adapter) {
        fasticc::FileCommitRecycleResult failure;
        if (!adapter) {
            failure.errorCode = ERROR_NOT_SUPPORTED;
            failure.error = L"T05 BLOCKED：原生回收尚未验证，原图保留。";
            return failure;
        }
        if (!sourceIdentity.valid || !sourceIdentity.hasStableFileId ||
            !SameFileIdentity(sourceIdentity, QueryFileIdentity(sourcePath, false))) {
            failure.error = L"原图已变化或无法确认身份，已保留原图和切片。";
            return failure;
        }
        DeletedAssetUndoRecord undo;
        std::vector<std::pair<std::wstring, FileIdentityRecord>> afterBackup;
        if (!PrepareDeletedAssetUndoRecord({sourcePath}, sourcePath, true, undo, &sourceIdentity, &afterBackup) ||
            afterBackup.size() != 1u) {
            failure.error = L"无法建立原图撤销点，未执行回收。";
            return failure;
        }
        auto result = fasticc::FileCommitTransaction::RecycleSource(sourcePath, &afterBackup.front().second, adapter);
        if (result.recycled) {
            PushDeletedAssetUndoRecord(std::move(undo));
        } else {
            // Keep the checkpoint if the adapter's outcome cannot be recovered
            // to a known source/staging object. Never lose the last original.
            const auto restored = QueryFileIdentity(sourcePath, false);
            const auto recovery = result.recoveryPath.empty() ? FileIdentityRecord{} : QueryFileIdentity(result.recoveryPath, false);
            if (SameFileIdentityIgnoringChangeTime(sourceIdentity, restored) ||
                SameFileIdentityIgnoringChangeTime(sourceIdentity, recovery)) {
                DeleteDeletedAssetUndoRecord(undo);
            } else if (!undo.files.empty()) {
                result.error += L"\n原图撤销备份：" + undo.files.front().second;
            }
        }
        return result;
    }

    bool RemoveSplitSourceAndOpen(const SplitExportAsyncResult& exported) {
        // Extend the existing delete worker/mailbox/Undo owner with the explicit
        // completed split request. Never expand this source into RAW companions.
        const std::vector<std::pair<std::wstring, FileIdentityRecord>> members{
            {exported.sourcePath, exported.sourceIdentity}};
        return DeletePhotoAsset(exported.sourcePath, false, -1, CompareRole::Original,
            false, &exported.sourceIdentity, &members, &exported);
    }

    bool ApplySplitFolderMutation(
        const std::wstring& source,
        const std::vector<std::pair<std::wstring, FileIdentityRecord>>& outputs,
        SplitFolderProjection* projection, bool sourceRemoved) {
        const auto casePolicy = folderBrowse_.CompleteFolderProjectionPolicy();
        if (!projection || projection->scanGeneration != folderBrowse_.CurrentScanGeneration() ||
            casePolicy == fasticc::PathCasePolicy::Unknown || folderBrowse_.HasExplicitInputSource() ||
            folderBrowse_.InitialPathResolvePending() || workspaceMode_ != WorkspaceMode::Normal ||
            folderBrowse_.FolderScanPending() || currentIndex_ >= files_.size() || outputs.empty()) return false;
        const auto sourceKey = LogicalCacheKey(source);
        if (sourceKey.empty() || LogicalCacheKey(files_[currentIndex_]) != sourceKey) return false;
        const std::wstring& target = sourceRemoved ? outputs.front().first : source;
        const auto targetPosition = std::find(projection->files.begin(), projection->files.end(), target);
        if (targetPosition == projection->files.end()) return false;
        const auto targetIndex = static_cast<std::size_t>(targetPosition - projection->files.begin());
        const auto directory = std::filesystem::path(source).parent_path();
        const auto directoryKey = LogicalCacheKey(directory.wstring());
        const auto stemKey = [&](const std::wstring& path) {
            const std::filesystem::path value(path);
            return LogicalCacheKey((value.parent_path() / value.stem()).wstring());
        };
        std::unordered_set<LogicalPathKey> affectedStems;
        if (sourceRemoved) affectedStems.insert(stemKey(source));
        std::vector<std::wstring> outputPaths;
        outputPaths.reserve(outputs.size());
        for (const auto& [path, identity] : outputs) {
            const auto key = LogicalCacheKey(path);
            if (key.empty() || !identity.valid ||
                (!identity.logicalPathKey.empty() && identity.logicalPathKey != key) ||
                LogicalCacheKey(std::filesystem::path(path).parent_path().wstring()) != directoryKey ||
                folderBrowse_.FindNavigationIndex(key)) return false;
            affectedStems.insert(stemKey(path));
            outputPaths.push_back(path);
        }
        // Only unchanged companion relationships can be carried forward. The
        // full scan remains the authority when a changed stem can affect RAW.
        if (std::any_of(files_.begin(), files_.end(), [&](const std::wstring& path) {
                return IsRawExtension(path) && affectedStems.count(stemKey(path)) != 0u;
            })) return false;

        if (sourceRemoved) {
            photoAssets_.erase(std::remove_if(photoAssets_.begin(), photoAssets_.end(),
                [&](const fasticc::PhotoAsset& asset) { return asset.displayKey == sourceKey; }), photoAssets_.end());
            folderBrowse_.EraseFolderFingerprint(sourceKey);
        }
        InvalidateCachedPaths(outputPaths);
        for (const auto& [path, identity] : outputs)
            UpsertPublishedBrowsePath(path, identity, casePolicy, true);
        files_ = std::move(projection->files);
        RebuildNavigationIndex();
        currentIndex_ = targetIndex;
        if (settings_.rawJpegGroupBrowse)
            folderBrowse_.RebuildRawJpegGroupProjection(files_, casePolicy, true, false, false);
        sequenceSession_.SetCandidateFlags(std::move(projection->sequenceCandidates), files_.size());
        InvalidateNormalThumbnailBrowserCandidateCache();
        PruneThumbnailInputSelection();

        QueueVerifiedBrowseReconcile(target, casePolicy);
        if (sourceRemoved) {
            ResetEditSession();
            ClearDirectCompareRecall();
            currentRawAliasPath_.clear();
            sequenceSession_.ClearFrameCatalog();
            ResetEmbeddedAnimationSequenceState();
            LoadCurrent();
        } else {
            QueueAdjacentPrefetch();
        }
        RefreshSequenceAvailability();
        UpdateTitle();
        UpdateToolbarState();
        return true;
    }

    void OpenLastSplitOutput() {
        if (lastSplitOutputPath_.empty()) return;
        const auto path = lastSplitOutputPath_;
        if (lastSplitOutputIdentity_.valid && workspaceMode_ == WorkspaceMode::Normal &&
            !dirty_ && !folderBrowse_.HasExplicitInputSource() &&
            folderBrowse_.CompleteFolderProjectionPolicy() != fasticc::PathCasePolicy::Unknown &&
            CanReplaceCurrentSource() && CurrentOperationGate().CanNavigate().allowed) {
            const auto key = LogicalCacheKey(path);
            const auto index = folderBrowse_.FindNavigationIndex(key);
            if (index && *index < files_.size() && LogicalCacheKey(files_[*index]) == key &&
                SameFileIdentity(lastSplitOutputIdentity_, QueryFileIdentity(path, fasticc::FileIdentityQuerySite::Ui))) {
                RetireInitialPathForBrowseHandoff();
                NavigateTo(*index, true);
                return;
            }
        }
        OpenPath(path);
    }

    void HandleSplitExportReady(SplitExportAsyncResult* rawResult) {
        std::unique_ptr<SplitExportAsyncResult> result(rawResult);
        if (!result || result->requestId == 0u) return;
        if (result->requestId != splitExportRequest_) {
            fasticc::AppendDiagnosticLog(L"SPLIT_TERMINAL", L"stale-output-preserved count=" + std::to_wstring(result->outputs.size()));
            return;
        }
        splitExportRequest_ = 0u;
        splitExporting_ = false;
        CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::SliceExport, result->generation);
        if (shuttingDown_.load() || !IsSplitMode() || result->generation != splitGeneration_.load() ||
            result->loadGeneration != imageLoad_.CurrentGeneration() || result->contentRevision != contentMutationRevision_ ||
            !SamePath(result->sourcePath, CurrentSourcePath())) return;
        if (ControlledGuiValidationMode() && controlledSplitCaptureResult_) {
            controlledSplitOutputs_ = result->outputs;
            controlledSplitSkippedBlank_ = result->skippedBlank;
            controlledSplitExportResult_ = result->result;
            UpdateToolbarState();
            return;
        }
        if (FAILED(result->result)) {
            const std::wstring message = (result->error.empty() ? L"切片导出未完成。" : result->error) +
                L"\n已完整发布 " + std::to_wstring(result->outputs.size()) +
                L" 张切片，已保留这些文件和原图。" +
                (result->outputs.empty() ? std::wstring{} : L"\n输出目录：" +
                    std::filesystem::path(result->outputs.front()).parent_path().wstring());
            ShowCenteredMessageBox(hwnd_, message.c_str(), L"切割图片", MB_OK | MB_ICONWARNING);
            UpdateToolbarState();
            InvalidateImageViewport();
            return;
        }
        if (result->outputs.empty()) {
            lastSplitOutputPath_.clear();
            lastSplitOutputIdentity_ = {};
            ShowToast(result->skippedBlank != 0u
                    ? L"全部切片均为纯白或纯黑，已自动跳过；原图已保留。"
                    : L"切片导出未生成输出文件，原图已保留。",
                fasticc::UiToastKind::WarningOrError);
            UpdateToolbarState();
            InvalidateImageViewport();
            return;
        }
        const std::size_t count = result->outputs.size();
        const std::wstring sourcePath = result->sourcePath;
        const std::wstring outputFolder = std::filesystem::path(sourcePath).parent_path().wstring();
        const std::wstring firstOutput = result->outputs.empty() ? std::wstring{} : result->outputs.front();
        if (shuttingDown_.load() || !IsSplitMode() || result->generation != splitGeneration_.load() ||
            result->loadGeneration != imageLoad_.CurrentGeneration() || result->contentRevision != contentMutationRevision_ ||
            !SamePath(sourcePath, CurrentSourcePath())) return;
        lastSplitOutputPath_ = firstOutput;
        lastSplitOutputIdentity_ = result->outputIdentities.empty()
            ? FileIdentityRecord{} : result->outputIdentities.front();
        CancelSplitMode();

        if (result->removeSourceAfterExport) {
            if (!RemoveSplitSourceAndOpen(*result))
                ShowToast(L"切片已保存，未移除原图；原图已保留", fasticc::UiToastKind::WarningOrError);
            return;
        }

        // The pre-export Keep choice retains this source view. Report once and
        // expose the first output through the existing context-menu command.
        if (result->outputIdentities.size() == count) {
            std::vector<std::pair<std::wstring, FileIdentityRecord>> versions;
            versions.reserve(count);
            for (std::size_t index = 0; index < count; ++index)
                versions.emplace_back(result->outputs[index], result->outputIdentities[index]);
            ApplySplitFolderMutation(sourcePath, versions, result->folderProjection.get(), false);
        }
        std::wstring message = L"切片已保存到原文件夹：" + outputFolder +
            L"（共 " + std::to_wstring(count) + L" 张，跳过 " +
            std::to_wstring(result->skippedBlank) + L" 张；原图已保留）";
        if (!firstOutput.empty()) {
            message += L"\n首张切片：" + std::filesystem::path(firstOutput).filename().wstring() +
                L"；右键菜单可打开首张切片";
        }
        ShowToast(message, fasticc::UiToastKind::ActionSuccess);
    }
