// PR01 ViewerApp physical split: private implementation fragment.
// Included inside class ViewerApp; this file is not an independent translation unit.

// PR01_MOVED: SequencePlaying
    bool SequencePlaying() const noexcept {
        return SequenceActive() && sequenceSession_.Playing();
    }

// PR01_MOVED: EmbeddedAnimationFrameStartMs
    std::uint64_t EmbeddedAnimationFrameStartMs(size_t index) const noexcept {
        if (!SequenceUsesEmbeddedAnimation() || sequenceSession_.AnimationTimelineState().frameEndMs.empty()) return 0u;
        if (index == 0u) return 0u;
        const size_t previous = std::min(index - 1u, sequenceSession_.AnimationTimelineState().frameEndMs.size() - 1u);
        return sequenceSession_.AnimationTimelineState().frameEndMs[previous];
    }

// PR01_MOVED: SameSequenceFrames
    bool SameSequenceFrames(
        const std::vector<std::wstring>& left,
        const std::vector<std::wstring>& right) const {
        if (left.size() != right.size()) return false;
        for (size_t index = 0; index < left.size(); ++index) {
            if (!SamePath(left[index], right[index])) return false;
        }
        return true;
    }

// Controlled production entry for N10. The harness provides a real numbered
// image set; every quality transition below goes through the existing
// QueuePrefetchCandidate/PrefetchWorker/StoreCpuImage and D2D upload paths.
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    int RunControlledSequenceQualityTests() {
        if (!ControlledGuiValidationMode()) return -1;
        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(
                L"SEQUENCE_QUALITY_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        const auto waitFor = [&](const std::function<bool()>& predicate, DWORD timeoutMs) {
            const ULONGLONG started = GetTickCount64();
            while (!predicate()) {
                if (GetTickCount64() - started >= timeoutMs) return false;
                Sleep(10u);
            }
            return true;
        };
        const auto identityFor = [&](const std::wstring& path) {
            FileIdentityRecord identity = CachedFolderIdentity(path);
            if (!identity.valid) {
                identity = QueryFileIdentity(path, fasticc::FileIdentityQuerySite::DecodeBefore);
            }
            return identity;
        };
        const auto waitForPrefetchIdle = [&]() {
            return waitFor([&]() {
                return imageCache_.PendingPrefetchCount() == 0u &&
                    imageCache_.InFlightPrefetchCount() == 0u;
            }, 5000u);
        };

        if (workspaceMode_ != WorkspaceMode::Normal || !currentImage_ ||
            !currentImageMatchesSource_ || files_.empty()) {
            check(false, L"numbered sequence starts from a settled raster source");
            fasticc::AppendDiagnosticLog(
                L"SEQUENCE_QUALITY_TEST",
                L"COMPLETE failures=" + std::to_wstring(failures));
            return failures;
        }

        const fasticc::SequenceDetection detected = fasticc::DetectImageSequence(
            files_, CurrentSourcePath());
        check(detected.frames.size() >= 3u, L"real sample folder exposes at least three numbered frames");
        if (detected.frames.size() < 3u) {
            fasticc::AppendDiagnosticLog(
                L"SEQUENCE_QUALITY_TEST",
                L"COMPLETE failures=" + std::to_wstring(failures));
            return failures;
        }

        if (!SequenceActive()) SetSequencePreviewEnabled(true);
        check(SequenceActive() && sequenceSession_.Frames().size() == detected.frames.size(),
            L"production sequence mode commits the detected frame catalog");
        if (!SequenceActive() || sequenceSession_.Frames().size() < 3u) {
            fasticc::AppendDiagnosticLog(
                L"SEQUENCE_QUALITY_TEST",
                L"COMPLETE failures=" + std::to_wstring(failures));
            return failures;
        }

        // Retire the startup warm-up so the first controlled low-quality request
        // is the only worker demand for the chosen frame.
        CancelSpeculativePrefetch();
        check(waitForPrefetchIdle(), L"sequence worker drains the superseded startup batch");
        const std::wstring targetPath = sequenceSession_.Frames()[1u];
        const LogicalPathKey targetKey = LogicalCacheKey(targetPath);
        const FileIdentityRecord targetIdentity = identityFor(targetPath);
        check(targetIdentity.valid, L"worker target has a stable file identity");
        imageCache_.InvalidateCpuPaths([&](const LogicalPathKey& key) { return key == targetKey; });
        imageCache_.EraseGpuFrame(
            targetKey, [](ID2D1Bitmap* bitmap) { SafeRelease(bitmap); });

        const std::uint64_t lowEpoch = imageCache_.CurrentPrefetchEpoch();
        const UINT lowEdge = 512u;
        PrefetchRequest lowRequest{
            targetPath, lowEdge, true, lowEpoch, false,
            EnsurePrefetchTicket(lowEpoch), targetKey};
        const bool lowQueued = imageCache_.QueuePrefetchCandidate(
            std::move(lowRequest), false, GetTickCount64(), 96u, true);
        check(lowQueued, L"low sequence quality enters the production prefetch queue");
        const bool lowReady = waitFor([&]() {
            const auto cached = imageCache_.LookupCpuImage(targetKey, targetIdentity).image;
            return cached && cached->sequenceProxy && cached->width > 0u &&
                fasticc::RasterQualityDecodedEdge(cached->width, cached->height,
                    cached->maximumDecodedEdge) >= lowEdge &&
                !fasticc::RasterQualitySatisfies(*cached, SequenceProxyEdge()) &&
                imageCache_.InFlightPrefetchCount() == 0u;
        }, 10000u);
        const auto lowImage = imageCache_.LookupCpuImage(targetKey, targetIdentity).image;
        check(lowReady && lowImage, L"real worker publishes a low sequence CPU proxy");
        const UINT highEdge = SequenceProxyEdge();
        check(lowImage && !fasticc::RasterQualitySatisfies(*lowImage, highEdge),
            L"low CPU proxy remains below the requested playback quality");

        // Upload the low proxy first. The high request must then replace the
        // same logical GPU entry instead of adding a duplicate ready count.
        const bool lowUploaded = lowImage && UploadSequenceFrameToGpu(targetPath, lowImage);
        GpuFrameEntry lowGpu{};
        const bool lowGpuReady = imageCache_.PeekGpuFrame(targetKey, lowGpu) &&
            lowGpu.bitmap && lowGpu.sequence;
        check(lowUploaded && lowGpuReady, L"low sequence proxy reaches GPU residency");
        const std::uint32_t lowGpuEdge = fasticc::RasterQualityDecodedEdge(
            lowGpu.width, lowGpu.height, lowGpu.maximumDecodedEdge);
        const std::size_t gpuReadyCountBeforeUpgrade = sequenceSession_.GpuReadyCount();

        QueuePriorityPrefetch(targetPath);
        const bool highReady = waitFor([&]() {
            const auto cached = imageCache_.LookupCpuImage(targetKey, targetIdentity).image;
            return lowImage && cached && fasticc::RasterQualitySatisfies(*cached, highEdge) &&
                cached->width > lowImage->width && imageCache_.InFlightPrefetchCount() == 0u;
        }, 10000u);
        const auto highImage = imageCache_.LookupCpuImage(targetKey, targetIdentity).image;
        check(highReady && highImage, L"QueuePriorityPrefetch upgrades through the real worker to CPU");
        const bool highUploaded = highImage && UploadSequenceFrameToGpu(targetPath, highImage);
        GpuFrameEntry highGpu{};
        const bool highGpuReady = imageCache_.PeekGpuFrame(targetKey, highGpu) &&
            highGpu.bitmap && highGpu.sequence;
        const std::uint32_t highGpuEdge = fasticc::RasterQualityDecodedEdge(
            highGpu.width, highGpu.height, highGpu.maximumDecodedEdge);
        const std::size_t gpuReadyCountAfterUpgrade = sequenceSession_.GpuReadyCount();
        check(highUploaded && highGpuReady &&
                highGpuEdge > lowGpuEdge &&
                fasticc::RasterQualitySatisfies(highGpu, highEdge) &&
                gpuReadyCountAfterUpgrade == gpuReadyCountBeforeUpgrade,
            L"higher sequence quality replaces the resident GPU frame without duplicating readiness");
        check(highGpu.identity.valid && SameFileIdentity(highGpu.identity, targetIdentity),
            L"GPU replacement retains the worker target identity");

        // A small real source is terminal at native quality. Requeueing it at
        // the sequence edge must therefore not create another worker request.
        std::wstring nativePath;
        for (const auto& candidate : files_) {
            if (candidate.empty() || std::any_of(
                    sequenceSession_.Frames().begin(), sequenceSession_.Frames().end(),
                    [&](const std::wstring& frame) { return SamePath(frame, candidate); })) continue;
            if (HasExtension(candidate, {L".jpg", L".jpeg", L".png"})) {
                nativePath = candidate;
                break;
            }
        }
        check(!nativePath.empty(), L"real small OpenCV sample is available for native terminal quality");
        if (!nativePath.empty()) {
            const LogicalPathKey nativeKey = LogicalCacheKey(nativePath);
            const FileIdentityRecord nativeIdentity = identityFor(nativePath);
            imageCache_.InvalidateCpuPaths([&](const LogicalPathKey& key) { return key == nativeKey; });
            imageCache_.EraseGpuFrame(
                nativeKey, [](ID2D1Bitmap* bitmap) { SafeRelease(bitmap); });
            QueuePriorityPrefetch(nativePath);
            const bool nativeReady = waitFor([&]() {
                const auto cached = imageCache_.LookupCpuImage(nativeKey, nativeIdentity).image;
                return cached && cached->width > 0u && cached->height > 0u &&
                    cached->sourceWidth == cached->width &&
                    cached->sourceHeight == cached->height &&
                    cached->maximumDecodedEdge == 0u && !cached->displayProxy &&
                    fasticc::RasterQualitySatisfies(*cached, highEdge) &&
                    imageCache_.InFlightPrefetchCount() == 0u;
            }, 10000u);
            const auto nativeImage = imageCache_.LookupCpuImage(nativeKey, nativeIdentity).image;
            check(nativeReady && nativeImage, L"small native source is terminal for the high sequence request");
            const std::size_t pendingBeforeRetry = imageCache_.PendingPrefetchCount();
            QueuePriorityPrefetch(nativePath);
            check(imageCache_.PendingPrefetchCount() == pendingBeforeRetry &&
                    imageCache_.InFlightPrefetchCount() == 0u,
                L"terminal native quality suppresses a repeated sequence decode");
        }

        // Exercise the same bitmap rebuild entry used after D2DERR_RECREATE_TARGET.
        // Keep current CPU pixels alive, drop all GPU resources and force a fresh
        // render target; ReloadBitmapsAfterDeviceLoss must rebuild presentation and
        // re-upload the current sequence frame without a second authority.
        const std::wstring currentPath = CurrentSourcePath();
        const bool hadCurrentPixels = currentImage_ &&
            (!currentImage_->srgbPixels.empty() || !currentImage_->displayPixels.empty());
        ReleaseCurrentImagePresentation();
        ClearGpuFrameCache();
        DiscardDeviceResources(true);
        ReloadBitmapsAfterDeviceLoss();
        const bool rebuilt = hadCurrentPixels && bitmap_ &&
            imageCache_.HasGpuFrame(LogicalCacheKey(currentPath));
        check(rebuilt, L"device-loss recovery rebuilds current sequence presentation and GPU residency");

        fasticc::AppendDiagnosticLog(
            L"SEQUENCE_QUALITY_TEST",
            L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }
#endif // QIEWER_ENABLE_TEST_HOOKS
