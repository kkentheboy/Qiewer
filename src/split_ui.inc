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
        return IsPointInsideRect(DestinationRect(), static_cast<float>(x), static_cast<float>(y));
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
            splitHoverBoundary_.reset();
            splitCandidateVisible_ = false;
            if (splitInteractionState_ == SplitInteractionState::HoverCandidate ||
                splitInteractionState_ == SplitInteractionState::HoverBoundary) {
                splitInteractionState_ = SplitInteractionState::Idle;
            }
        }
        InvalidateMouseDrivenViewport();
    }

    bool HandleSplitLeftButtonDown(int x, int y) {
        if (!IsSplitMode()) return false;
        if (splitPreparing_ || splitExporting_ || !splitSourceImage_) return true;
        const auto hit = HitTestSplitBoundary(x, y);
        if (hit) {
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
            SetCapture(hwnd_);
            return true;
        }
        if (!SplitPointInsideImage(x, y)) return true;
        splitPendingDown_ = POINT{x, y};
        splitLastMouse_ = splitPendingDown_;
        const auto point = SplitScreenToSource(static_cast<float>(x), static_cast<float>(y));
        splitCandidateOrientation_ = ResolveSplitCandidateOrientation(x, y);
        splitCandidateAnchor_ = splitCandidateOrientation_ == fasticc::SplitOrientation::Horizontal
            ? static_cast<int>(std::lround(point.y)) : static_cast<int>(std::lround(point.x));
        splitInteractionState_ = SplitInteractionState::PendingClick;
        SetCapture(hwnd_);
        return true;
    }

    bool HandleSplitMouseMove(int x, int y) {
        if (!IsSplitMode()) return false;
        if (splitPreparing_ || splitExporting_ || !splitSourceImage_) return true;
        if (splitInteractionState_ == SplitInteractionState::DraggingBoundary && splitDragBoundaryIndex_) {
            splitLastMouse_ = POINT{x, y};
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
            splitSession_.CommitDraggedBoundary(
                *splitDragBoundaryIndex_, splitDragBefore_, splitDragPreview_);
            splitDragBoundaryIndex_.reset();
            splitInteractionState_ = SplitInteractionState::Idle;
            if (GetCapture() == hwnd_) ReleaseCapture();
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
                splitSession_.AddBoundary(fasticc::SplitBoundary{
                    orientation, fasticc::SplitBoundaryType::DirectCut, coordinate, coordinate});
                SyncSplitControlsAfterSessionChange();
            }
            splitInteractionState_ = SplitInteractionState::Idle;
            if (GetCapture() == hwnd_) ReleaseCapture();
            UpdateSplitHover(x, y);
            return true;
        }
        if (splitInteractionState_ == SplitInteractionState::Panning) {
            splitInteractionState_ = SplitInteractionState::Idle;
            if (GetCapture() == hwnd_) ReleaseCapture();
            SetCursor(LoadCursorW(nullptr, IDC_ARROW));
            UpdateSplitHover(x, y);
            return true;
        }
        return true;
    }

    bool HandleSplitDoubleClick(int x, int y) {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_) return IsSplitMode();
        const auto hit = HitTestSplitBoundary(x, y);
        if (hit && splitSession_.DeleteBoundary(*hit)) {
            splitHoverBoundary_.reset();
            SyncSplitControlsAfterSessionChange();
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
        const auto hit = HitTestSplitBoundary(clientPoint.x, clientPoint.y);
        if (!hit) return;

        HMENU menu = CreatePopupMenu();
        if (!menu) return;
        constexpr UINT kDeleteSplitBoundary = 1u;
        AppendMenuW(menu, MF_STRING, kDeleteSplitBoundary, L"删除切线");
        SetForegroundWindow(hwnd_);
        const UINT command = TrackPopupMenu(
            menu, TPM_RETURNCMD | TPM_RIGHTBUTTON | TPM_NONOTIFY,
            screenPoint.x, screenPoint.y, 0, hwnd_, nullptr);
        DestroyMenu(menu);
        if (command == kDeleteSplitBoundary && splitSession_.DeleteBoundary(*hit)) {
            splitHoverBoundary_.reset();
            splitControlEditPending_ = false;
            SyncSplitControlsAfterSessionChange(true);
        }
    }

    void HandleSplitCaptureChanged() {
        if (!IsSplitMode()) return;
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
        ID2D1SolidColorBrush* candidate = GetCachedSolidColorBrush(D2D1::ColorF(0.20f, 0.72f, 1.0f, 0.58f));
        ID2D1SolidColorBrush* numberBg = GetCachedSolidColorBrush(D2D1::ColorF(0.0f, 0.0f, 0.0f, 0.42f));
        ID2D1SolidColorBrush* numberText = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.90f));
        ID2D1SolidColorBrush* invalidRectBrush = GetCachedSolidColorBrush(D2D1::ColorF(0.92f, 0.08f, 0.08f, 0.94f));
        ID2D1SolidColorBrush* invalidRectFill = GetCachedSolidColorBrush(D2D1::ColorF(0.92f, 0.08f, 0.08f, 0.16f));
        ID2D1SolidColorBrush* lensBg = GetCachedSolidColorBrush(D2D1::ColorF(1.0f, 1.0f, 1.0f, 0.92f));
        ID2D1SolidColorBrush* lensBorder = GetCachedSolidColorBrush(D2D1::ColorF(0.12f, 0.12f, 0.12f, 0.72f));

        const auto& boundaries = splitSession_.Boundaries();
        for (std::size_t index = 0; index < boundaries.size(); ++index) {
            if (splitInteractionState_ == SplitInteractionState::DraggingBoundary &&
                splitDragBoundaryIndex_ && *splitDragBoundaryIndex_ == index) continue;
            const bool highlighted = splitHoverBoundary_ && *splitHoverBoundary_ == index;
            DrawSplitBoundary(boundaries[index], destination, highlighted && hover ? hover : line, band,
                highlighted ? UiF(2.2f) : UiF(1.5f));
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

        if (SplitPointInsideImage(splitLastMouse_.x, splitLastMouse_.y) &&
            splitInteractionState_ != SplitInteractionState::Panning) {
            ID2D1SolidColorBrush* pointerFill = GetCachedSolidColorBrush(D2D1::ColorF(0.98f, 0.96f, 0.92f, 0.96f));
            ID2D1SolidColorBrush* pointerStroke = GetCachedSolidColorBrush(D2D1::ColorF(0.55f, 0.30f, 0.12f, 1.0f));
            const D2D1_ELLIPSE pointer = D2D1::Ellipse(
                D2D1::Point2F(static_cast<float>(splitLastMouse_.x), static_cast<float>(splitLastMouse_.y)),
                UiF(5.0f), UiF(5.0f));
            if (pointerFill) renderTarget_->FillEllipse(pointer, pointerFill);
            if (pointerStroke) renderTarget_->DrawEllipse(pointer, pointerStroke, UiF(1.5f));
            SafeRelease(pointerStroke);
            SafeRelease(pointerFill);
        }

        const auto rects = splitSession_.PreviewRects();
        const auto invalidRectIndices = UnsafeSplitExportRectIndices(1);
        if (timelineTextFormat_ && numberBg && numberText) {
            timelineTextFormat_->SetTextAlignment(DWRITE_TEXT_ALIGNMENT_CENTER);
            timelineTextFormat_->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_CENTER);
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
                if (bottomRight.x - topLeft.x < UiF(28.0f) || bottomRight.y - topLeft.y < UiF(24.0f)) continue;
                const D2D1_RECT_F badge = D2D1::RectF(topLeft.x + UiF(6.0f), topLeft.y + UiF(6.0f),
                    topLeft.x + UiF(42.0f), topLeft.y + UiF(30.0f));
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(badge, UiF(5.0f), UiF(5.0f)),
                    invalid && invalidRectBrush ? invalidRectBrush : numberBg);
                const std::wstring label = std::wstring(index + 1u < 10u ? L"0" : L"") + std::to_wstring(index + 1u);
                renderTarget_->DrawTextW(label.c_str(), static_cast<UINT32>(label.size()), timelineTextFormat_, badge, numberText);
            }
        }

        if (splitLensBitmap_) {
            RECT viewport = ImageViewportRect();
            const float lensWidth = std::clamp(
                static_cast<float>(viewport.right - viewport.left) * 0.28f, UiF(260.0f), UiF(420.0f));
            const D2D1_SIZE_F bitmapSize = splitLensBitmap_->GetSize();
            const float aspect = bitmapSize.width > 0.0f ? bitmapSize.height / bitmapSize.width : 0.66f;
            const float lensHeight = lensWidth * aspect;
            const D2D1_RECT_F card = D2D1::RectF(
                static_cast<float>(viewport.right) - lensWidth - UiF(14.0f),
                static_cast<float>(viewport.top) + UiF(14.0f),
                static_cast<float>(viewport.right) - UiF(14.0f),
                static_cast<float>(viewport.top) + UiF(14.0f) + lensHeight);
            if (lensBg) renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(card, UiF(8.0f), UiF(8.0f)), lensBg);
            const D2D1_RECT_F imageRect = D2D1::RectF(card.left + UiF(4.0f), card.top + UiF(4.0f), card.right - UiF(4.0f), card.bottom - UiF(4.0f));
            renderTarget_->DrawBitmap(splitLensBitmap_, imageRect, 1.0f, D2D1_BITMAP_INTERPOLATION_MODE_NEAREST_NEIGHBOR);
            if (lensBorder) renderTarget_->DrawRoundedRectangle(D2D1::RoundedRect(card, UiF(8.0f), UiF(8.0f)), lensBorder, UiF(1.0f));
            if (hover) {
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
        if (!*buffer) return std::nullopt;
        wchar_t* end = nullptr;
        const long value = wcstol(buffer, &end, 10);
        if (!end || *end != L'\0' || value < 1 || value > 8) return std::nullopt;
        return static_cast<int>(value);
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
            return splitSession_.Detection().kind == fasticc::SplitLayoutKind::Grid;
        }
        const auto rows = ReadSplitDimension(splitRowsEdit_);
        const auto cols = ReadSplitDimension(splitColsEdit_);
        if (!rows || !cols) return false;
        return splitSession_.Detection().kind != fasticc::SplitLayoutKind::Grid ||
            *rows != splitSession_.Detection().rows || *cols != splitSession_.Detection().cols;
    }

    void SyncSplitControlsAfterSessionChange(bool force = false) {
        if (!IsSplitMode()) return;
        splitUpdatingControls_ = true;
        const auto& detection = splitSession_.Detection();
        if (force || !splitControlEditPending_) {
            if (detection.kind == fasticc::SplitLayoutKind::Grid) {
                SetControlTextIfChanged(splitRowsEdit_, std::to_wstring(detection.rows));
                SetControlTextIfChanged(splitColsEdit_, std::to_wstring(detection.cols));
            } else {
                SetControlTextIfChanged(splitRowsEdit_, L"");
                SetControlTextIfChanged(splitColsEdit_, L"");
            }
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

    void EnsureSplitControls() {
        if (splitConfirmButton_) return;
        splitLongButton_ = CreateOwnerButton(L"长图", kButtonSplitLong, 48);
        splitWideButton_ = CreateOwnerButton(L"横图", kButtonSplitWide, 48);
        splitGridButton_ = CreateOwnerButton(L"宫格", kButtonSplitGrid, 48);
        splitUndoButton_ = CreateOwnerButton(L"撤销", kButtonSplitUndo, 50);
        splitRedetectButton_ = CreateOwnerButton(L"重新识别", kButtonSplitRedetect, 76);
        splitCancelButton_ = CreateOwnerButton(L"取消", kButtonSplitCancel, 50);
        splitConfirmButton_ = CreateOwnerButton(L"确认切割", kButtonSplitConfirm, 78);
        splitRowsEdit_ = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_TABSTOP | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
            0, 0, Ui(42), Ui(22), hwnd_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditSplitRows)), instance_, nullptr);
        splitColsEdit_ = CreateWindowExW(0, L"EDIT", L"",
            WS_CHILD | WS_TABSTOP | ES_NUMBER | ES_CENTER | ES_AUTOHSCROLL,
            0, 0, Ui(42), Ui(22), hwnd_, reinterpret_cast<HMENU>(static_cast<UINT_PTR>(kEditSplitCols)), instance_, nullptr);
        splitMultiplyLabel_ = CreateWindowExW(0, L"STATIC", L"×", WS_CHILD | SS_CENTER | SS_CENTERIMAGE,
            0, 0, Ui(18), Ui(24), hwnd_, nullptr, instance_, nullptr);
        splitModeLabel_ = CreateWindowExW(0, L"STATIC", L"长图", WS_CHILD | SS_LEFT | SS_CENTERIMAGE,
            0, 0, Ui(42), Ui(24), hwnd_, nullptr, instance_, nullptr);
        if (splitRowsEdit_) {
            SendMessageW(splitRowsEdit_, EM_SETLIMITTEXT, 1, 0);
            SendMessageW(splitRowsEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"行"));
            fasticc::MakeEditControlVerticallyCentered(splitRowsEdit_);
        }
        if (splitColsEdit_) {
            SendMessageW(splitColsEdit_, EM_SETLIMITTEXT, 1, 0);
            SendMessageW(splitColsEdit_, EM_SETCUEBANNER, TRUE, reinterpret_cast<LPARAM>(L"列"));
            fasticc::MakeEditControlVerticallyCentered(splitColsEdit_);
        }
        ApplyToolbarFonts();
        AddToolbarTooltip(splitLongButton_, L"切换为长图模式并重新识别横向切线");
        AddToolbarTooltip(splitWideButton_, L"切换为横图模式并重新识别竖向切线");
        AddToolbarTooltip(splitGridButton_, L"切换为宫格模式；切线按 2 × 2 手动等分，可修改行列");
        AddToolbarTooltip(splitRowsEdit_, L"宫格行数，支持 1～8；长图和横图模式保持为空");
        AddToolbarTooltip(splitColsEdit_, L"宫格列数，支持 1～8；长图和横图模式保持为空");
        AddToolbarTooltip(splitRedetectButton_, L"按照填写的行 × 列重新生成手动等分切线");
        AddToolbarTooltip(splitUndoButton_, L"撤销上一次切线新增、删除、移动或重新识别（Ctrl+Z）");
        AddToolbarTooltip(splitCancelButton_, L"取消切割拼图并返回浏览（Esc）");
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

    void QueueSplitDetection(int forcedRows = 0, int forcedCols = 0,
        bool forceLong = false, bool forceWide = false, bool redetect = false) {
        if (!IsSplitMode()) return;
        const std::uint64_t generation = ++splitGeneration_;
        const std::uint64_t loadGeneration = imageLoad_.CurrentGeneration();
        const std::wstring path = CurrentSourcePath();
        const std::shared_ptr<DecodedImage> current = splitSourceImage_
            ? splitSourceImage_ : currentImage_;
        const bool needFullDecode = !redetect && current && !path.empty() &&
            (current->displayProxy || current->fromRawPreview || current->fromPsdPreview);
        splitPreparing_ = true;
        loadStatusOverlayText_ = L"正在识别切割结构…";
        UpdateToolbarState();
        InvalidateImageViewport();
        ReapAuxiliaryThreads();
        try {
            auto pending = std::make_unique<SplitAsyncResult>();
            auxiliaryThreads_.emplace_back([this, generation, loadGeneration, path, current,
                    needFullDecode, forcedRows, forcedCols, forceLong, forceWide, redetect,
                    result = std::move(pending)]() mutable {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                result->generation = generation;
                result->loadGeneration = loadGeneration;
                result->path = path;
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
                            result->error = L"当前格式只能提供预览分辨率，无法进入精确切割拼图。";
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
                if (!cancelled() && PostMessageW(hwnd_, kMessageSplitReady, 0, reinterpret_cast<LPARAM>(result.get()))) result.release();
            });
        } catch (...) {
            ++splitGeneration_;
            splitPreparing_ = false;
            loadStatusOverlayText_.clear();
            ShowToast(L"无法启动切割识别任务");
        }
    }

    void EnterSplitMode() {
        if (workspaceMode_ != WorkspaceMode::Normal) return;
        std::wstring reason;
        if (!OperationAvailable(kOperationSplit, &reason)) {
            if (!reason.empty()) ShowToast(reason);
            return;
        }
        EnsureSplitControls();
        ExitColorSamplerForExclusiveWorkspace();
        SetWorkspaceMode(WorkspaceMode::Split);
        splitSourceImage_.reset();
        splitSession_.Reset({});
        splitInteractionState_ = SplitInteractionState::Idle;
        splitHoverBoundary_.reset();
        splitDragBoundaryIndex_.reset();
        splitCandidateVisible_ = false;
        splitCandidateOrientationInitialized_ = false;
        splitControlEditPending_ = false;
        SafeRelease(splitLensBitmap_);
        LayoutToolbarButtons();
        QueueSplitDetection();
    }

    void HandleSplitReady(SplitAsyncResult* rawResult) {
        std::unique_ptr<SplitAsyncResult> result(rawResult);
        if (!result || !IsSplitMode() || result->generation != splitGeneration_.load() ||
            result->loadGeneration != imageLoad_.CurrentGeneration() || !SamePath(result->path, CurrentSourcePath())) return;
        splitPreparing_ = false;
        loadStatusOverlayText_.clear();
        if (FAILED(result->result) || !result->image) {
            const std::wstring message = result->error.empty() ? L"无法识别当前图片的切割结构。" : result->error;
            ShowCenteredMessageBox(hwnd_, message.c_str(), L"切割拼图", MB_OK | MB_ICONWARNING);
            CancelSplitMode();
            return;
        }
        splitSourceImage_ = std::move(result->image);
        if (result->redetect) splitSession_.ReplaceDetection(result->detection, true);
        else splitSession_.Reset(result->detection);
        splitControlEditPending_ = false;
        SyncSplitControlsAfterSessionChange(true);
        const auto& detection = splitSession_.Detection();
        const std::wstring detectedLabel = detection.kind == fasticc::SplitLayoutKind::Grid
            ? std::to_wstring(detection.rows) + L" × " + std::to_wstring(detection.cols) + L" 宫格"
            : (detection.kind == fasticc::SplitLayoutKind::WideImage ? L"横图" : L"长图");
        ActivateModeGuidance();
        LayoutToolbarButtons();
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void CancelSplitMode() {
        if (!IsSplitMode()) return;
        ++splitGeneration_;
        splitPreparing_ = false;
        splitExporting_ = false;
        loadStatusOverlayText_.clear();
        if (GetCapture() == hwnd_) ReleaseCapture();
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
        if (!IsSplitMode() || splitPreparing_ || splitExporting_ || !splitSourceImage_ || !SplitRedetectNeeded()) return;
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
        wchar_t rowsText[16]{};
        wchar_t colsText[16]{};
        GetWindowTextW(splitRowsEdit_, rowsText, static_cast<int>(std::size(rowsText)));
        GetWindowTextW(splitColsEdit_, colsText, static_cast<int>(std::size(colsText)));
        if (rowsText[0] == L'\0' && colsText[0] == L'\0') {
            splitControlEditPending_ = false;
            const auto mode = splitSession_.Detection().kind;
            QueueSplitDetection(0, 0,
                mode == fasticc::SplitLayoutKind::LongImage,
                mode == fasticc::SplitLayoutKind::WideImage,
                true);
            return;
        }
        const auto rows = ReadSplitDimension(splitRowsEdit_);
        const auto cols = ReadSplitDimension(splitColsEdit_);
        if (!rows || !cols) {
            ShowToast(L"行和列需要同时填写 1～8 的数字");
            return;
        }
        splitControlEditPending_ = false;
        QueueSplitDetection(*rows, *cols, false, false, true);
    }

    void UndoSplitEdit() {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_) return;
        if (splitSession_.Undo()) {
            splitControlEditPending_ = false;
            splitHoverBoundary_.reset();
            SyncSplitControlsAfterSessionChange(true);
        }
    }

    void DeleteHoveredSplitBoundary() {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_ || !splitHoverBoundary_) return;
        if (splitSession_.DeleteBoundary(*splitHoverBoundary_)) {
            splitHoverBoundary_.reset();
            splitControlEditPending_ = false;
            SyncSplitControlsAfterSessionChange(true);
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
        std::error_code existsError;
        for (unsigned int suffix = 2u; std::filesystem::exists(candidate, existsError) && !existsError && suffix < 10000u; ++suffix) {
            candidate = source.parent_path() / (base + L"_" + std::to_wstring(suffix) + extension);
        }
        return candidate.wstring();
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

    void ConfirmSplitExport() {
        if (!IsSplitMode() || splitPreparing_ || splitExporting_ || !splitSourceImage_) return;
        const std::wstring sourcePath = CurrentSourcePath();
        if (sourcePath.empty()) {
            ShowCenteredMessageBox(hwnd_, L"剪贴板图片没有源目录。请先保存为文件，再使用切割拼图。",
                L"切割拼图", MB_OK | MB_ICONINFORMATION);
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
            ShowCenteredMessageBox(hwnd_, message.c_str(), L"切割拼图", MB_OK | MB_ICONWARNING);
            return;
        }
        const std::shared_ptr<DecodedImage> source = splitSourceImage_;
        const std::uint64_t generation = ++splitGeneration_;
        splitExporting_ = true;
        loadStatusOverlayText_ = L"正在导出切片…";
        UpdateToolbarState();
        InvalidateImageViewport();
        ReapAuxiliaryThreads();
        try {
            auto pending = std::make_unique<SplitExportAsyncResult>();
            auxiliaryThreads_.emplace_back([this, generation, sourcePath, source, exportRects,
                    result = std::move(pending)]() mutable {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                result->generation = generation;
                result->sourcePath = sourcePath;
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
                            const std::wstring outputPath = BuildSplitOutputPath(sourcePath, index, extension);
                            const HRESULT encode = EncodeImageToFile(outputPath, container, *slice, 100, {}, factory, false, 0u);
                            if (FAILED(encode)) {
                                DeleteFileW(outputPath.c_str());
                                result->result = encode;
                                result->error = L"第 " + std::to_wstring(index + 1u) + L" 张切片写入失败。";
                                break;
                            }
                            result->outputs.push_back(outputPath);
                        }
                    }
                } catch (...) {
                    result->result = E_FAIL;
                    result->error = L"切片导出发生内部错误。";
                }
                if (cancelled()) result->result = HRESULT_FROM_WIN32(ERROR_CANCELLED);
                SafeRelease(factory);
                if (SUCCEEDED(com)) CoUninitialize();
                if (!cancelled() && PostMessageW(hwnd_, kMessageSplitExportReady, 0, reinterpret_cast<LPARAM>(result.get()))) result.release();
            });
        } catch (...) {
            ++splitGeneration_;
            splitExporting_ = false;
            loadStatusOverlayText_.clear();
            ShowToast(L"无法启动切片导出任务");
        }
    }

    void HandleSplitExportReady(SplitExportAsyncResult* rawResult) {
        std::unique_ptr<SplitExportAsyncResult> result(rawResult);
        if (!result || !IsSplitMode() || result->generation != splitGeneration_.load() ||
            !SamePath(result->sourcePath, CurrentSourcePath())) return;
        splitExporting_ = false;
        loadStatusOverlayText_.clear();
        if (FAILED(result->result)) {
            const std::wstring message = result->error.empty() ? L"切片导出失败。" : result->error;
            ShowCenteredMessageBox(hwnd_, message.c_str(), L"切割拼图", MB_OK | MB_ICONWARNING);
            UpdateToolbarState();
            InvalidateImageViewport();
            return;
        }
        const std::size_t count = result->outputs.size();
        const std::wstring sourcePath = result->sourcePath;
        const std::wstring outputFolder = std::filesystem::path(sourcePath).parent_path().wstring();
        const std::wstring firstOutput = result->outputs.empty() ? std::wstring{} : result->outputs.front();
        constexpr int kSplitDeleteAndJump = 2281;
        constexpr int kSplitKeepSource = 2282;
        int action = kSplitKeepSource;
        if (!firstOutput.empty()) {
            const TASKDIALOG_BUTTON buttons[] = {
                {kSplitDeleteAndJump, L"删除并跳转"},
                {kSplitKeepSource, L"保留"}
            };
            const std::wstring content = L"已生成 " + std::to_wstring(count) +
                L" 张切片。删除原图后将打开第一张切片；选择“保留”则停留在当前图片。";
            TASKDIALOGCONFIG config{};
            config.cbSize = sizeof(config);
            config.hwndParent = hwnd_;
            config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
            config.pszWindowTitle = L"切割拼图";
            config.pszMainInstruction = L"切图完成";
            config.pszContent = content.c_str();
            config.cButtons = static_cast<UINT>(std::size(buttons));
            config.pButtons = buttons;
            config.nDefaultButton = kSplitKeepSource;
            if (FAILED(TaskDialogIndirect(&config, &action, nullptr, nullptr))) {
                action = kSplitKeepSource;
            }
        }
        CancelSplitMode();
        if (action == kSplitDeleteAndJump && !firstOutput.empty()) {
            const bool recycled = MovePathToRecycleBin(sourcePath);
            if (!recycled) {
                ShowCenteredMessageBox(hwnd_,
                    L"切割结果已保存，但源文件未能移入回收站。已保留当前图片，不自动跳转。",
                    L"切割拼图", MB_OK | MB_ICONWARNING);
                ShowToast(L"切割结果已保存到原文件夹：" + outputFolder +
                    L"（共 " + std::to_wstring(count) + L" 张）", 6000u);
                return;
            }
            InvalidateCachedPath(sourcePath);
            OpenPath(firstOutput);
            return;
        }
        ShowToast(L"切割结果已保存到原文件夹：" + outputFolder +
            L"（共 " + std::to_wstring(count) + L" 张）", 6000u);
    }
