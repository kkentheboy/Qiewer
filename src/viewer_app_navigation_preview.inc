
    void InvalidateFastBrowseFeedbackSession() {
        fastBrowseFeedbackSessionActive_ = false;
        fastBrowseFeedbackPresentedGeneration_ = 0u;
        fastBrowseFeedbackDirection_ = 0;
        fastBrowseFeedbackSession_.fetch_add(1u, std::memory_order_acq_rel);
        {
            std::lock_guard<std::mutex> lock(fastBrowseFeedbackMutex_);
            fastBrowseFeedbackPending_.reset();
        }
        fastBrowseFeedbackCondition_.notify_all();
        if (fastBrowseFeedbackThread_.joinable()) {
            // The feedback worker uses cancellable WIC/RAW reads. Interrupt only
            // this low-resolution lane; the final foreground decoder is separate.
            CancelSynchronousIo(fastBrowseFeedbackThread_.native_handle());
        }
    }

    bool QueueFastBrowseFeedback(
        const std::wstring& path,
        std::uint64_t generation,
        bool firstFrameFallback = false) {
        if (path.empty() || generation == 0u ||
            (!navigationState_.fast && !firstFrameFallback)) return false;
        const int direction = navigationState_.lastDirection < 0 ? -1 : 1;
        BeginFastBrowseFeedbackSessionIfNeeded(direction);
        if (!EnsureFastBrowseFeedbackWorkerStarted()) return false;
        const std::uint64_t session = fastBrowseFeedbackSession_.load(std::memory_order_acquire);
        bool preemptBoundedDecode = false;
        {
            std::lock_guard<std::mutex> lock(fastBrowseFeedbackMutex_);
            const std::uint64_t activeGeneration =
                fastBrowseFeedbackActiveGeneration_.load(std::memory_order_acquire);
            if (activeGeneration == generation) return true;
            if (fastBrowseFeedbackPending_ &&
                fastBrowseFeedbackPending_->session == session &&
                fastBrowseFeedbackPending_->generation == generation &&
                SamePath(fastBrowseFeedbackPending_->path, path)) {
                return true;
            }
            // Cheap cache/thumbnail samples are allowed to finish as transient
            // feedback. A new target must, however, preempt the single active
            // expensive bounded DecodePath instead of waiting behind it.
            preemptBoundedDecode = activeGeneration != 0u && activeGeneration != generation &&
                fastBrowseFeedbackPhase_.load(std::memory_order_acquire) ==
                    FastBrowseFeedbackPhase::BoundedDecode;
            if (preemptBoundedDecode) {
                fastBrowseFeedbackAbortAt_.store(GetTickCount64(), std::memory_order_relaxed);
                fastBrowseFeedbackAbortGeneration_.store(activeGeneration, std::memory_order_release);
            }
            // Pending work is latest-only.  Preserve at most one bounded active
            // sample in this direction/session: it may become transient visual
            // feedback while a burst is still moving, but can never own the
            // settled target.  Do not turn this into a FIFO of old frames.
            fastBrowseFeedbackPending_ = FastBrowseFeedbackRequest{
                session, generation, contentMutationRevision_, direction, GetTickCount64(),
                path, monitorProfilePath_, firstFrameFallback};
        }
        fastBrowseFeedbackCondition_.notify_one();
        if (preemptBoundedDecode && fastBrowseFeedbackThread_.joinable()) {
            CancelSynchronousIo(fastBrowseFeedbackThread_.native_handle());
            fasticc::AppendDiagnosticLogVerbose(
                L"FAST_BOUNDED_CANCEL",
                L"reason=newer-generation active=" + std::to_wstring(
                    fastBrowseFeedbackActiveGeneration_.load(std::memory_order_acquire)) +
                L" replacement=" + std::to_wstring(generation));
        }
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_FEEDBACK",
                L"queue session=" + std::to_wstring(session) +
                L" generation=" + std::to_wstring(generation) +
                L" firstFrame=" + std::to_wstring(firstFrameFallback ? 1 : 0) +
                L" path=" + path);
        }
        return true;
    }

    void InvalidateFastBrowseFeedbackForDirectionChange(int direction) {
        const int normalizedDirection = direction < 0 ? -1 : 1;
        if (fastBrowseFeedbackSessionActive_ && navigationState_.lastDirection != 0 &&
            navigationState_.lastDirection != normalizedDirection) {
            // A sample only represents the direction in which its session began.
            // Reversal starts a fresh session and interrupts the one active bounded
            // read; a forward sample must never reappear during reverse browsing.
            InvalidateFastBrowseFeedbackSession();
        }
    }

    bool CachedImageNeedsBoundedFastFeedback(const std::shared_ptr<DecodedImage>& image) const {
        return image && !image->displayProxy && !image->IsAnimated() &&
            ShouldUseCooperativePresentation(image);
    }

    void ScheduleCachedFastBrowseQualityUpgradeIfCurrent() {
        if (!fastBrowseCachedQualityResult_) return;
        const bool current = fastBrowseCachedQualityResult_->generation == imageLoad_.CurrentGeneration() &&
            !files_.empty() && currentIndex_ < files_.size() &&
            SamePath(fastBrowseCachedQualityResult_->path, files_[currentIndex_]);
        if (!current) {
            fastBrowseCachedQualityResult_.reset();
            return;
        }
        // The cache hit already owns native pixels.  Reuse the one existing
        // stable quality-replacement slot; this is not a second cache or lane.
        SchedulePendingFullResolutionCommit(std::move(fastBrowseCachedQualityResult_));
    }

    bool ArmBrowseSettleTimer(UINT delayMs) {
        KillTimer(hwnd_, kBrowseSettleTimerId);
        if (SetTimer(hwnd_, kBrowseSettleTimerId, delayMs, nullptr) != 0u) return true;
        // Without a settle callback, a mouse/button burst has no key-up event
        // that could clear fast-navigation mode. Do it synchronously so later
        // loads are not permanently forced onto the tiny browse proxy path.
        if (navigationHeldKey_ == 0) {
            navigationState_.fast = false;
            navigationState_.visualBurst = false;
            navigationState_.burstCount = 0;
            navigationTapSettlePending_ = false;
        }
        return false;
    }

    bool OrdinaryRasterViewportPolicy(const std::wstring& path) const {
        return !SequenceActive() && !HasExtension(path, {L".gif", L".apng", L".svg"}) &&
            !IsRawExtension(path) && !IsPsdExtension(path) &&
            !IsAiExtension(path) && !fasticc::IsPdfDocumentPath(path) &&
            qiewer::integration::DecideBrowseRoute(path, false).route ==
                qiewer::integration::BrowseRoute::QiewerRaster;
    }

    bool LargePsdSpeculativeWork(const std::wstring& path) const {
        if (!IsPsdExtension(path)) return false;
        constexpr std::uint64_t kLargePsdPrefetchLimit = 128ull * 1024ull * 1024ull;
        const FileIdentityRecord identity = CachedFolderIdentity(path);
        return identity.valid && identity.fileSize > kLargePsdPrefetchLimit;
    }

    bool ViewportPrefetchPolicy(const std::wstring& path) const {
        // PDF owns a separate document worker/cache and never enters this lane.
        // Format-specific decoders remain responsible for HOW they satisfy the
        // request; browse/prefetch owns only the common ViewportReady target.
        // SVG uses the existing vector/Shell rendition route. Its raster output
        // has no native source-pixel dimensions and cannot prove this contract.
        return !SequenceActive() && !HasExtension(path, {L".gif", L".apng", L".svg"}) &&
            !fasticc::IsPdfDocumentPath(path) &&
            qiewer::integration::DecideBrowseRoute(path, false).route ==
                qiewer::integration::BrowseRoute::QiewerRaster;
    }

    static bool PathologicalProgressiveCmykJpeg(const std::wstring& path) {
        if (!fasticc::IsJpegFamilyExtension(path) ||
            !fasticc::FastJpegDecoderAvailable()) return false;
        fasticc::JpegDecodeTraits traits{};
        if (!fasticc::ProbeJpegDecodeTraits(path, traits)) return false;
        constexpr std::uint64_t kSlowProgressiveCmykPixels = 50000000ull;
        const std::uint64_t pixels = static_cast<std::uint64_t>(traits.width) * traits.height;
        return traits.progressive && traits.cmyk && pixels > kSlowProgressiveCmykPixels;
    }

    static UINT RequiredRawPreviewEdge(const DecodedImage& image) {
        const UINT sourceEdge = std::max(image.sourceWidth, image.sourceHeight);
        return sourceEdge ? std::min(sourceEdge, kFastBrowsePreviewEdge) : kFastBrowsePreviewEdge;
    }

    bool RasterReadyForViewport(
        const std::shared_ptr<DecodedImage>& image,
        UINT viewportWidth,
        UINT viewportHeight) const {
        if (!image || image->IsAnimated() || image->animationSource || image->progressiveDraft || image->firstFrameOnly ||
            (image->displayPixels.empty() && image->srgbPixels.empty()) ||
            image->sequenceProxy || image->editPreview ||
            viewportWidth == 0u || viewportHeight == 0u) return false;
        return fasticc::RasterViewportReady(image->width, image->height,
            image->sourceWidth ? image->sourceWidth : (image->displayProxy ? 0u : image->width),
            image->sourceHeight ? image->sourceHeight : (image->displayProxy ? 0u : image->height),
            viewportWidth, viewportHeight);
    }

    bool RasterReadyForViewport(const std::shared_ptr<DecodedImage>& image) const {
        const RECT viewport = ImageFitViewportRect();
        const UINT width = static_cast<UINT>(std::max<LONG>(1, viewport.right - viewport.left));
        const UINT height = static_cast<UINT>(std::max<LONG>(1, viewport.bottom - viewport.top));
        return RasterReadyForViewport(image, width, height);
    }

    bool AnimationBrowseFrameReady(
        const std::shared_ptr<DecodedImage>& image,
        UINT viewportWidth, UINT viewportHeight) const {
        if (!image || (!image->animationSource && !image->IsAnimated()) ||
            image->sequenceProxy || image->editPreview || image->progressiveDraft ||
            (image->displayPixels.empty() && image->srgbPixels.empty())) return false;
        // Frame coverage is separate from animation completeness. A speculative
        // frame can serve navigation, but never proves static Viewport Ready or
        // suppresses the foreground playback decode.
        return fasticc::RasterViewportReady(image->width, image->height,
            image->sourceWidth, image->sourceHeight, viewportWidth, viewportHeight);
    }

    bool PrefetchRasterCoverageSatisfies(const DecodedImage& image, UINT requestedEdge) const noexcept {
        // A source-sized animation frame is enough for another speculative
        // request. Foreground playback still needs all frames.
        const bool coversAnimationCanvas = image.animationSource &&
            image.sourceWidth != 0u && image.sourceHeight != 0u &&
            image.width >= image.sourceWidth && image.height >= image.sourceHeight;
        return !image.displayProxy || coversAnimationCanvas ||
            (requestedEdge != 0u && std::max(image.width, image.height) >= requestedEdge);
    }

    std::shared_ptr<DecodedImage> GetCachedAnimationBrowseImage(
        const std::wstring& path, const FileIdentityRecord& identity,
        UINT viewportWidth, UINT viewportHeight,
        FileIdentityRecord* identityOut = nullptr) {
        const auto cached = imageCache_.LookupAnimationCpuImage(LogicalCacheKey(path), identity);
        if (!cached.image || !cached.identity.valid ||
            !SameFileIdentity(identity, cached.identity) ||
            !AnimationBrowseFrameReady(cached.image, viewportWidth, viewportHeight)) {
            if (identityOut) *identityOut = {};
            return nullptr;
        }
        if (identityOut) *identityOut = cached.identity;
        return cached.image;
    }

    std::shared_ptr<DecodedImage> GetCachedAnimationBrowseImage(
        const std::wstring& path, FileIdentityRecord* identityOut = nullptr) {
        const RECT viewport = ImageFitViewportRect();
        return GetCachedAnimationBrowseImage(path, CachedFolderIdentity(path),
            static_cast<UINT>(std::max<LONG>(1, viewport.right - viewport.left)),
            static_cast<UINT>(std::max<LONG>(1, viewport.bottom - viewport.top)), identityOut);
    }

    bool CanWrapPrefetchAroundFolderBoundary() const noexcept {
        if (files_.size() <= 1u || folderBrowse_.FolderScanPending() ||
            InitialFolderScanOutstanding() || explorerOrderPending_) {
            return false;
        }
        const auto& window = folderBrowse_.OrderWindow();
        if (window.usable()) {
            return window.windowStartIndex == 0u &&
                window.windowEndIndex >= window.totalItemCount;
        }
        return true;
    }

    std::optional<std::wstring> ResolveDirectionalImageCandidatePath(
        int offset, bool* blockedByUnconfirmedOrder = nullptr) {
        if (blockedByUnconfirmedOrder) *blockedByUnconfirmedOrder = false;
        if (offset == 0 || files_.empty() || currentIndex_ >= files_.size()) return std::nullopt;
        if (const auto projected = ResolveThumbnailProjectedBrowseStep(
                currentIndex_, offset < 0 ? -1 : 1, static_cast<std::uint64_t>(std::abs(offset)),
                CanWrapPrefetchAroundFolderBoundary())) {
            if (*projected == currentIndex_) return std::nullopt;
            std::size_t targetIdx = *projected;
            if (RawJpegGroupNavigationActive()) {
                if (const auto preferred = folderBrowse_.PreferredRawJpegMember(targetIdx)) targetIdx = *preferred;
            }
            if (targetIdx < files_.size()) return files_[targetIdx];
            return std::nullopt;
        }
        const std::wstring currentPath = CurrentSourcePath();
        const auto ordered = ExplorerNeighbourPath(currentPath, offset);
        const bool groupActive = RawJpegGroupNavigationActive();
        if (ordered && !ordered->empty()) {
            if (BrowseContentKindForPath(*ordered) != BrowseContentKind::Image2D) return std::nullopt;
            if (groupActive) {
                if (const auto idx = NavigationIndexForPath(*ordered)) {
                    if (const auto preferred = folderBrowse_.PreferredRawJpegMember(*idx)) {
                        return *preferred < files_.size()
                            ? std::optional<std::wstring>(files_[*preferred])
                            : std::nullopt;
                    }
                }
            }
            return *ordered;
        }
        const bool canWrap = CanWrapPrefetchAroundFolderBoundary();
        if (ordered && ordered->empty()) {
            const auto& window = folderBrowse_.OrderWindow();
            if (explorerOrderPending_ ||
                (offset < 0 ? window.windowStartIndex > 0u : window.windowEndIndex < window.totalItemCount)) {
                if (blockedByUnconfirmedOrder) *blockedByUnconfirmedOrder = true;
                return std::nullopt;
            }
            if (!canWrap) return std::nullopt;
            std::vector<std::wstring> orderedImages;
            orderedImages.reserve(window.items.size());
            std::optional<std::size_t> currentOrderedPos;
            const auto currentKey = LogicalCacheKey(currentPath);
            for (const auto& item : window.items) {
                if (!item.regularFile || !fasticc::IsBrowseableFileExtension(item.displayPath) ||
                    BrowseContentKindForPath(item.displayPath) != BrowseContentKind::Image2D) continue;
                if (groupActive) {
                    if (const auto idx = folderBrowse_.FindNavigationIndex(item.logicalPathKey)) {
                        if (*idx < files_.size() && !IsRawJpegGroupRepresentative(*idx) &&
                            item.logicalPathKey != currentKey) {
                            continue;
                        }
                    }
                }
                if (item.logicalPathKey == currentKey) currentOrderedPos = orderedImages.size();
                orderedImages.push_back(item.displayPath);
            }
            if (!currentOrderedPos || orderedImages.size() <= 1u) return std::nullopt;
            const auto wrappedPos = fasticc::FindDirectionalCandidateIndexWithWrap(
                *currentOrderedPos, orderedImages.size(), offset < 0 ? -1 : 1,
                static_cast<std::size_t>(std::abs(offset)),
                [](std::size_t) { return true; });
            return wrappedPos ? std::optional<std::wstring>(orderedImages[*wrappedPos]) : std::nullopt;
        }

        const auto otherCurrent = groupActive ? folderBrowse_.OtherMember(currentIndex_) : std::nullopt;
        const auto isCandidate = [&](std::size_t index) {
            return BrowseContentKindForPath(files_[index]) == BrowseContentKind::Image2D &&
                (!groupActive || (IsRawJpegGroupRepresentative(index) && (!otherCurrent || index != *otherCurrent)));
        };
        const int direction = offset < 0 ? -1 : 1;
        const std::size_t ordinal = static_cast<std::size_t>(std::abs(offset));
        const auto localIndex = canWrap
            ? fasticc::FindDirectionalCandidateIndexWithWrap(
                  currentIndex_, files_.size(), direction, ordinal, isCandidate)
            : fasticc::FindDirectionalCandidateIndexNoWrap(
                  currentIndex_, files_.size(), direction, ordinal, isCandidate);
        if (!localIndex) return std::nullopt;
        const size_t candidateIndex = *localIndex;
        const std::wstring& candidate =
            (candidateIndex < photoAssets_.size() &&
             SamePath(photoAssets_[candidateIndex].displayPath, files_[candidateIndex]))
            ? photoAssets_[candidateIndex].displayPath
            : files_[candidateIndex];
        return candidate;
    }

    bool ImmediateRasterNeighboursReady() {
        if (files_.empty() || currentIndex_ >= files_.size()) return false;
        for (const int offset : {-1, 1, -2, 2}) {
            bool blockedByOrder = false;
            const auto resolved = ResolveDirectionalImageCandidatePath(offset, &blockedByOrder);
            if (blockedByOrder) return false; // Unknown neighbours cannot admit idle detail work.
            if (!resolved) continue;
            const auto& path = *resolved;
            // Native/detail work yields to every neighbour that participates in
            // the shared ViewportReady contract, regardless of decoder format.
            if (!ViewportPrefetchPolicy(path) || LargePsdSpeculativeWork(path)) continue;
            if (GetCachedViewportImage(path) || GetCachedAnimationBrowseImage(path)) continue;
            // A terminal RAW attempt leaves no further work for this neighbour.
            // Presentation still uses the ViewportReady checks above.
            if (!IsRawExtension(path)) return false;
            const auto companion = RawViewportJpegCompanionPath(path);
            if (!imageCache_.RawViewportSaturated(
                    LogicalCacheKey(path), CachedFolderIdentity(path),
                    imageCache_.CurrentPrefetchEpoch(), ForegroundPreviewEdgeForPath(path),
                    companion.empty() ? LogicalPathKey{} : LogicalCacheKey(companion))) return false;
        }
        return true;
    }

    void MaybeScheduleIdleRasterNative() {
        const std::wstring path = CurrentSourcePath();
        if (workspaceMode_ != WorkspaceMode::Normal || !fitMode_ || dirty_ ||
            !currentImageMatchesSource_ || !currentImage_ || !currentImage_->displayProxy ||
            !ViewportPrefetchPolicy(path) || IsAiExtension(path) || LargePsdSpeculativeWork(path) ||
            imageCache_.IsViewportPrefetchPaused() ||
            imageLoad_.HasPendingFullUpgrade() || imageLoad_.PendingUpgradeQueueCount() ||
            imageLoad_.UpgradeInFlightCount() || !editWorkspaceRuntime_.Recipe().Empty() ||
            !CurrentSettledProxyNeedsNativeUpgrade()) return;
        // Cached Native is still Native work from Fit's point of view. Do not
        // bypass the browse-idle dwell merely because source pixels already
        // exist in CPU cache: their full-resolution presentation can still cost
        // a large GPU upload and memory-bandwidth burst. The timer callback will
        // reuse the cached Native before considering a new decode.
        const bool idle = !windowMinimized_ && !zoomAnimating_ && !panning_ &&
            NativeDecodeAdmissionAvailable(path, currentImage_);
        if (fasticc::CanStartIdleRasterNative(RasterReadyForViewport(currentImage_),
                ImmediateRasterNeighboursReady(), navigationState_.fast || navigationHeldKey_ != 0,
                imageLoad_.IsForegroundActive(), idle)) {
            // One background Native gate for every Fit-mode raster format:
            // current ViewportReady, hot neighbours ready, memory admitted, then
            // a stable 800 ms dwell. Decoder type no longer chooses browse timing.
            ArmCurrentFullUpgrade(kSettledNativeUpgradeDelayMs, 0u, true);
        }
    }

    bool CurrentSettledProxyNeedsNativeUpgrade() {
        if (navigationState_.fast || navigationHeldKey_ != 0 || SequenceActive() ||
            workspaceMode_ != WorkspaceMode::Normal || imageLoad_.IsForegroundActive() ||
            !currentImage_ || !currentImageMatchesSource_ || currentImage_->IsAnimated() ||
            (!currentImage_->displayProxy && !currentImage_->fromRawPreview)) {
            return false;
        }
        const std::wstring path = CurrentSourcePath();
        // AI is vector-backed rather than source-pixel raster: its existing
        // viewport renderer is rerasterized on demand and has no meaningful
        // NativeReady pixel state. PSD/PSB does have an authoritative full
        // composite and therefore uses the same shared idle-Native gate.
        if (path.empty() || IsAiExtension(path)) return false;
        const auto route = qiewer::integration::DecideBrowseRoute(path, false);
        if (route.route != qiewer::integration::BrowseRoute::QiewerRaster) return false;
        if (IsRawExtension(path) && RawFullDecodeKnownUnavailable(path)) return false;
        if (currentImage_->fromRawPreview) {
            return true;
        }
        const UINT sourceWidth = currentImage_->sourceWidth != 0u ? currentImage_->sourceWidth : currentImage_->width;
        const UINT sourceHeight = currentImage_->sourceHeight != 0u ? currentImage_->sourceHeight : currentImage_->height;
        return sourceWidth > currentImage_->width || sourceHeight > currentImage_->height;
    }

    bool CurrentBrowseProxyNeedsSettledPromotion(UINT& requestedEdge) const {
        requestedEdge = 0u;
        if (navigationState_.fast || navigationHeldKey_ != 0 || SequenceActive() ||
            workspaceMode_ != WorkspaceMode::Normal || imageLoad_.IsForegroundActive() || dirty_ ||
            editWorkspaceRuntime_.RecipeSourceImage() || !editWorkspaceRuntime_.Recipe().Empty() ||
            !currentImage_ || !currentImageMatchesSource_ || !currentImage_->displayProxy) {
            return false;
        }
        const std::wstring path = CurrentSourcePath();
        if (path.empty()) return false;
        const auto route = qiewer::integration::DecideBrowseRoute(path, false);
        if (route.route != qiewer::integration::BrowseRoute::QiewerRaster) return false;
        if (currentImage_->animationSource || currentImage_->IsAnimated()) {
            const RECT viewport = ImageFitViewportRect();
            if (currentImage_->IsAnimated() && AnimationBrowseFrameReady(currentImage_,
                    static_cast<UINT>(std::max<LONG>(1, viewport.right - viewport.left)),
                    static_cast<UINT>(std::max<LONG>(1, viewport.bottom - viewport.top)))) return false;
            // FirstFrameOnly remains incomplete even at native canvas size.
            requestedEdge = ForegroundPreviewEdgeForPath(path);
            return true;
        }
        if (fitMode_ && ViewportPrefetchPolicy(path) && RasterReadyForViewport(currentImage_)) {
            return false;
        }

        const UINT currentEdge = currentImage_->maximumDecodedEdge != 0u
            ? currentImage_->maximumDecodedEdge
            : std::max(currentImage_->width, currentImage_->height);
        const UINT sourceEdge = std::max(
            currentImage_->sourceWidth != 0u ? currentImage_->sourceWidth : currentImage_->width,
            currentImage_->sourceHeight != 0u ? currentImage_->sourceHeight : currentImage_->height);

        if (OrdinaryRasterViewportPolicy(path)) {
            if (RasterReadyForViewport(currentImage_)) return false;
            requestedEdge = ForegroundPreviewEdgeForPath(path);
            // Missing source metadata in cheap feedback cannot prove completion.
            // Decode the actual source even when its thumbnail is the only known size.
            return true;
        }
        const bool boundedForeground = ShouldUseForegroundRasterPreview(path) || IsRawExtension(path);
        // A rapid-browse 720px proxy is already the Fast Proxy stage for ordinary
        // static raster. After settle, go directly to Native instead of inserting
        // a second medium proxy. RAW/PSD/editable raster and HEIC/HEIF/AVIF keep
        // their existing specialized bounded path until format-specific A/B data
        // proves that skipping it is safe.
        if (currentImage_->displayProxy && currentEdge <= kFastBrowsePreviewEdge) {
            const bool specializedBoundedPath = boundedForeground;
            if (!specializedBoundedPath) return false;
            requestedEdge = boundedForeground ? ForegroundPreviewEdgeForPath(path) : 0u;
            return requestedEdge == 0u || requestedEdge > currentEdge + 32u;
        }
        if (sourceEdge <= currentEdge) return false;

        if (!boundedForeground) {
            // A 720px fast-browse thumbnail must never become the settled result
            // for formats whose ordinary foreground path requests the real raster.
            requestedEdge = 0u;
            return true;
        }

        requestedEdge = ForegroundPreviewEdgeForPath(path);
        // A fast proxy can already be sufficient on a very small window. Avoid a
        // redundant decode in that case; otherwise promote to the normal canvas
        // proxy quality after navigation settles.
        return requestedEdge > currentEdge + 32u && sourceEdge > currentEdge;
    }

    bool ScheduleCurrentNativeCacheHitIfAvailable() {
        if (navigationState_.fast || navigationHeldKey_ != 0 || !currentImage_ ||
            !currentImageMatchesSource_ || files_.empty() || currentIndex_ >= files_.size()) return false;
        const std::wstring path = files_[currentIndex_];
        const std::uint64_t generation = imageLoad_.CurrentGeneration();
        if (path.empty() || generation == 0u) return false;
        const FileIdentityRecord currentIdentity = CachedFolderIdentity(path);
        if (!currentIdentity.valid) return false;
        const fasticc::CpuNativeLookupResult cached =
            imageCache_.LookupNativeCpuImage(LogicalCacheKey(path), currentIdentity);
        if (!cached.image || cached.image->displayProxy || cached.image->sequenceProxy ||
            cached.image->fromRawPreview || cached.image->IsAnimated()) return false;

        auto ready = std::make_unique<AsyncLoadResult>();
        ready->generation = generation;
        ready->path = path;
        ready->result = S_OK;
        ready->backgroundUpgrade = true;
        ready->upgradeEpoch = imageLoad_.CurrentUpgradeEpoch();
        ready->contentRevision = contentMutationRevision_;
        ready->identity = cached.identity;
        ready->image = cached.image;
        ready->decodeSource = L"native-cpu-cache-settle-hit";
        ready->ticket = viewerPipeline_.Begin(
            fasticc::ViewerPipelineLane::Upgrade,
            ToLower(std::filesystem::path(path).lexically_normal().wstring()));
        SchedulePendingFullResolutionCommit(std::move(ready));
        fasticc::AppendDiagnosticLogVerbose(
            L"UPGRADE_CACHE_HIT", L"reuse native without decode path=" + path);
        return true;
    }

    void PromoteSettledBrowsePreviewIfNeeded() {
        MaybeWarmCmykProof();
        const std::wstring path = CurrentSourcePath();
        const std::uint64_t generation = imageLoad_.CurrentGeneration();
        if (path.empty() || generation == 0u) return;

        UINT requestedEdge = 0u;
        if (!CurrentBrowseProxyNeedsSettledPromotion(requestedEdge)) {
            if (fitMode_ && ViewportPrefetchPolicy(path)) {
                // Fit has one quality hierarchy for every raster format:
                // ViewportReady first; both cached-Native reuse and a new Native
                // decode must pass the same idle gate so neither can steal the
                // first browse frame's GPU/memory bandwidth.
                if (CurrentSettledProxyNeedsNativeUpgrade()) {
                    MaybeScheduleIdleRasterNative();
                }
                return;
            }
            // Non-Fit quality replacement remains demand-driven. Explicit
            // 100%/detail requests use delay=0 and bypass the Fit idle gate.
            if (CurrentSettledProxyNeedsNativeUpgrade()) {
                const UINT decodedEdge = currentImage_
                    ? std::max(currentImage_->width, currentImage_->height) : 0u;
                const auto outputDims = ResolveDisplayedOutputDimensions();
                const UINT sourceEdge = std::max(outputDims.first, outputDims.second);
                const bool rawPreview = currentImage_ && currentImage_->fromRawPreview &&
                    IsRawExtension(path) && !RawFullDecodeKnownUnavailable(path);
                const float neededEdgeF = static_cast<float>(decodedEdge) * std::max(0.01f, zoomTarget_);
                if (!rawPreview && decodedEdge > 0u && sourceEdge > decodedEdge &&
                    neededEdgeF < static_cast<float>(sourceEdge) * 0.90f) {
                    if (neededEdgeF > static_cast<float>(decodedEdge) * 1.02f) {
                        RequestZoomDetailForTarget(zoomTarget_);
                    }
                    return;
                }
                if (!ScheduleCurrentNativeCacheHitIfAvailable()) {
                    ArmCurrentFullUpgrade(kSettledNativeUpgradeDelayMs, 0u);
                }
            }
            return;
        }
        if (settledProxyPromotionGeneration_ == generation &&
            settledProxyPromotionRequestedEdge_ == requestedEdge) return;
        settledProxyPromotionGeneration_ = generation;
        settledProxyPromotionRequestedEdge_ = requestedEdge;

        if (currentImage_->firstFrameOnly) {
            // Complete the foreground request with real target pixels. Idle Fit
            // work uses the existing upgrade worker, leaving foreground available
            // for the next target even when the full decoder is slow.
            ArmCurrentFullUpgrade(0u, requestedEdge);
            return;
        }

        imageLoad_.SetForegroundActive(true);
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_PROXY",
                L"promote settled proxy generation=" + std::to_wstring(generation) +
                L" currentEdge=" + std::to_wstring(currentImage_->maximumDecodedEdge) +
                L" requestedEdge=" + std::to_wstring(requestedEdge) + L" path=" + path);
        }
        // This is a quality replacement for an already-visible frame, not a new
        // navigation target. Keep foregroundPreview=false so HandleAsyncImageReady
        // preserves the existing fit/zoom/pan while replacing the 720px proxy.
        QueueCurrentDecode(path, generation, requestedEdge, false, false, false);
    }

    bool CanScheduleExpandedBrowsePrefetch() const {
        return !shuttingDown_.load() && !windowMinimized_ &&
            !navigationState_.fast && navigationHeldKey_ == 0 &&
            !navigationTapSettlePending_ &&
            !imageCache_.IsViewportPrefetchPaused() &&
            !files_.empty() && currentIndex_ < files_.size() &&
            !CurrentFileUsesStandaloneViewer();
    }

    bool ForegroundWorkBlockingExpandedBrowsePrefetch() const {
        return imageLoad_.IsForegroundActive() ||
            HasPendingStableFullResolutionCommit() ||
            IsCurrentPendingForeground();
    }

    // The 180 ms expanded-prefetch timer can fire while settled current-target
    // foreground decoding or cooperative/stable commit is still active. Resume
    // it once that foreground work finishes for the same settled target.
    void ResumeDeferredExpandedBrowsePrefetchIfReady() {
        if (!browseExpandedPrefetchDeferredByForeground_) return;
        if (!CanScheduleExpandedBrowsePrefetch() ||
            ForegroundWorkBlockingExpandedBrowsePrefetch()) {
            return;
        }
        browseExpandedPrefetchDeferredByForeground_ = false;
        QueueAdjacentPrefetch();
        ArmSettledBrowseGpuHotRingWarm();
    }

    // A cheap proxy can finish its first paint and post-paint housekeeping while
    // the navigation key is still held. That one-shot handler declines settled
    // promotion under held-key admission; releasing the key must resume it.
    // When paint/housekeeping or current-target work is pending, leave the
    // continuation with the existing first-paint handler instead of racing it.
    void ResumeSettledBrowseAfterHeldKeyRelease(bool warmNeighbours) {
        if (navigationHeldKey_ != 0 || navigationState_.fast ||
            navigationTapSettlePending_ || workspaceMode_ != WorkspaceMode::Normal ||
            SequenceActive()) return;
        const bool currentTargetWorkRunning = IsCurrentPendingForeground() ||
            IsCurrentForegroundDecode() || NavigationPrefetchHandoffCurrent();
        if (currentTargetWorkRunning || firstDrawPending_ ||
            postPaintBrowsePrefetchPending_) return;
        const std::wstring path = CurrentSourcePath();
        if (path.empty() || !currentImage_ || !currentImageMatchesSource_ ||
            displayedSourceIdentityPath_.empty() ||
            !SamePath(displayedSourceIdentityPath_, path) ||
            presentationSerial_ == 0u ||
            fullyPaintedPresentationSerial_ != presentationSerial_) return;

        if (!editWorkspaceRuntime_.Active()) PromoteSettledBrowsePreviewIfNeeded();
        // Focus loss may swallow WM_KEYUP. Complete the current target, but do
        // not speculate over neighbours or warm GPU resources while inactive.
        if (warmNeighbours) {
            QueueAdjacentPrefetch();
            ArmSettledBrowseGpuHotRingWarm();
        }
    }

    bool ClearReleasedBrowseKeyHoldState(WPARAM key) {
        if (navigationHeldKey_ != key || navigationKeyDownTick_ == 0u) return false;
        if (navigationProcessPersistentRibbon_) {
            const auto releasedAt = UiMotionNowMs();
            navigationRibbonPhase_ = fasticc::AdvanceNavigationRibbonPhase(
                navigationRibbonPhase_, releasedAt, NavigationMetadataBandTravelMs(true));
            navigationProcessPersistentReleasedAt_ = releasedAt;
        }
        navigationHeldKey_ = 0;
        navigationKeyDownTick_ = 0u;
        return true;
    }

    void EndBrowseKeyHold(WPARAM key) {
        if (!ClearReleasedBrowseKeyHoldState(key)) return;
        const bool wasFastNavigation = navigationState_.fast;

        // Isolated taps resolve immediately. A rapid discrete burst keeps its
        // short latest-only settle timer alive across WM_KEYUP; this is not FastView.
        const auto releaseDisposition = fasticc::ResolveBrowseKeyHoldReleaseDisposition(
            wasFastNavigation, navigationTapSettlePending_, true);
        if (releaseDisposition != fasticc::BrowseKeyHoldReleaseDisposition::RetireHeldFastNavigation) {
            navigationState_.visualBurst = false;
            if (releaseDisposition == fasticc::BrowseKeyHoldReleaseDisposition::DeferToArmedTapSettleTimer) {
                return;
            }
            KillTimer(hwnd_, kBrowseSettleTimerId);
            ResumeSettledBrowseAfterHeldKeyRelease(true);
            return;
        }
        KillTimer(hwnd_, kBrowseSettleTimerId);

        if (fastBrowseFeedbackSessionActive_) {
            imageLoad_.SetForegroundActive(false);
        }

        // WM_KEYUP is a definitive end-of-burst signal. Retire transient FastView
        // immediately and request/promote the exact final target now; the long
        // settle timer remains only as a fallback for inputs that have no reliable
        // release edge or for abnormal lost-input recovery.
        const bool currentPresentationRunning = IsCurrentPendingForeground();
        const bool currentDeferredPreviewRunning = advancedPreviewBrowsePending_ &&
            qiewer::integration::DecideBrowseRoute(CurrentSourcePath(), false).route ==
                qiewer::integration::BrowseRoute::DeferredPreview2D;
        const bool finalTargetNeedsForeground = !currentDeferredPreviewRunning && !currentPresentationRunning &&
            (!currentImageMatchesSource_ || files_.empty() || currentIndex_ >= files_.size() ||
             !SamePath(displayedSourceIdentityPath_, files_[currentIndex_]));
        navigationState_.fast = false;
        navigationState_.visualBurst = false;
        navigationState_.burstCount = 0;
        navigationTapSettlePending_ = false;
        lastStableViewInteractionTime_ = GetTickCount64();
        lastStableViewSnapshot_ = CaptureStableFullResolutionViewSnapshot();
        InvalidateFastBrowseFeedbackSession();

        if (finalTargetNeedsForeground) {
            LoadCurrent(true);
        } else if (!currentPresentationRunning) {
            PromoteSettledBrowsePreviewIfNeeded();
        }
        TryCommitPendingFullResolutionIfStable();
        DispatchDeferredAdvancedPreviewBrowse();
        // A key-up that has to request/present the final target must not
        // immediately restart neighbour speculation ahead of its first paint.
        // The post-first-paint handler owns that continuation.
        if (!finalTargetNeedsForeground && !currentPresentationRunning) {
            QueueAdjacentPrefetch();
            ArmSettledBrowseGpuHotRingWarm();
        }
    }

    void ReleaseDifferencePreviewHold() {
        compareDifferenceKeyDown_ = false;
        compareDifferenceActiveKey_ = 0;
        if (compareDifferencePreviewActive_) ClearCompareDifferencePreview(true);
        editDifferenceKeyDown_ = false;
        editDifferenceActiveKey_ = 0;
        if (editDifferencePreviewActive_) {
            editDifferencePreviewActive_ = false;
            editDifferenceImage_.reset();
            SafeRelease(editDifferenceBitmap_);
            InvalidateImageViewport();
        }
    }

    bool DispatchModeHelpCommand(fasticc::KeyRouteOwner routeOwner) {
        if (routeOwner == fasticc::KeyRouteOwner::TextEntry ||
            routeOwner == fasticc::KeyRouteOwner::ContextPopup) {
            return false;
        }
        if (settings_.showModeHelpButton) {
            if (modeGuidanceTriggerRect_.right <= modeGuidanceTriggerRect_.left && modeHelpButton_) {
                RECT helpRect{};
                if (GetWindowRect(modeHelpButton_, &helpRect)) {
                    MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&helpRect), 2);
                    modeGuidanceTriggerRect_ = D2D1::RectF(
                        static_cast<float>(helpRect.left), static_cast<float>(helpRect.top),
                        static_cast<float>(helpRect.right), static_cast<float>(helpRect.bottom));
                }
            }
            if (modeGuidanceTriggerRect_.right > modeGuidanceTriggerRect_.left) {
                const int hx = static_cast<int>((modeGuidanceTriggerRect_.left + modeGuidanceTriggerRect_.right) * 0.5f);
                const int hy = static_cast<int>((modeGuidanceTriggerRect_.top + modeGuidanceTriggerRect_.bottom) * 0.5f);
                if (HandleModeGuidanceClick(hx, hy)) return true;
            }
        }
        if (!(contextPopupWindow_ && IsWindowVisible(contextPopupWindow_)) &&
            !fasticc::IsPointerInteractionActive(pointerInteractionOwner_) && !GetCapture()) {
            std::wstring help;
            if (editorPresentation_ == EditorPresentation::QuickOverlay) {
                if (QuickResizeInspectorVisible()) {
                    help = L"快速缩放变换\n调整宽高或选择预设；聚焦宽高输入框时按 Enter 应用预览，未聚焦输入框时按 Enter 确认并保存，Esc 取消并返回浏览。";
                } else help = L"轻量编辑\n拖动创建裁剪选框，使用选框边角调整。Enter 确认当前工具，Esc 取消工具或按保存/放弃/取消流程退出。\n已有编辑与撤销历史由同一编辑会话保留；可切换完整编辑继续操作。";
            } else if (ocrOverlay_.UsesSplitWorkspace()) {
                help = L"文字识别\n在识别结果区域选择、搜索或复制文本。搜索框与文本输入优先处理自己的按键。\n使用关闭按钮返回图片；正在识别时取消由现有识别任务处理。";
            } else if (advancedPreviewHost_.AdvancedActive()) {
                const auto rollHold = fasticc::FormatShortcutBinding(settings_.shortcutModelRollHold);
                const auto resetRoll = fasticc::FormatShortcutBinding(settings_.shortcutModelResetRoll);
                help = L"高级预览\n使用预览工具栏切换视图、适应窗口或返回浏览。左键拖动环绕视角，中键拖动平移";
                if (!rollHold.empty()) help += L"，按住 " + rollHold + L" 移动鼠标围绕模型几何中心旋转镜头视图";
                if (!resetRoll.empty()) help += L"，" + resetRoll + L" 重置旋转角度";
                help += L"。\n预览不会直接覆盖源文件。";
            }
            if (!help.empty()) {
                ShowCenteredMessageBox(hwnd_, help.c_str(), L"模式帮助", MB_OK | MB_ICONINFORMATION);
                return true;
            }
        }
        return false;
    }

    void HandleKeyUp(WPARAM key) {
        const std::uint8_t vk = static_cast<std::uint8_t>(key & 0xffu);
        if ((colorSamplerActiveKey_ != 0 && colorSamplerActiveKey_ == key) ||
            fasticc::ShortcutVirtualKey(settings_.shortcutColorSampler) == vk) {
            colorSamplerToggleKeyDown_ = false;
            colorSamplerActiveKey_ = 0;
        }
        if ((compareDifferenceActiveKey_ != 0 && compareDifferenceActiveKey_ == key) ||
            (editDifferenceActiveKey_ != 0 && editDifferenceActiveKey_ == key) ||
            fasticc::ShortcutVirtualKey(settings_.shortcutDifferencePreview) == vk) {
            ReleaseDifferencePreviewHold();
        }
        if ((editOriginalActiveKey_ != 0 && editOriginalActiveKey_ == key) ||
            fasticc::ShortcutVirtualKey(settings_.shortcutEditToggleOriginal) == vk) {
            editOriginalToggleKeyDown_ = false;
            editOriginalActiveKey_ = 0;
        }
        if (modelViewRollKeyDown_ &&
            ((modelRollActiveKey_ != 0 && modelRollActiveKey_ == key) ||
             fasticc::ShortcutVirtualKey(settings_.shortcutModelRollHold) == vk)) {
            ResetModelViewRollHold();
            FlushPendingModelOrbit();
            RefreshUiFeedbackTicker();
        }
        if ((fileDetailsActiveKey_ != 0 && fileDetailsActiveKey_ == key) ||
            fasticc::ShortcutVirtualKey(settings_.shortcutFileDetails) == vk) {
            fileDetailsToggleKeyDown_ = false;
            fileDetailsActiveKey_ = 0;
        }
        if (IsBrowseNavigationKey(key) ||
            (navigationHeldKey_ != 0 && navigationHeldKey_ == key) ||
            fasticc::ShortcutVirtualKey(settings_.shortcutPrevious) == vk ||
            fasticc::ShortcutVirtualKey(settings_.shortcutNext) == vk) {
            EndBrowseKeyHold(key);
        }
    }

    void ToggleBlackWhitePreview() {
        blackWhitePreview_ = !blackWhitePreview_;
        blackWhiteFrameScratch_.clear();

        // Every cached D2D bitmap contains already-rendered color pixels, so a
        // display-mode toggle must rebuild visible/cached display textures. No
        // DecodedImage source pixels, edit state or save state are modified.
        ClearThumbnailBitmaps();
        ClearGpuFrameCache();
        ReleaseCurrentImagePresentation();
        for (std::size_t paneIndex = 0u; paneIndex < compareSession_.PaneBitmap().size(); ++paneIndex) ReleaseComparePanePresentation(paneIndex);
        SafeRelease(chromaPreviewBitmap_);
        SafeRelease(splitLensBitmap_);
        DiscardCollageGraphicsResources();

        ReloadBitmapsAfterDeviceLoss();
        if (compressionPreviewUpload_) {
            auto result = std::move(compressionPreviewUpload_->result);
            RetireCompressionPreviewUpload();
            HandleCompressionReady(result.release());
        }
        if (IsSplitMode() && splitSourceImage_) {
            UpdateSplitLensBitmap(splitLensAnchorX_, splitLensAnchorY_);
        }
        ShowToast(blackWhitePreview_ ? L"黑白预览：开" : L"黑白预览：关");
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void ToggleEditFileDetailsHud(WPARAM key = 0) {
        if (fileDetailsToggleKeyDown_ || !editWorkspaceRuntime_.Active()) return;
        fileDetailsToggleKeyDown_ = true;
        fileDetailsActiveKey_ = key;
        editFileDetailsVisible_ = !editFileDetailsVisible_;
        if (!editFileDetailsVisible_) {
            CancelShootingInfoRead();
            currentImageInfoExpanded_ = false;
        }
        InvalidateCurrentImageInfoArea();
        InvalidateImageViewport();
    }

    void ToggleDetailsPresentationFallback(WPARAM key = 0) {
        if (fileDetailsToggleKeyDown_) return;
        fileDetailsToggleKeyDown_ = true;
        fileDetailsActiveKey_ = key;
        fileDetailsHidden_ = !fileDetailsHidden_;
        if (fileDetailsHidden_) {
            CancelShootingInfoRead();
            CancelAllCompareShootingInfoReads();
            currentImageInfoExpanded_ = false;
            compareInfoExpanded_ = {};
            compareInfoExpansionAnimating_ = {};
            compareInfoExpansionStartedAt_ = {};
            compareInfoExpansionFrom_ = {};
        }
        settings_.fileDetailsHidden = fileDetailsHidden_;
        QueueSettingsSave();
        UpdateTitle();
        InvalidateCurrentImageInfoArea();
        InvalidateImageViewport();
    }

    void ExecuteShortcutAction(fasticc::ShortcutAction action, WPARAM key) {
        using Action = fasticc::ShortcutAction;
        switch (action) {
            case Action::Open: OpenDialog(); break;
            case Action::Save: SaveCurrentEdits(); break;
            case Action::Copy: CopyCurrentImageToClipboard(); break;
            case Action::Paste:
                if (IsCompareVisualMode()) PasteClipboardIntoCompareAtCursor();
                else PasteClipboardIntoNormal();
                break;
            case Action::Delete:
                DispatchResolvedDeleteAction(fasticc::ResolveDeleteTarget(BuildCurrentDeleteContext()));
                break;
            case Action::Invert: InvertCurrentImage(); break;
            case Action::BlackWhitePreview: ToggleBlackWhitePreview(); break;
            case Action::Undo: UndoLastEdit(); break;
            case Action::Redo: RedoLastEdit(); break;
            case Action::Fit: SetFitMode(); break;
            case Action::Actual: SetActualSize(); break;
            case Action::LockZoom:
                if (!navigationKeyAutoRepeat_) ToggleNormalViewLock();
                break;
            case Action::Fullscreen: ToggleFullscreen(); break;
            case Action::Previous: BeginBrowseKeyHold(key); Navigate(-1); break;
            case Action::Next: BeginBrowseKeyHold(key); Navigate(1); break;
            case Action::FirstItem: NavigateToBoundaryImage(false); break;
            case Action::LastItem: NavigateToBoundaryImage(true); break;
            case Action::ColorSampler:
                if (!colorSamplerToggleKeyDown_) {
                    colorSamplerToggleKeyDown_ = true;
                    colorSamplerActiveKey_ = key;
                    if (colorSamplerActive_) ExitColorSampler(); else ToggleColorSampler();
                }
                break;
            case Action::ToggleFileDetails: ToggleDetailsPresentationFallback(key); break;
            case Action::ToggleThumbnailBrowser:
                if (navigationKeyAutoRepeat_) break;
                if (workspaceMode_ == WorkspaceMode::Normal) {
                    ToggleViewportThumbnailBrowserAtCursor(true);
                } else if (ThumbnailInputActive()) {
                    const int pane = ThumbnailInputComparePane();
                    if (pane >= 0 && !ComparePaneExplicitThumbnailBrowser(pane)) ToggleCompareThumbnailBrowser(pane);
                    else CloseThumbnailInputOwner();
                } else {
                    ToggleViewportThumbnailBrowserAtCursor(true);
                }
                break;
            case Action::ModeHelp:
                DispatchModeHelpCommand(fasticc::ResolveKeyRoute(
                    BuildCurrentKeyRouteContext(), static_cast<unsigned int>(key),
                    (GetKeyState(VK_CONTROL) & 0x8000) != 0));
                break;
            case Action::QuickCrop: EnterQuickCrop(); break;
            case Action::QuickResize: EnterQuickResize(); break;
            case Action::RotateLeft:
            case Action::RotateRight:
                if (!navigationKeyAutoRepeat_ &&
                    !CaptureControlledInputAction(action == Action::RotateRight ? L"RotateRight" : L"RotateLeft"))
                    RotateCurrent(action == Action::RotateRight);
                break;
            case Action::ZoomIn:
            case Action::ZoomOut: {
                const short delta = static_cast<short>(action == Action::ZoomIn ? WHEEL_DELTA : -WHEEL_DELTA);
                if (IsCompareVisualMode()) ZoomCompareFromKey(delta);
                else StartSmoothZoom(delta, ViewportCenterPoint());
                break;
            }
            case Action::SwitchRawJpeg:
                if (!navigationKeyAutoRepeat_) SwitchRawJpegGroupMember();
                break;
            case Action::Reload: ReloadCurrentFromDisk(); break;
            case Action::PlayPause:
                if (StandaloneAnimationActive()) ToggleGifPlayback();
                break;
            case Action::StepFramePrev:
                if (StandaloneAnimationActive()) StepGifFrame(-1);
                break;
            case Action::StepFrameNext:
                if (StandaloneAnimationActive()) StepGifFrame(1);
                break;
            default: break;
        }
    }

    bool HandleConfiguredContextShortcut(WPARAM key, fasticc::ShortcutContext context) {
        using Action = fasticc::ShortcutAction;
        const auto action = fasticc::ResolveConfiguredShortcut(
            settings_, CurrentShortcutBinding(key), context);
        if (action == Action::None) return false;
        if (!fasticc::ShortcutActionAllowed(action, context)) return false;
        if (context == fasticc::ShortcutContext::Pdf) {
            if (action == Action::Previous || action == Action::Next) {
                const auto page = PdfNavigationBasePage();
                if (action == Action::Previous && page > 0u) RequestPdfPage(page - 1u);
                if (action == Action::Next && page < pdfRuntime_.ReadingLastPage()) RequestPdfPage(page + 1u);
                return true;
            }
            if (action == Action::FirstItem) {
                if (pdfRuntime_.PageSelectionActive()) {
                    pdfRuntime_.SetGalleryScrollRow(0);
                    InvalidateImageViewport();
                } else {
                    RequestPdfPage(0u);
                }
                return true;
            }
            if (action == Action::LastItem) {
                if (pdfRuntime_.PageSelectionActive()) {
                    const auto metrics = CurrentPdfGalleryMetrics();
                    const int rows = static_cast<int>(
                        (pdfRuntime_.Document().PageCount() + metrics.columns - 1u) / metrics.columns);
                    pdfRuntime_.SetGalleryScrollRow(std::max(0, rows - metrics.visibleRows));
                    InvalidateImageViewport();
                } else if (pdfRuntime_.Document().PageCount()) {
                    RequestPdfPage(pdfRuntime_.ReadingLastPage());
                }
                return true;
            }
            if (action == Action::PdfSearch) {
                if (!pdfRuntime_.PageSelectionActive()) BeginPdfTextSearch();
                return true;
            }
            if (action == Action::ZoomIn || action == Action::ZoomOut) {
                const short delta = static_cast<short>(action == Action::ZoomIn ? WHEEL_DELTA : -WHEEL_DELTA);
                ZoomPdfByWheel(delta, ocrOverlay_.UsesSplitWorkspace() ? ViewportCenterPoint() : PdfZoomCursor());
                return true;
            }
            if (action == Action::Fit) { ResetPdfZoomToFit(); return true; }
            if (action == Action::Actual) { ZoomPdfToActual(PdfZoomCursor()); return true; }
        } else if (context == fasticc::ShortcutContext::Compare) {
            if (action == Action::Previous || action == Action::Next) {
                const int direction = (action == Action::Previous) ? -1 : 1;
                if (workspaceMode_ == WorkspaceMode::Compare &&
                    compareSession_.Layout() == CompareLayout::SingleFlip) {
                    NavigateCompareSingleFlip(direction);
                } else {
                    NavigateSingleComparePane(direction);
                }
                return true;
            }
            if (action == Action::Fit) {
                HideToolbarForViewportTransform();
                FitActiveComparePane();
                InvalidateVisibleComparePanes();
                return true;
            }
            if (action == Action::Actual) {
                ToggleCompareFitAndActual(
                    std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1));
                InvalidateVisibleComparePanes();
                return true;
            }
            if (action == Action::CompareGroupPrev || action == Action::CompareGroupNext) {
                const int direction = (action == Action::CompareGroupPrev) ? -1 : 1;
                if (workspaceMode_ == WorkspaceMode::Compare &&
                    compareSession_.Layout() == CompareLayout::SingleFlip) {
                    NavigateCompareSingleFlip(direction);
                } else {
                    NavigateCompareFamily(direction);
                }
                return true;
            }
        } else if (context == fasticc::ShortcutContext::Sequence) {
            if (action == Action::Previous || action == Action::Next) {
                StepSequence(action == Action::Previous ? -1 : 1);
                return true;
            }
            if (action == Action::FirstItem) { TryShowSequenceFrame(0u, true); return true; }
            if (action == Action::LastItem) {
                if (!sequenceSession_.Frames().empty()) {
                    TryShowSequenceFrame(sequenceSession_.Frames().size() - 1u, true);
                }
                return true;
            }
            if (action == Action::PlayPause) { ToggleSequencePlayback(); return true; }
        } else if (context == fasticc::ShortcutContext::Model3D) {
            if (action == Action::ModelRollHold) { BeginModelViewRollHold(key); return true; }
            if (action == Action::ModelResetRoll) {
                if (!navigationKeyAutoRepeat_) ResetModelViewRoll();
                return true;
            }
            if (action == Action::Fit) {
                if (advancedPreviewHost_.AdvancedActive()) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::Fit);
                else ActivateModelRealtimeFromInteraction(qiewer::preview::PreviewCommand::Fit);
                return true;
            }
        } else if (context == fasticc::ShortcutContext::Edit) {
            // Edit workspace commits, undo/redo, quick-crop tool switch, and
            // inspection toggles are handled exclusively by HandleEditWorkspaceKeyRoute
            // against EditSession rather than Normal-mode handlers.
            if (action == Action::Save || action == Action::Undo || action == Action::Redo ||
                action == Action::QuickCrop || action == Action::DifferencePreview ||
                action == Action::EditToggleOriginal) {
                return false;
            }
        } else if (context == fasticc::ShortcutContext::Normal) {
            if ((action == Action::PlayPause || action == Action::StepFramePrev || action == Action::StepFrameNext) &&
                !StandaloneAnimationActive()) {
                // On static images, Space navigates forward via HandleNormalKeyRoute.
                return false;
            }
            if (action == Action::Reload && CurrentBrowseContentIsModel()) {
                return false;
            }
        }
        ExecuteShortcutAction(action, key);
        return true;
    }

    bool HandleConfiguredBrowseShortcut(
        WPARAM key, fasticc::KeyRouteOwner owner) {
        if (owner == fasticc::KeyRouteOwner::CompareMode) {
            return HandleConfiguredContextShortcut(key, fasticc::ShortcutContext::Compare);
        }
        if (owner == fasticc::KeyRouteOwner::NormalMode) {
            return HandleConfiguredContextShortcut(key, fasticc::ShortcutContext::Normal);
        }
        return false;
    }

    bool BlockGlobalShortcutForOwner(
        WPARAM key, fasticc::KeyRouteOwner owner) {
        if (owner == fasticc::KeyRouteOwner::NormalMode) return false;
        if (ShortcutMatches(settings_.shortcutOpen, key) ||
            ShortcutMatches(settings_.shortcutSave, key) ||
            ShortcutMatches(settings_.shortcutUndo, key) ||
            ShortcutMatches(settings_.shortcutRedo, key)) {
            ShowToast(owner == fasticc::KeyRouteOwner::SequenceMode
                ? L"请先退出序列帧模式，再执行该操作"
                : L"请先完成或退出当前模式，再执行该操作");
            return true;
        }
        return false;
    }

    fasticc::KeyRouteContext BuildCurrentKeyRouteContext() const noexcept {
        fasticc::KeyRouteContext ctx;
        ctx.compareTransferLeaseActive = compareTransferLeaseActive_;
        ctx.isTextEntryFocused = IsTextEntryFocused();
        ctx.editImeComposing = ctx.isTextEntryFocused ? EditImeComposing(GetFocus()) : false;
        ctx.isThumbnailSearchEditFocused = ctx.isTextEntryFocused &&
            (GetFocus() == thumbnailSearchEdit_ || IsThumbnailFilterEditHwnd(GetFocus()));
        ctx.isPdfTextEntryFocused = ctx.isTextEntryFocused &&
            (GetFocus() == pdfSearchEdit_ || GetFocus() == pdfPageEdit_);
        ctx.contextPopupVisible = contextPopupWindow_ && IsWindowVisible(contextPopupWindow_);

        ctx.ocrBoxSelectionActive = ocrBoxSelectionActive_;
        ctx.colorSamplerActive = colorSamplerActive_;
        ctx.ocrSplitWorkspaceActive = ocrOverlay_.UsesSplitWorkspace() && !pdfRuntime_.DocumentActive();

        ctx.pdfActive = pdfRuntime_.DocumentActive();
        ctx.advanced3DActive = advancedPreviewHost_.AdvancedActive();
        ctx.advanced2DActive = advancedPreviewHost_.Browse2DActive();
        ctx.aiElementOrPsdQuickActive = AiElementEditActive() || PsdQuickEditActive();
        ctx.editWorkspaceActive = editWorkspaceRuntime_.Active();
        ctx.thumbnailBrowserVisible = ThumbnailInputActive();
        ctx.splitActive = IsSplitMode();
        ctx.collageActive = IsCollageMode();
        ctx.redactActive = IsRedactMode();
        ctx.cropActive = IsCropMode();
        ctx.chromaActive = IsChromaMode();
        ctx.sequenceActive = SequenceActive() || IsSequenceWorkspace();
        ctx.compressionCompareActive = (workspaceMode_ == WorkspaceMode::CompressionCompare);
        ctx.compareActive = !ctx.compressionCompareActive &&
            ((workspaceMode_ == WorkspaceMode::Compare) || IsCompareVisualMode());
        ctx.normalActive = (workspaceMode_ == WorkspaceMode::Normal);
        return ctx;
    }

    bool CanUseBrowseSideButton(int x, int y) const {
        if (settingsDialogOpen_ || modeGuidancePopupOpen_ || modeGuidancePopupAnimating_ ||
            fasticc::ResolveKeyRoute(BuildCurrentKeyRouteContext(), VK_LEFT, false) !=
                fasticc::KeyRouteOwner::NormalMode ||
            !IsOrdinary2DBrowsePath(CurrentSourcePath()) || !CurrentOperationGate().CanNavigate().allowed) {
            return false;
        }
        const RECT viewport = ImageViewportRect();
        return PtInRect(&viewport, POINT{x, y}) && !ToolbarPanelContainsPoint(x, y) &&
            !TemporaryGroupPanelContainsPoint(x, y) && !RunningImagePanelContainsPoint(x, y);
    }

    fasticc::EscapeContext BuildCurrentEscapeContext() const noexcept {
        fasticc::EscapeContext ctx;
        ctx.compareTransferLeaseActive = compareTransferLeaseActive_;
        ctx.isTextEntryFocused = IsTextEntryFocused();
        ctx.editImeComposing = ctx.isTextEntryFocused ? EditImeComposing(GetFocus()) : false;
        ctx.isThumbnailSearchEditFocused = ctx.isTextEntryFocused &&
            (GetFocus() == thumbnailSearchEdit_ || IsThumbnailFilterEditHwnd(GetFocus()));
        ctx.isPdfTextEntryFocused = ctx.isTextEntryFocused &&
            (GetFocus() == pdfSearchEdit_ || GetFocus() == pdfPageEdit_);
        ctx.contextPopupVisible = contextPopupWindow_ && IsWindowVisible(contextPopupWindow_);
        ctx.modeGuidancePopupVisible = modeGuidancePopupOpen_ || modeGuidancePopupAnimating_;
        ctx.rightGestureActive = temporaryGroupRightTracking_;

        ctx.ocrBoxSelectionActive = ocrBoxSelectionActive_;
        ctx.colorSamplerActive = colorSamplerActive_;

        ctx.pdfActive = pdfRuntime_.DocumentActive();
        ctx.pdfPageScrubActive = pdfPageScrubbing_;
        ctx.pdfSearchPanelActive = pdfRuntime_.SearchPanelActive() || pdfRuntime_.SearchBusy();
        ctx.pdfPageSelectionActive = pdfRuntime_.PageSelectionActive();
        ctx.ocrSplitWorkspaceActive = ocrOverlay_.UsesSplitWorkspace() && !ocrOverlay_.IsDocumentMode();

        ctx.advancedPreviewActive = advancedPreviewHost_.AdvancedActive();
        ctx.advancedBrowse2DActive = advancedPreviewHost_.Browse2DActive();

        ctx.aiElementOrPsdQuickActive = AiElementEditActive() || PsdQuickEditActive();
        ctx.editWorkspaceActive = editWorkspaceRuntime_.Active();
        ctx.editHasActiveTool = (editActiveTool_ != fasticc::EditTool::None);
        ctx.editQuickCropActive = (editActiveTool_ == fasticc::EditTool::CropTransform &&
                                   quickEditAction_ != QuickEditAction::None);
        ctx.editCropHasPendingSelection = (editActiveTool_ == fasticc::EditTool::CropTransform &&
            (IsEditorCanvasTransformDraftMode() ? HasEditorTransientAction() :
                (editorCanvasTransformDraft_.has_value() || cropDragMode_ != CropDragMode::None || cropHasSelection_)));

        ctx.thumbnailBrowserVisible = ThumbnailEscapeInputActive();

        ctx.splitActive = IsSplitMode();
        ctx.collageActive = IsCollageMode();
        ctx.redactActive = IsRedactMode();
        ctx.cropActive = IsCropMode();
        ctx.chromaActive = IsChromaMode();
        ctx.chromaHasPendingAction = HasPendingChromaAction();

        ctx.compressionBusy = compression_.busy;
        ctx.compressionCompareActive = (workspaceMode_ == WorkspaceMode::CompressionCompare);
        ctx.sequenceActive = SequenceActive() || IsSequenceWorkspace();
        ctx.compareActive = (workspaceMode_ == WorkspaceMode::Compare);

        ctx.overscrollActive = (overscrollState_ != OverscrollState::Locked);
        ctx.fullscreen = fullscreen_;
        return ctx;
    }

    fasticc::EnterContext BuildCurrentEnterContext() const noexcept {
        fasticc::EnterContext ctx;
        ctx.compareTransferLeaseActive = compareTransferLeaseActive_;
        ctx.isTextEntryFocused = IsTextEntryFocused();
        ctx.editImeComposing = ctx.isTextEntryFocused ? EditImeComposing(GetFocus()) : false;

        ctx.editWorkspaceActive = editWorkspaceRuntime_.Active();
        ctx.editCropActiveWithSelection = (editActiveTool_ == fasticc::EditTool::CropTransform &&
            (cropHasSelection_ || editorCanvasTransformDraft_.has_value() ||
                quickEditAction_ == QuickEditAction::Crop || IsEditorCanvasTransformDraftMode()));

        ctx.splitActive = IsSplitMode();
        ctx.collageActive = IsCollageMode();
        ctx.redactActive = IsRedactMode();
        ctx.cropActiveWithSelection = (IsCropMode() && cropHasSelection_);
        ctx.chromaActive = IsChromaMode();
        ctx.chromaHasPendingAction = HasPendingChromaAction();

        ctx.thumbnailBrowserActive = (workspaceMode_ == WorkspaceMode::Normal) &&
            normalThumbnailBrowserState_.visible && !normalThumbnailBrowserState_.closing &&
            !pdfRuntime_.DocumentActive() && !ocrBoxSelectionActive_ && !colorSamplerActive_ &&
            !ocrOverlay_.UsesSplitWorkspace() &&
            !advancedPreviewHost_.AdvancedActive() && !advancedPreviewHost_.Browse2DActive();
        ctx.thumbnailPopupExpanded = AnyThumbnailPopupExpanded();

        ctx.normalActive = (workspaceMode_ == WorkspaceMode::Normal) &&
            !pdfRuntime_.DocumentActive() && !ThumbnailInputActive() &&
            !ocrBoxSelectionActive_ && !colorSamplerActive_ &&
            !ocrOverlay_.UsesSplitWorkspace() &&
            !advancedPreviewHost_.AdvancedActive() && !advancedPreviewHost_.Browse2DActive();
        ctx.normalCurrentIsPdf = fasticc::IsPdfDocumentPath(CurrentSourcePath());
        return ctx;
    }

    fasticc::DeleteContext BuildCurrentDeleteContext() const noexcept {
        fasticc::DeleteContext ctx;
        ctx.compareTransferLeaseActive = compareTransferLeaseActive_;
        ctx.isTextEntryFocused = IsTextEntryFocused();

        ctx.splitActive = IsSplitMode();
        ctx.splitHasBoundaryTarget = SplitDeleteBoundaryTarget().has_value();
        ctx.collageActive = IsCollageMode();
        ctx.collageHasSelection = collageSession_.SelectedItem().has_value();

        ctx.thumbnailBrowserVisible = normalThumbnailBrowserState_.visible;
        ctx.thumbnailHasSelection = ThumbnailInputDeleteTarget().has_value();

        ctx.normalActive = (workspaceMode_ == WorkspaceMode::Normal);
        ctx.normalHasValidSource = !CurrentSourcePath().empty();
        const auto deleteDecision = CurrentOperationGate().CanDelete();
        ctx.normalCanDelete = deleteDecision.allowed ||
            deleteDecision.block == fasticc::OperationGateBlock::NativeRecycleUnavailable;

        ctx.isCompareVisual = IsCompareVisualMode();
        ctx.isChroma = IsChromaMode();
        ctx.sequenceActive = SequenceActive();
        ctx.editActive = editWorkspaceRuntime_.Active();
        ctx.pdfActive = pdfRuntime_.DocumentActive();
        ctx.advancedActive = advancedPreviewHost_.AdvancedActive() || advancedPreviewHost_.Browse2DActive();
        return ctx;
    }

    bool DispatchResolvedEscapeAction(fasticc::EscapeActionTarget target) {
        switch (target) {
            case fasticc::EscapeActionTarget::None: return false;
            case fasticc::EscapeActionTarget::ImeCancel: return true;
            case fasticc::EscapeActionTarget::ContextPopup:
                CloseContextPopup(); return true;
            case fasticc::EscapeActionTarget::ModeGuidancePopup:
                CloseModeGuidancePopup(); return true;
            case fasticc::EscapeActionTarget::RightGesture:
                CancelPointerInteraction(); EndPointerInteraction(); return true;
            case fasticc::EscapeActionTarget::OcrBoxSelection:
                if (ocrBoxDragging_) EndPointerInteraction();
                ocrBoxSelectionActive_ = false;
                ocrBoxDragging_ = false;
                InvalidateImageViewport();
                ShowToast(L"已取消框选识别");
                return true;
            case fasticc::EscapeActionTarget::ThumbnailSearch:
                HandleThumbnailSearchEscape(); return true;
            case fasticc::EscapeActionTarget::TextEntryBlur:
                if (SplitDimensionFocused()) {
                    splitControlEditPending_ = false;
                    SyncSplitControlsAfterSessionChange(true);
                }
                if (CollageDimensionFocused()) {
                    SyncCollageControlsAfterSessionChange(true);
                }
                SetFocus(hwnd_); return true;
            case fasticc::EscapeActionTarget::ColorSampler:
                ExitColorSampler(); return true;
            case fasticc::EscapeActionTarget::OcrWorkspace:
                CloseOcrWorkspace(); return true;
            case fasticc::EscapeActionTarget::PdfPageScrub:
                CancelPointerInteraction(); return true;
            case fasticc::EscapeActionTarget::PdfPageSelection:
                CancelPdfPageSelection(); return true;
            case fasticc::EscapeActionTarget::PdfSearch:
                ClosePdfSearchPanel(); return true;
            case fasticc::EscapeActionTarget::PdfWorkspace:
                return true;
            case fasticc::EscapeActionTarget::AdvancedPreviewExit:
                ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::Exit);
                return true;
            case fasticc::EscapeActionTarget::AdvancedBrowse2D:
                return true;
            case fasticc::EscapeActionTarget::QuickEditWorkspace:
                RequestExitEditWorkspace(); return true;
            case fasticc::EscapeActionTarget::EditCropSelection:
                if (!CurrentOperationGate().CanMutateImage().allowed) return true;
                if (IsEditorCanvasTransformDraftMode()) ResetEditorCanvasTransformState();
                else if (editorCanvasTransformDraft_ && cropDragMode_ == CropDragMode::None) ResetEditorCropDraft(false);
                else HandleCropEscape();
                return true;
            case fasticc::EscapeActionTarget::EditQuickCrop:
                if (!CurrentOperationGate().CanMutateImage().allowed) return true;
                if (QuickResizeInspectorVisible()) CancelQuickResize();
                else CancelEditorCrop();
                return true;
            case fasticc::EscapeActionTarget::EditTool:
                if (!CurrentOperationGate().CanMutateImage().allowed) return true;
                {
                    ScopedEditorLayoutRedraw redraw(this, !FullEditorVisible(), FullEditorVisible());
                    DeactivateEditorTool(EditorToolExitReason::Escape);
                    RefreshEditSessionPreview();
                    LayoutToolbarButtons();
                    UpdateToolbarState();
                    if (FullEditorVisible()) {
                        InvalidateRect(hwnd_, nullptr, FALSE);
                    } else {
                        InvalidateImageViewport();
                    }
                }
                if (FullEditorVisible()) {
                    for (HWND control : {editorToolAutoButton_, editorToolColorButton_, editorToolCropButton_,
                            editorToolMaskButton_, editorToolAnnotationButton_}) {
                        if (control && IsWindowVisible(control)) {
                            RedrawWindow(control, nullptr, nullptr, RDW_INVALIDATE | RDW_UPDATENOW);
                        }
                    }
                }
                return true;
            case fasticc::EscapeActionTarget::EditWorkspace:
                RequestExitEditWorkspace(); return true;
            case fasticc::EscapeActionTarget::SplitMode:
                CancelSplitMode(); return true;
            case fasticc::EscapeActionTarget::CollageMode:
                CancelCollageMode(); return true;
            case fasticc::EscapeActionTarget::RedactMode:
                RequestCancelRedactMode(); return true;
            case fasticc::EscapeActionTarget::CropMode:
                HandleCropEscape(); return true;
            case fasticc::EscapeActionTarget::ChromaPendingAction:
                CancelPendingChromaAction(); return true;
            case fasticc::EscapeActionTarget::ChromaMode:
                ExitChromaModeDiscard(); return true;
            case fasticc::EscapeActionTarget::CompressionBusy:
                CancelCompression();
                ShowToast(L"已取消压缩");
                return true;
            case fasticc::EscapeActionTarget::CompressionMode:
                CancelCompression(); return true;
            case fasticc::EscapeActionTarget::SequenceMode:
                SetSequencePreviewEnabled(false); return true;
            case fasticc::EscapeActionTarget::CompareMode:
                ExitCompareWorkspace(); return true;
            case fasticc::EscapeActionTarget::NormalOverscroll:
                ResetOverscrollRuntime(true);
                InvalidateImageViewport();
                return true;
            case fasticc::EscapeActionTarget::Fullscreen:
                ToggleFullscreen(); return true;
        }
        return false;
    }

    bool DispatchResolvedEnterAction(fasticc::EnterActionTarget target) {
        switch (target) {
            case fasticc::EnterActionTarget::None:
                return true;
            case fasticc::EnterActionTarget::TextEntry:
                if (SplitDimensionFocused()) RequestSplitRedetect();
                if (GetFocus() == collageRowsEdit_ || GetFocus() == collageColsEdit_) ApplyCollageGridDimensionInputs();
                else if (GetFocus() == collageOutputWidthEdit_) CommitCollageOutputDimension(true);
                else if (GetFocus() == collageOutputHeightEdit_) CommitCollageOutputDimension(false);
                return true;
            case fasticc::EnterActionTarget::ThumbnailBrowserOpen:
                HandleThumbnailKey(VK_RETURN);
                return true;
            case fasticc::EnterActionTarget::PdfDocumentOpen: {
                const std::wstring path = CurrentSourcePath();
                if (!path.empty()) EnterPdfDocument(path, 0u);
                return true;
            }
            case fasticc::EnterActionTarget::EditCropConfirm:
                if (!CurrentOperationGate().CanMutateImage().allowed) return true;
                if (IsEditorCanvasTransformDraftMode()) ConfirmEditorCanvasTransform();
                else ConfirmEditorCrop();
                return true;
            case fasticc::EnterActionTarget::SplitConfirm:
                ConfirmSplitExport();
                return true;
            case fasticc::EnterActionTarget::CollageConfirm:
                ConfirmCollageExport();
                return true;
            case fasticc::EnterActionTarget::RedactConfirm:
                ConfirmRedactMode();
                return true;
            case fasticc::EnterActionTarget::CropConfirm:
                ConfirmCrop();
                return true;
            case fasticc::EnterActionTarget::ChromaPendingConfirm:
                ConfirmPendingChromaAction();
                return true;
            case fasticc::EnterActionTarget::ChromaFinish:
                FinishChromaMode();
                return true;
        }
        return true;
    }

    void DispatchResolvedDeleteAction(fasticc::DeleteActionTarget target) {
        if (pendingThumbnailCompareRestore_ && normalThumbnailBrowserState_.visible && !IsTextEntryFocused()) {
            ShowToast(L"正在恢复选片状态"); return;
        }
        if (normalThumbnailBrowserState_.visible && normalThumbnailSelection_.size() > 1u &&
            !IsTextEntryFocused()) {
            ShowToast(L"当前支持逐张删除");
            return;
        }
        switch (target) {
            case fasticc::DeleteActionTarget::None:
                return;
            case fasticc::DeleteActionTarget::SplitBoundary:
                DeleteSplitBoundary();
                return;
            case fasticc::DeleteActionTarget::CollageSelection:
                DeleteSelectedCollageItem();
                return;
            case fasticc::DeleteActionTarget::ThumbnailSelection: {
                const auto thumbTarget = ThumbnailInputDeleteTarget();
                if (thumbTarget && CurrentOperationGate().CanDelete().allowed) {
                    pendingThumbnailDeletePresentation_ = ThumbnailDeletePresentation{
                        thumbTarget->path, ThumbnailCommittedDirectory(), thumbTarget->neighbor,
                        normalThumbnailCandidateRevision_};
                    if (!DeletePhotoAsset(thumbTarget->path, true, -1, CompareRole::Original, true)) {
                        pendingThumbnailDeletePresentation_.reset();
                    }
                } else if (thumbTarget) {
                    ShowToast(OperationGateReason(CurrentOperationGate().CanDelete().block));
                }
                return;
            }
            case fasticc::DeleteActionTarget::NormalCurrentFile:
                DeletePhotoAsset(CurrentSourcePath(), true);
                return;
        }
    }

    void HandlePdfKeyRoute(WPARAM key, bool control) {
        if (ocrOverlay_.UsesSplitWorkspace() && !ocrOverlay_.IsDocumentMode()) {
            if (ShortcutMatches(settings_.shortcutFit, key)) { ResetPdfZoomToFit(); return; }
            if (const short delta = KeyZoomDelta(key)) {
                ZoomPdfByWheel(delta, ViewportCenterPoint());
                return;
            }
            if (ShortcutMatches(settings_.shortcutFullscreen, key)) { ToggleFullscreen(); return; }
            // Single-page/selection OCR owns the current PDF page/result pair.
            // Do not let page navigation/search/open shortcuts desynchronize
            // the left page from the right OCR result. Document-text mode is
            // intentionally excluded above because it follows page changes.
            return;
        }
        if (pdfRuntime_.PageSelectionActive()) {
            if (control && key == 'A') {
                pdfRuntime_.SetAllPagesSelected(true);
                UpdateToolbarState(); InvalidateImageViewport(); return;
            }
            if (ShortcutMatchesWithControl(settings_.shortcutFirstItem, key, control) || key == VK_HOME) {
                pdfRuntime_.SetGalleryScrollRow(0); InvalidateImageViewport(); return;
            }
            if (ShortcutMatchesWithControl(settings_.shortcutLastItem, key, control) || key == VK_END) {
                const auto metrics = CurrentPdfGalleryMetrics();
                const int rows=static_cast<int>((pdfRuntime_.Document().PageCount()+metrics.columns-1u)/metrics.columns);
                pdfRuntime_.SetGalleryScrollRow(std::max(0,rows-metrics.visibleRows)); InvalidateImageViewport(); return;
            }
            return;
        }
        if (pdfRuntime_.HasUnsavedColorChange() && !pdfRuntime_.PageSelectionActive()) {
            if (ShortcutMatchesWithControl(settings_.shortcutSave, key, control)) {
                SaveCurrentEdits();
                return;
            }
            if (ShortcutMatchesWithControl(settings_.shortcutUndo, key, control)) {
                UndoLastEdit();
                return;
            }
        }
        if (ShortcutMatchesWithControl(settings_.shortcutFileDetails, key, control)) {
            ToggleDetailsPresentationFallback(key);
            return;
        }
        if (HandleConfiguredContextShortcut(key, fasticc::ShortcutContext::Pdf)) return;
        if (key == VK_LEFT || key == VK_UP || key == VK_PRIOR || key == VK_BACK) {
            const std::uint32_t page = PdfNavigationBasePage();
            if (page > 0u) RequestPdfPage(page - 1u); return;
        }
        if (key == VK_RIGHT || key == VK_DOWN || key == VK_NEXT || key == VK_SPACE) {
            const std::uint32_t page = PdfNavigationBasePage();
            if (page < pdfRuntime_.ReadingLastPage()) RequestPdfPage(page + 1u); return;
        }
        if (key == VK_HOME) { RequestPdfPage(0u); return; }
        if (key == VK_END && pdfRuntime_.Document().PageCount()) { RequestPdfPage(pdfRuntime_.ReadingLastPage()); return; }
        if (const short delta = KeyZoomDelta(key)) {
            ZoomPdfByWheel(delta, PdfZoomCursor());
            return;
        }
        return;
    }

    void HandleAdvancedPreview3DKeyRoute(WPARAM key, bool control) {
        const bool modelViewer =
            advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D;
        if (modelViewer) {
            // Model3D owns exactly one opened file. It is intentionally not
            // connected to Qiewer's image-folder navigation, matching PDF's
            // standalone document semantics. F/Esc/Ctrl+O/arrows/Home/End/
            // Page/Space are therefore swallowed instead of changing viewer.
            if (ShortcutMatchesWithControl(settings_.shortcutSave, key, control)) ShowToast(L"3D 模型浏览为只读模式");
            else if (ShortcutMatchesWithControl(settings_.shortcutModelRollHold, key, control)) BeginModelViewRollHold(key);
            else if (ShortcutMatchesWithControl(settings_.shortcutModelResetRoll, key, control)) {
                if (!navigationKeyAutoRepeat_) ResetModelViewRoll();
            } else if (ShortcutMatches(settings_.shortcutFit, key)) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::Fit);
            else if (ShortcutMatches(settings_.shortcutFullscreen, key)) ToggleFullscreen();
            else if (control && ((key >= '1' && key <= '7') || (key >= VK_NUMPAD1 && key <= VK_NUMPAD7))) {
                if (!navigationKeyAutoRepeat_) {
                    const UINT digit = (key >= '1' && key <= '7')
                        ? static_cast<UINT>(key - '1')
                        : static_cast<UINT>(key - VK_NUMPAD1);
                    const UINT menuId = kModelMaterialMenuFirst + digit;
                    if (contextPopupWindow_ && IsWindowVisible(contextPopupWindow_)) CloseContextPopup();
                    if (menuId == kModelMaterialMenuFirst && !advancedPreviewHost_.HasOriginalModelMaterial()) {
                        ShowToast(L"当前模型无原始材质", fasticc::UiToastKind::WarningOrError);
                    } else {
                        HandleModelMaterialCommand(menuId);
                    }
                }
            }
            else if (!control && key == '1') {
                if (!navigationKeyAutoRepeat_) HandleModelEnvironmentCommand(kModelEnvironmentMenuDefault);
            } else if (!control && key == '2') {
                if (!navigationKeyAutoRepeat_) HandleModelEnvironmentCommand(kModelEnvironmentMenuBlueSky);
            } else if (!control && key == '3') {
                if (!navigationKeyAutoRepeat_) HandleModelEnvironmentCommand(kModelEnvironmentMenuSunset);
            } else if (!control && key == '4') {
                if (!navigationKeyAutoRepeat_ && !modelStaticPreviewActive_ &&
                    advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D) {
                    ChoosePreviewEnvironmentFile();
                }
            }
            else HandleConfiguredContextShortcut(key, fasticc::ShortcutContext::Model3D);
            return;
        }
        if (HandleThumbnailKey(key)) return;
        if (ShortcutMatches(settings_.shortcutThumbnail, key)) {
            ExecuteShortcutAction(fasticc::ShortcutAction::ToggleThumbnailBrowser, key);
            return;
        }
        if (ShortcutMatches(settings_.shortcutPrevious, key) ||
            key == VK_LEFT || key == VK_PRIOR || key == VK_BACK) { Navigate(-1); return; }
        if (ShortcutMatches(settings_.shortcutNext, key) ||
            key == VK_RIGHT || key == VK_NEXT || key == VK_SPACE) { Navigate(1); return; }
        if (key == VK_HOME || key == VK_END) return;
        if (ShortcutMatchesWithControl(settings_.shortcutOpen, key, control)) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::Open);
        else if (ShortcutMatchesWithControl(settings_.shortcutSave, key, control)) ShowToast(L"高级预览为只读模式");
        else if (ShortcutMatchesWithControl(settings_.shortcutModelRollHold, key, control)) BeginModelViewRollHold(key);
        else if (ShortcutMatchesWithControl(settings_.shortcutModelResetRoll, key, control)) {
            if (!navigationKeyAutoRepeat_) ResetModelViewRoll();
        } else if (ShortcutMatches(settings_.shortcutFit, key)) ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::Fit);
        else if (!control && advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::PbrMaterial && key == '1') ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::ShapeSphere);
        else if (!control && advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::PbrMaterial && key == '2') ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::ShapePlane);
        else if (!control && advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::PbrMaterial && key == '3') ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::ShapeCube);
        else if (!control && advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::PbrMaterial && key == '4') ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand::ShapeCylinder);
        else if (ShortcutMatches(settings_.shortcutFullscreen, key)) ToggleFullscreen();
        return;
    }

    bool MatchesEditRedo(WPARAM key, bool control) const noexcept {
        if (ShortcutMatchesWithControl(settings_.shortcutRedo, key, control)) return true;
        const auto binding = CurrentShortcutBinding(key, control);
        return binding == fasticc::MakeShortcutBinding('Y', fasticc::kShortcutModifierCtrl) &&
            settings_.shortcutRedo == fasticc::MakeShortcutBinding('Z',
                fasticc::kShortcutModifierCtrl | fasticc::kShortcutModifierShift) &&
            fasticc::ResolveConfiguredShortcut(settings_, binding, fasticc::ShortcutContext::Edit) ==
                fasticc::ShortcutAction::None;
    }

    void HandleEditWorkspaceKeyRoute(WPARAM key, bool control) {
        // A commit-owned disk Undo intent outranks the cosmetic exit-key swallow.
        // Normal Save and quick C now share the same transaction authority.
        if (ShortcutMatchesWithControl(settings_.shortcutUndo, key, control) &&
            editCommitCoordinator_.Active() &&
            editCommitCoordinator_.ActiveRequest().undoPolicy == fasticc::EditCommitUndoPolicy::InstallDiskBoundary &&
            editCommitCoordinator_.ActiveRequest().exitPolicy == fasticc::EditCommitExitPolicy::ExitOnSuccess &&
            SamePath(editWorkspaceRuntime_.SourcePath(), editCommitCoordinator_.ActiveTicket().source.sourcePath)) {
            editCommitCoordinator_.RequestUndoAfterCommit();
            ShowToast(L"保存完成后立即撤销");
            // Never let the same keystroke fall through to live EditSession
            // undo after the disk commit transaction has claimed it.
            return;
        }
        // Once the exit visual starts, the edit transaction is already closing.
        // Other late edit keys are swallowed so no second in-session mutation
        // races the transaction-owned disk undo.
        if (editWorkspaceExitVisualActive_) {
            if (ShortcutMatches(settings_.shortcutFullscreen, key)) ToggleFullscreen();
            return;
        }
        // Reuse the shared difference module in Edit. Hold DifferencePreview
        // (D) shows the heatmap; EditToggleOriginal (Ctrl+H) toggles original/result
        // inspection without modifying edit state, history, dirty state, or pixels.
        if (ShortcutMatchesWithControl(settings_.shortcutEditToggleOriginal, key, control)) {
            if (editOriginalToggleKeyDown_) return;
            editOriginalToggleKeyDown_ = true;
            editOriginalActiveKey_ = key;
            ToggleEditOriginalInspection();
            return;
        }
        if (ShortcutMatchesWithControl(settings_.shortcutDifferencePreview, key, control)) {
            if (editDifferenceKeyDown_) return;
            editDifferenceKeyDown_ = true;
            editDifferenceActiveKey_ = key;
            if (!BeginEditDifferencePreview()) {
                ShowToast(L"当前编辑结果暂时无法生成差异热力图");
            }
            return;
        }
        // Disk save owns an immutable EditSession snapshot. While that snapshot
        // is being rendered/committed, do not allow keyboard-only edit commands
        // to move the live session past the submitted state. HWND controls are
        // already disabled by UpdateToolbarState(); this closes the keyboard
        // path as well. View-only inspection/fullscreen/zoom commands remain live.
        if (!CurrentOperationGate().CanMutateImage().allowed) {
            if (ShortcutMatches(settings_.shortcutFit, key)) { SetFitMode(); return; }
            if (ShortcutMatches(settings_.shortcutActual, key)) { SetActualSize(); return; }
            if (const short delta = KeyZoomDelta(key)) { StartSmoothZoom(delta, ViewportCenterPoint()); return; }
            if (ShortcutMatches(settings_.shortcutFullscreen, key)) { ToggleFullscreen(); return; }
            if (ShortcutMatchesWithControl(settings_.shortcutFileDetails, key, control)) {
                ToggleEditFileDetailsHud(key);
                return;
            }
            return;
        }
        if (MatchesEditRedo(key, control)) { RedoEditSessionState(); return; }
        if (ShortcutMatchesWithControl(settings_.shortcutUndo, key, control)) { UndoEditSessionState(); return; }
        if (ShortcutMatchesWithControl(settings_.shortcutSave, key, control)) {
            if (QuickResizeInspectorVisible()) ConfirmEditorCanvasTransform();
            else QueueInteractiveEditorSave(fasticc::EditCommitRequest::InteractiveSave());
            return;
        }
        if (ShortcutMatchesWithControl(settings_.shortcutQuickCrop, key, control)) {
            SelectEditTool(fasticc::EditTool::CropTransform);
            return;
        }
        if (ShortcutMatches(settings_.shortcutFit, key)) { SetFitMode(); return; }
        if (ShortcutMatches(settings_.shortcutActual, key)) { SetActualSize(); return; }
        if (ShortcutMatches(settings_.shortcutFullscreen, key)) { ToggleFullscreen(); return; }
        if (ShortcutMatchesWithControl(settings_.shortcutFileDetails, key, control)) {
            ToggleEditFileDetailsHud(key);
            return;
        }
        if (HandleConfiguredContextShortcut(key, fasticc::ShortcutContext::Edit)) return;
        // Editing is a self-contained session. No browser/global shortcut is
        // allowed to fall through (including F thumbnail browsing, delete,
        // open, compare, split, legacy edit shortcuts, etc.).
        return;
    }

    void HandleColorSamplerKeyRoute(WPARAM key) {
        if (ShortcutMatches(settings_.shortcutFit, key)) {
            if (IsCompareVisualMode()) {
                HideToolbarForViewportTransform();
                FitActiveComparePane();
                UpdateColorSampler(colorSamplerLastPoint_.x, colorSamplerLastPoint_.y);
            } else SetFitMode();
            return;
        }
        if (ShortcutMatches(settings_.shortcutActual, key)) {
            if (IsCompareVisualMode()) {
                ToggleCompareFitAndActual(std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1));
                UpdateColorSampler(colorSamplerLastPoint_.x, colorSamplerLastPoint_.y);
            } else SetActualSize();
            return;
        }
        if (ShortcutMatches(settings_.shortcutFullscreen, key)) { ToggleFullscreen(); return; }
        if (const short delta = KeyZoomDelta(key)) {
            POINT anchor = colorSamplerLastPoint_;
            if (IsCompareVisualMode()) ZoomCompare(delta, anchor);
            else StartSmoothZoom(delta, anchor);
            return;
        }
        // Sampling is modal for destructive/navigation shortcuts. Mouse wheel
        // zoom remains available via WM_MOUSEWHEEL.
        return;
    }

    void HandleOcrWorkspaceKeyRoute(WPARAM key) {
        if (ShortcutMatches(settings_.shortcutFit, key)) { SetFitMode(); return; }
        if (ShortcutMatches(settings_.shortcutActual, key)) { SetActualSize(); return; }
        if (const short delta = KeyZoomDelta(key)) {
            StartSmoothZoom(delta, ViewportCenterPoint()); return;
        }
        if (ShortcutMatches(settings_.shortcutFullscreen, key)) { ToggleFullscreen(); return; }
        if (HandleConfiguredContextShortcut(key, fasticc::ShortcutContext::Ocr)) return;
        // OCR owns the current image/result pair until explicitly closed.
        // Do not let F, Open, Save, Compare, Next/Previous or edit shortcuts
        // mutate the master source underneath the right-hand result pane.
        return;
    }

    void HandleSplitKeyRoute(WPARAM key, bool control) {
        if (ShortcutMatchesWithControl(settings_.shortcutDelete, key, control)) {
            DispatchResolvedDeleteAction(fasticc::ResolveDeleteTarget(BuildCurrentDeleteContext()));
        } else if (ShortcutMatchesWithControl(settings_.shortcutUndo, key, control)) {
            UndoSplitEdit();
        } else if (ShortcutMatchesWithControl(settings_.shortcutBlackWhitePreview, key, control)) {
            ToggleBlackWhitePreview();
        } else if (ShortcutMatches(settings_.shortcutFit, key)) {
            SetFitMode();
        } else if (ShortcutMatches(settings_.shortcutActual, key)) {
            SetActualSize();
        } else if (const short delta = KeyZoomDelta(key)) {
            StartSmoothZoom(delta, ViewportCenterPoint());
        } else if (ShortcutMatches(settings_.shortcutFullscreen, key)) {
            ToggleFullscreen();
        }
        return;
    }

    void HandleRedactKeyRoute(WPARAM key, bool control) {
        const bool undo = ShortcutMatchesWithControl(settings_.shortcutUndo, key, control);
        const bool redo = MatchesEditRedo(key, control);
        if (!undo && !redo) return;
        if (redactGestureActive_) { ClearRedactGesture(); return; }
        if (redo) {
            if (!redactSessionHadEdit_ || !redactSessionUsesDocument_ || !editWorkspaceRuntime_.Session().Active()) return;
            RedoEditSessionState();
            redactSessionApplied_ = editWorkspaceRuntime_.Session().CurrentHistoryNodeId() !=
                redactSessionHistoryStartNodeId_;
        } else UndoRedactSessionStep();
    }

    void HandleCropKeyRoute(WPARAM key, bool control) {
        if (ShortcutMatchesWithControl(settings_.shortcutUndo, key, control)) {
            if (cropDragMode_ != CropDragMode::None || cropHasSelection_) HandleCropEscape();
            else ShowToast(L"当前没有可撤销的裁剪框");
        }
        // Crop is a modal edit session. Do not let Ctrl+O/Save/Undo/Delete or
        // navigation mutate the source underneath the active selection.
        return;
    }

    void HandleChromaKeyRoute(WPARAM key) {
        // Chroma owns the session. Only viewport inspection/fullscreen/preview
        // keys are allowed through; reload/navigation/edit shortcuts never reach
        // the source while the temporary mask is active.
        if (ShortcutMatches(settings_.shortcutBlackWhitePreview, key)) ToggleBlackWhitePreview();
        else if (ShortcutMatches(settings_.shortcutFit, key)) SetFitMode();
        else if (ShortcutMatches(settings_.shortcutActual, key)) SetActualSize();
        else if (const short delta = KeyZoomDelta(key)) StartSmoothZoom(delta, ViewportCenterPoint());
        else if (ShortcutMatches(settings_.shortcutFullscreen, key)) ToggleFullscreen();
        return;
    }

    void HandleSequenceKeyRoute(WPARAM key) {
        if (HandleConfiguredContextShortcut(key, fasticc::ShortcutContext::Sequence)) return;
        if (key == VK_LEFT || key == VK_PRIOR || key == VK_BACK) { StepSequence(-1); return; }
        if (key == VK_RIGHT || key == VK_NEXT) { StepSequence(1); return; }
        if (key == VK_HOME) { TryShowSequenceFrame(0u, true); return; }
        if (key == VK_END && !sequenceSession_.Frames().empty()) {
            TryShowSequenceFrame(sequenceSession_.Frames().size() - 1u, true); return;
        }
        if (key == VK_SPACE) { ToggleSequencePlayback(); return; }
        if (const short delta = KeyZoomDelta(key)) StartSmoothZoom(delta, ViewportCenterPoint());
        // R/Delete/Open/Save/Undo and every other browse/edit key are owned
        // by normal browsing and are intentionally swallowed here.
        return;
    }

    void HandleAdvancedPreview2DKeyRoute(WPARAM key, bool control) {
        if (CurrentHdrBrowse2D()) {
            using Action = fasticc::ShortcutAction;
            const auto binding = CurrentShortcutBinding(key, control);
            auto action = fasticc::ResolveConfiguredShortcut(settings_, binding, fasticc::ShortcutContext::Normal);
            if (action == Action::None) action = fasticc::FixedShortcutFallback(binding, fasticc::ShortcutContext::Normal);
            switch (action) {
                case Action::Open: case Action::Copy: case Action::Fit: case Action::Actual:
                case Action::LockZoom:
                case Action::Fullscreen: case Action::Previous: case Action::Next:
                case Action::ToggleFileDetails: case Action::ToggleThumbnailBrowser: case Action::Reload:
                case Action::FirstItem: case Action::LastItem:
                    ExecuteShortcutAction(action, key);
                    return;
                case Action::Paste:
                    PasteClipboardIntoNormal();
                    return;
                default:
                    break;
            }
            if (!control && (key == VK_ADD || key == VK_OEM_PLUS || key == VK_SUBTRACT || key == VK_OEM_MINUS)) {
                StartSmoothZoom((key == VK_ADD || key == VK_OEM_PLUS) ? WHEEL_DELTA : -WHEEL_DELTA,
                    ViewportCenterPoint());
                return;
            }
        }
        if (ShortcutMatchesWithControl(settings_.shortcutOpen, key, control)) { OpenDialog(); return; }
        if (ShortcutMatchesWithControl(settings_.shortcutSave, key, control)) { ShowToast(L"HDR/TGA/DDS 二维预览为只读模式"); return; }
        if (ShortcutMatches(settings_.shortcutFit, key)) { advancedPreviewHost_.FitBrowse2D(); return; }
        if (ShortcutMatches(settings_.shortcutActual, key)) { advancedPreviewHost_.ActualBrowse2D(); return; }
        if (const short delta = KeyZoomDelta(key)) {
            advancedPreviewHost_.Zoom(static_cast<float>(delta)); return;
        }
        if (ShortcutMatches(settings_.shortcutFullscreen, key)) { ToggleFullscreen(); return; }

        // Passive Preview2D exposes only browse navigation after its own
        // viewport controls. Do not fall through into Normal edit/clipboard
        // shortcuts just because a navigation key was pressed.
        const bool configuredPrevious =
            ShortcutMatches(settings_.shortcutPrevious, key);
        const bool configuredNext =
            ShortcutMatches(settings_.shortcutNext, key);
        const bool configuredFirst =
            ShortcutMatchesWithControl(settings_.shortcutFirstItem, key, control);
        const bool configuredLast =
            ShortcutMatchesWithControl(settings_.shortcutLastItem, key, control);
        if (!configuredPrevious && !configuredNext && !configuredFirst && !configuredLast &&
            !IsBrowseNavigationKey(key) && key != VK_HOME && key != VK_END) return;

        const bool fixedPreviousAlias =
            key == VK_PRIOR || key == VK_BACK;
        const bool fixedNextAlias =
            key == VK_NEXT || key == VK_SPACE;
        if (configuredPrevious || configuredNext || fixedPreviousAlias || fixedNextAlias) {
            BeginBrowseKeyHold(key);
        }
        if (configuredPrevious) { Navigate(-1); return; }
        if (configuredNext) { Navigate(1); return; }
        if (configuredFirst) { NavigateToBoundaryImage(false); return; }
        if (configuredLast) { NavigateToBoundaryImage(true); return; }

        switch (key) {
            case VK_PRIOR:
            case VK_BACK:
                Navigate(-1);
                return;
            case VK_NEXT:
            case VK_SPACE:
                Navigate(1);
                return;
            case VK_HOME:
                NavigateToBoundaryImage(false);
                return;
            case VK_END:
                NavigateToBoundaryImage(true);
                return;
            default:
                return;
        }
    }

    void ZoomCompareFromKey(short delta) {
        const int pane = std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1);
        const auto rects = ComparePaneRects();
        const auto& rect = rects[static_cast<std::size_t>(pane)];
        const POINT center{static_cast<LONG>((rect.left + rect.right) * 0.5f),
            static_cast<LONG>((rect.top + rect.bottom) * 0.5f)};
        ZoomCompare(delta, center);
    }

    void HandleCompareKeyRoute(WPARAM key, bool control) {
        if (ShortcutMatchesWithControl(settings_.shortcutPaste, key, control)) {
            PasteClipboardIntoCompareAtCursor();
            return;
        }
        if (workspaceMode_ == WorkspaceMode::Compare &&
            compareSession_.Layout() == CompareLayout::SingleFlip) {
            if (ShortcutMatchesWithControl(settings_.shortcutCompareGroupPrev, key, control) ||
                key == VK_LEFT || key == VK_PRIOR || key == VK_BACK) {
                NavigateCompareSingleFlip(-1);
                return;
            }
            if (ShortcutMatchesWithControl(settings_.shortcutCompareGroupNext, key, control) ||
                key == VK_RIGHT || key == VK_NEXT || key == VK_SPACE) {
                NavigateCompareSingleFlip(1);
                return;
            }
        }
        if (ShortcutMatchesWithControl(settings_.shortcutCompareGroupPrev, key, control)) {
            NavigateCompareFamily(-1);
            return;
        }
        if (ShortcutMatchesWithControl(settings_.shortcutCompareGroupNext, key, control)) {
            NavigateCompareFamily(1);
            return;
        }
        if (ShortcutMatchesWithControl(settings_.shortcutBlackWhitePreview, key, control)) {
            ToggleBlackWhitePreview();
            return;
        }
        if (key == VK_LEFT || key == VK_RIGHT) {
            // Plain arrows move the original pane one file at a time; Ctrl uses
            // family navigation fallback when family shortcuts remain default.
            if (control) NavigateCompareFamily(key == VK_LEFT ? -1 : 1);
            else NavigateSingleComparePane(key == VK_LEFT ? -1 : 1);
            return;
        }
        if (ShortcutMatches(settings_.shortcutFit, key)) {
            HideToolbarForViewportTransform();
            FitActiveComparePane();
            InvalidateVisibleComparePanes();
        } else if (ShortcutMatches(settings_.shortcutActual, key)) {
            ToggleCompareFitAndActual(
                std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1));
            InvalidateVisibleComparePanes();
        } else if (const short delta = KeyZoomDelta(key)) {
            ZoomCompareFromKey(delta);
        } else if (ShortcutMatches(settings_.shortcutFullscreen, key)) {
            ToggleFullscreen();
        } else if (IsSingleImageCompareSession() &&
                   (key == VK_PRIOR || key == VK_NEXT || key == VK_BACK || key == VK_SPACE)) {
            const int direction =
                (key == VK_PRIOR || key == VK_BACK) ? -1 : 1;
            NavigateSingleComparePane(direction);
        }
        // Comparison is self-contained; every other key is swallowed.
    }

    void HandleNormalKeyRoute(WPARAM key, bool control) {
        if (ShortcutMatchesWithControl(settings_.shortcutPaste, key, control)) {
            PasteClipboardIntoNormal();
            return;
        }

        if (StandaloneAnimationActive()) {
            if (ShortcutMatchesWithControl(settings_.shortcutPlayPause, key, control)) { ToggleGifPlayback(); return; }
            if (ShortcutMatchesWithControl(settings_.shortcutStepFramePrev, key, control)) { StepGifFrame(-1); return; }
            if (ShortcutMatchesWithControl(settings_.shortcutStepFrameNext, key, control)) { StepGifFrame(1); return; }
        }

        const bool configuredPrevious =
            ShortcutMatches(settings_.shortcutPrevious, key);
        const bool configuredNext =
            ShortcutMatches(settings_.shortcutNext, key);
        const bool fixedPreviousAlias =
            key == VK_PRIOR || key == VK_BACK;
        const bool fixedNextAlias =
            key == VK_NEXT || key == VK_SPACE;
        if (configuredPrevious || configuredNext ||
            fixedPreviousAlias || fixedNextAlias) {
            BeginBrowseKeyHold(key);
        }
        if (configuredPrevious) { Navigate(-1); return; }
        if (configuredNext) { Navigate(1); return; }
        if (ShortcutMatchesWithControl(settings_.shortcutFirstItem, key, control)) { NavigateToBoundaryImage(false); return; }
        if (ShortcutMatchesWithControl(settings_.shortcutLastItem, key, control)) { NavigateToBoundaryImage(true); return; }
        if (ShortcutMatches(settings_.shortcutFit, key)) { SetFitMode(); return; }
        if (ShortcutMatches(settings_.shortcutActual, key)) { SetActualSize(); return; }
        if (ShortcutMatches(settings_.shortcutFullscreen, key)) {
            ToggleFullscreen();
            return;
        }
        if (const short delta = KeyZoomDelta(key)) {
            StartSmoothZoom(delta, ViewportCenterPoint());
            return;
        }
        if (ShortcutMatchesWithControl(settings_.shortcutReload, key, control)) {
            ReloadCurrentFromDisk();
            return;
        }

        switch (key) {
            case VK_PRIOR:
            case VK_BACK:
                Navigate(-1);
                return;
            case VK_NEXT:
                Navigate(1);
                return;
            case VK_SPACE:
                Navigate(1);
                return;
            case VK_HOME:
                NavigateToBoundaryImage(false);
                return;
            case VK_END:
                NavigateToBoundaryImage(true);
                return;
            case 'R':
                if (fasticc::FixedShortcutFallback(
                        CurrentShortcutBinding(key, control),
                        fasticc::ShortcutContext::Normal) ==
                    fasticc::ShortcutAction::Reload) {
                    ReloadCurrentFromDisk();
                }
                return;
            default:
                return;
        }
    }

    void HandleKey(WPARAM key) {
        if (key == VK_ESCAPE && IsRedactMode() && (redactGestureActive_ || editorAnnotationMoveActive_)) {
            CancelPointerInteraction();
            EndPointerInteraction();
            return;
        }
        if (key == VK_ESCAPE && fasticc::numeric_scrub::IsNumericScrubDragging(GetCapture())) {
            fasticc::numeric_scrub::CancelActiveNumericScrub(GetCapture());
            return;
        }
        const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (key == VK_TAB && !control && (GetKeyState(VK_MENU) & 0x8000) == 0 &&
            modeHelpButton_ && IsWindowVisible(modeHelpButton_) &&
            GetFocus() == hwnd_) {
            SetFocus(modeHelpButton_);
            return;
        }
        const auto routeOwner = fasticc::ResolveKeyRoute(
            BuildCurrentKeyRouteContext(), static_cast<unsigned int>(key), control);
        if (routeOwner == fasticc::KeyRouteOwner::Ignore) return;
        // Mode Help shortcut (F1 default) opens manual guidance (or dedicated
        // fallback dialog for QuickOverlay/OCR/AdvancedPreview); falls back to
        // F1 only when ModeHelp is unset and F1 is unbound elsewhere.
        if (routeOwner != fasticc::KeyRouteOwner::TextEntry &&
            routeOwner != fasticc::KeyRouteOwner::ContextPopup &&
            (ShortcutMatches(settings_.shortcutModeHelp, key) ||
             (key == VK_F1 && settings_.shortcutModeHelp == 0u && !AnyConfiguredShortcutMatches(key)))) {
            if (DispatchModeHelpCommand(routeOwner)) return;
        }
        if (routeOwner == fasticc::KeyRouteOwner::CompareMode ||
            routeOwner == fasticc::KeyRouteOwner::CompressionCompareMode) {
            POINT pointer{};
            if (GetCursorPos(&pointer) && ScreenToClient(hwnd_, &pointer))
                UpdateCompareActivePaneFromPointer(pointer.x, pointer.y);
        }

        // Context actions are resolved once at the entry boundary. They never
        // fall through into mode-specific key code and get reinterpreted again.
        if (key == VK_ESCAPE) {
            DispatchResolvedEscapeAction(fasticc::ResolveEscapeAction(BuildCurrentEscapeContext()));
            return;
        }
        if (key == VK_RETURN) {
            DispatchResolvedEnterAction(fasticc::ResolveEnterAction(BuildCurrentEnterContext()));
            return;
        }

        if (routeOwner == fasticc::KeyRouteOwner::TextEntry) return;
        if (routeOwner == fasticc::KeyRouteOwner::OcrBoxSelection) return;
        // DifferencePreview hold gesture works across both Compare and
        // CompressionCompare visual modes (and CompressionCompare accepts no
        // other navigation or sampling keys).
        if (IsCompareVisualMode() && ShortcutMatches(settings_.shortcutDifferencePreview, key)) {
            if (compareDifferenceKeyDown_) return;
            compareDifferenceKeyDown_ = true;
            compareDifferenceActiveKey_ = key;
            if (!BeginCompareDifferencePreview()) {
                ShowToast(L"差异预览需要至少两张已加载图片");
            }
            ScheduleNextCompareNativeWarmup();
            return;
        }
        if (routeOwner == fasticc::KeyRouteOwner::CompressionCompareMode) return;
        if (routeOwner == fasticc::KeyRouteOwner::Pdf) { HandlePdfKeyRoute(key, control); return; }

        if (routeOwner == fasticc::KeyRouteOwner::AdvancedPreview3D) { HandleAdvancedPreview3DKeyRoute(key, control); return; }

        if (routeOwner == fasticc::KeyRouteOwner::AdvancedPreview2D) {
            HandleAdvancedPreview2DKeyRoute(key, control);
            return;
        }

        if (routeOwner == fasticc::KeyRouteOwner::AiElementOrPsdQuick) return;

        if (routeOwner == fasticc::KeyRouteOwner::EditWorkspace) { HandleEditWorkspaceKeyRoute(key, control); return; }

        if (routeOwner == fasticc::KeyRouteOwner::ThumbnailBrowser) {
            HandleThumbnailKey(key);
            return;
        }

        // Ignore WM_KEYDOWN auto-repeat so holding the configured sampler key
        // cannot rapidly enter/exit the sampler. The latch is released by HandleKeyUp.
        if (ShortcutMatches(settings_.shortcutColorSampler, key) && !ThumbnailInputActive() &&
            (colorSamplerActive_ || routeOwner == fasticc::KeyRouteOwner::NormalMode ||
             routeOwner == fasticc::KeyRouteOwner::CompareMode)) {
            if (colorSamplerToggleKeyDown_) return;
            colorSamplerToggleKeyDown_ = true;
            colorSamplerActiveKey_ = key;
            if (colorSamplerActive_) ExitColorSampler();
            else ToggleColorSampler();
            return;
        }

        if (routeOwner == fasticc::KeyRouteOwner::ColorSampler) { HandleColorSamplerKeyRoute(key); return; }

        if (routeOwner == fasticc::KeyRouteOwner::NormalMode && CurrentBrowseContentIsModel()) {
            // The staged model card is already the entry surface of the standalone
            // 3D file viewer. Do not let ordinary image shortcuts escape to another
            // source before realtime D3D is realized on first interaction.
            if (ShortcutMatches(settings_.shortcutModelRollHold, key)) {
                BeginModelViewRollHold(key);
            } else if (ShortcutMatches(settings_.shortcutModelResetRoll, key)) {
                if (!navigationKeyAutoRepeat_) ResetModelViewRoll();
            } else if (ShortcutMatches(settings_.shortcutFit, key)) {
                ActivateModelRealtimeFromInteraction(qiewer::preview::PreviewCommand::Fit);
            } else if (const short delta = KeyZoomDelta(key)) {
                ActivateModelRealtimeFromInteraction(std::nullopt, static_cast<float>(delta));
            } else if (ShortcutMatches(settings_.shortcutFullscreen, key)) {
                ToggleFullscreen();
            } else if (ShortcutMatches(settings_.shortcutFileDetails, key)) {
                ToggleDetailsPresentationFallback(key);
            }
            return;
        }

        if (routeOwner == fasticc::KeyRouteOwner::OcrWorkspace) { HandleOcrWorkspaceKeyRoute(key); return; }

        if (HandleConfiguredBrowseShortcut(key, routeOwner)) return;
        if (routeOwner == fasticc::KeyRouteOwner::NormalMode ||
            routeOwner == fasticc::KeyRouteOwner::CompareMode) {
            const auto fallbackContext = routeOwner == fasticc::KeyRouteOwner::CompareMode
                ? fasticc::ShortcutContext::Compare : fasticc::ShortcutContext::Normal;
            const auto fallback =
                fasticc::FixedShortcutFallback(CurrentShortcutBinding(key), fallbackContext);
            using Action = fasticc::ShortcutAction;
            if (routeOwner == fasticc::KeyRouteOwner::NormalMode &&
                (fallback == Action::Reload || fallback == Action::ColorSampler)) {
                ExecuteShortcutAction(fallback, key);
                return;
            }
        }

        if (ShortcutMatches(settings_.shortcutBlackWhitePreview, key)) {
            if (routeOwner == fasticc::KeyRouteOwner::NormalMode ||
                routeOwner == fasticc::KeyRouteOwner::CompareMode ||
                routeOwner == fasticc::KeyRouteOwner::SplitMode ||
                routeOwner == fasticc::KeyRouteOwner::ChromaMode) {
                ToggleBlackWhitePreview();
            }
            return;
        }
        if (ShortcutMatches(settings_.shortcutInvert, key)) {
            if (routeOwner == fasticc::KeyRouteOwner::NormalMode) {
                InvertCurrentImage();
            } else {
                ShowToast(L"请先退出当前模式，再执行反相");
            }
            return;
        }

        if (routeOwner == fasticc::KeyRouteOwner::SplitMode) { HandleSplitKeyRoute(key, control); return; }

        if (routeOwner == fasticc::KeyRouteOwner::CollageMode) { HandleCollageKeyRoute(key, control); return; }

        if (routeOwner == fasticc::KeyRouteOwner::RedactMode) { HandleRedactKeyRoute(key, control); return; }

        if (routeOwner == fasticc::KeyRouteOwner::CropMode) { HandleCropKeyRoute(key, control); return; }

        if (ShortcutMatches(settings_.shortcutCopy, key)) {
            if (routeOwner == fasticc::KeyRouteOwner::NormalMode) CopyCurrentImageToClipboard();
            return;
        }

        if (routeOwner == fasticc::KeyRouteOwner::ChromaMode &&
            ShortcutMatchesWithControl(settings_.shortcutUndo, key, control)) {
            UndoChromaSessionStep();
            return;
        }

        if (BlockGlobalShortcutForOwner(key, routeOwner)) return;
        if (ShortcutMatches(settings_.shortcutOpen, key)) { OpenDialog(); return; }
        if (ShortcutMatches(settings_.shortcutSave, key)) { SaveCurrentEdits(); return; }
        if (ShortcutMatches(settings_.shortcutRedo, key)) { RedoLastEdit(); return; }
        if (ShortcutMatches(settings_.shortcutUndo, key)) { UndoLastEdit(); return; }

        if (routeOwner == fasticc::KeyRouteOwner::ChromaMode) { HandleChromaKeyRoute(key); return; }

        if (routeOwner == fasticc::KeyRouteOwner::SequenceMode) { HandleSequenceKeyRoute(key); return; }

        if (routeOwner == fasticc::KeyRouteOwner::CompareMode) {
            HandleCompareKeyRoute(key, control);
            return;
        }

        if (routeOwner == fasticc::KeyRouteOwner::NormalMode) {
            HandleNormalKeyRoute(key, control);
            return;
        }
    }

    void StartClearCachesAsync(HWND requester) {
        if (shuttingDown_.load(std::memory_order_acquire)) return;
        if (cacheClearBusy_.exchange(true)) {
            ShowToast(L"正在清理浏览缓存…");
            return;
        }
        // In-memory resources are UI-owned. Disk cache deletion is tracked by
        // auxiliaryThreads_ so shutdown can cancel/join the operation instead of
        // leaving a detached thread capable of posting to a recycled HWND.
        ClearAllMemoryCaches(true);
        ShowToast(L"正在清理浏览缓存…");
        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back([this, requester]() {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                const bool ok = fasticc::ClearRawPreviewCache();
                if (shuttingDown_.load(std::memory_order_acquire)) return;
                const HWND owner = hwnd_;
                if (owner && IsWindow(owner)) {
                    PostMessageW(owner, kMessageCacheClearReady, ok ? 1u : 0u,
                        reinterpret_cast<LPARAM>(requester));
                } else {
                    cacheClearBusy_.store(false, std::memory_order_release);
                }
            });
        } catch (...) {
            cacheClearBusy_.store(false);
            if (requester && IsWindow(requester)) {
                PostMessageW(requester, fasticc::kSettingsCacheClearCompleted, 0, 0);
            }
            ShowToast(L"无法启动缓存清理任务", fasticc::UiToastKind::WarningOrError);
        }
    }

    void ClearAllMemoryCaches(bool reloadCurrent) {
        imageCache_.AdvancePrefetchEpoch();
        imageCache_.ClearCpuAndPrefetchBookkeepingForContextChange();
        {
            std::lock_guard<std::mutex> lock(rawFailureMutex_);
            rawFailureCache_.clear();
            rawFullUnavailable_.clear();
        }
        ClearThumbnailBitmaps();
        ClearThumbnailImageCache();
        ClearGpuFrameCache();
        temporaryGroupRuntime_.ClearFallbackImages();
        temporaryGroupRuntime_.ClearSourceFingerprints();
        ++animationColorWindowGeneration_;
        animationDisplayCacheOwner_.reset();
        animationDisplayFrameCache_.clear();
        animationDisplayFrameLru_.clear();
        blackWhiteFrameScratch_.clear();
        if (reloadCurrent && !files_.empty()) {
            if (currentImage_ &&
                (!currentImage_->srgbPixels.empty() || !currentImage_->displayPixels.empty())) {
                ReloadBitmapsAfterDeviceLoss();
                QueueAdjacentPrefetch();
            } else {
                LoadCurrent();
            }
        }
    }

    void MaintainCachesAfterAcceptedSettings(bool clearMemoryCache) {
        if (clearMemoryCache) {
            if (ControlledGuiValidationMode()) controlledCacheClearBranchEntered_ = true;
            StartClearCachesAsync(nullptr);
            return;
        }

        // ImageCacheRuntime owns the cache mutex.  Keep this production entry
        // point lock-free at the caller so settings confirmation cannot
        // recursively acquire the non-recursive cache mutex.
        TrimCacheLocked();
        TrimGpuFrameCache();
        if (SequenceActive()) {
            ResetSequenceBufferUiState();
            QueueSequencePrefetch(sequenceSession_.Cursor());
            UploadSequenceFramesToGpu(8);
            if (sequenceSession_.Playing()) {
                StartSequenceTimer();
            }
        } else {
            QueueAdjacentPrefetch();
        }
    }

    void RefreshRawJpegGroupBrowseProjection() {
        // Settings changes made from either workspace request one derived
        // projection refresh.  Sequence keeps this bit pending because its
        // frame catalog remains the live owner; Normal consumes it only after
        // the existing folder scan has actually been accepted.
        folderBrowse_.RequestRawJpegGroupProjectionRefresh();
        folderBrowse_.ClearRawJpegGroupProjection();
        if (workspaceMode_ == WorkspaceMode::Normal && !files_.empty() && currentIndex_ < files_.size() &&
            !CurrentFileUsesStandaloneViewer()) {
            const std::wstring requestedPath = CurrentSourcePath();
            // Folder result acceptance is path-authoritative. Bind the pending
            // path before QueueFolderScan starts a new generation so a settings
            // toggle cannot leave its completed projection rejected as stale.
            folderBrowse_.SetPendingFolderPath(requestedPath);
            QueueFolderScan(requestedPath, folderBrowse_.NextScanGeneration(), true, false);
            // QueueFolderScan clears FolderScanPending again when its worker
            // cannot be started.  Preserve the request in that case so a
            // later Normal transition can retry it.
            if (folderBrowse_.FolderScanPending()) {
                folderBrowse_.ConsumeRawJpegGroupProjectionRefresh();
            }
        }
    }

    void MaybeShowRawJpegPreviewNotice() {
        if (rawJpegPreviewNoticePath_.empty() || settingsDialogOpen_ || shuttingDown_.load()) return;
        const std::wstring path = std::exchange(rawJpegPreviewNoticePath_, {});
        if (settings_.rawJpegPreviewNoticeShown || !settings_.openPreferredRawJpegMember ||
            workspaceMode_ != WorkspaceMode::Normal || !currentImageMatchesSource_ ||
            !SamePath(path, CurrentSourcePath()) || !SamePath(path, displayedSourceIdentityPath_) ||
            !fasticc::ClaimRawJpegPreviewNotice(settings_)) return;

        constexpr TASKDIALOG_BUTTON buttons[] = {
            {IDOK, L"确定"},
            {100, L"取消自动切换"},
        };
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.hwndParent = hwnd_;
        config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW;
        config.pszWindowTitle = L"Qiewer";
        config.pszMainInstruction = L"正在预览与 RAW 同名的 JPG";
        const std::wstring switchKey = fasticc::OnboardingKeyLabel(settings_, fasticc::ShortcutAction::SwitchRawJpeg);
        const std::wstring rawNoticeContent =
            L"Qiewer 会优先预览同一文件夹里的同名 JPG。\n"
            L"关闭自动选用后，打开哪个文件就显示哪个文件。"
            L"你仍可点击文件信息里的格式标签原地切换 RAW 和 JPG。" +
            (switchKey.empty() ? std::wstring{} : L"也可按 " + switchKey + L" 键切换。");
        config.pszContent = rawNoticeContent.c_str();
        config.cButtons = static_cast<UINT>(std::size(buttons));
        config.pButtons = buttons;
        config.nDefaultButton = IDOK;
        int pressed = 0;
        if (SUCCEEDED(TaskDialogIndirect(&config, &pressed, nullptr, nullptr)) &&
            pressed == buttons[1].nButtonID && !shuttingDown_.load()) {
            OpenSettings(fasticc::OcrConfigFocus::None, true);
        }
    }

    void OpenSettings(fasticc::OcrConfigFocus focus = fasticc::OcrConfigFocus::None,
        bool focusRawJpegOpen = false) {
        // Editor discovery is always asynchronous. Opening Settings must never
        // block the UI on registry/Program Files probing. If discovery completes
        // while the modal dialog is open, the result is merged after it closes.
        const bool previousAutoFit = settings_.autoFit;
        const bool previousUiAnimations = settings_.uiAnimations;
        const bool previousRawJpegGroups = settings_.rawJpegGroupBrowse;
        const bool restoreToolbarHidden = toolbarAutoHideProgress_ >= 0.5f ||
            toolbarAutoHideTarget_ >= 0.5f;
        settingsDialogOpen_ = true;
        const fasticc::SettingsDialogResult result = fasticc::ShowSettingsDialog(
            hwnd_,
            instance_,
            settings_,
            focus,
            focus != fasticc::OcrConfigFocus::None
                ? fasticc::SettingsSection::EditingOcr
                : (focusRawJpegOpen ? fasticc::SettingsSection::FilesSystem
                    : fasticc::SettingsSection::General),
            focusRawJpegOpen);
        settingsDialogOpen_ = false;
        if (result.onboardingReset) {
            settings_.onboardingWelcomeVersion = 0u;
            settings_.onboardingModeTipsMask = 0u;
            onboardingSessionDismissedMask_ = 0u;
            onboardingTipActive_ = false;
            onboardingTipShownAtMs_ = 0u;
            onboardingTipCardRect_ = onboardingTipAckRect_ = D2D1::RectF();
            onboardingTipAckHovered_ = false;
            onboardingTipSuppressDuringF1_ = false;
            startupOnboardingScheduled_ = false;
            SyncAdvancedPreviewToolbarOcclusion();
            InvalidateImageViewport();
        }
        if (!rawJpegPreviewNoticePath_.empty() && !firstDrawPending_)
            PostMessageW(hwnd_, kMessageRawJpegPreviewNotice, 0, 0);
        SetToolbarAutoHideStateImmediate(restoreToolbarHidden, false);
        ApplyDeferredEditorDetection();
        if (result.accepted) {
            if (!settings_.showModeHelpButton) {
                CloseModeGuidancePopup();
            }
        }
        if (!result.accepted && !result.clearMemoryCache) {
            return;
        }
        if (result.accepted && previousRawJpegGroups != settings_.rawJpegGroupBrowse) {
            RefreshRawJpegGroupBrowseProjection();
        }
        if (result.accepted) ocrController_.InvalidateConfiguration();
        imageCache_.MaximumCacheBytes().store(fasticc::runtime::kMaximumCacheMegabytes * 1024u * 1024u);
        UpdateResourceBudgetQuotas();
        rawBackgroundTimeoutMs_.store(fasticc::runtime::kRawBackgroundTimeoutMs);
        rawForegroundTimeoutMs_.store(fasticc::runtime::kRawForegroundTimeoutMs);
        rawCacheBytes_.store(fasticc::runtime::kRawCacheMegabytes * 1024u * 1024u);
        rawPrefetchAhead_.store(fasticc::runtime::kRawPrefetchAhead);
        if (!SequenceActive()) {
            sequenceSession_.SetFps(settings_.lastSequenceFps);
            sequenceSession_.BeginFpsControlUpdate();
            SetControlTextIfChanged(fpsEdit_, std::to_wstring(sequenceSession_.Fps()));
            sequenceSession_.EndFpsControlUpdate();
        }
        MaintainCachesAfterAcceptedSettings(result.clearMemoryCache);
        if (result.accepted && previousAutoFit != settings_.autoFit &&
            currentImage_ && !IsCompareVisualMode() && !SequenceActive()) {
            ApplyConfiguredInitialView();
        }
        if (result.accepted && previousUiAnimations && !settings_.uiAnimations) {
            SnapAllUiMotionToFinal();
        }
        UpdateToolbarState();
        if (result.accepted) ScheduleToolbarAutoHideAfterIdle(true);
        if (sequenceLoopButton_) InvalidateRect(sequenceLoopButton_, nullptr, FALSE);
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }


    enum class SessionUnsavedEditsDefault : std::uint8_t {
        Ask,
        Save,
        Discard
    };

    int PromptUnsavedEditsChoice(const wchar_t* mainInstruction, const wchar_t* content,
        const wchar_t* saveLabel, const wchar_t* discardLabel, const wchar_t* cancelLabel,
        bool& rememberForSession) {
        rememberForSession = false;
        if (sessionUnsavedEditsDefault_ == SessionUnsavedEditsDefault::Save) return IDYES;
        if (sessionUnsavedEditsDefault_ == SessionUnsavedEditsDefault::Discard) return IDNO;
        const TASKDIALOG_BUTTON buttons[] = {
            {IDYES, saveLabel},
            {IDNO, discardLabel},
            {IDCANCEL, cancelLabel}
        };
        TASKDIALOGCONFIG config{};
        config.cbSize = sizeof(config);
        config.hwndParent = hwnd_;
        config.dwFlags = TDF_POSITION_RELATIVE_TO_WINDOW | TDF_ALLOW_DIALOG_CANCELLATION;
        config.pszMainIcon = TD_WARNING_ICON;
        config.pszWindowTitle = L"Qiewer";
        config.pszMainInstruction = mainInstruction;
        config.pszContent = content;
        config.cButtons = static_cast<UINT>(std::size(buttons));
        config.pButtons = buttons;
        config.nDefaultButton = IDYES;
        config.pszVerificationText = L"程序退出前不再提醒";
        int choice = IDCANCEL;
        BOOL checked = FALSE;
        if (ControlledGuiValidationMode() && !controlledUnsavedEditsPrompt_ &&
            gControlledFileSafetyDialogCapture) {
            fasticc::AppendDiagnosticLog(L"FILE_SAFETY_DIALOG",
                content ? content : (mainInstruction ? mainInstruction : L""));
            return IDCANCEL;
        }
        const HRESULT hr = ControlledGuiValidationMode() && controlledUnsavedEditsPrompt_
            ? controlledUnsavedEditsPrompt_(choice, checked)
            : TaskDialogIndirect(&config, &choice, nullptr, &checked);
        if (FAILED(hr)) return IDCANCEL;
        rememberForSession = checked != FALSE;
        return choice;
    }

    std::wstring CurrentUnsavedEditsPromptSummary() const {
        if (pdfRuntime_.DocumentActive() && pdfRuntime_.HasUnsavedColorChange()) {
            return pdfRuntime_.CurrentImageColorMode() == fasticc::PdfImageColorMode::Cmyk
                ? L"PDF 内图片已转换为 CMYK，尚未保存。"
                : L"PDF 内图片已转换为 RGB，尚未保存。";
        }
        if (editWorkspaceRuntime_.Session().Active() &&
            editWorkspaceRuntime_.Session().HasUnsavedChanges()) {
            const std::wstring summary = fasticc::FormatUnsavedEditsSummary(
                editWorkspaceRuntime_.Session().State(),
                editWorkspaceRuntime_.Session().SavedState());
            if (!summary.empty()) return summary;
        }
        return L"当前图片有未保存的修改。";
    }

    bool ConfirmSaveOrDiscardEdits() {
        if (IsChromaMode()) {
            if (HasPendingChromaAction()) CancelPendingChromaAction();
            FinishChromaMode();
        }
        if (!dirty_) return true;
        // An explicitly submitted browse save already covers these edits. Let
        // navigation detach it without asking the user to submit it again.
        const auto& session = editWorkspaceRuntime_.Session();
        const auto& ticket = editCommitCoordinator_.ActiveTicket();
        const auto& source = editWorkspaceRuntime_.SourcePath();
        const auto& identity = editWorkspaceRuntime_.SourceIdentity();
        if (!editWorkspaceRuntime_.Active() && session.Active() && ticket.Valid() &&
            ticket.request.postAction.kind == fasticc::EditCommitPostActionKind::None &&
            SamePath(CurrentSourcePath(), source) &&
            ticket.source.MatchesFile(source, identity)) {
            const auto queued = recipeSave_.CurrentSubmissionAuthority(
                source, session.Revision(), identity.logicalPathKey);
            if (queued && ticket.source.MatchesSubmission(
                    queued->generation, session.Revision(), source)) return true;
        }
        if (settings_.autoSaveEdits) {
            if (IsCompareVisualMode()) ToggleCompareMode();
            return SaveCurrentEdits(fasticc::ViewerSaveRequest{false, {}});
        }
        const bool rememberedSessionChoice = sessionUnsavedEditsDefault_ != SessionUnsavedEditsDefault::Ask;
        const auto viewGeneration = imageLoad_.CurrentGeneration();
        bool rememberForSession = false;
        const std::wstring summary = CurrentUnsavedEditsPromptSummary();
        const int choice = PromptUnsavedEditsChoice(
            L"当前图片有未保存的修改",
            summary.c_str(),
            L"保存", L"放弃修改", L"取消",
            rememberForSession);
        if (choice == IDCANCEL || choice == 0 || viewGeneration != imageLoad_.CurrentGeneration()) return false;
        if (choice == IDYES) {
            if (IsCompareVisualMode()) ToggleCompareMode();
            const bool saved = SaveCurrentEdits(fasticc::ViewerSaveRequest{!rememberedSessionChoice, {}});
            if (saved && rememberForSession) sessionUnsavedEditsDefault_ = SessionUnsavedEditsDefault::Save;
            return saved;
        }
        if (choice == IDNO) {
            if (rememberForSession) sessionUnsavedEditsDefault_ = SessionUnsavedEditsDefault::Discard;
            return true;
        }
        return false;
    }

    bool ConfirmBrowseNavigationTarget(std::size_t& target) {
        if (target >= files_.size() || target == currentIndex_) return false;
        if (!dirty_) return ConfirmSaveOrDiscardEdits();

        const auto targetPath = files_[target];
        const auto openGeneration = folderBrowse_.CurrentInitialPathGeneration();
        const auto viewGeneration = imageLoad_.CurrentGeneration();
        if (!ConfirmSaveOrDiscardEdits()) return false;
        // A modal confirmation can dispatch a directory reconciliation or a
        // newer Open. Never navigate by an index from the old projection.
        if (openGeneration != folderBrowse_.CurrentInitialPathGeneration() ||
            viewGeneration != imageLoad_.CurrentGeneration() ||
            !CurrentOperationGate().CanNavigate().allowed) return false;
        const auto acceptedIndex = NavigationIndexForPath(targetPath);
        if (!acceptedIndex || *acceptedIndex == currentIndex_) return false;
        target = *acceptedIndex;
        return true;
    }

    LogicalPathKey ThumbnailAssetKey(const std::wstring& path) const {
        const std::filesystem::path value(path);
        return LogicalCacheKey((value.parent_path() / value.stem()).wstring());
    }

    void InvalidateThumbnailPath(const std::wstring& path) {
        if (path.empty()) return;
        const LogicalPathKey assetKey = ThumbnailAssetKey(path);
        for (auto it = thumbnailBitmaps_.begin(); it != thumbnailBitmaps_.end();) {
            if (it->first == LogicalCacheKey(path) || ThumbnailAssetKey(it->first.DisplayPath()) == assetKey) {
                SafeRelease(it->second.bitmap);
                it = thumbnailBitmaps_.erase(it);
            } else {
                ++it;
            }
        }
        UpdateThumbnailBitmapBytesFromList();
        InvalidateThumbnailImages({LogicalCacheKey(path)}, {assetKey});
    }

    void InvalidateCachedPaths(
        const std::vector<std::wstring>& paths,
        bool advanceGlobalPrefetchEpoch = true) {
        if (paths.empty()) return;
        std::unordered_set<LogicalPathKey> pathKeys;
        std::unordered_set<LogicalPathKey> assetKeys;
        pathKeys.reserve(paths.size() * 2u + 1u);
        assetKeys.reserve(paths.size() * 2u + 1u);
        for (const std::wstring& path : paths) {
            if (path.empty()) continue;
            pathKeys.insert(LogicalCacheKey(path));
            assetKeys.insert(ThumbnailAssetKey(path));
        }
        if (pathKeys.empty()) return;
        // A RAW viewport alias may share the exact decoded JPG payload. Evict the
        // derived RAW cache entry when its sibling JPG changes, but do not
        // invalidate the unchanged RAW file identity itself.
        std::unordered_set<LogicalPathKey> cachePathKeys = pathKeys;
        for (const std::wstring& path : paths) {
            const std::wstring rawAlias = RawAliasForRasterPath(path);
            if (!rawAlias.empty()) cachePathKeys.insert(LogicalCacheKey(rawAlias));
            const std::wstring jpegSource = RawViewportJpegCompanionPath(path);
            if (!jpegSource.empty()) cachePathKeys.insert(LogicalCacheKey(jpegSource));
        }
        imageCache_.AdvancePathInvalidationRevisions(cachePathKeys);
        if (advanceGlobalPrefetchEpoch) imageCache_.AdvancePrefetchEpoch();
        for (const auto& key : pathKeys) folderBrowse_.InvalidateFolderIdentity(key);
        const auto pathMatches = [&](const LogicalPathKey& candidate) {
            return cachePathKeys.find(candidate) != cachePathKeys.end();
        };
        const auto thumbnailMatches = [&](const LogicalPathKey& candidate) {
            return pathMatches(candidate) || assetKeys.find(ThumbnailAssetKey(candidate.DisplayPath())) != assetKeys.end();
        };

        // One pass per cache, regardless of how many files changed. Refresh used to
        // perform a complete cache walk once per changed path, which produced a
        // visible UI-thread stall exactly when the background scan completed.
        for (auto it = thumbnailBitmaps_.begin(); it != thumbnailBitmaps_.end();) {
            if (thumbnailMatches(it->first)) {
                SafeRelease(it->second.bitmap);
                it = thumbnailBitmaps_.erase(it);
            } else {
                ++it;
            }
        }
        UpdateThumbnailBitmapBytesFromList();

        const fasticc::GpuEvictionResult removedGpuFrames = imageCache_.EraseGpuFramesIf(
            [&](const LogicalPathKey& path, const GpuFrameEntry&) { return pathMatches(path); },
            [](ID2D1Bitmap* bitmap) { SafeRelease(bitmap); });
        if (removedGpuFrames.Any()) {
            sequenceSession_.RemoveGpuReadyFrames(removedGpuFrames.removedReadySequenceFrames);
        }

        InvalidateThumbnailImages(cachePathKeys, assetKeys);
        // Epoch retirement precedes erasure; guarded CPU/thumbnail stores
        // cannot republish an old producer after invalidation.
        imageCache_.InvalidateCpuPaths(pathMatches);
        for (const auto& path : paths) {
            pdfRuntime_.InvalidateInactiveRecord(path);
            advancedPreviewHost_.InvalidateRetained2D(path);
        }
    }

    void InvalidateCachedPath(const std::wstring& path) {
        if (path.empty()) return;
        InvalidateCachedPaths(std::vector<std::wstring>{path});
    }

    void ReloadCurrentFromDisk() {
        if (CaptureControlledInputAction(L"Reload")) return;
        if (workspaceMode_ != WorkspaceMode::Normal || SequenceActive()) {
            ShowToast(L"请先完成或退出当前模式，再重新载入");
            return;
        }
        if (clipboardPasteBusy_) {
            ShowToast(L"正在粘贴剪贴板图片，请稍候");
            return;
        }
        if (pdfRuntime_.DocumentActive()) {
            pdfRuntime_.InvalidateInactiveRecord(CurrentSourcePath());
        }
        if (files_.empty() || currentIndex_ >= files_.size()) return;
        if (!ConfirmSaveOrDiscardEdits()) return;
        const std::wstring path = files_[currentIndex_];
        ResetEditSession();
        InvalidateCachedPath(path);
        LoadCurrent();
    }

    void ReloadBitmapsAfterDeviceLoss() {
        for (auto& item : runningImagePanelWindows_) item.previewBitmap.reset();
        if (FAILED(EnsureRenderTarget())) {
            SetErrorTitle(L"显示初始化失败");
            return;
        }
        if (IsCompareVisualMode()) {
            for (std::size_t pane = 0; pane < compareSession_.PaneImage().size(); ++pane) {
                ReleaseComparePanePresentation(pane);
                SafeRelease(compareSession_.InteractiveProxyBitmap()[pane]);
                SafeRelease(compareDifferenceBitmap_[pane]);
                if (compareSession_.PaneImage()[pane]) {
                    ID2D1Bitmap* paneBitmap = nullptr;
                    D2dTiledPresentation paneTiledPresentation;
                    if (SUCCEEDED(PrepareD2dPresentation(
                            compareSession_.PaneImage()[pane], &paneBitmap, paneTiledPresentation)) &&
                        paneBitmap) {
                        compareSession_.PaneBitmap()[pane] = paneBitmap;
                        compareTiledPresentation_[pane] = std::move(paneTiledPresentation);
                    }
                }
                if (compareDifferencePreviewActive_ && compareDifferenceImage_[pane]) {
                    CreateDifferenceBitmap(*compareDifferenceImage_[pane], &compareDifferenceBitmap_[pane]);
                }
                if (compareSession_.InteractiveProxyImage()[pane]) {
                    if (compareSession_.PaneImage()[pane] == compareSession_.InteractiveProxyImage()[pane] &&
                        compareSession_.PaneBitmap()[pane]) {
                        compareSession_.InteractiveProxyBitmap()[pane] = compareSession_.PaneBitmap()[pane];
                        compareSession_.InteractiveProxyBitmap()[pane]->AddRef();
                    } else {
                        CreateBitmapForImage(
                            compareSession_.InteractiveProxyImage()[pane],
                            &compareSession_.InteractiveProxyBitmap()[pane]);
                    }
                }
            }
        }
        const bool hasPixels = currentImage_ &&
            (!currentImage_->srgbPixels.empty() || !currentImage_->displayPixels.empty());
        if (!hasPixels) {
            LoadCurrent();
            return;
        }
        ReleaseCurrentImagePresentation();
        if (FAILED(RecreateD2DBitmap())) {
            SetErrorTitle(L"无法重建显示图像");
            return;
        }
        if (pdfRuntime_.PageSelectionActive()) {
            pdfRuntime_.ClearThumbnailGpuPromotionQueue();
            for (const auto& entry : pdfRuntime_.ThumbnailImages()) QueuePdfThumbnailGpuPromotion(entry.first);
            pdfRuntime_.SetGalleryPrefetchPending(true);
            RefreshUiFeedbackTicker();
        }
        if (IsChromaMode() && chromaPendingPreview_) {
            SafeRelease(chromaPreviewBitmap_);
            CreateBitmapForImage(*chromaPendingPreview_, &chromaPreviewBitmap_);
        }
        if (SequenceActive() && currentIndex_ < files_.size()) {
            UploadSequenceFrameToGpu(files_[currentIndex_], currentImage_);
        }
        UpdateToolbarState();
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void OpenDialog(int compareTargetPane = -1) {
        if (CaptureControlledInputAction(L"Open")) return;
        if (IsChromaMode() || (workspaceMode_ == WorkspaceMode::Normal && clipboardPasteBusy_)) return;
        if (editWorkspaceRuntime_.Active()) {
            ShowToast(OperationGateReason(CurrentOperationGate().CanReplaceSource().block));
            return;
        }
        std::vector<wchar_t> buffer(32768u, L'\0');
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = hwnd_;
        dialog.lpstrTitle = IsCompareVisualMode() ? L"选择对比图片" : L"打开文件";
        dialog.lpstrFile = buffer.data();
        dialog.nMaxFile = static_cast<DWORD>(buffer.size());
        dialog.lpstrFilter =
            L"可预览文件\0*.jpg;*.jpeg;*.png;*.bmp;*.gif;*.tif;*.tiff;*.webp;*.heic;*.heif;*.avif;*.jxr;*.wdp;*.ico;*.psd;*.psb;*.ai;*.pdf;*.exr;*.hdr;*.pic;*.tga;*.dds;*.fbx;*.obj;*.stl;*.glb;*.gltf;*.3fr;*.arw;*.cr2;*.cr3;*.dng;*.erf;*.fff;*.iiq;*.kdc;*.mef;*.mos;*.mrw;*.nef;*.nrw;*.orf;*.pef;*.raf;*.raw;*.rw2;*.rwl;*.sr2;*.srf;*.srw;*.x3f\0"
            L"所有文件\0*.*\0";
        dialog.nFilterIndex = 1;
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER | OFN_NOCHANGEDIR;

        if (GetOpenFileNameW(&dialog)) {
            if (IsCompareVisualMode()) StartCompareLoad(buffer.data(), compareTargetPane);
            else OpenPath(buffer.data(), true);
        }
    }

    void QueueDeferredStartupInitialization() {
        if (deferredStartupInitialized_ || deferredStartupMessageQueued_ || !hwnd_ || shuttingDown_.load()) return;
        if (PostMessageW(hwnd_, kMessageDeferredStartup, 0, 0)) {
            deferredStartupMessageQueued_ = true;
        }
    }

    void DeferFolderScanUntilVisibleFrame(const std::wstring& path, std::uint64_t generation) {
        folderBrowse_.SetDeferredFolderScan(path, generation);
    }

    bool InitialFolderScanOutstanding() const noexcept {
        return folderBrowse_.DeferredFolderScanGeneration() != 0u || folderBrowse_.FolderScanPending();
    }

    void ArmDeferredFolderScanCommitFallback() {
        if (folderBrowse_.DeferredFolderScanPath().empty() || folderBrowse_.DeferredFolderScanGeneration() == 0u ||
            folderBrowse_.FolderScanPending() || shuttingDown_.load()) return;
        // First paint remains the preferred admission point because it gives the
        // startup image first claim on CPU/IO.  But directory availability must
        // not depend on WM_PAINT completing: some expensive CMYK TIFF startup
        // paths can commit pixels while the visible-frame acknowledgement is
        // delayed.  A bounded fallback closes that LOAD_COMMIT-without-display
        // window; WM_PAINT will replace this timer with the shorter 80 ms delay
        // when it arrives normally.
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_STARTUP",
                L"arm folder-scan commit fallback generation=" +
                    std::to_wstring(folderBrowse_.DeferredFolderScanGeneration()) +
                    L" path=" + folderBrowse_.DeferredFolderScanPath());
        }
        if (SetTimer(hwnd_, kStartupFolderScanDelayTimerId, 220u, nullptr) == 0u) {
            QueueDeferredFolderScanMessage();
        }
    }

    void QueueDeferredFolderScanMessage() {
        if (folderBrowse_.DeferredFolderScanPath().empty() || folderBrowse_.DeferredFolderScanGeneration() == 0u ||
            folderBrowse_.DeferredFolderScanMessageQueued() || !hwnd_ || shuttingDown_.load()) return;
        if (PostMessageW(hwnd_, kMessageStartDeferredFolderScan, 0, 0)) {
            folderBrowse_.MarkDeferredFolderScanMessageQueued();
        }
    }

    void DispatchDeferredFolderScan() {
        const auto deferred = folderBrowse_.TakeDeferredFolderScan();
        if (!deferred) return;
        const std::wstring& path = deferred->first;
        const std::uint64_t generation = deferred->second;
        if (generation != folderBrowse_.CurrentScanGeneration()) return;
        QueueFolderScan(path, generation);
    }

    bool HasCurrentDeferredFolderScan() const noexcept {
        return !folderBrowse_.DeferredFolderScanPath().empty() &&
            folderBrowse_.DeferredFolderScanGeneration() != 0u &&
            folderBrowse_.DeferredFolderScanGeneration() == folderBrowse_.CurrentScanGeneration();
    }

    void CancelInitialPathResolveFeedback(std::uint64_t generation = 0u) {
        if (generation != 0u && generation != folderBrowse_.InitialPathFeedbackGeneration()) return;
        KillTimer(hwnd_, kInitialPathFeedbackTimerId);
        folderBrowse_.ClearInitialPathResolvePending();
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
    }

    void StartInitialPathResolveWorker() {
        folderBrowse_.ResumeInitialPathWorker();
        folderBrowse_.StartInitialPathWorker([this]() {
            fasticc::PrepareCurrentThreadCrashDiagnostics();
            // Opening a path is the first visible step of a user action. Keep the
            // UI thread free, but let resolver-side shared-pool work outrank scans
            // and speculative thumbnails. Latest-request cancellation still wins.
            fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Interactive);
            const HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
            IWICImagingFactory* wicFactory = nullptr;
            (void)CoCreateInstance(
                CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                IID_PPV_ARGS(&wicFactory));
            for (;;) {
                InitialPathResolveRequest request;
                if (!folderBrowse_.WaitTakeInitialPathRequest(request)) break;
                auto result = std::make_unique<InitialPathAsyncResult>();
                result->generation = request.generation;
                result->ticket = request.ticket;
                result->inputCount = request.inputCount;
                try {
                    std::wstring path = FullPath(request.requestedPath);
                    if (!request.orderedInputPaths.empty()) {
                        std::unordered_set<LogicalPathKey> seen;
                        std::size_t duplicate = 0u, invalid = 0u, standalone = 0u;
                        for (const auto& input : request.orderedInputPaths) {
                            if (request.ticket.cancellation.IsCancelled() || shuttingDown_.load()) break;
                            const auto full = FullPath(input);
                            if (IsStandaloneFileViewerPath(full) || BrowseContentKindForPath(full) != BrowseContentKind::Image2D) {
                                ++standalone; continue;
                            }
                            const auto attributes = GetFileAttributesW(full.c_str());
                            if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY)) {
                                ++invalid; continue;
                            }
                            const auto key = fasticc::MakeLogicalPathKey(full, {},
                                fasticc::QueryFolderPathCasePolicy(std::filesystem::path(full).parent_path().wstring()));
                            if (key.empty()) { ++invalid; continue; }
                            if (!seen.insert(key).second) { ++duplicate; continue; }
                            HANDLE readable = CreateFileW(full.c_str(), GENERIC_READ,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                                FILE_ATTRIBUTE_NORMAL, nullptr);
                            if (readable == INVALID_HANDLE_VALUE) { ++invalid; continue; }
                            CloseHandle(readable);
                            result->orderedInputPaths.push_back(full);
                        }
                        const auto unsupported = request.inputCount > request.orderedInputPaths.size()
                            ? request.inputCount - request.orderedInputPaths.size() : 0u;
                        result->inputSummary = L"拖入集合：接纳 " + std::to_wstring(result->orderedInputPaths.size()) +
                            L" 项；重复 " + std::to_wstring(duplicate) + L"；路径/读取失败 " + std::to_wstring(invalid) +
                            L"；独立格式 " + std::to_wstring(standalone) + L"（请逐项打开）；不支持/目录 " +
                            std::to_wstring(unsupported) + L"。按拖入顺序导航。";
                        if (!result->orderedInputPaths.empty()) path = result->orderedInputPaths.front();
                        else { result->error = result->inputSummary; path.clear(); }
                    }
                    const DWORD attributes = GetFileAttributesW(path.c_str());
                    if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0) {
                        if (result->error.empty()) result->error = L"无法打开文件";
                    } else {
                        if (request.rawJpegGroupBrowse) {
                            auto preferred = fasticc::FolderBrowseRuntime::ResolvePreferredRawJpegPath(
                                path, request.rawJpegPreferRaw, [&]() {
                                    return request.ticket.cancellation.IsCancelled() || shuttingDown_.load();
                                });
                            result->openedRawAsJpeg = IsRawExtension(path) &&
                                HasExtension(preferred, {L".jpg", L".jpeg"});
                            path = std::move(preferred);
                        } else if (request.preferRasterCompanion && IsRawExtension(path)) {
                            const std::wstring companion = FindPreferredRasterCompanion(path);
                            if (!companion.empty()) {
                                result->rawPath = path;
                                path = companion;
                            }
                        }
                        result->path = path;
                        const auto shouldCancel = [this, generation = request.generation, ticket = request.ticket]() {
                            return shuttingDown_.load(std::memory_order_acquire) ||
                                ticket.cancellation.IsCancelled() ||
                                generation != folderBrowse_.CurrentInitialPathGeneration();
                        };
                        std::wstring resolvedMonitorProfile = request.monitorProfilePath;
                        if (resolvedMonitorProfile.empty() && !shouldCancel()) {
                            const ULONGLONG profileStartedAt = GetTickCount64();
                            resolvedMonitorProfile = QueryMonitorProfilePath(hwnd_);
                            if (fasticc::VerboseDiagnosticsEnabled()) {
                                fasticc::AppendDiagnosticLogVerbose(
                                    L"STARTUP_MONITOR_PROFILE",
                                    L"worker=initial-path elapsedMs=" +
                                        std::to_wstring(GetTickCount64() - profileStartedAt) +
                                    L" resolved=" + std::to_wstring(resolvedMonitorProfile.empty() ? 0 : 1) +
                                    L" path=" + path);
                            }
                        }
                        result->monitorProfilePath = resolvedMonitorProfile;
                        // Let controlled transport tests reach the real foreground
                        // Draft route without a startup predecode winning first paint.
                        const bool skipTestPredecode = ControlledGuiValidationMode() &&
                            GetEnvironmentVariableW(L"QIEWER_TEST_SKIP_STARTUP_PREDECODE", nullptr, 0u) != 0u;
                        if (wicFactory && !shouldCancel() && IsFastPathPredecodeFormat(path) && !skipTestPredecode) {
                            std::shared_ptr<DecodedImage> predecoded;
                            const bool ordinaryRaster = !IsRawExtension(path) && !IsPsdExtension(path) &&
                                !HasExtension(path, {L".gif"}) &&
                                qiewer::integration::DecideBrowseRoute(path, false).route ==
                                    qiewer::integration::BrowseRoute::QiewerRaster;
                            const UINT decodeEdge = ordinaryRaster || IsEditableExtension(path)
                                ? request.maximumEdge : 0u;
                            HRESULT hr = E_FAIL;
                            if (request.coldLaunchFirstFrame && ordinaryRaster && fasticc::IsJpegFamilyExtension(path)) {
                                const auto before = QueryFileIdentity(path, fasticc::FileIdentityQuerySite::DecodeBefore);
                                hr = before.valid ? DecodeEmbeddedThumbnailForFastBrowse(
                                    wicFactory, path, request.maximumEdge, predecoded, shouldCancel) : E_FAIL;
                                if (SUCCEEDED(hr) && predecoded && predecoded->sourceGeometryVerified) {
                                    hr = ConvertSrgbPixelsForMonitor(wicFactory, predecoded->width, predecoded->height,
                                        predecoded->srgbPixels, resolvedMonitorProfile, predecoded->displayPixels,
                                        shouldCancel, &predecoded->displayColor);
                                    const auto after = QueryFileIdentity(path, fasticc::FileIdentityQuerySite::DecodeAfter);
                                    if (SUCCEEDED(hr) && SameFileIdentity(before, after)) {
                                        result->predecodedIdentity = after;
                                        fasticc::AppendDiagnosticLogVerbose(L"STARTUP_THUMBNAIL",
                                            L"verified=1 width=" + std::to_wstring(predecoded->width) +
                                            L" height=" + std::to_wstring(predecoded->height) + L" path=" + path);
                                    } else predecoded.reset();
                                } else predecoded.reset();
                            }
                            if (!predecoded && !shouldCancel()) hr = DecodePath(
                                wicFactory, path, resolvedMonitorProfile,
                                predecoded, decodeEdge, false, false,
                                shouldCancel);
                            if (SUCCEEDED(hr) && predecoded && !shouldCancel()) {
                                result->predecodedImage = std::move(predecoded);
                            }
                        }
                    }
                } catch (...) {
                    result->error = L"无法打开文件";
                }
                if (request.ticket.cancellation.IsCancelled() ||
                    shuttingDown_.load(std::memory_order_acquire) ||
                    request.generation != folderBrowse_.CurrentInitialPathGeneration()) {
                    continue;
                }
                const HWND owner = hwnd_;
                if (folderBrowse_.DeliverInitialPathIfCurrent(request.ticket, [&]() {
                        return owner && IsWindow(owner) && PostMessageW(
                            owner, kMessageOpenInitialPath, 0,
                            reinterpret_cast<LPARAM>(result.get()));
                    })) {
                    result.release();
                }
            }
            ClearWorkerColorContextCache();
            SafeRelease(wicFactory);
            if (SUCCEEDED(comHr)) CoUninitialize();
        });
    }

    bool EnsureInitialPathResolveWorkerStarted() {
        std::lock_guard<std::mutex> startLock(workerStartMutex_);
        if (folderBrowse_.InitialPathWorkerJoinable() &&
            WaitForSingleObject(folderBrowse_.InitialPathWorkerNativeHandle(), 0u) == WAIT_OBJECT_0) {
            folderBrowse_.JoinInitialPathWorker();
        }
        if (folderBrowse_.InitialPathWorkerJoinable()) return true;
        try {
            StartInitialPathResolveWorker();
            return folderBrowse_.InitialPathWorkerJoinable();
        } catch (...) {
            return false;
        }
    }

    void RequestInitialPathResolveWorkerStop() {
        folderBrowse_.CancelInitialPathAuthority();
        folderBrowse_.RequestInitialPathWorkerStop();
        if (folderBrowse_.InitialPathWorkerJoinable()) {
            CancelSynchronousIo(folderBrowse_.InitialPathWorkerNativeHandle());
        }
    }

    void StopInitialPathResolveWorker() {
        RequestInitialPathResolveWorkerStop();
        folderBrowse_.JoinInitialPathWorker();
    }

    void StartInitialPathResolve(const std::wstring& requestedPath,
        std::vector<std::wstring> orderedInputPaths = {}, std::size_t inputCount = 0u) {
        if (requestedPath.empty() || shuttingDown_.load()) return;
        rawJpegPreviewNoticePath_.clear();
        const std::uint64_t generation = folderBrowse_.NextInitialPathGeneration();
        const std::wstring sourceIdentity = ToLower(
            std::filesystem::path(requestedPath).lexically_normal().wstring());
        const fasticc::UiAsyncTicket ticket = folderBrowse_.BeginInitialPathAuthority(sourceIdentity);
        CancelInitialPathResolveFeedback();
        folderBrowse_.MarkInitialPathResolvePending(generation);
        if (SetTimer(hwnd_, kInitialPathFeedbackTimerId, 180u, nullptr) == 0u) {
            BeginOverlayLease(fasticc::OverlayLeaseKind::ForegroundLoad, generation, L"正在准备图片…");
        }
        if (!EnsureInitialPathResolveWorkerStarted()) {
            CancelInitialPathResolveFeedback(generation);
            SetErrorTitle(L"无法启动初始文件读取任务");
            return;
        }
        // Cancel the previous filesystem probe before publishing the replacement.
        if (folderBrowse_.InitialPathWorkerJoinable()) {
            CancelSynchronousIo(folderBrowse_.InitialPathWorkerNativeHandle());
        }
        // A cold direct-file launch used to predecode at the hidden window's
        // provisional Fit edge (1780 px in the 4K acceptance trace), then decode
        // the same source again once the real viewport became 3786x2000. Keep one
        // resolver authority, but make its cold-launch result a genuine first-frame
        // draft. The existing post-paint quality lane will replace it with the
        // exact ViewportReady result without blocking initial presentation.
        const bool coldLaunchFirstFrame =
            startupHasInitialPath_ && !startupInitialImageRecorded_ && !IsWindowVisible(hwnd_);
        const UINT normalPreviewEdge = ForegroundPreviewEdgeForPath(requestedPath);
        const UINT initialPreviewEdge = coldLaunchFirstFrame
            ? std::min<UINT>(normalPreviewEdge, kStartupFirstFramePreviewEdge)
            : normalPreviewEdge;
        if (coldLaunchFirstFrame && fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"STARTUP_FIRST_FRAME",
                L"phase=queue edge=" + std::to_wstring(initialPreviewEdge) +
                L" normalEdge=" + std::to_wstring(normalPreviewEdge) +
                L" path=" + requestedPath);
        }
        InitialPathResolveRequest request;
        request.coldLaunchFirstFrame = coldLaunchFirstFrame;
        request.generation = generation;
        request.ticket = ticket;
        request.requestedPath = requestedPath;
        request.preferRasterCompanion = false;
        request.rawJpegGroupBrowse = settings_.openPreferredRawJpegMember &&
            settings_.rawJpegGroupBrowse && orderedInputPaths.empty();
        request.rawJpegPreferRaw = folderBrowse_.RawJpegPreferRaw();
        request.monitorProfilePath = monitorProfilePath_;
        request.maximumEdge = initialPreviewEdge;
        request.orderedInputPaths = std::move(orderedInputPaths);
        request.inputCount = inputCount;
        folderBrowse_.QueueInitialPathRequest(std::move(request));
    }

    void CommitPredecodedInitialImage(
        const std::wstring& path,
        std::shared_ptr<DecodedImage> image,
        const FileIdentityRecord* expectedIdentity = nullptr) {
        if (!image || path.empty()) {
            LoadCurrent();
            return;
        }
        CancelPendingForegroundPresentation();
        CancelEditWorkspacePreparation();
        KillTimer(hwnd_, kZoomDetailDebounceTimerId);
        CancelPendingFullUpgrade();
        fastBrowseCachedQualityResult_.reset();
        CancelDelayedLoadOverlay();
        CancelForegroundLoadOverlays();
        const uint64_t generation = imageLoad_.AdvanceGeneration();
        settledProxyPromotionGeneration_ = 0u;
        settledProxyPromotionRequestedEdge_ = 0u;
        PrepareToolbarForBrowseContent(path);
        advancedPreviewToolbarHeldHidden_ = false;
        modelRealtimeActivationPending_ = false;
        modelRealtimeRequestIssued_ = false;
        pendingModelWheelDelta_ = 0.0f;
        pendingModelFocalDelta_ = 0.0f;
        pendingModelPanDx_ = pendingModelPanDy_ = 0.0f;
        pendingModelOrbitDx_ = pendingModelOrbitDy_ = 0.0f;
        pendingModelRollDelta_ = 0.0f;
        ResetModelViewRollHold();
        pendingModelLightOrbitDx_ = pendingModelLightOrbitDy_ = 0.0f;
        pendingModelPreviewCommand_.reset();
        modelStaticPreviewActive_ = false;
        currentImageMatchesSource_ = false;
        displayedSourceIdentity_ = {};
        displayedSourceIdentityPath_.clear();
        InvalidateCurrentImageInfoArea();
        imageLoad_.SetForegroundActive(false);
        CancelSpeculativePrefetch();
        CancelForegroundDecoderSynchronousIo();
        advancedPreviewBrowsePending_ = false;
        advancedPreviewActivationPending_ = false;
        advancedPreviewPendingMode_ = qiewer::preview::AdvancedPreviewMode::None;
        advancedPreviewHost_.OnCurrentFileChanged(path, generation);

        FileIdentityRecord identity = QueryFileIdentity(
            path, fasticc::FileIdentityQuerySite::Ui);
        if (expectedIdentity && expectedIdentity->valid && !SameFileIdentity(*expectedIdentity, identity)) {
            LoadCurrent();
            return;
        }
        const FileIdentityRecord storedIdentity = StoreCachedImage(path, image, &identity);
        ResetViewForNewImage();
        DisplayLoadedImage(image, &storedIdentity);
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
        UpdateTitle();
        UpdateToolbarState();
        if (startupPresentationPending_) {
            EnsureStartupWindowPresented();
        }
    }

    void OpenResolvedPath(
        const std::wstring& path,
        const std::wstring& rawAliasPath = {},
        std::shared_ptr<DecodedImage> predecodedImage = nullptr,
        std::vector<std::wstring> orderedInputPaths = {}, const std::wstring& inputSummary = {},
        const fasticc::UiAsyncTicket* initialAuthority = nullptr,
        const FileIdentityRecord* predecodedIdentity = nullptr,
        bool openedRawAsJpeg = false) {
        if (path.empty()) return;
        if (!pendingExternalEditRequestPath_.empty() && !SamePath(pendingExternalEditRequestPath_, path)) {
            pendingExternalEditRequestPath_.clear();
        }
        const auto retireRejectedEditEntry = [&]() {
            if (SamePath(pendingEditWorkspaceRequestPath_, path)) {
                pendingEditWorkspaceRequestPath_.clear();
                quickEditAction_ = QuickEditAction::None;
            }
        };
        std::wstring replaceReason;
        if (!CanReplaceCurrentSource(&replaceReason)) {
            retireRejectedEditEntry();
            if (!replaceReason.empty()) ShowToast(replaceReason);
            return;
        }
        if (SequenceActive()) SetSequencePreviewEnabled(false);
        if (!ConfirmSaveOrDiscardEdits()) {
            retireRejectedEditEntry();
            return;
        }
        // Native confirmation can pump messages. Recheck the original request
        // before installing a source after a newer Open/drop or shutdown.
        if (initialAuthority && !folderBrowse_.CanCommitInitialPath(*initialAuthority)) return;
        // Confirmation accepted the new source. Retire the existing workspace
        // through its owner before installing it; ResetEditSession alone keeps
        // a visible Full workspace's Session alive for in-workspace callers.
        if (editWorkspaceRuntime_.Active()) LeaveEditWorkspaceNow();
        if (initialAuthority && !folderBrowse_.CanCommitInitialPath(*initialAuthority)) return;
        currentRawAliasPath_ = rawAliasPath;
        rawJpegPreviewNoticePath_ = openedRawAsJpeg && !settings_.rawJpegPreviewNoticeShown
            ? path : std::wstring{};
        transientSourceDisplayName_.clear();
        transientSourceFileSize_ = 0u;
        transientSourceFileSizeKnown_ = false;
        transientSourceFormat_.clear();
        currentClipboardEncodedBytes_.reset();
        ResetEditSession();
        ClearThumbnailBitmaps();
        ClearThumbnailImageCache();
        const uint64_t scanGeneration = folderBrowse_.NextScanGeneration();
        folderBrowse_.SetPendingFolderPath(path);
        folderBrowse_.ClearCompanionIndex();
        photoAssets_.clear();
        const bool promotedStartupNavigation = initialAuthority != nullptr &&
            pendingNavigationIntent_.PromoteStartupToScan(
                folderBrowse_.CurrentInitialPathGeneration(), scanGeneration);
        if (!promotedStartupNavigation) ClearPendingNavigationSteps();
        const bool explicitInput = !orderedInputPaths.empty();
        if (explicitInput) {
            RetireExplorerOrderPending(false);
            folderBrowse_.InstallExplicitInputSource(std::move(orderedInputPaths));
            files_ = folderBrowse_.ExplicitInputSource();
        } else {
            folderBrowse_.ClearExplicitInputSource();
            files_.assign(1, path);
        }
        InvalidateNormalThumbnailBrowserCandidateCache();
        sequenceSession_.ResetCandidateFlags(files_.size());
        currentIndex_ = 0;
        sequenceSession_.SetAvailability(false);
        sequenceSession_.ClearFrameCatalog();
        ResetEmbeddedAnimationSequenceState();
        ClearGpuFrameCache();
        if (!explicitInput) DeferFolderScanUntilVisibleFrame(path, scanGeneration);
        else if (!inputSummary.empty()) ShowToast(inputSummary, fasticc::UiToastKind::WarningOrError);
        if (predecodedImage && BenchmarkDirectNativeEnabled() &&
            IsBenchmarkDirectNativeRasterPath(path)) {
            // The startup resolver is deliberately allowed to predecode a bounded
            // first frame for ordinary launches.  A Direct-Native A/B leg must not
            // present that frame, so hand control back to the existing foreground
            // full-resolution lane below.
            fasticc::AppendDiagnosticLog(
                L"BENCHMARK_DIRECT_NATIVE",
                L"mode=enabled action=discard-startup-predecode path=" + path);
            predecodedImage.reset();
        }
        if (predecodedImage) {
            CommitPredecodedInitialImage(path, std::move(predecodedImage), predecodedIdentity);
        } else {
            LoadCurrent();
        }
        if (HasPendingNavigationSteps()) {
            if (CurrentFileUsesStandaloneViewer() ||
                BrowseContentKindForPath(path) != BrowseContentKind::Image2D) {
                ClearPendingNavigationSteps();
            } else if (explicitInput) {
                if (files_.size() > 1u) ProcessPendingNavigationIntent();
                else ClearPendingNavigationSteps();
            } else if (folderBrowse_.DeferredFolderScanGeneration() == scanGeneration) {
                KillTimer(hwnd_, kStartupFolderScanDelayTimerId);
                QueueDeferredFolderScanMessage();
            }
        }
    }

    bool LaunchPathInNewQiewerWindow(const std::wstring& requestedPath) const {
        if (requestedPath.empty()) return false;
        const std::wstring executable = CurrentExecutablePathForWorker();
        if (executable.empty()) return false;
        std::wstring commandLine = QuoteWorkerArgument(executable) + L" " +
            QuoteWorkerArgument(requestedPath);
        std::vector<wchar_t> mutableCommand(commandLine.begin(), commandLine.end());
        mutableCommand.push_back(L'\0');
        STARTUPINFOW startup{};
        startup.cb = sizeof(startup);
        PROCESS_INFORMATION process{};
        if (!CreateProcessW(executable.c_str(), mutableCommand.data(), nullptr, nullptr, FALSE,
                0u, nullptr, nullptr, &startup, &process)) {
            return false;
        }
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return true;
    }

    bool ShouldOpenPathInNewWindow(const std::wstring& requestedPath) const {
        if (requestedPath.empty()) return false;
        const bool hasCurrentContent = CurrentFileUsesStandaloneViewer() || currentImage_ ||
            (!files_.empty() && currentIndex_ < files_.size()) || !transientSourceDisplayName_.empty();
        if (!hasCurrentContent) return false;
        return CurrentFileUsesStandaloneViewer() || IsStandaloneFileViewerPath(requestedPath);
    }

    void OpenPath(const std::wstring& requestedPath, bool followDirectoryExplorer = false) {
        if (ShouldOpenPathInNewWindow(requestedPath)) {
            if (!LaunchPathInNewQiewerWindow(requestedPath)) {
                ShowToast(L"无法在新 Qiewer 窗口中打开文件", fasticc::UiToastKind::WarningOrError);
            }
            return;
        }
        std::wstring replaceReason;
        if (!CanReplaceCurrentSource(&replaceReason)) {
            if (!replaceReason.empty()) ShowToast(replaceReason);
            return;
        }
        CloseModeGuidancePopup();
        folderBrowse_.SetDirectoryOrderSource(followDirectoryExplorer);
        if (followDirectoryExplorer) folderBrowse_.SetOrderSource(0u);
        CancelEditWorkspacePreparation();
        // Path normalization, existence probing and RAW companion lookup can hit
        // slow removable/network storage. Reuse the startup resolver so ordinary
        // opens also stay off the UI thread and gain the delayed processing hint.
        StartInitialPathResolve(requestedPath);
    }

    std::wstring ThumbnailDirectoryStateKey(const std::wstring& directory) const {
        if (directory.empty()) return {};
        try { return ToLower(std::filesystem::path(directory).lexically_normal().wstring()); } catch (...) { return ToLower(directory); }
    }

    void RememberThumbnailDirectoryScrollPosition() {
        const std::wstring key = ThumbnailDirectoryStateKey(ThumbnailCommittedDirectory());
        if (key.empty()) return;
        normalThumbnailScrollByDirectory_[key] = normalThumbnailBrowserState_.scrollRow;
        for (std::size_t i=0u; i<compareThumbnailBrowserStates_.size(); ++i)
            compareThumbnailScrollByDirectory_[i][key] = compareThumbnailBrowserStates_[i].scrollRow;
    }

    bool HasSavedThumbnailScrollRow(const std::wstring& directory) const {
        const std::wstring key = ThumbnailDirectoryStateKey(directory);
        return !key.empty() && normalThumbnailScrollByDirectory_.find(key) != normalThumbnailScrollByDirectory_.end();
    }

    void RevealCurrentPathInNormalThumbnailBrowser() {
        if (!normalThumbnailBrowserState_.visible) return;
        const std::wstring current = CurrentSourcePath();
        if (current.empty()) return;
        const auto& folders = ThumbnailBrowserChildFolders();
        const auto& candidates = NormalThumbnailBrowserCandidateIndices();
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        for (std::size_t i = 0u; i < candidates.size(); ++i) {
            if (candidates[i] < sourceFiles.size() && SamePath(sourceFiles[candidates[i]], current)) {
                const std::size_t itemIndex = folders.size() + i;
                const auto layout = BuildNormalThumbnailBrowserLayout(
                    NormalThumbnailBrowserGridRect(), folders.size() + candidates.size());
                const int cols = std::max(1, layout.columns);
                const int itemRow = static_cast<int>(itemIndex / static_cast<std::size_t>(cols));
                const int maxScroll = std::max(0, layout.totalRows - layout.visibleRows);
                const int centerOffset = std::max(0, (layout.visibleRows - 1) / 2);
                normalThumbnailBrowserState_.scrollRow = std::clamp(itemRow - centerOffset, 0, maxScroll);
                normalThumbnailFocusedItem_ = itemIndex;
                return;
            }
        }
    }

    int RestoredThumbnailScrollRow(const std::wstring& directory, std::optional<std::size_t> compareRole = std::nullopt) const {
        const std::wstring key = ThumbnailDirectoryStateKey(directory);
        if (key.empty()) return 0;
        if (compareRole && *compareRole < compareThumbnailScrollByDirectory_.size()) {
            const auto found = compareThumbnailScrollByDirectory_[*compareRole].find(key);
            return found == compareThumbnailScrollByDirectory_[*compareRole].end() ? 0 : std::max(0, found->second);
        }
        const auto found = normalThumbnailScrollByDirectory_.find(key);
        return found == normalThumbnailScrollByDirectory_.end() ? 0 : std::max(0, found->second);
    }

    void QueueThumbnailDirectoryScan(const std::wstring& directory, bool refresh = false, bool keepCurrentUntilReady = false) {
        pendingThumbnailCompareRestore_.reset();
        if (directory.empty() || shuttingDown_.load(std::memory_order_acquire)) return;
        normalThumbnailRecursiveSearchPending_ = false;
        normalThumbnailRecursiveSearchStartedAt_ = 0u;
        normalThumbnailRecursiveSearchLastAnimationInvalidateAt_ = 0u;
        if (!SamePath(directory, ThumbnailCommittedDirectory()) || refresh) {
            // Availability and dimension probes belong to the committed folder
            // snapshot. Retire the previous directory's batch before a new
            // snapshot is allowed to enqueue its own visible-card probes.
            CancelThumbnailDimensionProbes();
            normalThumbnailRecursiveSearchActive_ = false;
            normalThumbnailRecursiveSearchFiles_.clear();
            normalThumbnailRecursiveSearchSeen_.clear();
            normalThumbnailRecursiveSearchDiscoveredCount_ = 0u;
            InvalidateNormalThumbnailBrowserCandidateCache();
        }
        RefreshUiFeedbackTicker();
        if (!refresh && !ThumbnailCommittedDirectory().empty() && !SamePath(directory, ThumbnailCommittedDirectory()))
            RememberThumbnailDirectoryScrollPosition();
        if (refresh) {
            // Refresh owns the current directory snapshot. Drop any independently
            // probed child list for that same path so an expanded tree row cannot
            // continue presenting stale children after the grid has refreshed.
            const std::wstring key = ThumbnailSidebarPathKey(directory);
            if (!key.empty()) {
                thumbnailSidebarChildrenCache_.erase(key);
                thumbnailSidebarProbePending_.erase(key);
            }
        }
        std::filesystem::path anchor = std::filesystem::path(directory) / L".qiewer-thumbnail-browser-anchor.jpg";
        const std::wstring requestedPath = anchor.wstring();
        const std::uint64_t generation = folderBrowse_.NextThumbnailScanGeneration();
        RetireExplorerOrderPending(false);
        folderBrowse_.SetPendingFolderPath(requestedPath);
        folderBrowse_.SetFolderScanPending(true);
        if (!EnsureFolderScanWorkerStarted()) {
            folderBrowse_.SetFolderScanPending(false);
            ShowToast(L"无法启动文件夹浏览任务", fasticc::UiToastKind::WarningOrError);
            return;
        }
        FolderScanRequest request;
        request.generation = generation;
        request.path = requestedPath;
        request.ticket = folderBrowse_.BeginScanAuthority(ToLower(
            std::filesystem::path(requestedPath).lexically_normal().wstring()));
        request.preferRasterCompanion = settings_.preferRasterCompanion && !settings_.rawJpegGroupBrowse;
        request.includeCurrentIfMissing = false;
        request.refresh = refresh;
        request.thumbnailOnly = true;
        request.invalidateThumbnailRecursiveSearchCacheRoot = refresh;
        request.sortMode = fasticc::BrowseSortMode::FollowExplorer;
        folderBrowse_.QueueLatestScan(std::move(request));
        // Folder navigation is an atomic presentation swap. Keep the committed
        // sidebar tree/grid in place while the worker scans the next location;
        // clearing rows or resetting scroll here caused the whole sidebar to
        // collapse/rebuild for one frame on every folder change.
        (void)keepCurrentUntilReady;
    }

    void QueueThumbnailRecursiveSearch() {
        const std::wstring directory = ThumbnailCommittedDirectory();
        const std::wstring query = folderBrowse_.ThumbnailFilter().filenameQuery;
        if (directory.empty() || query.empty() || !thumbnailSearchIncludeSubfoldersApplied_ ||
            shuttingDown_.load(std::memory_order_acquire)) {
            normalThumbnailRecursiveSearchActive_ = false;
            normalThumbnailRecursiveSearchPending_ = false;
            normalThumbnailRecursiveSearchFiles_.clear();
            normalThumbnailRecursiveSearchSeen_.clear();
            normalThumbnailRecursiveSearchDiscoveredCount_ = 0u;
            normalThumbnailRecursiveSearchStartedAt_ = 0u;
            normalThumbnailRecursiveSearchLastAnimationInvalidateAt_ = 0u;
            InvalidateNormalThumbnailBrowserCandidateCache();
            RefreshUiFeedbackTicker();
            return;
        }

        // Keep the already-available current-folder matches visible while the
        // recursive worker discovers deeper results. The recursive batches merge
        // into this seed instead of replacing the grid at the end.
        const auto& currentSource = NormalThumbnailBrowserSourceFiles();
        const std::vector<std::size_t> currentMatches = NormalThumbnailBrowserCandidateIndices();
        std::vector<std::wstring> seed;
        seed.reserve(currentMatches.size());
        for (const std::size_t index : currentMatches) {
            if (index < currentSource.size()) seed.push_back(currentSource[index]);
        }

        const std::wstring requestedPath =
            (std::filesystem::path(directory) / L".qiewer-recursive-search-anchor.jpg").wstring();
        const std::uint64_t generation = folderBrowse_.NextThumbnailScanGeneration();
        RetireExplorerOrderPending(false);
        folderBrowse_.SetPendingFolderPath(requestedPath);
        folderBrowse_.SetFolderScanPending(true);
        normalThumbnailRecursiveSearchFiles_ = std::move(seed);
        normalThumbnailRecursiveSearchSeen_.clear();
        for (const auto& path : normalThumbnailRecursiveSearchFiles_) {
            LogicalPathKey key = LogicalCacheKey(path);
            normalThumbnailRecursiveSearchSeen_.insert(std::move(key));
        }
        normalThumbnailRecursiveSearchDiscoveredCount_ = normalThumbnailRecursiveSearchFiles_.size();
        normalThumbnailRecursiveSearchActive_ = true;
        normalThumbnailRecursiveSearchPending_ = true;
        thumbnailRecursiveSearchScanGeneration_ = generation;
        normalThumbnailRecursiveSearchStartedAt_ = UiMotionNowMs();
        normalThumbnailRecursiveSearchLastAnimationInvalidateAt_ = 0u;
        InvalidateNormalThumbnailBrowserCandidateCache();
        RefreshUiFeedbackTicker();
        InvalidateImageViewport();
        if (!EnsureFolderScanWorkerStarted()) {
            folderBrowse_.SetFolderScanPending(false);
            normalThumbnailRecursiveSearchPending_ = false;
            normalThumbnailRecursiveSearchStartedAt_ = 0u;
            RefreshUiFeedbackTicker();
            InvalidateImageViewport();
            ShowToast(L"无法启动子目录搜索任务", fasticc::UiToastKind::WarningOrError);
            return;
        }
        FolderScanRequest request;
        request.generation = generation;
        request.path = requestedPath;
        request.ticket = folderBrowse_.BeginScanAuthority(ToLower(
            std::filesystem::path(requestedPath).lexically_normal().wstring()));
        request.preferRasterCompanion = settings_.preferRasterCompanion && !settings_.rawJpegGroupBrowse;
        request.includeCurrentIfMissing = false;
        request.thumbnailOnly = true;
        request.thumbnailRecursiveSearch = true;
        request.thumbnailSearchQuery = query;
        request.sortMode = fasticc::BrowseSortMode::FollowExplorer;
        folderBrowse_.QueueLatestScan(std::move(request));
    }

    bool NavigateThumbnailBrowserHistory(bool forward) {
        RememberThumbnailDirectoryScrollPosition();
        const auto target = forward ? folderBrowse_.ThumbnailForwardFolder() : folderBrowse_.ThumbnailBackFolder();
        if (!target || target->empty()) return false;
        normalThumbnailSelection_.clear();
        normalThumbnailSelectionAnchor_.reset();
        normalThumbnailFocusedItem_.reset();
        normalThumbnailMarqueeActive_ = false;
        normalThumbnailMarqueeBaseSelection_.clear();
        SyncThumbnailSidebarToDirectory(*target);
        PersistThumbnailFolderLists();
        QueueThumbnailDirectoryScan(*target, false, true);
        return true;
    }

    void NavigateThumbnailBrowserToFolder(const std::wstring& directory, bool pushHistory = true) {
        if (directory.empty()) return;
        SyncThumbnailSidebarToDirectory(directory);
        normalThumbnailSelection_.clear();
        normalThumbnailSelectionAnchor_.reset();
        normalThumbnailFocusedItem_.reset();
        normalThumbnailMarqueeActive_ = false;
        normalThumbnailMarqueeBaseSelection_.clear();
        folderBrowse_.NavigateThumbnailDirectory(directory, pushHistory);
        PersistThumbnailFolderLists();
        QueueThumbnailDirectoryScan(directory, false);
    }

    void QueueFolderScan(const std::wstring& path, uint64_t generation,
        bool includeCurrentIfMissing = true, bool refresh = false,
        std::optional<fasticc::PostDeleteBrowseSelection> postDeleteSelection = std::nullopt,
        bool reconcile = false) {
        if (folderBrowse_.HasExplicitInputSource()) {
            // File operations already update the existing navigation projection.
            // Keep that ordered source instead of expanding it to a directory.
            folderBrowse_.InstallExplicitInputSource(files_);
            return;
        }
        if (!reconcile) folderBrowse_.ClearRawJpegGroupProjection();
        if (!refresh) folderBrowse_.SetFolderRefreshInProgress(false);
        folderBrowse_.SetFolderScanPending(true);
        if (!EnsureFolderScanWorkerStarted()) {
            folderBrowse_.SetFolderScanPending(false);
            fasticc::AppendDiagnosticLog(L"STARTUP", L"unable to start folder scan worker");
            if (refresh) {
                folderBrowse_.SetFolderRefreshInProgress(false);
                CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::FolderRefresh);
            }
            return;
        }
        FolderScanRequest request;
        request.generation = generation;
        request.path = path;
        request.ticket = folderBrowse_.BeginScanAuthority(ToLower(
            std::filesystem::path(path).lexically_normal().wstring()));
        request.preferRasterCompanion = settings_.preferRasterCompanion && !settings_.rawJpegGroupBrowse;
        request.includeCurrentIfMissing = includeCurrentIfMissing;
        request.refresh = refresh;
        request.reconcile = reconcile;
        request.postDeleteSelection = std::move(postDeleteSelection);
        request.sortMode = fasticc::BrowseSortMode::FollowExplorer;
        const bool preservePendingNavigation =
            !pendingNavigationIntent_.Empty() && pendingNavigationIntent_.generation == generation;
        RetireExplorerOrderPending(false, !preservePendingNavigation);
        fasticc::ExplorerOrderWork order;
        order.generation = generation;
        order.ticket = request.ticket;
        const std::wstring requestedDirectory = std::filesystem::path(path).parent_path().wstring();
        order.request.directory = requestedDirectory;
        order.request.currentPath = path;
        const auto& retainedOrderContext = folderBrowse_.OrderContext();
        const bool retainedContextUnbound = retainedOrderContext.request.directory.empty();
        const bool retainedDirectoryMatches =
            !retainedContextUnbound &&
            SamePath(retainedOrderContext.request.directory, requestedDirectory);
        // The Explorer HWND captured before startup exists before the first folder
        // order context is bound. Preserve that one-shot provenance for the first
        // scan; once a directory context exists, a cross-directory open must never
        // reuse the old Explorer source.
        const std::uintptr_t candidateSource = retainedDirectoryMatches
            ? (folderBrowse_.OrderWindow().usable()
                ? folderBrowse_.OrderWindow().sourceWindowHandle
                : folderBrowse_.OrderSource())
            : (retainedContextUnbound ? folderBrowse_.OrderSource() : 0u);
        const bool candidateWindowAlive = candidateSource != 0u &&
            IsWindow(reinterpret_cast<HWND>(candidateSource));
        if (!retainedDirectoryMatches) folderBrowse_.OrderWindow() = {};
        order.request.sourceWindowHandle = candidateWindowAlive ? candidateSource : 0u;
        order.request.refreshCurrent = refresh || reconcile;
        order.request.sourceAnchorPath = explorerSourceAnchorPath_.empty() ? path : explorerSourceAnchorPath_;
        order.request.sourceAnchorIndex = explorerSourceAnchorIndex_;
        order.request.previousSortSignature = retainedDirectoryMatches && folderBrowse_.OrderWindow().usable()
            ? folderBrowse_.OrderWindow().sortSignature
            : L"";
        folderBrowse_.SetOrderSource(order.request.sourceWindowHandle);
        order.request.discoverDirectorySource = folderBrowse_.TakeDirectoryOrderSource() && !candidateWindowAlive;
        folderBrowse_.SetOrderContext(order);
        if (request.sortMode == fasticc::BrowseSortMode::FollowExplorer &&
            BrowseContentKindForPath(path) == BrowseContentKind::Image2D &&
            (order.request.sourceWindowHandle != 0u || order.request.discoverDirectorySource)) {
            QueueExplorerOrderWork(std::move(order));
        }
        if (refresh || reconcile) {
            std::unordered_map<LogicalPathKey, std::pair<std::wstring, FileIdentityRecord>> baselines;
            const LogicalPathKey refreshFolderKey = LogicalCacheKey(std::filesystem::path(path).parent_path().wstring());
            const auto remember = [&](const std::wstring& candidate, const FileIdentityRecord& identity) {
                if (candidate.empty()) return;
                const std::filesystem::path normalized =
                    std::filesystem::path(candidate).lexically_normal();
                if (LogicalCacheKey(normalized.parent_path().wstring()) != refreshFolderKey) return;
                const LogicalPathKey key = LogicalCacheKey(candidate);
                baselines.emplace(key, std::make_pair(candidate, identity));
            };
            for (const auto& item : imageCache_.CacheIdentitySnapshot()) {
                remember(item.first, item.second);
            }
            for (const auto& item : ThumbnailIdentitySnapshot()) {
                remember(item.first.DisplayPath(), item.second);
            }
            for (const auto& item : thumbnailBitmaps_) {
                remember(item.first.DisplayPath(), item.second.identity);
            }
            request.refreshCacheBaselines.reserve(baselines.size());
            for (auto& item : baselines) {
                request.refreshCacheBaselines.push_back(std::move(item.second));
            }
        }
        folderBrowse_.QueueLatestScan(std::move(request));
    }

#include "viewer_app_browse_order.inc"

    void HandleFolderNavigationReady(FolderNavigationAsyncResult* rawResult) {
        NavigationUiTrace uiTrace(L"HandleFolderNavigationReady", navigationActiveSerial_, imageLoad_.CurrentGeneration());
        std::unique_ptr<FolderNavigationAsyncResult> result(rawResult);
        if (!result || result->generation != folderBrowse_.CurrentScanGeneration() ||
            !folderBrowse_.CanCommitScan(result->ticket) ||
            !SamePath(result->snapshot.requestedPath, folderBrowse_.PendingFolderPath()) ||
            !result->snapshot.scanSucceeded || result->snapshot.files.size() <= 1u) {
            return;
        }
        if (folderBrowse_.HasNavigationEnumerationCommitted(result->generation) ||
            folderBrowse_.HasFullScanIdentityAuthority()) {
            return;
        }

        bool canMergeGroupProjection = result->snapshot.directoryEnumerationComplete && !result->snapshot.truncated;
        if (files_.size() > 1u) {
            std::unordered_set<LogicalPathKey> enumeratedKeys;
            enumeratedKeys.reserve(result->snapshot.files.size());
            for (const auto& path : result->snapshot.files) {
                enumeratedKeys.insert(LogicalCacheKey(path));
            }
            std::vector<std::wstring> extraFiles;
            for (const auto& existing : files_) {
                if (enumeratedKeys.find(LogicalCacheKey(existing)) == enumeratedKeys.end()) {
                    extraFiles.push_back(existing);
                }
            }
            if (!extraFiles.empty()) {
                canMergeGroupProjection = false;
                for (auto&& extra : extraFiles) {
                    result->snapshot.files.push_back(std::move(extra));
                }
            }
        }

        folderBrowse_.AcceptFolderPathPolicy(fasticc::MakeLogicalPathKey(result->snapshot.requestedPath,
            result->snapshot.capturedWorkingDirectory, result->snapshot.pathCasePolicy));

        const std::wstring visiblePath = files_.empty() || currentIndex_ >= files_.size()
            ? result->snapshot.requestedPath : files_[currentIndex_];
        files_ = std::move(result->snapshot.files);
        RebuildNavigationIndex();
        if (settings_.rawJpegGroupBrowse && canMergeGroupProjection) {
            NavigationUiTrace groupTrace(L"NavigationGroupProjection", navigationActiveSerial_, imageLoad_.CurrentGeneration());
            folderBrowse_.RebuildRawJpegGroupProjectionForNavigationEnumeration(
                files_,
                result->snapshot.pathCasePolicy,
                result->snapshot.directoryEnumerationComplete,
                result->snapshot.truncated,
                result->snapshot.injectedCurrentIndex);
        } else {
            folderBrowse_.ClearRawJpegGroupProjection();
            fasticc::FolderEnumerationState state;
            if (result->snapshot.truncated) {
                state = fasticc::FolderEnumerationState::Truncated;
            } else if (!result->snapshot.directoryEnumerationComplete) {
                state = fasticc::FolderEnumerationState::Pending;
            } else if (!canMergeGroupProjection) {
                state = fasticc::FolderEnumerationState::MergeConflict;
            } else {
                state = fasticc::FolderEnumerationState::FilenameComplete;
            }
            folderBrowse_.CommitEnumerationState(result->generation, state);
        }
        photoAssets_ = std::move(result->snapshot.assets);
        sequenceSession_.ResetCandidateFlags(files_.size());
        InvalidateNormalThumbnailBrowserCandidateCache();
        PruneThumbnailInputSelection();

        currentIndex_ = std::min(result->snapshot.currentIndex, files_.size() - 1u);
        if (const auto index = folderBrowse_.FindNavigationIndex(LogicalCacheKey(visiblePath))) {
            currentIndex_ = *index;
        }
        UpdateToolbarState();
        if (normalThumbnailBrowserState_.visible) InvalidateImageViewport();

        if (HasPendingNavigationSteps()) {
            if (ShouldDeferGroupedNavigation()) {
                // Retain pending navigation steps until group projection becomes ready
            } else if (explorerOrderPending_ && !folderBrowse_.OrderWindow().usable() &&
                (folderBrowse_.OrderContext().request.sourceWindowHandle != 0u ||
                 folderBrowse_.OrderContext().request.discoverDirectorySource)) {
                ArmExplorerOrderNavigationGraceTimer();
            } else {
                ProcessPendingNavigationIntent();
            }
        } else {
            QueueAdjacentPrefetch();
        }
    }

    void HandleFolderScanTerminal(std::uint64_t generation, bool refresh) {
        if (generation == 0u || generation != folderBrowse_.CurrentScanGeneration() ||
            !folderBrowse_.FolderScanPending()) return;
        folderBrowse_.SetFolderScanPending(false);
        pendingThumbnailCompareRestore_.reset();
        if (refresh || folderBrowse_.FolderRefreshInProgress()) {
            folderBrowse_.SetFolderRefreshInProgress(false);
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::FolderRefresh);
        }
        if (normalThumbnailRecursiveSearchPending_) {
            normalThumbnailRecursiveSearchPending_ = false;
            normalThumbnailRecursiveSearchActive_ = true;
            normalThumbnailRecursiveSearchDiscoveredCount_ = normalThumbnailRecursiveSearchFiles_.size();
            normalThumbnailRecursiveSearchStartedAt_ = 0u;
            normalThumbnailRecursiveSearchLastAnimationInvalidateAt_ = 0u;
            InvalidateNormalThumbnailBrowserCandidateCache();
            UpdateToolbarState();
            RefreshUiFeedbackTicker();
            InvalidateImageViewport();
            ShowToast(L"子目录搜索中断，当前显示已有结果", fasticc::UiToastKind::WarningOrError);
            return;
        }
        if (compareSession_.PendingPrefixAfterFolderScan()) CompletePendingPrefixCompareAfterFolderScan();
        const bool ordinary = folderBrowse_.PendingScanKind() == fasticc::FolderBrowseRuntime::ScanKind::Ordinary;
        if (ordinary) {
            ResumeThumbnailDirectoryAfterOrdinaryScan(folderBrowse_.PendingFolderPath());
            FinalizePendingNavigationAfterScanFailure(L"folder-scan-terminal", false);
        }
        UpdateToolbarState();
        if (refresh || !ordinary) {
            // Explicit refresh owns a visible status overlay, so repaint its canvas
            // when that status is removed. A deferred initial scan does not own the
            // already-committed large image and must never cause a late second flash.
            InvalidateImageViewport();
        } else if (normalThumbnailBrowserState_.visible) {
            InvalidateImageViewport();
        }
        if (folderBrowse_.IsLiveFolderReconcile()) return;
        ShowToast(!ordinary ? L"读取文件夹中断，请点击刷新重试" :
            (refresh ? L"文件夹刷新中断，已保留当前列表" : L"文件夹扫描中断，可继续浏览当前图片"),
            fasticc::UiToastKind::WarningOrError);
    }

    void HandleThumbnailRecursiveSearchBatch(ThumbnailRecursiveSearchBatchAsyncResult* rawResult) {
        std::unique_ptr<ThumbnailRecursiveSearchBatchAsyncResult> result(rawResult);
        if (!result || !normalThumbnailRecursiveSearchPending_ ||
            result->generation != folderBrowse_.CurrentScanGeneration() ||
            !folderBrowse_.CanCommitScan(result->ticket) ||
            !thumbnailSearchIncludeSubfoldersApplied_ ||
            folderBrowse_.ThumbnailFilter().filenameQuery.empty() ||
            ToLower(result->query) != ToLower(folderBrowse_.ThumbnailFilter().filenameQuery) ||
            !SamePath(result->requestedPath, folderBrowse_.PendingFolderPath())) {
            return;
        }

        for (const auto& fingerprint : result->fingerprints) {
            folderBrowse_.UpsertFolderFingerprint(fingerprint.logicalPathKey, fingerprint);
            fasticc::ThumbnailFileMetadata metadata{};
            metadata.fileSize = fingerprint.fileSize;
            metadata.modified = fingerprint.modified;
            metadata.created = fingerprint.created;
            if (const auto existing = folderBrowse_.FindThumbnailMetadata(fingerprint.path);
                existing && existing->dimensionsKnown) {
                metadata.width = existing->width;
                metadata.height = existing->height;
                metadata.dimensionsKnown = true;
            }
            folderBrowse_.UpsertThumbnailMetadata(fingerprint.path, metadata);
        }

        bool appended = false;
        for (const auto& path : result->files) {
            LogicalPathKey key = LogicalCacheKey(path);
            if (!normalThumbnailRecursiveSearchSeen_.insert(std::move(key)).second) continue;
            normalThumbnailRecursiveSearchFiles_.push_back(path);
            appended = true;
        }
        normalThumbnailRecursiveSearchDiscoveredCount_ = normalThumbnailRecursiveSearchFiles_.size();
        if (!appended) return;

        normalThumbnailRecursiveSearchActive_ = true;
        InvalidateNormalThumbnailBrowserCandidateCache();
        normalThumbnailBrowserState_.prefetchPending = true;
        QueueNormalThumbnailBrowserPrefetch();
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                if (ComparePaneShowsThumbnailBrowser(pane)) QueueCompareEmptyPickerPrefetch(pane);
            }
        }
        InvalidateImageViewport();
    }

    void HandleFolderScanReady(FolderScanAsyncResult* rawResult) {
        NavigationUiTrace uiTrace(L"HandleFolderScanReady", navigationActiveSerial_, imageLoad_.CurrentGeneration());
        std::unique_ptr<FolderScanAsyncResult> result(rawResult);
        if (!result || result->generation != folderBrowse_.CurrentScanGeneration() ||
            !folderBrowse_.CanCommitScan(result->ticket) ||
            !SamePath(result->snapshot.requestedPath, folderBrowse_.PendingFolderPath())) {
            return;
        }
        folderBrowse_.SetFolderScanPending(false);
        if (pendingThumbnailCompareRestore_ && result->generation != thumbnailCompareRestoreGeneration_)
            pendingThumbnailCompareRestore_.reset();
        const bool folderIndexTruncated = result->snapshot.truncated;
        const bool refresh = result->refresh;
        const bool reconcile = result->reconcile;
        if (refresh) {
            folderBrowse_.SetFolderRefreshInProgress(false);
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::FolderRefresh);
        }
        if (!result->snapshot.scanSucceeded) {
            pendingThumbnailCompareRestore_.reset();
            if (result->thumbnailRecursiveSearch) {
                normalThumbnailRecursiveSearchPending_ = false;
                normalThumbnailRecursiveSearchActive_ = true;
                normalThumbnailRecursiveSearchDiscoveredCount_ = normalThumbnailRecursiveSearchFiles_.size();
                normalThumbnailRecursiveSearchStartedAt_ = 0u;
                normalThumbnailRecursiveSearchLastAnimationInvalidateAt_ = 0u;
                InvalidateNormalThumbnailBrowserCandidateCache();
                UpdateToolbarState();
                RefreshUiFeedbackTicker();
                InvalidateImageViewport();
                if (!result->snapshot.cancelled) ShowToast(L"子目录搜索失败，当前显示已有结果", fasticc::UiToastKind::WarningOrError);
                return;
            }
            if (compareSession_.PendingPrefixAfterFolderScan()) {
                CompletePendingPrefixCompareAfterFolderScan();
            }
            if (!result->thumbnailOnly) {
                ResumeThumbnailDirectoryAfterOrdinaryScan(result->snapshot.requestedPath);
                FinalizePendingNavigationAfterScanFailure(
                    result->snapshot.cancelled ? L"folder-scan-cancelled" : L"folder-scan-failed",
                    !refresh && !reconcile && !result->snapshot.cancelled);
            }
            if (refresh || result->thumbnailOnly) {
                UpdateToolbarState();
                InvalidateRect(hwnd_, nullptr, FALSE);
                if (!result->snapshot.cancelled) {
                    const std::wstring suffix = result->snapshot.errorCode == 0u
                        ? std::wstring{}
                        : (L"（Windows 错误 " + std::to_wstring(result->snapshot.errorCode) + L"）");
                    ShowToast((result->thumbnailOnly ? L"读取文件夹失败，请点击刷新重试" :
                        L"刷新失败，已保留当前文件列表") + suffix, fasticc::UiToastKind::WarningOrError);
                }
            }
            return;
        }
        bool recoveryProjectionApplied = false;
        if (!result->thumbnailRecursiveSearch) {
            // Admission and UI consumption share this short synchronization
            // boundary. Neither directory discovery nor diagnostic I/O holds it.
            std::lock_guard<std::mutex> admission(fileCommitAdmissionMutex_);
            if (CanApplyRecoveryScan(result->recoveryScanQuiescent, result->recoveryScanCommitRevision)) {
                const auto* notice = FindNewRecoveryNoticeRecord(discoveredRecoveryRecords_, result->recoveryRecords);
                const std::wstring missingName = notice
                    ? std::filesystem::path(notice->originalPath).filename().wstring() : std::wstring{};
                discoveredRecoveryRecords_ = std::move(result->recoveryRecords);
                if (!missingName.empty()) {
                    ShowToast(L"检测到「" + missingName +
                        L"」的未完成文件操作，原位置缺失；可在工具中“检查恢复记录”尝试恢复。",
                        fasticc::UiToastKind::WarningOrError);
                }
                recoveryProjectionApplied = true;
            }
        }
        if (recoveryProjectionApplied) {
            for (const auto& record : discoveredRecoveryRecords_)
                fasticc::AppendDiagnosticLog(L"FILE_RECOVERY", record.originalPath + L" -> " +
                    record.recoveryPath + L"; " + record.diagnostic);
        }
        // Ingest only the current scan result; paint/cache lookup never probes files.
        for (const auto& item : result->normalizedFingerprints)
            folderBrowse_.UpsertFolderFingerprint(item.first, item.second);
        for (const auto& fingerprint : result->snapshot.fingerprints) {
            fasticc::ThumbnailFileMetadata metadata{};
            metadata.fileSize = fingerprint.fileSize;
            metadata.modified = fingerprint.modified;
            metadata.created = fingerprint.created;
            const auto key = fingerprint.logicalPathKey.empty()
                ? LogicalCacheKey(fingerprint.path) : fingerprint.logicalPathKey;
            if (const auto existing = folderBrowse_.FindThumbnailMetadata(key);
                existing && existing->fileSize == fingerprint.fileSize && existing->modified == fingerprint.modified) {
                if (existing->dimensionsKnown) {
                    metadata.width = existing->width; metadata.height = existing->height; metadata.dimensionsKnown = true;
                }
                metadata.dimensionsProbed = existing->dimensionsProbed;
            }
            folderBrowse_.UpsertThumbnailMetadata(key, metadata);
        }
        if (result->thumbnailRecursiveSearch) {
            normalThumbnailRecursiveSearchPending_ = false;
            normalThumbnailRecursiveSearchStartedAt_ = 0u;
            normalThumbnailRecursiveSearchLastAnimationInvalidateAt_ = 0u;
            if (!thumbnailSearchIncludeSubfoldersApplied_ ||
                folderBrowse_.ThumbnailFilter().filenameQuery.empty() ||
                ToLower(result->thumbnailSearchQuery) != ToLower(folderBrowse_.ThumbnailFilter().filenameQuery)) {
                RefreshUiFeedbackTicker();
                return;
            }
            for (const auto& path : result->snapshot.files) {
                LogicalPathKey key = LogicalCacheKey(path);
                if (!normalThumbnailRecursiveSearchSeen_.insert(std::move(key)).second) continue;
                normalThumbnailRecursiveSearchFiles_.push_back(path);
            }
            normalThumbnailRecursiveSearchDiscoveredCount_ = normalThumbnailRecursiveSearchFiles_.size();
            normalThumbnailRecursiveSearchActive_ = true;
            InvalidateNormalThumbnailBrowserCandidateCache();
            FinishThumbnailCompareRestore();
            normalThumbnailBrowserState_.prefetchPending = true;
            QueueNormalThumbnailBrowserPrefetch();
            if (workspaceMode_ == WorkspaceMode::Compare) {
                for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                    if (ComparePaneShowsThumbnailBrowser(pane)) QueueCompareEmptyPickerPrefetch(pane);
                }
            }
            RefreshUiFeedbackTicker();
            InvalidateImageViewport();
            return;
        }

        if (result->thumbnailOnly) {
            normalThumbnailBrowseFiles_ = std::move(result->snapshot.files);
            normalThumbnailBrowseFolders_ = std::move(result->thumbnailDirectories);
            normalThumbnailBrowseTreeLevels_ = std::move(result->thumbnailTreeLevels);
            normalThumbnailBrowseCommittedDirectory_ =
                std::filesystem::path(result->snapshot.requestedPath).parent_path().lexically_normal().wstring();
            SyncThumbnailSidebarToDirectory(normalThumbnailBrowseCommittedDirectory_);
            normalThumbnailBrowseOverrideActive_ = true;
            if (result->thumbnailFoldersIncomplete && result->thumbnailFoldersTruncated) {
                ShowToast(L"部分文件夹无法读取，列表达到 512 项上限");
            } else if (result->thumbnailFoldersIncomplete) {
                ShowToast(L"部分文件夹无法读取，当前显示已有结果");
            } else if (result->thumbnailFoldersTruncated) {
                ShowToast(L"文件夹列表超过上限，每层最多显示 512 项");
            }
            InvalidateNormalThumbnailBrowserCandidateCache();
            CancelThumbnailDimensionProbes();
            PruneThumbnailInputSelection();
            if (HasSavedThumbnailScrollRow(normalThumbnailBrowseCommittedDirectory_)) {
                normalThumbnailBrowserState_.scrollRow = RestoredThumbnailScrollRow(normalThumbnailBrowseCommittedDirectory_);
            } else {
                normalThumbnailBrowserState_.scrollRow = 0;
                RevealCurrentPathInNormalThumbnailBrowser();
            }
            normalThumbnailBrowserState_.prefetchPending = true;
            QueueNormalThumbnailBrowserPrefetch();
            if (folderBrowse_.ThumbnailFilter().similarityEnabled) QueueVisibleThumbnailSimilarityWork();
            if (workspaceMode_ == WorkspaceMode::Compare) {
                for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                    if (!ComparePaneShowsThumbnailBrowser(pane)) continue;
                    const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
                    compareThumbnailBrowserStates_[roleIndex].scrollRow = RestoredThumbnailScrollRow(normalThumbnailBrowseCommittedDirectory_, roleIndex);
                    compareThumbnailBrowserStates_[roleIndex].prefetchPending = true;
                    QueueCompareEmptyPickerPrefetch(pane);
                }
            }
            UpdateToolbarState();
            InvalidateImageViewport();
            if (!folderBrowse_.ThumbnailFilter().filenameQuery.empty() && thumbnailSearchIncludeSubfoldersApplied_) {
                QueueThumbnailRecursiveSearch();
                if (pendingThumbnailCompareRestore_) thumbnailCompareRestoreGeneration_ = folderBrowse_.CurrentScanGeneration();
            }
            if (!folderBrowse_.FolderScanPending()) FinishThumbnailCompareRestore();
            return;
        }
        auto newFingerprints = std::move(result->normalizedFingerprints);
        // A refresh may be intentionally targeted at a surviving neighbour
        // after deleting the current photo. Keep that target instead of
        // reselecting the path that was visible before the scan.
        const std::wstring visiblePath = refresh
            ? result->snapshot.requestedPath
            : (files_.empty() || currentIndex_ >= files_.size()
                ? result->snapshot.requestedPath
                : files_[currentIndex_]);
        const bool replacingDeletedPhoto = refresh && result->postDeleteSelection.has_value();
        bool reconcileCurrentChanged = false;
        if (reconcile) {
            // A quiet reconcile follows the latest target. A scan anchored on the
            // first slice must not replace a newer target or discard its edits.
            if (folderIndexTruncated || result->snapshot.pathCasePolicy !=
                    folderBrowse_.CompleteFolderProjectionPolicy()) {
                folderBrowse_.SetCompleteFolderProjection(fasticc::PathCasePolicy::Unknown);
                folderBrowse_.OrderWindow() = {};
                RetireExplorerOrderPending(false);
                return;
            }
            const auto key = LogicalCacheKey(visiblePath);
            const auto oldFingerprint = folderBrowse_.FindFolderFingerprint(key);
            const auto currentFingerprint = newFingerprints.find(key);
            const auto previousIdentity = displayedSourceIdentity_.valid &&
                LogicalCacheKey(displayedSourceIdentityPath_) == key ? displayedSourceIdentity_ :
                (oldFingerprint ? oldFingerprint->identity : FileIdentityRecord{});
            reconcileCurrentChanged = currentFingerprint == newFingerprints.end() ||
                (previousIdentity.valid && !SameFileIdentity(previousIdentity, currentFingerprint->second.identity));
            if (reconcileCurrentChanged && (dirty_ || workspaceMode_ != WorkspaceMode::Normal ||
                    !CanReplaceCurrentSource() || folderBrowse_.InitialPathResolvePending())) {
                folderBrowse_.SetCompleteFolderProjection(fasticc::PathCasePolicy::Unknown);
                folderBrowse_.OrderWindow() = {};
                RetireExplorerOrderPending(false);
                InvalidateCachedPaths(result->refreshChangedCachePaths);
                return;
            }
        }
        const auto deleteReplacementIndex = replacingDeletedPhoto
            ? ImageIndexAfterDeletion(result->snapshot.files, result->postDeleteSelection->deletedPath, visiblePath)
            : std::nullopt;
        if (result->snapshot.files.empty() || (replacingDeletedPhoto && !deleteReplacementIndex)) {
            if (!refresh && !reconcile) return;
            if (reconcile) {
                folderBrowse_.OrderWindow() = {};
                RetireExplorerOrderPending(false);
                InvalidateCachedPaths(result->refreshChangedCachePaths);
            }
            CancelForegroundLoadOverlays();
            imageLoad_.AdvanceGeneration();
            imageLoad_.SetForegroundActive(false);
            ResetEditSession();
            StopGifAnimation();
            StopSequenceTimer();
            sequenceSession_.SetAvailability(false);
            if (workspaceMode_ == WorkspaceMode::Sequence) SetWorkspaceMode(WorkspaceMode::Normal);
            sequenceSession_.ClearFrameCatalog();
            ResetEmbeddedAnimationSequenceState();
            files_.clear();
            folderBrowse_.SetCompleteFolderProjection(fasticc::PathCasePolicy::Unknown);
            RebuildNavigationIndex();
            InvalidateNormalThumbnailBrowserCandidateCache();
            sequenceSession_.ClearCandidateFlags();
            folderBrowse_.ReplaceFolderFingerprints(std::move(newFingerprints));
            photoAssets_.clear();
            folderBrowse_.ClearCompanionIndex();
            currentIndex_ = 0u;
            currentImage_.reset();
            currentImageMatchesSource_ = false;
            currentSourceInfoPath_.clear();
            currentSourceFileSize_ = 0u;
            currentSourceFileSizeKnown_ = false;
            ReleaseCurrentImagePresentation();
            const bool lastPhotoDeleted = deleteVisualState_ == DeleteVisualState::AwaitingReplacement;
            if (lastPhotoDeleted) {
                deleteVisualState_ = DeleteVisualState::NoReplacement;
                StartDeleteExitAnimation(true);
            }
            ClearThumbnailBitmaps();
            ClearThumbnailImageCache();
            ShowToast(replacingDeletedPhoto ? L"文件夹中没有其他图片" : L"文件夹已刷新 · 0 张");
            UpdateToolbarState();
            UpdateTitle();
            InvalidateRect(hwnd_, nullptr, FALSE);
            return;
        }
        const bool visibleChangedOnDisk = refresh;
        if (refresh || reconcile) {
            // Full identity validation already happened on the scan worker. Add the
            // visible source unconditionally so explicit Refresh always re-reads the
            // file even after a same-size/same-mtime rewrite, then invalidate all
            // changed warm entries in one UI-thread cache pass.
            std::vector<std::wstring> invalidatedPaths = std::move(result->refreshChangedCachePaths);
            if ((refresh && !replacingDeletedPhoto) || reconcileCurrentChanged) {
                invalidatedPaths.push_back(visiblePath);
            }
            InvalidateCachedPaths(invalidatedPaths);
        }
        bool allFingerprintsVerified = !folderIndexTruncated &&
            result->snapshot.scanSucceeded &&
            result->snapshot.directoryEnumerationComplete &&
            !result->snapshot.currentPathInjected &&
            result->snapshot.pathCasePolicy != fasticc::PathCasePolicy::Unknown &&
            newFingerprints.size() >= result->snapshot.files.size();
        if (allFingerprintsVerified) {
            for (const auto& item : newFingerprints) {
                if (!item.second.identity.valid ||
                    item.second.source != fasticc::FolderFingerprintSource::FullScan) {
                    allFingerprintsVerified = false;
                    break;
                }
            }
        }
        if (allFingerprintsVerified) {
            for (const auto& file : result->snapshot.files) {
                const auto found = newFingerprints.find(fasticc::MakeLogicalPathKey(
                    file, result->snapshot.capturedWorkingDirectory, result->snapshot.pathCasePolicy));
                if (found == newFingerprints.end()) {
                    allFingerprintsVerified = false;
                    break;
                }
            }
        }
        const bool completeProjection = allFingerprintsVerified;
        bool preserveExistingReconcileOrder = false;
        std::vector<std::wstring> preservedOrderFiles;
        std::vector<std::uint8_t> preservedSequenceFlags;
        if (reconcile && !files_.empty() && files_.size() == result->snapshot.files.size() &&
            !folderBrowse_.OrderWindow().usable()) {
            std::unordered_map<LogicalPathKey, std::pair<std::wstring, std::uint8_t>> snapshotByKey;
            snapshotByKey.reserve(result->snapshot.files.size());
            for (std::size_t i = 0u; i < result->snapshot.files.size(); ++i) {
                const auto seqFlag = i < result->snapshot.sequenceCandidates.size()
                    ? result->snapshot.sequenceCandidates[i] : static_cast<std::uint8_t>(0u);
                snapshotByKey.emplace(
                    LogicalCacheKey(result->snapshot.files[i]),
                    std::make_pair(result->snapshot.files[i], seqFlag));
            }
            if (snapshotByKey.size() == files_.size()) {
                preservedOrderFiles.reserve(files_.size());
                preservedSequenceFlags.reserve(files_.size());
                preserveExistingReconcileOrder = true;
                for (const auto& existingPath : files_) {
                    const auto found = snapshotByKey.find(LogicalCacheKey(existingPath));
                    if (found == snapshotByKey.end()) {
                        preserveExistingReconcileOrder = false;
                        break;
                    }
                    preservedOrderFiles.push_back(found->second.first);
                    preservedSequenceFlags.push_back(found->second.second);
                }
            }
        }
        folderBrowse_.ReplaceFolderFingerprints(std::move(newFingerprints));
        folderBrowse_.ReplaceCompanionIndex(
            std::move(result->rawRasterCompanionPaths), std::move(result->rasterCompanionByStem));
        photoAssets_ = std::move(result->snapshot.assets);
        files_ = std::move(result->snapshot.files);
        if (preserveExistingReconcileOrder) {
            files_ = std::move(preservedOrderFiles);
            result->snapshot.sequenceCandidates = std::move(preservedSequenceFlags);
        }
        folderBrowse_.SetCompleteFolderProjection(completeProjection
            ? result->snapshot.pathCasePolicy : fasticc::PathCasePolicy::Unknown);
        RebuildNavigationIndex();
        if (settings_.rawJpegGroupBrowse) {
            folderBrowse_.RebuildRawJpegGroupProjection(files_, result->snapshot.pathCasePolicy,
                result->snapshot.scanSucceeded, false, result->snapshot.truncated,
                result->snapshot.injectedCurrentIndex);
        } else {
            folderBrowse_.ClearRawJpegGroupProjection();
        }
        folderBrowse_.CommitEnumerationState(result->generation,
            folderIndexTruncated
                ? fasticc::FolderEnumerationState::Truncated
                : (completeProjection
                    ? fasticc::FolderEnumerationState::IdentityVerified
                    : (result->snapshot.directoryEnumerationComplete
                        ? fasticc::FolderEnumerationState::FilenameComplete
                        : fasticc::FolderEnumerationState::Pending)));
        InvalidateNormalThumbnailBrowserCandidateCache();
        PruneThumbnailInputSelection();
        sequenceSession_.SetCandidateFlags(std::move(result->snapshot.sequenceCandidates), files_.size());
        if (deleteReplacementIndex) {
            currentIndex_ = *deleteReplacementIndex;
        } else {
            currentIndex_ = std::min(result->snapshot.currentIndex, files_.size() - 1u);
            if (const auto index = folderBrowse_.FindNavigationIndex(LogicalCacheKey(visiblePath))) {
                currentIndex_ = *index;
            }
        }
        const bool visibleStillExists = LogicalCacheKey(files_[currentIndex_]) == LogicalCacheKey(visiblePath);
        bool preferredMemberChanged = false;
        if (!reconcile && settings_.openPreferredRawJpegMember &&
            RawJpegGroupNavigationActive() && !dirty_) {
            if (const auto preferred = folderBrowse_.PreferredRawJpegMember(currentIndex_)) {
                preferredMemberChanged = *preferred != currentIndex_;
                currentIndex_ = *preferred;
            }
        }
        if (replacingDeletedPhoto) {
            navigationInputQpc_ = fasticc::QueryPerformanceTicks();
            navigationInputStartedAt_ = GetTickCount64();
            StartNavigationProcessFeedback(result->postDeleteSelection->direction, currentIndex_, currentIndex_, 1);
        }

        RefreshSequenceAvailability();
        if (HasPendingNavigationSteps()) {
            if (files_.size() > 1) {
                ProcessPendingNavigationIntent();
            } else if (!InitialFolderScanOutstanding() && !explorerOrderPending_) {
                ClearPendingNavigationSteps();
            }
        } else if (preferredMemberChanged || reconcileCurrentChanged ||
            (refresh && (!visibleStillExists || visibleChangedOnDisk))) {
            // Only the changed current file is re-decoded. Unchanged files and
            // thumbnails remain warm; if the old current file disappeared the
            // deterministic fallback is the first image in the refreshed sort.
            ResetEditSession();
            // Refresh already invalidated the old visible source in one batch. If
            // that source disappeared, keep the surviving fallback image warm.
            LoadCurrent();
        } else if (refresh) {
            RefreshCurrentImageFileInfo();
        } else {
            QueueAdjacentPrefetch();
        }

        // Sequence mode is intentionally manual. Folder indexing may discover
        // numbered neighbours, but opening a numbered still must never change the
        // viewer mode on its own. If the user already enabled sequence mode,
        // simply refresh the detected frame set against the completed folder index.
        if (!dirty_ && IsSequenceWorkspace()) {
            const bool detected = DetectSequenceForCurrent();
            if (detected) {
                StopGifAnimation();
                sequenceSession_.RequestPlaybackWarmup();
                QueueSequencePrefetch(sequenceSession_.Cursor());
                UploadSequenceFramesToGpu(8);
                TryStartBufferedSequencePlayback();
            } else {
                SetSequencePreviewEnabled(false);
            }
        }
        // A failed initial document has no visible image to protect. Do not
        // start speculative neighbours while the foreground load is still
        // active or after it has ended in an error; this keeps an invalid PSD/
        // AI launch from leaving unrelated decoders in the shutdown path.
        if (!imageLoad_.IsForegroundActive() && currentImage_ && bitmap_) {
            QueueAdjacentPrefetch();
        }
        if (refresh && !replacingDeletedPhoto) {
            const std::wstring countText = std::to_wstring(files_.size()) + L" 张";
            std::wstring message = visibleStillExists || replacingDeletedPhoto
                ? (L"文件夹已刷新 · " + countText)
                : (L"当前图片已不存在，已切到第一张 · " + countText);
            if (folderIndexTruncated) message += L"（目录过大，仅索引前 100,000 个可预览文件）";
            ShowToast(message);
        }
        CompletePendingPrefixCompareAfterFolderScan();
        ResumeThumbnailDirectoryAfterOrdinaryScan(result->snapshot.requestedPath);
        UpdateToolbarState();
        UpdateTitle();
        InvalidateCurrentImageInfoArea();
        if (refresh) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else if (normalThumbnailBrowserState_.visible) {
            // Initial/deferred folder indexing often completes 0.5-2 s after the
            // selected large image has already committed. Repainting the entire
            // HWND here produced the delayed "second flash" even though no image
            // changed. Only an open thumbnail wall needs the newly discovered cells.
            InvalidateImageViewport();
        }
    }

    bool CanToggleNormalViewLock() const noexcept {
        return workspaceMode_ == WorkspaceMode::Normal &&
            !SequenceActive() &&
            !pdfRuntime_.DocumentActive() &&
            !editWorkspaceRuntime_.Active() &&
            !IsCropMode() &&
            !IsChromaMode() &&
            !CurrentBrowseContentIsModel() &&
            !normalThumbnailBrowserState_.visible &&
            HasViewportImage();
    }

    std::pair<UINT, UINT> CurrentNormalOutputDimensions() const noexcept {
        if (CurrentHdrBrowse2D()) {
            if (previewBrowseSourceSize_.cx <= 0 || previewBrowseSourceSize_.cy <= 0) {
                return {0u, 0u};
            }
            return {static_cast<UINT>(previewBrowseSourceSize_.cx),
                static_cast<UINT>(previewBrowseSourceSize_.cy)};
        }
        return ResolveDisplayedOutputDimensions();
    }

    float EffectiveCurrentViewportScale() const {
        if (zoomAnimating_) {
            if (zoomEaseInOut_) {
                return zoomAnimTargetFit_ ? FitScale() : std::max(0.0001f, zoomAnimTargetScale_);
            }
            return std::max(0.0001f, zoomTarget_);
        }
        return std::max(0.0001f, CurrentScale());
    }

    bool TryComputeCurrentNormalDisplayScale(float& outScale) const {
        const auto imageSize = ViewportImageSize();
        const auto outputDims = CurrentNormalOutputDimensions();
        if (imageSize.cx <= 0.0f || outputDims.first == 0u) return false;
        const float displayedWidth = imageSize.cx * EffectiveCurrentViewportScale();
        outScale = std::clamp(displayedWidth / static_cast<float>(outputDims.first), 0.01f, 64.0f);
        return true;
    }

    bool TryComputeCurrentNormalCenterUV(float& outU, float& outV) const {
        const auto imageSize = ViewportImageSize();
        if (imageSize.cx <= 0.0f || imageSize.cy <= 0.0f) return false;
        const float scale = EffectiveCurrentViewportScale();
        const float displayedWidth = std::max(0.0001f, imageSize.cx * scale);
        const float displayedHeight = std::max(0.0001f, imageSize.cy * scale);
        float effPanX = 0.0f;
        float effPanY = 0.0f;
        if (zoomAnimating_) {
            if (zoomEaseInOut_) {
                effPanX = zoomAnimTargetFit_ ? 0.0f : zoomAnimTargetPanX_;
                effPanY = zoomAnimTargetFit_ ? 0.0f : zoomAnimTargetPanY_;
            } else {
                const RECT viewport = ActiveImageViewportRect();
                const float centerX = (static_cast<float>(viewport.left) + static_cast<float>(viewport.right)) * 0.5f;
                const float centerY = (static_cast<float>(viewport.top) + static_cast<float>(viewport.bottom)) * 0.5f;
                effPanX = zoomAnchorScreen_.x - centerX - (zoomAnchorImage_.x - imageSize.cx * 0.5f) * scale;
                effPanY = zoomAnchorScreen_.y - centerY - (zoomAnchorImage_.y - imageSize.cy * 0.5f) * scale;
            }
        } else if (!fitMode_) {
            effPanX = panX_;
            effPanY = panY_;
        }
        outU = std::clamp(0.5f - effPanX / displayedWidth, 0.0f, 1.0f);
        outV = std::clamp(0.5f - effPanY / displayedHeight, 0.0f, 1.0f);
        return true;
    }

    void SyncNormalViewLockIfZoomModified() {
        if (!normalViewLockActive_ || normalViewLockSuspendedByFastBrowse_ || !CanToggleNormalViewLock() ||
            deferredBrowseViewReset_ || currentPresentationIsFastFeedback_ ||
            CurrentSourceUsesEmbeddedAnimation()) {
            return;
        }
        if (!CurrentHdrBrowse2D() && !currentImageMatchesSource_) return;
        float currentDisplayScale = 1.0f;
        if (!TryComputeCurrentNormalDisplayScale(currentDisplayScale)) return;
        const bool effectiveFit = zoomAnimating_ ? (zoomEaseInOut_ && zoomAnimTargetFit_) : fitMode_;
        const bool panChanged = !zoomAnimating_ && !fitMode_ &&
            (std::fabs(panX_ - normalViewLockAppliedPanX_) > 0.5f ||
             std::fabs(panY_ - normalViewLockAppliedPanY_) > 0.5f);
        if (effectiveFit || std::fabs(currentDisplayScale - normalViewLockAppliedDisplayScale_) > 0.001f || panChanged) {
            normalViewLockedDisplayScale_ = currentDisplayScale;
            normalViewLockAppliedDisplayScale_ = currentDisplayScale;
            TryComputeCurrentNormalCenterUV(normalViewLockedCenterU_, normalViewLockedCenterV_);
            normalViewLockAppliedPanX_ = panX_;
            normalViewLockAppliedPanY_ = panY_;
        }
    }

    void SyncNormalViewLockAfterManualZoom() {
        if (!normalViewLockActive_ || !CanToggleNormalViewLock() ||
            deferredBrowseViewReset_ || currentPresentationIsFastFeedback_ ||
            CurrentSourceUsesEmbeddedAnimation()) {
            return;
        }
        if (!CurrentHdrBrowse2D() && !currentImageMatchesSource_) return;
        normalViewLockSuspendedByFastBrowse_ = false;
        float currentDisplayScale = 1.0f;
        if (!TryComputeCurrentNormalDisplayScale(currentDisplayScale)) return;
        normalViewLockedDisplayScale_ = currentDisplayScale;
        normalViewLockAppliedDisplayScale_ = currentDisplayScale;
        TryComputeCurrentNormalCenterUV(normalViewLockedCenterU_, normalViewLockedCenterV_);
        normalViewLockAppliedPanX_ = panX_;
        normalViewLockAppliedPanY_ = panY_;
        InvalidateNormalViewLockPillArea();
    }

    void ApplyNormalViewLockState(bool preservePan = false) {
        if (!normalViewLockActive_ || !CanToggleNormalViewLock()) return;
        normalViewLockSuspendedByFastBrowse_ = false;
        const auto imageSize = ViewportImageSize();
        const auto outputDims = CurrentNormalOutputDimensions();
        if (imageSize.cx <= 0.0f || outputDims.first == 0u) return;

        fitMode_ = false;
        actualZoom_ = std::clamp(
            normalViewLockedDisplayScale_ * static_cast<float>(outputDims.first) / imageSize.cx,
            0.01f, 64.0f);
        zoomTarget_ = actualZoom_;
        if (!preservePan) {
            const float displayedWidth = imageSize.cx * actualZoom_;
            const float displayedHeight = imageSize.cy * actualZoom_;
            panX_ = (0.5f - normalViewLockedCenterU_) * displayedWidth;
            panY_ = (0.5f - normalViewLockedCenterV_) * displayedHeight;
        }
        ClampPan();
        normalViewLockAppliedDisplayScale_ = std::clamp(
            (imageSize.cx * actualZoom_) / static_cast<float>(outputDims.first),
            0.01f, 64.0f);
        normalViewLockAppliedPanX_ = panX_;
        normalViewLockAppliedPanY_ = panY_;
    }

    void ToggleNormalViewLock() {
        if (normalViewLockActive_) {
            if (workspaceMode_ != WorkspaceMode::Normal ||
                SequenceActive() ||
                pdfRuntime_.DocumentActive() ||
                editWorkspaceRuntime_.Active() ||
                IsCropMode() ||
                IsChromaMode() ||
                CurrentBrowseContentIsModel() ||
                normalThumbnailBrowserState_.visible) {
                return;
            }
            normalViewLockActive_ = false;
            normalViewLockSuspendedByFastBrowse_ = false;
            normalViewLockedCenterU_ = 0.5f;
            normalViewLockedCenterV_ = 0.5f;
            normalViewLockAppliedPanX_ = 0.0f;
            normalViewLockAppliedPanY_ = 0.0f;
            normalViewLockPillHovered_ = false;
            normalViewLockPillRect_ = D2D1::RectF();
            ShowActionToast(L"已解锁当前比例");
            InvalidateCurrentImageInfoArea();
            InvalidateNormalViewLockPillArea();
            SyncAdvancedPreviewToolbarOcclusion();
            return;
        }
        if (!CanToggleNormalViewLock()) return;
        float capturedScale = 1.0f;
        if (!TryComputeCurrentNormalDisplayScale(capturedScale)) return;
        float capturedU = 0.5f;
        float capturedV = 0.5f;
        TryComputeCurrentNormalCenterUV(capturedU, capturedV);
        if (zoomAnimating_) {
            if (zoomEaseInOut_ && !zoomAnimTargetFit_) {
                panX_ = zoomAnimTargetPanX_;
                panY_ = zoomAnimTargetPanY_;
            } else if (zoomEaseInOut_ && zoomAnimTargetFit_) {
                panX_ = 0.0f;
                panY_ = 0.0f;
            }
            StopSmoothZoomTicker();
            zoomAnimating_ = false;
            zoomEaseInOut_ = false;
        } else if (fitMode_) {
            panX_ = 0.0f;
            panY_ = 0.0f;
        }
        normalViewLockedDisplayScale_ = capturedScale;
        normalViewLockedCenterU_ = capturedU;
        normalViewLockedCenterV_ = capturedV;
        normalViewLockActive_ = true;
        ApplyNormalViewLockState(true);
        const int percent = std::max(1, static_cast<int>(std::lround(normalViewLockedDisplayScale_ * 100.0f)));
        ShowActionToast(L"已锁定当前比例（" + std::to_wstring(percent) + L"%）");
        InvalidateImagePresentation();
    }

    void ApplyConfiguredInitialView() {
        StopSmoothZoomTicker();
        zoomAnimating_ = false;
        zoomEaseInOut_ = false;
        actualZoom_ = 1.0f;
        zoomTarget_ = 1.0f;
        panX_ = 0.0f;
        panY_ = 0.0f;
        if (CurrentSourceUsesEmbeddedAnimation()) {
            // Embedded animation always starts at original-pixel 100%, including
            // first-frame proxies and cached returns. Static browse preferences
            // and a previously selected Fit view cannot override this default.
            fitMode_ = false;
            const UINT sourceWidth = currentImage_->sourceWidth != 0u
                ? currentImage_->sourceWidth : currentImage_->width;
            actualZoom_ = currentImage_->width != 0u
                ? static_cast<float>(sourceWidth) / static_cast<float>(currentImage_->width)
                : 1.0f;
            zoomTarget_ = actualZoom_;
            return;
        }
        if (normalViewLockActive_ && CanToggleNormalViewLock()) {
            ApplyNormalViewLockState(false);
            return;
        }
        if (!currentImage_ || settings_.autoFit) {
            fitMode_ = true;
            return;
        }
        const RECT viewport = ImageViewportRect();
        const float width = static_cast<float>(std::max<LONG>(1, viewport.right - viewport.left));
        const float height = static_cast<float>(std::max<LONG>(1, viewport.bottom - viewport.top));
        // Auto-fit disabled means 1:1 by default, except when 1:1 would exceed
        // the current canvas. Large images still open fitted and the user can
        // explicitly switch to 100% from the context menu.
        fitMode_ = currentImage_->width > width || currentImage_->height > height;
    }

    void ResetViewForNewImage(bool forceFastBrowseFit = false) {
        ResetOverscrollRuntime(false);
        ResetBrowseWheelZoomGroup();
        CancelPendingForegroundPresentation();
        deferredBrowseViewReset_ = false;
        deferredBrowseForceFit_ = false;
        // Navigation deliberately leaves the previous GPU bitmap on screen until
        // its replacement is uploadable. If that presentation is an animation,
        // do not reset its transform to Fit in the gap: Fit/zoom/pan become the
        // new-image state and are applied only after DisplayLoadedImage swaps.
        const bool deferOldAnimationPresentation = currentImage_ &&
            ((navigationAwaitingNewFrame_ && !currentImageMatchesSource_) ||
             currentImage_->IsAnimated() || currentImage_->animationSource ||
             HasExtension(displayedSourceIdentityPath_, {L".gif"}));
        const bool preserveLockedView = !forceFastBrowseFit && normalViewLockActive_ &&
            workspaceMode_ == WorkspaceMode::Normal && !SequenceActive() &&
            !pdfRuntime_.DocumentActive() && !editWorkspaceRuntime_.Active();
        if (forceFastBrowseFit) {
            normalViewLockSuspendedByFastBrowse_ = true;
        } else {
            if (preserveLockedView) SyncNormalViewLockIfZoomModified();
            normalViewLockSuspendedByFastBrowse_ = false;
        }
        const bool preserveZoomMode = !forceFastBrowseFit && !preserveLockedView && settings_.rememberZoomMode &&
            !CurrentSourceIsGif() && currentImage_ &&
            workspaceMode_ == WorkspaceMode::Normal && !SequenceActive();
        // A navigation may arrive during the short Fit/100% transition. Preserve
        // the user's requested target, not the stale pre-animation state.
        const bool rememberedFitMode = zoomAnimating_ ? zoomAnimTargetFit_ : fitMode_;
        const float rememberedZoom = std::clamp(
            zoomAnimating_ && !zoomAnimTargetFit_ ? zoomAnimTargetScale_ : actualZoom_,
            0.02f, 64.0f);
        pendingDefaultView_ = !forceFastBrowseFit && !preserveZoomMode;
        if (deferOldAnimationPresentation) {
            // The old bitmap and its transform form one retained presentation.
            // Apply the new target's default only after its bitmap is uploadable.
            deferredBrowseViewReset_ = true;
            deferredBrowseForceFit_ = forceFastBrowseFit;
            if (forceFastBrowseFit) pendingDefaultView_ = true;
            ++ocrImageGeneration_;
            CancelOcr();
            imageLoad_.ClearRawActualSizeUpgrade();
            imageCache_.SetViewportPrefetchPaused(false);
            KillTimer(hwnd_, kViewportInteractionSettleTimerId);
            CancelCropMode(false);
            fasticc::AppendDiagnosticLogVerbose(
                L"GIF_HANDOFF",
                L"defer-view-reset until bitmap swap");
            return;
        }
        ExitColorSampler(false);
        ++ocrImageGeneration_;
        CancelOcr();
        StopSmoothZoomTicker();
        StopGifAnimation();
        StopSequenceTimer();
        zoomAnimating_ = false;
        zoomEaseInOut_ = false;
        rotationVisualActive_ = false;
        rotationVisualStartedAt_ = 0u;
        normalRectVisualActive_ = false;
        normalRectVisualStartedAt_ = 0u;
        imageLoad_.ClearRawActualSizeUpgrade();
        fitMode_ = preserveZoomMode ? rememberedFitMode : true;
        actualZoom_ = preserveZoomMode && !rememberedFitMode ? rememberedZoom : 1.0f;
        zoomTarget_ = actualZoom_;
        // Never carry an old composition's pan position into the next image.
        panX_ = 0.0f;
        panY_ = 0.0f;
        panning_ = false;
        imageCache_.SetViewportPrefetchPaused(false);
        KillTimer(hwnd_, kViewportInteractionSettleTimerId);
        // A tiny fast-browse frame is a navigation HUD, not a 1:1 viewing
        // decision. Always fit it to the canvas so 720px thumbnails never appear
        // as a small island on a black/gray field while the key is held.
        sequenceSession_.CompleteFrameLoad();
        CancelCropMode(false);
    }

    void FinalizeDeferredBrowseView() {
        if (!deferredBrowseViewReset_) return;
        deferredBrowseViewReset_ = false;
        const bool lockedView = !deferredBrowseForceFit_ && normalViewLockActive_ &&
            workspaceMode_ == WorkspaceMode::Normal && !SequenceActive() &&
            !pdfRuntime_.DocumentActive() && !editWorkspaceRuntime_.Active() &&
            !CurrentSourceUsesEmbeddedAnimation();
        const bool rememberZoom = !deferredBrowseForceFit_ && !lockedView &&
            settings_.rememberZoomMode && !CurrentSourceUsesEmbeddedAnimation();
        const bool requestedFit = zoomAnimating_ ? zoomAnimTargetFit_ : fitMode_;
        const float requestedZoom = zoomAnimating_ && !zoomAnimTargetFit_ ? zoomAnimTargetScale_ : actualZoom_;
        StopSmoothZoomTicker(); zoomAnimating_ = false; zoomEaseInOut_ = false;
        StopGifAnimation(); StopSequenceTimer();
        rotationVisualActive_ = false; normalRectVisualActive_ = false;
        panX_ = 0.0f; panY_ = 0.0f;
        panning_ = false;
        if (lockedView) {
            ApplyNormalViewLockState(false);
        } else if (rememberZoom) {
            fitMode_ = requestedFit;
            actualZoom_ = requestedFit ? 1.0f : std::clamp(requestedZoom,0.02f,64.0f);
            zoomTarget_ = actualZoom_;
        }
        if (deferredBrowseForceFit_) {
            normalViewLockSuspendedByFastBrowse_ = true;
            fitMode_ = true; actualZoom_ = 1.0f; zoomTarget_ = actualZoom_;
        }
        deferredBrowseForceFit_ = false;
    }

    void CancelPendingForegroundPresentation() {
        if (!pendingForeground_.active) return;
        fasticc::AppendDiagnosticLogVerbose(L"PRESENT", L"cancel cooperative upload generation=" +
            std::to_wstring(pendingForeground_.generation) + L" currentGeneration=" +
            std::to_wstring(imageLoad_.CurrentGeneration()) + L" rows=" +
            std::to_wstring(pendingForeground_.uploadedRows) + L" tiles=" +
            std::to_wstring(pendingForeground_.stagingTiles.resources.size()) + L" source=" + pendingForeground_.path);
        KillTimer(hwnd_, kCooperativePresentationTimerId);
        if (!pendingForeground_.qualityResult)
            imageLoad_.EndForegroundPresentationIfOwner(pendingForeground_.ticket);
        else {
            KillTimer(hwnd_, kFullResolutionStableCommitTimerId);
            stableFullResolutionViewSnapshot_ = {};
            stableFullResolutionCommitDeadline_ = 0u;
        }
        SafeRelease(pendingForeground_.stagingBitmap);
        pendingForeground_ = {};
        imageCache_.NotifyPrefetchWorkers();
    }

    bool IsCurrentPendingForeground() const {
        if (!pendingForeground_.active) return false;
        if (imageLoad_.CurrentGeneration() != pendingForeground_.generation) return false;
        const auto* quality = pendingForeground_.qualityResult.get();
        const auto lane = quality && quality->backgroundUpgrade
            ? fasticc::ViewerPipelineLane::Upgrade : fasticc::ViewerPipelineLane::Foreground;
        if (!viewerPipeline_.CanCommit(lane, pendingForeground_.ticket)) return false;
        if (quality && (!CooperativePresentationContextCurrent() ||
                quality->contentRevision != contentMutationRevision_ ||
                (quality->backgroundUpgrade && quality->upgradeEpoch != imageLoad_.CurrentUpgradeEpoch()) ||
                pendingForeground_.monitorProfile != monitorProfilePath_ ||
                pendingForeground_.colorGeneration != monitorColorRefreshGeneration_ || blackWhitePreview_)) return false;
        if (!SamePath(pendingForeground_.path, CurrentSourcePath())) return false;
        // Different logical sources may legitimately have different identities while
        // the previous frame remains visible. For the same source path, however,
        // do not commit a pending frame whose stable identity differs from the
        // frame currently presented for that path.
        if (currentImageMatchesSource_ && displayedSourceIdentity_.valid &&
            pendingForeground_.identity.valid &&
            SamePath(pendingForeground_.path, displayedSourceIdentityPath_) &&
            !SameFileIdentity(pendingForeground_.identity, displayedSourceIdentity_)) {
            return false;
        }
        return true;
    }

    bool IsCurrentForegroundDecode() const {
        const auto foreground = viewerPipeline_.Snapshot(fasticc::ViewerPipelineLane::Foreground);
        return foreground.active && foreground.windowAlive && !foreground.closing &&
            imageLoad_.IsForegroundDecodeOwnerGeneration(foreground.generation) &&
            foreground.sourceIdentity == ToLower(
                std::filesystem::path(CurrentSourcePath()).lexically_normal().wstring());
    }

    bool CooperativePresentationContextCurrent() const {
        if (workspaceMode_ != WorkspaceMode::Normal) return false;
        if (SequenceActive() || IsCompareVisualMode() || IsChromaMode()) return false;
        if (editWorkspaceRuntime_.Active() || PsdQuickEditActive() || AiElementEditActive()) return false;
        if (pdfRuntime_.DocumentActive()) return false;
        if (CurrentBrowseContentIsModel() || modelStaticPreviewActive_ ||
            advancedPreviewHost_.AdvancedActive() || advancedPreviewHost_.Browse2DActive() ||
            PreviewSurfacePresentationActiveOrPending()) return false;
        if (blackWhitePreview_) return false;
        return true;
    }

    bool ShouldUseCooperativePresentation(const std::shared_ptr<DecodedImage>& image) const {
        if (!image || image->width == 0 || image->height == 0) return false;
        if (!CooperativePresentationContextCurrent() || image->IsAnimated()) return false;
        // ViewportReady is the navigation first-frame contract. Its bounded
        // raster is intentionally small enough for one D2D upload; slicing it
        // through WM_TIMER turns a ~5-15 ms upload into 100-300+ ms of visible
        // latency. Keep cooperative staging only for oversized Native/detail
        // payloads that are not already sufficient bounded browse frames.
        if (image->displayProxy && RasterReadyForViewport(image)) return false;
        const uint64_t imageBytes = static_cast<uint64_t>(image->width) * image->height * 4ull;
        if (!BenchmarkDirectNativeEnabled()) {
            const RECT viewport = ImageFitViewportRect();
            const UINT width = static_cast<UINT>(std::max<LONG>(1, viewport.right - viewport.left));
            const UINT height = static_cast<UINT>(std::max<LONG>(1, viewport.bottom - viewport.top));
            // A source already fitting this viewport is bounded browse data
            // even when it is Native. Do not stretch its first upload across
            // timer ticks solely because displayProxy is false.
            if (RasterReadyForViewport(image, width, height) &&
                image->width <= width && image->height <= height) return false;
        }
        if (imageBytes < 8ull * 1024ull * 1024ull) return false;
        return true;
    }

    void TraceBrowseView(const wchar_t* event) const {
        if (!fasticc::VerboseDiagnosticsEnabled() || !currentImage_ || !bitmap_ ||
            (!currentImageMatchesSource_ && !(currentImage_->progressiveDraft &&
                SamePath(displayedSourceIdentityPath_, CurrentSourcePath()))) ||
            !CooperativePresentationContextCurrent()) return;
        const D2D1_RECT_F destination = DestinationRect();
        const auto viewSize = ViewportImageSize();
        fasticc::AppendDiagnosticLogVerbose(event,
            L"qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
            L" qpc_hz=" + std::to_wstring(qpcFrequency_.QuadPart) +
            L" revision=" + std::to_wstring(fullResolutionViewInteractionRevision_) +
            L" generation=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
            L" presentation=" + std::to_wstring(presentationSerial_) +
            L" width=" + std::to_wstring(CurrentScale() * currentImage_->width) +
            L" targetWidth=" + std::to_wstring((fitMode_ ? FitScale() : zoomTarget_) * currentImage_->width) +
            L" view=" + std::to_wstring(viewSize.cx) + L"x" + std::to_wstring(viewSize.cy) +
            L" bitmap=" + std::to_wstring(currentImage_->width) + L"x" + std::to_wstring(currentImage_->height) +
            L" source=" + std::to_wstring(currentImage_->sourceWidth) + L"x" +
                std::to_wstring(currentImage_->sourceHeight) +
            L" sourceGeometryVerified=" + std::to_wstring(currentImage_->sourceGeometryVerified ? 1 : 0) +
            L" left=" + std::to_wstring(destination.left) +
            L" top=" + std::to_wstring(destination.top) +
            L" height=" + std::to_wstring(destination.bottom - destination.top) +
            L" path=" + CurrentSourcePath());
    }

    bool BeginCooperativeForegroundPresentation(
        const std::wstring& displayedPath,
        const std::shared_ptr<DecodedImage>& image,
        const FileIdentityRecord* knownIdentity,
        const std::shared_ptr<DecodedImage>& baselineOverride,
        const std::shared_ptr<DecodedImage>& previousImage,
        bool previousMatchesSource,
        std::unique_ptr<AsyncLoadResult> qualityResult = {}) {
        fasticc::ScopedPerformanceStage uploadTiming(fasticc::PerformanceStage::D2dUpload,
            qualityResult ? L"reason=quality-upload-begin" : L"reason=foreground-upload-begin");
        CancelPendingForegroundPresentation();

        if (FAILED(EnsureRenderTarget()) || !renderTarget_) {
            return false;
        }
        const bool tiled = RequiresTiledD2dPresentation(*image);
        // Existing first-frame fallback owns oversized normal presentations.
        if (tiled && !qualityResult) return false;
        if (image->width > std::numeric_limits<UINT>::max() / 4u) return false;

        const std::vector<BYTE>& normalPixels = image->displayPixels.empty()
            ? image->srgbPixels
            : image->displayPixels;
        const uint64_t requiredBytes = static_cast<uint64_t>(image->width) * image->height * 4ull;
        if (normalPixels.size() < requiredBytes) {
            return false;
        }

        Microsoft::WRL::ComPtr<ID2D1Bitmap> staging;
        D2dTiledPresentation stagingTiles;
        std::vector<fasticc::TiledPresentationTile> tileLayout;
        UINT sliceRows = 0u;
        UINT firstSliceRows = 0u;
        if (tiled) {
            if (!PrepareCooperativeD2dTiles(image, stagingTiles, tileLayout, &staging)) return false;
        } else {
            const HRESULT hr = CreateEmptyD2dUploadBitmap(*image, &staging);
            if (FAILED(hr) || !staging) return false;

            const UINT pitch = image->width * 4u;
            const UINT sliceBytes = qualityResult && !qualityResult->earlyFitQuality &&
                !WheelQualityDeadline(qualityResult.get())
                ? 8388608u : 2097152u;
            sliceRows = std::max(1u, sliceBytes / pitch);
            firstSliceRows = std::min(sliceRows, image->height);
            const D2D1_RECT_U firstRect = D2D1::RectU(0, 0, image->width, firstSliceRows);
            if (FAILED(staging->CopyFromMemory(&firstRect, normalPixels.data(), pitch))) return false;
        }

        pendingForeground_.active = true;
        pendingForeground_.generation = imageLoad_.CurrentGeneration();
        // A quality replacement keeps the original lane/ticket. Only an actual
        // first-frame upload acquires the existing foreground presentation lease.
        pendingForeground_.ticket = qualityResult ? qualityResult->ticket : viewerPipeline_.Begin(
            fasticc::ViewerPipelineLane::Foreground,
            ToLower(std::filesystem::path(displayedPath).lexically_normal().wstring()));
        if (!qualityResult) imageLoad_.BeginForegroundPresentation(pendingForeground_.ticket);
        pendingForeground_.path = displayedPath;
        pendingForeground_.identity = (knownIdentity && knownIdentity->valid)
            ? *knownIdentity : CachedFolderIdentity(displayedPath);
        pendingForeground_.image = image;
        pendingForeground_.baselineImage = baselineOverride;
        pendingForeground_.stagingBitmap = staging.Detach();
        pendingForeground_.stagingTiles = std::move(stagingTiles);
        pendingForeground_.tileLayout = std::move(tileLayout);
        pendingForeground_.totalRows = image->height;
        pendingForeground_.uploadedRows = firstSliceRows;
        pendingForeground_.sliceRows = sliceRows;
        pendingForeground_.pendingDefaultView = pendingDefaultView_;
        pendingForeground_.monitorProfile = monitorProfilePath_;
        pendingForeground_.colorGeneration = monitorColorRefreshGeneration_;
        pendingForeground_.qualityResult = std::move(qualityResult);

        if (BrowseDiagEnabled()) {
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=coop_begin qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(pendingForeground_.generation) +
                L" quality=" + std::to_wstring(pendingForeground_.qualityResult ? 1 : 0) +
                L" tiles=" + std::to_wstring(pendingForeground_.tileLayout.size()) +
                L" totalRows=" + std::to_wstring(image->height) +
                L" firstRows=" + std::to_wstring(firstSliceRows) +
                L" path=" + displayedPath);
        }
        if (PendingForegroundUploadComplete()) {
            if (pendingForeground_.qualityResult) TryCommitPendingFullResolutionIfStable();
            else FinalizeCooperativeForegroundPresentation();
            return true;
        }

        currentImage_ = previousImage;
        currentImageMatchesSource_ = previousMatchesSource;
        fasticc::AppendDiagnosticLogVerbose(L"PRESENT", L"cooperative foreground staging generation=" +
            std::to_wstring(pendingForeground_.generation) + L" rows=" + std::to_wstring(firstSliceRows) +
            L"/" + std::to_wstring(image->height) + L" tiles=" +
            std::to_wstring(pendingForeground_.tileLayout.size()) + L" source=" + displayedPath);
        if (SetTimer(hwnd_, kCooperativePresentationTimerId, 0, nullptr) == 0u) {
            CancelPendingForegroundPresentation();
            return false;
        }
        return true;
    }

    bool PendingForegroundUploadComplete() const noexcept {
        return pendingForeground_.tileLayout.empty()
            ? pendingForeground_.uploadedRows >= pendingForeground_.totalRows
            : pendingForeground_.stagingTiles.resources.size() == pendingForeground_.tileLayout.size();
    }

    bool HasCooperativeUploadTurnBudget(std::int64_t started) const noexcept {
        return (fasticc::QueryPerformanceTicks() - started) * 1000.0 /
            static_cast<double>(std::max<LONGLONG>(1, qpcFrequency_.QuadPart)) < 4.0;
    }

    void StepCooperativeTiledQualityUpload() {
        const auto started = fasticc::QueryPerformanceTicks();
        const auto& image = *pendingForeground_.image;
        const auto& pixels = image.displayPixels.empty() ? image.srgbPixels : image.displayPixels;
        auto& staged = pendingForeground_.stagingTiles;
        do {
            fasticc::ScopedPerformanceStage timing(fasticc::PerformanceStage::D2dUpload, L"reason=quality-tile");
            const auto& tile = pendingForeground_.tileLayout[staged.resources.size()];
            const HRESULT hr = ControlledGuiValidationMode() && controlledCooperativeUploadFailure_
                ? E_FAIL : AppendD2dPresentationTile(staged, pixels, tile);
            if (FAILED(hr)) {
                fasticc::AppendDiagnosticLog(L"PRESENT", L"quality tile upload failed; keeping complete previous frame");
                CancelPendingForegroundPresentation();
                return;
            }
        } while (!PendingForegroundUploadComplete() && HasCooperativeUploadTurnBudget(started));
        if (PendingForegroundUploadComplete()) {
            KillTimer(hwnd_, kCooperativePresentationTimerId);
            TryCommitPendingFullResolutionIfStable();
        }
    }

    void StepCooperativeForegroundPresentation() {
        if (!pendingForeground_.active) {
            KillTimer(hwnd_, kCooperativePresentationTimerId);
            return;
        }
        if (!IsCurrentPendingForeground()) {
            fasticc::AppendDiagnosticLogVerbose(L"PRESENT", L"stale cooperative owner generation=" +
                std::to_wstring(pendingForeground_.generation) + L" source=" + pendingForeground_.path);
            CancelPendingForegroundPresentation();
            return;
        }
        if (!renderTarget_ || !pendingForeground_.stagingBitmap) {
            CancelPendingForegroundPresentation();
            return;
        }
        if (PendingForegroundUploadComplete()) {
            KillTimer(hwnd_, kCooperativePresentationTimerId);
            if (pendingForeground_.qualityResult) TryCommitPendingFullResolutionIfStable();
            else FinalizeCooperativeForegroundPresentation();
            return;
        }

        if (pendingForeground_.qualityResult) {
            const auto now = GetTickCount64();
            const auto wheelDeadlineForResult = WheelQualityDeadline(pendingForeground_.qualityResult.get());
            const auto deadline = std::max(stableFullResolutionCommitDeadline_, wheelDeadlineForResult);
            const bool interactionActive = FullResolutionCommitDirectInteractionActive() ||
                now < WheelProtectionDeadline(wheelDeadlineForResult);
            const UINT delay = interactionActive
                ? (wheelDeadlineForResult ? kWheelStableCommitMs : kFullResolutionStableCommitMs)
                : now < deadline ? static_cast<UINT>(deadline - now) : 0u;
            if (delay || pendingForeground_.waitingForStableView) {
                // SetTimer replaces the periodic interval, so a stability wait
                // must not become the interval for all subsequent upload turns.
                if (SetTimer(hwnd_, kCooperativePresentationTimerId, delay, nullptr) == 0u) {
                    fasticc::AppendDiagnosticLog(L"PRESENT", L"unable to re-arm cooperative quality upload");
                    CancelPendingForegroundPresentation();
                    return;
                }
                pendingForeground_.waitingForStableView = delay != 0u;
                if (delay) return;
            }
        }
        if (!pendingForeground_.tileLayout.empty()) {
            StepCooperativeTiledQualityUpload();
            return;
        }
        const auto sliceStarted = fasticc::QueryPerformanceTicks();
        do {
            const UINT totalRows = pendingForeground_.totalRows;
            const UINT startRow = pendingForeground_.uploadedRows;
            const UINT rowsToUpload = std::min(pendingForeground_.sliceRows, totalRows - startRow);
            const UINT endRow = startRow + rowsToUpload;

            fasticc::ScopedPerformanceStage uploadTiming(fasticc::PerformanceStage::D2dUpload,
                pendingForeground_.qualityResult ? L"reason=quality-slice" : L"reason=foreground-slice");
            const HRESULT hr = CopyD2dUploadRows(pendingForeground_.stagingBitmap,
                *pendingForeground_.image, startRow, endRow);
            if (FAILED(hr)) {
                if (pendingForeground_.qualityResult) {
                    fasticc::AppendDiagnosticLog(L"PRESENT", L"quality upload failed; keeping complete previous frame");
                    CancelPendingForegroundPresentation();
                    return;
                }
                const std::wstring fallbackPath = pendingForeground_.path;
                const std::shared_ptr<DecodedImage> fallbackImage = pendingForeground_.image;
                const FileIdentityRecord fallbackIdentity = pendingForeground_.identity;
                const std::shared_ptr<DecodedImage> fallbackBaseline = pendingForeground_.baselineImage;
                const bool applyPendingDefaultView = pendingForeground_.pendingDefaultView;
                CancelPendingForegroundPresentation();

                ID2D1Bitmap* replacement = nullptr;
                const HRESULT fallbackHr = fallbackImage
                    ? CreateBitmapForImage(*fallbackImage, &replacement)
                    : E_FAIL;
                if (SUCCEEDED(fallbackHr) && replacement &&
                    SamePath(fallbackPath, CurrentSourcePath())) {
                    ReleaseCurrentImagePresentation();
                    bitmap_ = replacement;
                    replacement = nullptr;
                    currentImage_ = fallbackImage;
                    currentImageMatchesSource_ = true;
                    displayedSourceIdentity_ = fallbackIdentity;
                    displayedSourceIdentityPath_ = fallbackPath;
                    RefreshCurrentImageFileInfo(&fallbackIdentity);
                    if (applyPendingDefaultView || CurrentSourceUsesEmbeddedAnimation()) {
                        ApplyConfiguredInitialView();
                        pendingDefaultView_ = false;
                    }
                    CommitNormalForegroundImage(fallbackImage, fallbackIdentity, false, fallbackBaseline);
                } else {
                    SafeRelease(replacement);
                    currentImageMatchesSource_ = currentImageMatchesSource_ &&
                        SamePath(displayedSourceIdentityPath_, CurrentSourcePath());
                    navigationAwaitingNewFrame_ = false;
                    FinalizeExpiredNavigationFeedback();
                    RefreshUiFeedbackTicker();
                    fasticc::AppendDiagnosticLogVerbose(
                        L"PRESENT",
                        L"cooperative fallback failed hr=" + std::to_wstring(static_cast<long>(fallbackHr)) +
                        L" source=" + CurrentSourcePath());
                    RetireNormalThumbnailBrowserCloseForFailedTarget(fallbackPath);
                    UpdateTitle();
                    InvalidateImagePresentation();
                }
                return;
            }

            pendingForeground_.uploadedRows = endRow;
            if (pendingForeground_.uploadedRows >= totalRows) {
                KillTimer(hwnd_, kCooperativePresentationTimerId);
                if (pendingForeground_.qualityResult) TryCommitPendingFullResolutionIfStable();
                else FinalizeCooperativeForegroundPresentation();
                return;
            }
            // First-frame uploads use one slice per turn. Quality uploads can
            // use the remaining four-millisecond budget before yielding to input.
        } while (pendingForeground_.qualityResult && HasCooperativeUploadTurnBudget(sliceStarted));
    }

    void FinalizeCooperativeForegroundPresentation() {
        if (!IsCurrentPendingForeground()) {
            CancelPendingForegroundPresentation();
            return;
        }
        if (pendingForeground_.qualityResult) {
            auto ready = std::move(pendingForeground_.qualityResult);
            ID2D1Bitmap* prepared = pendingForeground_.stagingBitmap;
            D2dTiledPresentation preparedTiles = std::move(pendingForeground_.stagingTiles);
            pendingForeground_.stagingBitmap = nullptr;
            pendingForeground_ = {};
            ready->stableCommitApproved = true;
            const bool earlyFitQuality = ready->earlyFitQuality || ready->viewportQualityUpgrade;
            if (CommitZoomDetailUpgradeAtomic(std::move(ready), prepared, std::move(preparedTiles)) &&
                earlyFitQuality) {
                PromoteSettledBrowsePreviewIfNeeded();
            }
            ResumeDeferredExpandedBrowsePrefetchIfReady();
            return;
        }
        fasticc::AppendDiagnosticLogVerbose(L"PRESENT", L"complete cooperative upload generation=" +
            std::to_wstring(pendingForeground_.generation) + L" source=" + pendingForeground_.path);
        if (BrowseDiagEnabled()) {
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=coop_end qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(pendingForeground_.generation) +
                L" path=" + pendingForeground_.path);
        }
        const std::wstring path = pendingForeground_.path;
        const std::shared_ptr<DecodedImage> image = pendingForeground_.image;
        const FileIdentityRecord identity = pendingForeground_.identity;
        const std::shared_ptr<DecodedImage> baselineOverride = pendingForeground_.baselineImage;
        const bool applyPendingDefaultView = pendingForeground_.pendingDefaultView;
        ID2D1Bitmap* finalBitmap = pendingForeground_.stagingBitmap;
        const fasticc::UiAsyncTicket presentationTicket = pendingForeground_.ticket;
        pendingForeground_.stagingBitmap = nullptr;
        pendingForeground_.active = false;
        imageLoad_.EndForegroundPresentationIfOwner(presentationTicket);
        imageCache_.NotifyPrefetchWorkers();

        if (!SamePath(path, CurrentSourcePath())) {
            SafeRelease(finalBitmap);
            return;
        }
        const bool switchedFile = !SamePath(displayedSourceIdentityPath_, path);
        ReleaseCurrentImagePresentation();
        bitmap_ = finalBitmap;
        currentBitmapPayload_ = image;
        currentImage_ = image;
        currentImageMatchesSource_ = true;
        displayedSourceIdentity_ = identity;
        displayedSourceIdentityPath_ = path;
        RefreshCurrentImageFileInfo(&identity);
        if (applyPendingDefaultView || CurrentSourceUsesEmbeddedAnimation()) {
            ApplyConfiguredInitialView();
            pendingDefaultView_ = false;
        } else if (switchedFile && !navigationState_.fast && normalViewLockActive_ &&
                   CanToggleNormalViewLock() && !CurrentSourceUsesEmbeddedAnimation()) {
            ApplyNormalViewLockState(false);
        }
        CommitNormalForegroundImage(image, identity, false, baselineOverride);
        ResumeDeferredExpandedBrowsePrefetchIfReady();
    }

    void CommitNormalForegroundImage(
        const std::shared_ptr<DecodedImage>& image,
        const FileIdentityRecord& identity,
        bool usedNormalGpuCache,
        const std::shared_ptr<DecodedImage>& baselineOverride = nullptr) {
        NavigationUiTrace uiTrace(L"CommitNormalForegroundImage", navigationActiveSerial_, imageLoad_.CurrentGeneration());
        FinalizeDeferredBrowseView();
        const std::wstring displayedPath = CurrentSourcePath();
        // The bitmap commit is the authoritative point where this logical path
        // becomes the current presentation/cache centre. Prefetch handoff may
        // arrive from a cache entry stored as non-current, so do not wait for
        // post-paint neighbour scheduling to correct the cache centre.
        imageCache_.SetCurrentCachePath(LogicalCacheKey(displayedPath));
        const bool firstTargetFrame = navigationAwaitingNewFrame_;
        navigationAwaitingNewFrame_ = false;
        if (currentImageInfoExpanded_ && SamePath(currentImageInfoExpandedPath_, displayedPath)) {
            StartShootingInfoRead();
        }
        if (firstTargetFrame) {
            RecordNavigationSlaMetric(
                fasticc::PerformanceStage::NavigationFirstTarget,
                navigationFirstTargetMetricRecorded_);
        }
        if (RasterReadyForViewport(image)) {
            RecordNavigationSlaMetric(
                fasticc::PerformanceStage::NavigationViewportReady,
                navigationViewportReadyMetricRecorded_);
        }
        // A discrete first-frame fallback is only useful until the real target
        // bitmap commits. Cancel its cache/thumbnail probe immediately so it
        // cannot consume work or replace the higher-quality current frame.
        if (!navigationState_.fast && fastBrowseFeedbackSessionActive_) {
            InvalidateFastBrowseFeedbackSession();
        }
        if (navigationInputStartedAt_ != 0u) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_PRESENT",
                L"serial=" + std::to_wstring(navigationActiveSerial_) +
                L" generation=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
                L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" elapsedMs=" + std::to_wstring(NavigationInputElapsedMs()) +
                L" gpuCache=" + std::to_wstring(usedNormalGpuCache ? 1 : 0) +
                L" path=" + displayedPath);
        }
        if (previewSurfaceRasterHandoffPending_) {
            retirePreviewSurfaceAfterRasterPaint_ = true;
        }
        // A slow decode can arrive after the orange band has already reached
        // the end of its lifetime. Re-arm/retire feedback from the frame commit
        // path so cleanup does not depend on another unrelated UI event.
        FinalizeExpiredNavigationFeedback();
        RefreshUiFeedbackTicker();
        if (deleteVisualState_ == DeleteVisualState::AwaitingReplacement && !deleteVisualPath_.empty() &&
            !SamePath(displayedPath, deleteVisualPath_)) {
            StartDeleteExitAnimation();
        }
        BeginImagePresentationEpoch(L"normal-foreground");
        lastStableViewInteractionTime_ = GetTickCount64();
        lastStableViewSnapshot_ = CaptureStableFullResolutionViewSnapshot();
        firstDrawPresentationSerial_ = presentationSerial_;
        imageReadyQpc_ = fasticc::QueryPerformanceTicks();
        firstDrawPending_ = true;
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_COMMIT",
                L"serial=" + std::to_wstring(navigationActiveSerial_) +
                L" generation=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
                L" presentation=" + std::to_wstring(presentationSerial_) +
                L" bitmap=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(bitmap_)) +
                L" path=" + displayedPath);
        }
        fasticc::AppendDiagnosticLogVerbose(L"NAV_FIRST_PRESENT",
            L"source=" + std::wstring(image && image->firstFrameOnly ? L"raster-first-frame" : L"raster") +
            L" viewportReady=" + std::to_wstring(RasterReadyForViewport(image) ? 1 : 0) +
            L" serial=" + std::to_wstring(navigationActiveSerial_) +
            L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
            L" generation=" + std::to_wstring(imageLoad_.CurrentGeneration()) + L" path=" + displayedPath);
        if (RasterReadyForViewport(image)) fasticc::AppendDiagnosticLogVerbose(L"VIEWPORT_READY",
            L"serial=" + std::to_wstring(navigationActiveSerial_) +
            L" generation=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
            L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) + L" path=" + displayedPath);
        if (image && !image->displayProxy) fasticc::AppendDiagnosticLogVerbose(L"NATIVE_COMMIT",
            L"destination=presentation serial=" + std::to_wstring(navigationActiveSerial_) +
            L" generation=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
            L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) + L" path=" + displayedPath);
        // Do not make folder enumeration hostage to the first successful
        // present.  The usual WM_PAINT path still wins and shortens the
        // delay, while this fallback guarantees that a committed CMYK TIFF
        // cannot leave files_ permanently at the one-item startup seed.
        ArmDeferredFolderScanCommitFallback();
        if (pendingRotationVisualDirection_ != 0 &&
            !pendingRotationVisualPath_.empty() && SamePath(displayedPath, pendingRotationVisualPath_)) {
            StartRotationVisualAnimation(pendingRotationVisualDirection_ > 0);
        } else if (pendingRotationVisualDirection_ != 0) {
            pendingRotationVisualDirection_ = 0;
            pendingRotationVisualPath_.clear();
        }
        if (!usedNormalGpuCache) CacheNormalGpuBitmap(displayedPath, image, &identity);
        diskBaselineImage_ = baselineOverride ? baselineOverride : currentImage_;
        RefreshSequenceAvailability();
        UpdateTitle();
        // First paint owns the foreground critical path. Neighbour and temporary
        // group work resumes immediately after this presentation reaches EndDraw.
        // Each arm gets a new token so a queued message from an older presentation
        // cannot run housekeeping for this frame before this frame has painted.
        ++postPaintBrowseHousekeepingToken_;
        postPaintBrowsePrefetchPending_ = true;
        if (IsSequenceWorkspace() && sequenceSession_.Frames().size() > 1) {
            StopGifAnimation();
            if (SequenceUsesEmbeddedAnimation()) {
                currentImage_ = sequenceSession_.AnimatedSource() ? sequenceSession_.AnimatedSource() : image;
                currentAnimationFrame_ = std::min(sequenceSession_.Cursor(),
                    currentImage_->animationSrgbFrames.size() - 1u);
                TryShowSequenceFrame(currentAnimationFrame_, false);
                TryStartBufferedSequencePlayback();
            } else {
                UploadSequenceFrameToGpu(sequenceSession_.Frames()[sequenceSession_.Cursor()], image);
                SelectGpuSequenceFrame(sequenceSession_.Frames()[sequenceSession_.Cursor()]);
                UploadSequenceFramesToGpu(12);
                TryStartBufferedSequencePlayback();
            }
        } else {
            StartGifAnimation();
        }
        MaybeStartStartupAutoCompare();
        FinalizeNormalThumbnailBrowserCloseIfReady(false);
        UpdateToolbarState();
        ApplyNavigationWheelZoom();
        if (!SequenceActive() && !IsCompareVisualMode() &&
            !editWorkspaceRuntime_.Session().Active() && !dirty_ &&
            editWorkspaceRuntime_.Recipe().Empty()) {
            const LogicalPathKey displayedKey = LogicalCacheKey(displayedPath);
            if (recipeSave_.HasQueuedSource(displayedPath, displayedKey)) {
                if (const auto pendingPreview =
                        recipeSave_.PendingPreviewForSource(displayedPath, identity, displayedKey)) {
                    if (pendingPreview != currentImage_) {
                        if (pendingPreview->displayPixels.empty()) {
                            RefreshDisplayPixels(*pendingPreview);
                        }
                        ID2D1Bitmap* pendingBitmap = nullptr;
                        D2dTiledPresentation pendingTiles;
                        if (SUCCEEDED(PrepareD2dPresentation(pendingPreview, &pendingBitmap, pendingTiles)) &&
                            pendingBitmap) {
                            ReleaseCurrentImagePresentation();
                            bitmap_ = pendingBitmap;
                            normalTiledPresentation_ = std::move(pendingTiles);
                            currentImage_ = pendingPreview;
                            currentBitmapPayload_ = currentImage_;
                            currentImageMatchesSource_ = false;
                            ApplyConfiguredInitialView();
                        } else {
                            SafeRelease(pendingBitmap);
                        }
                    }
                }
            } else if (const auto failedSave = recipeSave_.FindFailedSave(displayedPath, displayedKey)) {
                if (failedSave->editSessionSave) {
                    TryRestoreFailedDetachedEditSession(*failedSave, identity);
                }
            }
        }
        InvalidateImagePresentation();
    }

    void DisplayLoadedImage(
        const std::shared_ptr<DecodedImage>& image,
        const FileIdentityRecord* knownIdentity = nullptr,
        const std::shared_ptr<DecodedImage>& baselineOverride = nullptr) {
        NavigationUiTrace uiTrace(L"DisplayLoadedImage", navigationActiveSerial_, imageLoad_.CurrentGeneration());
        CancelDelayedLoadOverlay();
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
        if (!image) return;

        const std::shared_ptr<DecodedImage> previousImage = currentImage_;
        const bool previousMatchesSource = currentImageMatchesSource_;
        const std::wstring previousDisplayedPath = displayedSourceIdentityPath_;
        const std::wstring displayedPath = CurrentSourcePath();
        FileIdentityRecord candidateIdentity = (knownIdentity && knownIdentity->valid)
            ? *knownIdentity : CachedFolderIdentity(displayedPath);

        {
            NavigationUiTrace phase(L"DisplayLoadedImage.HdrCheck",navigationActiveSerial_,imageLoad_.CurrentGeneration());
            if (usingFlipModelPipeline_ && !swapChainIsHdr16F_ && EnvD2dHdrMode() != 0 &&
                !hdr16FLatchedOnMonitor_ &&
                (image->usedEmbeddedIcc || CurrentSourcePrefersWideGamutOrHdr()) &&
                HostMonitorUsesAdvancedColorD2d(hwnd_)) {
                hdr16FLatchedOnMonitor_ = true;
                DiscardDeviceResources(false);
                EnsureRenderTarget();
            }
        }

        // Keep the already-presented image/bitmap logically paired until a complete
        // replacement bitmap exists. Navigation changes currentIndex_ before decode
        // completes, so mutating currentImage_ first can otherwise create a false
        // "new source + old GPU bitmap" presentation after an upload failure.
        ID2D1Bitmap* preparedBitmap = nullptr;
        D2dTiledPresentation preparedTiledPresentation;
        bool usedNormalGpuCache=false;
        {
            NavigationUiTrace phase(L"DisplayLoadedImage.CacheLookup",navigationActiveSerial_,imageLoad_.CurrentGeneration());
            usedNormalGpuCache=!SequenceActive() && !IsCompareVisualMode() &&
                AcquireNormalGpuBitmap(displayedPath,image,&preparedBitmap,knownIdentity);
        }
        if (BrowseDiagEnabled()) {
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=display_begin qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
                L" gpuCacheHit=" + std::to_wstring(usedNormalGpuCache ? 1 : 0) +
                L" w=" + std::to_wstring(image->width) +
                L" h=" + std::to_wstring(image->height) +
                L" srcW=" + std::to_wstring(image->sourceWidth) +
                L" srcH=" + std::to_wstring(image->sourceHeight) +
                L" proxy=" + std::to_wstring(image->displayProxy ? 1 : 0) +
                L" rawPrev=" + std::to_wstring(image->fromRawPreview ? 1 : 0) +
                L" psdPrev=" + std::to_wstring(image->fromPsdPreview ? 1 : 0) +
                L" firstFrame=" + std::to_wstring(image->firstFrameOnly ? 1 : 0) +
                L" path=" + displayedPath);
        }
        if (navigationInputStartedAt_ != 0u && usedNormalGpuCache) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_GPU_HIT",
                L"mode=cache elapsedMs=" + std::to_wstring(NavigationInputElapsedMs()) +
                L" path=" + displayedPath);
        }
        if (!usedNormalGpuCache && ShouldUseCooperativePresentation(image)) {
            if (BeginCooperativeForegroundPresentation(
                    displayedPath, image, knownIdentity, baselineOverride,
                    previousImage, previousMatchesSource)) {
                if (navigationInputStartedAt_ != 0u) {
                    fasticc::AppendDiagnosticLogVerbose(
                        L"NAV_GPU_MISS",
                        L"mode=cooperative elapsedMs=" +
                            std::to_wstring(NavigationInputElapsedMs()) +
                        L" path=" + displayedPath);
                }
                return;
            }
        }
        const bool acquiredNavigationGpuUploadFence =
            navigationInputStartedAt_ != 0u && !usedNormalGpuCache &&
            !imageLoad_.IsForegroundActive();
        if (acquiredNavigationGpuUploadFence) {
            // CPU ViewportReady is already available but GPU is not. Prevent
            // queued speculative neighbours from starting while the visible
            // target performs its synchronous upload.
            imageLoad_.SetForegroundActive(true);
        }
        const ULONGLONG gpuPrepareStartedAt = usedNormalGpuCache ? 0u : GetTickCount64();
        HRESULT hr=S_OK;
        if (!usedNormalGpuCache) {
            NavigationUiTrace phase(L"DisplayLoadedImage.GpuPrepare",navigationActiveSerial_,imageLoad_.CurrentGeneration());
            hr=PrepareD2dPresentation(image,&preparedBitmap,preparedTiledPresentation);
        }
        if (BrowseDiagEnabled() && !usedNormalGpuCache) {
            const ULONGLONG gpuPrepareEndedAt = GetTickCount64();
            const ULONGLONG gpuPrepareElapsed =
                gpuPrepareEndedAt >= gpuPrepareStartedAt
                ? gpuPrepareEndedAt - gpuPrepareStartedAt : 0u;
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=display_upload qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
                L" mode=sync uploadMs=" + std::to_wstring(gpuPrepareElapsed) +
                L" hr=" + std::to_wstring(static_cast<long>(hr)) +
                L" path=" + displayedPath);
        }
        if (navigationInputStartedAt_ != 0u && !usedNormalGpuCache) {
            const ULONGLONG gpuPrepareEndedAt = GetTickCount64();
            const ULONGLONG gpuPrepareElapsed =
                gpuPrepareEndedAt >= gpuPrepareStartedAt
                ? gpuPrepareEndedAt - gpuPrepareStartedAt : 0u;
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_GPU_MISS",
                L"mode=sync-upload uploadMs=" + std::to_wstring(gpuPrepareElapsed) +
                L" elapsedMs=" + std::to_wstring(NavigationInputElapsedMs()) +
                L" path=" + displayedPath);
        }
        if (SUCCEEDED(hr) && preparedBitmap) {
            ReleaseCurrentImagePresentation();
            bitmap_ = preparedBitmap;
            currentBitmapPayload_ = image;
            preparedBitmap = nullptr;
            normalTiledPresentation_ = std::move(preparedTiledPresentation);
            currentImage_ = image;
            currentImageMatchesSource_ = true;
            currentAnimationFrame_ = 0;
            displayedSourceIdentity_ = candidateIdentity;
            displayedSourceIdentityPath_ = displayedPath;
            RefreshCurrentImageFileInfo(knownIdentity);
            const bool switchedFile = !SamePath(previousDisplayedPath, displayedPath);
            if (pendingDefaultView_ || CurrentSourceUsesEmbeddedAnimation()) {
                ApplyConfiguredInitialView();
                pendingDefaultView_ = false;
            } else if (switchedFile && !navigationState_.fast && normalViewLockActive_ &&
                       CanToggleNormalViewLock() && !CurrentSourceUsesEmbeddedAnimation()) {
                ApplyNormalViewLockState(false);
            }
            if (usedNormalGpuCache) imageCache_.SetCurrentCachePath(LogicalCacheKey(displayedPath));
            diskBaselineImage_ = baselineOverride ? baselineOverride : currentImage_;
            CommitNormalForegroundImage(image, candidateIdentity, usedNormalGpuCache, baselineOverride);
            if (acquiredNavigationGpuUploadFence) {
                imageLoad_.SetForegroundActive(false);
                imageCache_.NotifyPrefetchWorkers();
            }
            return;
        }

        if (acquiredNavigationGpuUploadFence) {
            imageLoad_.SetForegroundActive(false);
            imageCache_.NotifyPrefetchWorkers();
        }
        SafeRelease(preparedBitmap);
        // Preserve the old presentation as one unit. It is only still a truthful
        // presentation of the selected source when the source path itself did not
        // change (for example a failed same-image detail promotion).
        currentImage_ = previousImage;
        currentImageMatchesSource_ = previousMatchesSource &&
            SamePath(previousDisplayedPath, displayedPath);
        if (!currentImage_ || !bitmap_) {
            StopGifAnimation();
            StopSequenceTimer();
            currentImage_.reset();
            currentImageMatchesSource_ = false;
            SetErrorTitle(L"无法创建显示图像");
            QueueDeferredFolderScanMessage();
            QueueDeferredStartupInitialization();
        } else {
            RefreshCurrentImageFileInfo();
            UpdateTitle();
        }
        navigationAwaitingNewFrame_ = false;
        navigationTargetVisualAckPending_ = false;
        FinalizeExpiredNavigationFeedback();
        RefreshUiFeedbackTicker();
        fasticc::AppendDiagnosticLogVerbose(
            L"PRESENT",
            L"foreground bitmap commit failed hr=" + std::to_wstring(static_cast<long>(hr)) +
            L" source=" + displayedPath);
        RetireNormalThumbnailBrowserCloseForFailedTarget(displayedPath);
        UpdateToolbarState();
        InvalidateImagePresentation();
        PromoteSettledBrowsePreviewIfNeeded();
        ResumeDeferredExpandedBrowsePrefetchIfReady();
    }

    void QueueCurrentDecode(
        const std::wstring& path,
        uint64_t generation,
        UINT maximumEdge = 0,
        bool sequenceProxy = false,
        bool foregroundPreview = false,
        bool fastBrowsePreview = false) {
        if (!EnsureLoadWorkersStarted()) {
            imageLoad_.SetForegroundActive(false);
            CompleteForegroundLoadOverlays(generation);
            navigationAwaitingNewFrame_ = false;
            navigationTargetVisualAckPending_ = false;
            navigationProcessFeedbackActive_ = false;
                    RefreshUiFeedbackTicker();
            fasticc::AppendDiagnosticLog(L"STARTUP", L"unable to start image decode workers");
            startupToolbarPreferencePending_ = false;
            SetToolbarAutoHideStateImmediate(false, false);
            SetErrorTitle(L"无法启动图片解码线程");
            QueueDeferredFolderScanMessage();
            QueueDeferredStartupInitialization();
            RetireNormalThumbnailBrowserCloseForFailedTarget(path);
            InvalidateImageViewport();
            return;
        }
        DecodeRequest request{
            generation,
            path,
            monitorProfilePath_,
            maximumEdge,
            sequenceProxy,
            foregroundPreview,
            fastBrowsePreview};
        request.contentRevision = contentMutationRevision_;
        // Every raster format in the ViewportReady contract receives the real
        // Fit dimensions. Format-specific decoders may ignore them, but RAW
        // embedded-JPEG/native-scaling paths can avoid decoding a larger tier
        // merely because the foreground fallback was not classified as "ordinary".
        if (ViewportPrefetchPolicy(path)) {
            const RECT fitViewport = ImageFitViewportRect();
            request.fitViewportWidth = static_cast<std::uint32_t>(
                std::max<LONG>(1, fitViewport.right - fitViewport.left));
            request.fitViewportHeight = static_cast<std::uint32_t>(
                std::max<LONG>(1, fitViewport.bottom - fitViewport.top));
        }
        request.ticket = viewerPipeline_.Begin(fasticc::ViewerPipelineLane::Foreground, ToLower(
            std::filesystem::path(path).lexically_normal().wstring()));
        if (BrowseDiagEnabled()) {
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=fg_queue qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(generation) +
                L" ticket=" + std::to_wstring(request.ticket.generation) +
                L" edge=" + std::to_wstring(maximumEdge) +
                L" fgPreview=" + std::to_wstring(foregroundPreview ? 1 : 0) +
                L" fastPreview=" + std::to_wstring(fastBrowsePreview ? 1 : 0) +
                L" raw=" + std::to_wstring(IsRawExtension(path) ? 1 : 0) +
                L" vpW=" + std::to_wstring(request.fitViewportWidth) +
                L" vpH=" + std::to_wstring(request.fitViewportHeight) +
                L" path=" + path);
        }
        imageLoad_.BeginForegroundDecode(request.ticket);
        imageLoad_.SetForegroundActive(false);
        imageLoad_.QueueLatestForeground(std::move(request));
    }

    bool CommitProgressiveDraftAtomic(
        std::shared_ptr<DecodedImage> draft,
        const FileIdentityRecord* identity = nullptr) {
        if (!draft) return false;
        EnsureRenderTarget();
        if (!renderTarget_) return false;

        draft->displayProxy = true;
        draft->progressiveDraft = true;

        ID2D1Bitmap* replacementBitmap = nullptr;
        const HRESULT bitmapHr = CreateBitmapForImage(*draft, &replacementBitmap);
        if (FAILED(bitmapHr) || !replacementBitmap) {
            SafeRelease(replacementBitmap);
            return false;
        }

        ResetViewForNewImage();

        ReleaseCurrentImagePresentation();
        bitmap_ = replacementBitmap;
        currentImage_ = draft;
        currentImageMatchesSource_ = false;
        diskBaselineImage_ = draft;

        if (pendingDefaultView_) {
            ApplyConfiguredInitialView();
            pendingDefaultView_ = false;
        }
        FinalizeDeferredBrowseView();

        const std::wstring displayedPath = CurrentSourcePath();
        const bool firstTargetFrame = navigationAwaitingNewFrame_ &&
            navigationInputStartedAt_ != 0u && !displayedPath.empty();
        if (!displayedPath.empty()) {
            displayedSourceIdentity_ = (identity && identity->valid)
                ? *identity : CachedFolderIdentity(displayedPath);
            displayedSourceIdentityPath_ = displayedPath;
        }
        RefreshCurrentImageFileInfo(identity);

        // A progressive draft is real pixels from the selected target even though
        // it is not yet the authoritative final raster. It therefore owns first
        // presentation and must close the cheap-fallback race. Leaving
        // navigationAwaitingNewFrame_ set allowed a late Explorer thumbnail to
        // replace this better target frame and kept NAV_FEEDBACK_MISS running.
        if (firstTargetFrame) {
            navigationAwaitingNewFrame_ = false;
            KillTimer(hwnd_, kNavigationFeedbackMissTimerId);
            RecordNavigationSlaMetric(
                fasticc::PerformanceStage::NavigationFirstTarget,
                navigationFirstTargetMetricRecorded_);
            fasticc::AppendDiagnosticLog(
                L"NAV_FIRST_PRESENT",
                L"serial=" + std::to_wstring(navigationActiveSerial_) +
                L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" source=progressive-draft viewportReady=0 elapsedMs=" +
                    std::to_wstring(NavigationInputElapsedMs()) +
                L" generation=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
                L" path=" + displayedPath);
        }

        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
        CancelDelayedLoadOverlay();
        if (deleteVisualState_ == DeleteVisualState::AwaitingReplacement && !deleteVisualPath_.empty() &&
            !SamePath(displayedPath, deleteVisualPath_)) {
            StartDeleteExitAnimation();
        }
        UpdateTitle();
        UpdateToolbarState();
        BeginImagePresentationEpoch(L"progressive-draft");
        ApplyNavigationWheelZoom();
        InvalidateImageViewport();
        if (startupPresentationPending_) {
            EnsureStartupWindowPresented();
        }

        fasticc::AppendDiagnosticLog(L"PROGRESSIVE", L"progressive draft committed: " +
            std::to_wstring(draft->width) + L"x" + std::to_wstring(draft->height));
        return true;
    }

    void HandleProgressiveDraftReady(std::unique_ptr<AsyncLoadResult> result) {
        if (!result || !result->image) return;
        const uint64_t currentGeneration = imageLoad_.CurrentGeneration();
        if (result->generation != currentGeneration ||
            result->contentRevision != contentMutationRevision_ ||
            !viewerPipeline_.CanCommit(fasticc::ViewerPipelineLane::Foreground, result->ticket) ||
            files_.empty() || currentIndex_ >= files_.size() ||
            !SamePath(result->path, files_[currentIndex_])) {
            imageLoad_.MarkUiResultRetired(false);
            return;
        }
        if (currentImage_ && !currentImage_->progressiveDraft) {
            imageLoad_.MarkUiResultRetired(false);
            return;
        }
        CommitProgressiveDraftAtomic(std::move(result->image), &result->identity);
    }

    bool RetainLateForegroundFitAfterNative(const AsyncLoadResult& result) {
        if (result.backgroundUpgrade || FAILED(result.result) || !result.image ||
            workspaceMode_ != WorkspaceMode::Normal || SequenceActive() || dirty_ ||
            editWorkspaceRuntime_.Active() || !editWorkspaceRuntime_.Recipe().Empty() ||
            !currentImage_ || !currentImageMatchesSource_ || currentPresentationIsFastFeedback_ ||
            currentImage_->displayProxy || currentImage_->fromRawPreview ||
            currentImage_->firstFrameOnly || currentImage_->progressiveDraft ||
            currentImage_->editPreview || currentImage_->sequenceProxy ||
            currentImage_->IsAnimated() || currentImage_->animationSource ||
            result.image->editPreview || result.image->sequenceProxy ||
            result.image->IsAnimated() || result.image->animationSource ||
            (!result.image->displayProxy && !result.image->fromRawPreview &&
                !result.image->firstFrameOnly && !result.image->progressiveDraft) ||
            result.generation != imageLoad_.CurrentGeneration() ||
            result.contentRevision != contentMutationRevision_ ||
            !SamePath(result.path, CurrentSourcePath()) ||
            !SamePath(result.path, displayedSourceIdentityPath_) ||
            !SameFileIdentity(result.identity, displayedSourceIdentity_) ||
            IsPsdExtension(result.path) || IsAiExtension(result.path) ||
            qiewer::integration::DecideBrowseRoute(result.path, false).route !=
                qiewer::integration::BrowseRoute::QiewerRaster) return false;
        const auto& shown = *currentImage_;
        const auto& fit = *result.image;
        if (shown.width < fit.width || shown.height < fit.height ||
            shown.displayColor.state != fasticc::ColorState::DisplayPrepared ||
            shown.displayColor.state != fit.displayColor.state ||
            shown.displayColor.encoding != fit.displayColor.encoding ||
            shown.displayColor.profile.kind != fit.displayColor.profile.kind ||
            shown.displayColor.profile.identity != fit.displayColor.profile.identity ||
            shown.usedEmbeddedIcc != fit.usedEmbeddedIcc ||
            shown.ignoredBrokenIcc != fit.ignoredBrokenIcc || shown.sourceCmyk != fit.sourceCmyk) return false;
        // Retain useful bounded pixels in the existing browse cache, but do not
        // upload them or reset the view after the independent Native lane won.
        StoreCachedImage(result.path, result.image, &result.identity, result.rawPreviewAuthority);
        fasticc::AppendDiagnosticLogVerbose(L"QUALITY_RESULT_SKIP",
            L"reason=native-already-presented generation=" + std::to_wstring(result.generation) +
            L" path=" + result.path);
        return true;
    }

    bool CommitZoomDetailUpgradeAtomic(std::unique_ptr<AsyncLoadResult> result,
        ID2D1Bitmap* preparedBitmap = nullptr, D2dTiledPresentation preparedTiles = {}) {
        Microsoft::WRL::ComPtr<ID2D1Bitmap> prepared;
        prepared.Attach(preparedBitmap);
        if (!result || !result->image) return false;
        const bool tiled = preparedTiles.Valid();
        if (tiled && (!prepared || !preparedTiles.Matches(result->image.get()))) return false;
        if (prepared && !tiled && (prepared->GetPixelSize().width != result->image->width ||
                prepared->GetPixelSize().height != result->image->height)) return false;
        const uint64_t currentGeneration = imageLoad_.CurrentGeneration();
        const bool upgradingFromDraft = currentImage_ && currentImage_->progressiveDraft;
        const auto pipelineLane = result->backgroundUpgrade
            ? fasticc::ViewerPipelineLane::Upgrade
            : fasticc::ViewerPipelineLane::Foreground;
        if (result->generation != currentGeneration ||
            result->contentRevision != contentMutationRevision_ ||
            (result->backgroundUpgrade && result->upgradeEpoch != imageLoad_.CurrentUpgradeEpoch()) ||
            !viewerPipeline_.CanCommit(pipelineLane, result->ticket) ||
            files_.empty() || currentIndex_ >= files_.size() ||
            !SamePath(result->path, files_[currentIndex_])) {
            return false;
        }

        if (RetainLateForegroundFitAfterNative(*result)) return false;

        const bool rawActualSizeRequest =
            result->generation == imageLoad_.RawActualSizeUpgradeGeneration() &&
            !imageLoad_.RawActualSizeUpgradePath().empty() &&
            SamePath(result->path, imageLoad_.RawActualSizeUpgradePath());

        if (result->image->fromRawPreview) {
            result->image->displayProxy = true;
            if (rawActualSizeRequest) {
                imageLoad_.ClearRawActualSizeUpgrade();
            }
        }

        if (result->image->displayPixels.empty()) {
            RefreshDisplayPixels(*result->image);
        }

        const bool synchronousQualityTest = ControlledGuiValidationMode() &&
            GetEnvironmentVariableW(L"QIEWER_TEST_SYNC_QUALITY_UPLOAD", nullptr, 0u) != 0u;
        const bool needsTiles = !prepared && !result->image->IsAnimated() &&
            RequiresTiledD2dPresentation(*result->image);
        const bool largeQuality = static_cast<std::uint64_t>(result->image->width) * result->image->height * 4ull >=
            32ull * 1024ull * 1024ull;
        const bool cooperativeQuality = !prepared && !synchronousQualityTest && result->stableCommitApproved &&
            (needsTiles ? CooperativePresentationContextCurrent() :
                (largeQuality && (ShouldUseCooperativePresentation(result->image) ||
                    (result->earlyFitQuality && CooperativePresentationContextCurrent()))));
        if (!prepared && (largeQuality || needsTiles)) {
            fasticc::AppendDiagnosticLogVerbose(L"QUALITY_UPLOAD_ADMIT",
                L"qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" qpc_hz=" + std::to_wstring(qpcFrequency_.QuadPart) +
                L" cooperative=" + std::to_wstring(cooperativeQuality ? 1 : 0) +
                L" generation=" + std::to_wstring(result->generation));
        }
        if (cooperativeQuality) {
            const auto path = result->path;
            const auto image = result->image;
            const auto identity = result->identity;
            return BeginCooperativeForegroundPresentation(path, image, &identity, nullptr,
                currentImage_, currentImageMatchesSource_, std::move(result));
        }

        EnsureRenderTarget();
        ID2D1Bitmap* replacementBitmap = prepared.Detach();
        const HRESULT bitmapHr = replacementBitmap ? S_OK :
            CreateBitmapForImage(*result->image, &replacementBitmap);
        if (FAILED(bitmapHr) || !replacementBitmap) {
            SafeRelease(replacementBitmap);
            fasticc::AppendDiagnosticLog(
                L"UPGRADE",
                L"atomic zoom detail upgrade texture upload failed; keeping previous proxy path=" +
                    result->path + L" hr=" +
                    std::to_wstring(static_cast<unsigned long>(bitmapHr)));
            FinalizeNormalThumbnailBrowserCloseIfReady(false);
            return false;
        }

        const bool ordinaryJpegGeometry = currentImage_ &&
            SamePath(displayedSourceIdentityPath_, result->path) &&
            IsOrdinaryJpegGeometryContext(result->path);
        const auto oldViewDimensions = currentImage_
            ? RasterViewDimensionsForImage(*currentImage_, result->path, ordinaryJpegGeometry)
            : fasticc::RasterViewDimensions{};
        const auto newViewDimensions = RasterViewDimensionsForImage(
            *result->image, result->path, ordinaryJpegGeometry);
        const bool replacingFastFeedback = currentPresentationIsFastFeedback_;
        const bool replacingProxy = currentImage_ &&
            (currentImage_->displayProxy || currentPresentationIsFastFeedback_);
        const std::shared_ptr<DecodedImage> browsingBaseline =
            (diskBaselineImage_ && diskBaselineImage_->displayProxy)
                ? diskBaselineImage_
                : (replacingProxy ? currentImage_ : diskBaselineImage_);

        float newActualZoom = actualZoom_;
        float newZoomTarget = zoomTarget_;
        D2D1_POINT_2F newZoomAnchor = zoomAnchorImage_;
        if (replacingProxy && !fitMode_ && oldViewDimensions.cx > 0.0f &&
            newViewDimensions.cx > 0.0f) {
            const float resolutionRatio = oldViewDimensions.cx / newViewDimensions.cx;
            newActualZoom = std::clamp(actualZoom_ * resolutionRatio, 0.01f, 64.0f);
            newZoomTarget = std::clamp(zoomTarget_ * resolutionRatio, 0.01f, 64.0f);
            newZoomAnchor.x /= std::max(0.0001f, resolutionRatio);
            const float heightRatio = oldViewDimensions.cy > 0.0f && newViewDimensions.cy > 0.0f
                ? oldViewDimensions.cy / newViewDimensions.cy : resolutionRatio;
            newZoomAnchor.y /= std::max(0.0001f, heightRatio);
            // Ease targets remain raster-relative even after the ticker stops.
            zoomAnimStartScale_ *= resolutionRatio;
            zoomAnimTargetScale_ *= resolutionRatio;
        }

        const bool animatedReplacement = result->image->IsAnimated();
        ReleaseCurrentImagePresentation();
        bitmap_ = replacementBitmap;
        if (tiled) {
            normalTiledPresentation_ = std::move(preparedTiles);
            fasticc::AppendDiagnosticLogVerbose(L"TILED_PRESENT",
                L"prepared " + std::to_wstring(result->image->width) + L"x" + std::to_wstring(result->image->height) +
                L" max=" + std::to_wstring(normalTiledPresentation_.maximumBitmapSize) +
                L" tiles=" + std::to_wstring(normalTiledPresentation_.resources.size()) + L" reason=quality");
        }
        currentBitmapPayload_ = result->image;
        currentImage_ = result->image;
        currentImageMatchesSource_ = true;
        ClearDecodeFailure();
        // Native residency is independent from the retained browse proxy. Ordinary
        // static raster detail now stays reusable for A -> B -> A instead of being
        // treated as current-image-only state. Special document/RAW paths keep
        // their existing ownership rules.
        if (IsRawExtension(result->path)) {
            fasticc::AppendDiagnosticLog(
                result->image->fromRawPreview ? L"RAW_PREVIEW_UPGRADE" : L"RAW_FULL_UPGRADE",
                L"fromRawPreview=" + std::to_wstring(result->image->fromRawPreview ? 1 : 0) +
                L" size=" + std::to_wstring(result->image->width) + L"x" + std::to_wstring(result->image->height) +
                L" path=" + result->path);
        }
        const auto committedRoute = qiewer::integration::DecideBrowseRoute(result->path, false);
        const bool cacheOrdinaryRaster = !result->image->fromRawPreview &&
            !result->image->IsAnimated() && !IsPsdExtension(result->path) && !IsAiExtension(result->path) &&
            committedRoute.route == qiewer::integration::BrowseRoute::QiewerRaster;
        if (cacheOrdinaryRaster) {
            StoreCachedImage(result->path, result->image, &result->identity);
            if (!tiled) (void)CacheNormalGpuBitmap(result->path, result->image, &result->identity);
        } else if (animatedReplacement &&
                   committedRoute.route == qiewer::integration::BrowseRoute::QiewerRaster) {
            // The stable quality commit returns without the ordinary foreground
            // cache-store branch. Retain the complete playback payload here so
            // revisiting cannot select the speculative first frame again.
            StoreCachedImage(result->path, result->image, &result->identity);
            (void)CacheNormalGpuBitmap(result->path, result->image, &result->identity);
            fasticc::AppendDiagnosticLogVerbose(L"ANIMATION_CACHE_COMMIT",
                L"frames=" + std::to_wstring(result->image->animationSrgbFrames.size()) +
                L" path=" + result->path);
        } else if (IsRawExtension(result->path) && result->image->fromRawPreview) {
            StoreCachedImage(result->path, result->image, &result->identity, result->rawPreviewAuthority);
            (void)CacheNormalGpuBitmap(result->path, result->image, &result->identity, result->rawPreviewAuthority);
        } else if (IsPsdExtension(result->path) && result->image->fromPsdPreview) {
            // The stable-gate branch returns immediately after this atomic detail
            // commit. Preserve the existing PSD bounded-composite reuse behavior.
            StoreCachedImage(result->path, result->image, &result->identity);
            (void)CacheNormalGpuBitmap(result->path, result->image, &result->identity);
            fasticc::AppendDiagnosticLogVerbose(
                L"PSD_CACHE_STORE",
                L"edge=" + std::to_wstring(result->image->maximumDecodedEdge) +
                L" path=" + result->path);
        }
        actualZoom_ = newActualZoom;
        zoomTarget_ = newZoomTarget;
        zoomAnchorImage_ = newZoomAnchor;
        if (animatedReplacement) {
            currentAnimationFrame_ = 0u;
            // A transient FastView frame is only navigation feedback. Once the real
            // animation arrives, apply its original-pixel default instead
            // of inheriting the forced FastView Fit transform.
            if (CurrentSourceUsesEmbeddedAnimation()) {
                ApplyConfiguredInitialView();
                pendingDefaultView_ = false;
            }
            RefreshSequenceAvailability();
            StartGifAnimation();
        }
        if (!animatedReplacement && normalViewLockActive_ && CanToggleNormalViewLock() &&
            !CurrentSourceUsesEmbeddedAnimation()) {
            if ((replacingFastFeedback || normalViewLockSuspendedByFastBrowse_) && !navigationState_.fast) {
                ApplyNormalViewLockState(false);
            } else {
                const auto imageSize = ViewportImageSize();
                const auto outputDims = CurrentNormalOutputDimensions();
                if (imageSize.cx > 0.0f && outputDims.first > 0u) {
                    normalViewLockAppliedDisplayScale_ = std::clamp(
                        (imageSize.cx * actualZoom_) / static_cast<float>(outputDims.first),
                        0.01f, 64.0f);
                }
                normalViewLockAppliedPanX_ = panX_;
                normalViewLockAppliedPanY_ = panY_;
            }
        }
        RefreshCurrentImageFileInfo(&result->identity);

        if (upgradingFromDraft) {
            diskBaselineImage_ = result->image;
        } else if (browsingBaseline && browsingBaseline->displayProxy) {
            diskBaselineImage_ = browsingBaseline;
        }

        if (rawActualSizeRequest) {
            // The 100% command already established the user's view while the RAW
            // decode was running. The native replacement is presentation-only:
            // keep any zoom/pan changes made after that command instead of
            // re-centering when the pixels finally arrive.
            imageLoad_.ClearRawActualSizeUpgrade();
        }

        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
        if (deleteVisualState_ == DeleteVisualState::AwaitingReplacement && !deleteVisualPath_.empty() &&
            !SamePath(result->path, deleteVisualPath_)) {
            StartDeleteExitAnimation();
        }
        UpdateTitle();
        UpdateToolbarState();
        BeginImagePresentationEpoch(L"detail-upgrade");
        // The animation ticker can be suspended when this window is inactive.
        // Settling the selected target must retire the grid transaction even
        // then, using the same readiness checks as the animation path.
        FinalizeNormalThumbnailBrowserCloseIfReady(false);
        InvalidateImageViewport();


        fasticc::AppendDiagnosticLog(L"UPGRADE", L"atomic detail upgrade committed generation=" +
            std::to_wstring(result->generation) + L" path=" + result->path);
        if (RasterReadyForViewport(currentImage_)) {
            RecordNavigationSlaMetric(
                fasticc::PerformanceStage::NavigationViewportReady,
                navigationViewportReadyMetricRecorded_);
            fasticc::AppendDiagnosticLogVerbose(L"VIEWPORT_READY",
                L"serial=" + std::to_wstring(navigationActiveSerial_) +
                L" generation=" + std::to_wstring(result->generation) +
                L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) + L" path=" + result->path);
        }
        if (cacheOrdinaryRaster && !result->image->displayProxy)
            fasticc::AppendDiagnosticLogVerbose(L"NATIVE_COMMIT",
                L"destination=presentation serial=" + std::to_wstring(navigationActiveSerial_) +
                L" generation=" + std::to_wstring(result->generation) +
                L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) + L" path=" + result->path);
        return true;
    }

    bool CommitFastBrowseFeedbackAtomic(const AsyncLoadResult& result) {
        const bool explorerBadgeRisk =
            result.pixelProvenance == ThumbnailPixelProvenance::ExplorerCache &&
            ExplorerCachedThumbnailMayAlreadyContainBadge(result.path);
        const std::uint64_t currentGeneration = imageLoad_.CurrentGeneration();
        const bool matchesLogicalTarget = !files_.empty() && currentIndex_ < files_.size() &&
            result.generation == currentGeneration && SamePath(result.path, files_[currentIndex_]);
        const bool firstFrameTarget =
            matchesLogicalTarget && navigationAwaitingNewFrame_ && !navigationState_.fast;
        const ULONGLONG now = GetTickCount64();
        const bool boundedRecentSample = result.generation < currentGeneration &&
            result.fastBrowseDirection != 0 &&
            result.fastBrowseDirection == fastBrowseFeedbackDirection_ &&
            result.fastBrowseDirection == navigationState_.lastDirection &&
            result.fastBrowseRequestedAt != 0u && now >= result.fastBrowseRequestedAt &&
            now - result.fastBrowseRequestedAt <= kFastBrowseTransientSampleMaxAgeMs;
        if (!result.image || result.contentRevision != contentMutationRevision_ ||
            result.mayContainBakedBadge || explorerBadgeRisk ||
            !result.fastBrowseFeedbackOnly || result.fastBrowseSession == 0u ||
            !fastBrowseFeedbackSessionActive_ ||
            (!navigationState_.fast && !firstFrameTarget) ||
            result.fastBrowseSession != fastBrowseFeedbackSession_.load(std::memory_order_acquire) ||
            (!matchesLogicalTarget && !boundedRecentSample) ||
            result.generation <= fastBrowseFeedbackPresentedGeneration_) {
            return false;
        }
        // Explorer thumbnail dimensions do not prove GIF source dimensions.
        // Keep the last complete presentation until an identified animation
        // frame can establish original-pixel scale through the normal decoder.
        if (HasExtension(result.path, {L".gif"}) &&
            !result.image->animationSource && !result.image->IsAnimated()) return false;
        EnsureRenderTarget();
        if (!renderTarget_) return false;
        ID2D1Bitmap* replacement = nullptr;
        if (FAILED(CreateBitmapForImage(*result.image, &replacement)) || !replacement) {
            SafeRelease(replacement);
            return false;
        }

        ReleaseCurrentImagePresentation();
        bitmap_ = replacement;
        currentImage_ = result.image;
        currentPresentationIsFastFeedback_ = true;
        normalViewLockSuspendedByFastBrowse_ = true;
        currentImageMatchesSource_ = matchesLogicalTarget;
        const bool animationFirstFrame = result.image->animationSource || result.image->IsAnimated();
        fitMode_ = true;
        actualZoom_ = 1.0f;
        zoomTarget_ = 1.0f;
        if (animationFirstFrame) ApplyConfiguredInitialView();
        panX_ = 0.0f;
        panY_ = 0.0f;
        // Complete playback also applies the original-pixel animation default.
        pendingDefaultView_ = animationFirstFrame && matchesLogicalTarget;
        fastBrowseFeedbackPresentedGeneration_ = result.generation;
        navigationAwaitingNewFrame_ = false;
        UpdateTitle();

        if (matchesLogicalTarget) {
            displayedSourceIdentity_ = result.identity;
            displayedSourceIdentityPath_ = result.path;
            RefreshCurrentImageFileInfo(&result.identity);
        } else {
            displayedSourceIdentity_ = {};
            displayedSourceIdentityPath_.clear();
        }
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_FEEDBACK",
                L"present generation=" + std::to_wstring(result.generation) +
                L" current=" + std::to_wstring(matchesLogicalTarget ? 1 : 0) +
                L" firstFrame=" + std::to_wstring(firstFrameTarget ? 1 : 0) +
                L" transient=" + std::to_wstring(boundedRecentSample ? 1 : 0) +
                L" source=" + result.decodeSource + L" path=" + result.path);
        }
        if (firstFrameTarget) {
            RecordNavigationSlaMetric(
                fasticc::PerformanceStage::NavigationFirstTarget,
                navigationFirstTargetMetricRecorded_);
            fasticc::AppendDiagnosticLog(
                L"NAV_FIRST_PRESENT",
                L"serial=" + std::to_wstring(navigationActiveSerial_) +
                L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" source=" + (result.decodeSource.empty() ? std::wstring(L"fallback") : result.decodeSource) +
                L" viewportReady=0 elapsedMs=" + std::to_wstring(NavigationInputElapsedMs()) +
                L" generation=" + std::to_wstring(result.generation) +
                L" path=" + result.path);
        }
        if (BrowseDiagEnabled()) {
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=fast_feedback_commit qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(result.generation) +
                L" matchesTarget=" + std::to_wstring(matchesLogicalTarget ? 1 : 0) +
                L" transient=" + std::to_wstring(boundedRecentSample ? 1 : 0) +
                L" source=" + (result.decodeSource.empty() ? std::wstring(L"fallback") : result.decodeSource) +
                L" w=" + std::to_wstring(result.image->width) +
                L" h=" + std::to_wstring(result.image->height) +
                L" path=" + result.path);
        }
        if (matchesLogicalTarget && previewSurfaceRasterHandoffPending_) {
            retirePreviewSurfaceAfterRasterPaint_ = true;
        }
        if (matchesLogicalTarget && deleteVisualState_ == DeleteVisualState::AwaitingReplacement &&
            !deleteVisualPath_.empty() && !SamePath(result.path, deleteVisualPath_)) {
            StartDeleteExitAnimation();
        }
        BeginImagePresentationEpoch(L"fast-browse-feedback");
        lastStableViewInteractionTime_ = now;
        lastStableViewSnapshot_ = CaptureStableFullResolutionViewSnapshot();
        if (firstFrameTarget && result.verifiedEmbeddedThumbnail &&
            fasticc::IsJpegFamilyExtension(result.path)) {
            std::lock_guard<std::mutex> lock(embeddedThumbnailPresentationMutex_);
            embeddedThumbnailPresentation_ = {
                presentationSerial_, result.generation, result.contentRevision, result.identity, false};
        }
        if (matchesLogicalTarget) ApplyNavigationWheelZoom();
        InvalidateImageViewport();
        if (matchesLogicalTarget && !navigationTapSettlePending_) {
            ScheduleCachedFastBrowseQualityUpgradeIfCurrent();
        }
        return true;
    }

    void HandleAsyncImageReady(AsyncLoadResult* rawResult) {
        std::unique_ptr<AsyncLoadResult> result(rawResult);
        if (!result) return;
        if (result->backgroundUpgrade) {
            if (imageLoad_.IsUpgradeInteractive(result->ticket)) result->idleDetailCache = false;
            imageLoad_.RetireUpgradeRequest(result->ticket);
        }
        if (result->fastBrowseFeedbackOnly) {
            CommitFastBrowseFeedbackAtomic(*result);
            return;
        }
        const uint64_t currentGeneration = imageLoad_.CurrentGeneration();
        const bool gateCurrent = result->backgroundUpgrade
            ? viewerPipeline_.CanCommit(fasticc::ViewerPipelineLane::Upgrade, result->ticket)
            : viewerPipeline_.CanCommit(fasticc::ViewerPipelineLane::Foreground, result->ticket);
        const bool currentTarget = result->generation == currentGeneration &&
            result->contentRevision == contentMutationRevision_ &&
            gateCurrent &&
            !files_.empty() && currentIndex_ < files_.size() &&
            SamePath(result->path, files_[currentIndex_]);
        const bool retiredForegroundDecode = !result->backgroundUpgrade &&
            result->generation == currentGeneration && gateCurrent &&
            imageLoad_.EndForegroundDecodeIfOwner(result->ticket);
        if (BrowseDiagEnabled()) {
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=fg_ready qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(result->generation) +
                L" curGen=" + std::to_wstring(currentGeneration) +
                L" ticket=" + std::to_wstring(result->ticket.generation) +
                L" currentTarget=" + std::to_wstring(currentTarget ? 1 : 0) +
                L" bgUpgrade=" + std::to_wstring(result->backgroundUpgrade ? 1 : 0) +
                L" idleDetail=" + std::to_wstring(result->idleDetailCache ? 1 : 0) +
                L" hr=" + std::to_wstring(static_cast<long>(result->result)) +
                L" path=" + result->path);
        }
        if (retiredForegroundDecode) {
            CancelDelayedLoadOverlay();
            CompleteForegroundLoadOverlays(result->generation);
            imageCache_.NotifyPrefetchWorkers();
        }
        if (!currentTarget) {
            imageLoad_.MarkUiResultRetired(result->backgroundUpgrade);
            return;
        }
        if (SUCCEEDED(result->result) && result->image &&
            result->image->psdEmbeddedResource && !result->backgroundUpgrade &&
            result->foregroundPreview && currentImage_ && currentImageMatchesSource_ &&
            !displayedSourceIdentityPath_.empty() &&
            SamePath(result->path, displayedSourceIdentityPath_) &&
            result->image->width <= currentImage_->width &&
            result->image->height <= currentImage_->height) {
            // Clean first-frame feedback (e.g. Explorer cache) already presents an
            // equal-or-larger image than PSD's embedded thumbnail resource. Skip
            // redundant upload/gating and promote directly to the PSD composite.
            fasticc::AppendDiagnosticLogVerbose(
                L"PSD_EMBEDDED_SKIP",
                L"reason=equal-or-larger-first-frame path=" + result->path);
            if (startupPresentationPending_) EnsureStartupWindowPresented();
            if (!result->integrityWarning.empty()) ShowToast(result->integrityWarning, fasticc::UiToastKind::WarningOrError);
            PromoteSettledBrowsePreviewIfNeeded();
            ResumeDeferredExpandedBrowsePrefetchIfReady();
            return;
        }
        if (result->backgroundUpgrade &&
            result->upgradeEpoch != imageLoad_.CurrentUpgradeEpoch()) {
            imageLoad_.MarkUiResultRetired(true);
            // The user changed zoom after this decode started. Never let obsolete
            // detail pixels replace the current image or trigger a large D2D upload.
            return;
        }
        if (RetainLateForegroundFitAfterNative(*result)) {
            imageLoad_.MarkUiResultRetired(false);
            ResumeDeferredExpandedBrowsePrefetchIfReady();
            return;
        }
        if (result->backgroundUpgrade) {
            // Decode completion and presentation authority are separate. Resume
            // speculative work now; the result itself may still wait behind the
            // shared stable-presentation gate.
            ReleaseSpeculativePrefetchAfterDetailUpgrade();
        }
        if (result->backgroundUpgrade && SUCCEEDED(result->result) && result->image &&
            OrdinaryRasterViewportPolicy(result->path) && fitMode_ &&
            RasterReadyForViewport(currentImage_) && !dirty_ && editWorkspaceRuntime_.Recipe().Empty()) {
            const auto snapshot = CachedFolderIdentity(result->path);
            if (snapshot.valid && !SameFileIdentity(snapshot, result->identity)) return;
            StoreCachedImage(result->path, result->image, &result->identity);
            fasticc::AppendDiagnosticLogVerbose(result->image->displayProxy ? L"DETAIL_CACHE_COMMIT" : L"NATIVE_COMMIT",
                L"destination=detail-cache generation=" + std::to_wstring(result->generation) +
                L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) + L" path=" + result->path);
            zoomDetailUpgradeInFlight_ = false;
            zoomDetailUpgradeGeneration_ = 0u;
            zoomDetailUpgradeRequestedEdge_ = 0u;
            zoomDetailUpgradePath_.clear();
            return;
        }
        if (SUCCEEDED(result->result) && result->image &&
            ShouldStableGateQualityReplacement(*result)) {
            SchedulePendingFullResolutionCommit(std::move(result));
            return;
        }
        const bool rawActualSizeRequest = result->backgroundUpgrade &&
            result->generation == imageLoad_.RawActualSizeUpgradeGeneration() &&
            !imageLoad_.RawActualSizeUpgradePath().empty() && SamePath(result->path, imageLoad_.RawActualSizeUpgradePath());
        if (!result->backgroundUpgrade) sequenceSession_.CompleteFrameLoad();
        if (SUCCEEDED(result->result) && result->image) {
            if (result->backgroundUpgrade) {
                const bool zoomDemandResult = zoomDetailUpgradeInFlight_ &&
                    result->generation == zoomDetailUpgradeGeneration_ &&
                    !zoomDetailUpgradePath_.empty() && SamePath(result->path, zoomDetailUpgradePath_);
                if (zoomDemandResult) {
                    zoomDetailUpgradeInFlight_ = false;
                    zoomDetailUpgradeGeneration_ = 0u;
                    zoomDetailUpgradeRequestedEdge_ = 0u;
                    zoomDetailUpgradePath_.clear();
                }
                // A RAW decode is still an embedded/camera preview even when we
                // obtained every pixel in that preview. Never label it as the
                // sensor-original raster merely because maximumEdge was zero.
                if (result->image->fromRawPreview) {
                    // Full RAW decode may still fail for a damaged/unsupported file.
                    // Keep the camera preview silently; zooming must never spam a
                    // blocking/repeated codec warning.
                    result->image->displayProxy = true;
                    if (rawActualSizeRequest) {
                        imageLoad_.ClearRawActualSizeUpgrade();
                    }
                }
                // A PSD/PSB full request may have to fall back to a high-quality
                // Shell/WIC composite when the document uses a compression mode
                // our lightweight parser cannot fully decode. Never relabel that
                // bounded fallback as Full or run a destructive edit against it.
                if (result->image->displayProxy) {
                    const std::shared_ptr<DecodedImage> lightweightBrowseBaseline =
                        (diskBaselineImage_ && diskBaselineImage_->displayProxy)
                            ? diskBaselineImage_ : currentImage_;
                    const bool improvesCurrent = currentImage_ &&
                        (currentImage_->displayProxy || currentPresentationIsFastFeedback_) &&
                        std::max(result->image->width, result->image->height) >
                        std::max(currentImage_->width, currentImage_->height);
                    CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
                    if (improvesCurrent) {
                        const bool viewportUpgrade = result->viewportQualityUpgrade;
                        if (CommitZoomDetailUpgradeAtomic(std::move(result))) {
                            if (lightweightBrowseBaseline && lightweightBrowseBaseline->displayProxy) {
                                diskBaselineImage_ = lightweightBrowseBaseline;
                            }
                            if (viewportUpgrade && !pendingForeground_.qualityResult) {
                                PromoteSettledBrowsePreviewIfNeeded();
                            }
                            if (!(pendingForeground_.active && pendingForeground_.qualityResult)) {
                                RequestZoomDetailForTarget(zoomTarget_);
                            }
                        }
                    }
                    ResumeDeferredExpandedBrowsePrefetchIfReady();
                    UpdateTitle();
                    UpdateToolbarState();
                    InvalidateImageViewport();
                    return;
                }
                result->image->displayProxy = false;
                // Keep the lightweight viewport proxy in the browsing cache. A
                // 40-60 MP full image can occupy hundreds of MiB and used to
                // evict the very neighbouring proxies that make Back/Next fast.
                // The full image is current-detail state only and is released
                // when the user leaves it unless an edit snapshot needs it.
                const bool replacingProxy = currentImage_ &&
                    (currentImage_->displayProxy || currentPresentationIsFastFeedback_);
                const std::shared_ptr<DecodedImage> browsingBaselineBeforeDetail =
                    (diskBaselineImage_ && diskBaselineImage_->displayProxy)
                        ? diskBaselineImage_
                        : (replacingProxy ? currentImage_ : diskBaselineImage_);
                if (!replacingProxy && currentImage_) {
                    ResumeDeferredExpandedBrowsePrefetchIfReady();
                    return;
                }
                CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
                const bool committed = CommitZoomDetailUpgradeAtomic(std::move(result));
                if (replacingProxy && browsingBaselineBeforeDetail) {
                    diskBaselineImage_ = browsingBaselineBeforeDetail;
                }
                if (committed && !(pendingForeground_.active && pendingForeground_.qualityResult)) {
                    RequestZoomDetailForTarget(zoomTarget_);
                }
                ResumeDeferredExpandedBrowsePrefetchIfReady();
                fasticc::AppendDiagnosticLog(L"UPGRADE", L"detail ready generation=" +
                    std::to_wstring(currentGeneration) + L" path=" + files_[currentIndex_]);
                return;
            }
            const bool sameSourceQualityReplacement = !result->backgroundUpgrade &&
                result->stableCommitApproved && currentImage_ &&
                (currentImageMatchesSource_ || currentImage_->progressiveDraft) &&
                (currentImage_->displayProxy || currentImage_->progressiveDraft ||
                 currentPresentationIsFastFeedback_) &&
                !displayedSourceIdentityPath_.empty() && SamePath(result->path, displayedSourceIdentityPath_);
            if (sameSourceQualityReplacement) {
                const std::wstring integrityWarning = result->integrityWarning;
                if (CommitZoomDetailUpgradeAtomic(std::move(result))) {
                    if (!integrityWarning.empty()) ShowToast(integrityWarning, fasticc::UiToastKind::WarningOrError);
                    // Early Fit already owns this replacement and resumes
                    // promotion at the swap. Keep the ordinary path's policy.
                    if (!pendingForeground_.qualityResult || !pendingForeground_.qualityResult->earlyFitQuality) {
                        PromoteSettledBrowsePreviewIfNeeded();
                    }
                }
                ResumeDeferredExpandedBrowsePrefetchIfReady();
                return;
            }
            const FileIdentityRecord storedIdentity = StoreCachedImage(
                result->path, result->image, &result->identity, result->rawPreviewAuthority);
            if (SequenceActive()) {
                DisplaySequenceImage(result->path, result->image);
                TryStartBufferedSequencePlayback();
            } else if (result->foregroundPreview) {
                if (result->fastBrowsePreview && fastBrowseFeedbackSessionActive_) {
                    fastBrowseFeedbackPresentedGeneration_ = std::max(
                        fastBrowseFeedbackPresentedGeneration_, result->generation);
                }
                const bool upgradingFromDraft = currentImage_ && currentImage_->progressiveDraft;
                if (upgradingFromDraft) {
                    const std::wstring integrityWarning = result->integrityWarning;
                    CommitZoomDetailUpgradeAtomic(std::move(result));
                    if (!integrityWarning.empty()) {
                        ShowToast(integrityWarning, fasticc::UiToastKind::WarningOrError);
                    }
                    ResumeDeferredExpandedBrowsePrefetchIfReady();
                    return;
                }
                ResetViewForNewImage(result->fastBrowsePreview);
                DisplayLoadedImage(result->image, &storedIdentity);
                CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
                UpdateTitle();
                // PSD/PSB first paint remains bounded. Once that composite is
                // ViewportReady, the same shared idle gate as other raster formats
                // may prepare the authoritative full composite; explicit
                // 100%/zoom/edit/export demand still bypasses the idle delay.
            } else {
                const bool replacingProxy = currentImage_ && currentImage_->displayProxy;
                if (!replacingProxy) ResetViewForNewImage();
                DisplayLoadedImage(result->image, &storedIdentity);
            }
            if (startupPresentationPending_) {
                EnsureStartupWindowPresented();
            }
            if (!result->integrityWarning.empty()) {
                ShowToast(result->integrityWarning, fasticc::UiToastKind::WarningOrError);
            }
        } else {
            if (result->backgroundUpgrade) {
                if (zoomDetailUpgradeInFlight_ && result->generation == zoomDetailUpgradeGeneration_ &&
                    !zoomDetailUpgradePath_.empty() && SamePath(result->path, zoomDetailUpgradePath_)) {
                    zoomDetailUpgradeInFlight_ = false;
                    zoomDetailUpgradeGeneration_ = 0u;
                    zoomDetailUpgradeRequestedEdge_ = 0u;
                    zoomDetailUpgradePath_.clear();
                }
                if (rawActualSizeRequest) {
                    imageLoad_.ClearRawActualSizeUpgrade();
                }
                CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
                fasticc::AppendDiagnosticLog(L"UPGRADE", L"full failed generation=" +
                    std::to_wstring(result->generation) + L" path=" + result->path);
                if (currentImage_ && currentImage_->displayProxy) {
                    UpdateTitle();
                    UpdateToolbarState();
                    InvalidateImageViewport();
                }
                FinalizeNormalThumbnailBrowserCloseIfReady(false);
                return;
            }
            if (!result->foregroundPreview && currentImage_ && currentImage_->displayProxy) {
                RetireNormalThumbnailBrowserCloseForFailedTarget(result->path);
                UpdateTitle();
                UpdateToolbarState();
                InvalidateImageViewport();
                ResumeDeferredExpandedBrowsePrefetchIfReady();
                return;
            }
            navigationAwaitingNewFrame_ = false;
            navigationTargetVisualAckPending_ = false;
            navigationProcessFeedbackActive_ = false;
            navigationProcessFeedbackStartedAt_ = 0u;
            pendingNavigationWheelZoom_ = {};
            RetirePreviewSurfaceRasterHandoffOnTerminal(L"decode-failed");
            // A failed target still needs the directory index so navigation can
            // recover to a neighbouring image. Startup-only auxiliary work may
            // also proceed once the first requested file has conclusively failed.
            QueueDeferredFolderScanMessage();
            if (!startupInitialImageRecorded_) {
                QueueDeferredStartupInitialization();
            }
            if (startupPresentationPending_) {
                EnsureStartupWindowPresented();
            }
                    StopGifAnimation(); StopSequenceTimer(); currentImage_.reset();
            currentImageMatchesSource_ = false; ReleaseCurrentImagePresentation();
            displayedSourceIdentity_ = {};
            displayedSourceIdentityPath_.clear();
            BeginImagePresentationEpoch(L"foreground-load-failure");
            InvalidateCurrentImageInfoArea();
            if (startupToolbarPreferencePending_) {
                startupToolbarPreferencePending_ = false;
                SetToolbarAutoHideStateImmediate(false, false);
            }
            const std::wstring failureMessage = IsRawExtension(result->path) ? L"RAW 预览解码失败或超时" :
                IsAiExtension(result->path) ? L"此 AI 文件未包含可用预览，可使用 Illustrator 编辑" :
                L"无法解码此图片";
            SetDecodeFailure(result->path, result->generation, failureMessage);
            SetErrorTitle(failureMessage);
            FinalizeNormalThumbnailBrowserCloseIfReady(false);
            UpdateToolbarState(); InvalidateImageViewport();
        }
        if (!result->backgroundUpgrade) {
            ResumeDeferredExpandedBrowsePrefetchIfReady();
        }
    }

    bool ControlledN09PostAllowed() const noexcept {
        return !(ControlledGuiValidationMode() &&
            controlledFailN09Post_.load(std::memory_order_acquire));
    }

    bool ControlledN09AdmissionAllowed() const noexcept {
        return !(ControlledGuiValidationMode() &&
            controlledFailN09Admission_.load(std::memory_order_acquire));
    }

    bool SignalUiTerminalMessage(UINT message, WPARAM wParam, LPARAM lParam) noexcept {
        if (!ControlledN09PostAllowed()) return false;
        const HWND owner = hwnd_;
        if (!owner || shuttingDown_.load(std::memory_order_acquire) || !IsWindow(owner)) return false;
        if (PostMessageW(owner, message, wParam, lParam)) return true;
        DWORD_PTR ignored = 0u;
        return SendMessageTimeoutW(
            owner, message, wParam, lParam,
            SMTO_ABORTIFHUNG | SMTO_ERRORONEXIT | SMTO_BLOCK, 200u, &ignored) != 0;
    }

    void CloseN09AsyncMailboxes() {
        CancelShootingInfoRead();
        auto deleted = deletePhotoMailbox_.CloseAndTake();
        for (auto& entry : deleted) if (entry.second) {
            std::wstring diagnostic;
            if (entry.second->sourceRemovalAttempted) {
                PreserveDeleteRecoveryOnPartialRecycle(entry.second->undoRecord, diagnostic);
                DeleteDeletedAssetUndoRecord(entry.second->undoRecord);
            } else {
                DeleteDeletedAssetUndoRecord(entry.second->undoRecord);
            }
        }
        auto restored = deletedAssetUndoMailbox_.CloseAndTake();
        for (auto& entry : restored) if (entry.second) {
            std::wstring diagnostic;
            PreserveDeleteRecoveryOnPartialRecycle(entry.second->record, diagnostic);
            DeleteDeletedAssetUndoRecord(entry.second->record);
        }
        deletePhotoTerminalFailure_.store(0u, std::memory_order_release);
        deletePhotoTerminalStage_.store(0u, std::memory_order_release);
        deletedAssetUndoTerminalFailure_.store(0u, std::memory_order_release);
        {
            std::optional<DeletedAssetUndoRecord> pendingDeleteFallback;
            {
                std::lock_guard<std::mutex> lock(deletePhotoFallbackMutex_);
                pendingDeleteFallback = std::move(deletePhotoFallbackUndoRecord_);
                deletePhotoFallbackUndoRecord_.reset();
                deletePhotoFallbackRecycledPaths_.clear();
                deletePhotoFallbackGeneration_ = 0u;
                deletePhotoFallbackDeletingCurrent_ = false;
            }
            if (pendingDeleteFallback) {
                std::wstring diagnostic;
                PreserveDeleteRecoveryOnPartialRecycle(*pendingDeleteFallback, diagnostic);
                DeleteDeletedAssetUndoRecord(*pendingDeleteFallback);
            }
        }
        {
            std::optional<DeletedAssetUndoRecord> pendingUndoFallback;
            {
                std::lock_guard<std::mutex> lock(deletedAssetUndoFallbackMutex_);
                pendingUndoFallback = std::move(deletedAssetUndoFallbackRecord_);
                deletedAssetUndoFallbackRecord_.reset();
                deletedAssetUndoFallbackGeneration_ = 0u;
                deletedAssetUndoFallbackAttemptedRestore_ = false;
            }
            if (pendingUndoFallback) {
                std::wstring diagnostic;
                PreserveDeleteRecoveryOnPartialRecycle(*pendingUndoFallback, diagnostic);
                DeleteDeletedAssetUndoRecord(*pendingUndoFallback);
            }
        }
        // Stop accepting first, then reclaim any result whose posted message
        // will never be dispatched. Compression/WebP payloads own staging
        // paths, so their cleanup must happen before the map is destroyed.
        auto compression = compressionMailbox_.CloseAndTake();
        for (auto& entry : compression) {
            if (entry.second && !entry.second->temporaryPath.empty()) {
                fasticc::FileCommitTransaction::DeleteOwnedFile(entry.second->temporaryPath, entry.second->stagedIdentity);
            }
        }
        auto webp = externalEditPrepareMailbox_.CloseAndTake();
        for (auto& entry : webp) {
            if (entry.second) DeleteOwnedExternalEditOutput(*entry.second);
        }
        clipboardMailbox_.Close();
        clipboardPasteMailbox_.Close();
        externalEditWatchMailbox_.Close();
        clipboardTerminalFallbackGeneration_.store(0u);
        clipboardPasteTerminalFallbackGeneration_.store(0u);
        compressionTerminalFallbackGeneration_.store(0u);
        externalEditPrepareTerminalFallbackGeneration_.store(0u);
        externalEditWatchTerminalFallbackGeneration_.store(0u);
        clipboardCopyBusy_ = false;
        clipboardPasteBusy_ = false;
        normalClipboardPendingSource_.reset();
        compression_.busy = false;
        externalEditPrepareBusy_ = false;
        externalEditWatchProbeBusy_ = false;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ClipboardPaste);
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::UserExportAction);
        CancelOverlayLeasesOfKindWithRequestId(
            fasticc::OverlayLeaseKind::WebpConvert, externalEditPrepareGeneration_.load());
    }

    void HandleAsyncLoadTerminal(
        std::uint64_t generation,
        std::uint64_t ticketGeneration) {
        if (generation == 0u || generation != imageLoad_.CurrentGeneration() || ticketGeneration == 0u) return;
        const auto foreground = viewerPipeline_.Snapshot(fasticc::ViewerPipelineLane::Foreground);
        const std::wstring currentPath = CurrentSourcePath();
        const std::wstring normalizedCurrentPath = currentPath.empty()
            ? std::wstring{}
            : ToLower(std::filesystem::path(currentPath).lexically_normal().wstring());
        if (!foreground.active || foreground.generation != ticketGeneration ||
            foreground.sourceIdentity != normalizedCurrentPath ||
            !imageLoad_.EndForegroundDecodeIfOwnerGeneration(ticketGeneration)) {
            // A terminal notification from an older request in the same image
            // generation must not release or destroy the current foreground owner.
            imageLoad_.MarkForegroundTerminalRetired();
            return;
        }
        imageCache_.NotifyPrefetchWorkers();
        ResumeDeferredExpandedBrowsePrefetchIfReady();
        navigationAwaitingNewFrame_ = false;
        navigationTargetVisualAckPending_ = false;
        navigationProcessFeedbackActive_ = false;
        navigationProcessFeedbackStartedAt_ = 0u;
        pendingNavigationWheelZoom_ = {};
        RetirePreviewSurfaceRasterHandoffOnTerminal(L"ui-terminal");
        CompleteForegroundLoadOverlays(imageLoad_.CurrentGeneration());
        QueueDeferredFolderScanMessage();
        if (!startupInitialImageRecorded_) QueueDeferredStartupInitialization();
        if (startupPresentationPending_) EnsureStartupWindowPresented();
        // The logical index already names the requested file. Never expose the
        // previous bitmap under that new identity when the worker cannot hand a
        // terminal result to the UI.
        StopGifAnimation();
        StopSequenceTimer();
        currentImage_.reset();
        currentImageMatchesSource_ = false;
        ReleaseCurrentImagePresentation();
        displayedSourceIdentity_ = {};
        displayedSourceIdentityPath_.clear();
        BeginImagePresentationEpoch(L"foreground-terminal");
        SetErrorTitle(L"图片加载任务中断，请重试");
        FinalizeNormalThumbnailBrowserCloseIfReady(false);
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
    }

    UINT ForegroundPreviewEdge() const {
        const RECT viewport = ImageViewportRect();
        const UINT width = static_cast<UINT>(
            std::max<LONG>(1, viewport.right - viewport.left));
        const UINT height = static_cast<UINT>(
            std::max<LONG>(1, viewport.bottom - viewport.top));
        const UINT desired = static_cast<UINT>(std::llround(
            static_cast<double>(std::max(width, height)) * 1.25));
        // Match actual canvas demand instead of imposing a large fixed preview.
        // The 25% headroom absorbs a small resize without rebuilding immediately.
        return std::clamp<UINT>(desired, 640u, fasticc::kMaximumInteractivePreviewEdge);
    }

    UINT ForegroundPreviewEdgeForPath(const std::wstring& path) const {
        const UINT regular = ForegroundPreviewEdge();
        if ((OrdinaryRasterViewportPolicy(path) || IsRawExtension(path)) && !HasExtension(path, {L".gif"})) {
            return RasterViewportDecodeEdge();
        }
        if (!IsPsdExtension(path)) return regular;
        const RECT viewport = ImageViewportRect();
        const UINT width = static_cast<UINT>(std::max<LONG>(1, viewport.right - viewport.left));
        const UINT height = static_cast<UINT>(std::max<LONG>(1, viewport.bottom - viewport.top));
        const UINT desired = static_cast<UINT>(std::llround(
            static_cast<double>(std::max(width, height)) * 1.25));
        // PSD/PSB needs a substantially larger real composite than the tiny
        // embedded document thumbnail, especially on a 4K canvas.
        return std::clamp<UINT>(desired, 1920u, 4096u);
    }

    bool IsIndexedRawRasterCompanion(const std::wstring& path) const {
        return folderBrowse_.IsRawRasterCompanion(LogicalCacheKey(path));
    }

    bool ShouldUseForegroundRasterPreview(const std::wstring& path) const {
        // Formats with a predictably heavier first decode get a canvas-sized
        // foreground proxy first. Once the target settles, ordinary static raster
        // is promoted to Native by the shared quality-upgrade lane.
        return !SequenceActive() && (IsEditableExtension(path) || IsPsdExtension(path) ||
            HasExtension(path, {L".heic", L".heif", L".avif"}));
    }

    // Returns true when a plain raster file is large enough that a full-resolution
    // foreground decode would visibly stall navigation. These files use the same
    // bounded ForegroundPreviewEdgeForPath proxy as editable/HEIC formats and then
    // upgrade to native resolution after navigation settles via
    // PromoteSettledBrowsePreviewIfNeeded. Formats that already have their own fast
    // paths (RAW with embedded preview, PSD deferred composite, editable/HEIC proxy)
    // are excluded because ShouldUseForegroundRasterPreview or the RAW debounce
    // already handles them correctly.
    bool LargeFileNeedsBrowseProxy(const std::wstring& path) const {
        if (SequenceActive()) return false;
        if (ShouldUseForegroundRasterPreview(path)) return false; // already bounded
        if (IsRawExtension(path)) return false;                   // RAW: embedded preview path
        if (IsPsdExtension(path)) return false;                   // PSD: deferred composite path
        // Apply size threshold: files ≥ 4 MB risk blocking the UI for 500 ms+.
        // Small PNG icons and web-resolution JPEGs (<4 MB) decode fast enough that
        // a full-res first paint causes no perceptible stall.
        constexpr std::uint64_t kLargeFileThresholdBytes = 4ull * 1024ull * 1024ull;
        try {
            const auto fileSize = std::filesystem::file_size(std::filesystem::path(path));
            return fileSize >= kLargeFileThresholdBytes;
        } catch (...) {
            return false;
        }
    }

    void CancelPrefetchSynchronousIo() {
        for (std::thread& worker : imageCache_.PrefetchWorkerThreads()) {
            if (worker.joinable()) CancelSynchronousIo(worker.native_handle());
        }
    }

    void CancelAllDecoderSynchronousIo() {
        for (std::size_t workerIndex = 0; workerIndex < imageLoad_.ForegroundWorkerCount(); ++workerIndex) {
            if (imageLoad_.ForegroundWorkerJoinable(workerIndex))
                CancelSynchronousIo(imageLoad_.ForegroundWorkerNativeHandle(workerIndex));
        }
        if (imageLoad_.UpgradeWorkerJoinable()) CancelSynchronousIo(imageLoad_.UpgradeWorkerNativeHandle());
        CancelPrefetchSynchronousIo();
    }

    void CancelShutdownSynchronousIo() {
        // Cooperative generation cancellation handles normal navigation. During
        // process shutdown additionally interrupt blocking filesystem/WIC calls
        // owned by every long-lived or auxiliary worker before any join occurs.
        CancelAllDecoderSynchronousIo();
        if (fastBrowseFeedbackThread_.joinable()) CancelSynchronousIo(fastBrowseFeedbackThread_.native_handle());
        if (folderBrowse_.ScanWorkerJoinable()) CancelSynchronousIo(folderBrowse_.ScanWorkerNativeHandle());
        if (folderBrowse_.OrderWorkerJoinable()) CancelSynchronousIo(folderBrowse_.OrderWorkerNativeHandle());
        if (recipeSave_.WorkerJoinable()) CancelSynchronousIo(recipeSave_.WorkerNativeHandle());
        if (temporaryGroupRuntime_.AvailabilityWorkerJoinable())
            CancelSynchronousIo(temporaryGroupRuntime_.AvailabilityWorkerNativeHandle());
        if (folderBrowse_.InitialPathWorkerJoinable())
            CancelSynchronousIo(folderBrowse_.InitialPathWorkerNativeHandle());
        if (animationColorWindowThread_.joinable())
            CancelSynchronousIo(animationColorWindowThread_.native_handle());
        if (monitorColorRefreshThread_.joinable())
            CancelSynchronousIo(monitorColorRefreshThread_.native_handle());
        if (chromaPreviewThread_.joinable())
            CancelSynchronousIo(chromaPreviewThread_.native_handle());
        CancelCompareLoadIo();
        for (auto& entry : compareSession_.UpgradeThreads()) {
            if (entry.worker.joinable()) CancelSynchronousIo(entry.worker.native_handle());
        }
        editWorkspaceRuntime_.CancelRecipePreviewSynchronousIo();
        for (std::thread& worker : auxiliaryThreads_) {
            if (worker.joinable()) CancelSynchronousIo(worker.native_handle());
        }
    }

    void CaptureShutdownCancelHandlesSnapshot() {
        // Called on the UI owner thread after shuttingDown_ closes new worker
        // admission and before any shutdown join()/clear() begins. Duplicate
        // independent Win32 thread handles so the background shutdown watchdog
        // can retry CancelSynchronousIo without ever reading std::thread
        // objects or containers that ~ViewerApp() is concurrently joining.
        std::vector<OwnedShutdownThreadHandle> snapshot;
        const HANDLE selfProcess = GetCurrentProcess();
        const auto captureHandle = [&](HANDLE raw) {
            if (!raw) return;
            HANDLE duplicated = nullptr;
            if (DuplicateHandle(
                    selfProcess, raw, selfProcess, &duplicated,
                    THREAD_TERMINATE | SYNCHRONIZE, FALSE, 0) != FALSE && duplicated) {
                snapshot.emplace_back(duplicated);
            }
        };
        for (std::size_t workerIndex = 0u; workerIndex < imageLoad_.ForegroundWorkerCount(); ++workerIndex) {
            if (imageLoad_.ForegroundWorkerJoinable(workerIndex))
                captureHandle(imageLoad_.ForegroundWorkerNativeHandle(workerIndex));
        }
        if (imageLoad_.UpgradeWorkerJoinable()) captureHandle(imageLoad_.UpgradeWorkerNativeHandle());
        for (std::thread& worker : imageCache_.PrefetchWorkerThreads()) {
            if (worker.joinable()) captureHandle(worker.native_handle());
        }
        if (fastBrowseFeedbackThread_.joinable()) captureHandle(fastBrowseFeedbackThread_.native_handle());
        if (folderBrowse_.ScanWorkerJoinable()) captureHandle(folderBrowse_.ScanWorkerNativeHandle());
        if (folderBrowse_.OrderWorkerJoinable()) captureHandle(folderBrowse_.OrderWorkerNativeHandle());
        if (recipeSave_.WorkerJoinable()) captureHandle(recipeSave_.WorkerNativeHandle());
        if (temporaryGroupRuntime_.AvailabilityWorkerJoinable())
            captureHandle(temporaryGroupRuntime_.AvailabilityWorkerNativeHandle());
        if (folderBrowse_.InitialPathWorkerJoinable())
            captureHandle(folderBrowse_.InitialPathWorkerNativeHandle());
        if (animationColorWindowThread_.joinable())
            captureHandle(animationColorWindowThread_.native_handle());
        if (monitorColorRefreshThread_.joinable())
            captureHandle(monitorColorRefreshThread_.native_handle());
        if (chromaPreviewThread_.joinable())
            captureHandle(chromaPreviewThread_.native_handle());
        for (std::thread& worker : compareSession_.LoadThreads()) {
            if (worker.joinable()) captureHandle(worker.native_handle());
        }
        for (auto& entry : compareSession_.UpgradeThreads()) {
            if (entry.worker.joinable()) captureHandle(entry.worker.native_handle());
        }
        std::vector<void*> recipePreviewHandles;
        editWorkspaceRuntime_.DuplicateRecipePreviewWorkerHandles(recipePreviewHandles);
        for (void* raw : recipePreviewHandles) {
            if (raw) snapshot.emplace_back(static_cast<HANDLE>(raw));
        }
        for (std::thread& worker : auxiliaryThreads_) {
            if (worker.joinable()) captureHandle(worker.native_handle());
        }
        std::vector<OwnedShutdownThreadHandle> previous;
        {
            std::lock_guard<std::mutex> lock(shutdownCancelHandlesMutex_);
            previous.swap(shutdownCancelHandles_);
            shutdownCancelHandles_.swap(snapshot);
        }
        // Destroy any replaced duplicated handles outside the lock.
    }

    std::size_t CancelShutdownSynchronousIoFromSnapshot() {
        std::size_t handleCount = 0u;
        {
            std::lock_guard<std::mutex> lock(shutdownCancelHandlesMutex_);
            handleCount = shutdownCancelHandles_.size();
            for (const auto& handle : shutdownCancelHandles_) {
                if (handle.get()) CancelSynchronousIo(handle.get());
            }
        }
        shutdownWatchdogCancelPasses_.fetch_add(1u, std::memory_order_acq_rel);
        return handleCount;
    }

    void ClearShutdownCancelHandles() {
        std::vector<OwnedShutdownThreadHandle> released;
        {
            std::lock_guard<std::mutex> lock(shutdownCancelHandlesMutex_);
            released.swap(shutdownCancelHandles_);
        }
    }

    void RequestAllBackgroundWorkersStopForShutdown() {
        // Closing a window must never synchronously wait inside a window message.
        // Signal every long-lived worker first so cancellation races the HWND
        // teardown; the destructor joins only after the message loop has exited.
        RequestFolderScanWorkerStop();
        RequestUpgradeWorkerStop();
        RequestLoadWorkersStop();
        RequestFastBrowseFeedbackWorkerStop();
        RequestPrefetchWorkersStop();
        RequestRecipeSaveWorkerStop();
        RequestTemporaryGroupAvailabilityWorkerStop();
        RequestInitialPathResolveWorkerStop();
        RequestCompareLoadWorkersStop();
        RequestMonitorColorRefreshWorkerStop();
        RequestChromaPreviewWorkerStop();
        const auto cancelPdfToken = [](const auto& token) {
            if (token) token->store(true, std::memory_order_release);
        };
        // PdfSessionRuntime owns the backend request tokens separately from
        // PdfAsyncRuntime's UI delivery gates. Close must revoke both so an
        // executing gallery/page/OCR/export request observes shutdown before
        // the destructor joins auxiliary threads.
        cancelPdfToken(pdfRuntime_.OpenCancel());
        cancelPdfToken(pdfRuntime_.PageCancel());
        cancelPdfToken(pdfRuntime_.GalleryCancel());
        cancelPdfToken(pdfRuntime_.TextCancel());
        cancelPdfToken(pdfRuntime_.PhotoshopCancel());
        cancelPdfToken(pdfRuntime_.ExportCancel());
        CancelPdfAsyncOperations();
        ++animationColorWindowGeneration_;
        CancelShutdownSynchronousIo();
    }

    void BlockSpeculativePrefetchForDetailUpgrade() {
        if (detailUpgradeBlocksPrefetch_.exchange(true, std::memory_order_acq_rel)) return;
        if (BrowseDiagEnabled()) {
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=detail_block qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" active=1 serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(imageLoad_.CurrentGeneration()));
        }
        // Current-image native detail outranks speculative neighbours. Cancel any
        // already-running prefetch once; workers remain asleep until CPU decode ends.
        CancelSpeculativePrefetch();
    }

    void ReleaseSpeculativePrefetchAfterDetailUpgrade(bool queueAdjacent = true) {
        if (!detailUpgradeBlocksPrefetch_.exchange(false, std::memory_order_acq_rel)) return;
        if (BrowseDiagEnabled()) {
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=detail_block qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" active=0 queueAdjacent=" + std::to_wstring(queueAdjacent ? 1 : 0) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(imageLoad_.CurrentGeneration()));
        }
        imageCache_.NotifyPrefetchWorkers();
        if (queueAdjacent && !shuttingDown_.load() && !windowMinimized_ && !navigationState_.fast &&
            !imageLoad_.IsForegroundActive() && !imageCache_.IsViewportPrefetchPaused()) {
            QueueAdjacentPrefetch();
        }
    }

    void CancelSpeculativePrefetch() {
        NavigationUiTrace uiTrace(L"CancelSpeculativePrefetch", navigationActiveSerial_, imageLoad_.CurrentGeneration());
        extraRasterPrefetchAllowed_.store(false, std::memory_order_release);
        // Callers reach this only when no completed ViewportReady frame or exact
        // in-flight handoff is being preserved for the visible target. Advancing
        // the epoch then cancels obsolete speculative decoders cooperatively so
        // foreground work cannot wait behind an unrelated old working set.
        const std::uint64_t oldEpoch = imageCache_.CurrentPrefetchEpoch();
        std::wstring diagInFlight, diagQueued;
        std::size_t diagQCount = 0u, diagFCount = 0u;
        if (BrowseDiagEnabled()) {
            imageCache_.DiagPrefetchSnapshot(diagInFlight, diagQueued, diagQCount, diagFCount);
        }
        const std::uint64_t nextEpoch = imageCache_.AdvancePrefetchEpoch();
        imageCache_.ResetPrefetchForNewEpoch(
            viewerPipeline_.Begin(
                fasticc::ViewerPipelineLane::Prefetch,
                L"prefetch:" + std::to_wstring(nextEpoch) + L":" + ToLower(monitorProfilePath_)));
        CancelPrefetchSynchronousIo();
        if (BrowseDiagEnabled() && (diagQCount > 0u || diagFCount > 0u)) {
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=pf_cancel qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
                L" oldEpoch=" + std::to_wstring(oldEpoch) +
                L" newEpoch=" + std::to_wstring(nextEpoch) +
                L" qCount=" + std::to_wstring(diagQCount) +
                L" fCount=" + std::to_wstring(diagFCount) +
                L" inFlight=" + (diagInFlight.empty() ? L"none" : diagInFlight) +
                L" queued=" + (diagQueued.empty() ? L"none" : diagQueued));
        }
    }

    void PauseSpeculativePrefetchForViewportInteraction(bool ordinaryWheelZoom = false) {
        MarkFullResolutionViewInteraction(ordinaryWheelZoom);
        if (imageCache_.IsViewportPrefetchPaused()) return;
        imageCache_.SetViewportPrefetchPaused(true);
        CancelSpeculativePrefetch();
    }

    void ResumeSpeculativePrefetchAfterViewportInteraction(bool restartStableCommit = true) {
        if (restartStableCommit) {
            lastStableViewInteractionTime_ = GetTickCount64();
            lastStableViewSnapshot_ = CaptureStableFullResolutionViewSnapshot();
        }
        if (!imageCache_.IsViewportPrefetchPaused()) {
            if (restartStableCommit) RestartPendingFullResolutionStableCommit();
            return;
        }
        imageCache_.SetViewportPrefetchPaused(false);
        if (restartStableCommit) RestartPendingFullResolutionStableCommit();
        if (shuttingDown_.load() || windowMinimized_ || navigationState_.fast ||
            imageLoad_.IsForegroundActive()) {
            return;
        }
        if (monitorColorRefreshDeferred_) {
            monitorColorRefreshDeferred_ = false;
            QueueMonitorColorRefresh(monitorProfilePath_);
            return;
        }
        QueueAdjacentPrefetch();
        if (workspaceMode_ == WorkspaceMode::Normal &&
            normalThumbnailBrowserState_.visible && !normalThumbnailBrowserState_.closing) {
            normalThumbnailBrowserState_.prefetchPending = true;
            QueueNormalThumbnailBrowserPrefetch();
            InvalidateImageViewport();
        } else if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                if (ComparePaneShowsThumbnailBrowser(pane)) {
                    compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(pane))].prefetchPending = true;
                    QueueCompareEmptyPickerPrefetch(pane);
                    InvalidateComparePane(pane);
                }
            }
        }
        if (CompareCandidateStripVisible() && !compareCandidateStripCollapsed_) {
            QueueCompareCandidateStripPrefetch();
            InvalidateCompareCandidateStripVisuals();
        }
    }

    void ArmViewportInteractionSettle(UINT delayMs) {
        KillTimer(hwnd_, kViewportInteractionSettleTimerId);
        if (SetTimer(hwnd_, kViewportInteractionSettleTimerId,
                std::max<UINT>(80u, delayMs), nullptr) == 0u) {
            ResumeSpeculativePrefetchAfterViewportInteraction(false);
        }
    }

    void CancelPendingPrefetchForForeground() {
        // Foreground navigation owns the latest target. In-flight background
        // work must yield before a current-image decode is queued.
        imageLoad_.SetForegroundActive(true);
        CancelSpeculativePrefetch();
        // CancelSpeculativePrefetch already interrupts background lanes; only
        // foreground/detail decoders need an additional synchronous I/O cancel.
        CancelForegroundDecoderSynchronousIo();
    }

    void CancelForegroundDecoderSynchronousIo() {
        NavigationUiTrace uiTrace(L"CancelForegroundDecoderSynchronousIo", navigationActiveSerial_, imageLoad_.CurrentGeneration());
        for (std::size_t workerIndex = 0; workerIndex < imageLoad_.ForegroundWorkerCount(); ++workerIndex) {
            if (imageLoad_.ForegroundWorkerJoinable(workerIndex))
                CancelSynchronousIo(imageLoad_.ForegroundWorkerNativeHandle(workerIndex));
        }
        if (imageLoad_.UpgradeWorkerJoinable()) CancelSynchronousIo(imageLoad_.UpgradeWorkerNativeHandle());
    }

    void CancelDelayedLoadOverlay() {
        KillTimer(hwnd_, kForegroundLoadOverlayTimerId);
        delayedLoadOverlayGeneration_ = 0;
        delayedLoadOverlayText_.clear();
        delayedLoadOverlayTimerArmed_ = false;
        delayedLoadOverlayVisible_ = false;
        delayedLoadOverlayFastNavigation_ = false;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::DelayedForegroundLoad);
    }

    void ArmDelayedLoadOverlay(uint64_t generation, const std::wstring& text,
        UINT delayMs = 220u, bool fastNavigation = false) {
        if (fastNavigation && delayedLoadOverlayFastNavigation_ &&
            (delayedLoadOverlayTimerArmed_ || delayedLoadOverlayVisible_)) {
            // Holding a navigation key continually changes the target. Keep the
            // original 0.5 second deadline instead of restarting it on every
            // repeat, while making the eventual overlay belong to the newest file.
            delayedLoadOverlayGeneration_ = generation;
            delayedLoadOverlayText_ = text;
            if (delayedLoadOverlayVisible_) BeginOverlayLease(fasticc::OverlayLeaseKind::DelayedForegroundLoad, generation, text);
            return;
        }
        KillTimer(hwnd_, kForegroundLoadOverlayTimerId);
        delayedLoadOverlayGeneration_ = generation;
        delayedLoadOverlayText_ = text;
        delayedLoadOverlayTimerArmed_ =
            SetTimer(hwnd_, kForegroundLoadOverlayTimerId, delayMs, nullptr) != 0;
        delayedLoadOverlayVisible_ = false;
        delayedLoadOverlayFastNavigation_ = fastNavigation;
    }

    bool IsPbrPreviewActive() const noexcept {
        return advancedPreviewHost_.AdvancedActive() &&
            advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::PbrMaterial;
    }

    static std::wstring PbrOnOff(bool value) { return value ? L"开" : L"关"; }

    static std::wstring PbrFloat(float value, int precision = 2) {
        std::wostringstream stream;
        stream.setf(std::ios::fixed);
        stream << std::setprecision(precision) << value;
        return stream.str();
    }

    static std::string PbrUtf8(const std::wstring& text) {
        if (text.empty()) return {};
        const int count = WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
            nullptr, 0, nullptr, nullptr);
        if (count <= 0) return {};
        std::string out(static_cast<std::size_t>(count), '\0');
        WideCharToMultiByte(CP_UTF8, 0, text.data(), static_cast<int>(text.size()),
            out.data(), count, nullptr, nullptr);
        return out;
    }

    static qiewer::preview::ModelMaterialPreset ModelMaterialPresetForMenuId(UINT id) {
        using Preset = qiewer::preview::ModelMaterialPreset;
        static constexpr Preset presets[] = {Preset::Original, Preset::Gray, Preset::White,
            Preset::Gold, Preset::Silver, Preset::Skin, Preset::Clay};
        return presets[id - kModelMaterialMenuFirst];
    }

    std::vector<ContextPopupItem> BuildModelMaterialMenuItems() const {
        static constexpr const wchar_t* labels[] = {
            L"原始材质  Ctrl+1", L"灰模  Ctrl+2", L"白模  Ctrl+3", L"金色金属  Ctrl+4",
            L"银色金属  Ctrl+5", L"皮肤  Ctrl+6", L"粘土  Ctrl+7"};
        std::vector<ContextPopupItem> items;
        for (UINT id = kModelMaterialMenuFirst; id <= kModelMaterialMenuLast; ++id) {
            const auto preset = ModelMaterialPresetForMenuId(id);
            const bool available = preset != qiewer::preview::ModelMaterialPreset::Original ||
                advancedPreviewHost_.HasOriginalModelMaterial();
            items.push_back({id, labels[id - kModelMaterialMenuFirst], available, false,
                advancedPreviewHost_.ModelMaterialPreview() == preset});
        }
        return items;
    }

    void ShowModelMaterialMenu() {
        if (!previewMaterialButton_ || modelStaticPreviewActive_ ||
            advancedPreviewHost_.ActiveMode() != qiewer::preview::AdvancedPreviewMode::Model3D) return;
        if (contextPopupWindow_ && IsWindowVisible(contextPopupWindow_) &&
            contextPopupOwnerButton_ == previewMaterialButton_) {
            CloseContextPopup();
            return;
        }
        RECT button{};
        GetWindowRect(previewMaterialButton_, &button);
        ShowRoundedContextPopup(BuildModelMaterialMenuItems(), button.left, button.top, false, true);
        if (contextPopupWindow_) {
            contextPopupOwnerButton_ = previewMaterialButton_;
            InvalidateRect(previewMaterialButton_, nullptr, FALSE);
        }
    }

    std::vector<ContextPopupItem> BuildModelEnvironmentMenuItems() const {
        using Preset = qiewer::preview::ModelEnvironmentPreset;
        const auto current = advancedPreviewHost_.CurrentModelEnvironmentPreset();
        return {
            {kModelEnvironmentMenuDefault, L"默认（黑白）  1", true, false, current == Preset::Default},
            {kModelEnvironmentMenuBlueSky, L"蓝天（程序化天空）  2", true, false, current == Preset::BlueSky},
            {kModelEnvironmentMenuSunset, L"夕阳（程序化天空）  3", true, false, current == Preset::Sunset},
            {0u, L"", false, true, false},
            {kPreviewEnvironmentChoose, L"选择环境贴图…  4", true, false, current == Preset::Custom},
        };
    }

    void ShowModelEnvironmentMenu() {
        if (!previewEnvironmentButton_ || modelStaticPreviewActive_ ||
            advancedPreviewHost_.ActiveMode() != qiewer::preview::AdvancedPreviewMode::Model3D) return;
        if (contextPopupWindow_ && IsWindowVisible(contextPopupWindow_) &&
            contextPopupOwnerButton_ == previewEnvironmentButton_) {
            CloseContextPopup();
            return;
        }
        RECT button{};
        GetWindowRect(previewEnvironmentButton_, &button);
        ShowRoundedContextPopup(BuildModelEnvironmentMenuItems(), button.left, button.top, false, true);
        if (contextPopupWindow_) contextPopupOwnerButton_ = previewEnvironmentButton_;
    }

    bool HandleModelEnvironmentCommand(UINT id) {
        using Preset = qiewer::preview::ModelEnvironmentPreset;
        Preset preset = Preset::Default;
        if (id == kModelEnvironmentMenuDefault) preset = Preset::Default;
        else if (id == kModelEnvironmentMenuBlueSky) preset = Preset::BlueSky;
        else if (id == kModelEnvironmentMenuSunset) preset = Preset::Sunset;
        else return false;
        if (modelStaticPreviewActive_ ||
            advancedPreviewHost_.ActiveMode() != qiewer::preview::AdvancedPreviewMode::Model3D) return true;
        const std::wstring path = CurrentSourcePath();
        if (!path.empty()) {
            advancedPreviewHost_.RequestEnvironmentPreset(path, preset, imageLoad_.CurrentGeneration());
        }
        return true;
    }

    bool HandleModelMaterialCommand(UINT id) {
        if (id < kModelMaterialMenuFirst || id > kModelMaterialMenuLast) return false;
        if (modelStaticPreviewActive_ ||
            advancedPreviewHost_.ActiveMode() != qiewer::preview::AdvancedPreviewMode::Model3D) return true;
        if (!advancedPreviewHost_.SetModelMaterialPreview(ModelMaterialPresetForMenuId(id))) {
            ShowToast(L"暂时无法切换材质预览，请重试", fasticc::UiToastKind::WarningOrError);
        }
        RefreshUiFeedbackTicker();
        InvalidateImageViewport();
        return true;
    }

    void ShowPbrMenu(std::vector<ContextPopupItem> items) {
        if (!previewPbrControlsButton_ || items.empty()) return;
        for (auto& item : items) {
            // Preserve every original command and its enable/checked state.
            // Only existing value-only rows gain a right-aligned value column.
            if (item.id != 0u || item.separator) continue;
            const auto colon = item.text.find(L'：');
            if (colon != std::wstring::npos && colon + 1 < item.text.size()) {
                item.valueText = item.text.substr(colon + 1);
                item.text.resize(colon);
            }
        }
        RECT button{};
        GetWindowRect(previewPbrControlsButton_, &button);
        ShowRoundedContextPopup(std::move(items), button.left, button.top, false, true);
        if (contextPopupWindow_) contextPopupOwnerButton_ = previewPbrControlsButton_;
    }

    void ShowPbrRootMenu() {
        if (!IsPbrPreviewActive()) return;
        if (contextPopupWindow_ && IsWindowVisible(contextPopupWindow_) &&
            contextPopupOwnerButton_ == previewPbrControlsButton_) {
            CloseContextPopup();
            return;
        }
        std::vector<ContextPopupItem> items;
        items.reserve(14u);
        items.push_back({kPbrMenuPreset, L"预设", true, false});
        items.push_back({kPbrMenuSeamless, L"无缝 Seamless", true, false});
        items.push_back({kPbrMenuDelight, L"去光影 Delight", true, false});
        items.push_back({kPbrMenuHeight, L"Height", true, false});
        items.push_back({kPbrMenuNormal, L"Normal", true, false});
        items.push_back({kPbrMenuRoughness, L"Roughness", true, false});
        items.push_back({kPbrMenuMetallic, L"Metallic", true, false});
        items.push_back({kPbrMenuAo, L"AO", true, false});
        items.push_back({0u, L"", false, true});
        items.push_back({kPbrMenuPreview, L"预览 / Debug", true, false});
        items.push_back({kPbrMenuEnvironment, L"环境 / 灯光", true, false});
        items.push_back({kPbrMenuExport, advancedPreviewHost_.PbrExportBusy() ? L"导出（处理中…）" : L"导出",
            advancedPreviewHost_.HasResolvedPbrMapSet() && !advancedPreviewHost_.PbrExportBusy(), false});
        items.push_back({0u, L"", false, true});
        items.push_back({kPbrRegenerate, L"重新生成", true, false});
        items.push_back({kPbrResetGenerator, L"重置生成参数", true, false});
        ShowPbrMenu(std::move(items));
    }

    void ShowPbrCategoryMenu(UINT category) {
        if (!IsPbrPreviewActive()) return;
        const auto p = advancedPreviewHost_.PbrGeneratorParams();
        const auto s = advancedPreviewHost_.PbrPreviewState();
        std::vector<ContextPopupItem> items;
        switch (category) {
            case kPbrMenuPreset:
                items = {{kPbrPresetDefault,L"通用",true,false},{kPbrPresetRock,L"岩石",true,false},
                         {kPbrPresetOrganic,L"有机 / 布料",true,false},{kPbrPresetMetal,L"金属",true,false},
                         {kPbrPresetGround,L"地面",true,false},{kPbrPresetSmooth,L"平滑",true,false}};
                break;
            case kPbrMenuSeamless:
                items = {{kPbrSeamlessToggle,L"无缝："+PbrOnOff(p.seamlessEnabled),true,false},
                         {0u,L"混合："+PbrFloat(p.seamlessBlendPercent,0)+L"%",false,false},
                         {kPbrSeamlessBlendDown,L"混合 -5%",true,false},{kPbrSeamlessBlendUp,L"混合 +5%",true,false}};
                break;
            case kPbrMenuDelight:
                items = {{kPbrDelightToggle,L"去光影："+PbrOnOff(p.delightEnabled),true,false},
                         {0u,L"半径："+std::to_wstring(p.delightRadius),false,false},
                         {kPbrDelightRadiusDown,L"半径 -10",true,false},{kPbrDelightRadiusUp,L"半径 +10",true,false},
                         {kPbrDelightShadowDown,L"阴影强度 -0.1",true,false},{kPbrDelightShadowUp,L"阴影强度 +0.1（当前 "+PbrFloat(p.delightShadowStrength,1)+L"）",true,false},
                         {kPbrDelightHighlightDown,L"高光强度 -0.1",true,false},{kPbrDelightHighlightUp,L"高光强度 +0.1（当前 "+PbrFloat(p.delightHighlightStrength,1)+L"）",true,false},
                         {kPbrDelightSharpenDown,L"细节锐化 -0.1",true,false},{kPbrDelightSharpenUp,L"细节锐化 +0.1（当前 "+PbrFloat(p.delightSharpen,1)+L"）",true,false}};
                break;
            case kPbrMenuHeight:
                items = {{0u,L"对比度："+PbrFloat(p.heightContrast,2),false,false},
                         {kPbrHeightContrastDown,L"对比度 -0.1",true,false},{kPbrHeightContrastUp,L"对比度 +0.1",true,false},
                         {0u,L"亮度："+PbrFloat(p.heightBrightness,2),false,false},
                         {kPbrHeightBrightnessDown,L"亮度 -0.05",true,false},{kPbrHeightBrightnessUp,L"亮度 +0.05",true,false},
                         {kPbrHeightInvert,L"反相："+PbrOnOff(p.heightInvert),true,false}};
                break;
            case kPbrMenuNormal:
                items = {{0u,L"强度："+PbrFloat(p.normalStrength,2),false,false},
                         {kPbrNormalStrengthDown,L"强度 -0.1",true,false},{kPbrNormalStrengthUp,L"强度 +0.1",true,false},
                         {kPbrNormalFilter,L"算法："+std::wstring(p.normalFilter==qiewer::preview::pbr::NormalFilter::Sobel?L"Sobel":L"Simple"),true,false},
                         {kPbrNormalSharpen,L"锐化："+PbrOnOff(p.normalSharpen),true,false},
                         {kPbrNormalInvertX,L"反转 X/R："+PbrOnOff(p.invertNormalX),true,false},
                         {kPbrNormalInvertY,L"反转 Y/G："+PbrOnOff(p.invertNormalY),true,false}};
                break;
            case kPbrMenuRoughness:
                items = {{0u,L"偏移："+PbrFloat(p.roughnessBias,2),false,false},
                         {kPbrRoughnessBiasDown,L"偏移 -0.05",true,false},{kPbrRoughnessBiasUp,L"偏移 +0.05",true,false},
                         {0u,L"局部细节："+PbrFloat(p.roughnessDetail,2),false,false},
                         {kPbrRoughnessDetailDown,L"细节 -0.1",true,false},{kPbrRoughnessDetailUp,L"细节 +0.1",true,false},
                         {kPbrRoughnessInvert,L"亮度反相："+PbrOnOff(p.roughnessInvertLuma),true,false}};
                break;
            case kPbrMenuMetallic:
                items = {{kPbrMetallicInfer,L"生成 Metallic Map："+PbrOnOff(p.inferMetallic),true,false},
                         {0u,L"阈值："+PbrFloat(p.metallicThreshold,2),false,false},
                         {kPbrMetallicThresholdDown,L"阈值 -0.05",true,false},{kPbrMetallicThresholdUp,L"阈值 +0.05",true,false},
                         {0u,L"过渡："+PbrFloat(p.metallicTransition,2),false,false},
                         {kPbrMetallicTransitionDown,L"过渡 -0.02",true,false},{kPbrMetallicTransitionUp,L"过渡 +0.02",true,false},
                         {0u,L"无贴图时材质 Metallic："+PbrFloat(s.scalarMetallic,2),false,false},
                         {kPbrScalarMetallicDown,L"材质 Metallic -0.05",true,false},{kPbrScalarMetallicUp,L"材质 Metallic +0.05",true,false}};
                break;
            case kPbrMenuAo:
                items = {{0u,L"半径："+std::to_wstring(p.aoRadius),false,false},
                         {kPbrAoRadiusDown,L"半径 -1",true,false},{kPbrAoRadiusUp,L"半径 +1",true,false},
                         {0u,L"强度："+PbrFloat(p.aoStrength,2),false,false},
                         {kPbrAoStrengthDown,L"强度 -0.1",true,false},{kPbrAoStrengthUp,L"强度 +0.1",true,false},
                         {0u,L"Power："+PbrFloat(p.aoPower,2),false,false},
                         {kPbrAoPowerDown,L"Power -0.1",true,false},{kPbrAoPowerUp,L"Power +0.1",true,false}};
                break;
            case kPbrMenuPreview:
                items = {{kPbrViewPbr,L"查看：PBR",true,false},{kPbrViewDiffuse,L"查看：Diffuse",true,false},
                         {kPbrViewNormal,L"查看：Normal",true,false},{kPbrViewRoughness,L"查看：Roughness",true,false},
                         {kPbrViewAo,L"查看：AO",true,false},{kPbrViewMetallic,L"查看：Metallic",true,false},
                         {kPbrViewHeight,L"查看：Height",true,false},{0u,L"",false,true},
                         {0u,L"UV Tiling："+PbrFloat(s.uvTiling,1)+L"×",false,false},
                         {kPbrUvDown,L"UV -0.5×",true,false},{kPbrUvUp,L"UV +0.5×",true,false},
                         {0u,L"位移："+PbrFloat(s.displacementScale,2),false,false},
                         {kPbrDisplacementDown,L"位移 -0.01",true,false},{kPbrDisplacementUp,L"位移 +0.01",true,false},
                         {kPbrPreviewResetState,L"复位 PBR 预览状态",true,false}};
                break;
            case kPbrMenuEnvironment:
                items = {{kPreviewEnvironmentChoose,L"选择自定义 HDRI…",true,false},
                         {kPbrEnvironmentBackgroundToggle,L"显示 HDR 背景："+PbrOnOff(s.showEnvironmentBackground),true,false},
                         {kPbrHdrRotationDown,L"HDR 旋转 -15°",true,false},{kPbrHdrRotationUp,L"HDR 旋转 +15°（当前 "+PbrFloat(s.hdrRotationDeg,0)+L"°）",true,false},
                         {kPbrEnvironmentIntensityDown,L"环境强度 -0.1",true,false},{kPbrEnvironmentIntensityUp,L"环境强度 +0.1（当前 "+PbrFloat(s.environmentIntensity,1)+L"）",true,false},
                         {kPbrLightRotationDown,L"主灯旋转 -15°",true,false},{kPbrLightRotationUp,L"主灯旋转 +15°（当前 "+PbrFloat(s.lightRotationDeg,0)+L"°）",true,false},
                         {kPbrLightIntensityDown,L"主灯强度 -0.1",true,false},{kPbrLightIntensityUp,L"主灯强度 +0.1（当前 "+PbrFloat(s.lightIntensity,1)+L"）",true,false},
                         {0u,L"",false,true},{kPbrBackgroundDark,L"背景：深色",true,false},{kPbrBackgroundLight,L"背景：浅色",true,false},
                         {kPbrBackgroundChecker,L"背景：棋盘",true,false},{kPbrBackgroundCustom,L"背景：自定义颜色…",true,false}};
                break;
            case kPbrMenuExport: {
                const wchar_t* format = pbrExportFormat_ == qiewer::preview::pbr::ExportFormat::Png ? L"PNG" :
                    (pbrExportFormat_ == qiewer::preview::pbr::ExportFormat::Jpeg ? L"JPG" : L"TGA");
                const bool exportIdle = !advancedPreviewHost_.PbrExportBusy();
                const bool canExport = advancedPreviewHost_.HasResolvedPbrMapSet() && exportIdle;
                const auto canExportMap = [&](qiewer::preview::pbr::Map map) {
                    return exportIdle && advancedPreviewHost_.HasResolvedPbrMap(map);
                };
                items = {{0u,L"当前格式："+std::wstring(format),false,false},
                         {kPbrExportFormatPng,L"格式：PNG",exportIdle,false},{kPbrExportFormatJpeg,L"格式：JPG",exportIdle,false},{kPbrExportFormatTga,L"格式：TGA",exportIdle,false},
                         {kPbrExportJpegQualityDown,L"JPG 质量 -5",exportIdle && pbrExportFormat_==qiewer::preview::pbr::ExportFormat::Jpeg,false},
                         {kPbrExportJpegQualityUp,L"JPG 质量 +5（当前 "+std::to_wstring(pbrExportJpegQuality_)+L"）",exportIdle && pbrExportFormat_==qiewer::preview::pbr::ExportFormat::Jpeg,false},
                         {0u,L"",false,true},{kPbrExportZip,L"导出整套 ZIP…",canExport,false},
                         {kPbrExportDiffuse,L"导出 Diffuse…",canExportMap(qiewer::preview::pbr::Map::Diffuse),false},
                         {kPbrExportNormal,L"导出 Normal…",canExportMap(qiewer::preview::pbr::Map::Normal),false},
                         {kPbrExportRoughness,L"导出 Roughness…",canExportMap(qiewer::preview::pbr::Map::Roughness),false},
                         {kPbrExportAo,L"导出 AO…",canExportMap(qiewer::preview::pbr::Map::Ao),false},
                         {kPbrExportMetallic,L"导出 Metallic…",canExportMap(qiewer::preview::pbr::Map::Metallic),false},
                         {kPbrExportHeight,L"导出 Height…",canExportMap(qiewer::preview::pbr::Map::Height),false}};
                break;
            }
            default: return;
        }
        // Reflect the existing generator and preview state; do not create a second owner.
        using qiewer::preview::pbr::ViewMode;
        using qiewer::preview::pbr::BackgroundMode;
        using qiewer::preview::pbr::ExportFormat;
        for (auto& item : items) {
            switch (item.id) {
                case kPbrSeamlessToggle: item.checked = p.seamlessEnabled; break;
                case kPbrDelightToggle: item.checked = p.delightEnabled; break;
                case kPbrHeightInvert: item.checked = p.heightInvert; break;
                case kPbrNormalSharpen: item.checked = p.normalSharpen; break;
                case kPbrNormalInvertX: item.checked = p.invertNormalX; break;
                case kPbrNormalInvertY: item.checked = p.invertNormalY; break;
                case kPbrRoughnessInvert: item.checked = p.roughnessInvertLuma; break;
                case kPbrMetallicInfer: item.checked = p.inferMetallic; break;
                case kPbrEnvironmentBackgroundToggle: item.checked = s.showEnvironmentBackground; break;
                case kPbrViewPbr: item.checked = s.viewMode == ViewMode::Pbr; break;
                case kPbrViewDiffuse: item.checked = s.viewMode == ViewMode::Diffuse; break;
                case kPbrViewNormal: item.checked = s.viewMode == ViewMode::Normal; break;
                case kPbrViewRoughness: item.checked = s.viewMode == ViewMode::Roughness; break;
                case kPbrViewAo: item.checked = s.viewMode == ViewMode::Ao; break;
                case kPbrViewMetallic: item.checked = s.viewMode == ViewMode::Metallic; break;
                case kPbrViewHeight: item.checked = s.viewMode == ViewMode::Height; break;
                case kPbrBackgroundDark: item.checked = s.background == BackgroundMode::Dark; break;
                case kPbrBackgroundLight: item.checked = s.background == BackgroundMode::Light; break;
                case kPbrBackgroundChecker: item.checked = s.background == BackgroundMode::Checker; break;
                case kPbrBackgroundCustom: item.checked = s.background == BackgroundMode::CustomColor; break;
                case kPbrExportFormatPng: item.checked = pbrExportFormat_ == ExportFormat::Png; break;
                case kPbrExportFormatJpeg: item.checked = pbrExportFormat_ == ExportFormat::Jpeg; break;
                case kPbrExportFormatTga: item.checked = pbrExportFormat_ == ExportFormat::Tga; break;
                default: break;
            }
        }
        ShowPbrMenu(std::move(items));
    }

    void CommitPbrGeneratorParams(const qiewer::preview::pbr::Params& params) {
        if (!IsPbrPreviewActive()) return;
        imageLoad_.SetForegroundActive(true);
        BeginOverlayLease(fasticc::OverlayLeaseKind::ForegroundLoad, imageLoad_.CurrentGeneration(), L"正在重新生成 PBR…");
        advancedPreviewHost_.SetPbrGeneratorParams(params);
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    template <typename Fn>
    void MutatePbrGenerator(Fn&& fn) {
        auto params = advancedPreviewHost_.PbrGeneratorParams();
        fn(params);
        CommitPbrGeneratorParams(params);
    }

    template <typename Fn>
    void MutatePbrPreview(Fn&& fn) {
        if (!IsPbrPreviewActive()) return;
        auto state = advancedPreviewHost_.PbrPreviewState();
        fn(state);
        advancedPreviewHost_.ApplyPbrPreviewState(state);
        InvalidateImageViewport();
    }

    void ChoosePreviewEnvironmentFile() {
        using Mode = qiewer::preview::AdvancedPreviewMode;
        const auto mode = advancedPreviewHost_.ActiveMode();
        if (mode != Mode::Model3D && !IsPbrPreviewActive()) return;
        const std::wstring source = CurrentSourcePath();
        const auto generation = imageLoad_.CurrentGeneration();
        if (source.empty()) return;
        wchar_t fileBuffer[32768]{};
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = hwnd_;
        dialog.lpstrFile = fileBuffer;
        dialog.nMaxFile = static_cast<DWORD>(std::size(fileBuffer));
        dialog.lpstrFilter = L"HDR 环境图 (*.hdr;*.exr;*.pic)\0*.hdr;*.exr;*.pic\0所有文件 (*.*)\0*.*\0\0";
        dialog.lpstrTitle = mode == Mode::Model3D ? L"选择 3D 环境贴图" : L"选择 PBR 环境 HDRI";
        dialog.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_DONTADDTORECENT;
        if (!GetOpenFileNameW(&dialog)) return;
        if (shuttingDown_.load() || generation != imageLoad_.CurrentGeneration() ||
            mode != advancedPreviewHost_.ActiveMode() || !SamePath(source, CurrentSourcePath())) return;
        advancedPreviewHost_.RequestEnvironmentFile(source, fileBuffer, generation);
    }

    void ChoosePbrCustomBackground() {
        if (!IsPbrPreviewActive()) return;
        auto state = advancedPreviewHost_.PbrPreviewState();
        static COLORREF custom[16]{};
        CHOOSECOLORW choose{};
        choose.lStructSize = sizeof(choose);
        choose.hwndOwner = hwnd_;
        choose.rgbResult = RGB((state.customBackgroundRgb >> 16) & 0xffu,
                               (state.customBackgroundRgb >> 8) & 0xffu,
                               state.customBackgroundRgb & 0xffu);
        choose.lpCustColors = custom;
        choose.Flags = CC_FULLOPEN | CC_RGBINIT;
        if (!ChooseColorW(&choose)) return;
        state.background = qiewer::preview::pbr::BackgroundMode::CustomColor;
        state.customBackgroundRgb = (static_cast<std::uint32_t>(GetRValue(choose.rgbResult)) << 16u) |
                                    (static_cast<std::uint32_t>(GetGValue(choose.rgbResult)) << 8u) |
                                    static_cast<std::uint32_t>(GetBValue(choose.rgbResult));
        advancedPreviewHost_.ApplyPbrPreviewState(state);
        InvalidateImageViewport();
    }

    bool ChoosePbrSavePath(const std::wstring& suggestedName, const wchar_t* filter,
                           const wchar_t* defaultExtension, std::wstring& outPath) {
        wchar_t fileBuffer[32768]{};
        wcsncpy_s(fileBuffer, std::size(fileBuffer), suggestedName.c_str(), _TRUNCATE);
        OPENFILENAMEW dialog{};
        dialog.lStructSize = sizeof(dialog);
        dialog.hwndOwner = hwnd_;
        dialog.lpstrTitle = L"保存 PBR 导出文件";
        dialog.lpstrFile = fileBuffer;
        dialog.nMaxFile = static_cast<DWORD>(std::size(fileBuffer));
        dialog.lpstrFilter = filter;
        dialog.lpstrDefExt = defaultExtension;
        dialog.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
        if (!GetSaveFileNameW(&dialog)) return false;
        outPath = fileBuffer;
        return true;
    }

    std::wstring PbrSuggestedProjectName() const {
        std::wstring name = advancedPreviewHost_.PbrProjectName();
        if (name.empty()) name = std::filesystem::path(CurrentSourcePath()).stem().wstring();
        if (name.empty()) name = L"PBR_Texture";
        return name;
    }

    void BeginPbrZipExport() {
        if (!IsPbrPreviewActive() || !advancedPreviewHost_.HasResolvedPbrMapSet()) return;
        if (advancedPreviewHost_.PbrExportBusy()) {
            ShowToast(L"已有 PBR 导出任务正在进行");
            return;
        }
        std::wstring output;
        const std::wstring suggested = PbrSuggestedProjectName() + L".zip";
        if (!ChoosePbrSavePath(suggested, L"ZIP 压缩包 (*.zip)\0*.zip\0\0", L"zip", output)) return;
        qiewer::preview::pbr::ExportOptions options{};
        options.projectName = PbrUtf8(std::filesystem::path(output).stem().wstring());
        if (options.projectName.empty()) options.projectName = "PBR_Texture";
        options.format = pbrExportFormat_;
        options.jpegQuality = pbrExportJpegQuality_;
        if (advancedPreviewHost_.RequestPbrExportZip(output, std::move(options)))
            ShowToast(L"正在后台导出 PBR ZIP…");
        else
            ShowToast(L"已有 PBR 导出任务正在进行");
    }

    void BeginPbrSingleExport(qiewer::preview::pbr::Map map, const wchar_t* suffix) {
        if (!IsPbrPreviewActive() || !advancedPreviewHost_.HasResolvedPbrMapSet()) return;
        if (advancedPreviewHost_.PbrExportBusy()) {
            ShowToast(L"已有 PBR 导出任务正在进行");
            return;
        }
        if (!advancedPreviewHost_.HasResolvedPbrMap(map)) return;
        const wchar_t* ext = pbrExportFormat_ == qiewer::preview::pbr::ExportFormat::Png ? L"png" :
            (pbrExportFormat_ == qiewer::preview::pbr::ExportFormat::Jpeg ? L"jpg" : L"tga");
        const wchar_t* filter = pbrExportFormat_ == qiewer::preview::pbr::ExportFormat::Png
            ? L"PNG 图片 (*.png)\0*.png\0\0"
            : (pbrExportFormat_ == qiewer::preview::pbr::ExportFormat::Jpeg
                ? L"JPEG 图片 (*.jpg)\0*.jpg\0*.jpeg\0\0"
                : L"TGA 图片 (*.tga)\0*.tga\0\0");
        std::wstring output;
        const std::wstring suggested = PbrSuggestedProjectName() + L"_" + suffix + L"." + ext;
        if (!ChoosePbrSavePath(suggested, filter, ext, output)) return;
        if (advancedPreviewHost_.RequestPbrExportSingle(output, map, pbrExportFormat_, pbrExportJpegQuality_))
            ShowToast(L"正在后台导出贴图…");
        else
            ShowToast(L"已有 PBR 导出任务正在进行");
    }

    void EnterPbrFromCurrentBaseColor() {
        if (workspaceMode_ != WorkspaceMode::Normal || files_.empty() || currentIndex_ >= files_.size()) return;
        if (advancedPreviewActivationPending_ || modelRealtimeActivationPending_) return;
        const std::wstring path = CurrentSourcePath();
        if (path.empty()) return;
        // Raster navigation keeps PreviewCore off the first-frame path. An
        // explicit PBR command is the correct point to synchronize the host.
        advancedPreviewHost_.OnCurrentFileChanged(path, imageLoad_.CurrentGeneration());
        std::wstring error;
        if (!advancedPreviewHost_.EnsureSurface(ImageCanvasRect(), error)) {
            if (!error.empty()) ShowToast(error, fasticc::UiToastKind::WarningOrError);
            return;
        }
        const auto mode = qiewer::preview::AdvancedPreviewMode::PbrMaterial;
        if (!ArmOwnerCompletionTimer() ||
            !advancedPreviewHost_.RequestAdvanced(path, imageLoad_.CurrentGeneration(), mode, true)) {
            FailAdvancedPreviewActivation(mode, path, L"无法启动 PBR 预览");
            return;
        }
        BeginToolbarContentTransition();
        advancedPreviewActivationPending_ = true;
        advancedPreviewPendingMode_ = mode;
        imageLoad_.SetForegroundActive(true);
        BeginOverlayLease(fasticc::OverlayLeaseKind::ForegroundLoad, imageLoad_.CurrentGeneration(), L"正在从当前图片生成 PBR…");
        RevealToolbarForAdvancedPreview();
        InvalidateImageViewport();
    }

    bool HandlePbrUiCommand(UINT id, UINT notification) {
        if (id == kContextPbrUseCurrentAsBaseColor) { EnterPbrFromCurrentBaseColor(); return true; }
        if (id == kButtonPreviewPbrControls) {
            if (notification == BN_CLICKED) ShowPbrRootMenu();
            return true;
        }
        if (id >= kPbrMenuPreset && id <= kPbrMenuExport) { ShowPbrCategoryMenu(id); return true; }
        if (id == kPbrRegenerate) { advancedPreviewHost_.RequestPbrRegenerate(); return true; }
        if (id == kPbrResetGenerator) { CommitPbrGeneratorParams(qiewer::preview::pbr::DefaultParams()); return true; }
        if (id >= kPbrPresetDefault && id <= kPbrPresetSmooth) {
            const auto preset = static_cast<qiewer::preview::pbr::Preset>(id - kPbrPresetDefault);
            CommitPbrGeneratorParams(qiewer::preview::pbr::ParamsForPreset(preset)); return true;
        }
        switch (id) {
            case kPbrSeamlessToggle: MutatePbrGenerator([](auto& p){p.seamlessEnabled=!p.seamlessEnabled;}); return true;
            case kPbrSeamlessBlendDown: MutatePbrGenerator([](auto& p){p.seamlessBlendPercent=std::clamp(p.seamlessBlendPercent-5.0f,5.0f,40.0f);}); return true;
            case kPbrSeamlessBlendUp: MutatePbrGenerator([](auto& p){p.seamlessBlendPercent=std::clamp(p.seamlessBlendPercent+5.0f,5.0f,40.0f);}); return true;
            case kPbrDelightToggle: MutatePbrGenerator([](auto& p){p.delightEnabled=!p.delightEnabled;}); return true;
            case kPbrDelightRadiusDown: MutatePbrGenerator([](auto& p){p.delightRadius=std::max<std::uint32_t>(1u,p.delightRadius>10u?p.delightRadius-10u:1u);}); return true;
            case kPbrDelightRadiusUp: MutatePbrGenerator([](auto& p){p.delightRadius=std::min<std::uint32_t>(256u,p.delightRadius+10u);}); return true;
            case kPbrDelightShadowDown: MutatePbrGenerator([](auto& p){p.delightShadowStrength=std::clamp(p.delightShadowStrength-0.1f,0.0f,1.0f);}); return true;
            case kPbrDelightShadowUp: MutatePbrGenerator([](auto& p){p.delightShadowStrength=std::clamp(p.delightShadowStrength+0.1f,0.0f,1.0f);}); return true;
            case kPbrDelightHighlightDown: MutatePbrGenerator([](auto& p){p.delightHighlightStrength=std::clamp(p.delightHighlightStrength-0.1f,0.0f,1.0f);}); return true;
            case kPbrDelightHighlightUp: MutatePbrGenerator([](auto& p){p.delightHighlightStrength=std::clamp(p.delightHighlightStrength+0.1f,0.0f,1.0f);}); return true;
            case kPbrDelightSharpenDown: MutatePbrGenerator([](auto& p){p.delightSharpen=std::clamp(p.delightSharpen-0.1f,0.0f,2.0f);}); return true;
            case kPbrDelightSharpenUp: MutatePbrGenerator([](auto& p){p.delightSharpen=std::clamp(p.delightSharpen+0.1f,0.0f,2.0f);}); return true;
            case kPbrHeightContrastDown: MutatePbrGenerator([](auto& p){p.heightContrast=std::clamp(p.heightContrast-0.1f,0.1f,4.0f);}); return true;
            case kPbrHeightContrastUp: MutatePbrGenerator([](auto& p){p.heightContrast=std::clamp(p.heightContrast+0.1f,0.1f,4.0f);}); return true;
            case kPbrHeightBrightnessDown: MutatePbrGenerator([](auto& p){p.heightBrightness=std::clamp(p.heightBrightness-0.05f,-1.0f,1.0f);}); return true;
            case kPbrHeightBrightnessUp: MutatePbrGenerator([](auto& p){p.heightBrightness=std::clamp(p.heightBrightness+0.05f,-1.0f,1.0f);}); return true;
            case kPbrHeightInvert: MutatePbrGenerator([](auto& p){p.heightInvert=!p.heightInvert;}); return true;
            case kPbrNormalStrengthDown: MutatePbrGenerator([](auto& p){p.normalStrength=std::clamp(p.normalStrength-0.1f,0.0f,8.0f);}); return true;
            case kPbrNormalStrengthUp: MutatePbrGenerator([](auto& p){p.normalStrength=std::clamp(p.normalStrength+0.1f,0.0f,8.0f);}); return true;
            case kPbrNormalFilter: MutatePbrGenerator([](auto& p){p.normalFilter=p.normalFilter==qiewer::preview::pbr::NormalFilter::Sobel?qiewer::preview::pbr::NormalFilter::Simple:qiewer::preview::pbr::NormalFilter::Sobel;}); return true;
            case kPbrNormalSharpen: MutatePbrGenerator([](auto& p){p.normalSharpen=!p.normalSharpen;}); return true;
            case kPbrNormalInvertX: MutatePbrGenerator([](auto& p){p.invertNormalX=!p.invertNormalX;}); return true;
            case kPbrNormalInvertY: MutatePbrGenerator([](auto& p){p.invertNormalY=!p.invertNormalY;}); return true;
            case kPbrRoughnessBiasDown: MutatePbrGenerator([](auto& p){p.roughnessBias=std::clamp(p.roughnessBias-0.05f,-1.0f,1.0f);}); return true;
            case kPbrRoughnessBiasUp: MutatePbrGenerator([](auto& p){p.roughnessBias=std::clamp(p.roughnessBias+0.05f,-1.0f,1.0f);}); return true;
            case kPbrRoughnessDetailDown: MutatePbrGenerator([](auto& p){p.roughnessDetail=std::clamp(p.roughnessDetail-0.1f,0.0f,2.0f);}); return true;
            case kPbrRoughnessDetailUp: MutatePbrGenerator([](auto& p){p.roughnessDetail=std::clamp(p.roughnessDetail+0.1f,0.0f,2.0f);}); return true;
            case kPbrRoughnessInvert: MutatePbrGenerator([](auto& p){p.roughnessInvertLuma=!p.roughnessInvertLuma;}); return true;
            case kPbrMetallicInfer: MutatePbrGenerator([](auto& p){p.inferMetallic=!p.inferMetallic;}); return true;
            case kPbrMetallicThresholdDown: MutatePbrGenerator([](auto& p){p.metallicThreshold=std::clamp(p.metallicThreshold-0.05f,0.0f,1.0f);}); return true;
            case kPbrMetallicThresholdUp: MutatePbrGenerator([](auto& p){p.metallicThreshold=std::clamp(p.metallicThreshold+0.05f,0.0f,1.0f);}); return true;
            case kPbrMetallicTransitionDown: MutatePbrGenerator([](auto& p){p.metallicTransition=std::clamp(p.metallicTransition-0.02f,0.0f,1.0f);}); return true;
            case kPbrMetallicTransitionUp: MutatePbrGenerator([](auto& p){p.metallicTransition=std::clamp(p.metallicTransition+0.02f,0.0f,1.0f);}); return true;
            case kPbrAoRadiusDown: MutatePbrGenerator([](auto& p){p.aoRadius=p.aoRadius>1u?p.aoRadius-1u:1u;}); return true;
            case kPbrAoRadiusUp: MutatePbrGenerator([](auto& p){p.aoRadius=std::min<std::uint32_t>(64u,p.aoRadius+1u);}); return true;
            case kPbrAoStrengthDown: MutatePbrGenerator([](auto& p){p.aoStrength=std::clamp(p.aoStrength-0.1f,0.0f,4.0f);}); return true;
            case kPbrAoStrengthUp: MutatePbrGenerator([](auto& p){p.aoStrength=std::clamp(p.aoStrength+0.1f,0.0f,4.0f);}); return true;
            case kPbrAoPowerDown: MutatePbrGenerator([](auto& p){p.aoPower=std::clamp(p.aoPower-0.1f,0.1f,4.0f);}); return true;
            case kPbrAoPowerUp: MutatePbrGenerator([](auto& p){p.aoPower=std::clamp(p.aoPower+0.1f,0.1f,4.0f);}); return true;
            case kPbrViewPbr: MutatePbrPreview([](auto& s){s.viewMode=qiewer::preview::pbr::ViewMode::Pbr;}); return true;
            case kPbrViewDiffuse: MutatePbrPreview([](auto& s){s.viewMode=qiewer::preview::pbr::ViewMode::Diffuse;}); return true;
            case kPbrViewNormal: MutatePbrPreview([](auto& s){s.viewMode=qiewer::preview::pbr::ViewMode::Normal;}); return true;
            case kPbrViewRoughness: MutatePbrPreview([](auto& s){s.viewMode=qiewer::preview::pbr::ViewMode::Roughness;}); return true;
            case kPbrViewAo: MutatePbrPreview([](auto& s){s.viewMode=qiewer::preview::pbr::ViewMode::Ao;}); return true;
            case kPbrViewMetallic: MutatePbrPreview([](auto& s){s.viewMode=qiewer::preview::pbr::ViewMode::Metallic;}); return true;
            case kPbrViewHeight: MutatePbrPreview([](auto& s){s.viewMode=qiewer::preview::pbr::ViewMode::Height;}); return true;
            case kPbrUvDown: MutatePbrPreview([](auto& s){s.uvTiling=std::clamp(s.uvTiling-0.5f,0.1f,32.0f);}); return true;
            case kPbrUvUp: MutatePbrPreview([](auto& s){s.uvTiling=std::clamp(s.uvTiling+0.5f,0.1f,32.0f);}); return true;
            case kPbrDisplacementDown: MutatePbrPreview([](auto& s){s.displacementScale=std::clamp(s.displacementScale-0.01f,0.0f,0.5f);}); return true;
            case kPbrDisplacementUp: MutatePbrPreview([](auto& s){s.displacementScale=std::clamp(s.displacementScale+0.01f,0.0f,0.5f);}); return true;
            case kPbrScalarMetallicDown: MutatePbrPreview([](auto& s){s.scalarMetallic=std::clamp(s.scalarMetallic-0.05f,0.0f,1.0f);}); return true;
            case kPbrScalarMetallicUp: MutatePbrPreview([](auto& s){s.scalarMetallic=std::clamp(s.scalarMetallic+0.05f,0.0f,1.0f);}); return true;
            case kPbrPreviewResetState: advancedPreviewHost_.ApplyPbrPreviewState(qiewer::preview::pbr::DefaultPreviewState()); return true;
            case kPbrHdrRotationDown: MutatePbrPreview([](auto& s){s.hdrRotationDeg-=15.0f;}); return true;
            case kPbrHdrRotationUp: MutatePbrPreview([](auto& s){s.hdrRotationDeg+=15.0f;}); return true;
            case kPbrEnvironmentIntensityDown: MutatePbrPreview([](auto& s){s.environmentIntensity=std::clamp(s.environmentIntensity-0.1f,0.0f,8.0f);}); return true;
            case kPbrEnvironmentIntensityUp: MutatePbrPreview([](auto& s){s.environmentIntensity=std::clamp(s.environmentIntensity+0.1f,0.0f,8.0f);}); return true;
            case kPbrLightRotationDown: MutatePbrPreview([](auto& s){s.lightRotationDeg-=15.0f;}); return true;
            case kPbrLightRotationUp: MutatePbrPreview([](auto& s){s.lightRotationDeg+=15.0f;}); return true;
            case kPbrLightIntensityDown: MutatePbrPreview([](auto& s){s.lightIntensity=std::clamp(s.lightIntensity-0.1f,0.0f,8.0f);}); return true;
            case kPbrLightIntensityUp: MutatePbrPreview([](auto& s){s.lightIntensity=std::clamp(s.lightIntensity+0.1f,0.0f,8.0f);}); return true;
            case kPbrEnvironmentBackgroundToggle: MutatePbrPreview([](auto& s){s.showEnvironmentBackground=!s.showEnvironmentBackground;}); return true;
            case kPbrBackgroundDark: MutatePbrPreview([](auto& s){s.background=qiewer::preview::pbr::BackgroundMode::Dark;}); return true;
            case kPbrBackgroundLight: MutatePbrPreview([](auto& s){s.background=qiewer::preview::pbr::BackgroundMode::Light;}); return true;
            case kPbrBackgroundChecker: MutatePbrPreview([](auto& s){s.background=qiewer::preview::pbr::BackgroundMode::Checker;}); return true;
            case kPbrBackgroundCustom: ChoosePbrCustomBackground(); return true;
            case kPbrExportFormatPng: pbrExportFormat_=qiewer::preview::pbr::ExportFormat::Png; return true;
            case kPbrExportFormatJpeg: pbrExportFormat_=qiewer::preview::pbr::ExportFormat::Jpeg; return true;
            case kPbrExportFormatTga: pbrExportFormat_=qiewer::preview::pbr::ExportFormat::Tga; return true;
            case kPbrExportJpegQualityDown: pbrExportJpegQuality_=std::clamp(pbrExportJpegQuality_-5,10,100); return true;
            case kPbrExportJpegQualityUp: pbrExportJpegQuality_=std::clamp(pbrExportJpegQuality_+5,10,100); return true;
            case kPbrExportZip: BeginPbrZipExport(); return true;
            case kPbrExportDiffuse: BeginPbrSingleExport(qiewer::preview::pbr::Map::Diffuse,L"diffuse"); return true;
            case kPbrExportNormal: BeginPbrSingleExport(qiewer::preview::pbr::Map::Normal,L"normal"); return true;
            case kPbrExportRoughness: BeginPbrSingleExport(qiewer::preview::pbr::Map::Roughness,L"roughness"); return true;
            case kPbrExportAo: BeginPbrSingleExport(qiewer::preview::pbr::Map::Ao,L"ao"); return true;
            case kPbrExportMetallic: BeginPbrSingleExport(qiewer::preview::pbr::Map::Metallic,L"metallic"); return true;
            case kPbrExportHeight: BeginPbrSingleExport(qiewer::preview::pbr::Map::Height,L"height"); return true;
            default: return false;
        }
    }

    enum class BrowseContentKind : std::uint8_t { None, Image2D, PdfDocument, Model3D };

    BrowseContentKind BrowseContentKindForPath(const std::wstring& path) const {
        if (path.empty()) return BrowseContentKind::None;
        if (fasticc::IsPdfDocumentPath(path)) return BrowseContentKind::PdfDocument;
        if (IsOrdinary2DBrowsePath(path)) return BrowseContentKind::Image2D;
        const auto route = qiewer::integration::DecideBrowseRoute(path, false).route;
        if (route == qiewer::integration::BrowseRoute::ModelPlaceholder) {
            return BrowseContentKind::Model3D;
        }
        return BrowseContentKind::None;
    }

    bool IsStandaloneFileViewerPath(const std::wstring& path) const {
        const BrowseContentKind kind = BrowseContentKindForPath(path);
        return kind == BrowseContentKind::PdfDocument || kind == BrowseContentKind::Model3D;
    }

    bool CurrentFileUsesStandaloneViewer() const {
        if (pdfRuntime_.DocumentActive()) return true;
        return !files_.empty() && currentIndex_ < files_.size() &&
            IsStandaloneFileViewerPath(files_[currentIndex_]);
    }

    bool CurrentBrowseContentIsModel() const {
        return !files_.empty() && currentIndex_ < files_.size() &&
            BrowseContentKindForPath(files_[currentIndex_]) == BrowseContentKind::Model3D;
    }

    bool CurrentStaticPreview2D() const {
        return workspaceMode_ == WorkspaceMode::Normal && advancedPreviewHost_.Browse2DActive() &&
            !advancedPreviewHost_.AdvancedActive() && advancedPreviewHost_.SurfaceVisible() &&
            !displayedSourceIdentityPath_.empty() && currentIndex_ < files_.size() &&
            SamePath(displayedSourceIdentityPath_, files_[currentIndex_]);
    }

    bool CurrentHdrBrowse2D() const {
        return CurrentStaticPreview2D() && IsPreviewCoreHdrPath(files_[currentIndex_]);
    }

    bool PreviewSurfacePresentationActiveOrPending() const noexcept {
        return advancedPreviewHost_.InteractiveContentActive() ||
            advancedPreviewBrowsePending_ ||
            advancedPreviewActivationPending_ || modelRealtimeActivationPending_;
    }

    bool RequiresBlackPreviewBackdrop() const noexcept {
        // Passive Preview2D is the ordinary HDR/EXR/TGA/DDS browsing surface.
        // Its D3D child must not redefine the normal 2D canvas policy. Black is
        // reserved for an actual interactive 3D/environment presentation.
        return (advancedPreviewHost_.AdvancedActive() && !advancedPreviewHost_.Browse2DActive()) ||
            modelStaticPreviewActive_ || modelRealtimeActivationPending_ ||
            startupDirectModelEntryPending_;
    }

    void SyncAdvancedPreviewToolbarOcclusion() {
        if (!advancedPreviewHost_.SurfaceReady()) return;
        if (!PreviewSurfacePresentationActiveOrPending() &&
            !previewSurfaceRasterHandoffPending_) {
            advancedPreviewHost_.SetParentOverlayOcclusions({});
            return;
        }

        RECT client{};
        GetClientRect(hwnd_, &client);
        std::vector<fasticc::AdvancedPreviewHost::ParentOverlayOcclusion> occlusions;
        const auto appendOcclusion = [&](const D2D1_RECT_F& rect, int cornerRadiusPx) {
            if (rect.right <= rect.left || rect.bottom <= rect.top) return;
            RECT cut{
                static_cast<LONG>(std::floor(rect.left)),
                static_cast<LONG>(std::floor(rect.top)),
                static_cast<LONG>(std::ceil(rect.right)),
                static_cast<LONG>(std::ceil(rect.bottom))};
            RECT clipped{};
            if (IntersectRect(&clipped, &client, &cut) &&
                clipped.right > clipped.left && clipped.bottom > clipped.top) {
                occlusions.push_back(
                    fasticc::AdvancedPreviewHost::ParentOverlayOcclusion{cut, std::max(0, cornerRadiusPx)});
            }
        };

        if (!toolbarSuppressedForLiveWindowResize_ && startupControlsVisible_ &&
            !ToolbarUsesLayeredAnimationOverlay()) {
            appendOcclusion(ToolbarPanelRect(), Ui(static_cast<int>(kToolbarPanelRadius)));
        }

        if (CurrentStaticPreview2D()) {
            appendOcclusion(TemporaryGroupVisualArea(),
                Ui(temporaryGroupRuntime_.State().collapsed ? 8 : 16));
        }
        if (advancedPreviewHost_.Browse2DActive() && normalThumbnailBrowserState_.visible) {
            occlusions.push_back({client, 0});
        }
        if (CurrentHdrBrowse2D() && runningImagePanelWindows_.size() >= 2u) {
            appendOcclusion(BuildRunningImagePanelLayout().panel, Ui(16));
        }
        if ((advancedPreviewHost_.Browse2DActive() ||
             advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D) &&
            ModeGuidancePopupAvailable() &&
            (modeGuidancePopupOpen_ || modeGuidancePopupAnimating_)) {
            appendOcclusion(modeGuidancePopupRect_, Ui(8));
        }
        if (onboardingTipActive_ &&
            (advancedPreviewHost_.Browse2DActive() ||
             advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D)) {
            const float topInset = static_cast<float>(CustomTitleBarHeightPx());
            appendOcclusion(D2D1::RectF(
                0.0f, topInset,
                static_cast<float>(client.right), static_cast<float>(client.bottom)), 0);
        }

        const bool metadataEligible = workspaceMode_ == WorkspaceMode::Normal &&
            !IsCompareVisualMode() && !SequenceActive() && !IsChromaMode() &&
            !pdfRuntime_.DocumentActive() &&
            (currentImage_ || CurrentHdrBrowse2D() ||
             advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D ||
             (navigationProcessFeedbackActive_ && !lastMetadataHudText_.empty()));
        if (metadataEligible) {
            appendOcclusion(currentImageInfoHitRect_, Ui(6));
            appendOcclusion(currentImageFormatBadgeRect_, Ui(5));
            appendOcclusion(normalViewLockPillRect_, Ui(5));
        }
        advancedPreviewHost_.SetParentOverlayOcclusions(occlusions);
    }

    void RevealToolbarForAdvancedPreview(bool animate = false) {
        advancedPreviewToolbarHeldHidden_ = false;
        // The model can reveal its existing toolbar snapshot while the worker's
        // canvas stays visible. Other preview entry points keep immediate controls.
        startupToolbarPreferencePending_ = false;
        toolbarHoldHiddenAfterContentTypeChange_ = false;
        toolbarRevealBlockedUntilZoneExit_ = false;
        toolbarRevealWaitsForMovement_ = false;
        toolbarCursorWasInRevealZone_ = false;
        CancelToolbarAutoHideIdleTimer();
        if (toolbarContentTransitionPhase_ == ToolbarContentTransitionPhase::None) {
            if (animate) SetToolbarAutoHideTarget(false);
            else SetToolbarAutoHideStateImmediate(false, false);
        }
        UpdateToolbarState();
        InvalidateToolbarPanel();
        SyncAdvancedPreviewToolbarOcclusion();
    }

    void PrepareToolbarForBrowseContent(const std::wstring& path) {
        const BrowseContentKind nextKind = BrowseContentKindForPath(path);
        if (browseContentKindInitialized_ && nextKind != BrowseContentKind::None &&
            activeBrowseContentKind_ != BrowseContentKind::None && nextKind != activeBrowseContentKind_) {
            const bool toolbarWasVisible = ToolbarVisuallyRevealed();
            const bool toolbarContentTransition = toolbarWasVisible &&
                BeginToolbarContentTransition();
            if (toolbarWasVisible && !toolbarContentTransition) {
                SetToolbarAutoHideStateImmediate(true, false);
                toolbarHoldHiddenAfterContentTypeChange_ = true;
            } else if (toolbarContentTransition) {
                toolbarHoldHiddenAfterContentTypeChange_ = false;
            }
            LayoutToolbarButtons();
            InvalidateToolbarPanel();
        }
        if (nextKind != BrowseContentKind::None) {
            activeBrowseContentKind_ = nextKind;
            browseContentKindInitialized_ = true;
        }
    }

    bool ModelViewRollViewportActive() const {
        if (advancedPreviewHost_.AdvancedActive()) return true;
        return workspaceMode_ == WorkspaceMode::Normal && CurrentBrowseContentIsModel();
    }

    void ResetModelViewRollHold() noexcept {
        modelViewRollKeyDown_ = false;
        modelRollActiveKey_ = 0;
        modelViewRollHasLastPoint_ = false;
    }

    void BeginModelViewRollHold(WPARAM key = 'R') {
        if (navigationKeyAutoRepeat_ && modelViewRollKeyDown_) return;
        modelViewRollKeyDown_ = true;
        modelRollActiveKey_ = key;
        modelViewRollHasLastPoint_ = false;
    }

    void ResetModelViewRoll() {
        ResetModelViewRollHold();
        pendingModelRollDelta_ = 0.0f;
        if (CaptureControlledInputAction(L"ModelViewResetRoll")) return;
        if (advancedPreviewHost_.AdvancedActive()) {
            FlushPendingModelOrbit();
            advancedPreviewHost_.ResetRoll();
            InvalidateImageViewport();
        }
    }

    bool HandleModelViewRollMouseMove(int x, int y) {
        if (!modelViewRollKeyDown_) return false;
        if (!ModelViewRollViewportActive() ||
            fasticc::IsPointerInteractionActive(pointerInteractionOwner_)) {
            ResetModelViewRollHold();
            return false;
        }
        if (!modelViewRollHasLastPoint_) {
            modelViewRollLastPoint_ = POINT{x, y};
            modelViewRollHasLastPoint_ = true;
            return true;
        }
        const POINT prev = modelViewRollLastPoint_;
        modelViewRollLastPoint_ = POINT{x, y};
        const float dx = static_cast<float>(x - prev.x);
        const float dy = static_cast<float>(y - prev.y);
        if (dx == 0.0f && dy == 0.0f) return true;
        const RECT canvas = ImageCanvasRect();
        const float centerX = (static_cast<float>(canvas.left) + static_cast<float>(canvas.right)) * 0.5f;
        const float centerY = (static_cast<float>(canvas.top) + static_cast<float>(canvas.bottom)) * 0.5f;
        const float vx0 = static_cast<float>(prev.x) - centerX;
        const float vy0 = static_cast<float>(prev.y) - centerY;
        const float vx1 = static_cast<float>(x) - centerX;
        const float vy1 = static_cast<float>(y) - centerY;
        const float r0 = std::hypot(vx0, vy0);
        const float r1 = std::hypot(vx1, vy1);
        float delta = 0.0f;
        if (r0 >= 24.0f && r1 >= 24.0f) {
            constexpr float kTwoPi = 6.28318530717958647692f;
            const float angleDelta = std::remainder(std::atan2(vy1, vx1) - std::atan2(vy0, vx0), kTwoPi);
            delta = angleDelta / 0.008f;
        } else {
            delta = dx;
        }
        if (std::abs(delta) < 1.0e-4f) return true;
        if (CaptureControlledInputAction(L"ModelViewRoll")) return true;
        if (!advancedPreviewHost_.AdvancedActive() && CurrentBrowseContentIsModel()) {
            pendingModelRollDelta_ += delta;
            ActivateModelRealtimeFromInteraction();
        } else if (advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D) {
            const bool alreadyQueued = PendingModelOrbitReady();
            pendingModelRollDelta_ += delta;
            if (!alreadyQueued && PendingModelOrbitReady()) RefreshUiFeedbackTicker();
        } else if (advancedPreviewHost_.AdvancedActive()) {
            advancedPreviewHost_.Roll(delta);
        }
        return true;
    }

    bool PendingModelOrbitReady() const {
        return (pendingModelOrbitDx_ != 0.0f || pendingModelOrbitDy_ != 0.0f ||
                pendingModelRollDelta_ != 0.0f) &&
            advancedPreviewHost_.AdvancedActive() &&
            advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D;
    }

    void FlushPendingModelOrbit() {
        if (!PendingModelOrbitReady()) return;
        if (pendingModelOrbitDx_ != 0.0f || pendingModelOrbitDy_ != 0.0f) {
            if (advancedPreviewHost_.SubmitModelOrbit(pendingModelOrbitDx_, pendingModelOrbitDy_)) {
                pendingModelOrbitDx_ = pendingModelOrbitDy_ = 0.0f;
            }
            return;
        }
        if (pendingModelRollDelta_ != 0.0f &&
            advancedPreviewHost_.SubmitModelRoll(pendingModelRollDelta_)) {
            pendingModelRollDelta_ = 0.0f;
        }
    }

    void ServiceModelOrbitFrame() {
        advancedPreviewHost_.PollModelOrbitFrame();
        FlushPendingModelOrbit();
    }

    void FinalizeModelRealtimeActivation() {
        modelRealtimeActivationPending_ = false;
        modelRealtimeRequestIssued_ = false;
        modelStaticPreviewActive_ = false;
        CancelDelayedLoadOverlay();
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
        ArmDeferredFolderScanCommitFallback();
        LayoutToolbarButtons();
        UpdateToolbarState();
        advancedPreviewHost_.Resize(ImageCanvasRect(), true);
        if (pendingModelWheelDelta_ != 0.0f) {
            advancedPreviewHost_.Zoom(pendingModelWheelDelta_);
            pendingModelWheelDelta_ = 0.0f;
        }
        if (pendingModelFocalDelta_ != 0.0f) {
            advancedPreviewHost_.AdjustFocalLength(pendingModelFocalDelta_);
            pendingModelFocalDelta_ = 0.0f;
        }
        if (pendingModelPanDx_ != 0.0f || pendingModelPanDy_ != 0.0f) {
            advancedPreviewHost_.Pan(pendingModelPanDx_, pendingModelPanDy_);
            pendingModelPanDx_ = pendingModelPanDy_ = 0.0f;
        }
        FlushPendingModelOrbit();
        if (pendingModelRollDelta_ != 0.0f) {
            advancedPreviewHost_.Roll(pendingModelRollDelta_);
            pendingModelRollDelta_ = 0.0f;
        }
        if (pendingModelLightOrbitDx_ != 0.0f || pendingModelLightOrbitDy_ != 0.0f) {
            advancedPreviewHost_.OrbitLight(pendingModelLightOrbitDx_, pendingModelLightOrbitDy_);
            pendingModelLightOrbitDx_ = pendingModelLightOrbitDy_ = 0.0f;
        }
        if (pendingModelPreviewCommand_) {
            const auto command = *pendingModelPreviewCommand_;
            pendingModelPreviewCommand_.reset();
            ExecuteAdvancedPreviewCommand(command);
        }
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    bool ActivateModelRealtimeFromInteraction(
        std::optional<qiewer::preview::PreviewCommand> command = std::nullopt,
        float wheelDelta = 0.0f, bool revealToolbar = true, bool focalLength = false) {
        if (workspaceMode_ != WorkspaceMode::Normal || !CurrentBrowseContentIsModel()) return false;
        if (revealToolbar) RevealToolbarForAdvancedPreview(true);
        if (focalLength) pendingModelFocalDelta_ += wheelDelta;
        else pendingModelWheelDelta_ += wheelDelta;
        if (command) pendingModelPreviewCommand_ = command;
        if (advancedPreviewHost_.AdvancedActive()) {
            if (pendingModelWheelDelta_ != 0.0f) {
                advancedPreviewHost_.Zoom(pendingModelWheelDelta_);
                pendingModelWheelDelta_ = 0.0f;
            }
            if (pendingModelFocalDelta_ != 0.0f) {
                advancedPreviewHost_.AdjustFocalLength(pendingModelFocalDelta_);
                pendingModelFocalDelta_ = 0.0f;
            }
            if (pendingModelPreviewCommand_) {
                const auto pending = *pendingModelPreviewCommand_;
                pendingModelPreviewCommand_.reset();
                ExecuteAdvancedPreviewCommand(pending);
            }
            return true;
        }
        const std::wstring path = CurrentSourcePath();
        const std::uint64_t generation = imageLoad_.CurrentGeneration();
        if (path.empty()) return false;
        const auto mode = qiewer::preview::AdvancedPreviewMode::Model3D;
        const RECT targetViewport = ImageCanvasRect();
        const bool overlapWorkerLaunch = !advancedPreviewHost_.SurfaceReady() &&
            advancedPreviewHost_.ModelWorkerAvailable();
        if (overlapWorkerLaunch && !modelRealtimeRequestIssued_) {
            // Overlap QiewerModelWorker spawn/D3D11 init/model parse with the
            // host D3D11CreateDeviceAndSwapChain call inside EnsureSurface().
            advancedPreviewHost_.SetInitialViewportSize(targetViewport);
            if (!ArmOwnerCompletionTimer() ||
                !advancedPreviewHost_.RequestAdvanced(
                    path, generation, mode, false, qiewer::preview::PreviewShape::Sphere, false, true)) {
                FailAdvancedPreviewActivation(mode, path, L"无法启动实时 3D");
                return false;
            }
            modelRealtimeRequestIssued_ = true;
        }
        std::wstring error;
        if (!advancedPreviewHost_.EnsureSurface(targetViewport, error)) {
            if (overlapWorkerLaunch && modelRealtimeRequestIssued_) {
                modelRealtimeRequestIssued_ = false;
                advancedPreviewHost_.LeaveAdvanced();
            }
            FailAdvancedPreviewActivation(mode, path, error.empty() ? L"无法启动实时 3D" : error);
            return false;
        }
        if (!modelRealtimeRequestIssued_) {
            // The first realtime interaction realizes a matching CPU stage or
            // loads the model directly if staging has not completed.
            if (!ArmOwnerCompletionTimer() || !advancedPreviewHost_.RequestAdvanced(path, generation, mode)) {
                FailAdvancedPreviewActivation(mode, path, L"无法启动实时 3D");
                return false;
            }
            modelRealtimeRequestIssued_ = true;
        }
        modelRealtimeActivationPending_ = true;
        ArmDelayedLoadOverlay(generation, L"正在进入实时 3D…", 280u);
        UpdateToolbarState();
        SyncAdvancedPreviewToolbarOcclusion();
        if (advancedPreviewHost_.AdvancedActive() && hwnd_) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else {
            InvalidateImageViewport();
        }
        return true;
    }

    void StageCurrentModelRealtime() {
        if (!CurrentBrowseContentIsModel() || files_.empty() || currentIndex_ >= files_.size()) return;
        const std::wstring path = files_[currentIndex_];
        const std::uint64_t generation = imageLoad_.CurrentGeneration();
        // CPU-only stage: parse the current model in the background, but do not
        // create the D3D child or upload geometry/textures just because the user
        // browsed onto the file. The first realtime interaction realizes it.
        advancedPreviewHost_.RequestAdvanced(
            path, generation, qiewer::preview::AdvancedPreviewMode::Model3D,
            false, qiewer::preview::PreviewShape::Sphere, true);
    }

    void DispatchDeferredAdvancedPreviewBrowse() {
        if (workspaceMode_ == WorkspaceMode::Compare ||
            advancedPreviewHost_.InteractiveContentActive() || advancedPreviewActivationPending_ ||
            advancedPreviewBrowsePending_ ||
            files_.empty() || currentIndex_ >= files_.size()) return;
        const std::wstring path = files_[currentIndex_];
        const std::uint64_t generation = imageLoad_.CurrentGeneration();
        const auto decision = qiewer::integration::DecideBrowseRoute(path, false);
        if (decision.route != qiewer::integration::BrowseRoute::DeferredPreview2D) return;
        std::wstring error;
        if (!advancedPreviewHost_.EnsureSurface(ImageCanvasRect(), error)) {
            imageLoad_.SetForegroundActive(false);
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
            if (!error.empty()) SetErrorTitle(error);
            UpdateToolbarState();
            InvalidateImageViewport();
            return;
        }

        // Normal browsing is always flat 2D, including HDR/PIC. Hdr360 is an
        // explicit user action owned by EnterAdvancedPreview()/the preview toolbar.
        // This keeps the host contract and main-view policy aligned and guarantees
        // a usable 2D fallback when spherical initialization is unavailable.
        const auto failAdmission = [&] {
            advancedPreviewBrowsePending_ = false;
            imageLoad_.SetForegroundActive(false);
            CancelDelayedLoadOverlay();
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
            advancedPreviewHost_.HideSurface();
            SetErrorTitle(L"无法启动二维预览加载");
            FinalizeNormalThumbnailBrowserCloseIfReady(false);
            UpdateToolbarState();
            SyncAdvancedPreviewToolbarOcclusion();
            InvalidateImageViewport();
        };
        if (!ArmOwnerCompletionTimer()) {
            failAdmission();
            return;
        }
        imageLoad_.SetForegroundActive(true);
        advancedPreviewBrowsePending_ = true;
        if (navigationHeldKey_ == 0) BeginOverlayLease(fasticc::OverlayLeaseKind::ForegroundLoad, imageLoad_.CurrentGeneration(), L"正在加载二维预览…");
        UpdateTitle();
        UpdateToolbarState();
        SyncAdvancedPreviewToolbarOcclusion();
        if (advancedPreviewHost_.AdvancedActive() && hwnd_) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else {
            InvalidateImageViewport();
        }
        const RECT browseViewport = ImageCanvasRect();
        const std::uint32_t browseViewportWidth = static_cast<std::uint32_t>(
            std::max<LONG>(1, browseViewport.right - browseViewport.left));
        const std::uint32_t browseViewportHeight = static_cast<std::uint32_t>(
            std::max<LONG>(1, browseViewport.bottom - browseViewport.top));
        if (HasExtension(path, {L".exr"}) &&
            advancedPreviewHost_.Browse2DStageInFlight(path)) {
            if (BrowseDiagEnabled()) {
                fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                    L"event=preview2d_req qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                    L" serial=" + std::to_wstring(navigationActiveSerial_) +
                    L" gen=" + std::to_wstring(generation) +
                    L" stageHandoff=1 path=" + path);
            }
            fasticc::AppendDiagnosticLog(
                L"DEFERRED_2D_PREFETCH",
                L"event=handoff-wait generation=" + std::to_wstring(generation) +
                L" path=" + path);
            return;
        }
        if (BrowseDiagEnabled()) {
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=preview2d_req qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(generation) +
                L" stageHandoff=0 path=" + path);
        }
        if (!advancedPreviewHost_.RequestBrowse2D(
                path, generation, {}, browseViewportWidth, browseViewportHeight)) {
            failAdmission();
        }
    }

    struct PdfGalleryItemLayout {
        std::uint32_t pageIndex = 0u;
        D2D1_RECT_F cell{};
        D2D1_RECT_F preview{};
    };

    struct PdfGalleryMetrics {
        float left = 0.0f;
        float right = 0.0f;
        float top = 0.0f;
        float bottom = 0.0f;
        float cellWidth = 0.0f;
        float cellHeight = 0.0f;
        float gap = 0.0f;
        int columns = 1;
        int visibleRows = 1;
    };

    PdfGalleryMetrics CurrentPdfGalleryMetrics() const {
        const RECT viewport = ImageViewportRect();
        PdfGalleryMetrics m{};
        m.left = static_cast<float>(viewport.left) + UiF(10.0f);
        m.right = static_cast<float>(viewport.right) - UiF(10.0f);
        const float viewportTop = static_cast<float>(viewport.top);
        const float viewportBottom = static_cast<float>(std::max(viewport.top + 1, viewport.bottom));
        const float desiredTop = std::max(viewportTop + UiF(68.0f), UiF(68.0f));
        m.top = std::clamp(desiredTop, viewportTop, std::max(viewportTop, viewportBottom - UiF(76.0f)));
        m.bottom = std::max(m.top + 1.0f, viewportBottom - UiF(70.0f));
        m.gap = UiF(12.0f);
        const float availableWidth = std::max(1.0f, m.right - m.left);
        const float availableHeight = std::max(1.0f, m.bottom - m.top);
        // Cards shrink with the actual remaining pixels instead of forcing a DIP
        // minimum that can be larger than the viewport at 150/200% DPI.
        m.cellHeight = std::max(1.0f, std::min(UiF(198.0f), std::max(1.0f, availableHeight - 2.0f)));
        m.cellWidth = std::max(1.0f, std::min(UiF(158.0f), std::max(1.0f, m.cellHeight * 0.80f)));
        m.columns = std::clamp(static_cast<int>((availableWidth + m.gap) / (m.cellWidth + m.gap)), 1, 10);
        m.visibleRows = std::max(1, static_cast<int>(std::floor((availableHeight + m.gap) / (m.cellHeight + m.gap))));
        return m;
    }

    void ClampPdfGalleryScrollRowToCurrentMetrics() {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.Document().pages.empty()) {
            pdfRuntime_.SetGalleryScrollRow(0);
            return;
        }
        const auto metrics = CurrentPdfGalleryMetrics();
        const int totalRows = static_cast<int>((pdfRuntime_.Document().pages.size() +
            static_cast<std::size_t>(std::max(1, metrics.columns)) - 1u) /
            static_cast<std::size_t>(std::max(1, metrics.columns)));
        const int maxFirstRow = std::max(0, totalRows - std::max(1, metrics.visibleRows));
        pdfRuntime_.SetGalleryScrollRow(std::clamp(pdfRuntime_.GalleryScrollRow(), 0, maxFirstRow));
    }

    std::vector<PdfGalleryItemLayout> PdfGalleryLayout(bool visibleOnly = true) const {
        std::vector<PdfGalleryItemLayout> items;
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.Document().pages.empty()) return items;
        const auto m = CurrentPdfGalleryMetrics();
        const float availableWidth = std::max(UiF(70.0f), m.right - m.left);
        const float gridWidth = m.columns * m.cellWidth + (m.columns - 1) * m.gap;
        const float gridLeft = m.left + std::max(0.0f, (availableWidth - gridWidth) * 0.5f);
        const int totalRows = static_cast<int>((pdfRuntime_.Document().pages.size() + static_cast<std::size_t>(m.columns) - 1u) /
            static_cast<std::size_t>(m.columns));
        // Re-clamp against the *current* visible-row count. DPI/window changes can
        // increase visibleRows while pdfRuntime_.GalleryScrollRow() still reflects the old
        // geometry; clamping only to totalRows-1 leaves a mostly empty last screen
        // and makes hit-testing/scrolling appear offset after resize.
        const int maxFirstRow = std::max(0, totalRows - m.visibleRows);
        const int firstRow = visibleOnly ? std::clamp(pdfRuntime_.GalleryScrollRow(), 0, maxFirstRow) : 0;
        const int rowsToBuild = visibleOnly ? m.visibleRows : totalRows;
        const int lastRow = visibleOnly ? std::min(totalRows, firstRow + rowsToBuild) : totalRows;
        items.reserve(static_cast<std::size_t>(std::max(0, lastRow - firstRow) * m.columns));
        for (int row = firstRow; row < lastRow; ++row) {
            const float y = m.top + static_cast<float>(row - firstRow) * (m.cellHeight + m.gap);
            for (int col = 0; col < m.columns; ++col) {
                const std::size_t index = static_cast<std::size_t>(row) * m.columns + col;
                if (index >= pdfRuntime_.Document().pages.size()) break;
                const float x = gridLeft + col * (m.cellWidth + m.gap);
                const D2D1_RECT_F cell = D2D1::RectF(x, y, x + m.cellWidth, y + m.cellHeight);
                float aspect = 0.7071f; // neutral A-series fallback until metadata/thumbnail arrives
                const auto& page = pdfRuntime_.Document().pages[index];
                if (page.Valid()) {
                    aspect = page.widthDip / page.heightDip;
                } else {
                    const auto thumb = pdfRuntime_.ThumbnailImages().find(static_cast<std::uint32_t>(index));
                    if (thumb != pdfRuntime_.ThumbnailImages().end() && thumb->second && thumb->second->height > 0u)
                        aspect = static_cast<float>(thumb->second->width) / static_cast<float>(thumb->second->height);
                    else if (pdfRuntime_.PageIndex() < pdfRuntime_.Document().pages.size() && pdfRuntime_.Document().pages[pdfRuntime_.PageIndex()].Valid())
                        aspect = pdfRuntime_.Document().pages[pdfRuntime_.PageIndex()].widthDip / pdfRuntime_.Document().pages[pdfRuntime_.PageIndex()].heightDip;
                }
                aspect = std::clamp(aspect, 0.18f, 5.0f);
                const float horizontalInset = std::min(UiF(12.0f), std::max(0.0f, m.cellWidth * 0.15f));
                const float labelReserve = std::min(UiF(27.0f), std::max(0.0f, m.cellHeight * 0.25f));
                const float maxW = std::max(1.0f, m.cellWidth - horizontalInset);
                const float maxH = std::max(1.0f, m.cellHeight - labelReserve - std::min(UiF(4.0f), m.cellHeight * 0.10f));
                float w = maxW, h = w / aspect;
                if (h > maxH) { h = maxH; w = h * aspect; }
                const float px = (cell.left + cell.right - w) * 0.5f;
                const float py = cell.top + UiF(3.0f) + (maxH - h) * 0.5f;
                items.push_back(PdfGalleryItemLayout{static_cast<std::uint32_t>(index), cell,
                    D2D1::RectF(px, py, px + w, py + h)});
            }
        }
        return items;
    }

    void ClearPdfThumbnailCache() {
        for (ID2D1Bitmap* thumbnailBitmap : pdfRuntime_.TakeThumbnailBitmaps()) SafeRelease(thumbnailBitmap);
        pdfRuntime_.ClearThumbnailImages();
        pdfRuntime_.SetThumbnailBatchBusy(false);
    }

    void PrunePdfThumbnailCache(const std::vector<std::uint32_t>& keepPages) {
        if (pdfRuntime_.ThumbnailImages().size() <= 48u && pdfRuntime_.ThumbnailBitmaps().size() <= 48u) return;
        std::unordered_set<std::uint32_t> keep;
        keep.reserve(keepPages.size() * 3u + 8u);
        for (const auto page : keepPages) {
            keep.insert(page);
            for (std::uint32_t delta = 1u; delta <= 8u; ++delta) {
                if (page >= delta) keep.insert(page - delta);
                if (page + delta < pdfRuntime_.Document().PageCount()) keep.insert(page + delta);
            }
        }
        for (ID2D1Bitmap* thumbnailBitmap : pdfRuntime_.TakeThumbnailBitmapsNotIn(keep)) SafeRelease(thumbnailBitmap);
        pdfRuntime_.PruneThumbnailImages(keep);
    }

    ID2D1Bitmap* PdfThumbnailBitmap(std::uint32_t pageIndex) const {
        const auto cached = pdfRuntime_.ThumbnailBitmaps().find(pageIndex);
        return cached != pdfRuntime_.ThumbnailBitmaps().end() ? cached->second : nullptr;
    }

    void QueuePdfThumbnailGpuPromotion(std::uint32_t pageIndex) {
        if (pdfRuntime_.ThumbnailBitmaps().find(pageIndex) != pdfRuntime_.ThumbnailBitmaps().end()) return;
        if (pdfRuntime_.ThumbnailImages().find(pageIndex) == pdfRuntime_.ThumbnailImages().end()) return;
        if (std::find(pdfRuntime_.ThumbnailGpuPromotionQueue().begin(), pdfRuntime_.ThumbnailGpuPromotionQueue().end(), pageIndex) ==
            pdfRuntime_.ThumbnailGpuPromotionQueue().end()) {
            pdfRuntime_.QueueThumbnailGpuPromotion(pageIndex);
        }
    }

    void PromotePdfThumbnailBitmaps(std::size_t budget = 4u) {
        if (!renderTarget_ || budget == 0u) return;
        while (budget-- > 0u && !pdfRuntime_.ThumbnailGpuPromotionQueue().empty()) {
            const std::uint32_t pageIndex = pdfRuntime_.ThumbnailGpuPromotionQueue().front();
            pdfRuntime_.PopThumbnailGpuPromotion();
            if (pdfRuntime_.ThumbnailBitmaps().find(pageIndex) != pdfRuntime_.ThumbnailBitmaps().end()) continue;
            const auto image = pdfRuntime_.ThumbnailImages().find(pageIndex);
            if (image == pdfRuntime_.ThumbnailImages().end() || !image->second) continue;
            ID2D1Bitmap* bitmap = nullptr;
            if (SUCCEEDED(CreateBitmapForImage(*image->second, &bitmap)) && bitmap) {
                pdfRuntime_.StoreThumbnailBitmap(pageIndex, bitmap);
            } else {
                SafeRelease(bitmap);
            }
        }
    }

    float PdfSelectionTransitionProgress() const noexcept {
        if (!pdfSelectionTransitionActive_) return pdfRuntime_.PageSelectionActive() ? 1.0f : 0.0f;
        const float eased = fasticc::UiMotionRuntime::Progress(
            pdfSelectionTransitionStartedAt_, kThumbnailBrowserTransitionDurationMs);
        return pdfSelectionTransitionClosing_ ? 1.0f - eased : eased;
    }

    void AdvancePdfSelectionTransition() {
        if (!pdfSelectionTransitionActive_) return;
        const ULONGLONG elapsed = UiMotionNowMs() - pdfSelectionTransitionStartedAt_;
        if (elapsed >= kThumbnailBrowserTransitionDurationMs) {
            const bool closing = pdfSelectionTransitionClosing_;
            pdfSelectionTransitionActive_ = false;
            pdfSelectionTransitionClosing_ = false;
            if (closing) {
                ResetPdfPageSelectionDrag();
                pdfRuntime_.SetPageSelectionActive(false);
                pdfRuntime_.ClearSelectionAnchor();
                pdfRuntime_.SetGalleryScrollRow(0);
                pdfRuntime_.SetGalleryPrefetchPending(false);
                pdfRuntime_.ClearThumbnailGpuPromotionQueue();
                // The gallery cache is intentionally released once the array closes;
                // document browsing itself needs only the current page proxy.
                ClearPdfThumbnailCache();
            }
            LayoutToolbarButtons();
            UpdateToolbarState();
        }
        InvalidateImageViewport();
    }

    fasticc::UiAsyncTicket BeginPdfAsyncOperation(
        fasticc::PdfAsyncKind kind,
        const std::wstring& path,
        std::uint64_t operationGeneration) {
        return pdfRuntime_.Async().Begin(kind,
            ToLower(std::filesystem::path(path).lexically_normal().wstring()) + L":" +
            std::to_wstring(static_cast<unsigned>(kind)) + L":" +
            std::to_wstring(operationGeneration));
    }

    void CancelPdfAsyncOperations() {
        ClearPdfRegionTile(true);
        pdfRuntime_.Async().CancelAll();
    }

    bool PublishPdfOwnerResult(std::unique_ptr<PdfAsyncResult> result,
        bool progressOnly = false,
        const std::function<bool(std::uintptr_t)>& postOverride = {}) {
        if (!result || shuttingDown_.load(std::memory_order_acquire)) return false;
        result->progressOnly = progressOnly;
        const auto kind = result->kind;
        const auto operationGeneration = result->operationGeneration;
        const auto publication = pdfExportMailbox_.PublishRetained(std::move(result),
            [this, progressOnly, &postOverride](std::uintptr_t id) {
                if (postOverride) return postOverride(id);
                return hwnd_ && IsWindow(hwnd_) && PostMessageW(
                    hwnd_, kMessagePdfReady, progressOnly ? 3u : 2u,
                    static_cast<LPARAM>(id)) != FALSE;
            });
        if (publication.id == 0u && !progressOnly && result &&
            pdfRuntime_.Async().CanCommit(kind, result->ticket)) {
            // A false PostMessage return still retains the payload and does not
            // need a scalar completion. Preserve the full payload in an
            // allocation-free owner slot if mailbox admission itself fails.
            if (kind == fasticc::PdfAsyncKind::ThumbnailBatch) {
                RetainPdfMailboxAdmissionFallback(std::move(result));
            } else if (kind == fasticc::PdfAsyncKind::TextSearch) {
                RetainPdfMailboxAdmissionFallback(std::move(result));
            } else if (kind == fasticc::PdfAsyncKind::PhotoshopSend) {
                pdfPhotoshopTerminalFailure_.store(operationGeneration, std::memory_order_release);
            } else if (kind == fasticc::PdfAsyncKind::ExportPages) {
                pdfExportTerminalFailure_.store(operationGeneration, std::memory_order_release);
            }
            return false;
        }
        return true;
    }

    void RetainPdfMailboxAdmissionFallback(std::unique_ptr<PdfAsyncResult> result) {
        if (!result || (result->kind != fasticc::PdfAsyncKind::ThumbnailBatch &&
                result->kind != fasticc::PdfAsyncKind::TextSearch)) return;
        auto& slot = result->kind == fasticc::PdfAsyncKind::ThumbnailBatch
            ? pdfGalleryMailboxAdmissionFallback_ : pdfTextMailboxAdmissionFallback_;
        std::unique_ptr<PdfAsyncResult> retired;
        {
            std::lock_guard<std::mutex> lock(pdfMailboxAdmissionFallbackMutex_);
            // Per-operation generation may be shared by several gallery batches.
            // The gate ticket is unique for each request and carries the path.
            if (!slot || slot->ticket.generation < result->ticket.generation) {
                retired = std::move(slot);
                slot = std::move(result);
            }
        }
    }

    std::array<std::unique_ptr<PdfAsyncResult>, 2> TakePdfMailboxAdmissionFallbacks() {
        std::array<std::unique_ptr<PdfAsyncResult>, 2> results{};
        std::lock_guard<std::mutex> lock(pdfMailboxAdmissionFallbackMutex_);
        results[0] = std::move(pdfGalleryMailboxAdmissionFallback_);
        results[1] = std::move(pdfTextMailboxAdmissionFallback_);
        return results;
    }

    bool PdfMailboxAdmissionFallbackPending() const {
        std::lock_guard<std::mutex> lock(pdfMailboxAdmissionFallbackMutex_);
        return pdfGalleryMailboxAdmissionFallback_ || pdfTextMailboxAdmissionFallback_;
    }

    // Keep the owning cancellation adapter at the production caller seam.
    // Thumbnail/OCR workers pass value-owned tokens here; the facade remains
    // responsible only for executing the request and never owns UI state.
    bool RenderPdfThumbnailBatchForCaller(
        const std::shared_ptr<fasticc::PdfDocumentSession>& session,
        const std::vector<std::uint32_t>& pages, std::uint32_t maximumEdge,
        std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>>& thumbnails,
        std::vector<std::pair<std::uint32_t, fasticc::PdfPageDescriptor>>* descriptors,
        std::wstring& error, std::shared_ptr<std::atomic<bool>> cancel) {
        if (!session) {
            error = L"PDF 文档会话不可用";
            return false;
        }
        return session->RenderPreviewBatch(
            pages, maximumEdge, thumbnails, descriptors, error,
            fasticc::PdfCancellationProbe([cancel = std::move(cancel)]() {
                return cancel && cancel->load(std::memory_order_relaxed);
            }));
    }

    bool RenderPdfOcrPreviewForCaller(
        const std::shared_ptr<fasticc::PdfDocumentSession>& session,
        std::uint32_t pageIndex, std::uint32_t maximumEdge,
        std::shared_ptr<DecodedImage>& output, std::wstring& error,
        std::function<bool()> cancelled) {
        if (!session) {
            error = L"PDF 文档会话不可用";
            return false;
        }
        return session->RenderPreview(
            pageIndex, maximumEdge, output, error,
            fasticc::PdfCancellationProbe([cancelled = std::move(cancelled)]() {
                return cancelled && cancelled();
            }));
    }

    void QueuePdfThumbnailBatch(const std::vector<std::uint32_t>& requestedPages,
                                std::uint32_t maximumEdge = 224u,
                                const std::function<bool(std::uintptr_t)>& postOverride = {}) {
        if (!pdfRuntime_.PageSelectionActive() || pdfRuntime_.ThumbnailBatchBusy() || requestedPages.empty() ||
            !pdfRuntime_.Session() || shuttingDown_.load()) return;
        std::vector<std::uint32_t> pages;
        pages.reserve(requestedPages.size());
        for (const auto page : requestedPages) {
            if (page >= pdfRuntime_.Document().PageCount()) continue;
            if (pdfRuntime_.ThumbnailImages().find(page) != pdfRuntime_.ThumbnailImages().end()) continue;
            if (std::find(pages.begin(), pages.end(), page) == pages.end()) pages.push_back(page);
        }
        if (pages.empty()) return;
        if (pages.size() > 18u) pages.resize(18u);
        if (!ArmOwnerCompletionTimer()) return;
        pdfRuntime_.SetThumbnailBatchBusy(true);
        const std::uint64_t generation = pdfRuntime_.Generation();
        const std::uint64_t operationGeneration = pdfRuntime_.GalleryGeneration();
        const std::wstring path = pdfRuntime_.Document().path;
        const fasticc::UiAsyncTicket ticket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::ThumbnailBatch, path, operationGeneration);
        const auto session = pdfRuntime_.Session();
        const auto cancel = pdfRuntime_.GalleryCancel();
        ReapAuxiliaryThreads();
        pdfCompletionProducersInFlight_.fetch_add(1u, std::memory_order_acq_rel);
        try {
            auto result = std::make_unique<PdfAsyncResult>();
            result->kind = fasticc::PdfAsyncKind::ThumbnailBatch;
            result->generation = generation;
            result->ticket = ticket;
            result->operationGeneration = operationGeneration;
            result->path = path;
            auxiliaryThreads_.emplace_back([this, pages, session, cancel, maximumEdge, postOverride,
                                             result = std::move(result)]() mutable {
                PdfCompletionProducerGuard producerGuard(pdfCompletionProducersInFlight_);
                try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    if (!RenderPdfThumbnailBatchForCaller(session, pages, maximumEdge,
                            result->thumbnails, &result->pageDescriptors, result->error, cancel)) {
                        if (cancel && cancel->load(std::memory_order_relaxed)) result->cancelled = true;
                    }
                } catch (...) {
                    result->error = L"PDF 缩略图批次执行失败";
                    result->cancelled = cancel && cancel->load(std::memory_order_relaxed);
                }
                PublishPdfOwnerResult(std::move(result), false, postOverride);
            });
        } catch (...) {
            pdfCompletionProducersInFlight_.fetch_sub(1u, std::memory_order_acq_rel);
            if (operationGeneration == pdfRuntime_.GalleryGeneration()) pdfRuntime_.SetThumbnailBatchBusy(false);
        }
    }

    void PreparePdfGalleryVisibleRange() {
        if (!pdfRuntime_.DocumentActive() || !pdfRuntime_.PageSelectionActive()) {
            pdfRuntime_.SetGalleryPrefetchPending(false);
            return;
        }
        const auto items = PdfGalleryLayout(true);
        std::vector<std::uint32_t> need;
        need.reserve(items.size() + 16u);
        std::vector<std::uint32_t> keepPages;
        keepPages.reserve(items.size());
        for (const auto& item : items) {
            keepPages.push_back(item.pageIndex);
            if (pdfRuntime_.ThumbnailImages().find(item.pageIndex) == pdfRuntime_.ThumbnailImages().end()) {
                need.push_back(item.pageIndex);
            } else {
                QueuePdfThumbnailGpuPromotion(item.pageIndex);
            }
        }
        if (!items.empty()) {
            const std::uint32_t first = items.front().pageIndex;
            const std::uint32_t last = items.back().pageIndex;
            for (std::uint32_t delta = 1u; delta <= 8u; ++delta) {
                if (first >= delta) need.push_back(first - delta);
                if (last + delta < pdfRuntime_.Document().PageCount()) need.push_back(last + delta);
            }
        }
        PrunePdfThumbnailCache(keepPages);
        QueuePdfThumbnailBatch(need);
        pdfRuntime_.SetGalleryPrefetchPending(false);
    }

    void ServiceVisibleThumbnailBrowserWork() {
        if (normalThumbnailBrowserState_.visible && normalThumbnailBrowserState_.prefetchPending) {
            QueueNormalThumbnailBrowserPrefetch();
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
                if (compareThumbnailBrowserStates_[roleIndex].prefetchPending && ComparePaneShowsThumbnailBrowser(pane)) {
                    QueueCompareEmptyPickerPrefetch(pane);
                }
            }
        }
        if (pdfRuntime_.PageSelectionActive() && pdfRuntime_.GalleryPrefetchPending()) PreparePdfGalleryVisibleRange();
        if (pdfRuntime_.PageSelectionActive() && !pdfRuntime_.ThumbnailGpuPromotionQueue().empty()) {
            PromotePdfThumbnailBitmaps(4u);
            InvalidateImageViewport();
        }
    }

    float PdfScrollIndicatorPosition() const noexcept {
        if (!pdfScrollIndicatorActive_ || !settings_.uiAnimations ||
            pdfScrollIndicatorStartedAt_ == 0u || pdfPageScrubbing_) return pdfScrollIndicatorTargetPosition_;
        const ULONGLONG elapsed = UiMotionNowMs() - pdfScrollIndicatorStartedAt_;
        const float progress = EaseInOutCubic(std::clamp(static_cast<float>(elapsed) /
            static_cast<float>(std::max<UINT>(1u, kPdfScrollIndicatorMoveMs)), 0.0f, 1.0f));
        return pdfScrollIndicatorStartPosition_ +
            (pdfScrollIndicatorTargetPosition_ - pdfScrollIndicatorStartPosition_) * progress;
    }

    float PdfScrollIndicatorOpacity() const noexcept {
        if (!pdfScrollIndicatorActive_) return 0.0f;
        if (pdfPageScrubbing_ || pdfScrollIndicatorHovered_) return 1.0f;
        if (pdfScrollIndicatorLastActivityAt_ == 0u) return 0.0f;
        return fasticc::ComputePdfScrollIndicatorOpacity(
            UiMotionNowMs() - pdfScrollIndicatorLastActivityAt_, false, settings_.uiAnimations);
    }

    bool PdfScrollIndicatorNeedsTicks() const noexcept {
        if (!pdfScrollIndicatorActive_ || !pdfRuntime_.DocumentActive() ||
            pdfRuntime_.PageSelectionActive()) return false;
        if (settings_.uiAnimations && pdfScrollIndicatorStartedAt_ != 0u) return true;
        return !pdfPageScrubbing_ && !pdfScrollIndicatorHovered_ &&
            pdfScrollIndicatorLastActivityAt_ != 0u;
    }

    bool PdfScrollIndicatorAnimating() const noexcept {
        if (!settings_.uiAnimations || !PdfScrollIndicatorNeedsTicks()) return false;
        // The idle hold still needs an expiry tick. Its pixels are static
        // until the fade starts, so do not repaint it on every tick.
        return pdfScrollIndicatorStartedAt_ != 0u ||
            UiMotionNowMs() - pdfScrollIndicatorLastActivityAt_ > fasticc::kPdfScrollIndicatorHoldMs;
    }

    void UpdatePdfScrollIndicatorFromCursor() {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive() || !hwnd_) {
            pdfScrollIndicatorHovered_ = false;
            pdfScrollIndicatorPointerKnown_ = false;
            return;
        }
        POINT point{};
        if (!GetCursorPos(&point) || !ScreenToClient(hwnd_, &point)) return;
        RECT client{};
        GetClientRect(hwnd_, &client);
        POINT screenPoint = point;
        ClientToScreen(hwnd_, &screenPoint);
        const HWND underPointer = WindowFromPoint(screenPoint);
        const bool inside = PtInRect(&client, point) != FALSE &&
            (underPointer == hwnd_ || IsChild(hwnd_, underPointer));
        const bool hovered = inside && underPointer == hwnd_ &&
            PdfScrollIndicatorHitTest(point.x, point.y, true);
        const bool moved = inside && (!pdfScrollIndicatorPointerKnown_ ||
            point.x != pdfScrollIndicatorPointer_.x || point.y != pdfScrollIndicatorPointer_.y);
        const bool hoverChanged = hovered != pdfScrollIndicatorHovered_;
        pdfScrollIndicatorHovered_ = hovered;
        pdfScrollIndicatorPointerKnown_ = inside;
        pdfScrollIndicatorPointer_ = point;
        if (!moved && !hoverChanged) return;
        if (!pdfScrollIndicatorActive_) StartPdfScrollIndicator(PdfNavigationBasePage());
        pdfScrollIndicatorLastActivityAt_ = UiMotionNowMs();
        InvalidatePdfScrollIndicator();
        RefreshUiFeedbackTicker();
    }

    void ClearPdfScrollIndicatorInteraction() {
        pdfScrollIndicatorHovered_ = false;
        pdfScrollIndicatorPointerKnown_ = false;
        pdfScrollIndicatorLastActivityAt_ = 0u;
        InvalidatePdfScrollIndicator();
    }

    void InvalidatePdfScrollIndicator() {
        if (!hwnd_ || !pdfScrollIndicatorActive_) return;
        RECT client{};
        GetClientRect(hwnd_, &client);
        client.top = std::min<LONG>(client.bottom, CustomTitleBarHeightPx());
        RECT dirty{client.left, client.top, client.right,
            std::min<LONG>(client.bottom, client.top + Ui(100))};
        InvalidateRect(hwnd_, &dirty, FALSE);
    }

    void StartPdfScrollIndicator(std::uint32_t targetPage) {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive() || pdfRuntime_.Document().PageCount() == 0u) return;
        const std::uint32_t pageCount = pdfRuntime_.ReadingPositionCount();
        const float next = fasticc::MapPdfPageToScrubRatio(targetPage, pageCount);
        pdfScrollIndicatorStartPosition_ = PdfScrollIndicatorPosition();
        pdfScrollIndicatorTargetPosition_ = next;
        pdfScrollIndicatorActive_ = true;
        pdfScrollIndicatorLastActivityAt_ = UiMotionNowMs();
        pdfScrollIndicatorStartedAt_ = settings_.uiAnimations &&
            std::fabs(pdfScrollIndicatorStartPosition_ - next) > 0.0001f
            ? UiMotionNowMs() : 0u;
        InvalidatePdfScrollIndicator();
        RefreshUiFeedbackTicker();
    }

    void DrawPdfScrollIndicator() {
        if (!renderTarget_ || !pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive()) return;
        RECT client{};
        GetClientRect(hwnd_, &client);
        client.top = std::min<LONG>(client.bottom, CustomTitleBarHeightPx());
        const float clientWidth = static_cast<float>(std::max<LONG>(1, client.right - client.left));
        const std::uint32_t pageCount = pdfRuntime_.ReadingPositionCount();
        if (pageCount == 0u) return;

        const float position = pageCount <= 1u ? 0.0f :
            std::clamp(PdfScrollIndicatorPosition(), 0.0f, 1.0f);
        const auto m = fasticc::ComputePdfScrollIndicatorMetrics(
            static_cast<float>(client.left), static_cast<float>(client.top), clientWidth,
            pageCount, position, UiF(1.0f));
        if (m.railWidth <= 0.0f) return;

        const std::uint32_t page = std::min(PdfNavigationBasePage(), pageCount - 1u);
        const float opacity = PdfScrollIndicatorOpacity();
        if (opacity <= 0.0f) return;

        ID2D1SolidColorBrush* track = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kProgressTrack, 0.92f * opacity));
        ID2D1SolidColorBrush* brush = GetCachedSolidColorBrush(
            PaletteColor(fasticc::UiPalette::kBrandAccent, opacity));
        if (track) renderTarget_->FillRoundedRectangle(
            D2D1::RoundedRect(D2D1::RectF(m.railLeft, m.top, m.railRight, m.top + m.height),
                m.height * 0.5f, m.height * 0.5f), track);
        if (brush) {
            renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(m.thumbLeft, m.top, m.thumbLeft + m.thumbWidth, m.top + m.height),
                    m.height * 0.5f, m.height * 0.5f), brush);
        }
        if (timelineTextFormat_) {
            std::wstring label = std::to_wstring(page + 1u);
            if (pdfRuntime_.Spread() && page + 1u < pdfRuntime_.Document().PageCount())
                label += L"–" + std::to_wstring(page + 2u);
            label += L" / " + std::to_wstring(pdfRuntime_.Document().PageCount());
            const float badgeWidth = std::min(clientWidth,
                std::max(UiF(64.0f), std::ceil(MeasureSingleLineTextWidth(label)) + UiF(20.0f)));
            const float badgeHeight = UiF(28.0f);
            const float center = static_cast<float>(client.left) + clientWidth * 0.5f;
            float badgeLeft = center - badgeWidth * 0.5f;
            float badgeTop = m.top + UiF(8.0f);
            if (pdfRuntime_.SearchPanelActive()) {
                const auto search = PdfSearchPanelRect();
                if (search.right + UiF(8.0f) + badgeWidth <= client.right) {
                    badgeLeft = search.right + UiF(8.0f);
                } else {
                    badgeTop = std::max(badgeTop, search.bottom + UiF(6.0f));
                }
            }
            const D2D1_RECT_F badge = D2D1::RectF(badgeLeft, badgeTop,
                badgeLeft + badgeWidth, badgeTop + badgeHeight);
            ID2D1SolidColorBrush* badgeBg = GetCachedSolidColorBrush(
                PaletteColor(fasticc::UiPalette::kSurfaceCard, 0.98f * opacity));
            ID2D1SolidColorBrush* badgeText = GetCachedSolidColorBrush(
                PaletteColor(fasticc::UiPalette::kTextPrimary, opacity));
            if (badgeBg) renderTarget_->FillRoundedRectangle(
                D2D1::RoundedRect(badge, UiF(7.0f), UiF(7.0f)), badgeBg);
            DrawThumbnailText(label, badge, badgeText, DWRITE_TEXT_ALIGNMENT_CENTER);
            SafeRelease(badgeText);
            SafeRelease(badgeBg);
        }
        SafeRelease(brush);
        SafeRelease(track);
    }

    bool PdfScrollIndicatorHitTest(int x, int y, bool hoverOnly = false) const {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive() || !hwnd_) return false;
        if (pdfRuntime_.SearchPanelActive() &&
            IsPointInsideRect(PdfSearchPanelRect(), static_cast<float>(x), static_cast<float>(y))) return false;
        const std::uint32_t pageCount = pdfRuntime_.ReadingPositionCount();
        if (pageCount == 0u || (!hoverOnly && pageCount <= 1u)) return false;
        RECT client{};
        GetClientRect(hwnd_, &client);
        client.top = std::min<LONG>(client.bottom, CustomTitleBarHeightPx());
        const float clientWidth = static_cast<float>(std::max<LONG>(1, client.right - client.left));
        const float position = std::clamp(PdfScrollIndicatorPosition(), 0.0f, 1.0f);
        const auto m = fasticc::ComputePdfScrollIndicatorMetrics(
            static_cast<float>(client.left), static_cast<float>(client.top), clientWidth,
            pageCount, position, UiF(1.0f));
        if (hoverOnly) {
            // The larger press target is convenient for grabbing the thin rail.
            // Only the rail itself and its immediate edge hold it open at idle.
            const float pad = UiF(3.0f);
            return m.railWidth > 0.0f && x >= m.railLeft - pad && x <= m.railRight + pad &&
                y >= m.top - pad && y <= m.top + m.height + pad;
        }
        if (!m.canScrub) return false;

        const float hitTop = static_cast<float>(client.top);
        const float hitBottom = m.top + m.height + UiF(14.0f);
        if (static_cast<float>(y) < hitTop || static_cast<float>(y) > hitBottom) return false;

        const float hitLeft = m.railLeft - UiF(8.0f);
        const float hitRight = m.railRight + UiF(8.0f);
        return static_cast<float>(x) >= hitLeft && static_cast<float>(x) <= hitRight;
    }

    bool HandlePdfScrollIndicatorLeftButtonDown(int x, int y) {
        if (!PdfScrollIndicatorHitTest(x, y)) return false;
        BeginPdfPageScrub(x, y);
        return true;
    }

    void BeginPdfPageScrub(int x, int y) {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive() ||
            pdfRuntime_.Document().PageCount() <= 1u) return;
        const std::uint32_t pageCount = pdfRuntime_.ReadingPositionCount();
        RECT client{};
        GetClientRect(hwnd_, &client);
        client.top = std::min<LONG>(client.bottom, CustomTitleBarHeightPx());
        const float clientWidth = static_cast<float>(std::max<LONG>(1, client.right - client.left));
        const float position = std::clamp(PdfScrollIndicatorPosition(), 0.0f, 1.0f);
        const auto m = fasticc::ComputePdfScrollIndicatorMetrics(
            static_cast<float>(client.left), static_cast<float>(client.top), clientWidth,
            pageCount, position, UiF(1.0f));
        if (!m.canScrub) return;

        if (static_cast<float>(x) >= m.thumbLeft && static_cast<float>(x) <= m.thumbLeft + m.thumbWidth) {
            pdfPageScrubGrabOffset_ = static_cast<float>(x) - m.thumbLeft;
        } else {
            pdfPageScrubGrabOffset_ = m.thumbWidth * 0.5f;
        }

        pdfPageScrubbing_ = true;
        pdfPageScrubInitialPage_ = pdfRuntime_.PageIndex();
        pdfPageScrubTargetPage_ = pdfRuntime_.PageIndex();
        pdfScrollIndicatorActive_ = true;
        pdfScrollIndicatorLastActivityAt_ = UiMotionNowMs();
        pdfScrollIndicatorStartedAt_ = 0u;

        SetCapture(hwnd_);
        SetCursor(LoadCursorW(nullptr, IDC_HAND));
        BeginPointerInteraction(fasticc::PointerInteractionOwner::PdfPageScrub);

        UpdatePdfPageScrub(x, y);
    }

    void UpdatePdfPageScrub(int x, int /*y*/, bool requestPreview = true) {
        if (!pdfPageScrubbing_ || !pdfRuntime_.DocumentActive() ||
            pdfRuntime_.Document().PageCount() <= 1u) return;
        const std::uint32_t pageCount = pdfRuntime_.ReadingPositionCount();
        RECT client{};
        GetClientRect(hwnd_, &client);
        client.top = std::min<LONG>(client.bottom, CustomTitleBarHeightPx());
        const float clientWidth = static_cast<float>(std::max<LONG>(1, client.right - client.left));
        const auto m = fasticc::ComputePdfScrollIndicatorMetrics(
            static_cast<float>(client.left), static_cast<float>(client.top), clientWidth,
            pageCount, 0.0f, UiF(1.0f));
        if (!m.canScrub) return;

        const float ratio = fasticc::ComputePdfScrubRatioFromPointer(m, static_cast<float>(x), pdfPageScrubGrabOffset_);
        const std::uint32_t targetPage = fasticc::MapPdfScrubRatioToPage(ratio, pageCount);

        pdfScrollIndicatorStartPosition_ = ratio;
        pdfScrollIndicatorTargetPosition_ = ratio;
        pdfScrollIndicatorStartedAt_ = 0u;
        pdfScrollIndicatorLastActivityAt_ = UiMotionNowMs();
        pdfScrollIndicatorActive_ = true;

        const bool pageChanged = (targetPage != pdfPageScrubTargetPage_);
        pdfPageScrubTargetPage_ = targetPage;

        InvalidatePdfScrollIndicator();
        UpdateToolbarState();

        if (pageChanged && requestPreview) {
            const auto openedIdentity = pdfRuntime_.DocumentIdentity();
            const auto currentSnapshot = CachedFolderIdentity(pdfRuntime_.Document().path);
            const bool knownCurrent = SameFileIdentity(currentSnapshot, openedIdentity);
            if (knownCurrent) {
                auto cached = FindPdfPageCache(targetPage);
                if (cached && fasticc::PdfSessionRuntime::PageImageMeetsPreview(
                        *cached, PdfNavigationPreviewEdge(), pdfRuntime_.Document().pages[targetPage])) {
                    DisplayPdfPageImage(cached, false, PdfNavigationPreviewEdge(), {}, targetPage, true);
                    return;
                }
            }

            RequestPdfPage(targetPage, PdfNavigationPreviewEdge(), false);
        }
    }

    void EndPdfPageScrub(bool commit) {
        if (!pdfPageScrubbing_) return;
        pdfPageScrubbing_ = false;
        if (pointerInteractionOwner_ == fasticc::PointerInteractionOwner::PdfPageScrub) {
            EndPointerInteraction();
        } else if (GetCapture() == hwnd_) {
            ReleaseCapture();
        }
        SetCursor(LoadCursorW(nullptr, IDC_ARROW));

        const std::uint32_t finalPage = commit ? pdfPageScrubTargetPage_ : pdfPageScrubInitialPage_;
        if (pdfRuntime_.DocumentActive() && pdfRuntime_.Document().PageCount() > 0u) {
            RequestPdfPage(finalPage, PdfNavigationPreviewEdge(), false);
        }

        UpdatePdfScrollIndicatorFromCursor();
        pdfScrollIndicatorLastActivityAt_ = UiMotionNowMs();
        InvalidatePdfScrollIndicator();
        RefreshUiFeedbackTicker();
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void DrawPdfPageSelection() {
        if (!renderTarget_ || !pdfRuntime_.DocumentActive() || !pdfRuntime_.PageSelectionActive()) return;
        auto items = PdfGalleryLayout(true);
        ID2D1SolidColorBrush* pageBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kSurfaceCard));
        ID2D1SolidColorBrush* borderBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kControlBorder));
        ID2D1SolidColorBrush* selectedBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kPrimarySubmit));
        ID2D1SolidColorBrush* textBrush = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kTextPrimary));
        ID2D1SolidColorBrush* selectedLabelBg = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandLightFill));
        ID2D1SolidColorBrush* selectedLabelText = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kBrandLightText));
        ID2D1SolidColorBrush* placeholderText = GetCachedSolidColorBrush(PaletteColor(fasticc::UiPalette::kTextSecondary));
        const float progress = PdfSelectionTransitionProgress();
        const float chromeOpacity = std::clamp(progress, 0.0f, 1.0f);
        if (pageBrush) pageBrush->SetOpacity(chromeOpacity);
        if (borderBrush) borderBrush->SetOpacity(chromeOpacity);
        if (selectedBrush) selectedBrush->SetOpacity(chromeOpacity);
        if (textBrush) textBrush->SetOpacity(chromeOpacity);
        if (selectedLabelBg) selectedLabelBg->SetOpacity(chromeOpacity);
        if (selectedLabelText) selectedLabelText->SetOpacity(chromeOpacity);
        if (placeholderText) placeholderText->SetOpacity(chromeOpacity);
        const D2D1_RECT_F sourceRect = DestinationRect();
        for (const auto& item : items) {
            D2D1_RECT_F preview = item.preview;
            float opacity = progress;
            if (pdfSelectionTransitionActive_ && item.pageIndex == pdfRuntime_.PageIndex()) {
                const float t = progress;
                preview.left = sourceRect.left + (item.preview.left - sourceRect.left) * t;
                preview.top = sourceRect.top + (item.preview.top - sourceRect.top) * t;
                preview.right = sourceRect.right + (item.preview.right - sourceRect.right) * t;
                preview.bottom = sourceRect.bottom + (item.preview.bottom - sourceRect.bottom) * t;
                opacity = 1.0f;
            }
            if (pageBrush) renderTarget_->FillRectangle(preview, pageBrush);
            ID2D1Bitmap* thumbnail = PdfThumbnailBitmap(item.pageIndex);
            if (!thumbnail && item.pageIndex == pdfRuntime_.PageIndex() && bitmap_) thumbnail = bitmap_;
            if (thumbnail) {
                const auto size = thumbnail->GetPixelSize();
                const D2D1_RECT_F srcRect = D2D1::RectF(
                    0.0f, 0.0f, static_cast<float>(size.width), static_cast<float>(size.height));
                DrawBitmapScaled(thumbnail, preview, opacity,
                    D2D1_INTERPOLATION_MODE_HIGH_QUALITY_CUBIC, &srcRect);
            } else {
                DrawThumbnailText(L"暂无预览", preview, placeholderText, DWRITE_TEXT_ALIGNMENT_CENTER);
            }
            const bool selected = item.pageIndex < pdfRuntime_.PageSelection().size() && pdfRuntime_.PageSelection()[item.pageIndex];
            if (selected && selectedBrush) renderTarget_->DrawRectangle(preview, selectedBrush, UiF(1.5f));
            else if (borderBrush) renderTarget_->DrawRectangle(preview, borderBrush, UiF(1.0f));
            const std::wstring label = std::to_wstring(item.pageIndex + 1u);
            const D2D1_RECT_F labelRect = D2D1::RectF(item.cell.left, item.preview.bottom + UiF(3.0f),
                item.cell.right, item.cell.bottom);
            if (selected && selectedLabelBg && labelRect.bottom > labelRect.top) {
                renderTarget_->FillRoundedRectangle(D2D1::RoundedRect(labelRect, UiF(4.0f), UiF(4.0f)), selectedLabelBg);
            }
            DrawThumbnailText(label, labelRect, selected && selectedLabelText ? selectedLabelText : textBrush,
                DWRITE_TEXT_ALIGNMENT_CENTER);
        }
        if (textBrush) textBrush->SetOpacity(1.0f);
        if (selectedBrush) selectedBrush->SetOpacity(1.0f);
        if (borderBrush) borderBrush->SetOpacity(1.0f);
        if (pageBrush) pageBrush->SetOpacity(1.0f);
        if (placeholderText) placeholderText->SetOpacity(1.0f);
        if (selectedLabelText) selectedLabelText->SetOpacity(1.0f);
        if (selectedLabelBg) selectedLabelBg->SetOpacity(1.0f);
        SafeRelease(placeholderText); SafeRelease(selectedLabelText); SafeRelease(selectedLabelBg);
        SafeRelease(textBrush); SafeRelease(selectedBrush); SafeRelease(borderBrush); SafeRelease(pageBrush);

        if (pdfPageSelectionDragging_ && pdfPageSelectionDragMoved_) {
            const RECT drag = PdfPageSelectionDragRect();
            const D2D1_RECT_F marquee = D2D1::RectF(
                static_cast<float>(drag.left), static_cast<float>(drag.top),
                static_cast<float>(drag.right), static_cast<float>(drag.bottom));
            ID2D1SolidColorBrush* fillBrush = GetCachedSolidColorBrush(
                PaletteColor(fasticc::UiPalette::kBrandAccent, 0.14f));
            ID2D1SolidColorBrush* outlineBrush = GetCachedSolidColorBrush(
                PaletteColor(fasticc::UiPalette::kPrimarySubmit, 0.92f));
            if (fillBrush) renderTarget_->FillRectangle(marquee, fillBrush);
            if (outlineBrush) renderTarget_->DrawRectangle(marquee, outlineBrush, UiF(1.5f));
            SafeRelease(outlineBrush);
            SafeRelease(fillBrush);
        }
    }

    bool PdfSelectionTopPanelContainsPoint(int x, int y) const {
        if (!pdfRuntime_.DocumentActive() || !pdfRuntime_.PageSelectionActive()) return false;
        const D2D1_RECT_F panel = PdfSelectionOptionPanelRect();
        return static_cast<float>(x) >= panel.left && static_cast<float>(x) < panel.right &&
            static_cast<float>(y) >= panel.top && static_cast<float>(y) < panel.bottom;
    }

    void ScrollPdfGalleryRows(int wheelDelta) {
        if (!pdfRuntime_.DocumentActive() || !pdfRuntime_.PageSelectionActive() || pdfRuntime_.Document().pages.empty() || wheelDelta == 0) return;
        const auto m = CurrentPdfGalleryMetrics();
        const int totalRows = static_cast<int>((pdfRuntime_.Document().pages.size() + static_cast<std::size_t>(m.columns) - 1u) /
            static_cast<std::size_t>(m.columns));
        const int maxFirstRow = std::max(0, totalRows - m.visibleRows);
        const int notches = std::max(1, std::abs(wheelDelta) / WHEEL_DELTA);
        const int direction = wheelDelta > 0 ? -1 : 1;
        const int nextRow = std::clamp(pdfRuntime_.GalleryScrollRow() + direction * notches * 2, 0, maxFirstRow);
        if (nextRow != pdfRuntime_.GalleryScrollRow()) {
            pdfRuntime_.SetGalleryScrollRow(nextRow);
            pdfRuntime_.SetGalleryPrefetchPending(true);
            RefreshUiFeedbackTicker();
            InvalidateImageViewport();
        }
    }

    std::optional<std::uint32_t> PdfGalleryPageAtPoint(int x, int y) const {
        for (const auto& item : PdfGalleryLayout(true)) {
            if (x >= item.cell.left && x < item.cell.right && y >= item.cell.top && y < item.cell.bottom) return item.pageIndex;
        }
        return std::nullopt;
    }

    RECT PdfPageSelectionDragRect() const noexcept {
        return RECT{
            std::min(pdfPageSelectionDragStart_.x, pdfPageSelectionDragCurrent_.x),
            std::min(pdfPageSelectionDragStart_.y, pdfPageSelectionDragCurrent_.y),
            std::max(pdfPageSelectionDragStart_.x, pdfPageSelectionDragCurrent_.x),
            std::max(pdfPageSelectionDragStart_.y, pdfPageSelectionDragCurrent_.y)};
    }

    void ResetPdfPageSelectionDrag(bool releaseCapture = true) {
        const bool wasDragging = pdfPageSelectionDragging_ || pdfPageSelectionDragMoved_;
        pdfPageSelectionDragging_ = false;
        pdfPageSelectionDragMoved_ = false;
        pdfPageSelectionDragStart_ = POINT{};
        pdfPageSelectionDragCurrent_ = POINT{};
        if (releaseCapture && GetCapture() == hwnd_) ReleaseCapture();
        if (wasDragging) InvalidateImageViewport();
    }

    void SelectPdfPagesInMarquee(const RECT& marquee) {
        if (!pdfRuntime_.PageSelectionActive() || pdfRuntime_.PhotoshopBusy() || pdfRuntime_.ExportBusy() ||
            marquee.right <= marquee.left || marquee.bottom <= marquee.top) return;
        std::vector<std::uint32_t> hits;
        for (const auto& item : PdfGalleryLayout(true)) {
            const LONG left = std::max<LONG>(marquee.left, static_cast<LONG>(std::floor(item.cell.left)));
            const LONG top = std::max<LONG>(marquee.top, static_cast<LONG>(std::floor(item.cell.top)));
            const LONG right = std::min<LONG>(marquee.right, static_cast<LONG>(std::ceil(item.cell.right)));
            const LONG bottom = std::min<LONG>(marquee.bottom, static_cast<LONG>(std::ceil(item.cell.bottom)));
            if (right > left && bottom > top && item.pageIndex < pdfRuntime_.PageSelection().size()) {
                hits.push_back(item.pageIndex);
            }
        }
        if (hits.empty()) return;
        const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (!control) pdfRuntime_.SetAllPagesSelected(false);
        for (const std::uint32_t page : hits) pdfRuntime_.SetPageSelected(page, true);
        pdfRuntime_.SetSelectionAnchor(hits.back());
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void TogglePdfPageSelectionAtPoint(int x, int y) {
        if (!pdfRuntime_.PageSelectionActive() || pdfRuntime_.PhotoshopBusy() || pdfRuntime_.ExportBusy()) return;
        const auto page = PdfGalleryPageAtPoint(x, y);
        if (!page || *page >= pdfRuntime_.PageSelection().size()) {
            if ((GetKeyState(VK_SHIFT) & 0x8000) == 0 &&
                (GetKeyState(VK_CONTROL) & 0x8000) == 0) {
                pdfRuntime_.SetAllPagesSelected(false);
                pdfRuntime_.ClearSelectionAnchor();
                UpdateToolbarState();
                InvalidateImageViewport();
            }
            return;
        }
        const bool shift = (GetKeyState(VK_SHIFT) & 0x8000) != 0;
        const bool control = (GetKeyState(VK_CONTROL) & 0x8000) != 0;
        if (shift && pdfRuntime_.SelectionAnchor()) {
            if (!control) pdfRuntime_.SetAllPagesSelected(false);
            const std::uint32_t first = std::min(*pdfRuntime_.SelectionAnchor(), *page);
            const std::uint32_t last = std::max(*pdfRuntime_.SelectionAnchor(), *page);
            for (std::uint32_t i = first; i <= last && i < pdfRuntime_.PageSelection().size(); ++i) pdfRuntime_.SetPageSelected(i, true);
        } else if (control) {
            pdfRuntime_.SetPageSelected(*page, !pdfRuntime_.PageSelection()[*page]);
            pdfRuntime_.SetSelectionAnchor(*page);
        } else {
            const bool onlyThisPageSelected = pdfRuntime_.PageSelection()[*page] &&
                std::count(pdfRuntime_.PageSelection().begin(), pdfRuntime_.PageSelection().end(), true) == 1;
            pdfRuntime_.SetAllPagesSelected(false);
            // A second plain click on the sole selected page is the requested
            // select/cancel behavior; clicking another page becomes normal single select.
            if (!onlyThisPageSelected) pdfRuntime_.SetPageSelected(*page, true);
            pdfRuntime_.SetSelectionAnchor(*page);
        }
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void EnterPdfPageSelection() {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.Document().PageCount() == 0u ||
            pdfRuntime_.PhotoshopBusy() || pdfRuntime_.ExportBusy()) return;
        if (pdfRuntime_.ColorConvertBusy()) {
            ShowToast(L"正在转换 PDF 图片色彩模式，请稍候");
            return;
        }
        ResetPdfPageSelectionDrag();
        if (pdfRuntime_.SearchPanelActive() || pdfRuntime_.SearchBusy()) ClosePdfSearchPanel();
        pdfRuntime_.CancelGalleryOperation();
        pdfRuntime_.ResetGalleryCancel();
        pdfRuntime_.AdvanceGalleryGeneration();
        pdfRuntime_.SetThumbnailBatchBusy(false);
        pdfRuntime_.ResetPageSelection(pdfRuntime_.Document().PageCount());
        if (pdfRuntime_.PageIndex() < pdfRuntime_.PageSelection().size()) pdfRuntime_.SetPageSelected(pdfRuntime_.PageIndex(), true);
        pdfRuntime_.SetSelectionAnchor(pdfRuntime_.PageIndex());
        const auto metrics = CurrentPdfGalleryMetrics();
        pdfRuntime_.SetGalleryScrollRow(static_cast<int>(pdfRuntime_.PageIndex()) / std::max(1, metrics.columns));
        ClampPdfGalleryScrollRowToCurrentMetrics();
        BeginToolbarContentTransition();
        pdfRuntime_.SetPageSelectionActive(true);
        ClearPdfScrollIndicatorInteraction();
        // Build the complete first-frame skeleton before starting motion. The current
        // page can use bitmap_ immediately; remaining thumbnails arrive into stable
        // placeholders without changing gallery geometry.
        pdfRuntime_.SetGalleryPrefetchPending(true);
        PreparePdfGalleryVisibleRange();
        PromotePdfThumbnailBitmaps(2u);
        pdfSelectionTransitionActive_ = settings_.uiAnimations;
        pdfSelectionTransitionClosing_ = false;
        pdfSelectionTransitionStartedAt_ = settings_.uiAnimations ? UiMotionNowMs() : 0u;
        LayoutToolbarButtons(); UpdateToolbarState(); InvalidateImageViewport();
        RefreshUiFeedbackTicker();
    }

    void ExitPdfPageSelectionImmediate() {
        if (!pdfRuntime_.PageSelectionActive()) return;
        BeginToolbarContentTransition();
        ResetPdfPageSelectionDrag();
        pdfRuntime_.CancelGalleryOperation();
        pdfRuntime_.AdvanceGalleryGeneration();
        pdfRuntime_.SetThumbnailBatchBusy(false);
        pdfSelectionTransitionActive_ = false;
        pdfSelectionTransitionClosing_ = false;
        pdfRuntime_.SetPageSelectionActive(false);
        pdfRuntime_.ClearSelectionAnchor();
        pdfRuntime_.SetGalleryScrollRow(0);
        pdfRuntime_.SetGalleryPrefetchPending(false);
        pdfRuntime_.ClearThumbnailGpuPromotionQueue();
        ClearPdfThumbnailCache();
        StartPdfScrollIndicator(PdfNavigationBasePage());
        LayoutToolbarButtons();
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void RetirePdfBackend(
        std::shared_ptr<fasticc::PdfDocumentSession> session,
        std::wstring stagedFileToDelete = {}) {
        std::vector<std::shared_ptr<fasticc::PdfDocumentSession>> sessions;
        if (session) sessions.push_back(std::move(session));
        std::vector<std::wstring> files;
        if (!stagedFileToDelete.empty()) files.push_back(std::move(stagedFileToDelete));
        RetirePdfBackend(std::move(sessions), std::move(files));
    }

    void RetirePdfBackend(
        std::vector<std::shared_ptr<fasticc::PdfDocumentSession>> sessions,
        std::vector<std::wstring> stagedFilesToDelete) {
        if (sessions.empty() && stagedFilesToDelete.empty()) return;
        auto cleanup = [sessions = std::move(sessions),
                        files = std::move(stagedFilesToDelete)]() mutable {
            sessions.clear();
            for (const auto& file : files) {
                if (!file.empty()) DeleteFileW(file.c_str());
            }
        };
        if (shuttingDown_.load()) {
            cleanup();
            return;
        }
        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back(std::move(cleanup));
        } catch (...) {
            // Allocation failure falls back to ordinary safe owner release.
        }
    }

    void ExitPdfDocument(bool preserveInactive = true) {
        if (!pdfRuntime_.DocumentActive()) return;
        if (pdfPageScrubbing_) EndPdfPageScrub(false);
        CancelPdfAsyncOperations();
        if (pdfRuntime_.PageSelectionActive()) {
            ExitPdfPageSelectionImmediate();
        }
        ClearPdfThumbnailCache();
        ClearPdfRegionTile(true);
        pdfNeighborTextures_ = {};
        const auto identity = CachedFolderIdentity(pdfRuntime_.Document().path);
        // Retain only the identity bound to the actual opened page pixels.
        // Unknown current folder state is checked by the next background open.
        std::vector<std::shared_ptr<fasticc::PdfDocumentSession>> sessions;
        std::vector<std::wstring> stagedPaths;
        pdfRuntime_.TakeAllBackendsAndStagedPaths(sessions, stagedPaths);
        RetirePdfBackend(std::move(sessions), std::move(stagedPaths));
        pdfRuntime_.ExitDocumentSession(
            preserveInactive,
            identity.valid ? &identity : nullptr,
            panX_, panY_);
        dirty_ = false;
        RefreshUiFeedbackTicker();
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
    }

    void CancelPdfPageSelection() {
        if (!pdfRuntime_.PageSelectionActive()) return;
        if (pdfRuntime_.PhotoshopBusy() || pdfRuntime_.ExportBusy()) {
            pdfRuntime_.CancelPhotoshopOperation();
            pdfRuntime_.CancelExportOperation();
            BeginOverlayLease(fasticc::OverlayLeaseKind::PdfAction, pdfRuntime_.Generation(), L"正在取消 PDF 渲染…");
            return;
        }
        pdfRuntime_.CancelGalleryOperation();
        pdfRuntime_.AdvanceGalleryGeneration();
        pdfRuntime_.SetThumbnailBatchBusy(false);
        if (!settings_.uiAnimations) {
            ExitPdfPageSelectionImmediate();
            return;
        }
        pdfSelectionTransitionActive_ = true;
        pdfSelectionTransitionClosing_ = true;
        pdfSelectionTransitionStartedAt_ = UiMotionNowMs();
        RefreshUiFeedbackTicker();
        InvalidateImageViewport();
    }

    void ClosePdfSearchPanel() {
        if (!pdfRuntime_.SearchPanelActive() && !pdfRuntime_.SearchBusy()) return;
        pdfSearchRecenterPending_ = false;
        pdfRuntime_.CancelTextSearch();
        LayoutToolbarButtons();
        UpdateToolbarState();
        if (hwnd_ && IsWindow(hwnd_)) SetFocus(hwnd_);
        InvalidateImageViewport();
    }

    static std::wstring CreatePdfColorStagePath() {
        std::array<wchar_t, MAX_PATH + 1> temp{};
        const DWORD n = GetTempPathW(static_cast<DWORD>(temp.size()), temp.data());
        std::filesystem::path root = (n > 0u && n < temp.size())
            ? std::filesystem::path(temp.data())
            : std::filesystem::temp_directory_path();
        root /= L"Qiewer";
        root /= L"PdfColor";
        std::error_code ec;
        std::filesystem::create_directories(root, ec);
        return (root / (CreateUniqueTempToken() + L".pdf")).wstring();
    }

    void QueuePdfImageColorProbe() {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.Document().path.empty() ||
            pdfRuntime_.Document().PageCount() == 0u) {
            return;
        }
        const std::wstring path = pdfRuntime_.Document().path;
        const auto colorWork = pdfRuntime_.BeginColorProbe();
        if (!ArmOwnerCompletionTimer()) {
            pdfRuntime_.CompleteColorProbe(colorWork.documentGeneration, colorWork.colorGeneration,
                fasticc::PdfImageColorMode::Unknown, 0u, 0u, true);
            return;
        }
        const fasticc::UiAsyncTicket ticket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::ColorProbe, path, colorWork.colorGeneration);
        ReapAuxiliaryThreads();
        pdfCompletionProducersInFlight_.fetch_add(1u, std::memory_order_acq_rel);
        try {
            auto result = std::make_unique<PdfAsyncResult>();
            result->kind = fasticc::PdfAsyncKind::ColorProbe;
            result->generation = colorWork.documentGeneration;
            result->operationGeneration = colorWork.colorGeneration;
            result->ticket = ticket;
            result->path = path;
            const auto cancel = colorWork.cancel;
            auxiliaryThreads_.emplace_back([this, path, cancel, result = std::move(result)]() mutable {
                PdfCompletionProducerGuard producerGuard(pdfCompletionProducersInFlight_);
                try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority taskPriority(fasticc::TaskPriority::Background);
                    result->colorProbe = fasticc::ProbePdfImageColorMode(path, cancel.get());
                    if (cancel && cancel->load(std::memory_order_relaxed)) {
                        result->cancelled = true;
                    }
                    if (!shuttingDown_.load()) {
                        pdfRuntime_.Async().DeliverIfCurrent(
                            fasticc::PdfAsyncKind::ColorProbe,
                            result->ticket,
                            [this, &result]() {
                                return PublishPdfOwnerResult(std::move(result));
                            });
                    }
                } catch (...) {
                }
            });
        } catch (...) {
            pdfCompletionProducersInFlight_.fetch_sub(1u, std::memory_order_acq_rel);
            pdfRuntime_.CompleteColorProbe(colorWork.documentGeneration, colorWork.colorGeneration,
                fasticc::PdfImageColorMode::Unknown, 0u, 0u, true);
        }
    }

    bool SwapPdfToCachedColorVariant(bool notifyUser) {
        if (!pdfRuntime_.SwapToAlternateColorVariant()) return false;
        ClearPdfThumbnailCache();
        ClearPdfRegionTile(true);
        pdfNeighborTextures_ = {};
        dirty_ = pdfRuntime_.HasUnsavedColorChange();
        const std::uint32_t currentPage = pdfRuntime_.PageIndex();
        const std::uint32_t previewEdge = PdfNavigationPreviewEdge();
        if (auto cached = pdfRuntime_.FindPageCache(currentPage)) {
            DisplayPdfPageImage(cached, true, previewEdge, {}, currentPage, true);
        } else {
            RequestPdfPage(currentPage, previewEdge, true);
        }
        UpdateToolbarState();
        UpdateTitle();
        InvalidateCurrentImageInfoArea();
        if (notifyUser) {
            const bool isCmyk =
                pdfRuntime_.CurrentImageColorMode() == fasticc::PdfImageColorMode::Cmyk;
            if (dirty_) {
                ShowToast(isCmyk ? L"已切换为 CMYK（尚未保存）" : L"已切换为 RGB（尚未保存）");
            } else {
                ShowToast(isCmyk ? L"已恢复为 CMYK" : L"已恢复为 RGB");
            }
        }
        return true;
    }

    void TogglePdfImageColorMode() {
        if (!CanConvertPdfImageColorFromBadge()) return;
        const auto currentMode = pdfRuntime_.CurrentImageColorMode();
        if (currentMode != fasticc::PdfImageColorMode::Rgb &&
            currentMode != fasticc::PdfImageColorMode::Cmyk) {
            return;
        }
        const bool targetCmyk = currentMode == fasticc::PdfImageColorMode::Rgb;
        const auto targetMode = targetCmyk
            ? fasticc::PdfImageColorMode::Cmyk
            : fasticc::PdfImageColorMode::Rgb;
        if (pdfRuntime_.CanSwapToAlternateColorVariant(targetMode) &&
            SwapPdfToCachedColorVariant(true)) {
            return;
        }
        if (pdfRuntime_.HasUnsavedColorChange() &&
            targetMode == pdfRuntime_.SourceImageColorMode()) {
            DiscardPdfColorConversionAndReload(true);
            return;
        }
        StartPdfColorConversion(targetCmyk);
    }

    void StartPdfColorConversion(bool targetCmyk) {
        if (!CanConvertPdfImageColorFromBadge()) return;
        std::vector<std::uint8_t> cmykIcc;
        if (targetCmyk) {
            const std::vector<BYTE>* profile = SafeDefaultCmykProfile();
            if (!profile || profile->empty()) {
                ShowToast(L"未找到可用的 CMYK 色彩配置文件，无法转换为 CMYK", fasticc::UiToastKind::WarningOrError);
                return;
            }
            cmykIcc.assign(profile->begin(), profile->end());
        }
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动 PDF 色彩转换任务", fasticc::UiToastKind::WarningOrError);
            return;
        }
        const std::wstring logicalPath = pdfRuntime_.Document().path;
        const std::wstring inputPath = pdfRuntime_.ActiveBackendPdfPath();
        const std::wstring tempPath = CreatePdfColorStagePath();
        const std::uint32_t pageIndex = pdfRuntime_.PageIndex();
        const std::uint32_t previewEdge = PdfNavigationPreviewEdge();
        const auto colorWork = pdfRuntime_.BeginColorConvert();
        const auto cancel = colorWork.cancel;
        const fasticc::UiAsyncTicket ticket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::ColorConvert, logicalPath, colorWork.colorGeneration);
        BeginOverlayLease(
            fasticc::OverlayLeaseKind::PdfAction,
            colorWork.colorGeneration,
            targetCmyk ? L"正在将 PDF 内图片转换为 CMYK…" : L"正在将 PDF 内图片转换为 RGB…");
        ReapAuxiliaryThreads();
        pdfCompletionProducersInFlight_.fetch_add(1u, std::memory_order_acq_rel);
        try {
            auto result = std::make_unique<PdfAsyncResult>();
            result->kind = fasticc::PdfAsyncKind::ColorConvert;
            result->generation = colorWork.documentGeneration;
            result->operationGeneration = colorWork.colorGeneration;
            result->ticket = ticket;
            result->path = logicalPath;
            result->pageIndex = pageIndex;
            result->previewEdge = previewEdge;
            result->preserveView = true;
            result->targetColorMode = targetCmyk
                ? fasticc::PdfImageColorMode::Cmyk
                : fasticc::PdfImageColorMode::Rgb;
            result->stagedPdfPath = tempPath;
            auxiliaryThreads_.emplace_back([this, logicalPath, inputPath, tempPath, targetCmyk,
                    cmykIcc = std::move(cmykIcc), pageIndex, previewEdge, cancel,
                    result = std::move(result)]() mutable {
                PdfCompletionProducerGuard producerGuard(pdfCompletionProducersInFlight_);
                try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority taskPriority(fasticc::TaskPriority::Background);
                    result->colorConvert = fasticc::ConvertPdfImagesColorMode(
                        inputPath, tempPath, targetCmyk, cmykIcc, cancel.get());
                    if (cancel && cancel->load(std::memory_order_relaxed)) {
                        result->cancelled = true;
                    } else if (!result->colorConvert.succeeded) {
                        result->error = result->colorConvert.error.empty()
                            ? L"PDF 图片色彩模式转换失败" : result->colorConvert.error;
                    } else if (result->colorConvert.convertedCount == 0u) {
                        result->error = result->colorConvert.skippedTransparentCount > 0u
                            ? L"PDF 内图片均包含透明通道，当前不予转换"
                            : L"PDF 中没有可转换的图片";
                    } else {
                        result->session = fasticc::PdfDocumentSession::Open(
                            tempPath, result->error, cancel.get());
                        if (result->session && result->session->PageCount() > 0u) {
                            const std::uint32_t targetPage = std::min(pageIndex, result->session->PageCount() - 1u);
                            result->pageIndex = targetPage;
                            result->document.path = logicalPath;
                            result->document.pages.resize(result->session->PageCount());
                            fasticc::PdfPageDescriptor descriptor{};
                            if (result->session->PageDescriptor(targetPage, descriptor, result->error, cancel.get(), true)) {
                                result->document.pages[targetPage] = descriptor;
                                result->pageDescriptors.emplace_back(targetPage, descriptor);
                            }
                            if (result->error.empty()) {
                                result->session->RenderPreview(
                                    targetPage, previewEdge, result->image, result->error, cancel.get(), true);
                            }
                        } else if (result->error.empty()) {
                            result->error = L"无法重新打开转换后的 PDF";
                        }
                    }
                    if (cancel && cancel->load(std::memory_order_relaxed)) {
                        result->cancelled = true;
                    }
                    if (!shuttingDown_.load()) {
                        pdfRuntime_.Async().DeliverIfCurrent(
                            fasticc::PdfAsyncKind::ColorConvert,
                            result->ticket,
                            [this, &result]() {
                                return PublishPdfOwnerResult(std::move(result));
                            });
                    }
                } catch (...) {
                }
            });
        } catch (...) {
            pdfCompletionProducersInFlight_.fetch_sub(1u, std::memory_order_acq_rel);
            pdfRuntime_.FailColorConvert(colorWork.documentGeneration, colorWork.colorGeneration);
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
        }
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void DiscardPdfColorConversionAndReload(bool notifyUser) {
        if (!pdfRuntime_.DocumentActive() || !pdfRuntime_.HasUnsavedColorChange() ||
            pdfRuntime_.ColorConvertBusy()) {
            return;
        }
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动 PDF 恢复任务", fasticc::UiToastKind::WarningOrError);
            return;
        }
        const std::wstring logicalPath = pdfRuntime_.Document().path;
        const std::uint32_t pageIndex = pdfRuntime_.PageIndex();
        const std::uint32_t previewEdge = PdfNavigationPreviewEdge();
        const auto colorWork = pdfRuntime_.BeginColorConvert();
        const auto cancel = colorWork.cancel;
        const fasticc::UiAsyncTicket ticket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::ColorConvert, logicalPath, colorWork.colorGeneration);
        BeginOverlayLease(
            fasticc::OverlayLeaseKind::PdfAction,
            colorWork.colorGeneration,
            L"正在恢复 PDF 原始色彩模式…");
        ReapAuxiliaryThreads();
        pdfCompletionProducersInFlight_.fetch_add(1u, std::memory_order_acq_rel);
        try {
            auto result = std::make_unique<PdfAsyncResult>();
            result->kind = fasticc::PdfAsyncKind::ColorConvert;
            result->generation = colorWork.documentGeneration;
            result->operationGeneration = colorWork.colorGeneration;
            result->ticket = ticket;
            result->path = logicalPath;
            result->pageIndex = pageIndex;
            result->previewEdge = previewEdge;
            result->preserveView = true;
            result->discardToOriginal = true;
            result->targetColorMode = pdfRuntime_.SourceImageColorMode();
            result->hasText = notifyUser;
            auxiliaryThreads_.emplace_back([this, logicalPath, pageIndex, previewEdge, cancel,
                    result = std::move(result)]() mutable {
                PdfCompletionProducerGuard producerGuard(pdfCompletionProducersInFlight_);
                try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority taskPriority(fasticc::TaskPriority::Background);
                    result->session = fasticc::PdfDocumentSession::Open(
                        logicalPath, result->error, cancel.get());
                    if (result->session && result->session->PageCount() > 0u) {
                        const std::uint32_t targetPage = std::min(pageIndex, result->session->PageCount() - 1u);
                        result->pageIndex = targetPage;
                        result->document.path = logicalPath;
                        result->document.pages.resize(result->session->PageCount());
                        fasticc::PdfPageDescriptor descriptor{};
                        if (result->session->PageDescriptor(targetPage, descriptor, result->error, cancel.get(), true)) {
                            result->document.pages[targetPage] = descriptor;
                            result->pageDescriptors.emplace_back(targetPage, descriptor);
                        }
                        if (result->error.empty()) {
                            result->session->RenderPreview(
                                targetPage, previewEdge, result->image, result->error, cancel.get(), true);
                        }
                    } else if (result->error.empty()) {
                        result->error = L"无法重新载入原 PDF";
                    }
                    if (cancel && cancel->load(std::memory_order_relaxed)) {
                        result->cancelled = true;
                    }
                    if (!shuttingDown_.load()) {
                        pdfRuntime_.Async().DeliverIfCurrent(
                            fasticc::PdfAsyncKind::ColorConvert,
                            result->ticket,
                            [this, &result]() {
                                return PublishPdfOwnerResult(std::move(result));
                            });
                    }
                } catch (...) {
                }
            });
        } catch (...) {
            pdfCompletionProducersInFlight_.fetch_sub(1u, std::memory_order_acq_rel);
            pdfRuntime_.FailColorConvert(colorWork.documentGeneration, colorWork.colorGeneration);
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
        }
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    bool PromptSavePdfCopyPath(const std::wstring& source, std::wstring& outPath) {
        outPath.clear();
        const std::filesystem::path sourceFs(source);
        std::wstring stem = sourceFs.stem().wstring();
        if (stem.empty()) stem = L"document";
        const wchar_t* suffix = pdfRuntime_.CurrentImageColorMode() == fasticc::PdfImageColorMode::Cmyk
            ? L"_cmyk" : L"_rgb";
        if (ControlledGuiValidationMode()) {
            outPath = BuildUniqueEditedPath(sourceFs.parent_path().wstring(), source, suffix, L".pdf");
            return !outPath.empty();
        }
        std::wstring directory = settings_.lastSaveCopyDirectory.empty()
            ? sourceFs.parent_path().wstring() : settings_.lastSaveCopyDirectory;
        std::wstring suggestedName = stem + suffix + L".pdf";
        for (;;) {
            std::vector<wchar_t> buffer(32768u, L'\0');
            if (suggestedName.size() >= buffer.size()) return false;
            std::copy(suggestedName.begin(), suggestedName.end(), buffer.begin());
            const wchar_t filter[] = L"PDF 文档 (*.pdf)\0*.pdf\0\0";
            OPENFILENAMEW dialog{};
            dialog.lStructSize = sizeof(dialog);
            dialog.hwndOwner = hwnd_;
            dialog.lpstrFilter = filter;
            dialog.lpstrFile = buffer.data();
            dialog.nMaxFile = static_cast<DWORD>(buffer.size());
            dialog.lpstrInitialDir = directory.c_str();
            dialog.lpstrTitle = L"选择保存 PDF 副本的完整路径（不会覆盖原文件）";
            dialog.lpstrDefExt = L"pdf";
            dialog.Flags = OFN_EXPLORER | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR | OFN_NOREADONLYRETURN;
            if (!GetSaveFileNameW(&dialog)) return false;
            std::filesystem::path selected(buffer.data());
            if (!fasticc::IsPdfDocumentPath(selected.wstring())) {
                selected += L".pdf";
            }
            const std::wstring target = selected.wstring();
            std::error_code ec;
            const bool exists = std::filesystem::exists(target, ec);
            if (ec || exists || SamePath(source, target)) {
                ShowCenteredMessageBox(hwnd_, L"最终目标已存在或与原文件相同，请更换文件名。",
                    L"Qiewer", MB_OK | MB_ICONWARNING);
                directory = selected.parent_path().wstring();
                continue;
            }
            outPath = target;
            settings_.lastSaveCopyDirectory = selected.parent_path().wstring();
            QueueSettingsSave();
            return true;
        }
    }

    bool SaveCurrentPdfColorConversion(bool notifyUser) {
        if (!pdfRuntime_.DocumentActive() || !pdfRuntime_.HasUnsavedColorChange()) return true;
        if (pdfRuntime_.ColorConvertBusy()) {
            if (notifyUser) ShowToast(L"正在转换 PDF 图片色彩模式，请稍候");
            return false;
        }
        const std::wstring source = pdfRuntime_.Document().path;
        const std::wstring stagedPath = pdfRuntime_.StagedColorPdfPath();
        if (source.empty() || stagedPath.empty()) return false;

        FileIdentityRecord expectedIdentity = QueryFileIdentity(
            source, fasticc::FileIdentityQuerySite::WriteBoundary);
        if (!expectedIdentity.valid) {
            if (notifyUser) {
                ShowCenteredMessageBox(hwnd_, L"无法确认原 PDF 文件身份，本次保存已取消。",
                    L"Qiewer", MB_OK | MB_ICONWARNING);
            }
            return false;
        }

        const SaveWriteChoice writeChoice = ChooseSaveWriteMode(notifyUser, source);
        if (writeChoice == SaveWriteChoice::Cancel ||
            !pdfRuntime_.DocumentActive() || !SamePath(pdfRuntime_.Document().path, source)) {
            return false;
        }
        const bool overwriteRequested = writeChoice == SaveWriteChoice::Overwrite;

        if (!overwriteRequested) {
            std::wstring targetPath;
            if (notifyUser) {
                if (!PromptSavePdfCopyPath(source, targetPath)) return false;
            } else {
                const wchar_t* suffix = pdfRuntime_.CurrentImageColorMode() == fasticc::PdfImageColorMode::Cmyk
                    ? L"_cmyk" : L"_rgb";
                targetPath = BuildUniqueEditedPath(
                    std::filesystem::path(source).parent_path().wstring(), source, suffix, L".pdf");
            }
            if (targetPath.empty()) return false;
            const std::wstring tempTarget = BuildSiblingTemporaryPath(targetPath, L".save");
            if (!CopyFileW(stagedPath.c_str(), tempTarget.c_str(), FALSE)) {
                if (notifyUser) {
                    ShowCenteredMessageBox(hwnd_, L"无法写入 PDF 临时文件。", L"Qiewer", MB_OK | MB_ICONERROR);
                }
                return false;
            }
            const FileIdentityRecord tempIdentity = QueryFileIdentity(
                tempTarget, fasticc::FileIdentityQuerySite::WriteBoundary);
            const auto probe = fasticc::ProbePdfImageColorMode(tempTarget);
            if (!probe.succeeded) {
                fasticc::FileCommitTransaction::DeleteOwnedFile(tempTarget, tempIdentity);
                if (notifyUser) {
                    ShowCenteredMessageBox(hwnd_, L"保存前校验 PDF 失败，原文件未做任何修改。", L"Qiewer", MB_OK | MB_ICONERROR);
                }
                return false;
            }
            fasticc::FileCommitPublishResult publish{};
            {
                FileCommitActivity commitActivity(
                    activeFileCommitCount_, fileCommitActivityRevision_, shuttingDown_, fileCommitAdmissionMutex_);
                if (!commitActivity.Allowed()) {
                    fasticc::FileCommitTransaction::DeleteOwnedFile(tempTarget, tempIdentity);
                    return false;
                }
                publish = fasticc::FileCommitTransaction::PublishNew(tempTarget, targetPath, &tempIdentity);
            }
            if (!publish.committed) {
                if (publish.recoveryPath.empty()) {
                    fasticc::FileCommitTransaction::DeleteOwnedFile(tempTarget,
                        publish.retainedStagedIdentity.valid ? publish.retainedStagedIdentity : tempIdentity);
                }
                if (notifyUser) {
                    const std::wstring message = publish.error.empty() ? L"无法保存 PDF 副本。" : publish.error;
                    ShowCenteredMessageBox(hwnd_, message.c_str(), L"Qiewer", MB_OK | MB_ICONERROR);
                }
                return false;
            }
            SHChangeNotify(SHCNE_CREATE, SHCNF_PATHW, targetPath.c_str(), nullptr);
            pdfRuntime_.MarkColorConversionSaved(false, {});
            dirty_ = false;
            UpdateToolbarState();
            UpdateTitle();
            InvalidateCurrentImageInfoArea();
            if (notifyUser) {
                ShowToast(L"已保存 PDF 副本：" + std::filesystem::path(targetPath).filename().wstring(),
                    fasticc::UiToastKind::ActionSuccess);
            }
            return true;
        }

        const auto openedIdentity = pdfRuntime_.DocumentIdentity();
        if (openedIdentity.valid && !SameFileIdentity(expectedIdentity, openedIdentity)) {
            if (notifyUser) {
                ShowCenteredMessageBox(
                    hwnd_,
                    L"原 PDF 在当前画面加载后已被其他程序修改或替换。为避免覆盖外部修改，本次覆盖保存已取消。请重新打开该文件。",
                    L"Qiewer", MB_OK | MB_ICONWARNING);
            }
            return false;
        }

        const std::wstring tempSource = BuildSiblingTemporaryPath(source, L".save");
        if (!CopyFileW(stagedPath.c_str(), tempSource.c_str(), FALSE)) {
            if (notifyUser) {
                ShowCenteredMessageBox(hwnd_, L"无法写入 PDF 临时文件。", L"Qiewer", MB_OK | MB_ICONERROR);
            }
            return false;
        }
        const FileIdentityRecord tempIdentity = QueryFileIdentity(
            tempSource, fasticc::FileIdentityQuerySite::WriteBoundary);
        const auto probe = fasticc::ProbePdfImageColorMode(tempSource);
        if (!probe.succeeded) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(tempSource, tempIdentity);
            if (notifyUser) {
                ShowCenteredMessageBox(hwnd_, L"保存前校验 PDF 失败，原文件未做任何修改。", L"Qiewer", MB_OK | MB_ICONERROR);
            }
            return false;
        }

        std::wstring backupFailure;
        const std::wstring backupPath = CreateUndoBackup(
            source, nullptr, &expectedIdentity, {}, &backupFailure);
        if (backupPath.empty()) {
            fasticc::FileCommitTransaction::DeleteOwnedFile(tempSource, tempIdentity);
            if (notifyUser) {
                const std::wstring msg = backupFailure.empty()
                    ? L"无法创建覆盖备份，原 PDF 未做任何修改。"
                    : (L"无法创建覆盖备份：" + backupFailure);
                ShowCenteredMessageBox(hwnd_, msg.c_str(), L"Qiewer", MB_OK | MB_ICONERROR);
            }
            return false;
        }

        FileIdentityRecord committedIdentity{};
        std::wstring replaceError;
        if (!ReplaceOriginalFile(
                source, tempSource, fasticc::policy::kPreserveFileTimesOnRotate,
                &replaceError, &expectedIdentity, &committedIdentity, &tempIdentity)) {
            DeleteUndoBackupFile(backupPath);
            if (notifyUser && !replaceError.empty()) {
                ShowCenteredMessageBox(hwnd_, replaceError.c_str(), L"Qiewer", MB_OK | MB_ICONERROR);
            }
            return false;
        }
        DeleteUndoBackupFile(backupPath);
        SHChangeNotify(SHCNE_UPDATEITEM, SHCNF_PATHW, source.c_str(), nullptr);

        std::wstring openError;
        fasticc::PdfDocumentDescriptor reloadedDoc{};
        std::shared_ptr<fasticc::PdfDocumentSession> reloadedSession;
        if (!shuttingDown_.load()) {
            reloadedSession = fasticc::PdfDocumentSession::Open(source, openError);
            if (reloadedSession && reloadedSession->PageCount() > 0u) {
                reloadedDoc.path = source;
                reloadedDoc.pages.resize(reloadedSession->PageCount());
                fasticc::PdfPageDescriptor pageDesc{};
                const std::uint32_t curPage = std::min(pdfRuntime_.PageIndex(), reloadedSession->PageCount() - 1u);
                if (reloadedSession->PageDescriptor(curPage, pageDesc, openError, nullptr, true)) {
                    reloadedDoc.pages[curPage] = pageDesc;
                }
            }
        }
        std::vector<std::shared_ptr<fasticc::PdfDocumentSession>> oldSessions;
        std::vector<std::wstring> oldStaged;
        pdfRuntime_.TakeAllBackendsAndStagedPaths(oldSessions, oldStaged);
        RetirePdfBackend(std::move(oldSessions), std::move(oldStaged));
        pdfRuntime_.MarkColorConversionSaved(
            true,
            committedIdentity.valid ? committedIdentity : QueryFileIdentity(source, fasticc::FileIdentityQuerySite::WriteBoundary),
            std::move(reloadedSession),
            std::move(reloadedDoc));
        ClearPdfThumbnailCache();
        ClearPdfRegionTile(true);
        pdfNeighborTextures_ = {};
        InvalidateCachedPath(source);
        InvalidateThumbnailPath(source);
        dirty_ = false;
        UpdateToolbarState();
        UpdateTitle();
        InvalidateCurrentImageInfoArea();
        if (notifyUser) {
            ShowToast(L"已覆盖保存 PDF", fasticc::UiToastKind::ActionSuccess);
        }
        return true;
    }

    void QueuePdfTextDocumentExtraction(
        const std::function<bool(std::uintptr_t)>& postOverride = {}) {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.Document().path.empty() || pdfRuntime_.Document().PageCount() == 0u) return;
        if (!ArmOwnerCompletionTimer()) {
            pdfRuntime_.FailTextExtraction(L"无法启动文档文字读取结果通知");
            UpdateToolbarState();
            return;
        }
        const auto textWork = pdfRuntime_.BeginTextExtraction();
        const auto cancel = textWork.cancel;
        const std::uint64_t generation = pdfRuntime_.Generation();
        const std::uint64_t textGeneration = textWork.searchGeneration;
        const std::wstring path = pdfRuntime_.Document().path;
        const fasticc::UiAsyncTicket ticket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::TextSearch, path, textGeneration);
        ReapAuxiliaryThreads();
        pdfCompletionProducersInFlight_.fetch_add(1u, std::memory_order_acq_rel);
        try {
            auto result = std::make_unique<PdfAsyncResult>();
            result->kind = fasticc::PdfAsyncKind::TextSearch;
            result->generation = generation;
            result->ticket = ticket;
            result->searchGeneration = textGeneration;
            result->path = path;
            auxiliaryThreads_.emplace_back([this, path, cancel, postOverride,
                    result = std::move(result)]() mutable {
                PdfCompletionProducerGuard producerGuard(pdfCompletionProducersInFlight_);
                try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority taskPriority(fasticc::TaskPriority::Background);
                    if (!fasticc::ExtractPdfTextPages(
                            path, result->textPages, result->error, cancel.get())) {
                        result->cancelled = cancel && cancel->load(std::memory_order_relaxed);
                    } else {
                        for (const auto& pageText : result->textPages) {
                            if (std::any_of(pageText.begin(), pageText.end(), [](wchar_t ch) {
                                    return std::iswspace(ch) == 0;
                                })) {
                                result->hasText = true;
                                break;
                            }
                        }
                        if (!result->hasText) result->error.clear();
                    }
                } catch (...) {
                    result->error = L"PDF 文本读取执行失败";
                    result->cancelled = cancel && cancel->load(std::memory_order_relaxed);
                }
                PublishPdfOwnerResult(std::move(result), false, postOverride);
            });
        } catch (...) {
            pdfCompletionProducersInFlight_.fetch_sub(1u, std::memory_order_acq_rel);
            pdfRuntime_.FailTextExtraction(L"无法启动文档文字读取任务");
        }
        UpdateToolbarState();
    }

    void CenterCurrentPdfSearchMatchOnViewport() {
        const auto* match = pdfRuntime_.CurrentSearchMatch();
        if (!match || match->pageIndex != pdfRuntime_.PageIndex() || match->rects.empty() ||
            !currentImage_ || !bitmap_) return;
        // Fit mode already exposes the complete page; only recenter a zoomed page.
        // Reuse the canonical image pan state so search adds no second viewport owner.
        if (fitMode_) return;
        float left = 1.0f, top = 1.0f, right = 0.0f, bottom = 0.0f;
        for (const auto& rect : match->rects) {
            left = std::min(left, rect.left);
            top = std::min(top, rect.top);
            right = std::max(right, rect.right);
            bottom = std::max(bottom, rect.bottom);
        }
        if (!(right > left && bottom > top)) return;
        const float centerU = std::clamp((left + right) * 0.5f, 0.0f, 1.0f);
        const float centerV = std::clamp((top + bottom) * 0.5f, 0.0f, 1.0f);
        const float scale = std::max(0.0001f, actualZoom_);
        panX_ = (0.5f - centerU) * static_cast<float>(currentImage_->width) * scale;
        panY_ = (0.5f - centerV) * static_cast<float>(currentImage_->height) * scale;
        ClampPan();
    }

    void NavigateToCurrentPdfSearchMatch() {
        const auto* match = pdfRuntime_.CurrentSearchMatch();
        if (!match) {
            pdfSearchRecenterPending_ = false;
            ShowToast(pdfRuntime_.SearchReport().matchCount == 0u ? L"未找到匹配文字" : L"匹配结果没有可用页面位置");
            InvalidateImageViewport();
            return;
        }
        if (match->pageIndex != pdfRuntime_.PageIndex()) {
            pdfSearchRecenterPending_ = true;
            RequestPdfPage(match->pageIndex);
        } else {
            pdfSearchRecenterPending_ = false;
            CenterCurrentPdfSearchMatchOnViewport();
        }
        const auto current = pdfRuntime_.CurrentSearchMatchIndex();
        if (current) {
            ShowToast(L"搜索结果 " + std::to_wstring(*current + 1u) + L" / " +
                std::to_wstring(pdfRuntime_.SearchReport().matches.size()));
        }
        InvalidateImageViewport();
    }

    void SubmitPdfSearch(int repeatDirection = 1,
        const std::function<bool(std::uintptr_t)>& postOverride = {}) {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive() ||
            pdfRuntime_.Document().path.empty() || !pdfSearchEdit_) return;
        if (pdfRuntime_.SearchBusy()) return;
        wchar_t queryBuffer[256]{};
        GetWindowTextW(pdfSearchEdit_, queryBuffer, static_cast<int>(std::size(queryBuffer)));
        std::wstring query(queryBuffer);
        while (!query.empty() && std::iswspace(query.front())) query.erase(query.begin());
        while (!query.empty() && std::iswspace(query.back())) query.pop_back();
        if (query.empty()) { SetFocus(pdfSearchEdit_); return; }
        if (query == pdfRuntime_.SearchQuery() && !pdfRuntime_.SearchReport().matches.empty()) {
            pdfRuntime_.MoveSearchMatch(repeatDirection);
            NavigateToCurrentPdfSearchMatch();
            return;
        }

        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动 PDF 搜索结果通知", fasticc::UiToastKind::WarningOrError);
            return;
        }

        const auto searchWork = pdfRuntime_.BeginSearch(query);
        const auto cancel = searchWork.cancel;
        const std::uint64_t generation = pdfRuntime_.Generation();
        const std::uint64_t searchGeneration = searchWork.searchGeneration;
        const std::wstring path = pdfRuntime_.Document().path;
        const fasticc::UiAsyncTicket ticket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::TextSearch, path, searchGeneration);
        ReapAuxiliaryThreads();
        pdfCompletionProducersInFlight_.fetch_add(1u, std::memory_order_acq_rel);
        try {
            auto result = std::make_unique<PdfAsyncResult>();
            result->kind = fasticc::PdfAsyncKind::TextSearch;
            result->generation = generation;
            result->ticket = ticket;
            result->searchGeneration = searchGeneration;
            result->path = path;
            result->searchQuery = query;
            auxiliaryThreads_.emplace_back([this, path, query, cancel, postOverride,
                    result = std::move(result)]() mutable {
                PdfCompletionProducerGuard producerGuard(pdfCompletionProducersInFlight_);
                try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Background);
                    if (!fasticc::SearchPdfTextLayer(
                            path, query, result->searchReport, result->error, cancel.get())) {
                        result->cancelled = cancel && cancel->load(std::memory_order_relaxed);
                    }
                } catch (...) {
                    result->error = L"PDF 搜索执行失败";
                    result->cancelled = cancel && cancel->load(std::memory_order_relaxed);
                }
                PublishPdfOwnerResult(std::move(result), false, postOverride);
            });
        } catch (...) {
            pdfCompletionProducersInFlight_.fetch_sub(1u, std::memory_order_acq_rel);
            pdfRuntime_.CompleteSearch(searchGeneration, {}, L"无法启动 PDF 搜索任务", false);
        }
        UpdateToolbarState();
    }

    void BeginPdfTextSearch() {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive() || pdfRuntime_.Document().path.empty()) return;
        if (!pdfRuntime_.HasText() || pdfRuntime_.TextPages().empty()) {
            const bool missingText = pdfRuntime_.TextStatusError().empty();
            ShowToast(missingText ? L"文档没有可搜索的文字内容" : L"无法读取文档文字内容",
                missingText ? fasticc::UiToastKind::Status : fasticc::UiToastKind::WarningOrError);
            return;
        }
        if (pdfRuntime_.Spread()) ResetPdfZoomToFit();
        CloseOcrWorkspace(false);
        if (!pdfRuntime_.SearchPanelActive()) {
            pdfRuntime_.SetSearchPanelActive(true);
            LayoutToolbarButtons();
            UpdateToolbarState();
            if (pdfSearchEdit_) SetFocus(pdfSearchEdit_);
            InvalidateImageViewport();
            return;
        }
        SubmitPdfSearch(1);
    }


    void StorePdfPageCache(std::uint32_t pageIndex, std::shared_ptr<DecodedImage> image) {
        pdfRuntime_.StorePageCache(pageIndex, std::move(image), pdfRuntime_.Generation());
    }

    std::shared_ptr<DecodedImage> FindPdfPageCache(std::uint32_t pageIndex) {
        return pdfRuntime_.FindPageCache(pageIndex);
    }

    std::uint32_t PdfNavigationPreviewEdge() const noexcept {
        const RECT canvas = ImageCanvasRect();
        const float demand = static_cast<float>(std::max(
            std::max<LONG>(1, canvas.right - canvas.left),
            std::max<LONG>(1, canvas.bottom - canvas.top)));
        return static_cast<std::uint32_t>(std::clamp(
            std::ceil(demand * 1.35f), 1200.0f, 2200.0f));
    }

    void QueuePdfPagePrefetch(std::uint32_t pageIndex, std::uint32_t previewEdge = 2200u) {
        if (!pdfRuntime_.DocumentActive() || pageIndex >= pdfRuntime_.Document().PageCount() || !pdfRuntime_.Session() || shuttingDown_.load()) return;
        const std::uint64_t generation = pdfRuntime_.Generation();
        if (!pdfRuntime_.ReservePagePrefetch(pageIndex, previewEdge, generation,
                pdfRuntime_.Document().pages[pageIndex])) return;
        const auto cancel = pdfRuntime_.PageCancel();
        const auto session = pdfRuntime_.Session();
        const auto identity = pdfRuntime_.DocumentIdentity();
        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back([this, generation, pageIndex, previewEdge, session, cancel, identity]() {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                fasticc::ScopedTaskPriority priority(fasticc::TaskPriority::Background);
                const auto finishPrefetch = [this, pageIndex, generation]() {
                    pdfRuntime_.FinishPagePrefetch(pageIndex, generation);
                };
                bool cached = false;
                try {
                    std::shared_ptr<DecodedImage> image;
                    std::wstring error;
                    if (session && !(cancel && cancel->load(std::memory_order_relaxed)) && SameFileIdentity(identity,
                        QueryFileIdentity(session->Path(), fasticc::FileIdentityQuerySite::DecodeBefore))) {
                        session->RenderPreview(pageIndex, previewEdge, image, error, cancel.get());
                        if (image && !(cancel && cancel->load(std::memory_order_relaxed)) &&
                            SameFileIdentity(identity, QueryFileIdentity(
                                session->Path(), fasticc::FileIdentityQuerySite::DecodeAfter))) {
                            pdfRuntime_.StorePageCache(pageIndex, image, generation);
                            cached = true;
                        }
                    }
                } catch (...) {
                    // Prefetch is opportunistic; foreground navigation owns errors.
                }
                finishPrefetch();
                if (cached || (cancel && cancel->load(std::memory_order_relaxed))) {
                    // After dropping the reservation, wake the presentation so
                    // a new foreground token can refill a visible neighbor.
                    PostMessageW(hwnd_, kMessagePdfReady, cached ? 4u : 5u, static_cast<LPARAM>(generation));
                }
            });
        } catch (...) {
            pdfRuntime_.FinishPagePrefetch(pageIndex, generation);
        }
    }

    void QueuePdfNavigationPrefetch(std::uint32_t previewEdge) {
        if (!pdfRuntime_.DocumentActive() || !pdfRuntime_.Session()) return;
        const std::uint32_t pageCount = pdfRuntime_.Document().PageCount();
        if (pageCount <= 1u) return;
        const auto queueIfOther = [&](std::uint32_t page) {
            if (page != pdfRuntime_.PageIndex() && page < pageCount) QueuePdfPagePrefetch(page, previewEdge);
        };
        if (pageCount <= 8u && !pdfRuntime_.Spread() && !PdfContinuousView()) {
            // Small documents should feel effectively resident after the first
            // page. Queue every remaining page while idle; foreground navigation
            // is high-priority and cancels these tasks immediately when needed.
            for (std::uint32_t distance = 1u; distance < pageCount; ++distance) {
                if (pdfRuntime_.PageIndex() + distance < pageCount) queueIfOther(pdfRuntime_.PageIndex() + distance);
                if (pdfRuntime_.PageIndex() >= distance) queueIfOther(pdfRuntime_.PageIndex() - distance);
            }
            return;
        }
        // Large documents stay bounded to a short read-ahead window.
        if (pdfRuntime_.PageIndex() + 1u < pageCount) queueIfOther(pdfRuntime_.PageIndex() + 1u);
        if (!PdfContinuousView() && pdfRuntime_.PageIndex() + 2u < pageCount)
            queueIfOther(pdfRuntime_.PageIndex() + 2u);
        if (!pdfRuntime_.Spread() && pdfRuntime_.PageIndex() > 0u)
            queueIfOther(pdfRuntime_.PageIndex() - 1u);
    }

    void DisplayPdfPageImage(const std::shared_ptr<DecodedImage>& image,
        bool preserveView = false, std::uint32_t previewEdge = 0u,
        std::optional<fasticc::PdfPagePlacement> placement = {},
        std::optional<std::uint32_t> requestedPage = {}, bool fromCache = false) {
        if (!image) return;
        const bool profile = fasticc::VerboseDiagnosticsEnabled();
        const auto bitmapStartedAt = profile ? fasticc::QueryPerformanceTicks() : 0;
        // Build the replacement texture before touching the currently visible
        // image.  PDF navigation and the zoom-detail upgrade both arrive from an
        // asynchronous worker; releasing bitmap_ first made a transient upload
        // failure (or a slow frame boundary) paint the gray canvas and exposed
        // the state change as a flash.
        EnsureRenderTarget();
        ID2D1Bitmap* replacementBitmap = nullptr;
        const auto prepared = std::find_if(pdfNeighborTextures_.begin(), pdfNeighborTextures_.end(),
            [&](const auto& texture) { return texture.bitmap && texture.image.lock() == image; });
        const HRESULT bitmapHr = prepared != pdfNeighborTextures_.end()
            ? prepared->bitmap.CopyTo(&replacementBitmap) : CreateBitmapForImage(*image, &replacementBitmap);
        const auto bitmapCreatedAt = profile ? fasticc::QueryPerformanceTicks() : 0;
        if (FAILED(bitmapHr) || !replacementBitmap) {
            SafeRelease(replacementBitmap);
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
            UpdateToolbarState();
            InvalidateImageViewport();
            return;
        }

        if (requestedPage) {
            if (fromCache) pdfRuntime_.CommitCachedPage(*requestedPage);
            else pdfRuntime_.CommitPageIndex(*requestedPage);
        }
        StorePdfPageCache(pdfRuntime_.PageIndex(), image);

        const std::uint32_t oldWidth = currentImage_ ? currentImage_->width : 0u;
        const bool keepRasterView = preserveView && oldWidth > 0u && !pdfRuntime_.Fit() && image->width > 0u;
        const float resolutionRatio = keepRasterView
            ? static_cast<float>(oldWidth) / static_cast<float>(image->width) : 1.0f;

        // A page request can complete while a zoom animation is still running.
        // Page navigation does not share the old page's anchor, so stop that
        // ticker before committing the new page; otherwise its next tick uses
        // stale image coordinates and moves the new page a second time.
        if (!preserveView && zoomAnimating_) {
            StopSmoothZoomTicker();
            zoomAnimating_ = false;
            zoomEaseInOut_ = false;
        }

        // Keep every scale participating in the transform in the same raster
        // coordinate space.  Updating only actualZoom_ used to discard a newer
        // wheel target (and an in-flight ease target), which caused the sharp
        // page to snap back as soon as it arrived.
        if (keepRasterView) {
            const auto scaleRasterRelative = [resolutionRatio](float value, float minimum, float maximum) {
                return std::clamp(value * resolutionRatio, minimum, maximum);
            };
            actualZoom_ = scaleRasterRelative(actualZoom_, 0.01f, 64.0f);
            zoomTarget_ = scaleRasterRelative(zoomTarget_, 0.01f, 64.0f);
            // pdfRuntime_.Zoom() is the scale for the current decoded raster.  Keep its
            // full transform range here; clamping to the UI's nominal 0.25
            // minimum would make a high-resolution replacement jump in size.
            pdfRuntime_.SetZoom(scaleRasterRelative(pdfRuntime_.Zoom(), 0.01f, 64.0f));
            if (zoomAnimating_ || zoomEaseInOut_) {
                zoomAnimStartScale_ = scaleRasterRelative(zoomAnimStartScale_, 0.01f, 64.0f);
                zoomAnimTargetScale_ = scaleRasterRelative(zoomAnimTargetScale_, 0.01f, 64.0f);
            }
            // The anchor is an image-pixel coordinate.  The new raster has more
            // pixels for the same PDF point, so move the anchor into that space.
            const float safeRatio = std::max(0.0001f, resolutionRatio);
            zoomAnchorImage_.x /= safeRatio;
            zoomAnchorImage_.y /= safeRatio;
        }

        currentImage_ = image;
        currentImageMatchesSource_ = true;
        ReleaseCurrentImagePresentation();
        bitmap_ = replacementBitmap;
        replacementBitmap = nullptr;
        pdfRuntime_.SetDisplayedPreviewEdge(previewEdge ? previewEdge : std::max(image->width, image->height));
        if (placement) {
            ApplyPdfPagePlacement(*placement);
        } else if (keepRasterView) {
            fitMode_ = false;
            // Pan is in screen pixels and therefore remains unchanged while the
            // raster scale is converted above.
            if (!PdfContinuousView()) ClampPan();
        } else if (pdfRuntime_.Fit()) {
            fitMode_ = true; actualZoom_ = 1.0f; zoomTarget_ = 1.0f; pdfRuntime_.SetZoom(1.0f);
            panX_ = panY_ = 0.0f;
        } else {
            // Navigation may switch from a high-resolution current page to a
            // low-resolution prefetched neighbor. Convert the raw raster scale
            // by the page-width ratio so the new page keeps the same on-screen
            // size instead of visibly shrinking while its texture is replaced.
            const float pageRasterRatio = oldWidth > 0u && image->width > 0u
                ? static_cast<float>(oldWidth) / static_cast<float>(image->width) : 1.0f;
            pdfRuntime_.SetZoom(std::clamp(pdfRuntime_.Zoom() * pageRasterRatio, 0.01f, 64.0f));
            fitMode_ = false; actualZoom_ = pdfRuntime_.Zoom(); zoomTarget_ = actualZoom_;
            panX_ = panY_ = 0.0f;
            zoomAnchorImage_ = D2D1::Point2F();
            zoomAnchorScreen_ = D2D1::Point2F();
            if (actualZoom_ <= FitScale()) SetPdfFitTransform();
        }
        if (pdfSearchRecenterPending_) {
            const auto* match = pdfRuntime_.CurrentSearchMatch();
            if (!match || match->pageIndex == pdfRuntime_.PageIndex()) {
                pdfSearchRecenterPending_ = false;
                CenterCurrentPdfSearchMatchOnViewport();
            }
        }
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
        firstDrawPending_ = true;
        imageReadyQpc_ = fasticc::QueryPerformanceTicks();
        if (profile) {
            const double ticksPerMs = static_cast<double>(qpcFrequency_.QuadPart) / 1000.0;
            fasticc::AppendDiagnosticLogVerbose(L"PDF_PAGE_ACCEPT",
                L"pageZero=" + std::to_wstring(pdfRuntime_.PageIndex()) +
                L" image=" + std::to_wstring(reinterpret_cast<std::uintptr_t>(currentImage_.get())) +
                L" d2dBitmapCreateMs=" + std::to_wstring(ticksPerMs > 0
                    ? (bitmapCreatedAt - bitmapStartedAt) / ticksPerMs : 0.0) +
                L" qpc=" + std::to_wstring(imageReadyQpc_));
        }
        if (ocrOverlay_.IsDocumentMode()) {
            // Keep the extracted-text page aligned with the PDF page shown on
            // the left without moving keyboard focus away from the viewer.
            ocrOverlay_.FocusDocumentPage(pdfRuntime_.PageIndex(), false);
        }
        QueuePdfNavigationPrefetch(!preserveView && previewEdge ? previewEdge : PdfNavigationPreviewEdge());
        if (preserveView) SchedulePdfRegionSettleCheck(40u);
        UpdateTitle(); UpdateToolbarState(); InvalidateImageViewport();
    }

    std::uint32_t PdfNavigationBasePage() const noexcept {
        if (pdfPageScrubbing_) return pdfPageScrubTargetPage_;
        if (pdfRuntime_.QueuedPageRequest()) return pdfRuntime_.QueuedPageRequest()->pageIndex;
        if (pdfRuntime_.PendingPageIndex()) return *pdfRuntime_.PendingPageIndex();
        return pdfRuntime_.PageIndex();
    }

    void ClearPdfRegionTile(bool cancelInFlight = true) noexcept {
        pdfRegionTile_ = {};
        if (hwnd_) KillTimer(hwnd_, kPdfRegionSettleTimerId);
        if (cancelInFlight) {
            if (pdfRegionCancel_) pdfRegionCancel_->store(true, std::memory_order_relaxed);
            pdfRegionCancel_.reset();
            ++pdfRegionRequestGeneration_;
            pdfRuntime_.Async().Cancel(fasticc::PdfAsyncKind::PageRegion);
        }
    }

    void SchedulePdfRegionSettleCheck(UINT delayMs = 90u) noexcept {
        if (!hwnd_ || !pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive() ||
            pdfRuntime_.Spread() || pdfRuntime_.Fit()) {
            return;
        }
        KillTimer(hwnd_, kPdfRegionSettleTimerId);
        SetTimer(hwnd_, kPdfRegionSettleTimerId, delayMs, nullptr);
    }

    void DrawPdfRegionOverlay(const D2D1_RECT_F& pageRect) {
        if (!renderTarget_ || !pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive() ||
            pdfRuntime_.Spread() || pdfRuntime_.Fit()) {
            return;
        }
        if (!pdfRegionTile_.bitmap ||
            pdfRegionTile_.documentGeneration != pdfRuntime_.Generation() ||
            pdfRegionTile_.pageIndex != pdfRuntime_.PageIndex()) {
            return;
        }
        const float pageW = pageRect.right - pageRect.left;
        const float pageH = pageRect.bottom - pageRect.top;
        if (!(pageW > 1.0f && pageH > 1.0f)) return;
        if (std::max(pageW, pageH) <= 4096.0f) return;
        D2D1_RECT_F tileDest = D2D1::RectF(
            pageRect.left + pdfRegionTile_.normLeft * pageW,
            pageRect.top + pdfRegionTile_.normTop * pageH,
            pageRect.left + pdfRegionTile_.normRight * pageW,
            pageRect.top + pdfRegionTile_.normBottom * pageH);
        if (!(tileDest.right > tileDest.left && tileDest.bottom > tileDest.top)) return;
        const D2D1_SIZE_U tileSize = pdfRegionTile_.bitmap->GetPixelSize();
        if (tileSize.width == 0u || tileSize.height == 0u) return;
        const D2D1_INTERPOLATION_MODE interp = ResolveD2dInterpolation(
            tileSize.width, tileSize.height, tileDest, false,
            IsInteractivePresentation() || pdfRuntime_.ZoomScrubbing());
        renderTarget_->PushAxisAlignedClip(pageRect, D2D1_ANTIALIAS_MODE_ALIASED);
        DrawBitmapScaled(pdfRegionTile_.bitmap.Get(), tileDest, 1.0f, interp);
        renderTarget_->PopAxisAlignedClip();
    }

    void MaybeRequestPdfHighZoomRegion() {
        if (shuttingDown_.load(std::memory_order_acquire)) return;
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive() ||
            pdfRuntime_.Spread() || pdfRuntime_.Fit() || pdfRuntime_.PageBusy() ||
            !currentImage_ || !bitmap_ || !pdfRuntime_.Session() ||
            zoomAnimating_ || panning_ || pdfRuntime_.ZoomScrubbing()) {
            return;
        }
        const D2D1_RECT_F destination = DestinationRect();
        const float pageW = destination.right - destination.left;
        const float pageH = destination.bottom - destination.top;
        const float displayedEdge = std::max(pageW, pageH);
        if (displayedEdge <= 4096.0f || !(pageW > 1.0f && pageH > 1.0f)) {
            if (pdfRegionTile_.bitmap || pdfRegionCancel_) ClearPdfRegionTile(true);
            return;
        }
        const RECT canvasRect = ActiveImageViewportRect();
        const float visLeft = std::max(destination.left, static_cast<float>(canvasRect.left));
        const float visTop = std::max(destination.top, static_cast<float>(canvasRect.top));
        const float visRight = std::min(destination.right, static_cast<float>(canvasRect.right));
        const float visBottom = std::min(destination.bottom, static_cast<float>(canvasRect.bottom));
        if (!(visRight > visLeft && visBottom > visTop)) return;

        const std::uint32_t pageIndex = pdfRuntime_.PageIndex();
        const std::uint64_t generation = pdfRuntime_.Generation();
        const float vNormL = std::clamp((visLeft - destination.left) / pageW, 0.0f, 1.0f);
        const float vNormT = std::clamp((visTop - destination.top) / pageH, 0.0f, 1.0f);
        const float vNormR = std::clamp((visRight - destination.left) / pageW, 0.0f, 1.0f);
        const float vNormB = std::clamp((visBottom - destination.top) / pageH, 0.0f, 1.0f);

        if (pdfRegionTile_.bitmap &&
            pdfRegionTile_.documentGeneration == generation &&
            pdfRegionTile_.pageIndex == pageIndex &&
            pdfRegionTile_.image &&
            pdfRegionTile_.normLeft <= vNormL + 0.0005f &&
            pdfRegionTile_.normTop <= vNormT + 0.0005f &&
            pdfRegionTile_.normRight >= vNormR - 0.0005f &&
            pdfRegionTile_.normBottom >= vNormB - 0.0005f) {
            const float tileNormW = std::max(1e-6f, pdfRegionTile_.normRight - pdfRegionTile_.normLeft);
            const float tileNormH = std::max(1e-6f, pdfRegionTile_.normBottom - pdfRegionTile_.normTop);
            const float tilePxPerPageX = static_cast<float>(pdfRegionTile_.image->width) / tileNormW;
            const float tilePxPerPageY = static_cast<float>(pdfRegionTile_.image->height) / tileNormH;
            if (tilePxPerPageX >= pageW * 0.85f && tilePxPerPageY >= pageH * 0.85f) {
                return;
            }
        }

        const float canvasW = static_cast<float>(std::max<LONG>(1, canvasRect.right - canvasRect.left));
        const float canvasH = static_cast<float>(std::max<LONG>(1, canvasRect.bottom - canvasRect.top));
        const float overscanPxX = std::max(canvasW * 0.15f, 32.0f);
        const float overscanPxY = std::max(canvasH * 0.15f, 32.0f);
        const float reqLeft = std::max(destination.left, visLeft - overscanPxX);
        const float reqTop = std::max(destination.top, visTop - overscanPxY);
        const float reqRight = std::min(destination.right, visRight + overscanPxX);
        const float reqBottom = std::min(destination.bottom, visBottom + overscanPxY);
        if (!(reqRight > reqLeft && reqBottom > reqTop)) return;

        const float normLeft = std::clamp((reqLeft - destination.left) / pageW, 0.0f, 1.0f);
        const float normTop = std::clamp((reqTop - destination.top) / pageH, 0.0f, 1.0f);
        const float normRight = std::clamp((reqRight - destination.left) / pageW, 0.0f, 1.0f);
        const float normBottom = std::clamp((reqBottom - destination.top) / pageH, 0.0f, 1.0f);
        if (!(normRight - normLeft > 0.0001f && normBottom - normTop > 0.0001f)) return;

        double targetW = std::max(64.0, std::ceil((reqRight - reqLeft) * 1.05));
        double targetH = std::max(64.0, std::ceil((reqBottom - reqTop) * 1.05));
        const double longest = std::max(targetW, targetH);
        if (longest > 4096.0) {
            const double scale = 4096.0 / longest;
            targetW = std::max(1.0, std::floor(targetW * scale));
            targetH = std::max(1.0, std::floor(targetH * scale));
        }
        const std::uint32_t outW = static_cast<std::uint32_t>(std::clamp(targetW, 1.0, 4096.0));
        const std::uint32_t outH = static_cast<std::uint32_t>(std::clamp(targetH, 1.0, 4096.0));
        if (!ArmOwnerCompletionTimer()) return;

        if (pdfRegionCancel_) pdfRegionCancel_->store(true, std::memory_order_relaxed);
        pdfRegionCancel_ = std::make_shared<std::atomic<bool>>(false);
        const auto cancel = pdfRegionCancel_;
        const std::uint64_t opGen = ++pdfRegionRequestGeneration_;
        const auto session = pdfRuntime_.Session();
        const auto openedIdentity = pdfRuntime_.DocumentIdentity();
        const std::wstring path = pdfRuntime_.Document().path;
        fasticc::PdfPageDescriptor pageDesc{};
        if (pageIndex < pdfRuntime_.Document().pages.size()) {
            pageDesc = pdfRuntime_.Document().pages[pageIndex];
        }
        const fasticc::UiAsyncTicket ticket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::PageRegion, path, opGen);
        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back([this, generation, opGen, ticket, path, pageIndex,
                    normLeft, normTop, normRight, normBottom, outW, outH, pageDesc,
                    session, cancel, openedIdentity]() mutable {
                try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    auto result = std::make_unique<PdfAsyncResult>();
                    result->kind = fasticc::PdfAsyncKind::PageRegion;
                    result->generation = generation;
                    result->ticket = ticket;
                    result->operationGeneration = opGen;
                    result->path = path;
                    result->pageIndex = pageIndex;
                    result->normLeft = normLeft;
                    result->normTop = normTop;
                    result->normRight = normRight;
                    result->normBottom = normBottom;
                    const auto identityBefore = QueryFileIdentity(
                        path, fasticc::FileIdentityQuerySite::DecodeBefore);
                    if (!identityBefore.valid ||
                        (openedIdentity.valid && !SameFileIdentity(identityBefore, openedIdentity))) {
                        return;
                    }
                    fasticc::PdfPageDescriptor desc = pageDesc;
                    if (!desc.Valid() && session) {
                        std::wstring err;
                        session->PageDescriptor(pageIndex, desc, err, cancel.get(), true);
                    }
                    if (desc.Valid()) {
                        result->regionSpec = fasticc::PdfPageRegionSpec{
                            normLeft * desc.widthDip,
                            normTop * desc.heightDip,
                            (normRight - normLeft) * desc.widthDip,
                            (normBottom - normTop) * desc.heightDip,
                            outW,
                            outH};
                        if (session && result->regionSpec.Valid()) {
                            session->RenderPreviewRegion(
                                pageIndex, result->regionSpec, result->image, result->error, cancel.get(), true);
                        }
                    }
                    const auto identityAfter = QueryFileIdentity(
                        path, fasticc::FileIdentityQuerySite::DecodeAfter);
                    if (!SameFileIdentity(identityBefore, identityAfter)) {
                        return;
                    }
                    result->identity = identityAfter;
                    if (cancel && cancel->load(std::memory_order_relaxed)) return;
                    if (result->image && pdfRuntime_.Async().CanCommit(fasticc::PdfAsyncKind::PageRegion, ticket)) {
                        PublishPdfOwnerResult(std::move(result));
                    }
                } catch (...) {}
            });
        } catch (...) {}
    }

    void MaybeUpgradePdfPreviewForZoom() {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive() || pdfRuntime_.PageBusy() || pdfRuntime_.Fit() ||
            !currentImage_ || !bitmap_ || !pdfRuntime_.Session()) return;
        const D2D1_RECT_F destination = DestinationRect();
        const float displayedEdge = std::max(destination.right - destination.left,
            destination.bottom - destination.top);
        const std::uint32_t wanted = static_cast<std::uint32_t>(std::clamp(
            std::ceil(displayedEdge * 1.15f), 2200.0f, 4096.0f));
        if (wanted > pdfRuntime_.DisplayedPreviewEdge() + pdfRuntime_.DisplayedPreviewEdge() / 4u) {
            RequestPdfPage(pdfRuntime_.PageIndex(), wanted, true);
        }
        if (displayedEdge > 4096.0f) {
            MaybeRequestPdfHighZoomRegion();
        } else if (pdfRegionTile_.bitmap || pdfRegionCancel_) {
            ClearPdfRegionTile(true);
        }
    }

    void RecordPdfPageTerminalFailure(std::uint64_t generation) noexcept {
        auto recorded = pdfPageTerminalFailure_.load(std::memory_order_acquire);
        while (recorded < generation && !pdfPageTerminalFailure_.compare_exchange_weak(
                recorded, generation, std::memory_order_acq_rel)) {}
    }

    bool PublishPdfPageResult(std::unique_ptr<PdfAsyncResult> result,
        const std::function<bool(std::uintptr_t)>& postOverride = {}) {
        if (!result || shuttingDown_.load(std::memory_order_acquire) ||
            !pdfRuntime_.Async().CanCommit(fasticc::PdfAsyncKind::PagePreview, result->ticket)) return false;
        const auto operationGeneration = result->operationGeneration;
        const auto publication = pdfExportMailbox_.PublishRetained(std::move(result),
            [this, &postOverride](std::uintptr_t id) {
                if (postOverride) return postOverride(id);
                return hwnd_ && IsWindow(hwnd_) && PostMessageW(
                    hwnd_, kMessagePdfReady, 2u, static_cast<LPARAM>(id)) != FALSE;
            });
        if (publication.id == 0u) RecordPdfPageTerminalFailure(operationGeneration);
        return publication.posted;
    }

    void HandlePdfPageTerminal(std::uint64_t operationGeneration) {
        if (operationGeneration == 0u || !pdfRuntime_.DocumentActive() || !pdfRuntime_.PageBusy() ||
            operationGeneration != pdfRuntime_.PageRequestGeneration()) return;
        const auto completion = pdfRuntime_.FinishPageRequest(pdfRuntime_.PageIndex());
        CancelOverlayLeasesOfKindWithRequestId(fasticc::OverlayLeaseKind::PdfAction, operationGeneration);
        if (completion.queued) {
            const auto request = *completion.queued;
            RequestPdfPage(request.pageIndex, request.previewEdge, request.preserveView, request.placement);
        }
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void RequestPdfPage(std::uint32_t pageIndex, std::uint32_t previewEdge = 2200u,
        bool preserveView = false, std::optional<fasticc::PdfPagePlacement> placement = {}) {
        if (!pdfRuntime_.DocumentActive() || pageIndex >= pdfRuntime_.Document().PageCount() || !pdfRuntime_.Session() || shuttingDown_.load()) return;
        if (!placement && !preserveView && pdfRuntime_.Spread())
            pageIndex = std::min(pageIndex, pdfRuntime_.ReadingLastPage());
        if (!preserveView && !pdfPageScrubbing_ && pageIndex != pdfRuntime_.PageIndex()) {
            StartPdfScrollIndicator(pageIndex);
        }
        if (!preserveView && previewEdge == 2200u) previewEdge = PdfNavigationPreviewEdge();
        previewEdge = std::clamp<std::uint32_t>(previewEdge, 512u, 4096u);
        const auto openedIdentity = pdfRuntime_.DocumentIdentity();
        const auto currentSnapshot = CachedFolderIdentity(pdfRuntime_.Document().path);
        if (currentSnapshot.valid && openedIdentity.valid &&
                !SameFileIdentity(currentSnapshot, openedIdentity)) {
            const auto path = pdfRuntime_.Document().path;
            InvalidateCachedPath(path);
            EnterPdfDocument(path, pageIndex);
            return;
        }
        const bool knownCurrent = SameFileIdentity(currentSnapshot, openedIdentity);
        if (knownCurrent) {
            auto cached = FindPdfPageCache(pageIndex);
            if (cached && fasticc::PdfSessionRuntime::PageImageMeetsPreview(*cached, previewEdge,
                    pdfRuntime_.Document().pages[pageIndex])) {
                DisplayPdfPageImage(cached, preserveView, previewEdge, placement, pageIndex, true);
                return;
            }
        }

        if (pdfRuntime_.PageBusy()) {
            pdfRuntime_.QueuePageRequest(PdfPageRequestState{pageIndex, previewEdge, preserveView, placement});
            BeginOverlayLease(fasticc::OverlayLeaseKind::PdfAction, pdfRuntime_.Generation(), L"正在切换到 PDF 第 " + std::to_wstring(pageIndex + 1u) + L" 页…");
            UpdateToolbarState();
            return;
        }
        if (!placement && knownCurrent && pageIndex == pdfRuntime_.PageIndex() && currentImage_ && bitmap_ && !preserveView &&
                fasticc::PdfSessionRuntime::PageImageMeetsPreview(*currentImage_, previewEdge,
                    pdfRuntime_.Document().pages[pageIndex])) return;
        if (knownCurrent && pageIndex == pdfRuntime_.PageIndex() && preserveView && previewEdge <= pdfRuntime_.DisplayedPreviewEdge()) return;
        if (!ArmOwnerCompletionTimer()) return;
        // Adjacent-page prefetch shares the previous page token. Cancel it before
        // foreground navigation so a speculative render cannot block the requested page.
        const auto pageWork = pdfRuntime_.BeginPageRequest(pageIndex, placement);
        const auto cancel = pageWork.cancel;
        const auto session = pdfRuntime_.Session();
        const std::uint64_t generation = pdfRuntime_.Generation();
        const std::uint64_t operationGeneration = pageWork.operationGeneration;
        const std::wstring path = pdfRuntime_.Document().path;
        const fasticc::UiAsyncTicket ticket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::PagePreview, path, operationGeneration);
        BeginOverlayLease(fasticc::OverlayLeaseKind::PdfAction, operationGeneration, L"正在渲染 PDF 第 " + std::to_wstring(pageIndex + 1u) + L" 页…");
        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back([this, generation, operationGeneration, ticket, path, pageIndex,
                    previewEdge, preserveView, session, cancel, openedIdentity]() {
                try {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                auto result = std::make_unique<PdfAsyncResult>();
                result->kind = fasticc::PdfAsyncKind::PagePreview;
                result->generation = generation;
                result->ticket = ticket;
                result->operationGeneration = operationGeneration;
                result->path = path;
                result->pageIndex = pageIndex;
                result->previewEdge = previewEdge;
                result->preserveView = preserveView;
                const auto identityBefore = QueryFileIdentity(
                    path, fasticc::FileIdentityQuerySite::DecodeBefore);
                result->sourceIdentityChanged = identityBefore.valid && openedIdentity.valid &&
                    !SameFileIdentity(identityBefore, openedIdentity);
                if (!identityBefore.valid || result->sourceIdentityChanged)
                    result->error = L"PDF 文件状态已变化，无法复用旧页面";
                fasticc::PdfPageDescriptor descriptor{};
                if (result->error.empty() && session) session->PageDescriptor(
                    pageIndex, descriptor, result->error, cancel.get(), true);
                if (descriptor.Valid()) result->pageDescriptors.emplace_back(pageIndex, descriptor);
                if (result->error.empty() && session)
                    session->RenderPreview(
                        pageIndex, previewEdge, result->image, result->error, cancel.get(), true);
                const auto identityAfter = QueryFileIdentity(
                    path, fasticc::FileIdentityQuerySite::DecodeAfter);
                if (!SameFileIdentity(identityBefore, identityAfter)) {
                    result->sourceIdentityChanged = identityBefore.valid && identityAfter.valid;
                    result->image.reset();
                    result->error = result->sourceIdentityChanged
                        ? L"PDF 渲染期间文件状态已变化" : L"无法确认 PDF 文件状态，请重新打开";
                } else {
                    result->identity = identityAfter;
                }
                if (cancel && cancel->load(std::memory_order_relaxed)) result->cancelled = true;
                PublishPdfPageResult(std::move(result));
                } catch (...) {
                    RecordPdfPageTerminalFailure(operationGeneration);
                }
            });
        } catch (...) {
            pdfRuntime_.AbortPageRequestStart(); CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
        }
        UpdateToolbarState(); InvalidateImageViewport();
    }

    void SignalControlledPdfOpenQueuedForTest() {
        if (!ControlledGuiValidationMode()) return;
        wchar_t name[512]{};
        const DWORD length = GetEnvironmentVariableW(L"QIEWER_PDF_TEST_OPEN_POSTED_EVENT",
            name, static_cast<DWORD>(std::size(name)));
        if (length == 0u || length >= std::size(name)) return;
        HANDLE event = OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
        if (event) { SetEvent(event); CloseHandle(event); }
    }

    void EnterPdfDocument(const std::wstring& path, std::uint32_t initialPage = 0u) {
        if (path.empty() || !fasticc::IsPdfDocumentPath(path) || shuttingDown_.load()) return;
        if (pdfRuntime_.DocumentActive() && !SamePath(pdfRuntime_.Document().path, path) &&
            pdfRuntime_.HasUnsavedColorChange() && !ConfirmSaveOrDiscardEdits()) {
            return;
        }
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动 PDF 打开结果通知", fasticc::UiToastKind::WarningOrError);
            return;
        }
        if (pdfRuntime_.DocumentActive()) {
            ExitPdfDocument(!SamePath(pdfRuntime_.Document().path, path));
        }
        CancelPendingForegroundPresentation();
        CancelPdfAsyncOperations();
        if (advancedPreviewHost_.AdvancedActive()) ExitAdvancedPreview(false);
        if (editWorkspaceRuntime_.Active()) return;
        normalThumbnailBrowserState_.visible = false;
        normalThumbnailBrowserState_.closing = false;
        normalThumbnailBrowserState_.transitionStartedAt = 0u;
        normalThumbnailBrowserState_.hoverItem.reset();
        normalThumbnailFocusedItem_.reset();
        normalThumbnailBrowserState_.selectedPath.clear();
        CloseThumbnailPopupPanels(false);
        HideThumbnailSearchEdit();
        ClearPdfThumbnailCache();
        BeginToolbarContentTransition();

        const std::uint64_t generation = pdfRuntime_.BeginDocumentOpen(path, initialPage);
        pdfScrollIndicatorActive_ = false;
        pdfScrollIndicatorStartedAt_ = 0u;
        pdfScrollIndicatorLastActivityAt_ = 0u;
        pdfScrollIndicatorHovered_ = false;
        pdfScrollIndicatorPointerKnown_ = false;
        BeginOverlayLease(fasticc::OverlayLeaseKind::PdfAction, generation, L"正在打开 PDF…");
        const std::uint32_t initialPreviewEdge = PdfNavigationPreviewEdge();
        const fasticc::UiAsyncTicket ticket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::OpenDocument, path, generation);
        const auto cancel = pdfRuntime_.OpenCancel();
        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back([this, generation, ticket, path, initialPage,
                    initialPreviewEdge, cancel]() {
                try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    auto result = std::make_unique<PdfAsyncResult>();
                    result->kind = fasticc::PdfAsyncKind::OpenDocument;
                    result->generation = generation;
                    result->ticket = ticket;
                    result->path = path;
                    result->previewEdge = initialPreviewEdge;
                    const FileIdentityRecord identityBefore = QueryFileIdentity(
                        path, fasticc::FileIdentityQuerySite::DecodeBefore);
                    if (identityBefore.valid) folderBrowse_.AcceptFolderPathPolicy(identityBefore.logicalPathKey);
                    result->session = fasticc::PdfDocumentSession::Open(path, result->error, cancel.get());
                    if (result->session && result->session->PageCount() > 0u) {
                        // Text availability is resolved on demand by SearchPdfTextLayer.
                        // Avoid making PDF open wait on a complete text-filter probe.
                        result->hasText = true;
                        result->document.path = path;
                        result->document.pages.resize(result->session->PageCount());
                        auto inactive = pdfRuntime_.PeekInactiveRecord(path, identityBefore);
                        const bool matchingReturn = inactive && initialPage == 0u &&
                            inactive->pageCount == result->session->PageCount() &&
                            inactive->pageIndex < result->session->PageCount();
                        result->restoreViewFromInactive = matchingReturn;
                        const auto selectedPage = matchingReturn ? inactive->pageIndex : initialPage;
                        result->pageIndex = std::min(selectedPage, result->session->PageCount() - 1u);
                        std::shared_ptr<DecodedImage> candidateCachedImage;
                        if (matchingReturn) {
                            const auto found = inactive->pages.find(result->pageIndex);
                            if (found != inactive->pages.end()) candidateCachedImage = found->second.image;
                            if (candidateCachedImage) result->bookmarkRasterWidth = candidateCachedImage->width;
                        }
                        fasticc::PdfPageDescriptor descriptor{};
                        if (result->session->PageDescriptor(
                                result->pageIndex, descriptor, result->error, cancel.get(), true)) {
                            result->document.pages[result->pageIndex] = descriptor;
                            result->pageDescriptors.emplace_back(result->pageIndex, descriptor);
                        }
                        if (result->error.empty()) {
                            if (candidateCachedImage &&
                                fasticc::PdfSessionRuntime::PageImageMeetsPreview(*candidateCachedImage, result->previewEdge, descriptor)) {
                                result->image = candidateCachedImage;
                                result->reusedFromInactive = true;
                                fasticc::AppendDiagnosticLog(
                                    L"PDF_RETURN_REUSE",
                                    L"action=reuse_cached_page path=" + path +
                                    L" page=" + std::to_wstring(result->pageIndex));
                            } else {
                                result->session->RenderPreview(result->pageIndex, result->previewEdge,
                                    result->image, result->error, cancel.get(), true);
                                if (candidateCachedImage) {
                                    fasticc::AppendDiagnosticLog(
                                        L"PDF_RETURN_REUSE",
                                        L"action=render_upgrade path=" + path +
                                        L" page=" + std::to_wstring(result->pageIndex));
                                }
                            }
                        }
                    }
                    const FileIdentityRecord identityAfter = QueryFileIdentity(
                        path, fasticc::FileIdentityQuerySite::DecodeAfter);
                    if (identityBefore.valid && identityAfter.valid && SameFileIdentity(identityBefore, identityAfter)) {
                        result->identity = identityAfter;
                    } else if (identityBefore.valid || identityAfter.valid || result->reusedFromInactive) {
                        result->image.reset();
                        result->identityVerificationUnavailable = !identityBefore.valid || !identityAfter.valid;
                        result->error = result->identityVerificationUnavailable
                            ? L"无法确认 PDF 文件状态，请重新打开。" : L"PDF 文件在打开期间发生变化，请重新打开。";
                        pdfRuntime_.InvalidateInactiveRecord(path);
                    }
                    if (cancel && cancel->load(std::memory_order_relaxed)) result->cancelled = true;
                    if (!shuttingDown_.load()) {
                        pdfRuntime_.Async().DeliverIfCurrent(fasticc::PdfAsyncKind::OpenDocument,
                            ticket, [this, &result, generation]() {
                                // A successful post does not transfer ownership to
                                // an HWND: destruction can discard the queued message.
                                // Reuse the existing PDF completion mailbox so the
                                // joined-producer shutdown also releases this backend.
                                const auto publication = pdfExportMailbox_.PublishRetained(std::move(result),
                                    [this](std::uintptr_t id) {
                                        const bool posted = hwnd_ && IsWindow(hwnd_) && PostMessageW(
                                            hwnd_, kMessagePdfReady, 2u, static_cast<LPARAM>(id));
                                        if (posted) SignalControlledPdfOpenQueuedForTest();
                                        return posted;
                                    });
                                if (publication.id == 0u) RecordPdfOpenTerminal(generation);
                                return publication.id != 0u;
                            });
                    }
                } catch (...) {
                    if (!shuttingDown_.load() &&
                        pdfRuntime_.Async().CanCommit(fasticc::PdfAsyncKind::OpenDocument, ticket))
                        RecordPdfOpenTerminal(generation);
                }
            });
        } catch (...) {
            pdfRuntime_.FailDocumentOpen(); CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
        }
        LayoutToolbarButtons(); UpdateToolbarState(); InvalidateImageViewport();
    }

    void RecordPdfOpenTerminal(std::uint64_t generation) noexcept {
        auto recorded = pdfOpenTerminalFailure_.load(std::memory_order_acquire);
        while (recorded < generation && !pdfOpenTerminalFailure_.compare_exchange_weak(
                recorded, generation, std::memory_order_acq_rel)) {}
    }

    void HandlePdfOpenTerminal(std::uint64_t generation) {
        if (generation == 0u || generation != pdfRuntime_.Generation() ||
            !pdfRuntime_.DocumentActive() || pdfRuntime_.Session()) return;
        pdfRuntime_.FailDocumentOpen();
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
        LayoutToolbarButtons();
        UpdateToolbarState();
        ShowToast(L"PDF 打开任务中断，请重试", fasticc::UiToastKind::WarningOrError);
        InvalidateImageViewport();
    }

    void SendPdfPagesToPhotoshop(std::vector<std::uint32_t> selected) {
        if (!pdfRuntime_.DocumentActive() || !pdfRuntime_.PageSelectionActive() || pdfRuntime_.PhotoshopBusy() || !pdfRuntime_.Session() || selected.empty()) return;
        if (pdfRuntime_.ColorConvertBusy()) {
            ShowToast(L"正在转换 PDF 图片色彩模式，请稍候");
            return;
        }
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动 PDF 发送结果通知", fasticc::UiToastKind::WarningOrError);
            return;
        }
        std::wstring photoshop = settings_.staticImageEditorExecutable;
        if (!IsPhotoshopExecutable(photoshop) || GetFileAttributesW(photoshop.c_str()) == INVALID_FILE_ATTRIBUTES) photoshop.clear();
        const std::wstring path = pdfRuntime_.Document().path;
        const std::uint64_t generation = pdfRuntime_.Generation();
        const std::uint64_t operationGeneration = pdfRuntime_.AdvancePhotoshopGeneration();
        const fasticc::UiAsyncTicket ticket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::PhotoshopSend, path, operationGeneration);
        // Stop low-resolution gallery work before starting selected-page 300 DPI
        // exports. The visible cache remains on screen while export runs.
        pdfRuntime_.CancelGalleryOperation();
        pdfRuntime_.AdvanceGalleryGeneration();
        pdfRuntime_.SetThumbnailBatchBusy(false);
        pdfRuntime_.ResetPhotoshopCancel();
        const auto cancel = pdfRuntime_.PhotoshopCancel();
        const auto session = pdfRuntime_.Session();
        pdfRuntime_.SetPhotoshopBusy(true);
        pdfRuntime_.SetPhotoshopCompleted(0u); pdfRuntime_.SetPhotoshopTotal(selected.size());
        BeginOverlayLease(fasticc::OverlayLeaseKind::PdfAction, operationGeneration, L"正在准备发送 0 / " + std::to_wstring(selected.size()) + L" 页…");
        ReapAuxiliaryThreads();
        pdfFileActionsInFlight_.fetch_add(1u, std::memory_order_acq_rel);
        try {
            auxiliaryThreads_.emplace_back([this, generation, operationGeneration, ticket, path, selected,
                    photoshop, session, cancel]() mutable {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                auto result = std::make_unique<PdfAsyncResult>();
                result->kind = fasticc::PdfAsyncKind::PhotoshopSend;
                result->generation = generation;
                result->ticket = ticket;
                result->operationGeneration = operationGeneration;
                result->path = path;
                std::wstring resolvedPhotoshop = photoshop;
                if (resolvedPhotoshop.empty())
                    resolvedPhotoshop = fasticc::DetectInstalledEditors([cancel]{ return cancel && cancel->load(std::memory_order_relaxed); }).photoshop;
                std::filesystem::path directory;
                if (cancel && cancel->load(std::memory_order_relaxed)) {
                    result->cancelled = true;
                } else if (resolvedPhotoshop.empty()) {
                    result->error = L"未检测到 Adobe Photoshop";
                } else {
                    std::array<wchar_t, MAX_PATH + 1> temp{};
                    const DWORD n = GetTempPathW(static_cast<DWORD>(temp.size()), temp.data());
                    std::filesystem::path root = n > 0 && n < temp.size() ? std::filesystem::path(temp.data()) : std::filesystem::temp_directory_path();
                    root /= L"Qiewer"; root /= L"PdfPhotoshop";
                    directory = root / CreateUniqueTempToken();
                    result->tempDirectory = directory.wstring();
                    std::error_code ec; std::filesystem::create_directories(directory, ec);
                    std::vector<std::pair<std::uint32_t, std::wstring>> jobs;
                    const std::wstring stem = std::filesystem::path(path).stem().wstring();
                    for (const auto page : selected) {
                        wchar_t pageText[16]{}; swprintf_s(pageText, L"%03u", page + 1u);
                        jobs.emplace_back(page, (directory / (stem + L"_Page_" + pageText + L".png")).wstring());
                    }
                    std::wstring error;
                    const bool rendered = session && session->RenderPagesPng(jobs, 300u, error, cancel.get(),
                        [this, generation, operationGeneration, ticket, path](std::size_t completed, std::size_t total) {
                            if (shuttingDown_.load()) return;
                            auto progress = std::make_unique<PdfAsyncResult>();
                            progress->kind = fasticc::PdfAsyncKind::PhotoshopSend;
                            progress->generation = generation;
                            progress->ticket = ticket;
                            progress->operationGeneration = operationGeneration;
                            progress->path = path;
                            progress->completed = completed; progress->total = total;
                            PublishPdfOwnerResult(std::move(progress), true);
                        });
                    if (!rendered) {
                        result->cancelled = cancel && cancel->load(std::memory_order_relaxed);
                        result->error = error;
                    } else {
                        for (const auto& job : jobs) {
                            if (cancel && cancel->load(std::memory_order_relaxed)) { result->cancelled = true; break; }
                            if (!fasticc::LaunchEditor(hwnd_, resolvedPhotoshop, job.second)) {
                                result->error = L"Photoshop 打开页面失败"; break;
                            }
                            result->outputPaths.push_back(job.second);
                        }
                    }
                }
                // A directory name/age is not ownership evidence. A worker can
                // terminate without returning its creator identity; retain these
                // files rather than recursively deleting unknown objects.
                if (!result->tempDirectory.empty()) {
                    fasticc::AppendDiagnosticLogVerbose(L"PDF_EXPORT_RETAINED", result->tempDirectory);
                    if (!result->error.empty() || result->cancelled)
                        result->error += L"；暂存保留供检查：" + result->tempDirectory;
                }
                PublishPdfOwnerResult(std::move(result));
                pdfFileActionsInFlight_.fetch_sub(1u, std::memory_order_acq_rel);
            });
        } catch (...) {
            pdfFileActionsInFlight_.fetch_sub(1u, std::memory_order_acq_rel);
            pdfRuntime_.SetPhotoshopBusy(false); CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
        }
        UpdateToolbarState(); InvalidateImageViewport();
    }

    void SendAllPdfPagesToPhotoshop() {
        if (!pdfRuntime_.DocumentActive() || !pdfRuntime_.Session() || pdfRuntime_.Document().PageCount() == 0u) return;
        std::vector<std::uint32_t> pages;
        pages.reserve(pdfRuntime_.Document().PageCount());
        for (std::uint32_t i = 0u; i < pdfRuntime_.Document().PageCount(); ++i) pages.push_back(i);
        SendPdfPagesToPhotoshop(std::move(pages));
    }

    void SendSelectedPdfPagesToPhotoshop() {
        if (!pdfRuntime_.DocumentActive() || !pdfRuntime_.Session() || pdfRuntime_.PageSelection().empty()) return;
        std::vector<std::uint32_t> selected;
        for (std::uint32_t i = 0u; i < pdfRuntime_.PageSelection().size(); ++i) {
            if (pdfRuntime_.PageSelection()[i]) selected.push_back(i);
        }
        if (selected.empty()) {
            ShowToast(L"请先勾选要发送到 Photoshop 的页面");
            return;
        }
        SendPdfPagesToPhotoshop(std::move(selected));
    }

    bool PickPdfExportFolder(std::wstring& folder) {
        folder.clear();
        IFileOpenDialog* dialog = nullptr;
        HRESULT hr = CoCreateInstance(
            CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog));
        if (FAILED(hr) || !dialog) return false;
        DWORD options = 0u;
        if (SUCCEEDED(dialog->GetOptions(&options))) {
            dialog->SetOptions(options | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        }
        dialog->SetTitle(L"选择 PDF 图片导出文件夹");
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

    void ExportPdfPagesInternal(std::vector<std::uint32_t> pages) {
        if (!pdfRuntime_.DocumentActive() || pdfRuntime_.ExportBusy() || !pdfRuntime_.Session() || pages.empty()) return;
        if (pdfRuntime_.ColorConvertBusy()) {
            ShowToast(L"正在转换 PDF 图片色彩模式，请稍候");
            return;
        }
        std::wstring targetFolder;
        if (!PickPdfExportFolder(targetFolder)) return;
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动 PDF 导出结果通知", fasticc::UiToastKind::WarningOrError);
            return;
        }

        const std::wstring path = pdfRuntime_.Document().path;
        const std::wstring stem = std::filesystem::path(path).stem().wstring();
        std::filesystem::path subfolder = std::filesystem::path(targetFolder) / stem;
        std::error_code ec;
        std::filesystem::create_directories(subfolder, ec);
        if (ec) {
            ShowToast(L"无法创建导出文件夹: " + subfolder.wstring(), fasticc::UiToastKind::WarningOrError);
            return;
        }

        const std::uint64_t generation = pdfRuntime_.Generation();
        const std::uint64_t operationGeneration = pdfRuntime_.AdvanceExportGeneration();
        const fasticc::UiAsyncTicket ticket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::ExportPages, path, operationGeneration);
        pdfRuntime_.ResetExportCancel();
        const auto cancel = pdfRuntime_.ExportCancel();
        const auto session = pdfRuntime_.Session();
        pdfRuntime_.SetExportBusy(true);
        pdfRuntime_.SetExportCompleted(0u);
        pdfRuntime_.SetExportTotal(pages.size());
        BeginOverlayLease(fasticc::OverlayLeaseKind::PdfAction, operationGeneration, L"正在导出 PDF 图片 0 / " + std::to_wstring(pages.size()) + L" 页…");

        ReapAuxiliaryThreads();
        pdfFileActionsInFlight_.fetch_add(1u, std::memory_order_acq_rel);
        try {
            auxiliaryThreads_.emplace_back([this, generation, operationGeneration, ticket, path, pages,
                    subfolder, session, cancel]() mutable {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                auto result = std::make_unique<PdfAsyncResult>();
                result->kind = fasticc::PdfAsyncKind::ExportPages;
                result->generation = generation;
                result->ticket = ticket;
                result->operationGeneration = operationGeneration;
                result->path = path;

                if (cancel && cancel->load(std::memory_order_relaxed)) {
                    result->cancelled = true;
                } else {
                    result->total = pages.size();
                    result->outputPaths.reserve(pages.size());
                    for (const auto page : pages) {
                        if (cancel && cancel->load(std::memory_order_relaxed)) break;
                        const std::wstring suffix = L"_" + std::to_wstring(page + 1u);
                        // Naming is a hint only; both backends enforce no-overwrite
                        // at the actual commit, including a competitor arriving now.
                        std::wstring output = BuildUniqueEditedPath(subfolder.wstring(), path,
                            suffix.c_str(), L".png");
                        std::wstring error;
                        if (!session || !session->RenderPng(page, output, 300u, error, cancel.get())) {
                            result->error = L"第 " + std::to_wstring(page + 1u) + L" 页（" + output + L"）：" +
                                (error.empty() ? L"导出 PDF 页面失败。" : error);
                            break;
                        }
                        result->outputPaths.push_back(std::move(output));
                        result->completed = result->outputPaths.size();
                        if (!shuttingDown_.load()) {
                            auto progress = std::make_unique<PdfAsyncResult>();
                            progress->kind = fasticc::PdfAsyncKind::ExportPages;
                            progress->generation = generation;
                            progress->ticket = ticket;
                            progress->operationGeneration = operationGeneration;
                            progress->path = path;
                            progress->completed = result->completed;
                            progress->total = result->total;
                            PublishPdfOwnerResult(std::move(progress), true);
                        }
                    }
                }
                if (cancel && cancel->load(std::memory_order_relaxed)) result->cancelled = true;
                for (const auto& output : result->outputPaths)
                    fasticc::AppendDiagnosticLogVerbose(L"PDF_EXPORT_COMMITTED", output);
                PublishPdfOwnerResult(std::move(result));
                pdfFileActionsInFlight_.fetch_sub(1u, std::memory_order_acq_rel);
            });
        } catch (...) {
            pdfFileActionsInFlight_.fetch_sub(1u, std::memory_order_acq_rel);
            pdfRuntime_.SetExportBusy(false); CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
        }
        UpdateToolbarState(); InvalidateImageViewport();
    }

    void ExportAllPdfPages() {
        if (!pdfRuntime_.DocumentActive() || !pdfRuntime_.Session() || pdfRuntime_.Document().PageCount() == 0u) return;
        std::vector<std::uint32_t> allPages;
        allPages.reserve(pdfRuntime_.Document().PageCount());
        for (std::uint32_t i = 0u; i < pdfRuntime_.Document().PageCount(); ++i) allPages.push_back(i);
        ExportPdfPagesInternal(std::move(allPages));
    }

    void ExportSelectedPdfPages() {
        if (!pdfRuntime_.DocumentActive() || !pdfRuntime_.Session() || pdfRuntime_.PageSelection().empty()) return;
        std::vector<std::uint32_t> selected;
        for (std::uint32_t i = 0u; i < pdfRuntime_.PageSelection().size(); ++i) {
            if (pdfRuntime_.PageSelection()[i]) selected.push_back(i);
        }
        if (selected.empty()) {
            ShowToast(L"请先勾选要导出的页面");
            return;
        }
        ExportPdfPagesInternal(std::move(selected));
    }

    void ShowPdfOcrMenu() {
        if (!pdfRuntime_.DocumentActive() || !pdfOcrButton_ || !IsWindow(pdfOcrButton_)) return;
        if (contextPopupWindow_ && IsWindowVisible(contextPopupWindow_) &&
            contextPopupOwnerButton_ == pdfOcrButton_) {
            CloseContextPopup();
            return;
        }
        std::vector<ContextPopupItem> items;
        items.push_back(ContextPopupItem{kPdfOcrEntireDocument, L"整个文档识别", pdfRuntime_.Document().PageCount() > 0u && !ocrBusy_, false});
        items.push_back(ContextPopupItem{kPdfOcrCurrentPage, L"单页内容识别", pdfRuntime_.Document().PageCount() > 0u && !ocrBusy_, false});
        items.push_back(ContextPopupItem{kPdfOcrSelectionBox, L"框选范围识别", pdfRuntime_.Document().PageCount() > 0u && !ocrBusy_, false});
        RECT button{};
        GetWindowRect(pdfOcrButton_, &button);
        ShowRoundedContextPopup(std::move(items), button.left, button.top, true, true);
        if (contextPopupWindow_) contextPopupOwnerButton_ = pdfOcrButton_;
    }

    void BeginPdfSelectionBoxOcr() {
        if ((!pdfRuntime_.DocumentActive() && !currentImage_) || ocrBusy_) return;
        if (pdfRuntime_.Spread()) ResetPdfZoomToFit();
        ocrBoxSelectionActive_ = true;
        ocrBoxDragging_ = false;
        ocrBoxStart_ = {};
        ocrBoxCurrent_ = {};
        SetCursor(LoadCursorW(nullptr, IDC_CROSS));
        ShowToast(L"请使用鼠标左键拖拽框选识别区域（按 ESC 取消）");
        InvalidateImageViewport();
    }

    void StartPdfEntireDocumentOcr() {
        if (!pdfRuntime_.DocumentActive() || !pdfRuntime_.Session() || pdfRuntime_.Document().PageCount() == 0u) return;
        std::wstring reason;
        if (!OperationAvailable(kOperationOcr, &reason)) {
            if (!reason.empty()) ShowToast(reason);
            return;
        }
        if (pdfRuntime_.Spread()) ResetPdfZoomToFit();
        CloseOcrWorkspace();
        fasticc::ocr::OcrConfiguration configuration;
        if (!EnsureOcrConfigured(configuration)) return;
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动 OCR 结果通知", fasticc::UiToastKind::WarningOrError);
            return;
        }
        if (!StartOcrWorkspace(L"正在识别 PDF 第 1 页…", L"PDF OCR 识别结果")) {
            ShowToast(L"无法打开 OCR 分栏", fasticc::UiToastKind::WarningOrError);
            return;
        }

        const std::wstring sourcePath = CurrentSourcePath();
        const auto pdfOcrSession = pdfRuntime_.Session();
        const std::uint32_t totalPages = pdfRuntime_.Document().PageCount();
        const std::uint64_t requestGeneration = ++ocrGeneration_;
        const std::uint64_t imageGeneration = ocrImageGeneration_.load(std::memory_order_acquire);
        const std::wstring ocrSourceIdentity = ToLower(std::filesystem::path(sourcePath).lexically_normal().wstring());
        const fasticc::UiAsyncTicket ocrTicket = ocrAsyncGate_.Begin(ocrSourceIdentity);
        ocrBusy_ = true;
        ocrRequestId_ = 0u;
        BeginOverlayLease(fasticc::OverlayLeaseKind::OcrProcessing, 1u, L"正在识别 PDF 第 1 / " + std::to_wstring(totalPages) + L" 页…");
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);

        ReapAuxiliaryThreads();
        try {
            auxiliaryThreads_.emplace_back(
                [this, requestGeneration, imageGeneration, ocrTicket, sourcePath, ocrSourceIdentity,
                 pdfOcrSession, totalPages, configuration = std::move(configuration)]() mutable {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    fasticc::ScopedTaskPriority taskPriority(fasticc::TaskPriority::Background);
                    const auto cancelled = [this, ocrTicket, requestGeneration, imageGeneration]() {
                        return ocrTicket.cancellation.IsCancelled() ||
                            shuttingDown_.load(std::memory_order_acquire) ||
                            requestGeneration != ocrGeneration_.load(std::memory_order_acquire) ||
                            imageGeneration != ocrImageGeneration_.load(std::memory_order_acquire);
                    };

                    try {
                        fasticc::ocr::OcrController pageController;

                        std::wstring fullDocumentText;
                        bool anySuccess = false;
                        std::wstring lastError;

                        for (std::uint32_t page = 0u; page < totalPages; ++page) {
                            if (cancelled()) break;
                            const std::wstring pageKey = ocrSourceIdentity + L"#page:" + std::to_wstring(page);
                            std::wstring pageText;
                            bool foundInCache = false;
                            {
                                std::lock_guard<std::mutex> lock(fullImageOcrCacheMutex_);
                                auto it = fullImageOcrCache_.find(pageKey);
                                if (it != fullImageOcrCache_.end() && it->second.imageGeneration == imageGeneration) {
                                    pageText = it->second.text;
                                    foundInCache = true;
                                }
                            }

                            if (!foundInCache && !cancelled()) {
                                std::shared_ptr<DecodedImage> renderedPage;
                                std::wstring renderErr;
                                pdfOcrSession->RenderPreview(page, 3200u, renderedPage, renderErr,
                                    fasticc::PdfCancellationProbe([cancelled]() { return cancelled(); }));

                                if (renderedPage && !cancelled()) {
                                    wchar_t tempDirectory[MAX_PATH + 1]{};
                                    const DWORD tempLength = GetTempPathW(static_cast<DWORD>(std::size(tempDirectory)), tempDirectory);
                                    if (tempLength > 0u && tempLength < std::size(tempDirectory)) {
                                        std::wstring tempJpg = (std::filesystem::path(tempDirectory) /
                                            (L"qiewer_ocr_doc_" + CreateUniqueTempToken() + L".jpg")).wstring();
                                        auto staged = std::make_shared<OcrStagedInputLease>();
                                        staged->path = tempJpg;
                                        HRESULT encodeHr = E_FAIL;
                                        {
                                            OcrImageEncoderScope encoder;
                                            const HRESULT factoryHr = CoCreateInstance(
                                                CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                                IID_PPV_ARGS(&encoder.factory));
                                            if (SUCCEEDED(factoryHr) && encoder.factory) {
                                                encodeHr = EncodeOcrStagedJpeg(*staged, *renderedPage,
                                                    86, encoder.factory);
                                                tempJpg = staged->path;
                                            } else {
                                                encodeHr = FAILED(factoryHr) ? factoryHr : E_FAIL;
                                            }
                                        }
                                        if (cancelled()) break;
                                        if (FAILED(encodeHr) || !staged->identity.valid ||
                                            !staged->identity.hasStableFileId || staged->identity.fileSize == 0u) {
                                            wchar_t code[32]{};
                                            swprintf_s(code, L"0x%08X", static_cast<unsigned>(
                                                FAILED(encodeHr) ? encodeHr : HRESULT_FROM_WIN32(ERROR_INVALID_DATA)));
                                            lastError = std::wstring(L"PDF OCR 临时图片创建或编码失败（") + code + L"）。";
                                            continue;
                                        }

                                        auto promise = std::make_shared<std::promise<fasticc::ocr::OcrResult>>();
                                        auto future = promise->get_future();
                                        const auto start = pageController.Start(
                                            {tempJpg, sourcePath, imageGeneration, false}, configuration,
                                            [promise, staged](std::uint64_t, fasticc::ocr::OcrRequestContext,
                                                      fasticc::ocr::OcrResult res) mutable {
                                                staged.reset();
                                                promise->set_value(std::move(res));
                                            });
                                        if (start != fasticc::ocr::OcrRequestStart::Started) {
                                            lastError = L"无法启动所选引擎的 OCR 请求。";
                                            continue;
                                        }
                                        staged.reset();
                                        while (future.wait_for(std::chrono::milliseconds(20)) != std::future_status::ready) {
                                            if (cancelled()) {
                                                pageController.Cancel();
                                                break;
                                            }
                                        }

                                        if (future.wait_for(std::chrono::milliseconds(0)) == std::future_status::ready) {
                                            fasticc::ocr::OcrResult ocrRes = future.get();
                                            if (ocrRes.success) {
                                                pageText = ocrRes.text.empty() ? L"未识别到文字。" : ocrRes.text;
                                                std::lock_guard<std::mutex> lock(fullImageOcrCacheMutex_);
                                                fullImageOcrCache_[pageKey] = FullImageOcrCacheEntry{pageText, imageGeneration};
                                            } else {
                                                lastError = ocrRes.errorMessage;
                                            }
                                        }
                                    }
                                }
                            }

                            if (!pageText.empty()) {
                                anySuccess = true;
                                if (!fullDocumentText.empty()) fullDocumentText += L"\r\n\r\n";
                                fullDocumentText += L"=== 第 " + std::to_wstring(page + 1u) + L" 页 ===\r\n" + pageText;
                            }
                        }

                        if (cancelled()) return;
                        auto message = std::make_unique<OcrAsyncResult>();
                        message->generation = requestGeneration;
                        message->ticket = ocrTicket;
                        message->imageGeneration = imageGeneration;
                        message->sourcePath = sourcePath;
                        message->sourceIsPdfPage = true;
                        message->entireDocument = true;
                        if (anySuccess) {
                            message->result.success = true;
                            message->result.text = fullDocumentText;
                        } else {
                            message->result.success = false;
                            message->result.errorMessage = lastError.empty() ? L"识别整篇文档失败。" : lastError;
                        }

                        PublishOcrResult(std::move(message));
                    } catch (...) {
                        RecordOcrTerminal(requestGeneration);
                    }
                });
        } catch (...) {
            ++ocrGeneration_;
            ocrBusy_ = false;
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::OcrProcessing);
            CloseOcrWorkspace();
            UpdateTitle();
            InvalidateRect(hwnd_, nullptr, FALSE);
            ShowCenteredMessageBox(hwnd_, L"无法启动整篇文档 OCR 任务。",
                L"OCR", MB_OK | MB_ICONWARNING);
        }
    }

    void HandlePdfReady(PdfAsyncResult* rawResult, bool progressOnly = false) {
        auto retireResult = [this](PdfAsyncResult* value) {
            if (!value) return;
            RetirePdfBackend(std::move(value->session));
            delete value;
        };
        std::unique_ptr<PdfAsyncResult, decltype(retireResult)> result(rawResult, retireResult);
        if (!result) return;
        progressOnly = progressOnly || result->progressOnly;
        if (result->generation != pdfRuntime_.Generation() ||
            !pdfRuntime_.Async().CanCommit(result->kind, result->ticket) ||
            !pdfRuntime_.DocumentActive() ||
            (!pdfRuntime_.Document().path.empty() && !SamePath(result->path, pdfRuntime_.Document().path))) return;
        if (progressOnly && (result->kind == fasticc::PdfAsyncKind::PhotoshopSend || result->kind == fasticc::PdfAsyncKind::ExportPages)) {
            if (result->kind == fasticc::PdfAsyncKind::PhotoshopSend) {
                if (result->operationGeneration != pdfRuntime_.PhotoshopGeneration()) return;
                pdfRuntime_.SetPhotoshopCompleted(result->completed); pdfRuntime_.SetPhotoshopTotal(result->total);
                BeginOverlayLease(fasticc::OverlayLeaseKind::PdfAction, result->operationGeneration, L"正在准备发送 " + std::to_wstring(result->completed) + L" / " + std::to_wstring(result->total) + L" 页…");
            } else if (result->kind == fasticc::PdfAsyncKind::ExportPages) {
                if (result->operationGeneration != pdfRuntime_.ExportGeneration()) return;
                pdfRuntime_.SetExportCompleted(result->completed); pdfRuntime_.SetExportTotal(result->total);
                BeginOverlayLease(fasticc::OverlayLeaseKind::PdfAction, result->operationGeneration, L"正在导出 PDF 图片 " + std::to_wstring(result->completed) + L" / " + std::to_wstring(result->total) + L" 页…");
            }
            InvalidateImageViewport(); return;
        }
        auto applyDescriptors = [this](const auto& descriptors) {
            pdfRuntime_.ApplyPageDescriptors(descriptors);
        };
        switch (result->kind) {
            case fasticc::PdfAsyncKind::OpenDocument: {
                if (!result->error.empty() || !result->session || result->document.PageCount() == 0u || !result->image) {
                    pdfRuntime_.FailDocumentOpen(); CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
                    LayoutToolbarButtons(); UpdateToolbarState();
                    ShowToast(result->error.empty() ? L"无法打开 PDF" : result->error, fasticc::UiToastKind::WarningOrError);
                    if (!result->identityVerificationUnavailable) LoadCurrent();
                    return;
                }
                const auto currentSnapshot = CachedFolderIdentity(result->path);
                if (currentSnapshot.valid && result->identity.valid &&
                        !SameFileIdentity(currentSnapshot, result->identity)) {
                    InvalidateCachedPath(result->path);
                    EnterPdfDocument(result->path, result->pageIndex);
                    return;
                }
                pdfRuntime_.CompleteDocumentOpen(std::move(result->session), std::move(result->document),
                    result->pageIndex, result->identity);
                applyDescriptors(result->pageDescriptors);

                std::uint32_t restoredPage = result->pageIndex;
                float restoredZoom = 1.0f;
                bool restoredFit = true;
                float restoredPanX = 0.0f, restoredPanY = 0.0f;
                if (!result->restoreViewFromInactive) pdfRuntime_.InvalidateInactiveRecord(result->path);
                const bool restored = result->restoreViewFromInactive && pdfRuntime_.RestoreInactiveDocument(
                    result->path, result->identity, pdfRuntime_.Document().PageCount(),
                    restoredPage, restoredZoom, restoredFit, restoredPanX, restoredPanY);

                if ((result->reusedFromInactive && !restored) ||
                    (restored && restoredPage != result->pageIndex)) {
                    pdfRuntime_.InvalidateInactiveRecord(result->path);
                    EnterPdfDocument(result->path, result->pageIndex);
                    return;
                }
                DisplayPdfPageImage(result->image, false, result->previewEdge);
                StartPdfScrollIndicator(pdfRuntime_.PageIndex());
                if (restored) {
                    if (!restoredFit && result->bookmarkRasterWidth != 0u && result->image->width != 0u)
                        restoredZoom *= static_cast<float>(result->bookmarkRasterWidth) / result->image->width;
                    pdfRuntime_.SetFit(restoredFit);
                    pdfRuntime_.SetZoom(restoredZoom);
                    fitMode_ = restoredFit;
                    actualZoom_ = restoredZoom;
                    zoomTarget_ = restoredZoom;
                    panX_ = restoredPanX;
                    panY_ = restoredPanY;
                    if (!restoredFit && restoredZoom <= FitScale()) SetPdfFitTransform();
                    else if (!PdfContinuousView()) ClampPan();
                }
                QueuePdfTextDocumentExtraction();
                QueuePdfImageColorProbe();
                LayoutToolbarButtons(); UpdateToolbarState(); return;
            }
            case fasticc::PdfAsyncKind::PagePreview: {
                if (result->operationGeneration != pdfRuntime_.PageRequestGeneration()) return;
                const auto currentSnapshot = CachedFolderIdentity(result->path);
                const auto openedIdentity = pdfRuntime_.DocumentIdentity();
                if (result->sourceIdentityChanged ||
                    (result->identity.valid && openedIdentity.valid &&
                        !SameFileIdentity(result->identity, openedIdentity)) ||
                    (currentSnapshot.valid && openedIdentity.valid &&
                        !SameFileIdentity(currentSnapshot, openedIdentity))) {
                    InvalidateCachedPath(result->path);
                    EnterPdfDocument(result->path, result->pageIndex);
                    return;
                }
                applyDescriptors(result->pageDescriptors);
                const auto completion = pdfRuntime_.FinishPageRequest(result->pageIndex);
                if (completion.queued) {
                    const PdfPageRequestState queued = *completion.queued;
                    RequestPdfPage(queued.pageIndex, queued.previewEdge, queued.preserveView, queued.placement);
                    return;
                }
                if (completion.expected && result->image && !result->cancelled) {
                    DisplayPdfPageImage(result->image, result->preserveView, result->previewEdge,
                        completion.placement, result->pageIndex);
                } else {
                    CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
                    if (completion.expected && !result->cancelled && !result->error.empty()) ShowToast(result->error, fasticc::UiToastKind::WarningOrError);
                    UpdateToolbarState(); InvalidateImageViewport();
                }
                return;
            }
            case fasticc::PdfAsyncKind::ThumbnailBatch:
                if (result->operationGeneration != pdfRuntime_.GalleryGeneration()) return;
                pdfRuntime_.SetThumbnailBatchBusy(false);
                if (!pdfRuntime_.PageSelectionActive()) return;
                applyDescriptors(result->pageDescriptors);
                for (auto& entry : result->thumbnails) {
                    if (!entry.second) continue;
                    const std::uint32_t pageIndex = entry.first;
                    pdfRuntime_.StoreThumbnailImage(pageIndex, std::move(entry.second));
                    QueuePdfThumbnailGpuPromotion(pageIndex);
                }
                pdfRuntime_.SetGalleryPrefetchPending(true);
                RefreshUiFeedbackTicker();
                InvalidateImageViewport(); return;
            case fasticc::PdfAsyncKind::PhotoshopSend:
                if (result->operationGeneration != pdfRuntime_.PhotoshopGeneration()) return;
                pdfRuntime_.SetPhotoshopBusy(false); CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
                if (pdfRuntime_.PageSelectionActive()) {
                    ExitPdfPageSelectionImmediate();
                }
                {
                    std::wstring message = L"已发送 " + std::to_wstring(result->outputPaths.size()) + L" 页到 Photoshop";
                    if (result->cancelled) message += L"，已停止后续发送";
                    if (!result->error.empty()) message += L"；" + result->error;
                    ShowToast(message, (!result->cancelled && result->error.empty())
                        ? fasticc::UiToastKind::ActionSuccess : fasticc::UiToastKind::WarningOrError);
                }
                UpdateToolbarState(); InvalidateImageViewport(); return;
            case fasticc::PdfAsyncKind::ExportPages:
                if (result->operationGeneration != pdfRuntime_.ExportGeneration()) return;
                pdfRuntime_.SetExportBusy(false); CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
                if (pdfRuntime_.PageSelectionActive()) {
                    ExitPdfPageSelectionImmediate();
                }
                {
                    std::wstring message = L"已确认导出 " + std::to_wstring(result->outputPaths.size()) + L" 张图片";
                    if (result->cancelled) message += L"，已停止后续导出";
                    if (!result->error.empty()) message += L"；" + result->error;
                    if (!result->outputPaths.empty()) message += L"；最后输出：" + result->outputPaths.back();
                    ShowToast(message, (!result->cancelled && result->error.empty())
                        ? fasticc::UiToastKind::ActionSuccess : fasticc::UiToastKind::WarningOrError);
                }
                UpdateToolbarState(); InvalidateImageViewport(); return;
            case fasticc::PdfAsyncKind::TextSearch: {
                if (!result->searchQuery.empty()) {
                    if (!pdfRuntime_.CompleteSearch(result->searchGeneration, std::move(result->searchReport),
                            std::move(result->error), result->cancelled)) return;
                    if (!result->cancelled) NavigateToCurrentPdfSearchMatch();
                } else {
                    if (!pdfRuntime_.CompleteTextExtraction(result->searchGeneration, std::move(result->textPages),
                            result->hasText, std::move(result->error), result->cancelled)) return;
                }
                UpdateToolbarState();
                InvalidateImageViewport();
                return;
            }
            case fasticc::PdfAsyncKind::PageRegion: {
                if (!pdfRuntime_.DocumentActive() || pdfRuntime_.PageSelectionActive() ||
                    pdfRuntime_.Spread() || pdfRuntime_.Fit() ||
                    result->generation != pdfRuntime_.Generation() ||
                    result->operationGeneration != pdfRegionRequestGeneration_ ||
                    result->pageIndex != pdfRuntime_.PageIndex() ||
                    result->cancelled || !result->image) {
                    return;
                }
                const auto currentSnapshot = CachedFolderIdentity(result->path);
                const auto openedIdentity = pdfRuntime_.DocumentIdentity();
                if ((result->identity.valid && openedIdentity.valid &&
                        !SameFileIdentity(result->identity, openedIdentity)) ||
                    (currentSnapshot.valid && openedIdentity.valid &&
                        !SameFileIdentity(currentSnapshot, openedIdentity))) {
                    return;
                }
                EnsureRenderTarget();
                ID2D1Bitmap* tileBitmap = nullptr;
                if (SUCCEEDED(CreateBitmapForImage(*result->image, &tileBitmap)) && tileBitmap) {
                    pdfRegionTile_ = {};
                    pdfRegionTile_.documentGeneration = result->generation;
                    pdfRegionTile_.pageIndex = result->pageIndex;
                    pdfRegionTile_.normLeft = result->normLeft;
                    pdfRegionTile_.normTop = result->normTop;
                    pdfRegionTile_.normRight = result->normRight;
                    pdfRegionTile_.normBottom = result->normBottom;
                    pdfRegionTile_.image = std::move(result->image);
                    pdfRegionTile_.bitmap.Attach(tileBitmap);
                    InvalidateImageViewport();
                } else {
                    SafeRelease(tileBitmap);
                }
                return;
            }
            case fasticc::PdfAsyncKind::ColorProbe: {
                pdfRuntime_.CompleteColorProbe(
                    result->generation,
                    result->operationGeneration,
                    result->colorProbe.mode,
                    result->colorProbe.totalImages,
                    result->colorProbe.convertibleImages,
                    result->cancelled);
                UpdateToolbarState();
                InvalidateCurrentImageInfoArea();
                return;
            }
            case fasticc::PdfAsyncKind::ColorConvert: {
                if (result->generation != pdfRuntime_.Generation() ||
                    result->operationGeneration != pdfRuntime_.ColorGeneration()) {
                    return;
                }
                CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);
                if (result->cancelled || !result->error.empty() || !result->session || !result->image) {
                    pdfRuntime_.FailColorConvert(result->generation, result->operationGeneration);
                    if (!result->cancelled) {
                        ShowToast(result->error.empty() ? L"PDF 色彩模式转换失败" : result->error,
                            fasticc::UiToastKind::WarningOrError);
                    }
                    UpdateToolbarState();
                    InvalidateImageViewport();
                    return;
                }
                if (result->discardToOriginal) {
                    std::vector<std::shared_ptr<fasticc::PdfDocumentSession>> oldSessions;
                    std::vector<std::wstring> oldStaged;
                    pdfRuntime_.TakeAllBackendsAndStagedPaths(oldSessions, oldStaged);
                    RetirePdfBackend(std::move(oldSessions), std::move(oldStaged));
                    pdfRuntime_.DiscardStagedColorConversion(
                        std::move(result->session), std::move(result->document));
                    applyDescriptors(result->pageDescriptors);
                    ClearPdfThumbnailCache();
                    ClearPdfRegionTile(true);
                    pdfNeighborTextures_ = {};
                    DisplayPdfPageImage(result->image, true, result->previewEdge, {}, result->pageIndex);
                    dirty_ = false;
                    UpdateToolbarState();
                    UpdateTitle();
                    InvalidateCurrentImageInfoArea();
                    if (result->hasText) {
                        ShowToast(L"已撤销对 PDF 的色彩模式修改");
                    }
                    return;
                }
                std::wstring committedStaged = std::move(result->stagedPdfPath);
                result->stagedPdfPath.clear();
                if (!pdfRuntime_.CommitColorConversion(
                        result->generation,
                        result->operationGeneration,
                        committedStaged,
                        result->targetColorMode,
                        std::move(result->session),
                        std::move(result->document))) {
                    if (!committedStaged.empty()) {
                        DeleteFileW(committedStaged.c_str());
                    }
                    return;
                }
                applyDescriptors(result->pageDescriptors);
                ClearPdfThumbnailCache();
                ClearPdfRegionTile(true);
                pdfNeighborTextures_ = {};
                DisplayPdfPageImage(result->image, true, result->previewEdge, {}, result->pageIndex);
                dirty_ = true;
                UpdateToolbarState();
                UpdateTitle();
                InvalidateCurrentImageInfoArea();
                std::wstring message = L"已将 PDF 内 " +
                    std::to_wstring(result->colorConvert.convertedCount) +
                    L" 张图片转换为 " +
                    (result->targetColorMode == fasticc::PdfImageColorMode::Cmyk
                        ? L"CMYK（尚未保存）"
                        : L"RGB（尚未保存）");
                if (result->colorConvert.skippedTransparentCount > 0u) {
                    message += L"，已跳过 " +
                        std::to_wstring(result->colorConvert.skippedTransparentCount) +
                        L" 张含透明通道图片";
                }
                ShowToast(message, fasticc::UiToastKind::ActionSuccess);
                return;
            }
            case fasticc::PdfAsyncKind::PrefetchPage:
            case fasticc::PdfAsyncKind::FolderPreview:
                return;
        }
    }

    void EnterAdvancedPreview() {
        if (workspaceMode_ != WorkspaceMode::Normal || files_.empty() || currentIndex_ >= files_.size()) return;
        if (advancedPreviewActivationPending_ || modelRealtimeActivationPending_) return;
        const auto state = advancedPreviewHost_.ButtonState();
        if (!state.enabled || state.preferredMode == qiewer::preview::AdvancedPreviewMode::None) return;
        std::wstring error;
        if (!advancedPreviewHost_.EnsureSurface(ImageCanvasRect(), error)) {
            if (!error.empty()) ShowToast(error, fasticc::UiToastKind::WarningOrError);
            return;
        }
        const std::wstring path = files_[currentIndex_];
        if (!ArmOwnerCompletionTimer() ||
            !advancedPreviewHost_.RequestAdvanced(path, imageLoad_.CurrentGeneration(), state.preferredMode)) {
            FailAdvancedPreviewActivation(state.preferredMode, path, L"无法启动高级预览");
            return;
        }
        BeginToolbarContentTransition();
        advancedPreviewActivationPending_ = true;
        advancedPreviewPendingMode_ = state.preferredMode;
        imageLoad_.SetForegroundActive(true);
        BeginOverlayLease(fasticc::OverlayLeaseKind::ForegroundLoad, imageLoad_.CurrentGeneration(), L"正在加载高级预览…");
        RevealToolbarForAdvancedPreview();
        UpdateToolbarState();
        InvalidateImageViewport();
    }

    void ExitAdvancedPreview(bool restoreBrowse = true) {
        if (!advancedPreviewHost_.AdvancedActive()) return;
        const bool restoreHdrBrowse = restoreBrowse &&
            advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Hdr360;

        // Freeze only the OLD realtime-toolbar presentation. The logical preview
        // state is left immediately below, before any normal-toolbar layout/state
        // is committed, so ActiveWorkspaceSurface() cannot be torn between modes.
        const bool toolbarTransition = BeginToolbarContentTransition();
        advancedPreviewHost_.LeaveAdvanced(restoreHdrBrowse);
        advancedPreviewActivationPending_ = false;
        advancedPreviewPendingMode_ = qiewer::preview::AdvancedPreviewMode::None;
        advancedPreviewBrowsePending_ = false;
        advancedPreviewOrbiting_ = false;
        advancedPreviewLightOrbiting_ = false;
        advancedPreviewPanning_ = false;
        if (GetCapture() == hwnd_) ReleaseCapture();
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
        advancedPreviewToolbarHeldHidden_ = false;
        modelRealtimeActivationPending_ = false;
        modelRealtimeRequestIssued_ = false;
        pendingModelWheelDelta_ = 0.0f;
        pendingModelFocalDelta_ = 0.0f;
        pendingModelPanDx_ = pendingModelPanDy_ = 0.0f;
        pendingModelOrbitDx_ = pendingModelOrbitDy_ = 0.0f;
        pendingModelRollDelta_ = 0.0f;
        ResetModelViewRollHold();
        pendingModelLightOrbitDx_ = pendingModelLightOrbitDy_ = 0.0f;
        pendingModelPreviewCommand_.reset();

        const std::wstring currentPath = CurrentSourcePath();
        if (!currentPath.empty()) {
            const auto decision = qiewer::integration::DecideBrowseRoute(currentPath, false);
            if (decision.route == qiewer::integration::BrowseRoute::ModelPlaceholder) {
                modelStaticPreviewActive_ = true;
                StageCurrentModelRealtime();
            }
        }

        if (!currentImageMatchesSource_) {
            currentImage_.reset();
            ReleaseCurrentImagePresentation();
        }

        if (restoreHdrBrowse && !advancedPreviewHost_.Browse2DActive()) {
            DispatchDeferredAdvancedPreviewBrowse();
        }
        if (!toolbarTransition) SetToolbarAutoHideStateImmediate(false, false);
        LayoutToolbarButtons();
        UpdateToolbarState();
        SyncAdvancedPreviewToolbarOcclusion();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void ExecuteAdvancedPreviewCommand(qiewer::preview::PreviewCommand command) {
        const bool modelViewer = CurrentBrowseContentIsModel() &&
            (advancedPreviewHost_.ActiveMode() == qiewer::preview::AdvancedPreviewMode::Model3D ||
             modelStaticPreviewActive_ || modelRealtimeActivationPending_);
        if (modelViewer && (command == qiewer::preview::PreviewCommand::Exit ||
                            command == qiewer::preview::PreviewCommand::Open)) {
            return;
        }
        if (command == qiewer::preview::PreviewCommand::Open) {
            OpenDialog();
            return;
        }
        if (!advancedPreviewHost_.AdvancedActive()) {
            if (CurrentBrowseContentIsModel() && command != qiewer::preview::PreviewCommand::Exit) {
                ActivateModelRealtimeFromInteraction(command);
            }
            return;
        }
        if (command == qiewer::preview::PreviewCommand::Exit) {
            ExitAdvancedPreview();
            return;
        }
        FlushPendingModelOrbit();
        if (command == qiewer::preview::PreviewCommand::ToggleEnvironment) {
            if (!advancedPreviewHost_.HasEnvironment()) {
                const std::wstring path = CurrentSourcePath();
                if (!path.empty()) {
                    fasticc::AppendDiagnosticLog(L"MODEL_ENVIRONMENT", L"event=lookup");
                    advancedPreviewHost_.RequestEnvironment(path, imageLoad_.CurrentGeneration());
                }
                return;
            }
        }
        const auto effect = advancedPreviewHost_.Execute(command);
        if (command == qiewer::preview::PreviewCommand::ToggleEnvironment) {
            fasticc::AppendDiagnosticLog(L"MODEL_ENVIRONMENT",
                effect.redraw ? L"event=toggle-submitted" : L"event=toggle-unavailable");
        }
        if (effect.redraw) {
            // Keyboard and pointer commands share the same checked projection.
            // Do not disturb Model3D's independent auto-hide behavior.
            using Command = qiewer::preview::PreviewCommand;
            if (command == Command::ShapeSphere || command == Command::ShapePlane ||
                command == Command::ShapeCube || command == Command::ShapeCylinder ||
                command == Command::ToggleWireframe || command == Command::ToggleXRay ||
                command == Command::ToggleEnvironment || command == Command::ToggleHdr360) UpdateToolbarState();
            InvalidateImageViewport();
        }
    }

    void FailAdvancedPreviewActivation(qiewer::preview::AdvancedPreviewMode requestedMode,
            const std::wstring& path, const std::wstring& error) {
        if (advancedPreviewActivationPending_ || modelRealtimeActivationPending_) {
            imageLoad_.SetForegroundActive(false);
            CancelDelayedLoadOverlay();
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
        }
        advancedPreviewActivationPending_ = false;
        advancedPreviewPendingMode_ = qiewer::preview::AdvancedPreviewMode::None;
        modelRealtimeActivationPending_ = false;
        modelRealtimeRequestIssued_ = false;
        pendingModelWheelDelta_ = pendingModelFocalDelta_ = 0.0f;
        pendingModelPanDx_ = pendingModelPanDy_ = 0.0f;
        pendingModelOrbitDx_ = pendingModelOrbitDy_ = 0.0f;
        pendingModelRollDelta_ = 0.0f;
        ResetModelViewRollHold();
        pendingModelLightOrbitDx_ = pendingModelLightOrbitDy_ = 0.0f;
        pendingModelPreviewCommand_.reset();
        if (advancedPreviewMiddlePan_) {
            CancelPointerInteraction();
            EndPointerInteraction();
        }
        auto joinFallbackMessage = [&](const wchar_t* emptyMsg, const wchar_t* suffix) {
            if (error.empty()) return std::wstring(emptyMsg);
            std::wstring cleaned = error;
            while (!cleaned.empty() &&
                   (cleaned.back() == L' ' || cleaned.back() == L'\t' ||
                    cleaned.back() == L'\r' || cleaned.back() == L'\n' ||
                    cleaned.back() == L'。' || cleaned.back() == L'；' ||
                    cleaned.back() == L'，' || cleaned.back() == L'.' ||
                    cleaned.back() == L';')) {
                cleaned.pop_back();
            }
            return cleaned.empty() ? std::wstring(emptyMsg) : cleaned + suffix;
        };
        if (requestedMode == qiewer::preview::AdvancedPreviewMode::Hdr360 &&
            HasExtension(path, {L".exr", L".hdr", L".pic"})) {
            advancedPreviewHost_.LeaveAdvanced();
            SyncAdvancedPreviewToolbarOcclusion();
            ShowToast(joinFallbackMessage(L"高级预览失败，已回退二维预览", L"；已回退二维预览"),
                fasticc::UiToastKind::WarningOrError);
            DispatchDeferredAdvancedPreviewBrowse();
        } else if (requestedMode == qiewer::preview::AdvancedPreviewMode::Model3D &&
                   CurrentBrowseContentIsModel() && !currentImageMatchesSource_ &&
                   !modelCpuFallbackAttempted_ && !path.empty() &&
                   SamePath(path, CurrentSourcePath())) {
            modelCpuFallbackAttempted_ = true;
            modelStaticPreviewActive_ = true;
            ShowToast(joinFallbackMessage(L"实时 3D 不可用，已回退静态预览", L"；已回退静态预览"),
                fasticc::UiToastKind::WarningOrError);
            const UINT staticModelEdge = std::min<UINT>(1600u,
                std::max<UINT>(900u, ForegroundPreviewEdge()));
            QueueCurrentDecode(path, imageLoad_.CurrentGeneration(), staticModelEdge, false, true, false);
        } else {
            ShowToast(error.empty() ? L"无法完成高级预览，请重试" : error,
                fasticc::UiToastKind::WarningOrError);
        }
        FinalizeNormalThumbnailBrowserCloseIfReady(false);
        UpdateToolbarState();
        SyncAdvancedPreviewToolbarOcclusion();
        if (advancedPreviewHost_.AdvancedActive() && hwnd_) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else {
            InvalidateImageViewport();
        }
    }

    void DrainRetainedPreviewCompletion() {
        if (auto completion = advancedPreviewHost_.TakeRetainedWorkCompletion()) {
            HandleAdvancedPreviewCompletion(&*completion);
        }
    }

    void HandleAdvancedPreviewCompletion(fasticc::AdvancedPreviewHost::Completion* completion) {
        if (!completion) return;
        const std::uint64_t generation = imageLoad_.CurrentGeneration();
        const std::wstring path = CurrentSourcePath();
        // An EXR exact-target stage can survive the logical navigation change.
        // Its completion still carries the generation that originally scheduled
        // the speculative work, so intercept it before the normal generation
        // gate and convert the retained payload into the foreground cache-hit
        // presentation instead of discarding useful completed work.
        if (completion->kind == fasticc::AdvancedPreviewHost::CompletionKind::Browse2D &&
            completion->stageOnly && !path.empty() &&
            SamePath(completion->path, path) &&
            advancedPreviewHost_.CompletionSerialStillCurrent(*completion)) {
            fasticc::AppendDiagnosticLog(
                L"DEFERRED_2D_PREFETCH",
                L"event=handoff-complete success=" +
                    std::to_wstring(completion->success ? 1 : 0) +
                L" path=" + path);
            advancedPreviewBrowsePending_ = false;
            DispatchDeferredAdvancedPreviewBrowse();
            return;
        }
        if (completion->generation != generation || path.empty() || !SamePath(completion->path, path)) return;

        const auto snapshotIdentity = CachedFolderIdentity(path);
        if (!advancedPreviewHost_.CompletionStillCurrent(*completion, generation, path, snapshotIdentity)) {
            if (completion->kind == fasticc::AdvancedPreviewHost::CompletionKind::Browse2D) {
                if (!advancedPreviewHost_.CompletionSerialStillCurrent(*completion)) return;
                advancedPreviewBrowsePending_ = false;
                imageLoad_.SetForegroundActive(false);
                CancelDelayedLoadOverlay();
                CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
                if (snapshotIdentity.valid && completion->identity.valid &&
                    !SameFileIdentity(snapshotIdentity, completion->identity)) {
                    InvalidateCachedPath(path);
                    DispatchDeferredAdvancedPreviewBrowse();
                } else {
                    UpdateToolbarState();
                    SyncAdvancedPreviewToolbarOcclusion();
                    InvalidateImageViewport();
                }
            }
            return;
        }

        const auto kind = completion->kind;
        const auto requestedMode = completion->requestedMode;
        const bool success = completion->success;
        const bool stageOnly = completion->stageOnly;
        const std::wstring error = completion->error;
        const UINT sourceWidth = completion->sourceWidth != 0u ? completion->sourceWidth :
            static_cast<UINT>(std::max(0, completion->prepared.image.width));
        const UINT sourceHeight = completion->sourceHeight != 0u ? completion->sourceHeight :
            static_cast<UINT>(std::max(0, completion->prepared.image.height));
        const bool deferHdrBrowse2DPresent =
            kind == fasticc::AdvancedPreviewHost::CompletionKind::Browse2D &&
            !stageOnly && success && IsPreviewCoreHdrPath(path);
        const bool applied = advancedPreviewHost_.ApplyCompletion(
            *completion, generation, path, snapshotIdentity, !deferHdrBrowse2DPresent);
        if (applied && kind == fasticc::AdvancedPreviewHost::CompletionKind::Environment) {
            UpdateToolbarState();
        }
        if (kind == fasticc::AdvancedPreviewHost::CompletionKind::Probe) {
            // Probe only updates capability state. Folder browsing stays on the
            // static model preview; realtime activation is owned by first interaction.
        } else if (kind == fasticc::AdvancedPreviewHost::CompletionKind::Browse2D) {
            const bool browseViewportReady = completion->browseViewportReady;
            // A bounded HDR first frame is still part of the same foreground
            // request. Keep the decode fence/pending bit until the authoritative
            // viewport-quality completion arrives, but remove visual load chrome
            // as soon as real target pixels are committed.
            if (browseViewportReady) {
                advancedPreviewBrowsePending_ = false;
                imageLoad_.SetForegroundActive(false);
            }
            CancelDelayedLoadOverlay();
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
            if (!success || !applied) {
                if (!browseViewportReady) {
                    fasticc::AppendDiagnosticLogVerbose(
                        L"DEFERRED_2D_FIRST_FRAME",
                        L"result=discarded path=" + path);
                    return;
                }
                const ULONGLONG terminalElapsed = NavigationInputElapsedMs();
                navigationAwaitingNewFrame_ = false;
                navigationVisualAckPending_ = false;
                navigationTargetVisualAckPending_ = false;
                if (!navigationState_.fast && fastBrowseFeedbackSessionActive_) {
                    InvalidateFastBrowseFeedbackSession();
                }
                KillTimer(hwnd_, kNavigationFeedbackMissTimerId);
                navigationFeedbackMissSerial_ = 0u;
                navigationInputQpc_ = 0;
                navigationInputStartedAt_ = 0u;
                navigationSlaInputQpc_ = 0;
                fasticc::AppendDiagnosticLog(
                    L"NAV_FIRSTFRAME_TERMINAL",
                    L"result=failed elapsedMs=" + std::to_wstring(terminalElapsed) +
                    L" generation=" + std::to_wstring(generation) +
                    L" path=" + path);
                advancedPreviewHost_.HideSurface();
                SetErrorTitle(error.empty() ? L"无法加载二维预览" : error);
            } else {
                const ULONGLONG presentElapsed = NavigationInputElapsedMs();
                const bool firstTargetFrame = navigationAwaitingNewFrame_;
                if (firstTargetFrame) {
                    navigationAwaitingNewFrame_ = false;
                    RecordNavigationSlaMetric(
                        fasticc::PerformanceStage::NavigationFirstTarget,
                        navigationFirstTargetMetricRecorded_);
                    KillTimer(hwnd_, kNavigationFeedbackMissTimerId);
                    navigationFeedbackMissSerial_ = 0u;
                    if (!navigationState_.fast && fastBrowseFeedbackSessionActive_) {
                        InvalidateFastBrowseFeedbackSession();
                    }
                    navigationPresentedSerial_ = navigationActiveSerial_;
                    if (navigationVisualAckPending_) {
                        navigationVisualAckPending_ = false;
                        RecordNavigationSlaMetric(
                            fasticc::PerformanceStage::NavigationVisualAck,
                            navigationVisualAckMetricRecorded_);
                        fasticc::AppendDiagnosticLog(
                            L"NAV_VISUAL_ACK",
                            L"serial=" + std::to_wstring(navigationActiveSerial_) +
                            L" generation=" + std::to_wstring(generation) +
                            L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                            L" source=previewcore2d elapsedMs=" +
                                std::to_wstring(presentElapsed) +
                            L" awaitingTarget=0 path=" + path);
                    }
                    if (navigationTargetVisualAckPending_) {
                        navigationTargetVisualAckPending_ = false;
                        fasticc::AppendDiagnosticLog(
                            L"NAV_TARGET_VISUAL_ACK",
                            L"serial=" + std::to_wstring(navigationActiveSerial_) +
                            L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                            L" generation=" + std::to_wstring(generation) +
                            L" source=previewcore2d elapsedMs=" +
                                std::to_wstring(presentElapsed) +
                            L" path=" + path);
                    }
                    fasticc::AppendDiagnosticLog(
                        L"NAV_FIRST_PRESENT",
                        L"source=previewcore2d serial=" + std::to_wstring(navigationActiveSerial_) +
                        L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) + L" viewportReady=" +
                            std::to_wstring(browseViewportReady ? 1 : 0) +
                        L" elapsedMs=" + std::to_wstring(presentElapsed) +
                        L" generation=" + std::to_wstring(generation) +
                        L" path=" + path);
                }
                if (BrowseDiagEnabled()) {
                    fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                        L"event=preview2d_commit qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                        L" serial=" + std::to_wstring(navigationActiveSerial_) +
                        L" gen=" + std::to_wstring(generation) +
                        L" firstTarget=" + std::to_wstring(firstTargetFrame ? 1 : 0) +
                        L" viewportReady=" + std::to_wstring(browseViewportReady ? 1 : 0) +
                        L" srcW=" + std::to_wstring(sourceWidth) +
                        L" srcH=" + std::to_wstring(sourceHeight) +
                        L" path=" + path);
                }

                if (browseViewportReady) {
                    RecordNavigationSlaMetric(
                        fasticc::PerformanceStage::NavigationViewportReady,
                        navigationViewportReadyMetricRecorded_);
                    if (navigationInputQpc_ != 0) {
                        const std::int64_t nowQpc = fasticc::QueryPerformanceTicks();
                        if (nowQpc >= navigationInputQpc_) {
                            fasticc::PerformanceMetrics::Global().RecordTicks(
                                fasticc::PerformanceStage::NavigationDisplayLatency,
                                nowQpc - navigationInputQpc_);
                        }
                        navigationInputQpc_ = 0;
                    }
                    fasticc::AppendDiagnosticLogVerbose(
                        L"NAV_VIEWPORT_READY",
                        L"source=previewcore2d serial=" + std::to_wstring(navigationActiveSerial_) +
                        L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) + L" elapsedMs=" +
                            std::to_wstring(presentElapsed) +
                        L" generation=" + std::to_wstring(generation) +
                        L" path=" + path);
                    navigationInputStartedAt_ = 0u;
                    FinalizeExpiredNavigationFeedback();

                    // D3D PreviewCore commits do not pass through the parent's
                    // first-paint housekeeping path used by ordinary raster.
                    // Re-arm the existing settled prefetch timer here so an
                    // EXR/HDR/PIC can warm its next neighbour just like JPG/RAW.
                    if (!navigationState_.fast && navigationHeldKey_ == 0 &&
                        !windowMinimized_ && !imageCache_.IsViewportPrefetchPaused()) {
                        KillTimer(hwnd_, kBrowseExpandedPrefetchTimerId);
                        browseExpandedPrefetchDeferredByForeground_ = false;
                        SetTimer(hwnd_, kBrowseExpandedPrefetchTimerId, 16u, nullptr);
                    }
                }

                const FileIdentityRecord identity = completion->identity;
                displayedSourceIdentity_ = identity;
                displayedSourceIdentityPath_ = path;
                if (IsPreviewCoreHdrPath(path)) {
                    previewBrowseSourceSize_ = {static_cast<LONG>(sourceWidth), static_cast<LONG>(sourceHeight)};
                    if (previewBrowseViewGeneration_ != generation) {
                        previewBrowseViewGeneration_ = generation;
                        StopSmoothZoomTicker();
                        zoomAnimating_ = zoomEaseInOut_ = false;
                        actualZoom_ = zoomTarget_ = 1.0f;
                        panX_ = panY_ = 0.0f;
                        if (normalViewLockActive_ && CanToggleNormalViewLock()) {
                            ApplyNormalViewLockState(false);
                        } else {
                            const RECT canvas = ImageCanvasRect();
                            fitMode_ = settings_.autoFit || previewBrowseSourceSize_.cx > canvas.right - canvas.left ||
                                previewBrowseSourceSize_.cy > canvas.bottom - canvas.top;
                        }
                    }
                    if (deferHdrBrowse2DPresent) {
                        advancedPreviewHost_.PresentBrowse2DInRect(CurrentBrowse2DPresentationRect(), true);
                    }
                }
                RefreshCurrentImageFileInfo(&identity);
                BeginImagePresentationEpoch(
                    browseViewportReady
                        ? L"advanced-preview-browse2d"
                        : L"advanced-preview-browse2d-first-frame");
                UpdateTitle();
            }
        } else if (kind == fasticc::AdvancedPreviewHost::CompletionKind::Advanced) {
            if (stageOnly) {
                if (success && applied && modelRealtimeActivationPending_ && !modelRealtimeRequestIssued_)
                    ActivateModelRealtimeFromInteraction();
            } else if (!success || !applied) {
                FailAdvancedPreviewActivation(requestedMode, path, error);
                return;
            } else {
                advancedPreviewActivationPending_ = false;
                advancedPreviewPendingMode_ = qiewer::preview::AdvancedPreviewMode::None;
                imageLoad_.SetForegroundActive(false);
                CancelDelayedLoadOverlay();
                CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
                FinalizeModelRealtimeActivation();
            }
        } else if (kind == fasticc::AdvancedPreviewHost::CompletionKind::Environment) {
            fasticc::AppendDiagnosticLog(L"MODEL_ENVIRONMENT",
                std::wstring(completion->nearbyEnvironment ? L"event=nearby" : L"event=selected") +
                    (success && applied ? L" result=applied" : L" result=failed"));
            if (!success || !applied) {
                if (requestedMode == qiewer::preview::AdvancedPreviewMode::Model3D) {
                    if (!success && completion->nearbyEnvironment) {
                        ChoosePreviewEnvironmentFile();
                    } else {
                        const std::wstring message = error.empty() ? L"无法应用环境图。" : error;
                        MessageBoxW(hwnd_, message.c_str(), L"3D 环境光", MB_OK | MB_ICONINFORMATION);
                    }
                } else if (!error.empty()) {
                    ShowToast(error, fasticc::UiToastKind::WarningOrError);
                }
            }
        } else if (kind == fasticc::AdvancedPreviewHost::CompletionKind::Export) {
            ShowToast(success && applied ? L"PBR 导出完成" : (error.empty() ? L"PBR 导出失败" : error),
                (success && applied) ? fasticc::UiToastKind::ActionSuccess : fasticc::UiToastKind::WarningOrError);
        }
        FinalizeNormalThumbnailBrowserCloseIfReady(false);
        UpdateToolbarState();
        SyncAdvancedPreviewToolbarOcclusion();
        if (advancedPreviewHost_.AdvancedActive() && hwnd_) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        } else {
            InvalidateImageViewport();
        }
    }

    ULONGLONG NavigationInputElapsedMs() const noexcept {
        if (navigationInputStartedAt_ == 0u) return 0u;
        const ULONGLONG now = GetTickCount64();
        return now >= navigationInputStartedAt_ ? now - navigationInputStartedAt_ : 0u;
    }

    void RetirePreviewSurfaceRasterHandoffOnTerminal(const wchar_t* reason) {
        if (!previewSurfaceRasterHandoffPending_ && !retirePreviewSurfaceAfterRasterPaint_) return;
        previewSurfaceRasterHandoffPending_ = false;
        retirePreviewSurfaceAfterRasterPaint_ = false;
        advancedPreviewHost_.HideSurface();
        advancedPreviewHost_.SetParentOverlayOcclusions({});
        fasticc::AppendDiagnosticLogVerbose(
            L"PRESENTATION_BOUNDARY",
            L"owner=qiewer-raster action=retire-previewcore-on-terminal reason=" +
                std::wstring(reason ? reason : L"unknown") +
            L" path=" + CurrentSourcePath());
    }

    void RecordNavigationSlaMetric(
        fasticc::PerformanceStage stage,
        bool& recorded) noexcept {
        if (recorded || navigationSlaInputQpc_ == 0) return;
        const std::int64_t now = fasticc::QueryPerformanceTicks();
        if (now < navigationSlaInputQpc_) return;
        fasticc::PerformanceMetrics::Global().RecordTicks(
            stage, now - navigationSlaInputQpc_);
        recorded = true;
    }

    struct NavigationPrefetchHandoff {
        std::wstring path;
        std::uint64_t generation = 0u;
        std::uint64_t prefetchEpoch = 0u;
        ULONGLONG startedAt = 0u;
    };

    void ClearNavigationPrefetchHandoff() {
        navigationPrefetchHandoff_ = {};
    }

    void ArmNavigationPrefetchHandoff(
        const std::wstring& path,
        std::uint64_t generation,
        std::uint64_t prefetchEpoch) {
        navigationPrefetchHandoff_.path = path;
        navigationPrefetchHandoff_.generation = generation;
        navigationPrefetchHandoff_.prefetchEpoch = prefetchEpoch;
        navigationPrefetchHandoff_.startedAt = GetTickCount64();
    }

    bool NavigationPrefetchHandoffCurrent() {
        return navigationPrefetchHandoff_.generation != 0u &&
            navigationPrefetchHandoff_.generation == imageLoad_.CurrentGeneration() &&
            navigationPrefetchHandoff_.prefetchEpoch != 0u &&
            !navigationPrefetchHandoff_.path.empty() &&
            SamePath(navigationPrefetchHandoff_.path, CurrentSourcePath());
    }

    bool TryCommitNavigationPrefetchHandoff() {
        if (!NavigationPrefetchHandoffCurrent()) return false;
        const std::wstring path = navigationPrefetchHandoff_.path;
        FileIdentityRecord identity{};
        std::shared_ptr<DecodedImage> image = GetCachedViewportImage(path, &identity);
        if (!image) image = GetCachedAnimationBrowseImage(path, &identity);
        if (!image) image = GetCachedRasterFirstFrame(path, &identity);
        if (!image && IsRawExtension(path)) image = GetCachedRawFirstFrame(path, &identity);
        if (!image) return false;
        if (image->firstFrameOnly && currentImageMatchesSource_ && currentImage_ &&
            !navigationAwaitingNewFrame_ && SamePath(displayedSourceIdentityPath_, path) &&
            SameFileIdentity(displayedSourceIdentity_, identity) &&
            currentImage_->width >= image->width && currentImage_->height >= image->height) {
            // A cheap exact-target frame may have won this race. Do not replace
            // it with a smaller first frame or reset the user's view again.
            ClearNavigationPrefetchHandoff();
            const bool paintPending = fullyPaintedPresentationSerial_ != presentationSerial_;
            postPaintReleaseHandoffFencePending_ = paintPending;
            imageLoad_.SetForegroundActive(paintPending);
            if (!paintPending) imageCache_.NotifyPrefetchWorkers();
            ArmCurrentFullUpgrade(0u, ForegroundPreviewEdgeForPath(path));
            return true;
        }
        const ULONGLONG now = GetTickCount64();
        const ULONGLONG elapsed = navigationPrefetchHandoff_.startedAt != 0u &&
            now >= navigationPrefetchHandoff_.startedAt
            ? now - navigationPrefetchHandoff_.startedAt : 0u;
        if (BrowseDiagEnabled()) {
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=handoff_commit qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
                L" w=" + std::to_wstring(image->width) +
                L" h=" + std::to_wstring(image->height) +
                L" srcW=" + std::to_wstring(image->sourceWidth) +
                L" srcH=" + std::to_wstring(image->sourceHeight) +
                L" proxy=" + std::to_wstring(image->displayProxy ? 1 : 0) +
                L" firstFrame=" + std::to_wstring(image->firstFrameOnly ? 1 : 0) +
                L" rawPrev=" + std::to_wstring(image->fromRawPreview ? 1 : 0) +
                L" psdPrev=" + std::to_wstring(image->fromPsdPreview ? 1 : 0) +
                L" path=" + path);
        }
        ClearNavigationPrefetchHandoff();
        // Keep speculative workers fenced through the actual first paint. This
        // preserves the no-redecode handoff while preventing already-queued old
        // neighbours from competing with CPU/GPU presentation of the visible target.
        postPaintReleaseHandoffFencePending_ = true;
        imageLoad_.SetForegroundActive(true);
        ResetViewForNewImage(navigationState_.fast);
        DisplayLoadedImage(image, &identity);
        const bool presentationAccepted =
            (currentImageMatchesSource_ && SamePath(displayedSourceIdentityPath_, path)) ||
            IsCurrentPendingForeground();
        if (!presentationAccepted) {
            postPaintReleaseHandoffFencePending_ = false;
            imageLoad_.SetForegroundActive(false);
            imageCache_.NotifyPrefetchWorkers();
            RetireNormalThumbnailBrowserCloseForFailedTarget(path);
        }
        // Handoff is only a presentation ownership transfer. Native/detail
        // admission is resumed by the post-first-paint housekeeping message.
        fasticc::AppendDiagnosticLog(
            L"NAV_PREFETCH_HANDOFF",
            L"commit elapsedMs=" + std::to_wstring(elapsed) +
            L" size=" + std::to_wstring(image->width) + L"x" +
                std::to_wstring(image->height) +
            L" path=" + path);
        return true;
    }

    void ClearDecodeFailure() {
        decodeFailurePath_.clear();
        decodeFailureMessage_.clear();
        decodeFailureGeneration_ = 0u;
    }

    void SetDecodeFailure(const std::wstring& path, uint64_t generation, const std::wstring& message) {
        decodeFailurePath_ = path;
        decodeFailureGeneration_ = generation;
        decodeFailureMessage_ = message;
    }

    bool HasCurrentDecodeFailure() const {
        if (decodeFailureMessage_.empty() || decodeFailurePath_.empty() ||
            files_.empty() || currentIndex_ >= files_.size()) return false;
        return decodeFailureGeneration_ == imageLoad_.CurrentGeneration() &&
            SamePath(decodeFailurePath_, files_[currentIndex_]);
    }

    void LoadCurrent(
        bool finalTargetFastFallback = false,
        bool allowPrefetchHandoff = true,
        bool deferForegroundUntilTapSettle = false,
        bool allowPathologicalJpegTapDeferral = false) {
        NavigationUiTrace uiTrace(L"LoadCurrent", navigationActiveSerial_, imageLoad_.CurrentGeneration());
        pendingContextExport_ = {};
        ClearDecodeFailure();
        if (!navigationState_.fast) SyncNormalViewLockIfZoomModified();
        if (advancedPreviewHost_.Browse2DActive() &&
            (temporaryGroupRightTracking_ || edgeComparePreviewStartedAt_ != 0u)) {
            CancelPointerInteraction();
            StopEdgeComparePreviewAnimation();
            edgeComparePreviewZone_ = EdgeCompareDropZone::None;
            advancedPreviewHost_.PresentBrowse2DInRect({});
        }
        pdfRuntime_.SetCacheByteBudget(PdfCacheSoftQuotaBytes());
        advancedPreviewHost_.SetMaxRetained2DCpuBytes(AdvancedPreviewRetained2DSoftQuotaBytes());
        previewSurfaceRasterHandoffPending_ = false;
        retirePreviewSurfaceAfterRasterPaint_ = false;
        CancelPendingForegroundPresentation();
        CancelEditWorkspacePreparation();
        KillTimer(hwnd_, kZoomDetailDebounceTimerId);
        ResetBrowseWheelZoomGroup();
        KillTimer(hwnd_, kBrowseGpuHotRingWarmTimerId);
        KillTimer(hwnd_, kBrowseExpandedPrefetchTimerId);
        browseExpandedPrefetchDeferredByForeground_ = false;
        CancelPendingFullUpgrade();
        // The deferred prefetch belongs to the presentation that armed it.
        // Superseding navigation must not schedule around a stale centre.
        postPaintBrowsePrefetchPending_ = false;
        fastBrowseCachedQualityResult_.reset();
        // Navigation is an atomic presentation hand-off: keep the last complete
        // frame, including native large-image detail, until the target has a bitmap
        // ready. Pre-demoting here caused the visible image to shrink/flash black
        // during held-key browsing and also threw away useful decoded work.
        const bool continueFastNavigationOverlay = navigationState_.fast &&
            delayedLoadOverlayFastNavigation_ &&
            (delayedLoadOverlayTimerArmed_ || delayedLoadOverlayVisible_);
        if (!continueFastNavigationOverlay) CancelDelayedLoadOverlay();
        CancelForegroundLoadOverlays();
        const uint64_t generation = imageLoad_.AdvanceGeneration();
        settledProxyPromotionGeneration_ = 0u;
        settledProxyPromotionRequestedEdge_ = 0u;
        const std::wstring requestedPath = files_.empty() || currentIndex_ >= files_.size()
            ? std::wstring{} : files_[currentIndex_];
        ClearNavigationPrefetchHandoff();
        // Any old handoff fence belongs to the presentation being superseded.
        // The new target branch below establishes its own scheduling ownership.
        postPaintReleaseHandoffFencePending_ = false;
        const std::uint64_t targetPrefetchEpoch = imageCache_.CurrentPrefetchEpoch();
        const bool preserveTargetPrefetch =
            allowPrefetchHandoff && !requestedPath.empty() && !SequenceActive() &&
            !BenchmarkDirectNativeEnabled() &&
            ViewportPrefetchPolicy(requestedPath) &&
            imageCache_.IsBrowsePrefetchPathInFlight(
                LogicalCacheKey(requestedPath), targetPrefetchEpoch);
        if (preserveTargetPrefetch) {
            ArmNavigationPrefetchHandoff(requestedPath, generation, targetPrefetchEpoch);
        }

        // A completed ViewportReady target is already foreground-quality browse
        // data. Probe it before preempting speculative work: cancelling the whole
        // epoch here used to throw away still-useful N+/-1/N+/-2 decodes even
        // though this navigation could present entirely from cache.
        FileIdentityRecord navigationCachedIdentity{};
        std::shared_ptr<DecodedImage> navigationCachedViewport;
        if (!preserveTargetPrefetch && !requestedPath.empty() && !SequenceActive() &&
            !BenchmarkDirectNativeEnabled() && ViewportPrefetchPolicy(requestedPath)) {
            navigationCachedViewport =
                GetCachedViewportImage(requestedPath, &navigationCachedIdentity);
            if (navigationCachedViewport &&
                !RasterReadyForViewport(navigationCachedViewport)) {
                navigationCachedViewport.reset();
                navigationCachedIdentity = {};
            }
            if (!navigationCachedViewport) {
                navigationCachedViewport =
                    GetCachedAnimationBrowseImage(requestedPath, &navigationCachedIdentity);
            }
            if (!navigationCachedViewport) {
                navigationCachedViewport = GetCachedRasterFirstFrame(requestedPath, &navigationCachedIdentity);
            }
            if (!navigationCachedViewport && IsRawExtension(requestedPath)) {
                // RAW neighbour prefetch may already hold a trusted embedded
                // preview that is slightly below strict ViewportReady quality on
                // a 4K Fit canvas. Present those real target pixels immediately
                // instead of re-running RAW_FG from byte zero; post-first-paint
                // promotion owns the bounded quality replacement.
                navigationCachedViewport =
                    GetCachedRawFirstFrame(requestedPath, &navigationCachedIdentity);
                if (navigationCachedViewport) {
                    fasticc::AppendDiagnosticLog(
                        L"RAW_NAV_HANDOFF",
                        L"source=retained-preview viewportReady=0 edge=" +
                            std::to_wstring(std::max(
                                navigationCachedViewport->width,
                                navigationCachedViewport->height)) +
                        L" path=" + requestedPath);
                }
            }
            if (navigationCachedViewport && IsRawExtension(requestedPath) &&
                navigationCachedViewport->fromRawPreview) {
                if (!imageCache_.CanReuseRawPreview(
                        LogicalCacheKey(requestedPath),
                        navigationCachedIdentity,
                        RequiredRawPreviewEdge(*navigationCachedViewport))) {
                    navigationCachedViewport.reset();
                    navigationCachedIdentity = {};
                }
            }
        }
        if (BrowseDiagEnabled()) {
            const FileIdentityRecord diagId = CachedFolderIdentity(requestedPath);
            const LogicalPathKey diagKey = LogicalCacheKey(requestedPath);
            const bool hasGpu = imageCache_.HasGpuFrame(diagKey);
            const bool hasNativeGpu = imageCache_.HasNativeGpuFrame(diagKey);
            const bool isQueued = imageCache_.DiagIsPathQueued(diagKey, targetPrefetchEpoch);
            const bool isAnyInFlight = imageCache_.IsPrefetchPathAnyEpochInFlight(diagKey);
            std::wstring pfInFlight, pfQueued, cpuProbe;
            std::size_t pfQCount = 0u, pfFCount = 0u;
            imageCache_.DiagPrefetchSnapshot(pfInFlight, pfQueued, pfQCount, pfFCount);
            if (!navigationCachedViewport && !preserveTargetPrefetch) {
                imageCache_.DiagCpuCacheProbe(diagKey, diagId, cpuProbe);
            }
            const auto diagRoute = qiewer::integration::DecideBrowseRoute(requestedPath, navigationState_.fast).route;
            const wchar_t* routeStr =
                diagRoute == qiewer::integration::BrowseRoute::DeferredPreview2D ? L"preview2d" :
                (diagRoute == qiewer::integration::BrowseRoute::ModelPlaceholder ? L"model3d" :
                (fasticc::IsPdfDocumentPath(requestedPath) ? L"pdf" : L"raster"));
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=load_probe qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" gen=" + std::to_wstring(generation) +
                L" epoch=" + std::to_wstring(targetPrefetchEpoch) +
                L" fileSize=" + std::to_wstring(diagId.valid ? diagId.fileSize : 0ull) +
                L" idValid=" + std::to_wstring(diagId.valid ? 1 : 0) +
                L" preserveInFlight=" + std::to_wstring(preserveTargetPrefetch ? 1 : 0) +
                L" anyInFlight=" + std::to_wstring(isAnyInFlight ? 1 : 0) +
                L" queuedInPf=" + std::to_wstring(isQueued ? 1 : 0) +
                L" vpCacheHit=" + std::to_wstring(navigationCachedViewport ? 1 : 0) +
                L" gpuHit=" + std::to_wstring(hasGpu ? 1 : 0) +
                L" nativeGpuHit=" + std::to_wstring(hasNativeGpu ? 1 : 0) +
                L" cachedW=" + std::to_wstring(navigationCachedViewport ? navigationCachedViewport->width : 0u) +
                L" cachedH=" + std::to_wstring(navigationCachedViewport ? navigationCachedViewport->height : 0u) +
                L" cachedSrcW=" + std::to_wstring(navigationCachedViewport ? navigationCachedViewport->sourceWidth : 0u) +
                L" cachedSrcH=" + std::to_wstring(navigationCachedViewport ? navigationCachedViewport->sourceHeight : 0u) +
                L" cachedProxy=" + std::to_wstring(navigationCachedViewport && navigationCachedViewport->displayProxy ? 1 : 0) +
                L" cachedRawPrev=" + std::to_wstring(navigationCachedViewport && navigationCachedViewport->fromRawPreview ? 1 : 0) +
                L" cachedPsdPrev=" + std::to_wstring(navigationCachedViewport && navigationCachedViewport->fromPsdPreview ? 1 : 0) +
                L" cachedFirstFrame=" + std::to_wstring(navigationCachedViewport && navigationCachedViewport->firstFrameOnly ? 1 : 0) +
                L" fgActive=" + std::to_wstring(imageLoad_.IsForegroundActive() ? 1 : 0) +
                L" detailBlock=" + std::to_wstring(detailUpgradeBlocksPrefetch_.load(std::memory_order_acquire) ? 1 : 0) +
                L" upgInFlight=" + std::to_wstring(imageLoad_.UpgradeInFlightCount()) +
                L" upgQueued=" + std::to_wstring(imageLoad_.PendingUpgradeQueueCount()) +
                L" pfQCount=" + std::to_wstring(pfQCount) +
                L" pfFCount=" + std::to_wstring(pfFCount) +
                L" pfInFlight=" + (pfInFlight.empty() ? L"none" : pfInFlight) +
                L" pfQueued=" + (pfQueued.empty() ? L"none" : pfQueued) +
                L" cpuProbe=" + (cpuProbe.empty() ? L"n/a" : cpuProbe) +
                L" route=" + routeStr +
                L" path=" + requestedPath);
        }
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_REQUEST",
                L"serial=" + std::to_wstring(navigationActiveSerial_) +
                L" generation=" + std::to_wstring(generation) +
                L" index=" + std::to_wstring(currentIndex_) +
                L" path=" + requestedPath);
        }
        if (!pendingEditWorkspaceRequestPath_.empty() &&
            (requestedPath.empty() || !SamePath(FullPath(requestedPath), pendingEditWorkspaceRequestPath_))) {
            pendingEditWorkspaceRequestPath_.clear();
            quickEditAction_ = QuickEditAction::None;
        }
        PrepareToolbarForBrowseContent(requestedPath);
        UpdateTitle();
        advancedPreviewToolbarHeldHidden_ = false;
        modelRealtimeActivationPending_ = false;
        modelRealtimeRequestIssued_ = false;
        pendingModelWheelDelta_ = 0.0f;
        pendingModelFocalDelta_ = 0.0f;
        pendingModelPanDx_ = pendingModelPanDy_ = 0.0f;
        pendingModelOrbitDx_ = pendingModelOrbitDy_ = 0.0f;
        pendingModelRollDelta_ = 0.0f;
        ResetModelViewRollHold();
        pendingModelLightOrbitDx_ = pendingModelLightOrbitDy_ = 0.0f;
        pendingModelPreviewCommand_.reset();
        modelStaticPreviewActive_ = false;
        if (pdfRuntime_.DocumentActive() && !fasticc::IsPdfDocumentPath(requestedPath)) {
            ExitPdfDocument(true);
        }
        // Keep the previous complete presentation and its identity while the new
        // logical target loads. Edit paths are blocked by currentImageMatchesSource_.
        // The window title reflects the accepted logical target immediately.
        currentImageMatchesSource_ = false;
        InvalidateCurrentImageInfoArea();
        // Keep an exact in-flight ViewportReady target alive. Cancelling it here
        // would restart the same format-specific decode from byte zero.
        if (preserveTargetPrefetch) {
            // The exact in-flight target has become foreground-visible work. Keep
            // the prefetch epoch so its decoder is not restarted, but raise the
            // scheduling fence so other queued speculative neighbours cannot begin
            // and compete with it before first paint. The target already running in
            // a prefetch worker is unaffected by this fence.
            imageLoad_.SetForegroundActive(true);
            // Do not recenter/expand speculative work before the selected target
            // has painted. Post-first-paint housekeeping queues the new N±1/N±2
            // window and naturally wakes the prefetch workers again.
            fasticc::AppendDiagnosticLog(
                L"NAV_PREFETCH_HANDOFF",
                L"retain generation=" + std::to_wstring(generation) +
                L" queued=" + std::to_wstring(imageCache_.PendingPrefetchCount()) +
                L" path=" + requestedPath);
        } else if (navigationCachedViewport) {
            // Cache-hit navigation is presentation-only. Do not advance the
            // prefetch epoch or cancel neighbouring ViewportReady work merely
            // because the selected frame is changing.
            imageLoad_.SetForegroundActive(false);
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_PREFETCH_KEEP",
                L"reason=viewport-cache-hit queued=" +
                    std::to_wstring(imageCache_.PendingPrefetchCount()) +
                    L" path=" + requestedPath);
        } else {
            imageLoad_.SetForegroundActive(true);
            CancelSpeculativePrefetch();
        }
        // A new generation owns the foreground decoder immediately. Cancel any
        // previous synchronous WIC/RAW/detail read so the latest file never waits
        // behind obsolete CopyPixels work.
        CancelForegroundDecoderSynchronousIo();

        // Qiewer's imageLoad_.CurrentGeneration() is the only authority for PreviewCore too.
        // Clear/hide the previous Preview presentation immediately, then allow
        // only extension/header probes until this generation becomes settled.
        const bool previewHostWasActive =
            advancedPreviewHost_.InteractiveContentActive() ||
            advancedPreviewHost_.SurfaceVisible() ||
            advancedPreviewBrowsePending_ || advancedPreviewActivationPending_ ||
            modelStaticPreviewActive_ || modelRealtimeActivationPending_;
        const auto previewRoute =
            qiewer::integration::DecideBrowseRoute(requestedPath, navigationState_.fast);
        // PreviewCore neighbour staging is speculative only. If the newly
        // selected target belongs to Qiewer's raster pipeline, cancel any
        // in-flight HDR/EXR/PIC stage immediately so it cannot steal CPU or
        // storage bandwidth from the visible JPG/RAW/PSD first frame.
        if (previewRoute.route == qiewer::integration::BrowseRoute::QiewerRaster) {
            advancedPreviewHost_.CancelBrowse2DStage();
        }
        advancedPreviewBrowsePending_ = false;
        advancedPreviewActivationPending_ = false;
        advancedPreviewPendingMode_ = qiewer::preview::AdvancedPreviewMode::None;

        // Navigation first-frame contract: changing presentation owners must not
        // create a blank interval. The accepted logical target/generation changes
        // immediately, but the last complete D2D/D3D frame remains presentation-only
        // until DeferredPreview2D commits its first target frame. Its old source
        // identity is intentionally retained so editing can never treat stale pixels
        // as the newly selected file.
        const bool deferredPreviewOwnsPresentation =
            previewRoute.route == qiewer::integration::BrowseRoute::DeferredPreview2D;
        const bool preserveRasterPreviewSurface =
            previewRoute.route == qiewer::integration::BrowseRoute::QiewerRaster &&
            previewHostWasActive && advancedPreviewHost_.SurfaceVisible() &&
            navigationAwaitingNewFrame_;
        previewSurfaceRasterHandoffPending_ = preserveRasterPreviewSurface;
        if (deferredPreviewOwnsPresentation) {
            StopGifAnimation();
            StopSequenceTimer();
            currentImageMatchesSource_ = false;
            fasticc::AppendDiagnosticLogVerbose(
                L"PRESENTATION_BOUNDARY",
                L"owner=previewcore2d action=retain-last-complete-frame generation=" +
                    std::to_wstring(generation) + L" path=" + requestedPath);
        }

        // Ordinary host-raster browsing must not synchronously reset the
        // PreviewCore/3D worker before a ViewportReady cache hit can present.
        // Retarget only when the destination actually belongs to PreviewCore,
        // or when a previous advanced presentation must be torn down.
        if (previewRoute.route != qiewer::integration::BrowseRoute::QiewerRaster ||
            previewHostWasActive) {
            advancedPreviewHost_.OnCurrentFileChanged(
                requestedPath, generation,
                deferredPreviewOwnsPresentation || preserveRasterPreviewSurface);
        }
        if (preserveRasterPreviewSurface) {
            fasticc::AppendDiagnosticLogVerbose(
                L"PRESENTATION_BOUNDARY",
                L"owner=qiewer-raster action=retain-previewcore-frame-until-enddraw generation=" +
                    std::to_wstring(generation) + L" path=" + requestedPath);
        }
        if (!requestedPath.empty() &&
            previewRoute.route != qiewer::integration::BrowseRoute::QiewerRaster &&
            previewRoute.route != qiewer::integration::BrowseRoute::ModelPlaceholder) {
            advancedPreviewHost_.RequestProbe(requestedPath, generation);
        }

        if (files_.empty() || currentIndex_ >= files_.size()) {
            RetirePreviewSurfaceRasterHandoffOnTerminal(L"no-target");
            currentImage_.reset();
            currentImageMatchesSource_ = false;
            ReleaseCurrentImagePresentation();
            imageLoad_.SetForegroundActive(false);
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
            SetErrorTitle(L"没有可预览的图片");
            UpdateToolbarState();
            InvalidateImageViewport();
            return;
        }

        const std::wstring path = requestedPath;
        if (fasticc::IsPdfDocumentPath(path)) {
            startupDirectPdfEntryPending_ = false;
            startupDirectPdfPath_.clear();
            imageLoad_.SetForegroundActive(false);
            EnterPdfDocument(path, 0u);
            return;
        }
        const bool allowSequenceProxy = SequenceActive();
        const bool benchmarkDirectNativeEnabled = BenchmarkDirectNativeEnabled();
        const bool benchmarkDirectNative = benchmarkDirectNativeEnabled &&
            !allowSequenceProxy && IsBenchmarkDirectNativeRasterPath(path);
        if (benchmarkDirectNativeEnabled) {
            fasticc::AppendDiagnosticLog(
                L"BENCHMARK_DIRECT_NATIVE",
                L"mode=enabled action=probe eligible=" +
                    std::to_wstring(benchmarkDirectNative ? 1 : 0) +
                    L" sequence=" + std::to_wstring(allowSequenceProxy ? 1 : 0) +
                    L" path=" + path);
        }
        if (!allowSequenceProxy && previewRoute.route == qiewer::integration::BrowseRoute::ModelPlaceholder) {
            modelStaticPreviewActive_ = true;
            ArmDeferredFolderScanCommitFallback();
            const bool directStartupModel = startupDirectModelEntryPending_ &&
                !startupDirectModelPath_.empty() && SamePath(startupDirectModelPath_, path);
            if (directStartupModel) {
                startupDirectModelEntryPending_ = false;
                startupDirectModelPath_.clear();
                if (settings_.toolbarAutoHideEnabled && !settings_.toolbarShowOnStartup) {
                    toolbarRevealBlockedUntilZoneExit_ = true;
                    SetToolbarAutoHideStateImmediate(true, false);
                }
                currentImage_.reset();
                currentImageMatchesSource_ = false;
                ReleaseCurrentImagePresentation();
                imageLoad_.SetForegroundActive(false);
                ActivateModelRealtimeFromInteraction(std::nullopt, 0.0f, false);
                LayoutToolbarButtons();
                UpdateTitle();
                UpdateToolbarState();
                InvalidateImageViewport();
                return;
            }

            // Explicit standalone model opening and interactive 3D browse: when
            // QiewerModelWorker.exe is available, render the first GPU frame
            // directly through the warm isolated worker so the model is parsed
            // once instead of cold-starting QiewerModelPreviewHost.exe (CPU
            // software rasterizer + temp BMP) and then parsing again on GPU.
            // QiewerModelPreviewHost.exe remains the CPU fallback when the GPU
            // worker is absent or fails asynchronously.
            modelCpuFallbackAttempted_ = false;
            if (advancedPreviewHost_.ModelWorkerAvailable()) {
                currentImage_.reset();
                currentImageMatchesSource_ = false;
                ReleaseCurrentImagePresentation();
                imageLoad_.SetForegroundActive(false);
                if (ActivateModelRealtimeFromInteraction(std::nullopt, 0.0f, false)) {
                    LayoutToolbarButtons();
                    UpdateTitle();
                    UpdateToolbarState();
                    InvalidateImageViewport();
                    return;
                }
            }

            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
            LayoutToolbarButtons();
            UpdateTitle();
            UpdateToolbarState();
            InvalidateImageViewport();
            StageCurrentModelRealtime();
            const UINT staticModelEdge = std::min<UINT>(1600u,
                std::max<UINT>(900u, ForegroundPreviewEdge()));
            QueueCurrentDecode(path, generation, staticModelEdge, false, true, false);
            return;
        }
        if (!allowSequenceProxy && previewRoute.route == qiewer::integration::BrowseRoute::DeferredPreview2D) {
            ArmDeferredFolderScanCommitFallback();
            if (IsPreviewCoreHdrPath(path) && MaybeStartStartupAutoCompare(true)) return;
            // Ordinary browsing uses the latest-wins flat PreviewCore route.
            // The HDR360 toolbar command can opt into observation afterwards.
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
            UpdateTitle();
            UpdateToolbarState();
            InvalidateImageViewport();
            if (navigationInputStartedAt_ != 0u && navigationAwaitingNewFrame_ &&
                !navigationState_.fast) {
                if (QueueFastBrowseFeedback(path, generation, true)) {
                    fasticc::AppendDiagnosticLogVerbose(
                        L"NAV_FIRSTFRAME_SELECT",
                        L"source=cheap-fallback owner=previewcore2d generation=" +
                            std::to_wstring(generation) + L" path=" + path);
                }
            }
            // A tap burst may defer raster quality work, never this target's
            // first PreviewCore frame. The same latest-wins owner cancels stale
            // decodes; clearing tap settle also prevents a generation restart.
            navigationTapSettlePending_ = false;
            if (!navigationState_.fast) KillTimer(hwnd_, kBrowseSettleTimerId);
            if (navigationState_.fast) {
                // DeferredPreview2D has no safe generic raster decoder.  Its former
                // fast-browse branch merely queued feedback that this route rejects,
                // then waited for the settle timer before the real PreviewCore
                // request.  Start the existing latest-wins PreviewCore browse now;
                // AdvancedPreviewHost retains the path/generation commit gate.
                DispatchDeferredAdvancedPreviewBrowse();
                return;
            }
            if (previewRoute.runHeavyLoadNow) {
                DispatchDeferredAdvancedPreviewBrowse();
            }
            return;
        }
        FileIdentityRecord cachedIdentity = navigationCachedIdentity;
        std::shared_ptr<DecodedImage> image = navigationCachedViewport;
        const bool fitViewportOnlyCache =
            fitMode_ && !benchmarkDirectNative && ViewportPrefetchPolicy(path);
        if (!image && !fitViewportOnlyCache) {
            image = GetCachedImage(path, allowSequenceProxy, &cachedIdentity);
        }
        // In normal Fit browsing, an oversized Native CPU payload is detail
        // state, not a first-frame cache hit. If no ViewportReady representation
        // was selected above, fall through to the bounded foreground/prefetch
        // route instead of synchronously uploading Native on navigation.

        if (image && IsRawExtension(path) && image->fromRawPreview) {
            const auto rawAuthority = imageCache_.LookupRawPreviewAuthority(LogicalCacheKey(path), image.get());
            const bool canReuse = imageCache_.CanReuseRawPreview(
                LogicalCacheKey(path), cachedIdentity, RequiredRawPreviewEdge(*image));
            if (canReuse) {
                fasticc::AppendDiagnosticLog(
                    L"RAW_CACHE_HIT",
                    L"authority=" + std::wstring(fasticc::RawPreviewAuthorityName(rawAuthority)) +
                    L" path=" + path);
            } else {
                fasticc::AppendDiagnosticLog(
                    L"RAW_PREVIEW_REJECT",
                    L"authority=" + std::wstring(fasticc::RawPreviewAuthorityName(rawAuthority)) +
                    L" reason=" + std::wstring(rawAuthority == fasticc::RawPreviewAuthority::LegacyShell
                        ? L"legacy_shell_not_authoritative"
                        : L"unvalidated_authority") +
                    L" path=" + path);
                image.reset();
                cachedIdentity = {};
            }
        }
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_CACHE",
                L"serial=" + std::to_wstring(navigationActiveSerial_) +
                L" generation=" + std::to_wstring(generation) +
                L" hit=" + std::to_wstring(image ? 1 : 0) +
                L" path=" + path);
        }
        if (benchmarkDirectNative && image && image->displayProxy) {
            // A retained bounded image is valid for ordinary browsing but would
            // invalidate this A/B leg.  Do not mutate cache ownership; simply
            // request the existing foreground decoder at full resolution.
            fasticc::AppendDiagnosticLog(
                L"BENCHMARK_DIRECT_NATIVE",
                L"mode=enabled action=discard-proxy-cache generation=" +
                    std::to_wstring(generation) + L" path=" + path);
            image.reset();
            cachedIdentity = {};
        }
        if (image) {
            ClearNavigationPrefetchHandoff();
            imageLoad_.SetForegroundActive(false);
            const bool fullAnimatedPlayback = image->IsAnimated();
            ID2D1Bitmap* cachedGpuBitmap = nullptr;
            const bool hasReusableGpuBitmap = !SequenceActive() && !IsCompareVisualMode() &&
                AcquireNormalGpuBitmap(path, image, &cachedGpuBitmap, &cachedIdentity);
            SafeRelease(cachedGpuBitmap);
            // A trusted Fit-ready cache hit is already the first-frame quality.
            // DisplayLoadedImage retains the prior complete frame while its existing
            // cooperative upload stages large bitmaps; no low-quality detour is needed.
            const bool cachedViewportReady = fitMode_ && ViewportPrefetchPolicy(path) &&
                RasterReadyForViewport(image);
            if (navigationState_.fast && !fullAnimatedPlayback && !hasReusableGpuBitmap &&
                !cachedViewportReady && CachedImageNeedsBoundedFastFeedback(image)) {
                auto cachedQuality = std::make_unique<AsyncLoadResult>();
                cachedQuality->generation = generation;
                cachedQuality->path = path;
                cachedQuality->result = S_OK;
                cachedQuality->backgroundUpgrade = true;
                cachedQuality->upgradeEpoch = imageLoad_.CurrentUpgradeEpoch();
                cachedQuality->contentRevision = contentMutationRevision_;
                cachedQuality->identity = cachedIdentity;
                cachedQuality->image = image;
                cachedQuality->decodeSource = L"native-cache-after-fast-feedback";
                cachedQuality->ticket = viewerPipeline_.Begin(
                    fasticc::ViewerPipelineLane::Upgrade,
                    ToLower(std::filesystem::path(path).lexically_normal().wstring()));
                fastBrowseCachedQualityResult_ = std::move(cachedQuality);
                if (QueueFastBrowseFeedback(path, generation)) {
                    // Do not upload the full cached raster on the message thread.
                    // FastView supplies the bounded first frame; this native cache
                    // hit is retained only for the existing stable upgrade path.
                    (void)EnsureRenderTarget();
                    return;
                }
                fastBrowseCachedQualityResult_.reset();
            }
            if (navigationState_.fast && fastBrowseFeedbackSessionActive_) {
                fastBrowseFeedbackPresentedGeneration_ = std::max(
                    fastBrowseFeedbackPresentedGeneration_, generation);
            }
            ResetViewForNewImage(navigationState_.fast && !fullAnimatedPlayback);
            DisplayLoadedImage(image, &cachedIdentity);
            if (image->displayProxy) {
                CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
                UpdateTitle();
                // Cached first paint must reach WM_PAINT before any quality
                // promotion. Post-first-paint housekeeping owns that continuation.
            }
            return;
        }
        if (benchmarkDirectNative) {
            // Reuse the foreground lane and its generation/path/ticket commit
            // checks.  This changes only the requested decode edge for an
            // explicitly selected benchmark process; it does not create a new
            // policy owner or alter the normal Proxy -> Native behavior.
            fasticc::AppendDiagnosticLog(
                L"BENCHMARK_DIRECT_NATIVE",
                L"mode=enabled action=foreground-full generation=" +
                    std::to_wstring(generation) + L" path=" + path);
            BeginOverlayLease(fasticc::OverlayLeaseKind::DirectNativeTest, generation, L"正在测试 Direct Native…");
            UpdateToolbarState();
            QueueCurrentDecode(path, generation, 0u, false, false, false);
            (void)EnsureRenderTarget();
            return;
        }
        if (preserveTargetPrefetch && NavigationPrefetchHandoffCurrent()) {
            // Keep the scheduling fence raised while the exact background decode
            // is serving the visible target. TryCommitNavigationPrefetchHandoff()
            // carries this fence into presentation; post-first-paint housekeeping
            // releases it only after the visible frame has reached EndDraw.
            imageLoad_.SetForegroundActive(true);
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
            UpdateTitle();
            UpdateToolbarState();
            InvalidateImageViewport();
            // An in-flight prefetch is not itself visual feedback. Probe only the
            // cheap target sources in parallel. If none exists, the worker posts
            // kMessageNavigationFirstFrameUnavailable; an exact live producer
            // remains owned by this handoff, while retirement/failure falls back
            // through the single foreground lane.
            if (navigationInputStartedAt_ != 0u && navigationAwaitingNewFrame_ &&
                !navigationState_.fast && !allowSequenceProxy) {
                if (QueueFastBrowseFeedback(path, generation, true)) {
                    fasticc::AppendDiagnosticLogVerbose(
                        L"NAV_FIRSTFRAME_SELECT",
                        L"source=cheap-fallback owner=prefetch-handoff generation=" +
                            std::to_wstring(generation) + L" path=" + path);
                }
            }
            (void)EnsureRenderTarget();
            return;
        }
        if (!deferForegroundUntilTapSettle && allowPathologicalJpegTapDeferral &&
            PathologicalProgressiveCmykJpeg(path)) {
            navigationTapSettlePending_ = true;
            deferForegroundUntilTapSettle = true;
            ArmBrowseSettleTimer(kPathologicalJpegTapSettleMs);
            fasticc::AppendDiagnosticLogVerbose(
                L"JPEG_NAV_DEFER",
                L"reason=ultralarge-progressive-cmyk-cache-miss delayMs=" +
                    std::to_wstring(kPathologicalJpegTapSettleMs) + L" path=" + path);
        }
        const bool quickPreview = ShouldUseForegroundRasterPreview(path);
        const bool rawPath = IsRawExtension(path) && !allowSequenceProxy;
        // Every accepted 2D navigation already entered the bounded FastView lane.
        // There is no second RAW-only debounce authority: the generation/session
        // gates coalesce superseded work and the settle timer owns final-target
        // promotion. Foreground ownership/cancellation was established above.
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ForegroundLoad);
        UpdateTitle();
        if (navigationState_.fast) {
            // The long-hold hint belongs to key release, never the repeat burst itself.
        } else if (rawPath) {
            // RAW decode can take noticeably longer than ordinary raster decode.
            // Delay the indicator so fast cached/embedded previews stay flicker-free,
            // but a real RAW decode never looks like an ignored click.
            if (navigationHeldKey_ == 0) {
                ArmDelayedLoadOverlay(generation, L"正在生成 RAW 预览…", 200u);
            }
        } else if (quickPreview) {
            if (navigationHeldKey_ == 0 && !IsIndexedRawRasterCompanion(path)) {
                ArmDelayedLoadOverlay(generation, L"正在生成快速预览…", 220u);
            }
        } else if (navigationHeldKey_ == 0) {
            BeginOverlayLease(fasticc::OverlayLeaseKind::ForegroundLoad, generation, L"正在加载图片…");
        }
        UpdateToolbarState();
        InvalidateImageViewport();
        // A discrete cache miss gets a cache/Explorer/embedded-thumbnail-only
        // first-frame probe in parallel with the real foreground ViewportReady
        // request. This is latency hiding, not FastView: it never enables the
        // held-key state machine and never falls through to a duplicate bounded
        // DecodePath. If no cheap target pixels exist, the last complete frame
        // remains visible while the foreground decoder owns the first target frame.
        if (navigationInputStartedAt_ != 0u && navigationAwaitingNewFrame_ &&
            !navigationState_.fast && !allowSequenceProxy) {
            if (QueueFastBrowseFeedback(path, generation, true)) {
                fasticc::AppendDiagnosticLogVerbose(
                    L"NAV_FIRSTFRAME_SELECT",
                    L"source=cheap-fallback owner=qiewer-raster generation=" +
                        std::to_wstring(generation) + L" path=" + path);
            }
        }

        if (deferForegroundUntilTapSettle) {
            imageLoad_.SetForegroundActive(false);
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_TAP_SETTLE_DEFER",
                L"owner=qiewer-raster generation=" + std::to_wstring(generation) + L" path=" + path);
            (void)EnsureRenderTarget();
            return;
        }

        // Held-key FastView remains a separate interaction optimization. A
        // discrete tap never enters fast mode merely because its first-frame
        // fallback worker was queried.
        const bool fastBrowseCandidate =
            (navigationState_.fast || finalTargetFastFallback) && !allowSequenceProxy;
        const bool ordinaryViewportRaster = OrdinaryRasterViewportPolicy(path);
        const bool sustainedFastBrowse = navigationState_.visualBurst && navigationHeldKey_ != 0;
        const bool fastBrowsePreview = fastBrowseCandidate &&
            (!ordinaryViewportRaster || sustainedFastBrowse);
        if (fastBrowsePreview && QueueFastBrowseFeedback(path, generation)) {
            // FastView owns the first visible frame for this generation. The
            // ordinary foreground path is only a fallback after the bounded
            // fast window or a later quality replacement after settle.
            imageLoad_.SetForegroundActive(false);
            (void)EnsureRenderTarget();
            return;
        }
        const bool largeFile = OrdinaryRasterViewportPolicy(path) || LargeFileNeedsBrowseProxy(path);
        QueueCurrentDecode(
            path,
            generation,
            allowSequenceProxy ? SequenceProxyEdge() :
                (fastBrowsePreview ? kFastBrowsePreviewEdge :
                    ((quickPreview || rawPath || largeFile) ? ForegroundPreviewEdgeForPath(path) : 0u)),
            allowSequenceProxy,
            fastBrowsePreview || ((quickPreview || rawPath || largeFile) && !allowSequenceProxy),
            fastBrowsePreview);

        // The decode worker is now runnable. Prime the HWND render target on the
        // UI thread only after dispatching decode so libjpeg/WIC and D2D setup can
        // overlap instead of forming a strict serial chain. A transient D2D failure
        // is retried by RecreateD2DBitmap when the decoded image arrives.
        (void)EnsureRenderTarget();
    }

    void Navigate(int direction) {
        NavigationUiTrace uiTrace(L"Navigate", navigationActiveSerial_, imageLoad_.CurrentGeneration());
        extraRasterPrefetchAllowed_.store(false, std::memory_order_release);
        if (CaptureControlledInputAction(L"Navigate")) return;
        if (workspaceMode_ != WorkspaceMode::Normal && workspaceMode_ != WorkspaceMode::Sequence) return;
        if (IsSequenceWorkspace() && sequenceSession_.Frames().size() > 1) {
            StepSequence(direction); return;
        }
        const auto navigationGate = CurrentOperationGate().CanNavigate();
        if (!navigationGate.allowed) {
            if (direction != 0 &&
                navigationGate.block == fasticc::OperationGateBlock::NoSource &&
                files_.empty() &&
                workspaceMode_ == WorkspaceMode::Normal &&
                folderBrowse_.InitialPathResolvePending() &&
                !startupDirectModelEntryPending_ &&
                !startupDirectPdfEntryPending_) {
                QueueStartupPendingNavigationStep(direction);
            }
            return;
        }
        if (files_.empty() || direction == 0) return;
        CloseModeGuidancePopup();
        // PDF and 3D are standalone single-file viewers. Folder navigation belongs
        // to the 2D image chain only; standalone viewers are entered explicitly in
        // their own Qiewer windows and never participate in Next/Previous.
        if (CurrentFileUsesStandaloneViewer()) return;
        const BrowseContentKind targetKind = BrowseContentKind::Image2D;
        const bool reconcilePending = folderBrowse_.IsLiveFolderReconcile() &&
            (folderBrowse_.FolderScanPending() || (explorerOrderPending_ && !folderBrowse_.OrderWindow().usable()));
        const bool useLocalReconcile = reconcilePending && !folderBrowse_.OrderWindow().usable();
        const bool needsGroupProjectionForNavigation = ShouldDeferGroupedNavigation();
        if (!useLocalReconcile &&
            (files_.size() <= 1 || needsGroupProjectionForNavigation) &&
            InitialFolderScanOutstanding() && !shuttingDown_.load()) {
            // During startup the browse list is intentionally seeded with only
            // the requested file.  Never drop the first navigation merely
            // because the deferred folder scan has not reached its worker yet.
            QueuePendingNavigationStep(direction);
            if (folderBrowse_.DeferredFolderScanGeneration() != 0u) {
                // User intent outranks the first-frame IO deferral.  Dispatch the
                // scan immediately so a missing/delayed NAV_DISPLAY cannot stall
                // the navigation scheduler indefinitely.
                KillTimer(hwnd_, kStartupFolderScanDelayTimerId);
                if (fasticc::VerboseDiagnosticsEnabled()) {
                    fasticc::AppendDiagnosticLogVerbose(
                        L"NAV_STARTUP",
                        L"browse input forces deferred folder scan direction=" +
                            std::to_wstring(direction) + L" generation=" +
                            std::to_wstring(folderBrowse_.DeferredFolderScanGeneration()));
                }
                QueueDeferredFolderScanMessage();
            }
            return;
        }
        const size_t navigationBase = currentIndex_;
        size_t target = navigationBase;
        bool targetResolved = false;
        if (const auto projected = ResolveThumbnailProjectedBrowseStep(navigationBase, direction, 1u, true)) {
            target = *projected;
            targetResolved = true;
        }
        if (!targetResolved) {
            if (!reconcilePending && explorerOrderPending_ &&
                (!folderBrowse_.OrderWindow().usable() || HasPendingNavigationSteps()) &&
                (folderBrowse_.OrderContext().request.sourceWindowHandle != 0u ||
                    folderBrowse_.OrderContext().request.discoverDirectorySource)) {
                QueuePendingNavigationStep(direction);
                ArmExplorerOrderNavigationGraceTimer();
                return;
            }
            if (!reconcilePending) MaybeExtendExplorerOrder(direction);
            auto explorerTarget = useLocalReconcile ? std::nullopt :
                ExplorerNeighbourPath(files_[navigationBase], direction < 0 ? -1 : 1);
            if (explorerTarget && explorerTarget->empty() && !reconcilePending) {
                const auto& window = folderBrowse_.OrderWindow();
                const bool hasMore = window.usable() &&
                    (direction < 0 ? window.windowStartIndex > 0u : window.windowEndIndex < window.totalItemCount);
                if (hasMore && !explorerOrderPending_) {
                    MaybeExtendExplorerOrder(direction, true);
                }
                if (explorerOrderPending_) {
                    QueuePendingNavigationStep(direction);
                    ArmExplorerOrderNavigationGraceTimer();
                    return;
                }
            }
            if (explorerTarget && explorerTarget->empty()) {
                const auto& window = folderBrowse_.OrderWindow();
                if (IsCompleteExplorerOrderWindow(window)) {
                    if (const auto wrapped = ExplorerWrappedBoundaryPath(files_[navigationBase], direction)) {
                        explorerTarget = wrapped;
                    } else {
                        return;
                    }
                } else if (window.usable()) {
                    // Partial Explorer window reached the true start/end edge; stop at
                    // the boundary and keep Explorer order intact instead of discarding
                    // OrderWindow() and falling back to local filename order.
                    return;
                }
            }
            if (!targetResolved) {
                if (const auto grouped = useLocalReconcile ? std::nullopt :
                        RawJpegGroupNeighbour(navigationBase, direction)) {
                    target = *grouped;
                    targetResolved = true;
                }
            }
            if (!targetResolved && explorerTarget && !explorerTarget->empty()) {
                if (const auto index = NavigationIndexForPath(*explorerTarget)) {
                    const auto other = RawJpegGroupNavigationActive() ? folderBrowse_.OtherMember(navigationBase) : std::nullopt;
                    if (!other || *other != *index) {
                        target = *index;
                        targetResolved = true;
                    } else if (!useLocalReconcile && folderBrowse_.OrderWindow().usable() &&
                               !IsCompleteExplorerOrderWindow(folderBrowse_.OrderWindow())) {
                        const auto beyondOther = ExplorerNeighbourPath(*explorerTarget, direction < 0 ? -1 : 1);
                        if (beyondOther && beyondOther->empty() && !explorerOrderPending_) {
                            const auto& window = folderBrowse_.OrderWindow();
                            const bool hasMore = direction < 0
                                ? window.windowStartIndex > 0u
                                : window.windowEndIndex < window.totalItemCount;
                            if (hasMore) {
                                MaybeExtendExplorerOrder(direction, true);
                                if (explorerOrderPending_) {
                                    QueuePendingNavigationStep(direction);
                                    ArmExplorerOrderNavigationGraceTimer();
                                    return;
                                }
                            } else {
                                return;
                            }
                        }
                    }
                }
            }
            if (!targetResolved && RawJpegGroupNavigationActive()) {
                if (const auto grouped = RawJpegGroupLocalNeighbour(navigationBase, direction)) {
                    target = *grouped;
                    targetResolved = true;
                }
            }
            if (!targetResolved) {
                for (size_t attempt = 0; attempt < files_.size(); ++attempt) {
                    target = fasticc::WrapBrowseIndex(target, files_.size(), direction);
                    if (BrowseContentKindForPath(files_[target]) == targetKind) break;
                }
            }
        }
        if (RawJpegGroupNavigationActive()) {
            if (const auto preferred = folderBrowse_.PreferredRawJpegMember(target)) target = *preferred;
        }
        if (target == currentIndex_) return;
        // Do not poison burst/direction history when a dirty-image prompt cancels
        // navigation. Only a navigation that is actually allowed to leave the
        // current source may affect prefetch scheduling.
        if (!ConfirmBrowseNavigationTarget(target)) return;
        ClearDirectCompareRecall();
        const ULONGLONG navigationNow = GetTickCount64();
        const ULONGLONG previousNavigationTick = navigationState_.lastTickMs;
        navigationInputCadenceMs_ = previousNavigationTick != 0u && navigationNow >= previousNavigationTick &&
            navigationNow - previousNavigationTick <= 700u
            ? static_cast<float>(std::clamp<ULONGLONG>(navigationNow - previousNavigationTick, 50u, 300u))
            : 250.0f;
        InvalidateFastBrowseFeedbackForDirectionChange(direction);
        const bool persistentVisualBurst = navigationKeyAutoRepeat_ && navigationHeldKey_ != 0;
        navigationState_ = fasticc::AdvanceBrowseNavigation(
            navigationState_, direction, navigationNow, kBrowseBurstWindowMs, persistentVisualBurst);
        const bool rapidDiscreteTap = !persistentVisualBurst && previousNavigationTick != 0u && navigationNow >= previousNavigationTick &&
            navigationNow - previousNavigationTick <= kBrowseBurstWindowMs && navigationState_.burstCount >= 2;
        navigationTapSettlePending_ = rapidDiscreteTap;
        // LoadCurrent owns Native/detail cancellation for an accepted navigation.
        // Keep the old RAW/native presentation intact until the target frame is
        // ready. currentImageMatchesSource_ is cleared in LoadCurrent(), so stale
        // pixels remain presentation-only and can never be edited as the new file.
        const size_t previousIndex = currentIndex_;
        navigationInputQpc_ = fasticc::QueryPerformanceTicks();
        navigationInputStartedAt_ = navigationNow;
        navigationActiveSerial_ = ++navigationInputSerial_;
        if (BrowseDiagEnabled()) {
            const std::int64_t nowQpc = fasticc::QueryPerformanceTicks();
            if (!diagConfigLogged_) {
                diagConfigLogged_ = true;
                MEMORYSTATUSEX mem{};
                mem.dwLength = sizeof(mem);
                GlobalMemoryStatusEx(&mem);
                fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                    L"event=diag_config qpc=" + std::to_wstring(nowQpc) +
                    L" qpc_hz=" + std::to_wstring(qpcFrequency_.QuadPart) +
                    L" cpuBudgetBytes=" + std::to_wstring(MaximumCpuCacheBytes()) +
                    L" gpuBudgetBytes=" + std::to_wstring(MaximumGpuCacheBytes()) +
                    L" cacheItemLimit=" + std::to_wstring(cacheItemLimit_.load()) +
                    L" totalPhysBytes=" + std::to_wstring(mem.ullTotalPhys) +
                    L" availPhysBytes=" + std::to_wstring(mem.ullAvailPhys) +
                    L" filesCount=" + std::to_wstring(files_.size()));
            }
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=nav_begin qpc=" + std::to_wstring(nowQpc) +
                L" keydownQpc=" + std::to_wstring(diagLastKeyDownQpc_) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" nextGen=" + std::to_wstring(imageLoad_.CurrentGeneration() + 1u) +
                L" epoch=" + std::to_wstring(imageCache_.CurrentPrefetchEpoch()) +
                L" dir=" + std::to_wstring(direction) +
                L" fromIdx=" + std::to_wstring(previousIndex) +
                L" toIdx=" + std::to_wstring(target) +
                L" fast=" + std::to_wstring(navigationState_.fast ? 1 : 0) +
                L" burst=" + std::to_wstring(navigationState_.visualBurst ? 1 : 0) +
                L" burstCount=" + std::to_wstring(navigationState_.burstCount) +
                L" heldKey=" + std::to_wstring(navigationHeldKey_) +
                L" tapSettle=" + std::to_wstring(navigationTapSettlePending_ ? 1 : 0) +
                L" cadenceMs=" + std::to_wstring(static_cast<int>(navigationInputCadenceMs_)) +
                L" fromPath=" + files_[previousIndex] +
                L" toPath=" + files_[target]);
        }
        ArmNavigationFeedbackMissWatch();
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_INPUT",
                L"serial=" + std::to_wstring(navigationActiveSerial_) +
                L" direction=" + std::to_wstring(direction) +
                L" from=" + std::to_wstring(previousIndex) +
                L" to=" + std::to_wstring(target) +
                L" path=" + files_[target]);
        }
        StartNavigationProcessFeedback(direction, previousIndex, target);
        ResetEditSession();
        currentIndex_ = target;
        UpdateTitle();
        fasticc::AppendDiagnosticLog(L"NAV_INPUT_ACK",
            L"serial=" + std::to_wstring(navigationActiveSerial_) +
            L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
            L" generation=" + std::to_wstring(imageLoad_.CurrentGeneration() + 1u) +
            L" direction=" + std::to_wstring(direction) +
            L" elapsedMs=" + std::to_wstring(NavigationInputElapsedMs()) +
            L" from=" + std::to_wstring(previousIndex) + L" to=" + std::to_wstring(currentIndex_) +
            L" path=" + files_[currentIndex_]);
        if (navigationState_.fast) {
            navigationTapSettlePending_ = false;
            ArmBrowseSettleTimer(kBrowseSettleDelayMs);
        } else if (navigationTapSettlePending_) {
            ArmBrowseSettleTimer(kDiscreteTapBurstSettleMs);
        } else {
            KillTimer(hwnd_, kBrowseSettleTimerId);
        }
        fasticc::AppendDiagnosticLogVerbose(
            L"NAV_TARGET_ACCEPTED",
            L"serial=" + std::to_wstring(navigationActiveSerial_) +
            L" elapsedMs=" + std::to_wstring(NavigationInputElapsedMs()) +
            L" preLoadGeneration=" + std::to_wstring(imageLoad_.CurrentGeneration()) +
            L" path=" + files_[currentIndex_]);
        if (!IsSequenceWorkspace()) {
            InvalidateRetainedSequenceCacheIfUnrelated(files_[currentIndex_]);
            RefreshSequenceAvailability();
        }
        if (IsSequenceWorkspace()) DetectSequenceForCurrent();
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(L"NAV", L"direction=" + std::to_wstring(direction) +
                L" index=" + std::to_wstring(currentIndex_) + L" burst=" +
                std::to_wstring(navigationState_.burstCount) + L" path=" + files_[currentIndex_]);
        }
        // Tap settle postpones quality/working-set expansion, never missing
        // target pixels. Exact prefetch and cache handoffs still take precedence.
        LoadCurrent(false, true, false, true);
    }

    struct CmykProofRequest {
        std::wstring path;
        std::wstring monitorProfile;
        FileIdentityRecord identity;
        std::uint64_t generation = 0;
        std::uint64_t contentRevision = 0;
        std::atomic<bool> cancelled{false};
        std::atomic<bool> finished{false};
        std::shared_ptr<DecodedImage> image;
        bool deferred = false;
    };

    bool CanSwitchCmykProof() const {
        return false;
    }

    bool CanToggleImageColorModeFromBadge() const {
        const std::wstring sourcePath = CurrentSourcePath();
        const bool sourceOriginallyCmyk = editWorkspaceRuntime_.Session().Active()
            ? (editWorkspaceRuntime_.OriginalPreview() && editWorkspaceRuntime_.OriginalPreview()->sourceCmyk)
            : (currentImage_ && currentImage_->sourceCmyk);
        return workspaceMode_ == WorkspaceMode::Normal &&
            !editWorkspaceRuntime_.Active() &&
            !sourceOriginallyCmyk &&
            !IsCompareVisualMode() && !SequenceActive() &&
            !IsChromaMode() && !IsCropMode() && !IsSplitMode() && !IsRedactMode() &&
            !pdfRuntime_.DocumentActive() && !CurrentBrowseContentIsModel() &&
            !CurrentHdrBrowse2D() &&
            currentImage_ && !currentImage_->animationSource && !currentImage_->IsAnimated() &&
            !sourcePath.empty() && !IsPsdExtension(sourcePath) && !IsAiExtension(sourcePath) &&
            CurrentOperationGate().CanMutateImage().allowed &&
            !CanSwitchRawJpegGroupMember();
    }

    std::wstring PdfFormatBadgeLabel() const {
        switch (pdfRuntime_.CurrentImageColorMode()) {
            case fasticc::PdfImageColorMode::Cmyk:
                return L"PDF \x00B7 CMYK";
            case fasticc::PdfImageColorMode::Rgb:
                return L"PDF \x00B7 RGB";
            case fasticc::PdfImageColorMode::NoImages:
            case fasticc::PdfImageColorMode::Unknown:
            default:
                return L"PDF";
        }
    }

    bool CanConvertPdfImageColorFromBadge() const {
        if (workspaceMode_ != WorkspaceMode::Normal || !pdfRuntime_.DocumentActive() ||
            pdfRuntime_.PageSelectionActive() || !pdfRuntime_.Session() ||
            pdfRuntime_.ColorProbeBusy() || pdfRuntime_.ColorConvertBusy() ||
            pdfRuntime_.PhotoshopBusy() || pdfRuntime_.ExportBusy()) {
            return false;
        }
        if (pdfRuntime_.SourceImageColorMode() != fasticc::PdfImageColorMode::Rgb) {
            return false;
        }
        const auto mode = pdfRuntime_.CurrentImageColorMode();
        return (mode == fasticc::PdfImageColorMode::Rgb ||
                mode == fasticc::PdfImageColorMode::Cmyk) &&
            pdfRuntime_.PdfConvertibleImageCount() > 0u;
    }

    bool CanSwitchImageFormatBadge() const {
        if (pdfRuntime_.DocumentActive()) return CanConvertPdfImageColorFromBadge();
        if (editWorkspaceRuntime_.Active()) return false;
        return CanToggleImageColorModeFromBadge() || CanSwitchRawJpegGroupMember() || CanSwitchCmykProof();
    }

    bool CmykProofIsCurrent(const CmykProofRequest& request) const {
        return CanSwitchCmykProof() && request.generation == imageLoad_.CurrentGeneration() &&
            request.contentRevision == contentMutationRevision_ &&
            request.monitorProfile == monitorProfilePath_ &&
            SamePath(request.path, displayedSourceIdentityPath_) &&
            SameFileIdentity(request.identity, displayedSourceIdentity_);
    }

    void RetireStaleCmykProof() {
        if (cmykProof_ && !CmykProofIsCurrent(*cmykProof_)) {
            if (cmykProofVisibleGeneration_ == cmykProof_->generation) cmykProofVisibleGeneration_ = 0;
            cmykProof_.reset();
            cmykProofBitmap_.Reset();
        }
    }

    void UploadCmykProofBitmap() {
        if (cmykProof_ && cmykProof_->image && !cmykProofBitmap_ && renderTarget_) {
            if (FAILED(CreateBitmapForImage(cmykProof_->image, cmykProofBitmap_.GetAddressOf())))
                cmykProof_->image.reset();
        }
    }

    ID2D1Bitmap* CmykProofBitmap() {
        if (!cmykProof_ || cmykProofVisibleGeneration_ != cmykProof_->generation) return nullptr;
        UploadCmykProofBitmap();
        return cmykProofBitmap_.Get();
    }

    void MaybeWarmCmykProof() {
        RetireStaleCmykProof();
        // PSD/PSB paper proof is available by explicit badge click. Avoid
        // an automatic second composite read immediately after navigation.
        if (IsPsdExtension(displayedSourceIdentityPath_)) return;
        if (cmykProof_ || cmykProofPending_ || !CanSwitchCmykProof() ||
            fileDetailsHidden_ || firstDrawPending_ || windowMinimized_ ||
            navigationState_.fast || navigationHeldKey_ != 0 || navigationTapSettlePending_ ||
            imageLoad_.IsForegroundActive() || imageCache_.IsViewportPrefetchPaused() ||
            !NativeDecodeAdmissionAvailable(displayedSourceIdentityPath_, currentImage_)) return;
        StartCmykProof(false);
    }

    void DrainCmykProof() {
        if (!cmykProofPending_) return;
        auto& request = *cmykProofPending_;
        if (!CmykProofIsCurrent(request)) request.cancelled.store(true, std::memory_order_relaxed);
        if (!request.finished.load(std::memory_order_acquire)) return;
        auto completed = std::move(cmykProofPending_);
        if (completed->cancelled.load(std::memory_order_relaxed)) {
            if (cmykProofVisibleGeneration_ == completed->generation) cmykProofVisibleGeneration_ = 0;
            if (cmykProofVisibleGeneration_ == imageLoad_.CurrentGeneration() && CanSwitchCmykProof())
                StartCmykProof(true);
            else MaybeWarmCmykProof();
            return;
        }
        cmykProof_ = std::move(completed);
        const bool visible = cmykProofVisibleGeneration_ == cmykProof_->generation;
        if (visible && cmykProof_->deferred) {
            cmykProof_.reset();
            StartCmykProof(true);
            return;
        }
        UploadCmykProofBitmap();
        if (cmykProofBitmap_ && fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(L"CMYK_PROOF_READY",
                L"visible=" + std::to_wstring(visible ? 1u : 0u) + L" path=" + cmykProof_->path);
        }
        if (visible) {
            if (!cmykProofBitmap_) {
                cmykProofVisibleGeneration_ = 0;
                ShowToast(L"无法显示 CMYK 预览", fasticc::UiToastKind::WarningOrError);
            }
            InvalidateCurrentImageInfoArea();
            InvalidateImagePresentation();
        }
    }

    void SwitchCmykProof() {
        RetireStaleCmykProof();
        const auto generation = imageLoad_.CurrentGeneration();
        if (cmykProofVisibleGeneration_ == generation) {
            cmykProofVisibleGeneration_ = 0;
            InvalidateCurrentImageInfoArea();
            InvalidateImagePresentation();
            return;
        }
        cmykProofVisibleGeneration_ = generation;
        if (CmykProofBitmap()) {
            InvalidateCurrentImageInfoArea();
            InvalidateImagePresentation();
            return;
        }
        if (cmykProofPending_) return;
        cmykProof_.reset();
        StartCmykProof(true);
    }

    void StartCmykProof(bool interactive) {
        const auto failedToStart = [this, interactive] {
            if (interactive) {
                cmykProofVisibleGeneration_ = 0;
                ShowToast(L"无法启动 CMYK 预览", fasticc::UiToastKind::WarningOrError);
            }
        };
        if (!renderTarget_ || !ArmOwnerCompletionTimer()) { failedToStart(); return; }
        const UINT maximumEdge = (std::min)(4096u, renderTarget_->GetMaximumBitmapSize());
        if (!maximumEdge) { failedToStart(); return; }
        try {
            auto request = std::make_shared<CmykProofRequest>();
            request->path = displayedSourceIdentityPath_;
            request->monitorProfile = monitorProfilePath_;
            request->identity = displayedSourceIdentity_;
            request->generation = imageLoad_.CurrentGeneration();
            request->contentRevision = contentMutationRevision_;
            const HWND owner = hwnd_;
            ReapAuxiliaryThreads();
            auxiliaryThreads_.emplace_back([this, owner, request, maximumEdge, interactive] {
                fasticc::ScopedTaskPriority priority(interactive
                    ? fasticc::TaskPriority::Interactive : fasticc::TaskPriority::Background);
                const auto cancelled = [this, &request] {
                    return shuttingDown_.load(std::memory_order_relaxed) ||
                        request->cancelled.load(std::memory_order_relaxed) ||
                        request->generation != imageLoad_.CurrentGeneration();
                };
                const HRESULT com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                if (SUCCEEDED(com)) {
                    try {
                        Microsoft::WRL::ComPtr<IWICImagingFactory> factory;
                        if (!cancelled() && SameFileIdentity(request->identity, QueryFileIdentity(request->path)) &&
                            SUCCEEDED(CoCreateInstance(CLSID_WICImagingFactory, nullptr,
                                CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.GetAddressOf())))) {
                            request->deferred = !interactive && PathologicalProgressiveCmykJpeg(request->path);
                            if (!request->deferred) {
                                std::shared_ptr<DecodedImage> image;
                                if (SUCCEEDED(DecodeCmykProof(factory.Get(), request->path, maximumEdge,
                                        request->monitorProfile, image, cancelled)) &&
                                    !cancelled() && SameFileIdentity(request->identity, QueryFileIdentity(request->path))) {
                                    request->image = std::move(image);
                                }
                            }
                        }
                    } catch (...) {}
                    CoUninitialize();
                }
                request->finished.store(true, std::memory_order_release);
                if (!shuttingDown_.load(std::memory_order_relaxed))
                    PostMessageW(owner, kMessageCmykProofReady, 0, 0);
            });
            cmykProofPending_ = std::move(request);
        } catch (...) {
            failedToStart();
        }
    }

    bool CanSwitchRawJpegGroupMember() const {
        if (!RawJpegGroupNavigationActive() || IsCompareVisualMode() || SequenceActive() || IsChromaMode() ||
            pdfRuntime_.DocumentActive() ||
            !CurrentOperationGate().CanNavigate().allowed || !folderBrowse_.OtherMember(currentIndex_)) return false;
        if (currentImageMatchesSource_) return true;

        // A quick edit presents its own pixels for the same source. Let the
        // normal navigation confirmation decide what happens to that edit.
        const auto& editSource = editWorkspaceRuntime_.SourcePath();
        return currentImage_ && editWorkspaceRuntime_.Session().Active() &&
            SamePath(editSource, CurrentSourcePath()) && SamePath(editSource, displayedSourceIdentityPath_) &&
            SameFileIdentity(editWorkspaceRuntime_.SourceIdentity(), displayedSourceIdentity_);
    }

    void SwitchRawJpegGroupMember() {
        if (!CanSwitchRawJpegGroupMember()) return;
        const auto other = folderBrowse_.OtherMember(currentIndex_);
        if (other && *other < files_.size()) {
            const std::wstring targetPath = files_[*other];
            const bool targetRaw = IsRawExtension(targetPath);
            NavigateTo(*other, true);
            // Modal navigation can pump messages and rebuild the file list.
            // Verify the accepted path, not a pre-navigation numeric index.
            if (currentIndex_ < files_.size() && SamePath(files_[currentIndex_], targetPath) &&
                SamePath(CurrentSourcePath(), targetPath)) {
                folderBrowse_.SetRawJpegPreferRaw(targetRaw);
                ShowToast(targetRaw
                    ? L"优先浏览 RAW · 全部 Qiewer 关闭后恢复 JPG"
                    : L"优先浏览 JPG · 同名 RAW 已跳过");
            }
        }
    }

    std::optional<std::size_t> CompareRawJpegCounterpart(std::size_t roleIndex) const {
        if (roleIndex >= fasticc::CompareSessionRuntime::kPaneCount ||
            compareSession_.PaneSourceKind()[roleIndex] != ImageLoadSourceKind::File ||
            !settings_.rawJpegGroupBrowse || !folderBrowse_.RawJpegGroupProjectionUsable()) return std::nullopt;
        const auto& path = compareSession_.PanePath()[roleIndex];
        if (path.empty()) return std::nullopt;
        const auto index = folderBrowse_.FindNavigationIndex(LogicalCacheKey(path));
        if (!index || *index >= files_.size() || !SamePath(files_[*index], path)) return std::nullopt;
        const auto other = folderBrowse_.OtherMember(*index);
        return other && *other < files_.size() ? other : std::nullopt;
    }

    bool CanSwitchCompareCmykProof(std::size_t index) const {
        (void)index;
        return false;
    }

    bool CanSwitchCompareFormat(std::size_t index) const {
        // Shared by the painted badge, mouse hit test and context command.
        return index < fasticc::CompareSessionRuntime::kPaneCount &&
            workspaceMode_ == WorkspaceMode::Compare && !compareDifferencePreviewActive_ &&
            !autoCompareTransferActive_ && !compareSession_.FamilyNavigationPlan().active &&
            !compareSession_.PendingSourceByRole()[index] &&
            !(index == CompareRoleIndex(CompareRole::Original) && dirty_) &&
            compareSession_.PaneImage()[index] && compareSession_.PaneSourceKind()[index] == ImageLoadSourceKind::File &&
            (CanSwitchCompareCmykProof(index) || CompareRawJpegCounterpart(index).has_value());
    }

    int CompareFormatButtonAtPoint(int x, int y) const {
        if (workspaceMode_ != WorkspaceMode::Compare || fileDetailsHidden_ || compareCurtainActive_ ||
            compareDifferencePreviewActive_ || colorSamplerActive_ || ocrBoxSelectionActive_ ||
            RunningImagePanelContainsPoint(x, y) || TemporaryGroupPanelContainsPoint(x, y) ||
            ToolbarPanelContainsPoint(x, y)) return -1;
        const int pane = ComparePaneAtPoint(x, y);
        if (pane < 0 || ComparePaneShowsThumbnailBrowser(pane)) return -1;
        const auto index = CompareStorageIndexForPane(pane);
        const auto& rect = compareFormatBadgeRects_[index];
        return rect.right > rect.left && !autoCompareTransferActive_ &&
            !compareSession_.FamilyNavigationPlan().active && !compareSession_.PendingSourceByRole()[index] &&
            CanSwitchCompareFormat(index) &&
            IsPointInsideRect(rect, static_cast<float>(x), static_cast<float>(y)) ? pane : -1;
    }

    bool CompareCmykProofVisible(std::size_t index) const {
        const auto& proof = compareCmykProof_[index];
        return proof.image && proof.monitorProfile == monitorProfilePath_ &&
            SamePath(proof.path, compareSession_.PanePath()[index]) &&
            SameFileIdentity(proof.identity, compareSession_.PaneIdentity()[index]);
    }

    ID2D1Bitmap* CompareCmykProofBitmap(std::size_t index) {
        if (!CompareCmykProofVisible(index)) return nullptr;
        auto& proof = compareCmykProof_[index];
        if (!proof.bitmap) CreateBitmapForImage(proof.image, proof.bitmap.GetAddressOf());
        return proof.bitmap.Get();
    }

    void CommitCompareCmykProof(std::size_t index, CompareAsyncResult& result) {
        if (result.proofMonitorProfile != monitorProfilePath_ ||
            !SamePath(result.source.path, compareSession_.PanePath()[index])) return;
        CompareCmykProofPresentation proof;
        if (FAILED(result.result) || !result.image ||
            !SameFileIdentity(result.identity, compareSession_.PaneIdentity()[index]) ||
            FAILED(EnsureRenderTarget()) ||
            FAILED(CreateBitmapForImage(result.image, proof.bitmap.GetAddressOf()))) {
            ShowToast(L"CMYK 打样加载失败，已保留当前窗格", fasticc::UiToastKind::WarningOrError);
        } else {
            proof.image = std::move(result.image);
            proof.path = result.source.path;
            proof.monitorProfile = result.proofMonitorProfile;
            proof.identity = result.identity;
            compareCmykProof_[index] = std::move(proof);
        }
        const int pane = ComparePaneForRole(static_cast<CompareRole>(index));
        if (pane >= 0) InvalidateComparePane(pane);
    }

    bool HandleCompareFormatClick(int x, int y) {
        const int pane = CompareFormatButtonAtPoint(x, y);
        if (pane < 0) return false;
        const CompareRole role = CompareRoleAtPane(pane);
        const auto index = CompareRoleIndex(role);
        compareSession_.SetActivePane(pane);
        if (CanSwitchCompareCmykProof(index)) {
            if (CompareCmykProofVisible(index)) {
                compareCmykProof_[index] = {};
            } else {
                StartCompareLoadForRole(FileImageLoadSource(compareSession_.PanePath()[index]),
                    role, CompareLoadReason::CmykProof);
            }
        } else if (const auto other = CompareRawJpegCounterpart(index)) {
            RequestReplaceCompareRole(role, FileImageLoadSource(files_[*other]), CompareLoadReason::FormatSwitch);
        }
        InvalidateComparePane(pane);
        return true;
    }

    void NavigateToBoundaryImage(bool last) {
        if (files_.empty() || CurrentFileUsesStandaloneViewer()) return;
        if (last) {
            for (std::size_t index = files_.size(); index > 0u; --index) {
                const std::size_t candidate = index - 1u;
                const auto other = RawJpegGroupNavigationActive() ? folderBrowse_.OtherMember(candidate) : std::nullopt;
                if (other && candidate > *other) continue;
                if (BrowseContentKindForPath(files_[candidate]) == BrowseContentKind::Image2D) {
                    NavigateTo(candidate);
                    return;
                }
            }
            return;
        }
        for (std::size_t index = 0u; index < files_.size(); ++index) {
            const auto other = RawJpegGroupNavigationActive() ? folderBrowse_.OtherMember(index) : std::nullopt;
            if (other && index > *other) continue;
            if (BrowseContentKindForPath(files_[index]) == BrowseContentKind::Image2D) {
                NavigateTo(index);
                return;
            }
        }
    }


    void NavigateTo(size_t index, bool exactGroupMember = false) {
        extraRasterPrefetchAllowed_.store(false, std::memory_order_release);
        if (workspaceMode_ != WorkspaceMode::Normal && workspaceMode_ != WorkspaceMode::Sequence) return;
        if (IsSequenceWorkspace() && sequenceSession_.Frames().size() > 1) {
            const size_t target = std::min(index, sequenceSession_.Frames().size() - 1u);
            TryShowSequenceFrame(target, true);
            RestartSequenceTimer();
            return;
        }
        if (!CurrentOperationGate().CanNavigate().allowed) return;
        if (files_.empty() || index >= files_.size()) return;
        if (!exactGroupMember && RawJpegGroupNavigationActive()) {
            if (const auto preferred = folderBrowse_.PreferredRawJpegMember(index)) index = *preferred;
        }
        if (CurrentFileUsesStandaloneViewer() ||
            BrowseContentKindForPath(files_[index]) != BrowseContentKind::Image2D) return;
        CloseModeGuidancePopup();
        if (!ConfirmBrowseNavigationTarget(index)) return;
        const int navigationDirection = index > currentIndex_ ? 1 : -1;
        ClearDirectCompareRecall();
        const size_t previousIndex = currentIndex_;
        const ULONGLONG navigationNow = GetTickCount64();
        InvalidateFastBrowseFeedbackForDirectionChange(navigationDirection);
        navigationState_ = fasticc::AdvanceBrowseNavigation(
            navigationState_, navigationDirection, navigationNow, kBrowseBurstWindowMs);
        // Direct thumbnail/Home/End navigation is discrete. It must never inherit
        // either the held-key 340 ms settle path or a previous rapid-tap settle.
        navigationTapSettlePending_ = false;
        KillTimer(hwnd_, kBrowseSettleTimerId);
        navigationInputQpc_ = fasticc::QueryPerformanceTicks();
        navigationInputStartedAt_ = navigationNow;
        navigationActiveSerial_ = ++navigationInputSerial_;
        if (BrowseDiagEnabled()) {
            const std::int64_t nowQpc = fasticc::QueryPerformanceTicks();
            fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                L"event=nav_begin qpc=" + std::to_wstring(nowQpc) +
                L" keydownQpc=" + std::to_wstring(diagLastKeyDownQpc_) +
                L" serial=" + std::to_wstring(navigationActiveSerial_) +
                L" nextGen=" + std::to_wstring(imageLoad_.CurrentGeneration() + 1u) +
                L" epoch=" + std::to_wstring(imageCache_.CurrentPrefetchEpoch()) +
                L" dir=" + std::to_wstring(navigationDirection) +
                L" fromIdx=" + std::to_wstring(previousIndex) +
                L" toIdx=" + std::to_wstring(index) +
                L" fast=" + std::to_wstring(navigationState_.fast ? 1 : 0) +
                L" burst=" + std::to_wstring(navigationState_.visualBurst ? 1 : 0) +
                L" burstCount=" + std::to_wstring(navigationState_.burstCount) +
                L" heldKey=" + std::to_wstring(navigationHeldKey_) +
                L" tapSettle=" + std::to_wstring(navigationTapSettlePending_ ? 1 : 0) +
                L" cadenceMs=" + std::to_wstring(static_cast<int>(navigationInputCadenceMs_)) +
                L" fromPath=" + files_[previousIndex] +
                L" toPath=" + files_[index]);
        }
        ArmNavigationFeedbackMissWatch();
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_INPUT",
                L"serial=" + std::to_wstring(navigationActiveSerial_) +
                L" direction=" + std::to_wstring(navigationDirection) +
                L" from=" + std::to_wstring(previousIndex) +
                L" to=" + std::to_wstring(index) +
                L" path=" + files_[index]);
        }
        StartNavigationProcessFeedback(navigationDirection, previousIndex, index, 1);
        // LoadCurrent owns Native/detail cancellation for an accepted navigation.
        // NavigateTo uses the same atomic frame hand-off as key navigation.
        ResetEditSession();
        currentIndex_ = index;
        UpdateTitle();
        fasticc::AppendDiagnosticLog(L"NAV_INPUT_ACK",
            L"serial=" + std::to_wstring(navigationActiveSerial_) +
            L" qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
            L" generation=" + std::to_wstring(imageLoad_.CurrentGeneration() + 1u) +
            L" direction=" + std::to_wstring(navigationDirection) +
            L" elapsedMs=" + std::to_wstring(NavigationInputElapsedMs()) +
            L" from=" + std::to_wstring(previousIndex) + L" to=" + std::to_wstring(currentIndex_) +
            L" path=" + files_[currentIndex_]);
        if (!IsSequenceWorkspace()) {
            InvalidateRetainedSequenceCacheIfUnrelated(files_[currentIndex_]);
            RefreshSequenceAvailability();
        }
        if (IsSequenceWorkspace()) DetectSequenceForCurrent();
        LoadCurrent();
    }

    void NavigateSingleComparePane(int direction) {
        if (CaptureControlledInputAction(L"CompareNavigateSingle")) return;
        if (workspaceMode_ != WorkspaceMode::Compare || files_.empty() || direction == 0) return;
        if (imageLoad_.IsForegroundActive() || compression_.busy) return;

        POINT cursor{};
        GetCursorPos(&cursor);
        ScreenToClient(hwnd_, &cursor);
        int targetPane = ComparePaneAtPoint(cursor.x, cursor.y);
        if (targetPane < 0 || targetPane >= ComparePaneCount()) {
            targetPane = std::clamp(compareSession_.ActivePane(), 0, ComparePaneCount() - 1);
        }
        compareSession_.SetActivePane(targetPane);

        const CompareRole role = CompareRoleAtPane(targetPane);
        const std::size_t roleIndex = CompareRoleIndex(role);
        const std::wstring& currentPanePath = compareSession_.PanePath()[roleIndex];

        size_t currentPos = currentIndex_;
        const auto& failedPath = compareSession_.FailedNavigationPath(roleIndex);
        const auto& cursorPath = failedPath.empty() ? currentPanePath : failedPath;
        if (!cursorPath.empty()) {
            for (size_t i = 0; i < files_.size(); ++i) {
                if (SamePath(files_[i], cursorPath)) {
                    currentPos = i;
                    break;
                }
            }
        }

        size_t targetIndex = currentPos;
        for (size_t attempt = 0; attempt < files_.size(); ++attempt) {
            targetIndex = fasticc::WrapBrowseIndex(targetIndex, files_.size(), direction);
            if (BrowseContentKindForPath(files_[targetIndex]) == BrowseContentKind::Image2D) break;
        }
        if (targetIndex >= files_.size() || targetIndex == currentPos) return;
        if (BrowseContentKindForPath(files_[targetIndex]) != BrowseContentKind::Image2D) return;
        if (!currentPanePath.empty() && SamePath(files_[targetIndex], currentPanePath)) {
            compareSession_.SetFailedNavigationPath(roleIndex, {});
            return;
        }

        const std::wstring targetPath = files_[targetIndex];
        // For a non-family Original navigation, the directory cursor commits only
        // with the decoded/GPU-ready pane A in HandleCompareImageReady. Updating
        // currentIndex_ here exposed a new filename while the old pixels were still
        // visible and made a failed decode leave logical/visual state split.
        const bool continuingSamePaneFeedback = navigationProcessFeedbackActive_ &&
            compareNavigationFeedbackRoleIndex_ == static_cast<int>(roleIndex);
        if (!continuingSamePaneFeedback) compareNavigationHudWidth_[roleIndex] = 0.0f;
        compareNavigationState_ = fasticc::AdvanceBrowseNavigation(
            compareNavigationState_, direction, GetTickCount64(), kBrowseBurstWindowMs);
        compareNavigationInputQpc_[roleIndex] = fasticc::QueryPerformanceTicks();
        compareNavigationDrawMetricPending_[roleIndex] = false;
        navigationInputQpc_ = 0;
        navigationInputStartedAt_ = 0u;
        StartNavigationProcessFeedback(
            direction, currentPos, targetIndex, std::max(1, compareNavigationState_.burstCount));
        compareNavigationFeedbackRoleIndex_ = static_cast<int>(roleIndex);
        if (!RequestReplaceCompareRole(role, FileImageLoadSource(targetPath), CompareLoadReason::Navigation)) {
            navigationAwaitingNewFrame_ = false;
            RefreshUiFeedbackTicker();
        }
        // Loading feedback belongs to the pane being replaced. Repainting every
        // pane here makes unrelated, already-stable panes flash on each key press.
        InvalidateComparePane(targetPane);
    }

    bool DetectSequenceForCurrent() {
        ResetSequenceBufferUiState();
        if (!currentImage_ || !bitmap_ || !currentImageMatchesSource_) {
            sequenceSession_.SetAvailability(false);
            ResetEmbeddedAnimationSequenceState();
            return false;
        }

        if (currentImage_->IsAnimated()) {
            const size_t frameCount = currentImage_->animationSrgbFrames.size();
            if (frameCount <= 1u || frameCount != currentImage_->animationDelaysMs.size()) {
                sequenceSession_.SetAvailability(false);
                ResetEmbeddedAnimationSequenceState();
                return false;
            }
            fasticc::AnimationTimeline timeline = fasticc::BuildAnimationTimeline(currentImage_->animationDelaysMs);
            if (timeline.cycleMs == 0u || timeline.frameEndMs.size() != frameCount) {
                sequenceSession_.SetAvailability(false);
                ResetEmbeddedAnimationSequenceState();
                return false;
            }
            const size_t sourceCursor = std::min(currentAnimationFrame_, frameCount - 1u);
            const std::wstring sourceKey = CurrentSourcePath().empty()
                ? L"Qiewer://animated-image" : CurrentSourcePath();
            ClearGpuFrameCache();
            if (!sequenceSession_.ConfigureEmbeddedAnimation(
                    currentImage_, std::move(timeline), sourceKey, sourceCursor)) {
                sequenceSession_.SetAvailability(false);
                ResetEmbeddedAnimationSequenceState();
                return false;
            }
            return true;
        }

        ResetEmbeddedAnimationSequenceState();
        if (files_.empty() || currentIndex_ >= files_.size()) {
            sequenceSession_.SetAvailability(false);
            return false;
        }

        const fasticc::SequenceDetection detection = fasticc::DetectImageSequence(
            files_, files_[currentIndex_]);
        if (detection.frames.size() <= 1u) {
            sequenceSession_.SetAvailability(false);
            if (!sequenceSession_.Frames().empty() || imageCache_.HasAnyGpuFrames()) {
                sequenceSession_.ClearFrameCatalog();
                ClearGpuFrameCache();
            }
            return false;
        }

        // Leaving sequence mode no longer destroys already decoded GPU frames.
        // Re-entering the exact same numbered sequence reuses them; only a real
        // sequence identity change invalidates the retained cache.
        const bool sameSequence = SameSequenceFrames(sequenceSession_.Frames(), detection.frames);
        if (!sameSequence) {
            ClearGpuFrameCache();
            sequenceSession_.SetGpuBudgetBytes(0u);
        }
        const size_t requestedGpuBudget = std::max<size_t>(
            64u * 1024u * 1024u, MaximumCacheBytes() / 2u);
        sequenceSession_.CommitNumberedSequence(
            detection.frames,
            detection.frameNumbers,
            detection.currentIndex,
            detection.prefix,
            detection.suffix,
            detection.minimumDigits,
            detection.maximumDigits,
            requestedGpuBudget);
        UpdateSequenceResidentState();
        return true;
    }

    void ReadSequenceFrame(bool normalizeText) {
        if (!frameEdit_ || sequenceSession_.UpdatingFrameControl() || !SequenceActive()) {
            return;
        }
        wchar_t buffer[32]{};
        GetWindowTextW(frameEdit_, buffer, static_cast<int>(std::size(buffer)));
        wchar_t* end = nullptr;
        const unsigned long long parsed = wcstoull(buffer, &end, 10);
        if (end != buffer) {
            const size_t target = static_cast<size_t>(std::clamp<unsigned long long>(
                parsed,
                1ull,
                static_cast<unsigned long long>(sequenceSession_.Frames().size()))) - 1u;
            if (target != sequenceSession_.Cursor()) {
                TryShowSequenceFrame(target, true);
            }
        }
        if (normalizeText) {
            sequenceSession_.BeginFrameControlUpdate();
            const std::wstring text = std::to_wstring(sequenceSession_.Cursor() + 1);
            SetWindowTextW(frameEdit_, text.c_str());
            sequenceSession_.EndFrameControlUpdate();
        }
    }

    void ReevaluateSequenceBufferAfterFpsChange() {
        if (!SequenceActive()) return;

        UpdateSequenceResidentState();
        const fasticc::SequenceBufferPlan plan = EffectiveSequenceBufferPlan();
        const size_t availableAhead = SequenceAvailableFramesAhead();
        const size_t probeAhead = std::min(plan.desiredFrames, availableAhead);
        const size_t bufferedAhead = BufferedSequenceFramesAhead(probeAhead);
        const bool reachableFramesResident = bufferedAhead >= availableAhead;
        const fasticc::SequenceFpsRetargetDecision decision = fasticc::ResolveSequenceFpsRetarget(
            plan, availableAhead + 1u, bufferedAhead, reachableFramesResident);

        ResetSequenceBufferUiState();
        const bool resumePlayback = sequenceSession_.ApplyFpsRetargetDecision(decision.ready);
        if (decision.ready) {
            if (resumePlayback) StartSequenceTimer();
            else StopSequenceTimer();
            UpdateSequenceBufferUiState();
        } else {
            StopSequenceTimer();
            UpdateSequenceBufferUiState();
            // Existing CPU/GPU frames remain intact. QueueSequencePrefetch skips
            // cached frames and only fills the newly required tail.
            QueueSequencePrefetch(sequenceSession_.Cursor());
        }
        UpdateToolbarState();
        UpdateTitle();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void ReadSequenceFps(bool normalizeText) {
        if (!fpsEdit_ || sequenceSession_.UpdatingFpsControl()) {
            return;
        }
        if (SequenceUsesEmbeddedAnimation()) {
            if (normalizeText) {
                sequenceSession_.BeginFpsControlUpdate();
                SetWindowTextW(fpsEdit_, L"原速");
                sequenceSession_.EndFpsControlUpdate();
            }
            return;
        }
        const int previousFps = sequenceSession_.Fps();
        wchar_t buffer[16]{};
        GetWindowTextW(fpsEdit_, buffer, static_cast<int>(std::size(buffer)));
        wchar_t* end = nullptr;
        const long parsed = wcstol(buffer, &end, 10);
        if (end == buffer) {
            if (!normalizeText) {
                return;
            }
        } else {
            sequenceSession_.SetFps(std::clamp(
                static_cast<int>(parsed),
                kMinimumSequenceFps,
                kMaximumSequenceFps));
        }

        if (normalizeText) {
            sequenceSession_.BeginFpsControlUpdate();
            const std::wstring text = std::to_wstring(sequenceSession_.Fps());
            SetWindowTextW(fpsEdit_, text.c_str());
            sequenceSession_.EndFpsControlUpdate();
            if (settings_.lastSequenceFps != sequenceSession_.Fps()) {
                settings_.lastSequenceFps = sequenceSession_.Fps();
                QueueSettingsSave();
            }
        }
        if (IsSequenceWorkspace() && sequenceSession_.Fps() != previousFps) {
            // Changing FPS changes the time-based cache target immediately, but
            // must never invalidate the already decoded/GPU-resident frames.
            sequenceSession_.BeginFpsRetarget();
            ReevaluateSequenceBufferAfterFpsChange();
        } else if (IsSequenceWorkspace() && normalizeText) {
            RestartSequenceTimer();
            UpdateTitle();
        }
    }

    void AttachSequenceNumericScrub(HWND edit, UINT cid) {
        if (!edit) return;
        fasticc::numeric_scrub::NumericScrubCallbacks cb;
        cb.unfocusTarget = hwnd_;
        cb.forwardWheelToParent = false;
        if (cid == kEditSequenceFrame) {
            cb.canInteract = [this, edit] {
                return SequenceActive() && IsWindowEnabled(edit) != FALSE;
            };
            cb.getSpec = [this] {
                fasticc::numeric_scrub::NumericScrubStepSpec spec{};
                spec.minValue = 1.0;
                spec.maxValue = static_cast<double>(std::max<std::size_t>(1u, sequenceSession_.Frames().size()));
                spec.defaultValue = 1.0;
                spec.normalStep = 1.0;
                spec.normalPixelsPerStepDip = 4.0;
                spec.shiftStep = 10.0;
                spec.shiftPixelsPerStepDip = 12.0;
                spec.ctrlStep = 1.0;
                spec.ctrlPixelsPerStepDip = 12.0;
                return spec;
            };
            cb.getValue = [this] {
                return static_cast<double>(sequenceSession_.Cursor() + 1u);
            };
            cb.onScrubValue = [this, edit](double val, fasticc::numeric_scrub::ScrubModifier) {
                if (!SequenceActive()) return;
                const std::size_t count = std::max<std::size_t>(1u, sequenceSession_.Frames().size());
                const std::size_t target = static_cast<std::size_t>(std::clamp<long long>(
                    std::llround(val), 1ll, static_cast<long long>(count))) - 1u;
                TryShowSequenceFrame(target, true);
                sequenceSession_.BeginFrameControlUpdate();
                SetControlTextIfChanged(edit, std::to_wstring(sequenceSession_.Cursor() + 1u));
                sequenceSession_.EndFrameControlUpdate();
                RedrawWindow(edit, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
            };
            cb.onEndScrub = [this](bool commit, bool changed, double startValue) {
                if (!commit && changed && SequenceActive()) {
                    const std::size_t count = std::max<std::size_t>(1u, sequenceSession_.Frames().size());
                    const std::size_t target = static_cast<std::size_t>(std::clamp<long long>(
                        std::llround(startValue), 1ll, static_cast<long long>(count))) - 1u;
                    TryShowSequenceFrame(target, true);
                }
            };
            cb.onReset = [this, edit] {
                if (!SequenceActive()) return;
                TryShowSequenceFrame(0u, true);
                sequenceSession_.BeginFrameControlUpdate();
                SetControlTextIfChanged(edit, std::to_wstring(sequenceSession_.Cursor() + 1u));
                sequenceSession_.EndFrameControlUpdate();
            };
        } else {
            cb.canInteract = [this, edit] {
                return IsSequenceWorkspace() && !SequenceUsesEmbeddedAnimation() && IsWindowEnabled(edit) != FALSE;
            };
            cb.getSpec = [] {
                fasticc::numeric_scrub::NumericScrubStepSpec spec{};
                spec.minValue = static_cast<double>(kMinimumSequenceFps);
                spec.maxValue = static_cast<double>(kMaximumSequenceFps);
                spec.defaultValue = 30.0;
                spec.normalStep = 1.0;
                spec.normalPixelsPerStepDip = 4.0;
                spec.shiftStep = 5.0;
                spec.shiftPixelsPerStepDip = 12.0;
                spec.ctrlStep = 1.0;
                spec.ctrlPixelsPerStepDip = 12.0;
                return spec;
            };
            cb.getValue = [this] {
                return static_cast<double>(sequenceSession_.Fps());
            };
            cb.onScrubValue = [this, edit](double val, fasticc::numeric_scrub::ScrubModifier) {
                if (!IsSequenceWorkspace() || SequenceUsesEmbeddedAnimation()) return;
                const int fps = std::clamp(static_cast<int>(std::lround(val)), kMinimumSequenceFps, kMaximumSequenceFps);
                sequenceSession_.SetFps(fps);
                sequenceSession_.BeginFpsControlUpdate();
                SetControlTextIfChanged(edit, std::to_wstring(fps));
                sequenceSession_.EndFpsControlUpdate();
                RedrawWindow(edit, nullptr, nullptr, RDW_INVALIDATE | RDW_NOERASE | RDW_UPDATENOW);
            };
            cb.onEndScrub = [this, edit](bool commit, bool changed, double startValue) {
                if (!IsSequenceWorkspace() || SequenceUsesEmbeddedAnimation()) return;
                if (!commit && changed) {
                    const int restoreFps = std::clamp(static_cast<int>(std::lround(startValue)),
                        kMinimumSequenceFps, kMaximumSequenceFps);
                    sequenceSession_.SetFps(restoreFps);
                    sequenceSession_.BeginFpsControlUpdate();
                    SetControlTextIfChanged(edit, std::to_wstring(restoreFps));
                    sequenceSession_.EndFpsControlUpdate();
                    return;
                }
                if (commit && changed) {
                    if (settings_.lastSequenceFps != sequenceSession_.Fps()) {
                        settings_.lastSequenceFps = sequenceSession_.Fps();
                        QueueSettingsSave();
                    }
                    sequenceSession_.BeginFpsRetarget();
                    ReevaluateSequenceBufferAfterFpsChange();
                }
            };
            cb.onReset = [this, edit] {
                if (!IsSequenceWorkspace() || SequenceUsesEmbeddedAnimation()) return;
                const int defFps = std::clamp(30, kMinimumSequenceFps, kMaximumSequenceFps);
                if (sequenceSession_.Fps() == defFps) return;
                sequenceSession_.SetFps(defFps);
                sequenceSession_.BeginFpsControlUpdate();
                SetControlTextIfChanged(edit, std::to_wstring(defFps));
                sequenceSession_.EndFpsControlUpdate();
                if (settings_.lastSequenceFps != defFps) {
                    settings_.lastSequenceFps = defFps;
                    QueueSettingsSave();
                }
                sequenceSession_.BeginFpsRetarget();
                ReevaluateSequenceBufferAfterFpsChange();
            };
        }
        fasticc::numeric_scrub::AttachNumericScrubEdit(edit, std::move(cb));
    }

    UINT SequenceIntervalMs() const {
        if (SequenceUsesEmbeddedAnimation() && sequenceSession_.AnimatedSource() &&
            !sequenceSession_.AnimatedSource()->animationDelaysMs.empty()) {
            UINT minimumDelay = 60000u;
            for (UINT delay : sequenceSession_.AnimatedSource()->animationDelaysMs) {
                minimumDelay = std::min(minimumDelay, fasticc::NormalizeAnimationDelayMs(delay));
            }
            return std::max<UINT>(1u, minimumDelay);
        }
        const int fps = std::clamp(sequenceSession_.Fps(), kMinimumSequenceFps, kMaximumSequenceFps);
        return static_cast<UINT>(std::max(1, (1000 + fps / 2) / fps));
    }

    size_t EstimatedSequenceFrameBytes() const {
        if (currentImage_ && currentImage_->width > 0 && currentImage_->height > 0) {
            const UINT longest = std::max(currentImage_->width, currentImage_->height);
            const UINT proxyEdge = SequenceProxyEdge();
            const double scale = longest > proxyEdge
                ? static_cast<double>(proxyEdge) / static_cast<double>(longest)
                : 1.0;
            const size_t width = std::max<size_t>(
                1u, static_cast<size_t>(std::llround(currentImage_->width * scale)));
            const size_t height = std::max<size_t>(
                1u, static_cast<size_t>(std::llround(currentImage_->height * scale)));
            return std::max<size_t>(1u, width * height * 4u);
        }
        return 1920u * 1080u * 4u;
    }

    fasticc::SequenceBufferPlan CurrentSequenceBufferPlan() const {
        return fasticc::BuildSequenceBufferPlan(
            sequenceSession_.Frames().size(),
            sequenceSession_.Fps(),
            fasticc::runtime::kSequenceBufferSeconds,
            MaximumGpuCacheBytes(),
            EstimatedSequenceFrameBytes());
    }

    size_t SequenceAvailableFramesAhead() const noexcept {
        if (!SequenceActive() || sequenceSession_.Frames().empty() || sequenceSession_.Cursor() >= sequenceSession_.Frames().size()) return 0u;
        return settings_.sequenceAutoLoop
            ? sequenceSession_.Frames().size() - 1u
            : sequenceSession_.Frames().size() - sequenceSession_.Cursor() - 1u;
    }

    fasticc::SequenceBufferPlan EffectiveSequenceBufferPlan() const {
        fasticc::SequenceBufferPlan plan = CurrentSequenceBufferPlan();
        const size_t available = SequenceAvailableFramesAhead();
        plan.desiredFrames = std::min(plan.desiredFrames, available);
        plan.initialFrames = std::min(plan.initialFrames, available);
        plan.resumeFrames = std::min(plan.resumeFrames, available);
        plan.fallbackFrames = std::min(plan.fallbackFrames, plan.resumeFrames);
        return plan;
    }

    size_t DesiredSequenceBufferFrames() const {
        return EffectiveSequenceBufferPlan().desiredFrames;
    }

    size_t InitialSequenceBufferFrames() const {
        return EffectiveSequenceBufferPlan().initialFrames;
    }

    size_t ResumeSequenceBufferFrames() const {
        return EffectiveSequenceBufferPlan().resumeFrames;
    }

    UINT SequenceProxyEdge() const {
        const RECT viewport = ImageViewportRect();
        const UINT width = static_cast<UINT>(std::max<LONG>(1, viewport.right - viewport.left));
        const UINT height = static_cast<UINT>(std::max<LONG>(1, viewport.bottom - viewport.top));
        const UINT desired = static_cast<UINT>(std::llround(
            static_cast<double>(std::max(width, height)) * 1.15));
        return std::clamp(desired, kSequenceProxyMinimumEdge, kSequenceProxyMaximumEdge);
    }

    void RebaseSequenceClock() {
        QueryPerformanceCounter(&sequenceClockOrigin_);
        sequenceClockOriginCursor_ = sequenceSession_.Cursor();
        if (SequenceUsesEmbeddedAnimation()) {
            sequenceSession_.SetAnimationClockOffsetMs(EmbeddedAnimationFrameStartMs(sequenceSession_.Cursor()));
        }
    }

    void StopSequenceTimer() {
        playbackTicker_.Stop();
        if (usingFallbackSequenceTimer_) {
            KillTimer(hwnd_, kFallbackSequenceTimerId);
            usingFallbackSequenceTimer_ = false;
        }
        sequenceTimerRunning_ = false;
    }

    void StartSequenceTimer() {
        StopSequenceTimer();
        if (windowMinimized_) {
            resumeSequenceAfterMinimize_ = sequenceSession_.Playing() && SequenceActive();
            return;
        }
        if (!sequenceSession_.Playing() || !SequenceActive() || !currentImage_ || !bitmap_) {
            return;
        }
        RebaseSequenceClock();
        // The ticker only wakes the UI. QPC remains the source of truth, so a
        // delayed wake-up causes frame dropping rather than slow-motion play.
        const UINT interval = std::clamp<UINT>(SequenceIntervalMs() / 2u, 4u, 16u);
        sequenceTimerRunning_ = playbackTicker_.Start(hwnd_, kMessageSequenceTick, interval);
        if (!sequenceTimerRunning_) {
            // Last-resort fallback for systems where high-resolution waitable
            // timers cannot be created. QPC still keeps elapsed time correct.
            sequenceTimerRunning_ = SetTimer(hwnd_, kFallbackSequenceTimerId, interval, nullptr) != 0u;
            usingFallbackSequenceTimer_ = sequenceTimerRunning_;
            if (!sequenceTimerRunning_) {
                // Keep UI state truthful if neither scheduler is available.
                sequenceSession_.MarkTimerUnavailable();
            }
        } else {
            usingFallbackSequenceTimer_ = false;
        }
    }

    void RestartSequenceTimer() {
        if (sequenceSession_.Playing() && SequenceActive()) {
            StartSequenceTimer();
        } else {
            StopSequenceTimer();
        }
    }

    bool IsPrefetchFailedForEpochLocked(const std::wstring& path, uint64_t epoch) const {
        return imageCache_.IsPrefetchFailedForEpoch(LogicalCacheKey(path), epoch);
    }

    static bool PrefetchQualitySatisfies(
        UINT availableEdge, bool availableSequenceProxy,
        UINT requestedEdge, bool requestedSequenceProxy) noexcept {
        return fasticc::ImageCacheRuntime::PrefetchQualitySatisfies(
            availableEdge, availableSequenceProxy, requestedEdge, requestedSequenceProxy);
    }

    bool SequenceCachedQualitySatisfies(
        const std::wstring& path,
        UINT requestedEdge) {
        if (!SequenceActive() || path.empty()) return false;
        const LogicalPathKey key = LogicalCacheKey(path);
        const FileIdentityRecord identity = CachedFolderIdentity(path);
        if (!identity.valid) return false;
        const auto cached = imageCache_.LookupCpuImage(key, identity).image;
        if (cached && fasticc::RasterQualitySatisfies(*cached, requestedEdge)) return true;
        const auto proxy = imageCache_.LookupInteractiveDisplayProxy(key, identity).image;
        if (proxy && fasticc::RasterQualitySatisfies(*proxy, requestedEdge)) return true;
        GpuFrameEntry gpu{};
        return imageCache_.PeekGpuFrame(key, gpu) && gpu.bitmap &&
            SameFileIdentity(identity, gpu.identity) &&
            fasticc::RasterQualitySatisfies(gpu, requestedEdge);
    }


    bool IsSequenceFrameFailed(size_t index) {
        if (SequenceUsesEmbeddedAnimation()) return false;
        if (index >= sequenceSession_.Frames().size()) return false;
        return imageCache_.IsSequencePrefetchFailed(LogicalCacheKey(sequenceSession_.Frames()[index]));
    }

    size_t SequenceFailedCount() const noexcept {
        if (SequenceUsesEmbeddedAnimation()) return 0u;
        return std::min(imageCache_.SequencePrefetchFailedCount(), sequenceSession_.Frames().size());
    }

    size_t BufferedSequenceFramesAhead(size_t maximum) {
        if (!SequenceActive() || maximum == 0) {
            return 0;
        }
        if (SequenceUsesEmbeddedAnimation()) {
            return std::min(maximum, SequenceAvailableFramesAhead());
        }
        size_t buffered = 0;
        const size_t count = std::min(maximum, sequenceSession_.Frames().size() - 1u);
        for (size_t offset = 1; offset <= count; ++offset) {
            size_t index = 0;
            if (!SequenceIndexAhead(sequenceSession_.Cursor(), offset, index)) break;
            // Playback buffering is a GPU boundary. CPU quality is sufficient
            // to suppress duplicate worker demand, but it cannot advance the
            // timer until the frame can be selected without another upload.
            if (!IsSequenceFrameGpuReady(index)) {
                if (IsSequenceFrameFailed(index)) {
                    ++buffered;
                    continue;
                }
                break;
            }
            ++buffered;
        }
        return buffered;
    }

    bool IsSequenceFrameGpuReady(size_t index) {
        if (SequenceUsesEmbeddedAnimation()) return index < sequenceSession_.Frames().size();
        if (index >= sequenceSession_.Frames().size()) return false;
        const std::wstring& path = sequenceSession_.Frames()[index];
        const FileIdentityRecord identity = CachedFolderIdentity(path);
        GpuFrameEntry gpu{};
        return identity.valid && imageCache_.PeekGpuFrame(LogicalCacheKey(path), gpu) &&
            gpu.bitmap && SameFileIdentity(identity, gpu.identity) &&
            fasticc::RasterQualitySatisfies(gpu, SequenceProxyEdge());
    }

    size_t SequenceGpuReadyCount(std::vector<std::uint8_t>* readyOut = nullptr) {
        const size_t frameCount = sequenceSession_.Frames().size();
        if (SequenceUsesEmbeddedAnimation()) {
            if (readyOut) readyOut->assign(frameCount, 1u);
            return frameCount;
        }
        if (readyOut) readyOut->assign(frameCount, 0u);
        size_t ready = 0u;
        for (size_t index = 0u; index < frameCount; ++index) {
            if (IsSequenceFrameGpuReady(index)) {
                if (readyOut) (*readyOut)[index] = 1u;
                ++ready;
            }
        }
        return ready;
    }

    bool SequenceCanStayFullyResident() const {
        if (!SequenceActive() || sequenceSession_.Frames().empty()) return false;
        if (SequenceUsesEmbeddedAnimation()) return true;
        const size_t frameBytes = EstimatedSequenceFrameBytes();
        if (frameBytes == 0 ||
            sequenceSession_.Frames().size() > std::numeric_limits<size_t>::max() / frameBytes) {
            return false;
        }
        const size_t required = sequenceSession_.Frames().size() * frameBytes;
        return required <= MaximumGpuCacheBytes();
    }

    void UpdateSequenceResidentState(std::vector<std::uint8_t>* readyOut = nullptr) {
        if (SequenceUsesEmbeddedAnimation()) {
            if (readyOut) readyOut->assign(sequenceSession_.Frames().size(), SequenceActive() ? 1u : 0u);
            sequenceSession_.SetGpuResidency(
                SequenceActive() ? sequenceSession_.Frames().size() : 0u, SequenceActive());
            return;
        }
        sequenceSession_.SetAllFramesResident(SequenceActive() &&
            SequenceGpuReadyCount(readyOut) + SequenceFailedCount() >= sequenceSession_.Frames().size());
    }


    void ResetSequenceBufferUiState() {
        sequenceSession_.ResetBufferUi();
    }

    void UpdateSequenceBufferUiState() {
        if (!SequenceActive()) {
            ResetSequenceBufferUiState();
            return;
        }
        const size_t frameCount = sequenceSession_.Frames().size();
        if (frameCount == 0) return;
        const size_t aheadTarget = DesiredSequenceBufferFrames();
        const size_t desired = aheadTarget == 0u
            ? 0u
            : std::min(aheadTarget + 1u, frameCount);
        const bool currentResolved = IsSequenceFrameGpuReady(sequenceSession_.Cursor()) ||
            IsSequenceFrameFailed(sequenceSession_.Cursor());
        const size_t contiguousReady = desired > 0u && currentResolved
            ? 1u + BufferedSequenceFramesAhead(desired - 1u)
            : 0u;
        sequenceSession_.UpdateBufferUi(
            desired,
            contiguousReady,
            sequenceSession_.AllFramesResident());
    }

    bool IsProtectedGpuSequencePath(const std::wstring& path) const {
        if (!SequenceActive() || SequenceUsesEmbeddedAnimation()) return false;
        if (sequenceSession_.AllFramesResident() || SequenceCanStayFullyResident()) {
            return std::any_of(
                sequenceSession_.Frames().begin(), sequenceSession_.Frames().end(),
                [&](const std::wstring& frame) { return SamePath(frame, path); });
        }

        const size_t forward = std::min(
            DesiredSequenceBufferFrames(), sequenceSession_.Frames().size() - 1u);
        for (size_t offset = 0; offset <= forward; ++offset) {
            size_t index = 0;
            if (!SequenceIndexAhead(sequenceSession_.Cursor(), offset, index)) break;
            if (SamePath(sequenceSession_.Frames()[index], path)) return true;
        }

        if (settings_.sequenceAutoLoop) {
            const size_t loopWarmup = std::min(
                ResumeSequenceBufferFrames(), sequenceSession_.Frames().size());
            for (size_t index = 0; index < loopWarmup; ++index) {
                if (SamePath(sequenceSession_.Frames()[index], path)) return true;
            }
        }
        return false;
    }

    void ReleaseSequenceCpuCopyIfGpuResident(const std::wstring& path) {
        if (!SequenceActive() || !imageCache_.HasGpuFrame(LogicalCacheKey(path))) return;
        imageCache_.EraseSequenceProxyCpuImage(
            LogicalCacheKey(path));
    }

    void RefreshSequencePlaybackMode() {
        const bool terminalWithoutAheadFrames = !SequenceUsesEmbeddedAnimation() &&
            !settings_.sequenceAutoLoop && SequenceAvailableFramesAhead() == 0u;
        const fasticc::SequenceBufferPlan plan = terminalWithoutAheadFrames
            ? fasticc::SequenceBufferPlan{}
            : EffectiveSequenceBufferPlan();
        const size_t maximum = terminalWithoutAheadFrames
            ? 0u
            : std::max(plan.resumeFrames, plan.initialFrames);
        const size_t contiguous = terminalWithoutAheadFrames
            ? 0u
            : BufferedSequenceFramesAhead(maximum);
        const auto change = sequenceSession_.ReconcilePlayback(
            SequenceUsesEmbeddedAnimation(),
            SequenceActive(),
            terminalWithoutAheadFrames,
            contiguous,
            plan);
        if (change.bufferingChanged) UpdateToolbarState();
        if (change.modeChanged) UpdateTitle();
    }

    void TryStartBufferedSequencePlayback() {
        if (!SequenceActive() || !currentImage_ || !bitmap_) return;
        if (SequenceUsesEmbeddedAnimation()) {
            if (!sequenceSession_.PlaybackRequested()) return;
            sequenceSession_.StartBufferedPlayback(true);
            StartSequenceTimer();
            UpdateToolbarState();
            UpdateTitle();
            return;
        }
        UploadSequenceFramesToGpu(12);
        if (sequenceSession_.FpsRetargetPending()) {
            ReevaluateSequenceBufferAfterFpsChange();
            return;
        }
        if (!sequenceSession_.PlaybackRequested()) return;
        const size_t required = sequenceSession_.StartedOnce()
            ? ResumeSequenceBufferFrames()
            : InitialSequenceBufferFrames();
        const size_t buffered = BufferedSequenceFramesAhead(required);
        if (buffered < required) {
            sequenceSession_.RequestPlaybackWarmup();
            StopSequenceTimer();
            QueueSequencePrefetch(sequenceSession_.Cursor());
            UpdateToolbarState();
            UpdateTitle();
            return;
        }
        sequenceSession_.StartBufferedPlayback();
        UpdateSequenceResidentState();
        UpdateSequenceBufferUiState();
        QueueSequencePrefetch(sequenceSession_.Cursor());
        StartSequenceTimer();
        UpdateToolbarState();
        UpdateTitle();
    }

    void ArmSettledBrowseGpuHotRingWarm() {
        if (shuttingDown_.load()) return;
        // Always retire an older centre's timer first. A fresh discrete step can
        // arrive after the previous centre armed GPU warming but before WM_TIMER
        // is dispatched; the new centre must own any subsequent upload.
        KillTimer(hwnd_, kBrowseGpuHotRingWarmTimerId);
        if (navigationState_.fast || navigationHeldKey_ != 0) return;
        // Queue GPU hot-ring work as a low-priority timer rather than uploading
        // several speculative neighbours inline on the UI thread. During the
        // first ~180 ms WarmSettledBrowseGpuHotRing limits itself to N+/-1; the
        // expanded-prefetch timer re-arms this after quiet settle for N+/-2.
        SetTimer(hwnd_, kBrowseGpuHotRingWarmTimerId, 1u, nullptr);
    }

    size_t WarmSettledBrowseGpuHotRing(size_t maximumUploads = 1u) {
        if (maximumUploads == 0u || workspaceMode_ != WorkspaceMode::Normal ||
            SequenceActive() || IsCompareVisualMode() || windowMinimized_ ||
            navigationState_.fast || navigationHeldKey_ != 0 ||
            imageLoad_.IsForegroundActive() || imageCache_.IsViewportPrefetchPaused() ||
            zoomAnimating_ || panning_ || files_.empty() || currentIndex_ >= files_.size() ||
            CurrentFileUsesStandaloneViewer()) {
            return 0u;
        }
        const ULONGLONG warmNow = GetTickCount64();
        const bool quietSettled =
            navigationState_.lastTickMs == 0u || warmNow < navigationState_.lastTickMs ||
            warmNow - navigationState_.lastTickMs >= kBrowseExpandedPrefetchSettleMs;

        const int direction = navigationState_.lastDirection < 0 ? -1 : 1;
        // A discrete single-step still benefits from GPU-ready immediate
        // neighbours before the 180 ms expanded-working-set gate. Keep only
        // N+/-1 eligible in that interaction-critical window; N+/-2 joins after
        // quiet settle. GPU hot-ring order is deliberately local and balanced:
        // forward 1 -> reverse 1 -> forward 2 -> reverse 2. The wider CPU
        // working-set authority remains forward-biased independently.
        const std::vector<int> offsets = quietSettled
            ? std::vector<int>{direction, -direction, direction * 2, -direction * 2}
            : std::vector<int>{direction, -direction};
        size_t uploaded = 0u;
        std::vector<std::pair<LogicalPathKey, bool>> residentHotRing;
        residentHotRing.reserve(offsets.size());
        for (const int offset : offsets) {
            const auto resolved = ResolveDirectionalImageCandidatePath(offset);
            if (!resolved) continue;
            const std::wstring candidate = *resolved;
            if (!ViewportPrefetchPolicy(candidate)) continue;

            FileIdentityRecord identity{};
            std::shared_ptr<DecodedImage> image = GetCachedViewportImage(candidate, &identity);
            if (!image) image = GetCachedAnimationBrowseImage(candidate, &identity);
            if (!image) continue;

            const LogicalPathKey candidateKey = LogicalCacheKey(candidate);
            const bool nativeDetail = !image->displayProxy && !image->sequenceProxy && !image->IsAnimated();
            ID2D1Bitmap* existing = nullptr;
            if (AcquireNormalGpuBitmap(candidate, image, &existing, &identity)) {
                SafeRelease(existing);
                residentHotRing.emplace_back(candidateKey, nativeDetail);
                continue;
            }
            SafeRelease(existing);

            if (!CacheNormalGpuBitmap(candidate, image, &identity)) continue;
            const bool retained = nativeDetail
                ? imageCache_.HasNativeGpuFrame(candidateKey)
                : imageCache_.HasGpuFrame(candidateKey);
            const bool evictedHigherPriority = std::any_of(
                residentHotRing.begin(), residentHotRing.end(),
                [&](const auto& entry) {
                    if (entry.first == candidateKey) return false;
                    return !(entry.second
                        ? imageCache_.HasNativeGpuFrame(entry.first)
                        : imageCache_.HasGpuFrame(entry.first));
                });
            if (!retained || evictedHigherPriority) {
                // Stop re-arming the 1 ms warm timer once byte pressure or cache
                // bounds begin evicting earlier hot-ring entries; otherwise the
                // next tick immediately re-uploads and thrashes endlessly.
                return 0u;
            }
            ++uploaded;
            if (BrowseDiagEnabled()) {
                fasticc::AppendDiagnosticLog(L"NAV_DIAG",
                    L"event=gpu_warm qpc=" + std::to_wstring(fasticc::QueryPerformanceTicks()) +
                    L" serial=" + std::to_wstring(navigationActiveSerial_) +
                    L" offset=" + std::to_wstring(offset) +
                    L" w=" + std::to_wstring(image->width) +
                    L" h=" + std::to_wstring(image->height) +
                    L" path=" + candidate);
            }
            fasticc::AppendDiagnosticLogVerbose(
                L"VIEWPORT_GPU_READY",
                L"offset=" + std::to_wstring(offset) +
                L" size=" + std::to_wstring(image->width) + L"x" +
                    std::to_wstring(image->height) +
                L" path=" + candidate);
            if (uploaded >= maximumUploads) break;
        }
        return uploaded;
    }

    void HandlePrefetchReady() {
        imageCache_.ClearPrefetchNotificationPending(false);
        // A completion message may already be queued when a wheel/resize gesture
        // cancels speculative work. Do not let that stale notification restart GPU
        // promotion, version-display prefetch, or thumbnail repaint churn mid-gesture.
        if (!SequenceActive() && imageCache_.IsViewportPrefetchPaused()) {
            // Data may already be in cache. Preserve a UI-service retry so the
            // thumbnail is invalidated after the gesture instead of staying white.
            imageCache_.MarkPrefetchUiServiceRetryNeeded();
            RefreshUiFeedbackTicker();
            return;
        }
        if (SequenceActive()) {
            const size_t uploaded = UploadSequenceFramesToGpu(8);
            if (uploaded == 8) {
                if (imageCache_.TryMarkPrefetchNotificationPending(false)) {
                    PostMessageW(hwnd_, kMessagePrefetchReady, 0, 0);
                }
            }
        } else {
            const bool navigationHandoffCommitted = TryCommitNavigationPrefetchHandoff();
            if (navigationHandoffCommitted) {
                // DisplayLoadedImage has armed the first frame. Do not keep this
                // posted prefetch-completion handler busy with thumbnail/Compare/
                // Native housekeeping ahead of WM_PAINT. The post-first-paint
                // handler owns those browse continuations.
                return;
            }
            if (NavigationPrefetchHandoffCurrent() &&
                !imageCache_.IsBrowsePrefetchPathInFlight(
                    LogicalCacheKey(navigationPrefetchHandoff_.path),
                    navigationPrefetchHandoff_.prefetchEpoch)) {
                const std::wstring unhandedPath = navigationPrefetchHandoff_.path;
                ClearNavigationPrefetchHandoff();
                fasticc::AppendDiagnosticLog(
                    L"NAV_PREFETCH_HANDOFF", L"fallback reason=prefetch-ready-miss path=" + unhandedPath);
                LoadCurrent(false, false);
                return;
            }
            ArmSettledBrowseGpuHotRingWarm();
            if (!imageLoad_.IsForegroundActive()) QueueProactiveFolderPrefetch();
        }
        if (sequenceSession_.FpsRetargetPending()) {
            ReevaluateSequenceBufferAfterFpsChange();
        } else if (sequenceSession_.PlaybackRequested()) {
            if (sequenceSession_.Playing()) {
                QueueSequencePrefetch(sequenceSession_.Cursor());
            } else {
                TryStartBufferedSequencePlayback();
            }
        }
        // Prefetch completion only changes the sequence ruler. Invalidating the
        // entire toolbar panel made native child edits/buttons repaint on every
        // decoded frame and caused the intermittent flash seen during playback.
        const D2D1_RECT_F timeline = SequenceTimelineRect();
        RECT dirty{
            static_cast<LONG>(std::floor(timeline.left - UiF(2.0f))),
            static_cast<LONG>(std::floor(timeline.top - UiF(2.0f))),
            static_cast<LONG>(std::ceil(timeline.right + UiF(2.0f))),
            static_cast<LONG>(std::ceil(timeline.bottom + UiF(2.0f)))};
        InvalidateRect(hwnd_, &dirty, FALSE);
        if (workspaceMode_ == WorkspaceMode::Normal && normalThumbnailBrowserState_.visible) {
            if (RefreshVisibleThumbnailMetadataFromCache()) {
                InvalidateNormalThumbnailBrowserCandidateCache();
                QueueNormalThumbnailBrowserPrefetch();
            } else if (normalThumbnailBrowserState_.prefetchPending &&
                       imageCache_.PendingThumbnailPrefetchCount() == 0u &&
                       imageCache_.InFlightThumbnailPrefetchCount() == 0u) {
                QueueNormalThumbnailBrowserPrefetch();
            }
            if (folderBrowse_.ThumbnailFilter().similarityEnabled) QueueVisibleThumbnailSimilarityWork();
            InvalidateImageViewport();
        }
        if (temporaryGroupRuntime_.State().open) {
            // A persistent package thumbnail is only the first frame. As soon as
            // the normal asynchronous thumbnail lands, repaint the strip so the
            // higher-quality in-memory version replaces it immediately.
            QueueDirtyTemporaryGroupThumbnailCacheWrites();
            InvalidateTemporaryGroupVisuals();
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            // Empty compare panes are also thumbnail consumers. Previously their
            // decoded proxies landed in cache without invalidating this grid, so
            // cells could stay white until a mouse/resize event happened.
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                if (ComparePaneShowsThumbnailBrowser(pane)) InvalidateComparePane(pane);
                if (ComparePaneIsEmptyReplaceable(pane)) InvalidateComparePane(pane);
            }
            if (CompareCandidateStripVisible() && !compareCandidateStripCollapsed_) {
                InvalidateCompareCandidateStripVisuals();
            }
        }
        MaybeScheduleIdleRasterNative();
    }

    void HandlePrefetchFailed() {
        imageCache_.ClearPrefetchNotificationPending(true);
        // Failure/retirement notification can race a successful cache publish.
        // The completed selected frame wins before any foreground restart.
        if (NavigationPrefetchHandoffCurrent() && TryCommitNavigationPrefetchHandoff()) {
            return;
        }
        if (NavigationPrefetchHandoffCurrent() &&
            !imageCache_.IsBrowsePrefetchPathInFlight(
                LogicalCacheKey(navigationPrefetchHandoff_.path),
                navigationPrefetchHandoff_.prefetchEpoch)) {
            const std::wstring failedPath = navigationPrefetchHandoff_.path;
            ClearNavigationPrefetchHandoff();
            fasticc::AppendDiagnosticLog(
                L"NAV_PREFETCH_HANDOFF", L"fallback reason=prefetch-failed path=" + failedPath);
            LoadCurrent(false, false);
            return;
        }
        if (SequenceActive()) {
            UpdateSequenceResidentState();
            UpdateSequenceBufferUiState();
            if (sequenceSession_.FpsRetargetPending()) {
                ReevaluateSequenceBufferAfterFpsChange();
            } else if (sequenceSession_.PlaybackRequested()) {
                if (sequenceSession_.Playing()) QueueSequencePrefetch(sequenceSession_.Cursor());
                else TryStartBufferedSequencePlayback();
            }
        }
        const D2D1_RECT_F timeline = SequenceTimelineRect();
        RECT dirty{
            static_cast<LONG>(std::floor(timeline.left - UiF(2.0f))),
            static_cast<LONG>(std::floor(timeline.top - UiF(2.0f))),
            static_cast<LONG>(std::ceil(timeline.right + UiF(2.0f))),
            static_cast<LONG>(std::ceil(timeline.bottom + UiF(2.0f)))};
        InvalidateRect(hwnd_, &dirty, FALSE);
        if (workspaceMode_ == WorkspaceMode::Normal && normalThumbnailBrowserState_.visible) {
            normalThumbnailBrowserState_.prefetchPending = true;
            InvalidateImageViewport();
        }
        if (workspaceMode_ == WorkspaceMode::Compare) {
            for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                if (!ComparePaneShowsThumbnailBrowser(pane)) continue;
                const std::size_t roleIndex = CompareRoleIndex(CompareRoleAtPane(pane));
                compareThumbnailBrowserStates_[roleIndex].prefetchPending = true;
                InvalidateComparePane(pane);
            }
        }
        RefreshUiFeedbackTicker();
    }

    void ToggleSequencePlayback() {
        if (!SequenceActive()) {
            return;
        }
        if (sequenceSession_.PlaybackRequested() || sequenceSession_.Playing()) {
            sequenceSession_.StopPlayback();
            StopSequenceTimer();
        } else if (SequenceUsesEmbeddedAnimation()) {
            sequenceSession_.StartBufferedPlayback(true);
            StartSequenceTimer();
        } else {
            sequenceSession_.RequestPlaybackWarmup();
            QueueSequencePrefetch(sequenceSession_.Cursor());
            TryStartBufferedSequencePlayback();
        }
        UpdateSequencePositionControls(true);
        UpdateToolbarState();
        UpdateTitle();
    }

    void SetSequencePreviewEnabled(bool enabled) {
        // Direct-call guard: sequence preview must never replace another active workspace
        // or race a pending clipboard source replacement.
        if (enabled && (workspaceMode_ != WorkspaceMode::Normal || clipboardPasteBusy_)) return;
        if (enabled) EnsureSequenceControls();
        if (enabled && !IsSequenceWorkspace() && dirty_) {
            ShowCenteredMessageBox(
                hwnd_,
                L"请先保存或撤销当前图片的修改，再开启序列帧预览。",
                L"Qiewer",
                MB_OK | MB_ICONINFORMATION);
            return;
        }
        const bool wasProxy = currentImage_ && currentImage_->sequenceProxy;
        const bool wasSequenceWorkspace = IsSequenceWorkspace();
        if (enabled) {
            ExitColorSamplerForExclusiveWorkspace();
            }
        SetWorkspaceMode(enabled ? WorkspaceMode::Sequence : WorkspaceMode::Normal);
        imageCache_.SequenceBudgetMode().store(enabled);
        // Sequence starts from the conservative normal floor until its real
        // frame window raises the item limit. On exit, do not overwrite the
        // hardware-adaptive normal limit that UpdateResourceBudgetQuotas()
        // restores for this machine.
        if (enabled) cacheItemLimit_.store(kNormalCacheItemLimit);
        UpdateResourceBudgetQuotas();
        sequenceSession_.ResetPlaybackSession();
        sequenceSession_.MarkResidencyIncomplete();
        lastSequenceControlTick_ = 0;
        StopSequenceTimer();

        if (enabled) {
            const bool detected = DetectSequenceForCurrent();
            if (detected) {
                StopGifAnimation();
                if (SequenceUsesEmbeddedAnimation()) {
                    // Animated GIF/WebP frames are already decoded and memory-resident.
                    // Reuse them directly instead of feeding virtual frames through
                    // the file prefetch/cache pipeline. Playback keeps the source
                    // frame delays, including variable-delay animations.
                    currentImage_ = sequenceSession_.AnimatedSource();
                    currentAnimationFrame_ = sequenceSession_.Cursor();
                    sequenceSession_.StartBufferedPlayback(true);
                    TryShowSequenceFrame(sequenceSession_.Cursor(), false);
                    StartSequenceTimer();
                } else {
                    sequenceSession_.RequestPlaybackWarmup();
                    UploadSequenceFrameToGpu(sequenceSession_.Frames()[sequenceSession_.Cursor()], currentImage_);
                    QueueSequencePrefetch(sequenceSession_.Cursor());
                    TryStartBufferedSequencePlayback();
                }
            } else {
                // Availability may change between folder scan and click (file
                // rename/delete, format change). Never leave the toggle in a
                // pseudo-enabled state that the now-disabled button cannot exit.
                if (workspaceMode_ == WorkspaceMode::Sequence) SetWorkspaceMode(WorkspaceMode::Normal);
                imageCache_.SequenceBudgetMode().store(false);
                UpdateResourceBudgetQuotas();
                if (currentImage_) StartGifAnimation();
            }
        } else {
            // Keep completed numbered-image sequenceSession_.Frames()/GPU frames as a retained
            // session cache. Embedded animation frames are owned by currentImage_
            // itself, so their virtual sequence list must not leak into later files.
            const bool wasEmbeddedAnimation = SequenceUsesEmbeddedAnimation();
            const size_t embeddedResumeFrame = wasEmbeddedAnimation ? sequenceSession_.Cursor() : 0u;
            CancelSpeculativePrefetch();
            sequenceSession_.CompleteFrameLoad();
            if (wasEmbeddedAnimation) {
                sequenceSession_.ClearFrameCatalog();
                ResetEmbeddedAnimationSequenceState();
            }
            if (currentImage_) {
                if (wasEmbeddedAnimation && currentImage_->IsAnimated()) {
                    currentAnimationFrame_ = std::min(
                        embeddedResumeFrame, currentImage_->animationSrgbFrames.size() - 1u);
                    const auto& pixels = CurrentFramePixels();
                    if (bitmap_ && !pixels.empty()) {
                        bitmap_->CopyFromMemory(nullptr, pixels.data(), currentImage_->width * 4u);
                    }
                    StartGifAnimation(true);
                } else {
                    StartGifAnimation();
                }
            }
            if (wasProxy) {
                LoadCurrent();
            } else {
                QueueAdjacentPrefetch();
            }
        }

        // Settings opened from Sequence may clear the RAW/JPEG projection, but
        // a folder scan must not replace the live Sequence file list while that
        // workspace owns playback. Rebuild the projection only after the
        // existing Sequence owner has returned to Normal.
        if (!enabled && wasSequenceWorkspace &&
            folderBrowse_.RawJpegGroupProjectionRefreshPending()) {
            RefreshRawJpegGroupBrowseProjection();
        }

        LayoutToolbarButtons();
        UpdateToolbarState();
        UpdateTitle();
        ClampPan();
        InvalidateRect(hwnd_, nullptr, FALSE);
    }

    void SyncCurrentIndexToPath(const std::wstring& path) {
        for (size_t index = 0; index < files_.size(); ++index) {
            if (SamePath(files_[index], path)) {
                currentIndex_ = index;
                return;
            }
        }
    }

    bool SequenceIndexAhead(size_t cursor, size_t offset, size_t& index) const {
        if (sequenceSession_.Frames().empty() || cursor >= sequenceSession_.Frames().size()) return false;
        if (offset > std::numeric_limits<size_t>::max() - cursor) return false;
        const size_t absolute = cursor + offset;
        if (absolute < sequenceSession_.Frames().size()) {
            index = absolute;
            return true;
        }
        if (!settings_.sequenceAutoLoop) return false;
        index = absolute % sequenceSession_.Frames().size();
        return true;
    }

    void QueueSequencePrefetch(size_t cursor) {
        if (SequenceUsesEmbeddedAnimation()) return;
        if (!EnsurePrefetchWorkersStarted()) return;
        if (sequenceSession_.Frames().size() < 2 || cursor >= sequenceSession_.Frames().size()) return;
        UpdateSequenceResidentState();

        const UINT proxyEdge = SequenceProxyEdge();
        const bool fillEntireSequence = SequenceCanStayFullyResident();
        const size_t count = fillEntireSequence
            ? sequenceSession_.Frames().size() - 1u
            : DesiredSequenceBufferFrames();
        constexpr size_t kMaximumSequenceRequestsPerPass = 96u;
        const size_t protectedCount = std::min(
            count,
            std::max<size_t>(
                kMaximumSequenceRequestsPerPass,
                std::max(InitialSequenceBufferFrames(), ResumeSequenceBufferFrames())));
        cacheItemLimit_.store(std::max<size_t>(kNormalCacheItemLimit, protectedCount + 4u));
        const uint64_t epoch = imageCache_.CurrentPrefetchEpoch();
        const fasticc::UiAsyncTicket batchTicket = EnsurePrefetchTicket(epoch);

        std::vector<std::wstring> neighbourPaths;
        std::vector<std::wstring> additionalProtectedPaths;
        neighbourPaths.reserve(1u);
        additionalProtectedPaths.reserve(protectedCount);
        std::vector<PrefetchRequest> requests;
        requests.reserve(std::min(count, kMaximumSequenceRequestsPerPass));
        for (size_t offset = 0; offset <= count; ++offset) {
            size_t index = 0;
            if (!SequenceIndexAhead(cursor, offset, index)) break;
            const std::wstring& candidate = sequenceSession_.Frames()[index];
            if (offset == 1u) {
                neighbourPaths.push_back(candidate);
            } else if (offset <= protectedCount) {
                additionalProtectedPaths.push_back(candidate);
            }
            if (requests.size() >= kMaximumSequenceRequestsPerPass) continue;
            const bool cachedSatisfies = SequenceCachedQualitySatisfies(candidate, proxyEdge);
            if (cachedSatisfies) continue;
            requests.push_back(PrefetchRequest{
                candidate, proxyEdge, true, epoch, false, batchTicket, LogicalCacheKey(candidate)});
        }
        imageCache_.SetPrefetchProtection(
            LogicalCacheKey(sequenceSession_.Frames()[cursor]),
            LogicalCacheKeys(neighbourPaths), LogicalCacheKeys(additionalProtectedPaths));
        const std::uint64_t nowTick = GetTickCount64();
        for (auto iterator = requests.rbegin(); iterator != requests.rend(); ++iterator) {
            imageCache_.QueuePrefetchCandidate(
                std::move(*iterator), false, nowTick, kMaximumSequenceRequestsPerPass);
        }
    }

    void QueuePriorityPrefetch(const std::wstring& path) {
        if (SequenceUsesEmbeddedAnimation()) return;
        if (!EnsurePrefetchWorkersStarted()) return;
        const UINT proxyEdge = SequenceActive() ? SequenceProxyEdge() : 0u;
        const bool proxy = SequenceActive();
        const uint64_t epoch = imageCache_.CurrentPrefetchEpoch();
        const bool cachedSatisfies = !proxy
            ? SequenceCachedQualitySatisfies(path, 0u)
            : SequenceCachedQualitySatisfies(path, proxyEdge);
        imageCache_.QueuePrefetchCandidate(
            PrefetchRequest{
                path,
                proxyEdge,
                proxy,
                epoch,
                false,
                EnsurePrefetchTicket(epoch), LogicalCacheKey(path)},
            cachedSatisfies,
            GetTickCount64(),
            96u,
            true);
    }

    void InvalidateSequencePlaybackVisuals() {
        if (!hwnd_) return;
        const RECT viewport = ImagePresentationInvalidationRect();
        InvalidateRect(hwnd_, &viewport, FALSE);
        const D2D1_RECT_F timeline = SequenceTimelineRect();
        RECT timelineDirty{
            static_cast<LONG>(std::floor(timeline.left - UiF(2.0f))),
            static_cast<LONG>(std::floor(timeline.top - UiF(2.0f))),
            static_cast<LONG>(std::ceil(timeline.right + UiF(2.0f))),
            static_cast<LONG>(std::ceil(timeline.bottom + UiF(2.0f)))};
        InvalidateRect(hwnd_, &timelineDirty, FALSE);
    }

    void DisplaySequenceImage(
        const std::wstring& path,
        const std::shared_ptr<DecodedImage>& image) {
        if (!image) {
            return;
        }
        StopGifAnimation();
        currentImage_ = image;
        currentImageMatchesSource_ = true;
        currentAnimationFrame_ = 0;
        sequenceSession_.CompleteFrameLoad();
        SyncCurrentIndexToPath(path);
        RefreshCurrentImageFileInfo();
        UploadSequenceFrameToGpu(path, image);
        HRESULT hr = SelectGpuSequenceFrame(path) ? S_OK : UpdateOrRecreateD2DBitmap();
        if (FAILED(hr) || !bitmap_) {
            SetErrorTitle(L"无法创建序列帧显示图像");
            return;
        }
        ClampPan();
        UpdateSequencePositionControls();
        const ULONGLONG now = GetTickCount64();
        if (now - lastSequenceTitleTick_ >= 150u ||
            sequenceSession_.Cursor() == 0 || sequenceSession_.Cursor() + 1 == sequenceSession_.Frames().size()) {
            lastSequenceTitleTick_ = now;
            UpdateTitle();
        }
        const size_t resumeFrames = ResumeSequenceBufferFrames();
        if (BufferedSequenceFramesAhead(resumeFrames) < resumeFrames) {
            QueueSequencePrefetch(sequenceSession_.Cursor());
        }
        if (!fasticc::RasterQualitySatisfies(*image, SequenceProxyEdge())) {
            QueuePriorityPrefetch(path);
        }
        InvalidateSequencePlaybackVisuals();
    }

    bool DisplayGpuOnlySequenceFrame(const std::wstring& path, size_t index) {
        GpuFrameEntry found{};
        if (!imageCache_.PeekGpuFrame(LogicalCacheKey(path), found) || !found.bitmap ||
            found.width == 0 || found.height == 0 ||
            !SameFileIdentity(CachedFolderIdentity(path), found.identity)) {
            return false;
        }

        sequenceSession_.CommitDisplayedFrame(index);
        SyncCurrentIndexToPath(path);
        RefreshCurrentImageFileInfo(&found.identity);
        if (!gpuOnlySequenceImage_) {
            gpuOnlySequenceImage_ = std::make_shared<DecodedImage>();
        }
        gpuOnlySequenceImage_->width = found.width;
        gpuOnlySequenceImage_->height = found.height;
        gpuOnlySequenceImage_->sourceWidth = found.sourceWidth;
        gpuOnlySequenceImage_->sourceHeight = found.sourceHeight;
        gpuOnlySequenceImage_->maximumDecodedEdge = found.maximumDecodedEdge;
        gpuOnlySequenceImage_->displayProxy = found.displayProxy;
        gpuOnlySequenceImage_->sequenceProxy = found.displayProxy;
        gpuOnlySequenceImage_->usedEmbeddedIcc = false;
        gpuOnlySequenceImage_->ignoredBrokenIcc = false;
        gpuOnlySequenceImage_->fromRawPreview = false;
        gpuOnlySequenceImage_->fromPsdPreview = false;
        gpuOnlySequenceImage_->srgbPixels.clear();
        gpuOnlySequenceImage_->displayPixels.clear();
        currentImage_ = gpuOnlySequenceImage_;
        currentImageMatchesSource_ = true;
        currentAnimationFrame_ = 0;
        if (!SelectGpuSequenceFrame(path)) {
            return false;
        }
        imageCache_.SetCurrentCachePath(LogicalCacheKey(path));
        ClampPan();
        UpdateSequencePositionControls();
        const ULONGLONG now = GetTickCount64();
        if (now - lastSequenceTitleTick_ >= 150u ||
            sequenceSession_.Cursor() == 0 || sequenceSession_.Cursor() + 1 == sequenceSession_.Frames().size()) {
            lastSequenceTitleTick_ = now;
            UpdateTitle();
        }
        const size_t resumeFrames = ResumeSequenceBufferFrames();
        if (BufferedSequenceFramesAhead(resumeFrames) < resumeFrames) {
            QueueSequencePrefetch(sequenceSession_.Cursor());
        }
        if (!fasticc::RasterQualitySatisfies(found, SequenceProxyEdge())) {
            QueuePriorityPrefetch(path);
        }
        InvalidateSequencePlaybackVisuals();
        return true;
    }

    bool TryShowSequenceFrame(size_t index, bool directLoad = false) {
        if (!SequenceActive() || index >= sequenceSession_.Frames().size()) {
            return false;
        }
        if (SequenceUsesEmbeddedAnimation()) {
            if (!sequenceSession_.AnimatedSource() ||
                index >= sequenceSession_.AnimatedSource()->animationSrgbFrames.size()) {
                return false;
            }
            currentImage_ = sequenceSession_.AnimatedSource();
            currentImageMatchesSource_ = true;
            sequenceSession_.CommitDisplayedFrame(index);
            currentAnimationFrame_ = index;
            const auto& pixels = CurrentFramePixels();
            if (pixels.empty()) return false;
            HRESULT hr = bitmap_
                ? bitmap_->CopyFromMemory(nullptr, pixels.data(), currentImage_->width * 4u)
                : E_FAIL;
            if (FAILED(hr)) hr = RecreateD2DBitmap();
            if (FAILED(hr) || !bitmap_) return false;
            if (directLoad) {
                sequenceSession_.StopPlayback();
                StopSequenceTimer();
                RebaseSequenceClock();
            }
            ClampPan();
            UpdateSequencePositionControls(directLoad);
            const ULONGLONG now = GetTickCount64();
            if (now - lastSequenceTitleTick_ >= 150u ||
                sequenceSession_.Cursor() == 0u || sequenceSession_.Cursor() + 1u == sequenceSession_.Frames().size()) {
                lastSequenceTitleTick_ = now;
                UpdateTitle();
            }
            InvalidateSequencePlaybackVisuals();
            return true;
        }
        const std::wstring path = sequenceSession_.Frames()[index];
        const std::shared_ptr<DecodedImage> image = GetCachedImage(path, true);
        if (image) {
            sequenceSession_.CommitDisplayedFrame(index);
            DisplaySequenceImage(path, image);
            if (!fasticc::RasterQualitySatisfies(*image, SequenceProxyEdge())) {
                QueuePriorityPrefetch(path);
            }
            return true;
        }
        // CPU pixels may already have been evicted after upload. Keep playback
        // smooth by presenting the resident Direct2D bitmap without re-decoding.
        if (DisplayGpuOnlySequenceFrame(path, index)) {
            return true;
        }

        QueuePriorityPrefetch(path);
        if (directLoad) {
            sequenceSession_.BeginDirectFrameLoad(index);
            SyncCurrentIndexToPath(path);
            sequenceSession_.StopPlayback();
            StopSequenceTimer();
            CancelForegroundLoadOverlays();
            const uint64_t generation = imageLoad_.AdvanceGeneration();
            CancelPendingPrefetchForForeground();
            BeginOverlayLease(fasticc::OverlayLeaseKind::SequenceBuffering, generation, L"正在加载序列帧…");
            UpdateTitle();
            QueueCurrentDecode(path, generation, SequenceProxyEdge(), true);
            UpdateToolbarState();
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
        return false;
    }

    void StepSequence(int direction) {
        if (sequenceSession_.Frames().size() < 2) {
            return;
        }
        size_t target = sequenceSession_.Cursor();
        if (direction < 0) {
            target = sequenceSession_.Cursor() == 0 ? sequenceSession_.Frames().size() - 1 : sequenceSession_.Cursor() - 1;
        } else if (direction > 0) {
            target = (sequenceSession_.Cursor() + 1) % sequenceSession_.Frames().size();
        }
        for (size_t step = 0; step < sequenceSession_.Frames().size() && IsSequenceFrameFailed(target); ++step) {
            if (direction < 0) target = target == 0 ? sequenceSession_.Frames().size() - 1 : target - 1;
            else target = (target + 1) % sequenceSession_.Frames().size();
        }
        if (!IsSequenceFrameFailed(target)) TryShowSequenceFrame(target, true);
    }

    void AdvanceSequenceFrame() {
        if (!sequenceSession_.Playing() || !SequenceActive() || !currentImage_) {
            StopSequenceTimer();
            return;
        }
        if (qpcFrequency_.QuadPart <= 0) {
            RebaseSequenceClock();
            return;
        }

        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        const std::uint64_t elapsedTicks = now.QuadPart > sequenceClockOrigin_.QuadPart
            ? static_cast<std::uint64_t>(now.QuadPart - sequenceClockOrigin_.QuadPart)
            : 0u;
        if (SequenceUsesEmbeddedAnimation()) {
            const std::uint64_t elapsedMs = static_cast<std::uint64_t>(
                (static_cast<long double>(elapsedTicks) * 1000.0L) /
                static_cast<long double>(qpcFrequency_.QuadPart));
            const std::uint64_t timelinePosition = sequenceSession_.AnimationClockOffsetMs() >
                    std::numeric_limits<std::uint64_t>::max() - elapsedMs
                ? std::numeric_limits<std::uint64_t>::max()
                : sequenceSession_.AnimationClockOffsetMs() + elapsedMs;
            const fasticc::AnimationClockTarget target = fasticc::ResolveAnimationClockTarget(
                timelinePosition, sequenceSession_.AnimationTimelineState(), settings_.sequenceAutoLoop);
            if (target.frameIndex != sequenceSession_.Cursor()) {
                if (!TryShowSequenceFrame(target.frameIndex, false)) {
                    sequenceSession_.StopPlayback();
                    StopSequenceTimer();
                    UpdateToolbarState();
                    UpdateTitle();
                    return;
                }
            }
            if (target.reachedEnd) {
                sequenceSession_.StopPlayback();
                StopSequenceTimer();
                UpdateToolbarState();
                UpdateTitle();
            }
            return;
        }
        const fasticc::SequenceClockTarget clockTarget = fasticc::ResolveSequenceClockTarget(
            sequenceClockOriginCursor_,
            elapsedTicks,
            static_cast<std::uint64_t>(qpcFrequency_.QuadPart),
            sequenceSession_.Fps(),
            sequenceSession_.Frames().size(),
            settings_.sequenceAutoLoop);
        if (clockTarget.elapsedFrames == 0) {
            return;
        }

        const bool reachedEnd = clockTarget.reachedEnd;
        size_t target = clockTarget.frameIndex;
        if (IsSequenceFrameFailed(target)) {
            const size_t originalTarget = target;
            for (size_t step = 1; step < sequenceSession_.Frames().size(); ++step) {
                const size_t candidate = settings_.sequenceAutoLoop
                    ? (originalTarget + step) % sequenceSession_.Frames().size()
                    : originalTarget + step;
                if (candidate >= sequenceSession_.Frames().size()) break;
                if (!IsSequenceFrameFailed(candidate)) {
                    target = candidate;
                    break;
                }
            }
            if (IsSequenceFrameFailed(target)) {
                sequenceSession_.StopPlayback();
                StopSequenceTimer();
                UpdateToolbarState();
                UpdateTitle();
                return;
            }
        }
        if (target == sequenceSession_.Cursor()) {
            if (reachedEnd) {
                sequenceSession_.StopPlayback();
                StopSequenceTimer();
                UpdateToolbarState();
                UpdateTitle();
            }
            return;
        }

        // Playback never loops through a half-rendered cache. If the target
        // frame is missing, freeze the current image and pause the clock. The
        // prefetch completion handler restarts from this position only after a
        // contiguous resume buffer is available.
        if (!TryShowSequenceFrame(target, false)) {
            sequenceSession_.RequestPlaybackWarmup();
            StopSequenceTimer();
            QueuePriorityPrefetch(sequenceSession_.Frames()[target]);
            QueueSequencePrefetch(sequenceSession_.Cursor());
            UpdateToolbarState();
            UpdateTitle();
            return;
        }
        sequenceSession_.MarkPlaybackHealthy();
        if (reachedEnd) {
            sequenceSession_.StopPlayback();
            StopSequenceTimer();
            UpdateToolbarState();
            UpdateTitle();
        }
    }

    void SeekSequenceFromTimeline(int x, bool directLoad) {
        if (!SequenceActive()) {
            return;
        }
        const D2D1_RECT_F rect = SequenceTimelineRect();
        const float width = std::max(1.0f, rect.right - rect.left);
        const float ratio = std::clamp((static_cast<float>(x) - rect.left) / width, 0.0f, 1.0f);
        const size_t target = static_cast<size_t>(std::llround(
            ratio * static_cast<double>(sequenceSession_.Frames().size() - 1)));
        if (target != sequenceSession_.Cursor()) {
            TryShowSequenceFrame(target, directLoad);
        }
    }

    RECT ImageCanvasRect() const {
        // The real image canvas is the client area below the custom title bar.
        // The floating bottom toolbar is an overlay: once the user zooms or pans,
        // image pixels are allowed to continue underneath it all the way to the window edge.
        RECT client{};
        GetClientRect(hwnd_, &client);
        const LONG topOffset = std::min<LONG>(client.bottom, CustomTitleBarHeightPx());
        client.top = topOffset;
        return client;
    }

    bool IsOrdinaryJpegGeometryContext(const std::wstring& path) const {
        return workspaceMode_ == WorkspaceMode::Normal && !SequenceActive() &&
            !IsCompareVisualMode() && !editWorkspaceRuntime_.Active() &&
            !pdfRuntime_.DocumentActive() && fasticc::IsJpegFamilyExtension(path);
    }

    static fasticc::RasterViewDimensions RasterViewDimensionsForImage(
        const DecodedImage& image,
        const std::wstring& path,
        bool ordinaryJpegGeometryContext) noexcept {
        const bool geometryVerified = ordinaryJpegGeometryContext &&
            image.sourceGeometryVerified && !image.editPreview && !image.sequenceProxy &&
            !image.fromRawPreview && !image.fromPsdPreview;
        return fasticc::ResolveRasterViewDimensions(
            image.width, image.height, image.sourceWidth, image.sourceHeight,
            geometryVerified && fasticc::IsJpegFamilyExtension(path));
    }

    fasticc::RasterViewDimensions ViewportImageSize() const {
        if (CurrentHdrBrowse2D()) {
            return {static_cast<float>(previewBrowseSourceSize_.cx),
                static_cast<float>(previewBrowseSourceSize_.cy)};
        }
        if (!currentImage_) return {};
        if (editorCanvasLogicalView_) {
            if (const auto projection = CurrentCanvasScrubProjection())
                return {static_cast<float>(projection->width), static_cast<float>(projection->height)};
            const UINT width = currentImage_->outputWidth ? currentImage_->outputWidth :
                (currentImage_->sourceWidth ? currentImage_->sourceWidth : currentImage_->width);
            const UINT height = currentImage_->outputHeight ? currentImage_->outputHeight :
                (currentImage_->sourceHeight ? currentImage_->sourceHeight : currentImage_->height);
            return {static_cast<float>(width), static_cast<float>(height)};
        }
        return RasterViewDimensionsForImage(
            *currentImage_, displayedSourceIdentityPath_,
            IsOrdinaryJpegGeometryContext(displayedSourceIdentityPath_));
    }

    bool HasViewportImage() const {
        return CurrentHdrBrowse2D() || (currentImage_ && bitmap_);
    }

    fasticc::ViewportGeometry CurrentViewportGeometry() const {
        const RECT client = ImageCanvasRect();
        const D2D1_RECT_F toolbar = ToolbarPanelBaseRect();
        const float scale = static_cast<float>(currentDpi_ == 0 ? 96u : currentDpi_) / 96.0f;
        const auto image = ViewportImageSize();
        auto geometry = fasticc::BuildViewportGeometry(fasticc::ViewportGeometryInput{
            fasticc::RectF{static_cast<float>(client.left), static_cast<float>(client.top),
                static_cast<float>(client.right), static_cast<float>(client.bottom)},
            scale,
            fasticc::ToolbarBaseGeometry{
                fasticc::RectF{toolbar.left, toolbar.top, toolbar.right, toolbar.bottom},
                static_cast<float>(CurrentToolbarHeight()) / scale},
            fitMode_, HasViewportImage(),
            fasticc::SizeF{image.cx, image.cy},
            actualZoom_, fasticc::PointF{panX_, panY_},
            pdfRuntime_.DocumentActive() && pdfRuntime_.SearchPanelActive() &&
                !pdfRuntime_.PageSelectionActive()
                ? PdfSearchPanelRect().bottom + UiF(8.0f) : 0.0f});
        if (editWorkspaceRuntime_.Active() && !EditorInspectorSurfaceVisible()) {
            geometry.overlaySafeViewport = geometry.canvas;
            geometry.imageViewport = geometry.canvas;
        }
        if (EditorInspectorSurfaceVisible()) {
            const auto safe = CurrentEditorShellLayout().safeCanvas;
            geometry.fitViewport = {safe.left, safe.top, safe.right, safe.bottom};
            geometry.imageViewport = geometry.fitViewport;
            geometry.overlaySafeViewport = geometry.fitViewport;
            if (currentImage_ && image.cx > 0.0f && image.cy > 0.0f) {
                geometry.fitScale = std::max(0.0001f, std::min(
                    std::max(1.0f, safe.right - safe.left) / image.cx,
                    std::max(1.0f, safe.bottom - safe.top) / image.cy));
                if (fitMode_) {
                    geometry.scale = geometry.fitScale;
                    const float w = image.cx * geometry.scale;
                    const float h = image.cy * geometry.scale;
                    const float x = (safe.left + safe.right) * 0.5f;
                    const float y = (safe.top + safe.bottom) * 0.5f;
                    geometry.destination = {x - w * 0.5f, y - h * 0.5f, x + w * 0.5f, y + h * 0.5f};
                }
            }
        }
        return geometry;
    }

    RECT ImageViewportRect() const {
        // UI-safe viewport used by OCR, thumbnails and other bottom overlays.
        const auto rect = CurrentViewportGeometry().imageViewport;
        return RECT{static_cast<LONG>(rect.left), static_cast<LONG>(rect.top),
            static_cast<LONG>(rect.right), static_cast<LONG>(rect.bottom)};
    }

    RECT ImageFitViewportRect() const {
        // Initial image Fit is centered in the whole window. The floating toolbar
        // overlays the image instead of reserving a blank strip beneath it.
        const auto rect = CurrentViewportGeometry().fitViewport;
        return RECT{static_cast<LONG>(rect.left), static_cast<LONG>(rect.top),
            static_cast<LONG>(rect.right), static_cast<LONG>(rect.bottom)};
    }

    RECT ImagePresentationInvalidationRect() const {
        // ImageViewportRect() is only the initial Fit-safe area. It must never become
        // a permanent render clip. Every zoomed/panned single-image workspace and
        // every compare workspace owns the full client canvas; the toolbar is only
        // a floating overlay painted above that canvas.
        if (IsCompareVisualMode() || IsCollageMode()) return ImageCanvasRect();
        if (bitmap_) return ImageCanvasRect();
        if (normalThumbnailBrowserState_.visible || NormalThumbnailBrowserTransitionAnimating()) return ImageCanvasRect();
        if (advancedPreviewHost_.AdvancedActive() || advancedPreviewHost_.Browse2DActive() || modelStaticPreviewActive_) return ImageCanvasRect();
        return ImageViewportRect();
    }

    RECT OverlaySafeViewportRect() const {
        // Help/toasts/navigation/version-display geometry is anchored to one stable
        // toolbar-safe viewport. Auto-hide only moves the toolbar; it must never
        // resize or vertically shift unrelated overlays while revealing/hiding.
        const auto rect = CurrentViewportGeometry().overlaySafeViewport;
        return RECT{static_cast<LONG>(rect.left), static_cast<LONG>(rect.top),
            static_cast<LONG>(rect.right), static_cast<LONG>(rect.bottom)};
    }

    struct OcrSplitBounds {
        LONG minSplit = 0;
        LONG maxSplit = 0;
    };

    OcrSplitBounds OcrWorkspaceSplitBounds(const RECT& canvas) const {
        const LONG width = std::max<LONG>(1, canvas.right - canvas.left);
        const LONG minLeft = std::max<LONG>(MulDiv(260, static_cast<int>(currentDpi_), 96), width / 4);
        const LONG minRight = std::max<LONG>(MulDiv(500, static_cast<int>(currentDpi_), 96),
            static_cast<LONG>(std::lround(width * 0.30f)));
        if (minLeft + minRight <= width) {
            return {canvas.left + minLeft, canvas.right - minRight};
        }
        // Narrow window: keep the OCR result panel wide enough for readable text
        // and its action controls, while reserving at least 30% for the image.
        const LONG fallbackMin = std::min(canvas.right - 1,
            canvas.left + std::max<LONG>(1, static_cast<LONG>(std::lround(width * 0.30f))));
        const LONG preferredMax = std::min(canvas.left + width / 2, canvas.right - minRight);
        const LONG fallbackMax = std::max(fallbackMin, std::min(canvas.right - 1, preferredMax));
        return {fallbackMin, fallbackMax};
    }

    LONG OcrWorkspaceSplitX() const {
        const RECT canvas = ImageCanvasRect();
        const LONG width = std::max<LONG>(1, canvas.right - canvas.left);
        const auto bounds = OcrWorkspaceSplitBounds(canvas);
        const LONG desired = canvas.left + static_cast<LONG>(std::lround(
            static_cast<float>(width) * std::clamp(ocrSplitRatio_, 0.1f, 0.9f)));
        return std::clamp(desired, bounds.minSplit, bounds.maxSplit);
    }

    RECT OcrWorkspaceImageViewportRect() const {
        RECT canvas = ImageCanvasRect();
        const LONG split = OcrWorkspaceSplitX();
        canvas.right = std::max(canvas.left + 1, split);
        return canvas;
    }

    RECT OcrWorkspaceImageRect() const {
        RECT pane = OcrWorkspaceImageViewportRect();
        const LONG margin = MulDiv(16, static_cast<int>(currentDpi_), 96);
        const LONG paneW = std::max<LONG>(1, pane.right - pane.left);
        const LONG paneH = std::max<LONG>(1, pane.bottom - pane.top);
        const LONG insetX = std::min(margin, std::max<LONG>(0, (paneW - 1) / 2));
        const LONG insetY = std::min(margin, std::max<LONG>(0, (paneH - 1) / 2));
        pane.left += insetX;
        pane.right = std::max(pane.left + 1, pane.right - insetX);
        pane.top += insetY;
        pane.bottom = std::max(pane.top + 1, pane.bottom - insetY);
        return pane;
    }

    RECT OcrWorkspacePanelRect() const {
        RECT canvas = ImageCanvasRect();
        const LONG margin = MulDiv(16, static_cast<int>(currentDpi_), 96);
        const LONG width = std::max<LONG>(1, canvas.right - canvas.left);
        const LONG gutter = std::min<LONG>(MulDiv(16, static_cast<int>(currentDpi_), 96), width / 8);
        const LONG split = OcrWorkspaceSplitX();
        canvas.left = std::min(canvas.right - 1, split + gutter / 2);
        canvas.top += margin;
        canvas.bottom = std::max(canvas.top + 1, canvas.bottom - margin);
        canvas.right = std::max(canvas.left + 1, canvas.right - margin);
        return canvas;
    }

    RECT ActiveImageViewportRect() const {
        return ocrOverlay_.UsesSplitWorkspace() ? OcrWorkspaceImageViewportRect() : ImageCanvasRect();
    }

    RECT ActiveImageFitRect() const {
        return ocrOverlay_.UsesSplitWorkspace() ? OcrWorkspaceImageRect() : ImageFitViewportRect();
    }

    bool OcrSplitDividerHit(int x, int y) const {
        if (!ocrOverlay_.UsesSplitWorkspace()) return false;
        const RECT canvas = ImageCanvasRect();
        if (y < canvas.top || y >= canvas.bottom) return false;
        const auto bounds = OcrWorkspaceSplitBounds(canvas);
        if (bounds.maxSplit <= bounds.minSplit) return false;
        const float split = static_cast<float>(OcrWorkspaceSplitX());
        return std::fabs(static_cast<float>(x) - split) <= UiF(7.0f);
    }

    void InvalidateOcrSplitDividerArea() {
        if (!hwnd_ || !IsWindow(hwnd_)) return;
        const RECT canvas = ImageCanvasRect();
        const LONG split = OcrWorkspaceSplitX();
        const LONG halfBand = std::max<LONG>(8, MulDiv(12, static_cast<int>(currentDpi_), 96));
        RECT dirty{
            std::max(canvas.left, split - halfBand),
            canvas.top,
            std::min(canvas.right, split + halfBand),
            canvas.bottom
        };
        InvalidateRect(hwnd_, &dirty, FALSE);
    }

    void UpdateOcrSplitPosition(int x) {
        if (!ocrOverlay_.UsesSplitWorkspace()) return;
        const RECT canvas = ImageCanvasRect();
        const LONG width = std::max<LONG>(1, canvas.right - canvas.left);
        const LONG oldSplit = OcrWorkspaceSplitX();
        const auto bounds = OcrWorkspaceSplitBounds(canvas);
        const LONG clamped = std::clamp(static_cast<LONG>(x), bounds.minSplit, bounds.maxSplit);
        ocrSplitRatio_ = std::clamp(
            static_cast<float>(clamped - canvas.left) / static_cast<float>(width), 0.1f, 0.9f);
        if (OcrWorkspaceSplitX() != oldSplit) {
            if (zoomAnimating_) FinishSmoothZoomImmediately();
            ClampPan();
            ocrOverlay_.UpdatePosition(OcrWorkspacePanelRect());
            InvalidateImagePresentation();
        }
    }

    void ResetOcrSplitRatio() {
        if (!ocrOverlay_.UsesSplitWorkspace()) return;
        const LONG oldSplit = OcrWorkspaceSplitX();
        ocrSplitRatio_ = 0.5f;
        if (OcrWorkspaceSplitX() != oldSplit) {
            if (zoomAnimating_) FinishSmoothZoomImmediately();
            ClampPan();
            ocrOverlay_.UpdatePosition(OcrWorkspacePanelRect());
            InvalidateImagePresentation();
        }
    }

    void DrawOcrSplitDivider() {
        if (!renderTarget_ || !ocrOverlay_.UsesSplitWorkspace()) return;
        const RECT canvas = ImageCanvasRect();
        if (canvas.bottom <= canvas.top || canvas.right <= canvas.left) return;
        const float splitX = static_cast<float>(OcrWorkspaceSplitX());
        const bool dragging = pointerInteractionOwner_ == fasticc::PointerInteractionOwner::OcrSplitDivider;
        const bool active = dragging || ocrSplitDividerHovered_;
        const auto bounds = OcrWorkspaceSplitBounds(canvas);
        const bool resizable = bounds.maxSplit > bounds.minSplit;

        if (ID2D1SolidColorBrush* lineBrush = GetCachedSolidColorBrush(
                active ? D2D1::ColorF(0.20f, 0.20f, 0.20f, 0.45f)
                       : D2D1::ColorF(0.20f, 0.20f, 0.20f, 0.22f))) {
            renderTarget_->DrawLine(
                D2D1::Point2F(splitX, static_cast<float>(canvas.top)),
                D2D1::Point2F(splitX, static_cast<float>(canvas.bottom)),
                lineBrush, std::max(1.0f, UiF(1.0f)));
            SafeRelease(lineBrush);
        }

        if (resizable) {
            const float centerY = (static_cast<float>(canvas.top) + static_cast<float>(canvas.bottom)) * 0.5f;
            const float halfW = UiF(active ? 2.5f : 2.0f);
            const float halfH = UiF(active ? 22.0f : 18.0f);
            const D2D1_ROUNDED_RECT pill = D2D1::RoundedRect(
                D2D1::RectF(splitX - halfW, centerY - halfH, splitX + halfW, centerY + halfH),
                halfW, halfW);
            if (ID2D1SolidColorBrush* pillBrush = GetCachedSolidColorBrush(
                    active ? D2D1::ColorF(0.84f, 0.57f, 0.31f, 0.92f)
                           : D2D1::ColorF(0.45f, 0.47f, 0.50f, 0.52f))) {
                renderTarget_->FillRoundedRectangle(pill, pillBrush);
                SafeRelease(pillBrush);
            }
        }
    }

    POINT ViewportCenterPoint() const {
        const RECT viewport = ocrOverlay_.UsesSplitWorkspace()
            ? ActiveImageViewportRect()
            : (fitMode_ ? ImageFitViewportRect() : ImageCanvasRect());
        return POINT{
            (viewport.left + viewport.right) / 2,
            (viewport.top + viewport.bottom) / 2
        };
    }

    float FitScale() const {
        const auto imageSize = ViewportImageSize();
        if (ocrOverlay_.UsesSplitWorkspace() && imageSize.cx > 0 && imageSize.cy > 0) {
            const RECT viewport = OcrWorkspaceImageRect();
            return std::min(
                static_cast<float>(std::max<LONG>(1, viewport.right - viewport.left)) /
                    static_cast<float>(imageSize.cx),
                static_cast<float>(std::max<LONG>(1, viewport.bottom - viewport.top)) /
                    static_cast<float>(imageSize.cy));
        }
        return CurrentViewportGeometry().fitScale;
    }

    float CurrentScale() const {
        return fitMode_ ? FitScale() : actualZoom_;
    }

    D2D1_RECT_F DestinationRect() const {
        const auto imageSize = ViewportImageSize();
        // Fit is deliberately toolbar-safe; every deliberate zoom/pan uses the real
        // active viewport (the left pane during OCR split, or full client canvas otherwise).
        const RECT viewport = fitMode_ ? ActiveImageFitRect() : ActiveImageViewportRect();
        const float viewportWidth = static_cast<float>(viewport.right - viewport.left);
        const float viewportHeight = static_cast<float>(viewport.bottom - viewport.top);
        const float scale = CurrentScale();
        const float width = imageSize.cx * scale;
        const float height = imageSize.cy * scale;
        const float centerX = viewport.left + viewportWidth * 0.5f;
        const float centerY = viewport.top + viewportHeight * 0.5f;
        const float left = centerX - width * 0.5f + (fitMode_ ? 0.0f : panX_);
        const float top = centerY - height * 0.5f + (fitMode_ ? 0.0f : panY_);
        return D2D1::RectF(left, top, left + width, top + height);
    }

    D2D1_RECT_F DestinationRectForInspectionImage(UINT width, UINT height) const {
        if (width == 0u || height == 0u) return DestinationRect();
        const RECT viewport = fitMode_ ? ActiveImageFitRect() : ActiveImageViewportRect();
        const float viewportWidth = static_cast<float>(std::max<LONG>(1, viewport.right - viewport.left));
        const float viewportHeight = static_cast<float>(std::max<LONG>(1, viewport.bottom - viewport.top));
        const float scale = fitMode_
            ? std::min(viewportWidth / static_cast<float>(width),
                viewportHeight / static_cast<float>(height))
            : actualZoom_;
        const float drawWidth = static_cast<float>(width) * scale;
        const float drawHeight = static_cast<float>(height) * scale;
        const float centerX = viewport.left + viewportWidth * 0.5f;
        const float centerY = viewport.top + viewportHeight * 0.5f;
        const float left = centerX - drawWidth * 0.5f + (fitMode_ ? 0.0f : panX_);
        const float top = centerY - drawHeight * 0.5f + (fitMode_ ? 0.0f : panY_);
        return D2D1::RectF(left, top, left + drawWidth, top + drawHeight);
    }

    D2D1_POINT_2F ScreenToImagePoint(float x, float y) const {
        if (!currentImage_) {
            return D2D1::Point2F(0.0f, 0.0f);
        }
        if (currentImage_->width == 0u || currentImage_->height == 0u) {
            return D2D1::Point2F(0.0f, 0.0f);
        }
        const D2D1_RECT_F destination = DestinationRect();
        const float width = std::max(0.0001f, destination.right - destination.left);
        const float height = std::max(0.0001f, destination.bottom - destination.top);
        return D2D1::Point2F(
            std::clamp((x - destination.left) * currentImage_->width / width,
                0.0f, static_cast<float>(currentImage_->width)),
            std::clamp((y - destination.top) * currentImage_->height / height,
                0.0f, static_cast<float>(currentImage_->height)));
    }

    D2D1_POINT_2F ScreenToImagePointForZoom(float x, float y) const {
        const auto imageSize = ViewportImageSize();
        if (imageSize.cx <= 0.0f || imageSize.cy <= 0.0f) {
            return D2D1::Point2F(0.0f, 0.0f);
        }
        const D2D1_RECT_F destination = DestinationRect();
        const float width = std::max(0.0001f, destination.right - destination.left);
        const float height = std::max(0.0001f, destination.bottom - destination.top);
        return D2D1::Point2F(
            (x - destination.left) * imageSize.cx / width,
            (y - destination.top) * imageSize.cy / height);
    }

    bool DemoteCurrentDetailToInteractiveProxyForGesture() {
        if (!currentImage_ || currentImage_->displayProxy || SequenceActive() ||
            IsCompareVisualMode() || files_.empty() || currentIndex_ >= files_.size()) {
            return false;
        }
        const std::wstring path = files_[currentIndex_];
        // Gesture entry must never perform filesystem IO. The browsing proxy was
        // already decoded/cached before Full detail replaced the current view.
        const fasticc::CpuProxyLookupResult cachedProxy = imageCache_.LookupInteractiveDisplayProxy(LogicalCacheKey(path), CachedFolderIdentity(path));
        const std::shared_ptr<DecodedImage> proxy = cachedProxy.image;
        const FileIdentityRecord identity = cachedProxy.identity;
        if (!proxy || !identity.valid) return false;
        if (proxy == currentImage_ || proxy->width == 0u || proxy->height == 0u) return false;

        const std::shared_ptr<DecodedImage> detailImage = currentImage_;
        const float widthRatio = static_cast<float>(detailImage->width) /
            static_cast<float>(proxy->width);

        // Commit the image switch only after a bounded proxy texture is ready. If
        // D2D allocation fails, keep the already-visible Full texture intact.
        const bool usedGpuCache = SelectNormalGpuBitmap(path, proxy, &identity);
        if (!usedGpuCache) {
            ID2D1Bitmap* prepared = nullptr;
            if (FAILED(CreateBitmapForImage(*proxy, &prepared)) || !prepared) {
                SafeRelease(prepared);
                return false;
            }
            ReleaseCurrentImagePresentation();
            bitmap_ = prepared;
            currentBitmapPayload_ = proxy;
        }

        currentImage_ = proxy;
        currentImageMatchesSource_ = true;
        if (!fitMode_) {
            actualZoom_ = std::clamp(actualZoom_ * widthRatio, 0.01f, 64.0f);
            zoomTarget_ = std::clamp(zoomTarget_ * widthRatio, 0.01f, 64.0f);
            ClampPan();
        }
        RefreshCurrentImageFileInfo(&identity);
        if (!usedGpuCache) CacheNormalGpuBitmap(path, proxy, &identity);
        return true;
    }

    void ArmZoomDetailDebounce(UINT delayMs = 70u) {
        debouncedZoomDetailTarget_ = zoomTarget_;
        KillTimer(hwnd_, kZoomDetailDebounceTimerId);
        SetTimer(hwnd_, kZoomDetailDebounceTimerId, delayMs, nullptr);
    }

    void ResetBrowseWheelZoomGroup() noexcept {
        browseWheelZoomGroupActive_ = false;
        browseWheelZoomGroupLastInputAt_ = 0u;
    }

    static float WheelZoomFactor(short wheelDelta) {
        return std::pow(1.17f, static_cast<float>(wheelDelta) / WHEEL_DELTA);
    }

    bool TryScrollLongBrowseImage(int delta, POINT point) {
        if (!HasViewportImage() || fitMode_) return false;
        const RECT viewport = ActiveImageViewportRect();
        const float viewportHeight = static_cast<float>(viewport.bottom - viewport.top);
        const float imageHeight = static_cast<float>(ViewportImageSize().cy) * actualZoom_;
        if (imageHeight <= viewportHeight + 1.0f) return false;
        ResetBrowseWheelZoomGroup();
        normalWheelRemainder_ = 0;
        const float dpiScale = static_cast<float>(currentDpi_ == 0 ? 96u : currentDpi_) / 96.0f;
        panY_ += static_cast<float>(delta) * std::max(0.6f, dpiScale);
        ClampPan(true);
        UpdateOverscrollRearmAfterPan(UiMotionNowMs());
        InvalidateImageViewport();
        if (colorSamplerActive_) UpdateColorSampler(point.x, point.y);
        return true;
    }

    void QueueNavigationWheelZoom(short delta, POINT point, const std::wstring& path,
        bool allowLongImageScroll) {
        if (delta == 0) return;
        auto& pending = pendingNavigationWheelZoom_;
        if (pending.delta == 0 || pending.navigationSerial != navigationActiveSerial_ ||
            pending.contentRevision != contentMutationRevision_ || !SamePath(pending.path, path) ||
            pending.allowLongImageScroll != allowLongImageScroll) {
            pending = {navigationActiveSerial_, contentMutationRevision_, path, point, 0,
                allowLongImageScroll};
        }
        pending.delta = std::clamp(pending.delta + delta,
            static_cast<int>(std::numeric_limits<short>::min()),
            static_cast<int>(std::numeric_limits<short>::max()));
    }

    void ApplyNavigationWheelZoom() {
        const auto pending = std::exchange(pendingNavigationWheelZoom_, {});
        if (pending.delta == 0 || pending.navigationSerial != navigationActiveSerial_ ||
            pending.contentRevision != contentMutationRevision_ || !currentImage_ || !bitmap_ ||
            (!currentImageMatchesSource_ && !currentImage_->progressiveDraft) ||
            !SamePath(displayedSourceIdentityPath_, pending.path) ||
            !SamePath(pending.path, CurrentSourcePath())) return;
        // The navigation serial survives a retry of the same target's decode.
        // The commit owns the new bitmap and its initial view at this point.
        StopSmoothZoomTicker();
        zoomAnimating_ = false;
        ResetBrowseWheelZoomGroup();
        lastWheelInteractionTime_ = GetTickCount64();
        if (pending.allowLongImageScroll && TryScrollLongBrowseImage(pending.delta, pending.anchor)) return;
        StartSmoothZoom(
            static_cast<short>(pending.delta),
            pending.anchor,
            true,
            true,
            SmoothZoomIntent::OrdinaryRasterWheel);
        TraceBrowseView(L"BROWSE_VIEW_INPUT");
    }

    enum class SmoothZoomIntent {
        ExistingBehavior,
        OrdinaryRasterWheel,
    };
    SmoothZoomIntent smoothZoomIntent_ = SmoothZoomIntent::ExistingBehavior;

    void ApplySmoothZoomPanAndClamp(
        const fasticc::RasterViewDimensions& imageSize,
        SmoothZoomIntent intent) {
        if (intent == SmoothZoomIntent::OrdinaryRasterWheel) {
            ApplyWheelZoomPanAndAnchor(imageSize);
            return;
        }
        const RECT viewport = ActiveImageViewportRect();
        const float centerX = (viewport.left + viewport.right) * 0.5f;
        const float centerY = (viewport.top + viewport.bottom) * 0.5f;
        panX_ = zoomAnchorScreen_.x - centerX -
            (zoomAnchorImage_.x - imageSize.cx * 0.5f) * actualZoom_;
        panY_ = zoomAnchorScreen_.y - centerY -
            (zoomAnchorImage_.y - imageSize.cy * 0.5f) * actualZoom_;
        ClampPan(true);
        UpdateOverscrollRearmAfterPan(UiMotionNowMs());
    }

    void ApplyWheelZoomPanAndAnchor(const fasticc::RasterViewDimensions& imageSize) {
        if (fitMode_ || !HasViewportImage()) {
            panX_ = 0.0f;
            panY_ = 0.0f;
            ResetOverscrollRuntime(false);
            return;
        }
        const RECT viewport = ActiveImageViewportRect();
        const bool unlocked = overscrollState_ == OverscrollState::Unlocked ||
            overscrollState_ == OverscrollState::Rearming;
        constexpr float kUnlockedOverscrollViewportFraction = 0.50f;
        const fasticc::PointF extraOverscroll = unlocked
            ? fasticc::PointF{
                static_cast<float>(std::max<LONG>(0, viewport.right - viewport.left)) *
                    kUnlockedOverscrollViewportFraction,
                static_cast<float>(std::max<LONG>(0, viewport.bottom - viewport.top)) *
                    kUnlockedOverscrollViewportFraction}
            : fasticc::PointF{};
        const auto stepped = fasticc::StepWheelZoomPanAndAnchor(
            fasticc::RectF{
                static_cast<float>(viewport.left),
                static_cast<float>(viewport.top),
                static_cast<float>(viewport.right),
                static_cast<float>(viewport.bottom)},
            fasticc::SizeF{imageSize.cx, imageSize.cy},
            actualZoom_,
            fasticc::PointF{zoomAnchorScreen_.x, zoomAnchorScreen_.y},
            fasticc::PointF{zoomAnchorImage_.x, zoomAnchorImage_.y},
            extraOverscroll);
        panX_ = stepped.pan.x;
        panY_ = stepped.pan.y;
        zoomAnchorImage_ = D2D1::Point2F(stepped.anchorImage.x, stepped.anchorImage.y);
        UpdateOverscrollRearmAfterPan(UiMotionNowMs());
    }

    void StartSmoothZoom(short wheelDelta, POINT anchorScreen, bool retainBrowseWheelAnchor = false,
        bool ordinaryWheelZoom = false, SmoothZoomIntent intent = SmoothZoomIntent::ExistingBehavior) {
        if (CanvasExpansionMustFit()) { KeepCanvasExpansionFit(); InvalidateImageViewport(); return; }
        if (CaptureControlledInputAction(L"Zoom")) return;
        if (wheelDelta == 0) return;
        if (!HasViewportImage()) {
            ResetBrowseWheelZoomGroup();
            return;
        }
        const bool ordinaryRasterWheel = (intent == SmoothZoomIntent::OrdinaryRasterWheel);
        const ULONGLONG now = GetTickCount64();
        const bool continuingBrowseWheelGroup = retainBrowseWheelAnchor &&
            browseWheelZoomGroupActive_ && browseWheelZoomGroupLastInputAt_ != 0u &&
            now >= browseWheelZoomGroupLastInputAt_ &&
            now - browseWheelZoomGroupLastInputAt_ < kBrowseWheelZoomGroupGapMs;
        if (!retainBrowseWheelAnchor) ResetBrowseWheelZoomGroup();
        else {
            browseWheelZoomGroupActive_ = true;
            browseWheelZoomGroupLastInputAt_ = now;
        }
        HideToolbarForViewportTransform();
        const bool wasSmoothZoomAnimating = zoomAnimating_ && !zoomEaseInOut_;
        zoomEaseInOut_ = false;
        imageLoad_.ClearRawActualSizeUpgrade();
        // Wheel input owns only the transform. Keep an already-sharp raster and
        // keep a useful detail decode alive while the user continues scrolling;
        // cancelling/demoting on every notch is exactly what made zoom outrun
        // image quality. Source changes cancel detail work; all view-only transforms
        // retain the current/in-flight quality result, including RAW.
        PauseSpeculativePrefetchForViewportInteraction(ordinaryWheelZoom);

        const RECT viewport = ocrOverlay_.UsesSplitWorkspace()
            ? ActiveImageViewportRect()
            : (fitMode_ ? ImageFitViewportRect() : ImageCanvasRect());
        anchorScreen.x = std::clamp(anchorScreen.x, viewport.left, viewport.right);
        anchorScreen.y = std::clamp(anchorScreen.y, viewport.top, viewport.bottom);
        const fasticc::PointF candidateAnchorScreen{
            static_cast<float>(anchorScreen.x),
            static_cast<float>(anchorScreen.y)};
        const float uiScale = static_cast<float>(currentDpi_ == 0 ? 96u : currentDpi_) / 96.0f;
        const bool reuseGroupAnchor = continuingBrowseWheelGroup &&
            (!ordinaryRasterWheel ||
             fasticc::ShouldReuseWheelZoomGroupAnchor(
                 fasticc::PointF{zoomAnchorScreen_.x, zoomAnchorScreen_.y},
                 candidateAnchorScreen,
                 uiScale));
        D2D1_POINT_2F anchorImage = zoomAnchorImage_;
        if (!reuseGroupAnchor) {
            anchorImage = ScreenToImagePointForZoom(
                candidateAnchorScreen.x,
                candidateAnchorScreen.y);
        }
        const float currentScale = CurrentScale();
        if (fitMode_) {
            actualZoom_ = currentScale;
            fitMode_ = false;
            panX_ = 0.0f;
            panY_ = 0.0f;
        }

        const float base = zoomAnimating_ ? zoomTarget_ : actualZoom_;
        // One wheel notch is about 17% now: roughly 30% stronger than the previous step.
        const float minimum = pdfRuntime_.DocumentActive() ? FitScale() : 0.01f;
        zoomTarget_ = std::clamp(base * WheelZoomFactor(wheelDelta), minimum, std::max(minimum, 64.0f));
        if (zoomAnimating_ || continuingBrowseWheelGroup) {
            ArmZoomDetailDebounce(70u);
        } else {
            RequestZoomDetailForTarget(zoomTarget_);
        }
        if (!reuseGroupAnchor) {
            zoomAnchorImage_ = anchorImage;
            zoomAnchorScreen_ = D2D1::Point2F(
                candidateAnchorScreen.x,
                candidateAnchorScreen.y);
        }
        smoothZoomIntent_ = intent;
        zoomAnimating_ = true;
        SyncNormalViewLockAfterManualZoom();
        if (ordinaryRasterWheel) {
            // Retarget an already running ordinary-raster browse-wheel zoom
            // without restarting its frame clock. An interrupted ease animation
            // or a new smooth zoom advances one nominal frame immediately so
            // the first wheel message updates actualZoom_, clamps pan per axis,
            // and invalidates before returning.
            const bool stepInitialFrame = !wasSmoothZoomAnimating || zoomLastQpc_ == 0;
            if (stepInitialFrame) {
                zoomLastQpc_ = 0;
                AdvanceSmoothZoom();
            }
        } else if (!retainBrowseWheelAnchor || !wasSmoothZoomAnimating || zoomLastQpc_ == 0) {
            zoomLastQpc_ = fasticc::QueryPerformanceTicks();
        }
        if (!zoomAnimating_) return;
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

    void FinishSmoothZoomImmediately() {
        if (compareZoomAnimating_) {
            CancelCompareSmoothZoom(true);
            InvalidateVisibleComparePanes();
            ScheduleNextCompareNativeWarmup();
            if (!zoomAnimating_) return;
        }
        const auto imageSize = ViewportImageSize();
        const SmoothZoomIntent activeIntent = smoothZoomIntent_;
        if (!currentImage_) {
            StopSmoothZoomTicker();
            zoomAnimating_ = false;
            zoomEaseInOut_ = false;
            ResumeSpeculativePrefetchAfterViewportInteraction();
            return;
        }
        KillTimer(hwnd_, kZoomDetailDebounceTimerId);
        if (zoomEaseInOut_) {
            actualZoom_ = zoomAnimTargetScale_;
            panX_ = zoomAnimTargetPanX_;
            panY_ = zoomAnimTargetPanY_;
            if (zoomAnimTargetFit_) {
                fitMode_ = true;
                panX_ = 0.0f;
                panY_ = 0.0f;
            } else {
                ClampPan();
            }
            zoomEaseInOut_ = false;
        } else {
            actualZoom_ = zoomTarget_;
            ApplySmoothZoomPanAndClamp(imageSize, activeIntent);
        }
        zoomAnimating_ = false;
        StopSmoothZoomTicker();
        if (colorSamplerActive_) {
            UpdateColorSampler(colorSamplerLastPoint_.x, colorSamplerLastPoint_.y, false);
        }
        InvalidateImageViewport();
        SyncNormalViewLockAfterManualZoom();
        ResumeSpeculativePrefetchAfterViewportInteraction();
        if (imageLoad_.HasPendingFullUpgrade()) DispatchPendingFullUpgrade();
        RequestZoomDetailForTarget(actualZoom_);
        MaybeUpgradePdfPreviewForZoom();
    }

    void AdvanceSmoothZoom() {
        if (compareZoomAnimating_) {
            if (!IsCompareVisualMode() || autoCompareTransferActive_) {
                CancelCompareSmoothZoom(false);
            } else {
                const double nowMs = UiMotionNowPreciseMs();
                const float elapsedMs = static_cast<float>(std::max(0.0, nowMs - compareZoomAnimStartTimeMs_));
                const float rawProgress = std::clamp(elapsedMs / std::max(1.0f, compareZoomAnimDurationMs_), 0.0f, 1.0f);
                const float t = EaseInOutCubic(rawProgress);
                if (rawProgress >= 1.0f) {
                    CancelCompareSmoothZoom(true);
                    if (colorSamplerActive_) {
                        UpdateColorSampler(colorSamplerLastPoint_.x, colorSamplerLastPoint_.y, false);
                    }
                    InvalidateVisibleComparePanes();
                    ScheduleNextCompareNativeWarmup();
                } else {
                    for (std::size_t idx = 0u; idx < fasticc::CompareSessionRuntime::kPaneCount; ++idx) {
                        const auto& r = compareZoomAnimRoles_[idx];
                        if (!r.active) continue;
                        const float z = r.startZoom + (r.targetZoom - r.startZoom) * t;
                        const float u = r.startU + (r.targetU - r.startU) * t;
                        const float v = r.startV + (r.targetV - r.startV) * t;
                        compareSession_.SetPaneView(idx, z, u, v);
                    }
                    if (colorSamplerActive_) {
                        UpdateColorSampler(colorSamplerLastPoint_.x, colorSamplerLastPoint_.y, false);
                    }
                    InvalidateVisibleComparePanes();
                }
            }
            if (!zoomAnimating_) return;
        }
        const auto imageSize = ViewportImageSize();
        const SmoothZoomIntent activeIntent = smoothZoomIntent_;
        if (!zoomAnimating_ || !HasViewportImage()) {
            StopSmoothZoomTicker();
            zoomAnimating_ = false;
            zoomEaseInOut_ = false;
            ResumeSpeculativePrefetchAfterViewportInteraction();
            return;
        }

        if (zoomEaseInOut_) {
            const double nowMs = UiMotionNowPreciseMs();
            const float elapsedMs = static_cast<float>(std::max(0.0, nowMs - zoomAnimStartTimeMs_));
            const float rawProgress = std::clamp(elapsedMs / std::max(1.0f, zoomAnimDurationMs_), 0.0f, 1.0f);
            const float t = EaseInOutCubic(rawProgress);

            if (rawProgress >= 1.0f) {
                actualZoom_ = zoomAnimTargetScale_;
                panX_ = zoomAnimTargetPanX_;
                panY_ = zoomAnimTargetPanY_;
                if (zoomAnimTargetFit_) {
                    fitMode_ = true;
                    panX_ = 0.0f;
                    panY_ = 0.0f;
                } else {
                    ClampPan();
                }
                zoomEaseInOut_ = false;
                zoomAnimating_ = false;
                StopSmoothZoomTicker();
            } else {
                actualZoom_ = zoomAnimStartScale_ + (zoomAnimTargetScale_ - zoomAnimStartScale_) * t;
                panX_ = zoomAnimStartPanX_ + (zoomAnimTargetPanX_ - zoomAnimStartPanX_) * t;
                panY_ = zoomAnimStartPanY_ + (zoomAnimTargetPanY_ - zoomAnimStartPanY_) * t;
                if (!zoomAnimTargetFit_) {
                    ClampPan();
                }
            }

            if (colorSamplerActive_) {
                UpdateColorSampler(colorSamplerLastPoint_.x, colorSamplerLastPoint_.y, false);
            }
            InvalidateImageViewport();
            if (normalViewLockActive_) InvalidateNormalViewLockPillArea();
            if (!zoomAnimating_) {
                SyncNormalViewLockAfterManualZoom();
                KillTimer(hwnd_, kZoomDetailDebounceTimerId);
                ResumeSpeculativePrefetchAfterViewportInteraction();
                if (imageLoad_.HasPendingFullUpgrade()) DispatchPendingFullUpgrade();
                RequestZoomDetailForTarget(actualZoom_);
                MaybeUpgradePdfPreviewForZoom();
            }
            return;
        }

        const std::int64_t now = fasticc::QueryPerformanceTicks();
        const std::int64_t elapsedTicks = zoomLastQpc_ != 0 && now >= zoomLastQpc_
            ? now - zoomLastQpc_ : 0;
        if (elapsedTicks > 0) {
            fasticc::PerformanceMetrics::Global().RecordTicks(
                fasticc::PerformanceStage::ZoomFrameInterval, elapsedTicks);
        }
        zoomLastQpc_ = now;
        const double elapsedMs = elapsedTicks > 0
            ? static_cast<double>(elapsedTicks) * 1000.0 /
                static_cast<double>(qpcFrequency_.QuadPart > 0 ? qpcFrequency_.QuadPart : 1)
            : static_cast<double>(UiAnimationTickMs());
        // Exponential interpolation is frame-rate independent. With a 24 ms
        // time constant, motion is buttery smooth and settles in ~100 ms.
        const float alpha = static_cast<float>(
            1.0 - std::exp(-std::clamp(elapsedMs, 0.0, 100.0) / 24.0));
        const float difference = zoomTarget_ - actualZoom_;
        if (std::fabs(difference) <= std::max(0.0001f, zoomTarget_ * 0.0015f) || alpha >= 0.999f) {
            actualZoom_ = zoomTarget_;
            zoomAnimating_ = false;
            StopSmoothZoomTicker();
        } else {
            actualZoom_ += difference * alpha;
        }

        ApplySmoothZoomPanAndClamp(imageSize, activeIntent);
        if (colorSamplerActive_) {
            UpdateColorSampler(colorSamplerLastPoint_.x, colorSamplerLastPoint_.y, false);
        }
        InvalidateImageViewport();
        if (normalViewLockActive_) InvalidateNormalViewLockPillArea();
        if (!zoomAnimating_) {
            SyncNormalViewLockAfterManualZoom();
            KillTimer(hwnd_, kZoomDetailDebounceTimerId);
            ResumeSpeculativePrefetchAfterViewportInteraction();
            if (imageLoad_.HasPendingFullUpgrade()) DispatchPendingFullUpgrade();
            RequestZoomDetailForTarget(actualZoom_);
            MaybeUpgradePdfPreviewForZoom();
        }
    }

    void StopSmoothZoomTicker() {
        KillTimer(hwnd_, kZoomTimerId);
        zoomTicker_.Stop();
        zoomUsingFallbackTimer_ = false;
        zoomLastQpc_ = 0;
        smoothZoomIntent_ = SmoothZoomIntent::ExistingBehavior;
    }
