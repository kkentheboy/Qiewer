// Controlled production transport checks. This file is included inside
// ViewerApp and exercises the same scalar terminal WndProc handlers used when
// a worker cannot enqueue its pointer-result message.
#if defined(QIEWER_ENABLE_TEST_HOOKS)
    static const wchar_t* ControlledHeavyLaneName(fasticc::HeavyAdmissionLane lane) noexcept {
        switch (lane) {
            case fasticc::HeavyAdmissionLane::RecipePreview: return L"RecipePreview";
            case fasticc::HeavyAdmissionLane::RecipeSave: return L"RecipeSave";
            case fasticc::HeavyAdmissionLane::CompareDetail: return L"CompareDetail";
            case fasticc::HeavyAdmissionLane::Compression: return L"Compression";
            case fasticc::HeavyAdmissionLane::WebpPrepare: return L"WebpPrepare";
            case fasticc::HeavyAdmissionLane::OcrRegional: return L"OcrRegional";
        }
        return L"Unknown";
    }

    static std::size_t ControlledHeavyLaneIndex(fasticc::HeavyAdmissionLane lane) noexcept {
        return static_cast<std::size_t>(lane);
    }

    std::shared_ptr<fasticc::ControlledAdmissionObservation> LoadControlledHeavyObservation(
        fasticc::HeavyAdmissionLane lane) const noexcept {
        const std::size_t index = ControlledHeavyLaneIndex(lane);
        if (index >= controlledHeavyObservations_.size()) return {};
        return std::atomic_load_explicit(
            &controlledHeavyObservations_[index], std::memory_order_acquire);
    }

    void StoreControlledHeavyObservation(
        fasticc::HeavyAdmissionLane lane,
        std::shared_ptr<fasticc::ControlledAdmissionObservation> observation) noexcept {
        const std::size_t index = ControlledHeavyLaneIndex(lane);
        if (index >= controlledHeavyObservations_.size()) return;
        std::atomic_store_explicit(
            &controlledHeavyObservations_[index], std::move(observation), std::memory_order_release);
    }

    void LogControlledHeavyObservation(
        const wchar_t* event,
        const fasticc::ControlledAdmissionObservation& observation) const {
        const std::uint64_t userBefore = observation.userCpu100nsBefore.load(std::memory_order_relaxed);
        const std::uint64_t userAfter = observation.userCpu100nsAfter.load(std::memory_order_relaxed);
        const std::uint64_t kernelBefore = observation.kernelCpu100nsBefore.load(std::memory_order_relaxed);
        const std::uint64_t kernelAfter = observation.kernelCpu100nsAfter.load(std::memory_order_relaxed);
        const std::uint64_t cyclesBefore = observation.cyclesBefore.load(std::memory_order_relaxed);
        const std::uint64_t cyclesAfter = observation.cyclesAfter.load(std::memory_order_relaxed);
        const bool cpuAvailable = observation.threadCpuAvailable.load(std::memory_order_relaxed);
        const bool cyclesAvailable = observation.cyclesAvailable.load(std::memory_order_relaxed);
        const DWORD pid = GetCurrentProcessId();
        const DWORD tid = static_cast<DWORD>(observation.threadId.load(std::memory_order_relaxed));
        const std::wstring line = L"event=" + std::wstring(event ? event : L"sample") +
            L" lane=" + ControlledHeavyLaneName(observation.lane) +
            L" pid=" + std::to_wstring(pid) + L" tid=" + std::to_wstring(tid) +
            L" checks=" + std::to_wstring(observation.checks.load(std::memory_order_relaxed)) +
            L" wait_ns=" + std::to_wstring(observation.waitNanoseconds.load(std::memory_order_relaxed)) +
            L" wait_available=" + std::to_wstring(observation.waitAvailable.load(std::memory_order_relaxed) ? 1 : 0) +
            L" acquired=" + std::to_wstring(observation.acquired.load(std::memory_order_relaxed) ? 1 : 0) +
            L" finished=" + std::to_wstring(observation.finished.load(std::memory_order_acquire) ? 1 : 0) +
            L" cpu_available=" + std::to_wstring(cpuAvailable ? 1 : 0) +
            L" cpu_user_100ns=" + std::to_wstring(cpuAvailable && userAfter >= userBefore ? userAfter - userBefore : 0u) +
            L" cpu_kernel_100ns=" + std::to_wstring(cpuAvailable && kernelAfter >= kernelBefore ? kernelAfter - kernelBefore : 0u) +
            L" cycles_available=" + std::to_wstring(cyclesAvailable ? 1 : 0) +
            L" cycles=" + std::to_wstring(cyclesAvailable && cyclesAfter >= cyclesBefore ? cyclesAfter - cyclesBefore : 0u) +
            L" context_switches_available=" + std::to_wstring(
                observation.contextSwitchesAvailable.load(std::memory_order_relaxed) ? 1 : 0) +
            L" business=" + std::to_wstring(observation.businessStarted.load(std::memory_order_relaxed) ? 1 : 0) +
            L" com_init_in_business=" + std::to_wstring(observation.comInitEntered.load(std::memory_order_relaxed) ? 1 : 0);
        fasticc::AppendDiagnosticLog(L"HEAVY_ADMISSION_MEASURE", line);
    }

#endif // QIEWER_ENABLE_TEST_HOOKS

    fasticc::CancellableMutex& HeavyMutexForLane(fasticc::HeavyAdmissionLane lane) noexcept {
        switch (lane) {
            case fasticc::HeavyAdmissionLane::RecipePreview:
            case fasticc::HeavyAdmissionLane::CompareDetail:
            case fasticc::HeavyAdmissionLane::OcrRegional:
                return heavyInteractiveMutex_;
            case fasticc::HeavyAdmissionLane::RecipeSave:
            case fasticc::HeavyAdmissionLane::Compression:
            case fasticc::HeavyAdmissionLane::WebpPrepare:
                return heavyDiskIoMutex_;
        }
        return heavyDiskIoMutex_;
    }

    void NotifyHeavyOperationCancel() noexcept {
        heavyInteractiveMutex_.NotifyCancel();
        heavyDiskIoMutex_.NotifyCancel();
    }

    template <typename Cancelled>
    std::unique_lock<fasticc::CancellableMutex> AcquireHeavyOperation(
        fasticc::HeavyAdmissionLane lane, Cancelled&& cancelled) {
        auto& laneMutex = HeavyMutexForLane(lane);
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        auto observation = LoadControlledHeavyObservation(lane);
        if (!observation) {
            return fasticc::AcquireCancellableLock(
                laneMutex, std::forward<Cancelled>(cancelled));
        }

        const DWORD pid = GetCurrentProcessId();
        const DWORD tid = GetCurrentThreadId();
        fasticc::AppendDiagnosticLog(L"HEAVY_ADMISSION_MEASURE",
            L"event=begin lane=" + std::wstring(ControlledHeavyLaneName(lane)) +
                L" pid=" + std::to_wstring(pid) + L" tid=" + std::to_wstring(tid));
        std::unique_lock<fasticc::CancellableMutex> lock;
        try {
            lock = fasticc::AcquireCancellableLockObserved(
                laneMutex, std::forward<Cancelled>(cancelled), observation);
        } catch (...) {
            LogControlledHeavyObservation(L"end_exception", *observation);
            throw;
        }
        LogControlledHeavyObservation(L"end", *observation);
        if (lane == fasticc::HeavyAdmissionLane::WebpPrepare &&
            shuttingDown_.load(std::memory_order_acquire)) {
            wchar_t rootText[32768]{};
            GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
                static_cast<DWORD>(std::size(rootText)));
            const std::filesystem::path expectedOutput = std::filesystem::path(rootText) / L"admission.jpg";
            const bool outputCreated = GetFileAttributesW(expectedOutput.c_str()) != INVALID_FILE_ATTRIBUTES;
            const bool cancelledBeforeBusiness = !lock.owns_lock() &&
                !observation->businessStarted.load(std::memory_order_acquire);
            fasticc::AppendDiagnosticLog(L"HEAVY_ADMISSION_TEST",
                L"phase=1 cancelled=" + std::to_wstring(cancelledBeforeBusiness ? 1 : 0) +
                    L" output_created=" + std::to_wstring(outputCreated ? 1 : 0) +
                    L" lane=WebpPrepare");
        }
        return lock;
#else
        return fasticc::AcquireCancellableLock(laneMutex, std::forward<Cancelled>(cancelled));
#endif
    }

    void MarkControlledHeavyBusiness(fasticc::HeavyAdmissionLane lane, bool comInitInBusiness) {
#if defined(QIEWER_ENABLE_TEST_HOOKS)
        const auto observation = LoadControlledHeavyObservation(lane);
        if (!observation) return;
        observation->businessStarted.store(true, std::memory_order_release);
        if (comInitInBusiness) observation->comInitEntered.store(true, std::memory_order_release);
        LogControlledHeavyObservation(L"business", *observation);
#else
        (void)lane;
        (void)comInitInBusiness;
#endif
    }

#if defined(QIEWER_ENABLE_TEST_HOOKS)
    int RunControlledPrefetchAliasTests() {
        if (!ControlledGuiValidationMode()) return -1;
        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(L"PREFETCH_ALIAS_TEST",
                std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        const auto waitFor = [&](const std::function<bool()>& predicate) {
            const ULONGLONG deadline = GetTickCount64() + 10000u;
            while (!predicate()) {
                if (GetTickCount64() >= deadline) return false;
                Sleep(5u);
            }
            return true;
        };
        wchar_t rootText[32768]{};
        GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
            static_cast<DWORD>(std::size(rootText)));
        const std::filesystem::path root(rootText);
        const auto rawPath = (root / L"alias.ARW").wstring();
        const auto jpgPath = (root / L"alias.jpg").wstring();
        const auto rawKey = LogicalCacheKey(rawPath);
        const auto jpgKey = LogicalCacheKey(jpgPath);
        const auto rawIdentity = QueryFileIdentity(rawPath);
        const auto jpgIdentity = QueryFileIdentity(jpgPath);
        const auto companion = RawViewportJpegCompanionPath(rawPath);
        check(rawIdentity.valid && jpgIdentity.valid && SamePath(companion, jpgPath),
            L"real Sony RAW and photographic sibling use the production companion index");
        CancelSpeculativePrefetch();
        check(waitFor([&]() { return imageCache_.InFlightPrefetchCount() == 0u; }),
            L"previous producers retire before controlled injection");
        InvalidateCachedPath(jpgPath);
        const auto epoch = imageCache_.CurrentPrefetchEpoch();
        const auto ticket = EnsurePrefetchTicket(epoch);
        PrefetchRequest request{rawPath, 512u, false, epoch, false, ticket, rawKey};
        request.fitViewportWidth = 128u;
        request.fitViewportHeight = 128u;
        request.viewportSourcePath = companion;
        request.viewportSourceKey = jpgKey;
        controlledPrefetchAliasPause_.store(true);
        struct ReleasePause {
            std::atomic_bool& pause;
            ~ReleasePause() { pause.store(false, std::memory_order_release); }
        } releasePause{controlledPrefetchAliasPause_};
        const ULONGLONG started = GetTickCount64();
        const auto retiredBefore = prefetchRetiredCount_.load();
        check(EnsurePrefetchWorkersStarted() &&
            imageCache_.QueuePrefetchCandidate(request, false, GetTickCount64(), 8u) &&
            waitFor([&]() { return controlledPrefetchAliasPaused_.load(); }),
            L"real worker pauses after sibling identity-after and before RAW alias Store");
        const auto oldPixels = imageCache_.PeekCpuImage(jpgKey);
        check(oldPixels && oldPixels->displayProxy && !oldPixels->fromRawPreview,
            L"physical JPG proxy is decoded and retained before the logical RAW commit");
        const bool replaced = CopyFileW((root / L"replacement.jpg").c_str(), jpgPath.c_str(), FALSE) != FALSE;
        const auto jpgAfter = QueryFileIdentity(jpgPath);
        check(replaced && jpgAfter.valid && !SameFileIdentity(jpgIdentity, jpgAfter),
            L"project-local sibling replacement changes its actual file identity");
        InvalidateCachedPath(jpgPath);
        const auto nextEpoch = imageCache_.CurrentPrefetchEpoch();
        check(nextEpoch > epoch && !imageCache_.PeekCpuImage(rawKey) && !imageCache_.PeekCpuImage(jpgKey),
            L"production invalidation retires the existing epoch and evicts both aliases");
        if (oldPixels && rawIdentity.valid) {
            // Reproduce the former unguarded call with the paused producer's
            // actual pixels; then erase the injected entry before releasing it.
            check(imageCache_.StoreCpuImage(rawKey, oldPixels, rawIdentity, false) &&
                imageCache_.PeekCpuImage(rawKey) == oldPixels,
                L"former unguarded speculative Store can reinsert stale alias pixels");
            imageCache_.InvalidateCpuPaths([&](const LogicalPathKey& path) {
                return path == rawKey || path == jpgKey;
            });
        }
        controlledPrefetchAliasPause_.store(false);
        check(waitFor([&]() { return !controlledPrefetchAliasPaused_.load() &&
                prefetchRetiredCount_.load() > retiredBefore; }) &&
            !imageCache_.PeekCpuImage(rawKey) && !imageCache_.PeekCpuImage(jpgKey) &&
            SameFileIdentity(rawIdentity, QueryFileIdentity(rawPath)),
            L"resumed production Store rejects the retired epoch while RAW identity is unchanged");
        request.epoch = nextEpoch;
        request.ticket = EnsurePrefetchTicket(nextEpoch);
        check(imageCache_.QueuePrefetchCandidate(request, false, GetTickCount64(), 8u) &&
            waitFor([&]() { return imageCache_.PeekCpuImage(rawKey) != nullptr; }),
            L"new epoch can decode and commit the replacement on the same RAW logical path");
        const auto fresh = imageCache_.PeekCpuImage(rawKey);
        const auto physical = imageCache_.PeekCpuImage(jpgKey);
        check(fresh && physical == fresh && fresh != oldPixels && fresh->displayProxy &&
            !fresh->fromRawPreview && oldPixels && fresh->srgbPixels != oldPixels->srgbPixels,
            L"replacement aliases share new JPG pixels without manufacturing RAW native authority");
        fasticc::AppendDiagnosticLog(L"PREFETCH_ALIAS_TEST",
            L"MEASURE elapsedMs=" + std::to_wstring(GetTickCount64() - started) +
            L" retired=" + std::to_wstring(prefetchRetiredCount_.load() - retiredBefore));
        fasticc::AppendDiagnosticLog(L"PREFETCH_ALIAS_TEST",
            L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

    template <typename Predicate>
    bool WaitForControlledOwnerCompletion(Predicate ready, ULONGLONG timeout = 15000u) {
        const ULONGLONG deadline = GetTickCount64() + timeout;
        while (!ready() && GetTickCount64() < deadline) {
            MSG timer{};
            while (PeekMessageW(&timer, hwnd_, WM_TIMER, WM_TIMER, PM_REMOVE)) DispatchMessageW(&timer);
            Sleep(10u);
        }
        return ready();
    }

    LRESULT RunControlledRetainedCompletionTests() {
        if (pdfRuntime_.DocumentActive() && pdfRuntime_.Session()) {
            settings_.ocrEngine = 0;
            SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_OCR_COMPLETION_POST", L"1");
            StartPdfEntireDocumentOcr();
            const bool recovered = ocrBusy_ &&
                WaitForControlledOwnerCompletion([&]() { return !ocrBusy_; }) &&
                ocrOverlay_.UsesSplitWorkspace();
            SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_OCR_COMPLETION_POST", nullptr);
            CancelOcr();
            if (!recovered) return 1;
            fasticc::AppendDiagnosticLog(L"RETAINED_COMPLETION_TEST", L"PASS whole-document PDF OCR without a posted wake");
            return 0;
        }
        if (!currentImage_ || !bitmap_ || imageLoad_.IsForegroundActive()) return -1;
        settings_.ocrEngine = 0;
        SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_OCR_COMPLETION_POST", L"1");
        RequestOcrForRegion({});
        const bool ocrRecovered = ocrBusy_ &&
            WaitForControlledOwnerCompletion([&]() { return !ocrBusy_; }) &&
            ocrOverlay_.UsesSplitWorkspace();
        SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_OCR_COMPLETION_POST", nullptr);
        CancelOcr();
        if (!ocrRecovered) return 1;

        const std::wstring source = CurrentSourcePath();
        const std::wstring target = (std::filesystem::path(source).parent_path() / L"paired.jpg").wstring();

        // Q2: Verify all five scalar terminal slots keep the owner timer alive
        // even when busy/in-flight counts are zero, consume once on pure WM_TIMER,
        // and stop the timer once idle; also verify AI Photoshop worker exception
        // releases aiPhotoshopInFlight_ via RAII after publishing its terminal slot.
        {
            if (!WaitForControlledOwnerCompletion([&]() {
                    return !OwnerCompletionTransportActive() && !ownerCompletionTimerArmed_;
                })) return 10;

            const auto savedAiGeneration = aiElementEditGeneration_;
            aiElementEditGeneration_ = 777u;
            SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_AI_PHOTOSHOP_WORKER", L"1");
            auto* aiReq = new qiewer::aiedit::PhotoshopSendRequest{};
            aiReq->generation = 777u;
            aiReq->sourcePath = source;
            aiReq->paths.push_back(source);
            HandleAiPhotoshopSend(aiReq);
            const bool aiWorkerRecovered =
                WaitForControlledOwnerCompletion([&]() {
                    return aiPhotoshopInFlight_.load(std::memory_order_acquire) == 0u &&
                        aiPhotoshopTerminalFailure_.load(std::memory_order_acquire) == 0u &&
                        !ownerCompletionTimerArmed_;
                });
            SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_AI_PHOTOSHOP_WORKER", nullptr);
            aiElementEditGeneration_ = savedAiGeneration;
            if (!aiWorkerRecovered || aiPhotoshopInFlight_.load(std::memory_order_acquire) != 0u ||
                aiPhotoshopTerminalFailure_.load(std::memory_order_acquire) != 0u ||
                ownerCompletionTimerArmed_) return 11;

            const auto verifyTerminalSlot = [&](auto armSlot, auto isCleared) -> bool {
                armSlot();
                if (!OwnerCompletionTransportActive() || !ArmOwnerCompletionTimer()) return false;
                return WaitForControlledOwnerCompletion([&]() {
                    return isCleared() && !ownerCompletionTimerArmed_;
                });
            };
            if (!verifyTerminalSlot(
                    [&]() { aiPhotoshopTerminalFailure_.store(9001u, std::memory_order_release); },
                    [&]() { return aiPhotoshopTerminalFailure_.load(std::memory_order_acquire) == 0u; })) return 12;
            if (!verifyTerminalSlot(
                    [&]() { rightCompareCandidateTerminal_.store(9002u, std::memory_order_release); },
                    [&]() { return rightCompareCandidateTerminal_.load(std::memory_order_acquire) == 0u; })) return 13;
            if (!verifyTerminalSlot(
                    [&]() { temporaryGroupExportTerminalFailure_.store(true, std::memory_order_release); },
                    [&]() { return !temporaryGroupExportTerminalFailure_.load(std::memory_order_acquire); })) return 14;
            if (!verifyTerminalSlot(
                    [&]() { pdfExportTerminalFailure_.store(9003u, std::memory_order_release); },
                    [&]() { return pdfExportTerminalFailure_.load(std::memory_order_acquire) == 0u; })) return 15;
            if (!verifyTerminalSlot(
                    [&]() { pdfPhotoshopTerminalFailure_.store(9004u, std::memory_order_release); },
                    [&]() { return pdfPhotoshopTerminalFailure_.load(std::memory_order_acquire) == 0u; })) return 16;
        }

        // Q3: Running-image panel post failure and worker exception both settle
        // autonomously under pure WM_TIMER and stop the timer once idle.
        {
            SetEnvironmentVariableW(L"QIEWER_TEST_RUNNING_PANEL_FAIL_POST", L"1");
            StartRunningImagePanelRequest(RunningImagePanelRequestKind::Refresh);
            const bool panelPostRecovered = runningImagePanelQueryActive_ && ownerCompletionTimerArmed_ &&
                WaitForControlledOwnerCompletion([&]() {
                    return !runningImagePanelQueryActive_ &&
                        runningImagePanelMailbox_.PendingCount() == 0u &&
                        !ownerCompletionTimerArmed_;
                });
            SetEnvironmentVariableW(L"QIEWER_TEST_RUNNING_PANEL_FAIL_POST", nullptr);
            if (!panelPostRecovered) return 17;

            SetEnvironmentVariableW(L"QIEWER_TEST_RUNNING_PANEL_FAIL_WORKER", L"1");
            StartRunningImagePanelRequest(RunningImagePanelRequestKind::Refresh);
            const bool panelWorkerRecovered = runningImagePanelQueryActive_ && ownerCompletionTimerArmed_ &&
                WaitForControlledOwnerCompletion([&]() {
                    return !runningImagePanelQueryActive_ &&
                        runningImagePanelQueryTerminalFailure_.load(std::memory_order_acquire) == 0u &&
                        !ownerCompletionTimerArmed_;
                });
            SetEnvironmentVariableW(L"QIEWER_TEST_RUNNING_PANEL_FAIL_WORKER", nullptr);
            if (!panelWorkerRecovered) return 18;
        }

        // C1: Verify all five N09 lanes complete autonomously under pure WM_TIMER
        // on both post failure (retained payload) and admission+post failure
        // (scalar fallback), and verify single-click drain-then-continue vs safe
        // refusal when draining changed source/mode.
        {
            struct ControlledN09Scope {
                ViewerApp* app;
                int savedJpegQuality = 85;
                bool savedAutoRefresh = false;
                std::wstring savedWatchPath;
                FileIdentityRecord savedWatchIdentity;
                ~ControlledN09Scope() {
                    app->controlledFailN09Post_.store(false, std::memory_order_release);
                    app->controlledFailN09Admission_.store(false, std::memory_order_release);
                    app->controlledInputCapture_ = false;
                    app->settings_.quickJpegQuality = savedJpegQuality;
                    app->settings_.autoRefreshExternalChanges = savedAutoRefresh;
                    app->externalEditWatchPath_ = savedWatchPath;
                    app->externalEditWatchIdentity_ = savedWatchIdentity;
                    app->forceQuickCompressionJpeg_ = false;
                }
            } n09Scope{this, settings_.quickJpegQuality, settings_.autoRefreshExternalChanges,
                       externalEditWatchPath_, externalEditWatchIdentity_};

            // 1) ClipboardCopy: post failure, admission+post failure, same-premise re-entry
            controlledFailN09Post_.store(true, std::memory_order_release);
            controlledFailN09Admission_.store(false, std::memory_order_release);
            QueueClipboardCopy();
            if (!clipboardCopyBusy_ || !ownerCompletionTimerArmed_ ||
                !WaitForControlledOwnerCompletion([&]() {
                    return !clipboardCopyBusy_ && clipboardMailbox_.PendingCount() == 0u &&
                        !ownerCompletionTimerArmed_;
                })) return 21;

            controlledFailN09Admission_.store(true, std::memory_order_release);
            QueueClipboardCopy();
            if (!clipboardCopyBusy_ || !ownerCompletionTimerArmed_ ||
                !WaitForControlledOwnerCompletion([&]() {
                    return !clipboardCopyBusy_ &&
                        clipboardTerminalFallbackGeneration_.load(std::memory_order_acquire) == 0u &&
                        !ownerCompletionTimerArmed_;
                })) return 22;

            {
                const std::uint64_t staleGen = ++clipboardGeneration_;
                clipboardCopyBusy_ = true;
                clipboardTerminalFallbackGeneration_.store(staleGen, std::memory_order_release);
                controlledFailN09Admission_.store(false, std::memory_order_release);
                QueueClipboardCopy();
                if (!clipboardCopyBusy_ || clipboardGeneration_.load(std::memory_order_acquire) <= staleGen ||
                    clipboardTerminalFallbackGeneration_.load(std::memory_order_acquire) != 0u ||
                    !WaitForControlledOwnerCompletion([&]() {
                        return !clipboardCopyBusy_ && clipboardMailbox_.PendingCount() == 0u &&
                            !ownerCompletionTimerArmed_;
                    })) return 23;
            }

            // 2) Compression: scalar fallback, retained payload, same-premise re-entry
            // preserving forceQuickCompressionJpeg_, and safe refusal when drained
            // old result switches to CompressionCompare.
            settings_.quickJpegQuality = 40;
            controlledFailN09Post_.store(true, std::memory_order_release);
            controlledFailN09Admission_.store(true, std::memory_order_release);
            StartCompression();
            if (!compression_.busy || !ownerCompletionTimerArmed_ ||
                !WaitForControlledOwnerCompletion([&]() {
                    return !compression_.busy && workspaceMode_ == WorkspaceMode::Normal &&
                        compressionTerminalFallbackGeneration_.load(std::memory_order_acquire) == 0u &&
                        !ownerCompletionTimerArmed_;
                })) return 24;

            controlledFailN09Admission_.store(false, std::memory_order_release);
            StartCompression();
            if (!compression_.busy || !ownerCompletionTimerArmed_ ||
                !WaitForControlledOwnerCompletion([&]() {
                    return !compression_.busy && compressionMailbox_.PendingCount() == 0u &&
                        !compressionPreviewUpload_ && !ownerCompletionTimerArmed_;
                })) return 25;
            if (workspaceMode_ != WorkspaceMode::CompressionCompare) return 26;
            CancelCompression();
            if (workspaceMode_ != WorkspaceMode::Normal) return 27;

            {
                const std::uint64_t staleGen = ++compressionGeneration_;
                compression_.busy = true;
                compressionTerminalFallbackGeneration_.store(staleGen, std::memory_order_release);
                forceQuickCompressionJpeg_ = true;
                controlledFailN09Admission_.store(true, std::memory_order_release);
                StartCompression();
                if (forceQuickCompressionJpeg_ || !compression_.busy ||
                    compressionGeneration_.load(std::memory_order_acquire) <= staleGen ||
                    !WaitForControlledOwnerCompletion([&]() {
                        return !compression_.busy && workspaceMode_ == WorkspaceMode::Normal &&
                            compressionTerminalFallbackGeneration_.load(std::memory_order_acquire) == 0u &&
                            !ownerCompletionTimerArmed_;
                    })) return 28;
            }
            {
                const std::wstring stagedTemp = BuildSiblingTemporaryPath(source, L".jpg");
                const BOOL copied = CopyFileW(source.c_str(), stagedTemp.c_str(), FALSE);
                if (copied == FALSE) {
                    fasticc::AppendDiagnosticLog(L"RETAINED_COMPLETION_TEST", L"FAIL 29 copy_failed");
                    return 29;
                }
                const std::uint64_t retainedGen = ++compressionGeneration_;
                auto staged = std::make_unique<CompressionAsyncResult>();
                staged->generation = retainedGen;
                staged->sourcePath = source;
                staged->temporaryPath = stagedTemp;
                staged->sourceIdentity = QueryFileIdentity(source);
                staged->stagedIdentity = QueryFileIdentity(stagedTemp);
                staged->sourceBytes = staged->sourceIdentity.fileSize;
                staged->compressedBytes = staged->sourceBytes > 16u ? staged->sourceBytes / 2u : 1u;
                staged->sourcePreview = currentImage_;
                staged->preview = currentImage_;
                staged->outputWidth = currentImage_->width;
                staged->outputHeight = currentImage_->height;
                const auto pub = compressionMailbox_.PublishRetained(
                    std::move(staged), [](std::uintptr_t) { return false; });
                StartCompression();
                const WorkspaceMode modeAfter = workspaceMode_;
                const std::uint64_t genAfter = compressionGeneration_.load(std::memory_order_acquire);
                const bool busyAfter = compression_.busy;
                const bool enteredCompareWithoutRelaunch =
                    modeAfter == WorkspaceMode::CompressionCompare &&
                    genAfter == retainedGen &&
                    !busyAfter;
                CancelCompression();
                DeleteFileW(stagedTemp.c_str());
                if (!enteredCompareWithoutRelaunch || workspaceMode_ != WorkspaceMode::Normal) {
                    fasticc::AppendDiagnosticLog(L"RETAINED_COMPLETION_TEST",
                        L"FAIL 29 pubId=" + std::to_wstring(pub.id) +
                        L" modeAfter=" + std::to_wstring(static_cast<int>(modeAfter)) +
                        L" genAfter=" + std::to_wstring(genAfter) +
                        L" retainedGen=" + std::to_wstring(retainedGen) +
                        L" busyAfter=" + std::to_wstring(busyAfter ? 1 : 0) +
                        L" modeFinal=" + std::to_wstring(static_cast<int>(workspaceMode_)));
                    return 29;
                }
            }

            // 3) ExternalEditPrepare (StartWebpPhotoshopConversion): scalar fallback,
            // retained payload, and same-premise single-call re-entry.
            controlledInputCapture_ = true;
            controlledFailN09Post_.store(true, std::memory_order_release);
            controlledFailN09Admission_.store(true, std::memory_order_release);
            StartWebpPhotoshopConversion(source, L"C:\\Photoshop.exe");
            if (!externalEditPrepareBusy_ || !ownerCompletionTimerArmed_ ||
                !WaitForControlledOwnerCompletion([&]() {
                    return !externalEditPrepareBusy_ &&
                        externalEditPrepareTerminalFallbackGeneration_.load(std::memory_order_acquire) == 0u &&
                        !ownerCompletionTimerArmed_;
                })) return 30;

            controlledFailN09Admission_.store(false, std::memory_order_release);
            controlledInputActions_.clear();
            StartWebpPhotoshopConversion(source, L"C:\\Photoshop.exe");
            if (!externalEditPrepareBusy_ || !ownerCompletionTimerArmed_ ||
                !WaitForControlledOwnerCompletion([&]() {
                    return !externalEditPrepareBusy_ && externalEditPrepareMailbox_.PendingCount() == 0u &&
                        !ownerCompletionTimerArmed_;
                })) return 31;
            const bool launchedExternalAfterTimer = std::find(
                controlledInputActions_.begin(), controlledInputActions_.end(), L"ExternalEditor") !=
                controlledInputActions_.end();
            if (!launchedExternalAfterTimer) return 32;

            {
                const std::uint64_t staleGen = ++externalEditPrepareGeneration_;
                externalEditPrepareBusy_ = true;
                externalEditPrepareTerminalFallbackGeneration_.store(staleGen, std::memory_order_release);
                controlledFailN09Admission_.store(true, std::memory_order_release);
                StartWebpPhotoshopConversion(source, L"C:\\Photoshop.exe");
                if (!externalEditPrepareBusy_ ||
                    externalEditPrepareGeneration_.load(std::memory_order_acquire) <= staleGen ||
                    !WaitForControlledOwnerCompletion([&]() {
                        return !externalEditPrepareBusy_ &&
                            externalEditPrepareTerminalFallbackGeneration_.load(std::memory_order_acquire) == 0u &&
                            !ownerCompletionTimerArmed_;
                    })) return 33;
            }
            // Remove any generated .jpg sibling created by WebP->JPEG conversion test.
            {
                std::error_code ec;
                const auto dir = std::filesystem::path(source).parent_path();
                for (const auto& entry : std::filesystem::directory_iterator(dir, ec)) {
                    const std::wstring fname = entry.path().filename().wstring();
                    if (fname.rfind(L"fruits (", 0u) == 0u || fname.rfind(L"fruits_", 0u) == 0u) {
                        std::filesystem::remove(entry.path(), ec);
                    }
                }
            }
            controlledInputCapture_ = false;

            // 4) ExternalEditWatch (HandleExternalEditReturn): retained payload,
            // scalar fallback, and same-premise single-call re-entry.
            settings_.autoRefreshExternalChanges = true;
            externalEditWatchPath_ = source;
            externalEditWatchIdentity_ = QueryFileIdentity(source);
            controlledFailN09Post_.store(true, std::memory_order_release);
            controlledFailN09Admission_.store(false, std::memory_order_release);
            HandleExternalEditReturn();
            if (!externalEditWatchProbeBusy_ || !ownerCompletionTimerArmed_ ||
                !WaitForControlledOwnerCompletion([&]() {
                    return !externalEditWatchProbeBusy_ && externalEditWatchMailbox_.PendingCount() == 0u &&
                        !ownerCompletionTimerArmed_;
                })) return 34;

            controlledFailN09Admission_.store(true, std::memory_order_release);
            HandleExternalEditReturn();
            if (!externalEditWatchProbeBusy_ || !ownerCompletionTimerArmed_ ||
                !WaitForControlledOwnerCompletion([&]() {
                    return !externalEditWatchProbeBusy_ &&
                        externalEditWatchTerminalFallbackGeneration_.load(std::memory_order_acquire) == 0u &&
                        !ownerCompletionTimerArmed_;
                })) return 35;

            {
                const std::uint64_t staleGen = ++externalEditWatchGeneration_;
                externalEditWatchProbeBusy_ = true;
                externalEditWatchTerminalFallbackGeneration_.store(staleGen, std::memory_order_release);
                controlledFailN09Admission_.store(true, std::memory_order_release);
                HandleExternalEditReturn();
                if (!externalEditWatchProbeBusy_ ||
                    externalEditWatchGeneration_.load(std::memory_order_acquire) <= staleGen ||
                    !WaitForControlledOwnerCompletion([&]() {
                        return !externalEditWatchProbeBusy_ &&
                            externalEditWatchTerminalFallbackGeneration_.load(std::memory_order_acquire) == 0u &&
                            !ownerCompletionTimerArmed_;
                    })) return 36;
            }
        }

        SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_COMPARE_LOAD_POST", L"1");
        PrepareRightCompareCandidateAsync();
        const bool candidateRecovered = rightCompareCandidatePending_ &&
            WaitForControlledOwnerCompletion([&]() { return !rightCompareCandidatePending_; }) &&
            rightCompareCandidateReady_;
        CancelRightCompareCandidatePreparation();
        CompareEntryRequest enterRequest;
        enterRequest.autoFill = CompareEntryAutoFillPolicy::None;
        enterRequest.roleOrder = BuildCompareLayoutRoles(CompareLayout::TwoVertical);
        EnterCompareWorkspace(enterRequest);
        if (!candidateRecovered || workspaceMode_ != WorkspaceMode::Compare) return 2;
        const std::size_t index = CompareRoleIndex(CompareRole::Compare1);
        const int pane = ComparePaneForRole(CompareRole::Compare1);
        StartCompareLoadForRole(FileImageLoadSource(target), CompareRole::Compare1, CompareLoadReason::ManualOpen);
        const bool paneRecovered = compareSession_.PendingSourceByRole()[index] &&
            WaitForControlledOwnerCompletion([&]() { return !compareSession_.PendingSourceByRole()[index]; }) &&
            compareSession_.PaneBitmap()[index] && SamePath(compareSession_.PanePath()[index], target);
        SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_COMPARE_LOAD_POST", nullptr);
        if (!paneRecovered || pane < 0) return 3;

        auto proxy = std::make_shared<DecodedImage>(*compareSession_.PaneImage()[index]);
        proxy->displayProxy = true;
        const auto identity = compareSession_.PaneIdentity()[index];
        compareSession_.CommitPaneSource(index, proxy, FileImageLoadSource(target), identity);
        auto invalidNative = std::make_shared<DecodedImage>();
        compareSession_.SetReadyNativeImage(index, invalidNative, identity);
        compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Ready);
        compareSession_.SetActualSizePending(index, true);
        auto& wall = compareThumbnailBrowserStates_[index];
        wall.visible = wall.closing = true;
        wall.selectedPath = target;
        wall.transitionStartedAt = 0u;
        if (PresentCachedCompareNative(pane) || wall.visible || wall.closing ||
            compareSession_.ReadyNativeImage()[index] || compareSession_.ActualSizePending()[index] ||
            compareSession_.PaneImage()[index] != proxy || !compareSession_.PaneBitmap()[index]) return 4;

        // Q3: Compare upgrade post failure settles autonomously under pure WM_TIMER,
        // closes the pending thumbnail wall for the failed pane, and continues
        // sequential Native warm-up on the remaining pane.
        {
            const std::size_t otherIndex = CompareRoleIndex(CompareRole::Original);
            const int otherPane = ComparePaneForRole(CompareRole::Original);
            if (otherPane < 0 || !compareSession_.PaneImage()[otherIndex]) return 19;
            auto otherProxy = std::make_shared<DecodedImage>(*compareSession_.PaneImage()[otherIndex]);
            otherProxy->displayProxy = true;
            const auto otherIdentity = compareSession_.PaneIdentity()[otherIndex];
            const std::wstring otherPath = compareSession_.PanePath()[otherIndex];
            compareSession_.CommitPaneSource(otherIndex, otherProxy, FileImageLoadSource(otherPath), otherIdentity);
            auto otherNative = std::make_shared<DecodedImage>();
            otherNative->width = 64u;
            otherNative->height = 64u;
            otherNative->sourceWidth = 64u;
            otherNative->sourceHeight = 64u;
            otherNative->displayProxy = false;
            otherNative->srgbPixels.assign(64u * 64u * 4u, 0xCCu);
            otherNative->displayPixels = otherNative->srgbPixels;
            compareSession_.SetReadyNativeImage(otherIndex, otherNative, otherIdentity);
            compareSession_.SetQualityIntent(otherIndex, fasticc::CompareQualityIntent::NativePreferred);
            compareSession_.SetUpgradeState(otherIndex, fasticc::CompareUpgradeState::Idle);

            compareSession_.SetQualityIntent(index, fasticc::CompareQualityIntent::NativePreferred);
            compareSession_.SetUpgradeState(index, fasticc::CompareUpgradeState::Idle);
            compareSession_.SetActualSizePending(index, true);
            wall.visible = wall.closing = true;
            wall.selectedPath = target;
            wall.transitionStartedAt = 0u;

            SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_COMPARE_UPGRADE_POST", L"1");
            QueueComparePaneUpgrade(pane, 0u);
            const bool upgradeArmed = ownerCompletionTimerArmed_ && compareSession_.AnyUpgradeInFlight();
            const bool upgradeSettled = upgradeArmed &&
                WaitForControlledOwnerCompletion([&]() {
                    return compareSession_.UpgradeState()[index] == fasticc::CompareUpgradeState::Failed &&
                        !compareSession_.HasUpgradeDeliveryFailure() &&
                        !ownerCompletionTimerArmed_;
                });
            SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_COMPARE_UPGRADE_POST", nullptr);
            if (!upgradeSettled || wall.visible || wall.closing ||
                compareSession_.ActualSizePending()[index] ||
                compareSession_.PaneImage()[index] != proxy || !compareSession_.PaneBitmap()[index] ||
                compareSession_.UpgradeState()[otherIndex] != fasticc::CompareUpgradeState::Ready ||
                compareSession_.PaneImage()[otherIndex] != otherNative) return 20;
        }

        // C1 (5/5): ClipboardPaste (StartNormalClipboardLoad + outer PasteClipboardIntoNormal)
        // autonomous WM_TIMER recovery on scalar fallback & retained payload,
        // same-premise single-click continue, and safe refusal when drained old paste
        // changed current image.
        {
            ExitCompareWorkspace();
            if (workspaceMode_ != WorkspaceMode::Normal) return 37;
            auto encodedBytes = std::make_shared<std::vector<BYTE>>();
            {
                std::ifstream input(std::filesystem::path(source), std::ios::binary);
                if (!input) return 38;
                input.seekg(0, std::ios::end);
                const auto size = input.tellg();
                if (size <= 0) return 38;
                input.seekg(0, std::ios::beg);
                encodedBytes->resize(static_cast<std::size_t>(size));
                input.read(reinterpret_cast<char*>(encodedBytes->data()), size);
            }
            ImageLoadSource clipSource{};
            clipSource.kind = ImageLoadSourceKind::Clipboard;
            clipSource.encodedBytes = encodedBytes;
            clipSource.displayName = L"controlled-paste.jpg";
            clipSource.displayFormat = L"JPEG";

            struct PasteFlagGuard {
                ViewerApp* app;
                ~PasteFlagGuard() {
                    app->controlledFailN09Post_.store(false, std::memory_order_release);
                    app->controlledFailN09Admission_.store(false, std::memory_order_release);
                }
            } pasteGuard{this};

            // Scalar fallback (admission + post fail) clears clipboardPasteBusy_ and unblocks OperationGate
            controlledFailN09Post_.store(true, std::memory_order_release);
            controlledFailN09Admission_.store(true, std::memory_order_release);
            StartNormalClipboardLoad(clipSource);
            if (!clipboardPasteBusy_ || !ownerCompletionTimerArmed_ ||
                !WaitForControlledOwnerCompletion([&]() {
                    return !clipboardPasteBusy_ &&
                        clipboardPasteTerminalFallbackGeneration_.load(std::memory_order_acquire) == 0u &&
                        !ownerCompletionTimerArmed_;
                })) return 39;
            if (!CurrentOperationGate().CanStartAutoImageExport().allowed) return 40;

            // Retained payload (post fail only) adopts clipboard image via pure WM_TIMER
            controlledFailN09Admission_.store(false, std::memory_order_release);
            StartNormalClipboardLoad(clipSource);
            if (!clipboardPasteBusy_ || !ownerCompletionTimerArmed_ ||
                !WaitForControlledOwnerCompletion([&]() {
                    return !clipboardPasteBusy_ && clipboardPasteMailbox_.PendingCount() == 0u &&
                        !ownerCompletionTimerArmed_;
                })) return 41;
            if (!currentImage_ || !CurrentSourcePath().empty()) return 42;

            // Same-premise single-call re-entry after scalar terminal fallback
            {
                const std::uint64_t staleGen = ++clipboardPasteGeneration_;
                clipboardPasteBusy_ = true;
                clipboardPasteTerminalFallbackGeneration_.store(staleGen, std::memory_order_release);
                controlledFailN09Admission_.store(true, std::memory_order_release);
                StartNormalClipboardLoad(clipSource);
                if (!clipboardPasteBusy_ ||
                    clipboardPasteGeneration_.load(std::memory_order_acquire) <= staleGen ||
                    !WaitForControlledOwnerCompletion([&]() {
                        return !clipboardPasteBusy_ &&
                            clipboardPasteTerminalFallbackGeneration_.load(std::memory_order_acquire) == 0u &&
                            !ownerCompletionTimerArmed_;
                    })) return 43;
            }

            // Changed-premise safe refusal: draining retained valid paste adopts old image
            // and refuses to launch the second paste request automatically.
            {
                const std::uint64_t retainedGen = ++clipboardPasteGeneration_;
                auto staged = std::make_unique<ClipboardPasteAsyncResult>();
                staged->generation = retainedGen;
                staged->result = S_OK;
                staged->source = clipSource;
                staged->image = std::make_shared<DecodedImage>(*currentImage_);
                clipboardPasteBusy_ = true;
                clipboardPasteMailbox_.PublishRetained(std::move(staged), [](std::uintptr_t) { return false; });
                const std::uint64_t loadGenBefore = imageLoad_.CurrentGeneration();
                StartNormalClipboardLoad(clipSource);
                if (clipboardPasteBusy_ ||
                    clipboardPasteGeneration_.load(std::memory_order_acquire) != retainedGen ||
                    imageLoad_.CurrentGeneration() == loadGenBefore) return 44;
            }

            // Outer PasteClipboardIntoNormal drains retained paste and refuses silently
            // when the drained result changed currentImage_.
            {
                const std::uint64_t retainedGen = ++clipboardPasteGeneration_;
                auto staged = std::make_unique<ClipboardPasteAsyncResult>();
                staged->generation = retainedGen;
                staged->result = S_OK;
                staged->source = clipSource;
                staged->image = std::make_shared<DecodedImage>(*currentImage_);
                clipboardPasteBusy_ = true;
                clipboardPasteMailbox_.PublishRetained(std::move(staged), [](std::uintptr_t) { return false; });
                const std::uint64_t loadGenBefore = imageLoad_.CurrentGeneration();
                PasteClipboardIntoNormal();
                if (clipboardPasteBusy_ ||
                    clipboardPasteGeneration_.load(std::memory_order_acquire) != retainedGen ||
                    imageLoad_.CurrentGeneration() == loadGenBefore) return 45;
            }
        }
        fasticc::AppendDiagnosticLog(L"RETAINED_COMPLETION_TEST",
            L"PASS local OCR, five N09 lanes + outer paste re-entry, five terminal slots, AI worker exception, running panel, right compare candidate, Compare load/upgrade post failure and Native upload failure");
        return 0;
    }

    LRESULT RunControlledCompareNativeUploadTests() {
        if (workspaceMode_ != WorkspaceMode::Normal || !currentImage_ || !bitmap_ ||
            imageLoad_.IsForegroundActive()) return -1;
        const auto target = (std::filesystem::path(CurrentSourcePath()).parent_path() / L"paired.jpg").wstring();
        const auto identity = QueryFileIdentity(target);
        std::shared_ptr<DecodedImage> native;
        if (!identity.valid || FAILED(DecodePath(wicFactory_, target, monitorProfilePath_, native)) ||
            !native || static_cast<std::uint64_t>(native->width) * native->height < 12000000u) return 1;
        auto proxy = fasticc::BuildPreviewProxy(*native, 960u);
        if (!proxy || !proxy->displayProxy) return 2;

        CompareEntryRequest enterRequest;
        enterRequest.autoFill = CompareEntryAutoFillPolicy::None;
        enterRequest.roleOrder = BuildCompareLayoutRoles(CompareLayout::TwoVertical);
        EnterCompareWorkspace(enterRequest);
        const auto role = CompareRole::Compare1;
        const auto index = CompareRoleIndex(role);
        const int pane = ComparePaneForRole(role);
        if (workspaceMode_ != WorkspaceMode::Compare || pane < 0) return 3;
        const auto source = FileImageLoadSource(target);
        const auto setProxy = [&]() {
            ReleaseComparePanePresentation(index);
            compareSession_.CommitPaneSource(index, proxy, source, identity);
            return SUCCEEDED(CreateBitmapForImage(*proxy, &compareSession_.PaneBitmap()[index]));
        };
        if (!setProxy()) return 4;

        const auto oldTotal = controlledTotalPhysBytes_;
        const auto oldAvailable = controlledAvailablePhysBytes_;
        controlledTotalPhysBytes_ = 8ull * 1024 * 1024 * 1024;
        controlledAvailablePhysBytes_ = 384ull * 1024 * 1024;
        MaybeUpgradeComparePane(pane);
        const bool deniedUnderPressure = !compareNativeUpload_ && !compareSession_.AnyUpgradeInFlight() &&
            compareSession_.PaneImage()[index] == proxy;
        controlledTotalPhysBytes_ = oldTotal;
        controlledAvailablePhysBytes_ = oldAvailable;
        if (!deniedUnderPressure) return 5;

        compareSession_.StoreSessionImage(target, native, identity);
        const auto begin = [&](bool cached) {
            if (!cached) compareSession_.SetReadyNativeImage(index, native, identity);
            const bool started = PresentCachedCompareNative(pane);
            KillTimer(hwnd_, kCompareNativeUploadTimerId);
            return started && compareNativeUpload_ && compareNativeUpload_->roleIndex == index;
        };
        ID2D1Bitmap* oldBitmap = compareSession_.PaneBitmap()[index];
        if (!begin(true)) return 6;
        StepCompareNativeUpload();
        if (!compareNativeUpload_ || !compareNativeUpload_->uploadedRows ||
            compareSession_.PaneBitmap()[index] != oldBitmap) return 7;
        compareCurtainDragging_ = true;
        const auto rows = compareNativeUpload_->uploadedRows;
        StepCompareNativeUpload();
        compareCurtainDragging_ = false;
        if (!compareNativeUpload_ || compareNativeUpload_->uploadedRows != rows ||
            compareSession_.PaneBitmap()[index] != oldBitmap) return 8;
        controlledCooperativeUploadFailure_ = true;
        StepCompareNativeUpload();
        controlledCooperativeUploadFailure_ = false;
        if (compareNativeUpload_ || compareSession_.PaneBitmap()[index] != oldBitmap ||
            compareSession_.ReadyNativeImage()[index] ||
            compareSession_.UpgradeState()[index] != fasticc::CompareUpgradeState::Failed) return 9;

        if (!begin(false)) return 10;
        StepCompareNativeUpload();
        if (!compareNativeUpload_) return 11;
        compareNativeUpload_->target = nullptr;
        StepCompareNativeUpload();
        // Cancel the scheduled retry before checking the retired resources.
        CancelCompareNativeUpload();
        if (compareSession_.PaneBitmap()[index] != oldBitmap ||
            compareSession_.PaneImage()[index] != proxy) return 12;

        // This artificial wide raster reaches the real D2D texture limit.
        // Real JPEG pixels above already exercised both cache and row copies.
        const UINT maximum = renderTarget_->GetMaximumBitmapSize();
        auto wide = std::make_shared<DecodedImage>();
        wide->width = maximum + 1u;
        wide->height = (2u * 1024u * 1024u + wide->width - 1u) / wide->width;
        wide->srgbPixels.resize(static_cast<std::size_t>(wide->width) * wide->height * 4u, 0xFF);
        native = std::move(wide);
        if (!begin(false) || compareNativeUpload_->layout.empty()) return 13;
        for (int turn = 0; compareNativeUpload_ && turn < 64; ++turn) StepCompareNativeUpload();
        if (compareNativeUpload_ || compareSession_.PaneImage()[index] != native ||
            !compareTiledPresentation_[index].Matches(native.get())) return 14;
        fasticc::AppendDiagnosticLog(L"COMPARE_NATIVE_UPLOAD_TEST",
            L"COMPLETE failures=0 real cached rows, curtain pause, partial failure, target retirement, low memory, guttered tiles");
        return 0;
    }

    LRESULT RunControlledAdvancedCompletionTests() {
        if (!CurrentBrowseContentIsModel() || !modelStaticPreviewActive_) return -1;
        SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_ADVANCED_ADMISSION", L"1");
        const bool refused = !ActivateModelRealtimeFromInteraction();
        SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_ADVANCED_ADMISSION", nullptr);
        if (!refused || modelRealtimeActivationPending_ || modelRealtimeRequestIssued_ ||
            advancedPreviewActivationPending_ || imageLoad_.IsForegroundActive()) return 1;
        SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_ADVANCED_POST", L"1");
        SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_ADVANCED_ALLOCATION", L"1");
        const bool allocationRetired = ActivateModelRealtimeFromInteraction() &&
            WaitForControlledOwnerCompletion([&]() { return !modelRealtimeActivationPending_; }) &&
            !modelRealtimeRequestIssued_ && !advancedPreviewHost_.AdvancedActive() && modelStaticPreviewActive_;
        SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_ADVANCED_ALLOCATION", nullptr);
        const bool activated = allocationRetired && ActivateModelRealtimeFromInteraction() &&
            WaitForControlledOwnerCompletion([&]() { return !modelRealtimeActivationPending_; }) &&
            !modelRealtimeRequestIssued_ && advancedPreviewHost_.AdvancedActive();
        SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_ADVANCED_POST", nullptr);
        if (!activated) return 2;
        fasticc::AppendDiagnosticLog(L"ADVANCED_COMPLETION_TEST",
            L"PASS realtime admission and allocation retire; retry commits real model with no posted wake");
        return 0;
    }

    LRESULT RunControlledCompareTransferCompletionTest(HWND peer) {
        const auto& windows = runningImagePanelWindows_;
        const auto candidate = std::find_if(windows.begin(), windows.end(),
            [&](const auto& item) { return !item.self && item.hwnd == peer; });
        const auto self = std::find_if(windows.begin(), windows.end(),
            [](const auto& item) { return item.self; });
        if (candidate == windows.end() || self == windows.end() ||
            !GetPropW(peer, L"Qiewer.ControlledRunningPanel")) return -1;
        const std::vector<RunningImageWindowSnapshot> selected{*self, *candidate};
        CompareEntryRequest enterRequest;
        enterRequest.autoFill = CompareEntryAutoFillPolicy::None;
        enterRequest.roleOrder = BuildCompareLayoutRoles(CompareLayout::TwoVertical);
        EnterCompareWorkspace(enterRequest);
        SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_COMPARE_COMPLETION_POST", L"1");
        BeginAutoCompareFromOtherWindows(&selected);
        const bool retired = autoCompareTransferActive_ &&
            WaitForControlledOwnerCompletion([&]() { return !autoCompareTransferActive_; });
        SetEnvironmentVariableW(L"QIEWER_TEST_FAIL_COMPARE_COMPLETION_POST", nullptr);
        if (!retired) return 1;
        const bool imported = std::any_of(compareSession_.CandidatePool().begin(),
            compareSession_.CandidatePool().end(), [&](const auto& path) { return SamePath(path, selected[1].path); });
        fasticc::AppendDiagnosticLog(L"COMPARE_TRANSFER_COMPLETION_TEST",
            imported ? L"PASS committed peer preserved without completion post" :
                L"PASS rejected peer settled without completion post");
        return imported ? 0 : 2;
    }

    int RunControlledAsyncTerminalTests() {
        if (!ControlledGuiValidationMode()) return -1;
        if (clipboardCopyBusy_ || clipboardPasteBusy_ || compression_.busy ||
            externalEditPrepareBusy_ || externalEditWatchProbeBusy_ || dirty_ ||
            editWorkspaceRuntime_.Session().Active()) return -1;

        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(
                L"ASYNC_TERMINAL_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };

        // Exercise the actual Viewer thumbnail owner against the real loaded
        // sample. These are cache operations only; the source is not modified.
        const auto thumbnailSource = CurrentSourcePath();
        const auto thumbnailKey = LogicalCacheKey(thumbnailSource);
        const auto thumbnailIdentity = QueryFileIdentity(thumbnailSource);
        const auto thumbnailImage = currentImage_;
        const auto thumbnailProfile = ThumbnailMonitorProfileSnapshot();
        fasticc::UiAsyncGate thumbnailRequest;
        const auto thumbnailTicket = thumbnailRequest.Begin(thumbnailSource);
        const auto thumbnailEpoch = imageCache_.CurrentPrefetchEpoch();
        check(thumbnailIdentity.valid && thumbnailImage && StoreThumbnailImageIfCurrent(
            thumbnailKey, ThumbnailImageCacheEntry{thumbnailImage, thumbnailIdentity, 0u, false,
                ThumbnailPixelProvenance::QiewerClean}, thumbnailEpoch, thumbnailTicket, thumbnailProfile),
            L"typed thumbnail owner stores a current real sample");
        const auto retainedThumbnail = LookupThumbnailImage(thumbnailKey, thumbnailIdentity, true);
        check(retainedThumbnail.image == thumbnailImage && !retainedThumbnail.alreadyBadged &&
            retainedThumbnail.provenance == ThumbnailPixelProvenance::QiewerClean,
            L"thumbnail snapshot retains exact pixels identity and clean provenance");
        auto wrongIdentity = thumbnailIdentity;
        ++wrongIdentity.fileSize;
        check(!LookupThumbnailImage(thumbnailKey, wrongIdentity).image,
            L"thumbnail snapshot rejects a changed source version");
        const auto thumbnailUsage = ThumbnailImageUsageSnapshot();
        check(thumbnailUsage.first > 0u && thumbnailUsage.second >= DecodedImageByteSize(thumbnailImage) &&
            ThumbnailCacheBytesSnapshot() == thumbnailUsage.second + thumbnailBitmapBytes_.load(),
            L"thumbnail owner preserves separate CPU and bitmap accounting");
        InvalidateCachedPaths({thumbnailSource});
        check(retainedThumbnail.image == thumbnailImage && !LookupThumbnailImage(thumbnailKey, thumbnailIdentity).image,
            L"invalidation erases residency while an old shared snapshot stays alive");
        check(!StoreThumbnailImageIfCurrent(thumbnailKey, retainedThumbnail, thumbnailEpoch,
                thumbnailTicket, thumbnailProfile) && !CachedFolderIdentity(thumbnailSource).valid &&
                !LookupThumbnailImage(thumbnailKey, thumbnailIdentity).image,
            L"old thumbnail epoch cannot republish pixels or its folder fingerprint");
        SetThumbnailMonitorProfile(thumbnailProfile + L".controlled-mismatch");
        check(!StoreThumbnailImageIfCurrent(thumbnailKey, retainedThumbnail, imageCache_.CurrentPrefetchEpoch(),
                thumbnailTicket, thumbnailProfile),
            L"thumbnail commit rejects a changed monitor profile");
        SetThumbnailMonitorProfile(thumbnailProfile);
        check(StoreThumbnailImageIfCurrent(thumbnailKey, retainedThumbnail, imageCache_.CurrentPrefetchEpoch(),
                thumbnailTicket, thumbnailProfile),
            L"fresh thumbnail epoch restores the same real source through its owner");
        thumbnailRequest.Cancel();
        check(!StoreThumbnailImageIfCurrent(thumbnailKey, retainedThumbnail, imageCache_.CurrentPrefetchEpoch(),
                thumbnailTicket, thumbnailProfile),
            L"cancelled thumbnail ticket cannot publish even in the current epoch");

        // Run the real recipe-preview worker while another operation retains
        // heavy admission. Supersession must let it join without releasing the
        // holder, then the normal window message retires its exact result.
        CancelPendingFullUpgrade();
        const auto originalRecipeSource = editWorkspaceRuntime_.RecipeSourceImage();
        const auto originalRecipe = editWorkspaceRuntime_.Recipe();
        check(editWorkspaceRuntime_.EnsureRasterEditSession(thumbnailImage, thumbnailSource, thumbnailIdentity),
            L"production workspace owner opens the captured source for preview admission");
        // A browse-only owner is closed after its previous reset. Open it through
        // the normal session API and re-arm only after prior workers have joined.
        editWorkspaceRuntime_.JoinRecipePreviewWorkers();
        fasticc::EditRecipe admissionRecipe;
        fasticc::EditOperation admissionCrop;
        admissionCrop.kind = fasticc::EditOperationKind::Crop;
        admissionCrop.left = 0.1f; admissionCrop.top = 0.1f;
        admissionCrop.right = 0.9f; admissionCrop.bottom = 0.9f;
        admissionRecipe.Append(admissionCrop);
        editWorkspaceRuntime_.SetRecipeSourceImage(thumbnailImage);
        editWorkspaceRuntime_.ReplaceRecipe(admissionRecipe);
        auto heavyHolder = fasticc::AcquireCancellableLock(
            HeavyMutexForLane(fasticc::HeavyAdmissionLane::RecipePreview), []() { return false; });
        const auto admissionChecks = std::make_shared<std::atomic<unsigned>>(0u);
        QueueRecipePreviewUpgrade(thumbnailSource, imageLoad_.CurrentGeneration(), 256u, admissionChecks);
        const auto queuedPreviewGeneration = editWorkspaceRuntime_.CurrentRecipePreviewGeneration();
        const auto admissionDeadline = GetTickCount64() + 10000u;
        while (admissionChecks->load(std::memory_order_relaxed) < 2u && GetTickCount64() < admissionDeadline) Sleep(1u);
        check(admissionChecks->load(std::memory_order_relaxed) >= 2u,
            L"production preview observes failed heavy admission before cancellation");
        AdvanceRecipePreviewGeneration();
        const auto replacementPreviewLease = BeginOverlayLease(fasticc::OverlayLeaseKind::PreviewQuality,
            editWorkspaceRuntime_.CurrentRecipePreviewGeneration(), L"controlled replacement");
        const auto cancelStarted = GetTickCount64();
        std::thread previewJoin([this]() { editWorkspaceRuntime_.JoinRecipePreviewWorkers(); });
        const bool retiredWhileHeld = WaitForSingleObject(previewJoin.native_handle(), 10000u) == WAIT_OBJECT_0;
        if (!retiredWhileHeld) heavyHolder.unlock();
        previewJoin.join();
        const auto cancelElapsed = GetTickCount64() - cancelStarted;
        check(retiredWhileHeld && heavyHolder.owns_lock(),
            L"production recipe-preview cancellation joins while another heavy operation is held");
        if (heavyHolder.owns_lock()) heavyHolder.unlock();
        MSG previewMessage{};
        bool previewCancellationDelivered = false;
        while (PeekMessageW(&previewMessage, hwnd_, kMessageRecipePreviewReady, kMessageRecipePreviewReady, PM_REMOVE)) {
            if (previewMessage.lParam) {
                const auto* completion = reinterpret_cast<const RecipePreviewAsyncResult*>(previewMessage.lParam);
                previewCancellationDelivered = previewCancellationDelivered ||
                    (completion->generation == queuedPreviewGeneration &&
                     completion->result == HRESULT_FROM_WIN32(ERROR_CANCELLED));
            }
            DispatchMessageW(&previewMessage);
        }
        check(previewCancellationDelivered, L"actual cancelled preview completion reaches the normal window handler");
        check(CompleteOverlayLease(replacementPreviewLease) && currentImage_ == thumbnailImage &&
            editWorkspaceRuntime_.CurrentRecipePreviewGeneration() != queuedPreviewGeneration,
            L"cancelled production preview preserves replacement lease and cannot publish old pixels");
        editWorkspaceRuntime_.ResetWorkspace();
        editWorkspaceRuntime_.SetRecipeSourceImage(originalRecipeSource);
        editWorkspaceRuntime_.ReplaceRecipe(originalRecipe);
        fasticc::AppendDiagnosticLog(L"ASYNC_TERMINAL_TEST",
            L"HEAVY_WAIT_MEASURE cancel_join_ms=" + std::to_wstring(cancelElapsed) +
            L" holder_retained=" + std::to_wstring(retiredWhileHeld ? 1 : 0));

        // Exercise rejected publication after encoding, at the real commit
        // boundary. The hook only affects this controlled Viewer and its files.
        const auto saveSource = CurrentSourcePath();
        const auto saveImage = currentImage_;
        const auto sourceBefore = QueryFileIdentity(saveSource);
        std::wstring encodedStage;
        auto oldPreparedHook = std::move(controlledPreparedFileHook_);
        controlledPreparedFileHook_ = [&](const std::wstring& stage) { encodedStage = stage; };
        const auto denyCommit = [&]() {
            std::lock_guard<std::mutex> lock(fileCommitAdmissionMutex_);
            shuttingDown_.store(true, std::memory_order_release);
            return true;
        };
        const auto output = BuildSiblingTemporaryPath(saveSource, L".png");
        std::wstring saveError;
        const bool deniedCopy = saveImage && SaveImageToChosenPath(*saveImage, output,
            GUID_ContainerFormatPng, saveSource, &saveError, nullptr, nullptr, {},
            nullptr, -1, false, 0u, denyCommit);
        shuttingDown_.store(false, std::memory_order_release);
        check(!deniedCopy && !encodedStage.empty() &&
            GetFileAttributesW(encodedStage.c_str()) == INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW(output.c_str()) == INVALID_FILE_ATTRIBUTES,
            L"shutdown admission denial retires the encoded save-copy stage");
        fasticc::FileCommitTransaction::DeleteOwnedFile(encodedStage, QueryFileIdentity(encodedStage));
        encodedStage.clear();
        const bool deniedOverwrite = saveImage && SaveImageOverPath(*saveImage, saveSource,
            false, &saveError, nullptr, nullptr, {}, &sourceBefore, denyCommit);
        shuttingDown_.store(false, std::memory_order_release);
        check(!deniedOverwrite && !encodedStage.empty() &&
            GetFileAttributesW(encodedStage.c_str()) == INVALID_FILE_ATTRIBUTES &&
            SameFileIdentity(sourceBefore, QueryFileIdentity(saveSource)),
            L"shutdown admission denial retires overwrite stage and preserves source");
        fasticc::FileCommitTransaction::DeleteOwnedFile(encodedStage, QueryFileIdentity(encodedStage));
        std::wstring movedStage;
        FileIdentityRecord movedIdentity{};
        controlledPreparedFileHook_ = [&](const std::wstring& stage) {
            encodedStage = stage;
            movedIdentity = QueryFileIdentity(stage);
            movedStage = stage + L".creator";
            if (MoveFileW(stage.c_str(), movedStage.c_str())) {
                std::ofstream foreign(std::filesystem::path(stage), std::ios::binary);
                foreign << "foreign replacement";
            }
        };
        const bool deniedForeign = saveImage && SaveImageToChosenPath(*saveImage, output,
            GUID_ContainerFormatPng, saveSource, &saveError, nullptr, nullptr, {},
            nullptr, -1, false, 0u, denyCommit);
        shuttingDown_.store(false, std::memory_order_release);
        check(!deniedForeign && !movedStage.empty() &&
            GetFileAttributesW(movedStage.c_str()) != INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW(encodedStage.c_str()) != INVALID_FILE_ATTRIBUTES &&
            !SameFileIdentity(movedIdentity, QueryFileIdentity(encodedStage)),
            L"shutdown stage cleanup preserves an unrelated replacement object");
        fasticc::FileCommitTransaction::DeleteOwnedFile(movedStage, movedIdentity);
        fasticc::FileCommitTransaction::DeleteOwnedFile(encodedStage, QueryFileIdentity(encodedStage));
        controlledPreparedFileHook_ = std::move(oldPreparedHook);

        CancelPendingFullUpgrade();
        const auto browseImage = currentImage_;
        const auto totalBefore = controlledTotalPhysBytes_;
        const auto availableBefore = controlledAvailablePhysBytes_;
        if (browseImage) currentImage_ = fasticc::BuildPreviewProxy(*browseImage,
            std::max<UINT>(1u, std::max(browseImage->width, browseImage->height) / 2u));
        controlledTotalPhysBytes_ = 16ull * 1024ull * 1024ull * 1024ull;
        controlledAvailablePhysBytes_ = 128ull * 1024ull * 1024ull;
        RequestZoomDetailForTarget(1.0f);
        check(!zoomDetailUpgradeInFlight_ && imageLoad_.PendingUpgradeQueueCount() == 0u,
            L"native memory admission denial does not claim zoom work in flight");
        controlledAvailablePhysBytes_ = 8ull * 1024ull * 1024ull * 1024ull;
        RequestZoomDetailForTarget(1.0f);
        check(zoomDetailUpgradeInFlight_ &&
            zoomDetailUpgradeGeneration_ == imageLoad_.CurrentGeneration(),
            L"same image zoom detail retries after memory availability recovers");
        CancelPendingFullUpgrade();
        currentImage_ = browseImage;
        controlledTotalPhysBytes_ = totalBefore;
        controlledAvailablePhysBytes_ = availableBefore;

        struct MarkerPayload {
            explicit MarkerPayload(int value) : value(value) {}
            int value = 0;
        };
        using MarkerMailbox = fasticc::UiPayloadMailbox<MarkerPayload>;
        MarkerMailbox mailbox;
        auto failedPayload = std::make_unique<MarkerPayload>(17);
        const auto failed = mailbox.PublishRetained(
            std::move(failedPayload), [](MarkerMailbox::Id) { return false; });
        check(failed.id != 0 && !failed.posted && mailbox.PendingCount() == 1u,
            L"failed post retains payload for owner consumption");
        auto retained = mailbox.TakeOldest();
        check(retained && retained->value == 17 && mailbox.PendingCount() == 0u,
            L"next owner action consumes undelivered payload once");

        auto closePayload = std::make_unique<MarkerPayload>(23);
        const auto posted = mailbox.PublishRetained(
            std::move(closePayload), [](MarkerMailbox::Id) { return true; });
        check(posted.id != 0 && posted.posted && mailbox.PendingCount() == 1u,
            L"successful post retains ownership until dispatch");
        auto closed = mailbox.CloseAndTake();
        check(closed.size() == 1u && closed.begin()->second &&
                closed.begin()->second->value == 23 && mailbox.PendingCount() == 0u,
            L"close atomically stops and returns pending payloads");
        closed.clear();

        const auto createTempFile = []() -> std::wstring {
            wchar_t directory[MAX_PATH]{};
            const DWORD length = GetTempPathW(static_cast<DWORD>(std::size(directory)), directory);
            if (length == 0u || length >= std::size(directory)) return {};
            wchar_t file[MAX_PATH]{};
            if (GetTempFileNameW(directory, L"qwa", 0u, file) == 0u) return {};
            return file;
        };
        const std::wstring webpStaging = createTempFile();
        if (!webpStaging.empty()) {
            auto webpResult = std::make_unique<ExternalEditPrepareAsyncResult>();
            webpResult->outputPath = webpStaging;
            webpResult->outputIdentity = QueryFileIdentity(
                webpStaging, fasticc::FileIdentityQuerySite::WriteBoundary);
            webpResult->outputOwned = webpResult->outputIdentity.valid;
            using WebpMailbox = fasticc::UiPayloadMailbox<ExternalEditPrepareAsyncResult>;
            WebpMailbox webpMailbox;
            const auto publication = webpMailbox.PublishRetained(
                std::move(webpResult), [](WebpMailbox::Id) { return true; });
            auto pending = webpMailbox.CloseAndTake();
            if (publication.id != 0u && pending.size() == 1u && pending.begin()->second) {
                DeleteOwnedExternalEditOutput(*pending.begin()->second);
            }
            check(GetFileAttributesW(webpStaging.c_str()) == INVALID_FILE_ATTRIBUTES,
                L"WebP close drains and identity-checks owned staging file");
            DeleteFileW(webpStaging.c_str());
        } else {
            check(false, L"WebP close staging fixture allocation");
        }

        const std::wstring compressionStaging = createTempFile();
        if (!compressionStaging.empty()) {
            auto compressionResult = std::make_unique<CompressionAsyncResult>();
            compressionResult->temporaryPath = compressionStaging;
            using CompressionMailbox = fasticc::UiPayloadMailbox<CompressionAsyncResult>;
            CompressionMailbox compressionMailbox;
            const auto publication = compressionMailbox.PublishRetained(
                std::move(compressionResult), [](CompressionMailbox::Id) { return true; });
            auto pending = compressionMailbox.CloseAndTake();
            if (publication.id != 0u) {
                for (auto& entry : pending) {
                    if (entry.second && !entry.second->temporaryPath.empty()) {
                        DeleteFileW(entry.second->temporaryPath.c_str());
                    }
                }
            }
            check(GetFileAttributesW(compressionStaging.c_str()) == INVALID_FILE_ATTRIBUTES,
                L"compression close drains owned temporary file");
            DeleteFileW(compressionStaging.c_str());
        } else {
            check(false, L"compression close staging fixture allocation");
        }

        const std::uint64_t oldClipboardGeneration = clipboardGeneration_.load();
        const std::uint64_t clipboardGeneration = oldClipboardGeneration + 1001u;
        clipboardGeneration_.store(clipboardGeneration);
        clipboardCopyBusy_ = true;
        WndProc(kMessageClipboardTerminal, static_cast<WPARAM>(clipboardGeneration - 1u), 0);
        check(clipboardCopyBusy_, L"stale clipboard terminal cannot retire replacement request");
        WndProc(kMessageClipboardTerminal, static_cast<WPARAM>(clipboardGeneration), 0);
        check(!clipboardCopyBusy_, L"clipboard terminal retires exact request");
        clipboardGeneration_.store(oldClipboardGeneration);

        const std::uint64_t oldPasteGeneration = clipboardPasteGeneration_.load();
        const std::uint64_t pasteGeneration = oldPasteGeneration + 1001u;
        clipboardPasteGeneration_.store(pasteGeneration);
        clipboardPasteBusy_ = true;
        normalClipboardPendingSource_.reset();
        WndProc(kMessageClipboardPasteTerminal, static_cast<WPARAM>(pasteGeneration), 0);
        check(!clipboardPasteBusy_ && !normalClipboardPendingSource_,
            L"clipboard paste terminal retires request and source ownership");
        clipboardPasteGeneration_.store(oldPasteGeneration);

        const std::uint64_t oldCompressionGeneration = compressionGeneration_.load();
        const std::uint64_t compressionGeneration = oldCompressionGeneration + 1001u;
        compressionGeneration_.store(compressionGeneration);
        compression_.busy = true;
        WndProc(kMessageCompressionTerminal, static_cast<WPARAM>(compressionGeneration - 1u), 0);
        check(compression_.busy, L"stale compression terminal preserves replacement request");
        WndProc(kMessageCompressionTerminal, static_cast<WPARAM>(compressionGeneration), 0);
        check(!compression_.busy, L"compression terminal retires exact request");
        compressionGeneration_.store(oldCompressionGeneration);

        const std::uint64_t oldPrepareGeneration = externalEditPrepareGeneration_.load();
        const std::uint64_t prepareGeneration = oldPrepareGeneration + 1001u;
        externalEditPrepareGeneration_.store(prepareGeneration);
        externalEditPrepareBusy_ = true;
        WndProc(kMessageExternalEditPrepareTerminal,
            static_cast<WPARAM>(prepareGeneration), 0);
        check(!externalEditPrepareBusy_,
            L"WebP prepare terminal retires request owner");
        externalEditPrepareGeneration_.store(oldPrepareGeneration);

        const std::uint64_t oldWatchGeneration = externalEditWatchGeneration_.load();
        const std::uint64_t watchGeneration = oldWatchGeneration + 1001u;
        externalEditWatchGeneration_.store(watchGeneration);
        externalEditWatchProbeBusy_ = true;
        WndProc(kMessageExternalEditWatchTerminal, static_cast<WPARAM>(watchGeneration), 0);
        check(!externalEditWatchProbeBusy_, L"external edit return terminal retires exact probe");
        externalEditWatchGeneration_.store(oldWatchGeneration);

        const auto recipeOutput = createTempFile();
        const auto checkpoint = createTempFile();
        check(!recipeOutput.empty() && !checkpoint.empty(), L"recipe owning completion disk fixtures");
        const auto recipeAuthority = recipeSave_.BeginSubmission(recipeOutput, 901u);
        auto recipeResult = std::make_unique<RecipeSaveAsyncResult>();
        recipeResult->sourcePath = recipeOutput;
        recipeResult->outputPath = recipeOutput;
        recipeResult->backupPath = checkpoint;
        recipeResult->generation = recipeAuthority.generation;
        recipeResult->recipeRevision = 901u;
        recipeResult->diskSaveAttempted = true;
        recipeResult->diskSaved = true;
        recipeResult->committedIdentity = QueryFileIdentity(recipeOutput);
        recipeResult->completionUndelivered = true;
        recipeResult->notifyUser = false;
        recipeSave_.EnqueueLatest(std::move(recipeResult),
            [](const auto& a, const auto& b) { return SamePath(a, b); });
        auto completedRecipe = recipeSave_.WaitTakeNext();
        const auto recipePost = recipeSaveMailbox_.PublishRetained(std::move(completedRecipe),
            [](std::uintptr_t) { return false; });
        check(ArmCloseAfterPendingRecipeSaves(L"controlled undelivered close"),
            L"arm production close drain for undelivered result");
        DrainUndeliveredRecipeSaves(false);
        check(recipePost.id && !recipePost.posted && recipeSave_.PendingCount() == 0u &&
            !recipeSave_.HasQueuedSource(recipeOutput) && recipeSaveMailbox_.PendingCount() == 0u &&
            GetFileAttributesW(checkpoint.c_str()) != INVALID_FILE_ATTRIBUTES,
            L"production failed-post recipe retires count queue payload and preserves committed checkpoint");
        check(!recipeSave_.HasDrainPostAction() && !closeDrainOverlayLease_.Valid(),
            L"undelivered completion retires close drain overlay lease");

        const auto fallbackAuthority = recipeSave_.BeginSubmission(recipeOutput, 902u);
        auto fallback = std::make_unique<RecipeSaveAsyncResult>();
        fallback->sourcePath = recipeOutput;
        fallback->generation = fallbackAuthority.generation;
        fallback->recipeRevision = 902u;
        recipeSave_.EnqueueLatest(std::move(fallback),
            [](const auto& a, const auto& b) { return SamePath(a, b); });
        auto rendering = recipeSave_.WaitTakeNext();
        check(ArmCloseAfterPendingRecipeSaves(L"controlled fallback close"),
            L"arm production close drain before fallback");
        const auto closeAuthority = closeDrainOverlayLease_.requestId;
        recipeSave_.AccountCompletion(recipeOutput, fallbackAuthority.generation, 902u,
            fasticc::RecipeSaveTerminalKind::Undelivered);
        recipeFallbackTerminalPending_.store(true);
        DrainUndeliveredRecipeSaves(false);
        check(!recipeSave_.HasDrainPostAction() && !closeDrainOverlayLease_.Valid() &&
            !postCommitActionAuthority_.Matches(closeAuthority) &&
            recipeSave_.PendingCount() == 0u, L"production fallback retires last close drain without closing window");
        const auto newerCloseAuthority = postCommitActionAuthority_.Begin();
        closeDrainOverlayLease_ = BeginOverlayLease(
            fasticc::OverlayLeaseKind::CloseDrain, newerCloseAuthority, L"controlled newer close");
        RetirePostCommitActionAuthority(closeAuthority);
        check(closeDrainOverlayLease_.Valid() && closeDrainOverlayLease_.requestId == newerCloseAuthority &&
            postCommitActionAuthority_.Matches(newerCloseAuthority),
            L"old terminal cannot retire newer close overlay");
        CancelPendingPostCommitActions();
        check(!closeDrainOverlayLease_.Valid(), L"cancel pending close retires its overlay lease");

        const auto aggregateAuthority = recipeSave_.BeginSubmission(recipeOutput, 904u);
        auto aggregateResult = std::make_unique<RecipeSaveAsyncResult>();
        aggregateResult->sourcePath = aggregateResult->outputPath = recipeOutput;
        aggregateResult->generation = aggregateAuthority.generation;
        aggregateResult->recipeRevision = 904u;
        aggregateResult->diskSaveAttempted = aggregateResult->diskSaved = true;
        aggregateResult->committedIdentity = QueryFileIdentity(recipeOutput);
        aggregateResult->completionUndelivered = true;
        aggregateResult->notifyUser = false;
        recipeSave_.EnqueueLatest(std::move(aggregateResult),
            [](const auto& a, const auto& b) { return SamePath(a, b); });
        auto aggregateCompletion = recipeSave_.WaitTakeNext();
        recipeSaveMailbox_.PublishRetained(std::move(aggregateCompletion),
            [](std::uintptr_t) { return false; });
        UpdateAggregateRecipeSaveOverlay(recipeSave_.PendingCount());
        DrainUndeliveredRecipeSaves(false);
        check(recipeSave_.PendingCount() == 0u && !aggregateRecipeSaveLease_.Valid(),
            L"reentrant terminal during overlay creation cannot resurrect aggregate save lease");

        const auto retiringAuthority = recipeSave_.BeginSubmission(recipeOutput, 905u);
        auto retiringResult = std::make_unique<RecipeSaveAsyncResult>();
        retiringResult->sourcePath = retiringResult->outputPath = recipeOutput;
        retiringResult->generation = retiringAuthority.generation;
        retiringResult->recipeRevision = 905u;
        retiringResult->diskSaveAttempted = retiringResult->diskSaved = true;
        retiringResult->committedIdentity = QueryFileIdentity(recipeOutput);
        retiringResult->notifyUser = false;
        recipeSave_.EnqueueLatest(std::move(retiringResult),
            [](const auto& a, const auto& b) { return SamePath(a, b); });
        auto retiringCompletion = recipeSave_.WaitTakeNext();
        check(ArmCloseAfterPendingRecipeSaves(L"controlled retiring close"),
            L"arm close before completed result enters mailbox");
        const auto retiringCloseAuthority = closeDrainOverlayLease_.requestId;
        recipeSaveMailbox_.PublishRetained(std::move(retiringCompletion),
            [](std::uintptr_t) { return true; });
        RetirePostCommitActionAuthority(retiringCloseAuthority);
        DrainUndeliveredRecipeSaves(false);
        MSG closeMessage{};
        const bool closePosted = PeekMessageW(&closeMessage, hwnd_, WM_CLOSE, WM_CLOSE, PM_REMOVE) != FALSE;
        check(!closePosted && recipeSave_.PendingCount() == 0u &&
            !recipeSave_.HasDrainPostAction() && !closeDrainOverlayLease_.Valid(),
            L"retiring close authority precedes reentrant presentation completion");

        const auto protectedIdentity = QueryFileIdentity(recipeOutput);
        const auto replacement = createTempFile();
        check(MoveFileExW(replacement.c_str(), recipeOutput.c_str(), MOVEFILE_REPLACE_EXISTING),
            L"third-party replacement fixture");
        ExternalEditPrepareAsyncResult ownedWebp{};
        ownedWebp.outputOwned = true;
        ownedWebp.outputPath = recipeOutput;
        ownedWebp.outputIdentity = protectedIdentity;
        DeleteOwnedExternalEditOutput(ownedWebp);
        check(GetFileAttributesW(recipeOutput.c_str()) != INVALID_FILE_ATTRIBUTES,
            L"identity-bound WebP cleanup preserves third-party replacement");
        fasticc::EditCommitPostAction deleteAction{};
        deleteAction.kind = fasticc::EditCommitPostActionKind::DeleteSource;
        const auto deleteAuthority = postCommitActionAuthority_.Begin();
        controlledInputCapture_ = true;
        controlledInputActions_.clear();
        ExecutePostCommitActionIfCurrent(deleteAction, deleteAuthority,
            {recipeOutput, protectedIdentity, 903u, 903u}, 903u, 903u, recipeOutput, {});
        check(controlledInputActions_.empty() && !postCommitActionAuthority_.Matches(deleteAuthority) &&
            GetFileAttributesW(recipeOutput.c_str()) != INVALID_FILE_ATTRIBUTES,
            L"save continuation refuses deletion of third-party replacement");
        controlledInputCapture_ = false;
        DeleteFileW(recipeOutput.c_str());
        DeleteFileW(checkpoint.c_str());

        const auto pendingCompressionPath = createTempFile();
        const auto pendingWebpPath = createTempFile();
        auto pendingCompression = std::make_unique<CompressionAsyncResult>();
        pendingCompression->temporaryPath = pendingCompressionPath;
        pendingCompression->stagedIdentity = QueryFileIdentity(pendingCompressionPath);
        check(pendingCompression->stagedIdentity.valid,
            L"posted compression fixture carries its completed stage identity");
        compressionMailbox_.PublishRetained(std::move(pendingCompression), [](std::uintptr_t) { return true; });
        auto pendingWebp = std::make_unique<ExternalEditPrepareAsyncResult>();
        pendingWebp->outputPath = pendingWebpPath;
        pendingWebp->outputIdentity = QueryFileIdentity(pendingWebpPath);
        pendingWebp->outputOwned = true;
        externalEditPrepareMailbox_.PublishRetained(std::move(pendingWebp), [](std::uintptr_t) { return true; });
        clipboardCopyBusy_ = clipboardPasteBusy_ = compression_.busy =
            externalEditPrepareBusy_ = externalEditWatchProbeBusy_ = true;
        CloseN09AsyncMailboxes();
        check(!clipboardCopyBusy_ && !clipboardPasteBusy_ && !compression_.busy &&
            !externalEditPrepareBusy_ && !externalEditWatchProbeBusy_ &&
            compressionMailbox_.PendingCount() == 0u && externalEditPrepareMailbox_.PendingCount() == 0u &&
            GetFileAttributesW(pendingCompressionPath.c_str()) == INVALID_FILE_ATTRIBUTES &&
            GetFileAttributesW(pendingWebpPath.c_str()) == INVALID_FILE_ATTRIBUTES,
            L"production close drains posted results staging and all matching busy states");

        fasticc::AppendDiagnosticLog(
            L"ASYNC_TERMINAL_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

    int RunControlledDeleteRecoveryTests() {
        if (!ControlledGuiValidationMode()) return -1;

        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(
                L"DELETE_RECOVERY_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        wchar_t rootText[32768]{};
        const DWORD rootLength = GetEnvironmentVariableW(
            L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
            static_cast<DWORD>(std::size(rootText)));
        std::error_code pathError;
        const std::filesystem::path configuredRoot(rootText);
        const std::filesystem::path root =
            std::filesystem::absolute(configuredRoot, pathError).lexically_normal();
        const std::filesystem::path fixture = root /
            (L"delete_recovery_case35_" + std::to_wstring(GetTickCount64()));
        struct FixtureGuard {
            std::filesystem::path path;
            ~FixtureGuard() {
                if (path.empty()) return;
                std::error_code error;
                std::filesystem::remove_all(path, error);
            }
        } fixtureGuard{};
        check(rootLength != 0u && !configuredRoot.empty() && !pathError &&
            fixture.parent_path() == root, L"controlled fixture root is project-local");
        if (failures != 0) return failures;
        const bool created = std::filesystem::create_directory(fixture, pathError);
        check(created && !pathError, L"delete recovery fixture directory is exclusively owned");
        if (failures != 0) return failures;
        fixtureGuard.path = fixture;

        const auto writeText = [](const std::filesystem::path& path, const char* text) {
            HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ,
                nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return false;
            const DWORD bytes = static_cast<DWORD>(std::strlen(text));
            DWORD written = 0u;
            const bool ok = WriteFile(file, text, bytes, &written, nullptr) != FALSE &&
                written == bytes;
            if (ok) (void)FlushFileBuffers(file);
            CloseHandle(file);
            return ok;
        };
        const auto readText = [](const std::filesystem::path& path) {
            std::string text;
            HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return text;
            LARGE_INTEGER size{};
            if (!GetFileSizeEx(file, &size) || size.QuadPart < 0 || size.QuadPart > 1024 * 1024) {
                CloseHandle(file);
                return text;
            }
            text.resize(static_cast<std::size_t>(size.QuadPart));
            DWORD read = 0u;
            const bool ok = text.empty() ||
                (ReadFile(file, text.data(), static_cast<DWORD>(text.size()), &read, nullptr) != FALSE &&
                    read == text.size());
            CloseHandle(file);
            if (!ok) text.clear();
            return text;
        };
        const auto exists = [](const std::filesystem::path& path) {
            return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
        };

        const auto undoRoot = fixture / L"Undo";
        const auto makeCheckpoint = [&](const std::filesystem::path& source,
                                        const char* bytes,
                                        fasticc::FileCommitBackupResult& checkpoint) {
            if (!writeText(source, bytes)) return false;
            const auto sourceIdentity = QueryFileIdentity(source.wstring());
            checkpoint = fasticc::FileCommitTransaction::CreateUndoCheckpoint(
                source.wstring(), undoRoot.wstring(), &sourceIdentity);
            return checkpoint.Succeeded() && DeleteFileW(source.c_str()) != FALSE;
        };

        // Prepare the real production Undo record for two members. The first
        // checkpoint is durable, while the second member's unsupported ADS
        // fails at the transaction source-streams stage. No source is
        // recycled here; the already-prepared checkpoint remains recoverable
        // with its normal recovery note.
        const auto prepareFirst = fixture / L"prepare-first.jpg";
        const auto prepareSecond = fixture / L"prepare-second.jpg";
        check(writeText(prepareFirst, "prepare-first-original") &&
                writeText(prepareSecond, "prepare-second-original") &&
                writeText(prepareSecond.wstring() + L":unknown", "opaque-ads"),
            L"two-member preparation fixtures are created");
        DeletedAssetUndoRecord prepareRecord{};
        std::wstring prepareFailure;
        const bool prepared = PrepareDeletedAssetUndoRecord(
            {prepareFirst.wstring(), prepareSecond.wstring()}, prepareFirst.wstring(), false,
            prepareRecord, nullptr, nullptr, {}, nullptr, &prepareFailure);
        check(!prepared && prepareFailure.find(L"成员 2") != std::wstring::npos &&
                prepareFailure.find(L"stage=source-streams") != std::wstring::npos &&
                prepareFailure.find(L"Windows=13") != std::wstring::npos,
            L"second member preparation reports its source-streams failure and error code");
        check(exists(prepareFirst) && readText(prepareFirst) == "prepare-first-original" &&
                exists(prepareSecond) && readText(prepareSecond) == "prepare-second-original" &&
                readText(prepareSecond.wstring() + L":unknown") == "opaque-ads",
            L"failed preparation leaves both source members and ADS untouched");
        const auto retainedPrepareRecords =
            fasticc::FileCommitTransaction::DiscoverRecovery(fixture.wstring());
        const auto retainedPrepare = std::find_if(
            retainedPrepareRecords.begin(), retainedPrepareRecords.end(),
            [&](const fasticc::FileCommitRecoveryRecord& record) {
                return record.originalPath == prepareFirst.wstring() &&
                    record.hasMapping && !record.recoveryPath.empty();
            });
        check(retainedPrepare != retainedPrepareRecords.end() &&
                exists(retainedPrepare->recoveryPath) && exists(retainedPrepare->mappingPath) &&
                exists(retainedPrepare->recoveryPath + L".recovery.txt"),
            L"first member checkpoint remains discoverable with its recovery note");

        DeletePhotoAsyncResult warnedRecycle{};
        fasticc::FileCommitRecycleResult committedWithWarning{};
        committedWithWarning.recycled = true;
        committedWithWarning.error = L"completed recycle retained journal: " +
            (fixture / L"retained.journal").wstring();
        const auto warnedPath = (fixture / L"recycled-member.jpg").wstring();
        check(!RecordSuccessfulRecycle(warnedRecycle, warnedPath, committedWithWarning) &&
                warnedRecycle.paths == std::vector<std::wstring>{warnedPath} &&
                warnedRecycle.undoRecord.containsUncertain &&
                warnedRecycle.undoRecord.recoveryRequired &&
                warnedRecycle.error == committedWithWarning.error,
            L"completed recycle with durable-finalization warning retains effects and diagnostics");

        const auto occupied = fixture / L"occupied foreign 图片.jpg";
        fasticc::FileCommitBackupResult occupiedCheckpoint{};
        check(makeCheckpoint(occupied, "original-occupied", occupiedCheckpoint),
            L"occupied member checkpoint is durable before the destination is claimed");
        check(writeText(occupied, "foreign"), L"foreign occupied destination is created");
        const auto restorable = fixture / L"restored 可恢复图片.jpg";
        fasticc::FileCommitBackupResult restorableCheckpoint{};
        check(makeCheckpoint(restorable, "original-restorable", restorableCheckpoint),
            L"restorable member checkpoint is durable");
        DeletedAssetUndoAsyncResult mixed{};
        mixed.record.displayPath = restorable.wstring();
        mixed.record.recoveryRequired = true;
        mixed.record.files.emplace_back(occupied.wstring(), occupiedCheckpoint.backupPath);
        mixed.record.files.emplace_back(restorable.wstring(), restorableCheckpoint.backupPath);
        mixed.record.backupIdentities.emplace_back(
            occupiedCheckpoint.backupPath, occupiedCheckpoint.checkpointIdentity);
        mixed.record.backupIdentities.emplace_back(
            restorableCheckpoint.backupPath, restorableCheckpoint.checkpointIdentity);
        RestoreDeletedAssetUndoMembers(mixed, []() { return false; });
        check(!mixed.success && mixed.error == ERROR_ALREADY_EXISTS &&
                mixed.record.restoredIdentities.size() == 1u,
            L"occupied member fails while the independent member continues restoring");
        check(exists(occupied) && readText(occupied) == "foreign",
            L"foreign occupied destination is never overwritten");
        check(exists(occupiedCheckpoint.backupPath) && exists(restorable) &&
                readText(restorable) == "original-restorable",
            L"valid member is published with its original bytes");

        const auto occupiedNote = occupiedCheckpoint.backupPath + L".recovery.txt";
        const auto restorableNote = restorableCheckpoint.backupPath + L".recovery.txt";
        DeleteDeletedAssetUndoRecord(mixed.record);
        check(exists(occupiedCheckpoint.backupPath) && exists(occupiedNote) &&
                exists(restorableCheckpoint.backupPath) && exists(restorableNote),
            L"partial member restore retains both checkpoints through recovery notes");

        const auto cancelledPath = fixture / L"cancelled published 文件.jpg";
        const auto cancelledPending = fixture / L"cancelled pending 文件.jpg";
        fasticc::FileCommitBackupResult cancelledCheckpoint{};
        fasticc::FileCommitBackupResult cancelledPendingCheckpoint{};
        check(makeCheckpoint(cancelledPath, "cancelled-original", cancelledCheckpoint) &&
                makeCheckpoint(cancelledPending, "pending-original", cancelledPendingCheckpoint),
            L"cancel-after-publish checkpoint fixtures are created");
        DeletedAssetUndoAsyncResult cancelled{};
        cancelled.record.displayPath = cancelledPath.wstring();
        cancelled.record.recoveryRequired = true;
        cancelled.record.files.emplace_back(cancelledPath.wstring(), cancelledCheckpoint.backupPath);
        cancelled.record.files.emplace_back(
            cancelledPending.wstring(), cancelledPendingCheckpoint.backupPath);
        cancelled.record.backupIdentities.emplace_back(
            cancelledCheckpoint.backupPath, cancelledCheckpoint.checkpointIdentity);
        cancelled.record.backupIdentities.emplace_back(
            cancelledPendingCheckpoint.backupPath, cancelledPendingCheckpoint.checkpointIdentity);
        const auto cancelAfterPublish = [&]() {
            return !cancelled.record.restoredIdentities.empty();
        };
        RestoreDeletedAssetUndoMembers(cancelled, cancelAfterPublish);
        check(!cancelled.success && cancelled.error == ERROR_CANCELLED &&
                cancelled.record.restoredIdentities.size() == 1u,
            L"cancellation stops after a published member while retaining pending members");
        DeleteDeletedAssetUndoRecord(cancelled.record);
        check(exists(cancelledPath) && readText(cancelledPath) == "cancelled-original",
            L"cancel after publication leaves the final restored file in place");
        check(exists(cancelledCheckpoint.backupPath) &&
                exists(cancelledCheckpoint.backupPath + L".recovery.txt") &&
                exists(cancelledPendingCheckpoint.backupPath) &&
                exists(cancelledPendingCheckpoint.backupPath + L".recovery.txt"),
            L"cancel after publication preserves every backup through recovery notes");

        DeleteFileW(restorableNote.c_str());
        DeletedAssetUndoRecord normalRecord{};
        normalRecord.files.emplace_back(restorable.wstring(),
            restorableCheckpoint.backupPath);
        normalRecord.backupIdentities.emplace_back(
            restorableCheckpoint.backupPath, restorableCheckpoint.checkpointIdentity);
        normalRecord.restoredIdentities.emplace_back(
            restorable.wstring(), QueryFileIdentity(restorable.wstring(), false));
        DeleteDeletedAssetUndoRecord(normalRecord);
        check(!exists(restorableCheckpoint.backupPath),
            L"verified ordinary restore discharges its identity-bound checkpoint");

        ClearDeletedAssetUndoHistory();
        fasticc::FileCommitBackupResult historyCheckpoint{};
        const auto historyTarget = fixture / L"normal history target.jpg";
        check(makeCheckpoint(historyTarget, "normal-history", historyCheckpoint),
            L"ordinary history backup fixture is created");
        const auto historyRestore = fasticc::FileCommitTransaction::RestoreCheckpointNew(
            historyCheckpoint.backupPath, historyTarget.wstring(), historyCheckpoint.checkpointIdentity);
        DeletedAssetUndoRecord historyRecord{};
        historyRecord.files.emplace_back(historyTarget.wstring(), historyCheckpoint.backupPath);
        historyRecord.backupIdentities.emplace_back(
            historyCheckpoint.backupPath, historyCheckpoint.checkpointIdentity);
        historyRecord.restoredIdentities.emplace_back(historyTarget.wstring(), historyRestore.committedIdentity);
        PushDeletedAssetUndoRecord(std::move(historyRecord));
        check(!deletedAssetUndoStack_.empty() && !deletedAssetUndoStack_.back().recoveryRequired,
            L"ordinary history record clears in-flight retention on delivery");
        if (!deletedAssetUndoStack_.empty()) {
            DeleteDeletedAssetUndoRecord(deletedAssetUndoStack_.back());
            check(!exists(historyCheckpoint.backupPath), L"ordinary history eviction cleans its backup");
            deletedAssetUndoStack_.pop_back();
        }

        const auto uncertainBackup = fixture / L"uncertain history backup.bak";
        DeletedAssetUndoRecord uncertainRecord{};
        uncertainRecord.containsUncertain = true;
        uncertainRecord.files.emplace_back((fixture / L"uncertain history target.jpg").wstring(),
            uncertainBackup.wstring());
        check(writeText(uncertainBackup, "uncertain-history"),
            L"uncertain history backup fixture is created");
        PushDeletedAssetUndoRecord(std::move(uncertainRecord));
        check(!deletedAssetUndoStack_.empty() && deletedAssetUndoStack_.back().recoveryRequired,
            L"uncertain history record retains recovery ownership");
        if (!deletedAssetUndoStack_.empty()) {
            DeleteDeletedAssetUndoRecord(deletedAssetUndoStack_.back());
            check(exists(uncertainBackup) && exists(uncertainBackup.wstring() + L".recovery.txt"),
                L"uncertain history eviction keeps backup and recovery note");
            deletedAssetUndoStack_.pop_back();
        }
        ClearDeletedAssetUndoHistory();

        // Exercise the same creator -> transaction -> accepted history -> close
        // path used by ordinary in-place saves, including evicted UI history.
        const auto closeRoot = fixture / L"accepted-close";
        std::filesystem::create_directory(closeRoot, pathError);
        const auto closeSource = closeRoot / L"source.bin";
        const auto closeStage = closeRoot / L"stage.bin";
        check(writeText(closeSource, "before-close"), L"close source fixture created");
        std::vector<std::wstring> closeBackups;
        std::wstring recoveryOnlyBackup;
        FileIdentityRecord finalIdentity{};
        for (unsigned step = 0u; step < 2u; ++step) {
            const auto before = QueryFileIdentity(closeSource.wstring());
            const auto backup = CreateUndoBackup(closeSource.wstring(), nullptr, &before);
            if (step == 0u)
                recoveryOnlyBackup = CreateUndoBackup(closeSource.wstring(), nullptr, &before);
            closeBackups.push_back(backup);
            check(!backup.empty() && writeText(closeStage, step == 0u ? "first-close" : "final-close"),
                L"ordinary close checkpoint and stage created");
            const auto stageIdentity = QueryFileIdentity(closeStage.wstring());
            const bool published = ReplaceOriginalFile(closeSource.wstring(), closeStage.wstring(),
                false, nullptr, &before, &finalIdentity, &stageIdentity);
            check(published, L"ordinary close uses the production in-place transaction");
            if (published) InstallDiskCommitUndoBoundary(currentImage_, backup,
                closeSource.wstring(), {}, false, false, &finalIdentity);
        }
        ClearEditHistory();
        check(!closeBackups.empty() && exists(closeBackups.front()),
            L"history eviction keeps checkpoint until normal close");
        RetireAcceptedUndoCheckpointsOnClose();
        check(std::all_of(closeBackups.begin(), closeBackups.end(), [&](const auto& backup) {
                return !backup.empty() && !exists(backup) && !exists(backup + L".map");
            }) && readText(closeSource) == "final-close",
            L"normal close retires the accepted commit chain and preserves final output");
        check(!recoveryOnlyBackup.empty() && exists(recoveryOnlyBackup) &&
                exists(recoveryOnlyBackup + L".map"),
            L"matching source version cannot adopt an independent recovery checkpoint");
        // Explicit fixture teardown, not normal-close recovery policy.
        DeleteUndoBackupFile(recoveryOnlyBackup);
        check(!exists(closeRoot / L".qiewer_undo"),
            L"last owned checkpoint cleanup removes the empty undo directory");

        const auto retainedBefore = QueryFileIdentity(closeSource.wstring());
        const auto retainedBackup = CreateUndoBackup(closeSource.wstring(), nullptr, &retainedBefore);
        check(!retainedBackup.empty() && writeText(closeStage, "undelivered-close"),
            L"undelivered close fixture created");
        const auto retainedStage = QueryFileIdentity(closeStage.wstring());
        FileIdentityRecord undeliveredIdentity{};
        check(ReplaceOriginalFile(closeSource.wstring(), closeStage.wstring(), false,
                nullptr, &retainedBefore, &undeliveredIdentity, &retainedStage),
            L"undelivered close result has a physical publication");
        RetireAcceptedUndoCheckpointsOnClose();
        check(exists(retainedBackup) && exists(retainedBackup + L".map"),
            L"physical publication alone cannot authorize close cleanup");
        InstallDiskCommitUndoBoundary(currentImage_, retainedBackup,
            closeSource.wstring(), {}, false, false, &undeliveredIdentity, false);
        RetireAcceptedUndoCheckpointsOnClose();
        check(exists(retainedBackup), L"preserved stale history does not become accepted for close");
        AcceptUndoPublicationForClose(retainedBackup, closeSource.wstring(), undeliveredIdentity);
        check(writeText(closeSource, "external-close-change"), L"external close change created");
        RetireAcceptedUndoCheckpointsOnClose();
        check(exists(retainedBackup) && readText(closeSource) == "external-close-change",
            L"normal close retains recovery when final output changed externally");
        ClearEditHistory();

        // C2: DeletePhotoAsset & UndoLastDeletedAsset dual-track exception and
        // mailbox-admission-failure recovery boundaries.
        {
            struct C2Guard {
                ViewerApp* app;
                bool savedConfirmDelete = false;
                ControlledNativeRecycleHook savedRecycleHook;
                fasticc::FileCommitTransaction::ControlledRestoreInvokeHook savedRestoreHook;
                ~C2Guard() {
                    app->controlledThrowDeletePhotoPreflight_.store(false, std::memory_order_release);
                    app->controlledFailDeletePhotoAdmission_.store(false, std::memory_order_release);
                    app->controlledThrowDeletedAssetUndoBeforeRestore_.store(false, std::memory_order_release);
                    app->controlledFailDeletedAssetUndoAdmission_.store(false, std::memory_order_release);
                    app->settings_.confirmDelete = savedConfirmDelete;
                    app->controlledNativeRecycleHook_ = std::move(savedRecycleHook);
                    app->controlledNativeRestoreHook_ = std::move(savedRestoreHook);
                    app->ClearDeletedAssetUndoHistory();
                }
            } c2Guard{this, settings_.confirmDelete, std::move(controlledNativeRecycleHook_),
                      std::move(controlledNativeRestoreHook_)};

            const auto c2Root = fixture / L"c2-delete-undo";
            std::filesystem::create_directory(c2Root, pathError);
            const std::wstring preflightTarget = CurrentSourcePath();
            const auto preflightIdBefore = QueryFileIdentity(preflightTarget, false);
            check(!preflightTarget.empty() && preflightIdBefore.valid,
                L"C2 preflight fixture targets the real loaded photo");

            // C2-1a: DeletePhotoAsset preflightOnly worker exception settles cleanly and leaves source intact.
            settings_.confirmDelete = true;
            controlledThrowDeletePhotoPreflight_.store(true, std::memory_order_release);
            const bool startedPreflightThrow = DeletePhotoAsset(preflightTarget, true);
            const bool settledPreflightThrow = startedPreflightThrow &&
                WaitForControlledOwnerCompletion([&]() {
                    return !deletePhotoBusy_ &&
                        deletePhotoTerminalFailure_.load(std::memory_order_acquire) == 0u &&
                        !ownerCompletionTimerArmed_;
                });
            controlledThrowDeletePhotoPreflight_.store(false, std::memory_order_release);
            check(settledPreflightThrow &&
                SameFileIdentity(preflightIdBefore, QueryFileIdentity(preflightTarget, false)) &&
                CurrentOperationGate().CanDelete().allowed &&
                CurrentOperationGate().CanStartAutoImageExport().allowed,
                L"C2 preflight exception retires delete busy/lease/gate and leaves source intact");

            // C2-1b: DeletePhotoAsset preflightOnly admission failure (id == 0u) settles cleanly.
            controlledFailDeletePhotoAdmission_.store(true, std::memory_order_release);
            const bool startedPreflightAdmissionFail = DeletePhotoAsset(preflightTarget, true);
            const bool settledPreflightAdmissionFail = startedPreflightAdmissionFail &&
                WaitForControlledOwnerCompletion([&]() {
                    return !deletePhotoBusy_ &&
                        deletePhotoTerminalFailure_.load(std::memory_order_acquire) == 0u &&
                        !ownerCompletionTimerArmed_;
                });
            controlledFailDeletePhotoAdmission_.store(false, std::memory_order_release);
            check(settledPreflightAdmissionFail &&
                SameFileIdentity(preflightIdBefore, QueryFileIdentity(preflightTarget, false)) &&
                CurrentOperationGate().CanDelete().allowed &&
                CurrentOperationGate().CanStartAutoImageExport().allowed,
                L"C2 preflight admission failure retires delete busy/lease/gate and leaves source intact");

            // C2-2: DeletePhotoAsset NativeRecycle recycles member #1 then fails admission (id == 0u).
            controlledFailDeletePhotoAdmission_.store(true, std::memory_order_release);
            const auto recycleTarget = c2Root / L"native_recycle.jpg";
            const auto recycleBinCopy = c2Root / L"native_recycle.recycled";
            check(writeText(recycleTarget, "native-recycle-bytes"), L"C2 native recycle fixture created");
            const auto recycleId = QueryFileIdentity(recycleTarget.wstring(), false);
            std::vector<std::pair<std::wstring, FileIdentityRecord>> recycleMembers{{recycleTarget.wstring(), recycleId}};

            controlledNativeRecycleHook_ = [&](const std::wstring& path,
                                               const FileIdentityRecord* expected,
                                               const std::function<bool()>&) {
                fasticc::FileCommitRecycleResult out{};
                const auto cur = QueryFileIdentity(path, false);
                if (!expected || !SameFileIdentity(*expected, cur)) {
                    out.error = L"identity mismatch";
                    return out;
                }
                if (MoveFileExW(path.c_str(), recycleBinCopy.c_str(), MOVEFILE_REPLACE_EXISTING) != FALSE) {
                    out.recycled = true;
                    out.nativePostDeleteCalled = true;
                    out.nativeNewlyCreated = true;
                    out.nativePostDeleteHr = 0ul;
                    out.nativePerformOperationsHr = 0ul;
                    out.nativeRecycleFilePath = recycleBinCopy.wstring();
                    out.nativeRecycleFileIdentity = QueryFileIdentity(recycleBinCopy.wstring(), false);
                    out.nativeRecycleItemDisplayName = std::filesystem::path(path).filename().wstring();
                } else {
                    out.error = L"simulated recycle move failed";
                }
                return out;
            };
            settings_.confirmDelete = false;
            ClearDeletedAssetUndoHistory();
            const bool startedNativeAdmissionFail = DeletePhotoAsset(
                recycleTarget.wstring(), false, -1, CompareRole::Original, false,
                &recycleId, &recycleMembers, nullptr, false, true);
            const bool settledNativeAdmissionFail = startedNativeAdmissionFail &&
                WaitForControlledOwnerCompletion([&]() {
                    return !deletePhotoBusy_ &&
                        deletePhotoTerminalFailure_.load(std::memory_order_acquire) == 0u &&
                        !ownerCompletionTimerArmed_;
                });
            controlledFailDeletePhotoAdmission_.store(false, std::memory_order_release);
            check(settledNativeAdmissionFail && !exists(recycleTarget) && exists(recycleBinCopy) &&
                CurrentOperationGate().CanDelete().allowed &&
                CurrentOperationGate().CanStartAutoImageExport().allowed &&
                !deletedAssetUndoStack_.empty() &&
                deletedAssetUndoStack_.back().source == DeletedAssetUndoSource::NativeRecycle &&
                deletedAssetUndoStack_.back().HasRestorableMembers(),
                L"C2 NativeRecycle post-recycle admission failure preserves undo record and clears gate");

            // C2-3a: UndoLastDeletedAsset throws BEFORE restore -> NativeRecycle record NOT lost!
            controlledThrowDeletedAssetUndoBeforeRestore_.store(true, std::memory_order_release);
            const bool startedUndoPreThrow = UndoLastDeletedAsset();
            const bool settledUndoPreThrow = startedUndoPreThrow &&
                WaitForControlledOwnerCompletion([&]() {
                    return !deletedAssetUndoBusy_ &&
                        deletedAssetUndoTerminalFailure_.load(std::memory_order_acquire) == 0u &&
                        !ownerCompletionTimerArmed_;
                });
            controlledThrowDeletedAssetUndoBeforeRestore_.store(false, std::memory_order_release);
            check(settledUndoPreThrow && !exists(recycleTarget) && exists(recycleBinCopy) &&
                !deletedAssetUndoStack_.empty() &&
                deletedAssetUndoStack_.back().source == DeletedAssetUndoSource::NativeRecycle &&
                deletedAssetUndoStack_.back().HasRestorableMembers() &&
                CurrentOperationGate().CanStartAutoImageExport().allowed,
                L"C2 Undo pre-restore exception preserves NativeRecycle record on undo stack");

            // C2-3b: UndoLastDeletedAsset fails restore + admission (id == 0u) -> record STILL preserved!
            bool allowControlledRestore = false;
            controlledNativeRestoreHook_ = [&](const fasticc::FileCommitNativeRecycleItem& item,
                                               const std::function<bool()>&) -> unsigned long {
                if (!allowControlledRestore) {
                    return ERROR_SHARING_VIOLATION;
                }
                if (MoveFileW(item.recycleFilePath.c_str(), item.originalPath.c_str()) != FALSE) {
                    return ERROR_SUCCESS;
                }
                return GetLastError();
            };
            controlledFailDeletedAssetUndoAdmission_.store(true, std::memory_order_release);
            const bool startedUndoAdmissionFail = UndoLastDeletedAsset();
            const bool settledUndoAdmissionFail = startedUndoAdmissionFail &&
                WaitForControlledOwnerCompletion([&]() {
                    return !deletedAssetUndoBusy_ &&
                        deletedAssetUndoTerminalFailure_.load(std::memory_order_acquire) == 0u &&
                        !ownerCompletionTimerArmed_;
                });
            controlledFailDeletedAssetUndoAdmission_.store(false, std::memory_order_release);
            check(settledUndoAdmissionFail && !exists(recycleTarget) && exists(recycleBinCopy) &&
                !deletedAssetUndoStack_.empty() &&
                deletedAssetUndoStack_.back().source == DeletedAssetUndoSource::NativeRecycle &&
                deletedAssetUndoStack_.back().HasRestorableMembers(),
                L"C2 Undo admission failure preserves remaining NativeRecycle record on undo stack");

            // C2-3c: Subsequent Ctrl+Z retry actually restores the file from the preserved record!
            allowControlledRestore = true;
            const bool startedUndoRetry = UndoLastDeletedAsset();
            const bool settledUndoRetry = startedUndoRetry &&
                WaitForControlledOwnerCompletion([&]() {
                    return !deletedAssetUndoBusy_ &&
                        deletedAssetUndoMailbox_.PendingCount() == 0u &&
                        !ownerCompletionTimerArmed_;
                });
            check(settledUndoRetry && exists(recycleTarget) && !exists(recycleBinCopy) &&
                readText(recycleTarget) == "native-recycle-bytes",
                L"C2 subsequent Undo restores NativeRecycle file cleanly after prior failures");
        }

        fasticc::AppendDiagnosticLog(
            L"DELETE_RECOVERY_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

    LRESULT RunControlledWatchdogShutdownInterleaveTest() {
        if (!ControlledGuiValidationMode()) return -1;
        SetEnvironmentVariableW(L"QIEWER_TEST_WATCHDOG_INITIAL_WAIT_MS", L"20");
        SetEnvironmentVariableW(L"QIEWER_TEST_WATCHDOG_COMMIT_WAIT_MS", L"30");
        SetEnvironmentVariableW(L"QIEWER_TEST_WATCHDOG_POLL_MS", L"10");
        SetEnvironmentVariableW(L"QIEWER_TEST_WATCHDOG_GRACE_MS", L"500");

        auto commitEntered = std::make_shared<std::atomic_bool>(false);
        ReapAuxiliaryThreads();
        auxiliaryThreads_.emplace_back([this, commitEntered]() {
            fasticc::PrepareCurrentThreadCrashDiagnostics();
            FileCommitActivity commitActivity(
                activeFileCommitCount_, fileCommitActivityRevision_, shuttingDown_, fileCommitAdmissionMutex_);
            commitEntered->store(commitActivity.Allowed(), std::memory_order_release);
            const ULONGLONG waitDeadline = GetTickCount64() + 5000u;
            while (!shuttingDown_.load(std::memory_order_acquire) && GetTickCount64() < waitDeadline) {
                Sleep(5u);
            }
            // Hold FileCommitActivity across the 20ms+30ms controlled watchdog
            // budget so ArmShutdownWatchdog executes CancelShutdownSynchronousIoFromSnapshot
            // while ~ViewerApp() is concurrently joining/clearing worker containers.
            Sleep(180u);
        });
        for (DWORD delayMs : {35u, 70u, 110u}) {
            auxiliaryThreads_.emplace_back([this, delayMs]() {
                fasticc::PrepareCurrentThreadCrashDiagnostics();
                const ULONGLONG waitDeadline = GetTickCount64() + 5000u;
                while (!shuttingDown_.load(std::memory_order_acquire) && GetTickCount64() < waitDeadline) {
                    Sleep(5u);
                }
                Sleep(delayMs);
            });
        }
        CompareUpgradeThreadEntry upgradeEntry{};
        upgradeEntry.roleIndex = 0u;
        upgradeEntry.worker = std::thread([this]() {
            fasticc::PrepareCurrentThreadCrashDiagnostics();
            const ULONGLONG waitDeadline = GetTickCount64() + 5000u;
            while (!shuttingDown_.load(std::memory_order_acquire) && GetTickCount64() < waitDeadline) {
                Sleep(5u);
            }
            Sleep(60u);
        });
        compareSession_.UpgradeThreads().push_back(std::move(upgradeEntry));

        const ULONGLONG readyDeadline = GetTickCount64() + 5000u;
        while (!commitEntered->load(std::memory_order_acquire) && GetTickCount64() < readyDeadline) {
            Sleep(5u);
        }
        if (!commitEntered->load(std::memory_order_acquire) ||
            activeFileCommitCount_.load(std::memory_order_acquire) == 0u) {
            return 1;
        }
        fasticc::AppendDiagnosticLog(
            L"WATCHDOG_SHUTDOWN_TEST",
            L"PASS armed activeFileCommits=" +
                std::to_wstring(activeFileCommitCount_.load(std::memory_order_acquire)));
        return 0;
    }

    int RunControlledPrefetchHandoffTests() {
        if (!ControlledGuiValidationMode()) return -1;

        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(
                L"PREFETCH_HANDOFF_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        const auto pumpOwnScalarMessages = [&]() {
            MSG message{};
            // Do not drain the whole WM_APP range: pointer-result messages are
            // owned by the normal loop and putting them back would spin this
            // bounded wait. Pull only the scalar messages this case owns.
            constexpr UINT scalarMessages[] = {
                kMessagePrefetchReady,
                kMessagePrefetchFailed,
                kMessageNavigationFirstFrameUnavailable,
                kMessagePostPaintBrowseHousekeeping};
            for (const UINT scalarMessage : scalarMessages) {
                while (hwnd_ && PeekMessageW(
                    &message, hwnd_, scalarMessage, scalarMessage, PM_REMOVE) != FALSE) {
                    DispatchMessageW(&message);
                }
            }
        };
        const auto waitFor = [&](const std::function<bool()>& predicate,
                                 ULONGLONG timeoutMs = 10000u) {
            const ULONGLONG deadline = GetTickCount64() + timeoutMs;
            while (!predicate()) {
                pumpOwnScalarMessages();
                if (GetTickCount64() >= deadline) return false;
                Sleep(5u);
            }
            return true;
        };

        wchar_t rootText[32768]{};
        GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
            static_cast<DWORD>(std::size(rootText)));
        const std::filesystem::path root(rootText);
        const std::wstring samplePath = (root / L"fruits.jpg").wstring();
        const std::wstring currentPath = CurrentSourcePath();
        const LogicalPathKey sampleKey = LogicalCacheKey(currentPath);
        const FileIdentityRecord sampleIdentity = QueryFileIdentity(currentPath);
        check(!root.empty() && GetFileAttributesW(samplePath.c_str()) != INVALID_FILE_ATTRIBUTES &&
            !currentPath.empty() && SamePath(currentPath, samplePath) && sampleIdentity.valid &&
            !files_.empty() && currentIndex_ < files_.size(),
            L"controlled handoff starts on the real OpenCV fruits sample");
        if (failures != 0) return failures;

        // The case owns the state it injects. Keep the existing image payload so
        // the cache-ready branch can prove a presentation handoff without a
        // second decode, and restore the ordinary viewer flags before returning.
        const std::shared_ptr<DecodedImage> originalCachedPayload =
            imageCache_.PeekCpuImage(sampleKey);
        const bool originalCurrentMatches = currentImageMatchesSource_;
        const std::wstring originalDisplayedPath = displayedSourceIdentityPath_;
        const FileIdentityRecord originalDisplayedIdentity = displayedSourceIdentity_;
        const bool originalForegroundActive = imageLoad_.IsForegroundActive();
        const auto originalNavigationState = navigationState_;
        const WPARAM originalHeldKey = navigationHeldKey_;
        const ULONGLONG originalKeyDownTick = navigationKeyDownTick_;
        const bool originalTapSettlePending = navigationTapSettlePending_;
        const bool originalAwaitingNewFrame = navigationAwaitingNewFrame_;
        const bool originalHandoffFence = postPaintReleaseHandoffFencePending_;
        const bool originalFirstDraw = firstDrawPending_;
        const bool originalPostPaintPrefetch = postPaintBrowsePrefetchPending_;
        const auto originalPostPaintToken = postPaintBrowseHousekeepingToken_;
        const auto originalHandoff = navigationPrefetchHandoff_;
        const std::uint64_t retiredBefore = prefetchRetiredCount_.load();
        const auto restore = [&]() {
            controlledPrefetchAliasPause_.store(false, std::memory_order_release);
            if (hwnd_) {
                KillTimer(hwnd_, kNavigationFeedbackMissTimerId);
                KillTimer(hwnd_, kBrowseSettleTimerId);
            }
            (void)waitFor([&]() { return !controlledPrefetchAliasPaused_.load(); }, 2000u);
            CancelSpeculativePrefetch();
            imageLoad_.SetForegroundActive(originalForegroundActive);
            imageCache_.InvalidateCpuPaths([&](const LogicalPathKey& key) {
                return key == sampleKey;
            });
            if (originalCachedPayload && originalCachedPayload->width != 0u &&
                originalCachedPayload->height != 0u) {
                imageCache_.StoreCpuImage(sampleKey, originalCachedPayload, sampleIdentity, false);
            }
            navigationState_ = originalNavigationState;
            navigationHeldKey_ = originalHeldKey;
            navigationKeyDownTick_ = originalKeyDownTick;
            navigationTapSettlePending_ = originalTapSettlePending;
            navigationAwaitingNewFrame_ = originalAwaitingNewFrame;
            postPaintReleaseHandoffFencePending_ = originalHandoffFence;
            firstDrawPending_ = originalFirstDraw;
            postPaintBrowsePrefetchPending_ = originalPostPaintPrefetch;
            postPaintBrowseHousekeepingToken_ = originalPostPaintToken;
            navigationPrefetchHandoff_ = originalHandoff;
            currentImageMatchesSource_ = originalCurrentMatches;
            displayedSourceIdentityPath_ = originalDisplayedPath;
            displayedSourceIdentity_ = originalDisplayedIdentity;
        };
        struct RestoreGuard {
            const std::function<void()>& restore;
            ~RestoreGuard() { restore(); }
        } restoreGuard{restore};

        // Retire an exact ViewportReady prefetch through the real worker. The
        // controlled pause is reached after DecodePath and before the guarded
        // cache Store; advancing the production epoch while paused makes the
        // worker finish as retired, with no ready/failed notification.
        CancelSpeculativePrefetch();
        check(waitFor([&]() { return imageCache_.InFlightPrefetchCount() == 0u; }),
            L"obsolete prefetch producers retire before handoff injection");
        imageCache_.InvalidateCpuPaths([&](const LogicalPathKey& key) {
            return key == sampleKey;
        });
        imageCache_.SetCurrentCachePath(sampleKey);
        imageLoad_.SetForegroundActive(false);
        const std::uint64_t handoffEpoch = imageCache_.CurrentPrefetchEpoch();
        const auto handoffTicket = EnsurePrefetchTicket(handoffEpoch);
        const RECT fitViewport = ImageFitViewportRect();
        PrefetchRequest handoffRequest{
            currentPath, 0u, false, handoffEpoch, false, handoffTicket, sampleKey};
        handoffRequest.fitViewportWidth = static_cast<std::uint32_t>(
            std::max<LONG>(1, fitViewport.right - fitViewport.left));
        handoffRequest.fitViewportHeight = static_cast<std::uint32_t>(
            std::max<LONG>(1, fitViewport.bottom - fitViewport.top));
        controlledPrefetchAliasPause_.store(true, std::memory_order_release);
        const bool queued = EnsurePrefetchWorkersStarted() &&
            imageCache_.QueuePrefetchCandidate(
                handoffRequest, false, GetTickCount64(), 8u);
        check(queued && waitFor([&]() {
                return controlledPrefetchAliasPaused_.load(std::memory_order_acquire);
            }),
            L"real worker reaches exact ViewportReady handoff pause");
        const std::uint64_t handoffGeneration = imageLoad_.CurrentGeneration();
        ArmNavigationPrefetchHandoff(currentPath, handoffGeneration, handoffEpoch);
        navigationActiveSerial_ = std::max<std::uint64_t>(navigationActiveSerial_ + 1u, 1u);
        navigationTapSettlePending_ = false;
        currentImageMatchesSource_ = false;
        displayedSourceIdentityPath_.clear();
        ArmNavigationFeedbackMissWatch();
        check(NavigationPrefetchHandoffCurrent() &&
                imageCache_.IsViewportPrefetchPathInFlight(sampleKey, handoffEpoch),
            L"handoff owns the exact current generation and prefetch epoch");

        navigationTapSettlePending_ = true;
        navigationHeldKey_ = 0;
        WndProc(WM_TIMER, kBrowseSettleTimerId, 0);
        check(imageLoad_.CurrentGeneration() == handoffGeneration &&
                NavigationPrefetchHandoffCurrent() &&
                imageCache_.IsViewportPrefetchPathInFlight(sampleKey, handoffEpoch),
            L"tap settle retains the exact real in-flight prefetch handoff");
        WndProc(kMessageNavigationFirstFrameUnavailable,
            static_cast<WPARAM>(handoffGeneration), 0);
        check(imageLoad_.CurrentGeneration() == handoffGeneration &&
                NavigationPrefetchHandoffCurrent() &&
                imageCache_.IsViewportPrefetchPathInFlight(sampleKey, handoffEpoch),
            L"cheap first-frame miss does not restart the real exact-target producer");

        CancelSpeculativePrefetch();
        controlledPrefetchAliasPause_.store(false, std::memory_order_release);
        check(waitFor([&]() {
                return !controlledPrefetchAliasPaused_.load(std::memory_order_acquire) &&
                    prefetchRetiredCount_.load() > retiredBefore &&
                    !imageCache_.IsViewportPrefetchPathInFlight(sampleKey, handoffEpoch);
            }),
            L"exact worker completion retires without posting a stale terminal");
        const std::uint64_t beforeFallbackGeneration = imageLoad_.CurrentGeneration();
        WndProc(WM_TIMER, kNavigationFeedbackMissTimerId, 0);
        check(!NavigationPrefetchHandoffCurrent() &&
                imageLoad_.CurrentGeneration() > beforeFallbackGeneration &&
                imageLoad_.IsForegroundActive(),
            L"WM_TIMER 129 clears retired handoff and restarts foreground load owner");

        const std::uint64_t fallbackGeneration = imageLoad_.CurrentGeneration();
        const auto fallbackTicket = viewerPipeline_.Snapshot(
            fasticc::ViewerPipelineLane::Foreground);
        navigationTapSettlePending_ = true;
        navigationHeldKey_ = 0;
        WndProc(WM_TIMER, kBrowseSettleTimerId, 0);
        check(IsCurrentForegroundDecode() &&
                imageLoad_.CurrentGeneration() == fallbackGeneration &&
                viewerPipeline_.Snapshot(fasticc::ViewerPipelineLane::Foreground).generation ==
                    fallbackTicket.generation,
            L"tap settle retains foreground decode or its posted result without a new ticket");

        // Put the same real decoded payload back in the CPU cache and run the
        // timer's re-probe path. Generation must remain unchanged and the exact
        // shared_ptr must become the presented image, proving no second decode.
        const bool cachePayloadReady = originalCachedPayload &&
            RasterReadyForViewport(originalCachedPayload);
        check(cachePayloadReady, L"real fruits payload is ViewportReady for cache reprobe");
        if (cachePayloadReady) {
            CancelSpeculativePrefetch();
            imageLoad_.SetForegroundActive(false);
            imageCache_.SetCurrentCachePath(sampleKey);
            imageCache_.InvalidateCpuPaths([&](const LogicalPathKey& key) {
                return key == sampleKey;
            });
            check(imageCache_.StoreCpuImage(
                    sampleKey, originalCachedPayload, sampleIdentity, false),
                L"real fruits payload can be restored as a cache-ready handoff");
            const std::uint64_t cachedGeneration = imageLoad_.CurrentGeneration();
            currentImageMatchesSource_ = false;
            displayedSourceIdentityPath_.clear();
            const std::uint64_t cachedEpoch = imageCache_.CurrentPrefetchEpoch();
            ArmNavigationPrefetchHandoff(currentPath, cachedGeneration, cachedEpoch);
            navigationActiveSerial_ = std::max<std::uint64_t>(navigationActiveSerial_ + 1u, 1u);
            navigationTapSettlePending_ = false;
            ArmNavigationFeedbackMissWatch();
            // The real small fixture commits in one upload. An optional larger
            // Native fixture exercises the same handoff with a cold GPU entry.
            RemoveGpuFrameCacheEntry(currentPath);
            const bool nativeUploadFixture = ShouldUseCooperativePresentation(originalCachedPayload);
            if (nativeUploadFixture) {
                // Oversized Native is intentionally ineligible for the bounded
                // prefetch lookup. Exercise its production presentation entry
                // directly; the small fixture above/below retains timer reprobe.
                ClearNavigationPrefetchHandoff();
                DisplayLoadedImage(originalCachedPayload, &sampleIdentity);
                check(IsCurrentPendingForeground(), L"real Native payload starts cooperative presentation");
            } else {
                WndProc(WM_TIMER, kNavigationFeedbackMissTimerId, 0);
            }
            std::uint64_t expectedCommitGeneration = cachedGeneration;
            if (IsCurrentPendingForeground()) {
                const auto uploadTicket = pendingForeground_.ticket.generation;
                navigationTapSettlePending_ = true;
                navigationHeldKey_ = 0;
                WndProc(WM_TIMER, kBrowseSettleTimerId, 0);
                check(IsCurrentPendingForeground() &&
                        pendingForeground_.ticket.generation == uploadTicket &&
                        imageLoad_.CurrentGeneration() == cachedGeneration,
                    L"tap settle retains real cooperative upload without a new ticket");
                if (files_.size() > 1u) {
                    Navigate(1);
                    const auto nextInputStarted = navigationInputStartedAt_;
                    const auto nextInputQpc = navigationInputQpc_;
                    // A previous target can still have its first draw pending
                    // when the next navigation arrives. Its repaint must not
                    // consume the new target's timing/EndDraw acknowledgement.
                    check(!currentImageMatchesSource_ && nextInputStarted != 0u,
                        L"next target awaits its own pixels while old presentation is retained");
                    firstDrawPending_ = true;
                    firstDrawPresentationSerial_ = presentationSerial_;
                    InvalidateImagePresentation();
                    UpdateWindow(hwnd_);
                    check(navigationInputStartedAt_ == nextInputStarted &&
                            navigationInputQpc_ == nextInputQpc && navigationTargetVisualAckPending_,
                        L"old first redraw preserves new target timing and pending visual ACK");
                    Navigate(-1);
                    check(SamePath(CurrentSourcePath(), currentPath) &&
                            imageLoad_.CurrentGeneration() > cachedGeneration &&
                            (!pendingForeground_.active ||
                                pendingForeground_.ticket.generation != uploadTicket),
                        L"immediate foldback retires obsolete upload and owns the returned target");
                    expectedCommitGeneration = imageLoad_.CurrentGeneration();
                }
                const ULONGLONG uploadDeadline = GetTickCount64() + 5000u;
                while (IsCurrentPendingForeground() && GetTickCount64() < uploadDeadline) {
                    WndProc(WM_TIMER, kCooperativePresentationTimerId, 0);
                }
                check(!IsCurrentPendingForeground(), L"real cooperative upload completes within bounded test");
            }
            check(!NavigationPrefetchHandoffCurrent() &&
                    imageLoad_.CurrentGeneration() == expectedCommitGeneration &&
                    currentImageMatchesSource_ &&
                    SamePath(displayedSourceIdentityPath_, currentPath) &&
                    currentImage_ == originalCachedPayload,
                nativeUploadFixture
                    ? L"Native upload and foldback commit the cached payload without a second decode"
                    : L"WM_TIMER 129 commits cached payload without a second decode");
        }

        // Exercise production WM_KEYUP, settle-timer, and focus-loss recovery.
        navigationState_.fast = true;
        navigationState_.visualBurst = true;
        navigationState_.burstCount = 3;
        navigationHeldKey_ = VK_RIGHT;
        navigationKeyDownTick_ = GetTickCount64() - 500u;
        navigationTapSettlePending_ = false;
        currentImageMatchesSource_ = true;
        displayedSourceIdentityPath_ = currentPath;
        WndProc(WM_KEYUP, VK_RIGHT, 0);
        check(navigationHeldKey_ == 0 && navigationKeyDownTick_ == 0u &&
                !navigationState_.fast && !navigationState_.visualBurst &&
                navigationState_.burstCount == 0,
            L"normal WM_KEYUP releases held navigation state");

        navigationHeldKey_ = VK_RIGHT;
        navigationKeyDownTick_ = GetTickCount64() - 500u;
        navigationState_.fast = true;
        navigationState_.visualBurst = true;
        navigationState_.burstCount = 2;
        navigationTapSettlePending_ = false;
        check(ArmBrowseSettleTimer(120u), L"lost-release recovery arms the production settle timer");
        check((GetAsyncKeyState(VK_RIGHT) & 0x8000) == 0,
            L"controlled lost-release case observes a physically released key");
        WndProc(WM_TIMER, kBrowseSettleTimerId, 0);
        check(navigationHeldKey_ == 0 && !navigationState_.fast &&
                !navigationState_.visualBurst && navigationState_.burstCount == 0,
            L"settle WM_TIMER clears a lost WM_KEYUP burst");

        navigationHeldKey_ = VK_RIGHT;
        navigationKeyDownTick_ = GetTickCount64() - 500u;
        navigationState_.fast = true;
        navigationState_.visualBurst = true;
        navigationState_.burstCount = 2;
        check(ArmBrowseSettleTimer(120u), L"focus-loss recovery owns the existing settle timer");
        WndProc(WM_ACTIVATE, WA_INACTIVE, 0);
        check(navigationHeldKey_ == 0 && navigationKeyDownTick_ == 0u &&
                !navigationState_.fast && !navigationState_.visualBurst &&
                navigationState_.burstCount == 0,
            L"focus loss clears held navigation state when WM_KEYUP is swallowed");

        // A stale first-frame message carries the old generation. It must not
        // clear the replacement handoff, which is the A→B→A latest-wins case.
        const std::uint64_t staleGeneration = imageLoad_.CurrentGeneration();
        const std::uint64_t replacementGeneration = imageLoad_.AdvanceGeneration();
        const std::uint64_t replacementEpoch = imageCache_.CurrentPrefetchEpoch();
        navigationAwaitingNewFrame_ = true;
        currentImageMatchesSource_ = false;
        displayedSourceIdentityPath_.clear();
        ArmNavigationPrefetchHandoff(currentPath, replacementGeneration, replacementEpoch);
        WndProc(kMessageNavigationFirstFrameUnavailable,
            static_cast<WPARAM>(staleGeneration), 0);
        check(NavigationPrefetchHandoffCurrent() &&
                navigationPrefetchHandoff_.generation == replacementGeneration,
            L"stale A generation cannot clear the replacement A handoff");
        ClearNavigationPrefetchHandoff();

        fasticc::AppendDiagnosticLog(
            L"PREFETCH_HANDOFF_TEST",
            L"MEASURE retired=" + std::to_wstring(
                prefetchRetiredCount_.load() - retiredBefore));
        fasticc::AppendDiagnosticLog(
            L"PREFETCH_HANDOFF_TEST",
            L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

    int RunControlledHeavyAdmissionTests(unsigned phase) {
        if (!ControlledGuiValidationMode() || !hwnd_ || !IsWindow(hwnd_)) return -1;
        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(L"HEAVY_ADMISSION_TEST",
                std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        const auto waitFor = [&](const std::function<bool()>& predicate,
                                 ULONGLONG timeoutMs = 10000u,
                                 bool pumpMessages = true) {
            const ULONGLONG deadline = GetTickCount64() + timeoutMs;
            for (;;) {
                if (pumpMessages && hwnd_ && IsWindow(hwnd_)) {
                    constexpr UINT messages[] = {
                        kMessageRecipePreviewReady, kMessageRecipeSaveReady,
                        kMessageCompareImageReady, kMessageCompareDetailReady,
                        kMessageCompareLoadTerminal, kMessageCompressionReady,
                        kMessageCompressionTerminal, kMessageOcrPrepared};
                    MSG message{};
                    for (const UINT id : messages) {
                        while (PeekMessageW(&message, hwnd_, id, id, PM_REMOVE) != FALSE) {
                            DispatchMessageW(&message);
                        }
                    }
                }
                if (predicate()) return true;
                if (GetTickCount64() >= deadline) return false;
                Sleep(5u);
            }
            return true;
        };
        const auto installObservation = [&](fasticc::HeavyAdmissionLane lane) {
            auto observation = std::make_shared<fasticc::ControlledAdmissionObservation>(lane);
            StoreControlledHeavyObservation(lane, observation);
            return observation;
        };
        const auto clearObservation = [&](fasticc::HeavyAdmissionLane lane) {
            StoreControlledHeavyObservation(lane, {});
        };
        const auto observationEntered = [&](
            const std::shared_ptr<fasticc::ControlledAdmissionObservation>& observation) {
            return observation && observation->entered.load(std::memory_order_acquire) &&
                observation->checks.load(std::memory_order_relaxed) >= 2u;
        };
        const auto waitAuxiliaryThreads = [&]() {
            const bool stopped = waitFor([&]() {
                for (std::thread& worker : auxiliaryThreads_) {
                    if (worker.joinable() &&
                        WaitForSingleObject(worker.native_handle(), 0u) != WAIT_OBJECT_0) return false;
                }
                return true;
            });
            ReapAuxiliaryThreads();
            return stopped;
        };
        wchar_t rootText[32768]{};
        GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
            static_cast<DWORD>(std::size(rootText)));
        const std::filesystem::path root(rootText);

        if (phase == 1u) {
            if (root.empty() || externalEditPrepareBusy_ || shuttingDown_.load(std::memory_order_acquire) ||
                !auxiliaryThreads_.empty()) return -1;
            const std::wstring source = (root / L"admission.webp").wstring();
            const std::wstring expectedOutput = BuildUniqueEditedPath(
                root.wstring(), source, L"", L".jpg");
            const std::wstring firstOutput = (root / L"admission.jpg").wstring();
            if (GetFileAttributesW(source.c_str()) == INVALID_FILE_ATTRIBUTES ||
                !SamePath(expectedOutput, firstOutput) ||
                GetFileAttributesW(expectedOutput.c_str()) != INVALID_FILE_ATTRIBUTES) {
                fasticc::AppendDiagnosticLog(L"HEAVY_ADMISSION_TEST",
                    L"FAIL phase=1 fixture_or_output_precondition");
                return -1;
            }
            const auto observation = installObservation(fasticc::HeavyAdmissionLane::WebpPrepare);
            auto holderReady = std::make_shared<std::atomic<bool>>(false);
            try {
                auxiliaryThreads_.emplace_back([this, holderReady]() {
                    auto holder = fasticc::AcquireCancellableLock(
                        HeavyMutexForLane(fasticc::HeavyAdmissionLane::WebpPrepare),
                        [this]() { return shuttingDown_.load(std::memory_order_acquire); });
                    if (!holder.owns_lock()) return;
                    holderReady->store(true, std::memory_order_release);
                    while (!shuttingDown_.load(std::memory_order_acquire)) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(8));
                    }
                });
            } catch (...) {
                clearObservation(fasticc::HeavyAdmissionLane::WebpPrepare);
                fasticc::AppendDiagnosticLog(L"HEAVY_ADMISSION_TEST",
                    L"FAIL phase=1 holder_thread_start");
                return -1;
            }
            const bool holderAcquired = waitFor([&]() {
                return holderReady->load(std::memory_order_acquire);
            }, 2000u, false);
            if (!holderAcquired) {
                fasticc::AppendDiagnosticLog(L"HEAVY_ADMISSION_TEST",
                    L"FAIL phase=1 holder_not_acquired");
                PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                return -1;
            }
            StartWebpPhotoshopConversion(source, L"");
            const bool waiting = waitFor([&]() {
                return observationEntered(observation) || !externalEditPrepareBusy_;
            }, 10000u);
            const bool armed = waiting && observationEntered(observation) &&
                GetFileAttributesW(expectedOutput.c_str()) == INVALID_FILE_ATTRIBUTES;
            fasticc::AppendDiagnosticLog(L"HEAVY_ADMISSION_TEST",
                L"phase=1 armed=" + std::to_wstring(armed ? 1 : 0) +
                    L" lane=WebpPrepare output=" + expectedOutput);
            if (!armed) {
                // The real shutdown path is the only cancellation authority for
                // this request. Posting ordinary WM_CLOSE lets that owner cancel
                // the worker and release the controlled mutex holder.
                PostMessageW(hwnd_, WM_CLOSE, 0, 0);
                return 1;
            }
            return 0;
        }
        if (phase != 0u) return -1;

        ReapAuxiliaryThreads();
        const std::wstring sourcePath = CurrentSourcePath();
        const std::wstring expectedSource = (root / L"fruits.jpg").wstring();
        const FileIdentityRecord sourceIdentity = QueryFileIdentity(sourcePath);
        if (root.empty() || workspaceMode_ != WorkspaceMode::Normal || dirty_ || !currentImage_ ||
            !sourceIdentity.valid || !SamePath(sourcePath, expectedSource) || clipboardCopyBusy_ ||
            clipboardPasteBusy_ || compression_.busy || ocrBusy_ || externalEditPrepareBusy_ ||
            externalEditWatchProbeBusy_ || editWorkspaceRuntime_.Session().Active() ||
            recipeSave_.PendingCount() != 0u || compareSession_.AnyUpgradeInFlight() ||
            !auxiliaryThreads_.empty()) {
            fasticc::AppendDiagnosticLog(L"HEAVY_ADMISSION_TEST",
                L"FAIL phase=0 idle_or_real_source_precondition");
            return -1;
        }

        const auto checkObserved = [&](
            const std::shared_ptr<fasticc::ControlledAdmissionObservation>& observation,
            bool entered, bool finished, bool acquired, bool business, const wchar_t* label) {
            if (observation && observation->finished.load(std::memory_order_acquire))
                LogControlledHeavyObservation(L"settled", *observation);
            const bool ok = observation && entered && finished &&
                observation->entered.load(std::memory_order_acquire) &&
                observation->finished.load(std::memory_order_acquire) &&
                observation->acquired.load(std::memory_order_relaxed) == acquired &&
                observation->businessStarted.load(std::memory_order_relaxed) == business;
            check(ok, label);
            if (ok) {
                fasticc::AppendDiagnosticLog(L"HEAVY_ADMISSION_TEST",
                    L"PASS lane=" + std::wstring(ControlledHeavyLaneName(observation->lane)) +
                        L" scenario=" + (acquired ? L"single_or_business" : L"cancelled_wait"));
            }
            return ok;
        };

        // The real recipe-preview worker covers an idle/single acquisition and
        // the measured 2500 ms competing waiter. Its generation remains the only
        // cancellation authority; no preview result can become current afterward.
        const auto originalRecipeSource = editWorkspaceRuntime_.RecipeSourceImage();
        const auto originalRecipe = editWorkspaceRuntime_.Recipe();
        if (!editWorkspaceRuntime_.EnsureRasterEditSession(
                currentImage_, sourcePath, sourceIdentity)) {
            check(false, L"RecipePreview production session opens for controlled admission");
            return failures;
        }
        const auto restoreRecipeWorkspace = [&]() {
            editWorkspaceRuntime_.ResetWorkspace();
            editWorkspaceRuntime_.SetRecipeSourceImage(originalRecipeSource);
            editWorkspaceRuntime_.ReplaceRecipe(originalRecipe);
        };
        editWorkspaceRuntime_.JoinRecipePreviewWorkers();
        fasticc::EditRecipe admissionRecipe;
        fasticc::EditOperation admissionCrop;
        admissionCrop.kind = fasticc::EditOperationKind::Crop;
        admissionCrop.left = 0.1f; admissionCrop.top = 0.1f;
        admissionCrop.right = 0.9f; admissionCrop.bottom = 0.9f;
        admissionRecipe.Append(admissionCrop);
        editWorkspaceRuntime_.SetRecipeSourceImage(currentImage_);
        editWorkspaceRuntime_.ReplaceRecipe(admissionRecipe);

        auto previewSingle = installObservation(fasticc::HeavyAdmissionLane::RecipePreview);
        QueueRecipePreviewUpgrade(sourcePath, imageLoad_.CurrentGeneration(), 256u);
        const bool previewSingleEntered = waitFor([&]() { return observationEntered(previewSingle); });
        const bool previewSingleBusiness = waitFor([&]() {
            return previewSingle->businessStarted.load(std::memory_order_acquire) ||
                previewSingle->finished.load(std::memory_order_acquire);
        });
        const bool previewSingleFinished = waitFor([&]() {
            return previewSingle->finished.load(std::memory_order_acquire);
        });
        AdvanceRecipePreviewGeneration();
        editWorkspaceRuntime_.JoinRecipePreviewWorkers();
        waitFor([&]() { return true; }, 0u);
        checkObserved(previewSingle, previewSingleEntered, previewSingleFinished,
            previewSingle->acquired.load(std::memory_order_relaxed),
            previewSingle->businessStarted.load(std::memory_order_relaxed),
            L"RecipePreview idle production path reaches real worker business boundary");
        check(previewSingleBusiness && previewSingle->acquired.load(std::memory_order_relaxed),
            L"RecipePreview idle path measures a single real admission");
        clearObservation(fasticc::HeavyAdmissionLane::RecipePreview);

        // Competition and supersession are measured with a real worker holding
        // the production mutex for 2500 ms. The stale recipe generation is then
        // retired while still waiting, before the mutex is released.
        auto previewWait = installObservation(fasticc::HeavyAdmissionLane::RecipePreview);
        auto previewHolder = fasticc::AcquireCancellableLock(
            HeavyMutexForLane(fasticc::HeavyAdmissionLane::RecipePreview), []() { return false; });
        QueueRecipePreviewUpgrade(sourcePath, imageLoad_.CurrentGeneration(), 256u);
        const bool previewWaitEntered = waitFor([&]() { return observationEntered(previewWait); }, 3000u, false);
        if (previewWaitEntered) Sleep(2500u);
        AdvanceRecipePreviewGeneration();
        if (previewHolder.owns_lock()) previewHolder.unlock();
        const bool previewWaitFinished = waitFor([&]() {
            return previewWait->finished.load(std::memory_order_acquire);
        });
        editWorkspaceRuntime_.JoinRecipePreviewWorkers();
        checkObserved(previewWait, previewWaitEntered, previewWaitFinished, false, false,
            L"RecipePreview supersede cancels the production waiter before decode");
        check(previewWait->waitNanoseconds.load(std::memory_order_relaxed) >= 2000000000ll,
            L"RecipePreview competition records the controlled 2500 ms mutex wait");
        clearObservation(fasticc::HeavyAdmissionLane::RecipePreview);
        const bool previewMessages = waitFor([&]() { return true; }, 0u);
        (void)previewMessages;
        restoreRecipeWorkspace();

        // RecipeSave uses its real queued worker. A newer owner submission
        // supersedes the waiting request, so no stale failure dialog or output
        // path is created when its terminal is delivered.
        auto recipeSaveObservation = installObservation(fasticc::HeavyAdmissionLane::RecipeSave);
        auto recipeSaveHolder = fasticc::AcquireCancellableLock(
            HeavyMutexForLane(fasticc::HeavyAdmissionLane::RecipeSave), []() { return false; });
        fasticc::RecipeSaveSubmissionAuthority queuedRecipeSave{};
        const bool recipeSaveQueued = QueueRecipeSaveSnapshot(
            sourcePath, currentImage_, currentImage_, admissionRecipe, false,
            false, false, sourceIdentity, &queuedRecipeSave);
        const bool recipeSaveEntered = recipeSaveQueued && waitFor([&]() {
            return observationEntered(recipeSaveObservation);
        }, 5000u, false);
        if (recipeSaveEntered) Sleep(2500u);
        auto replacementRecipe = admissionRecipe;
        replacementRecipe.Append(admissionCrop);
        fasticc::RecipeSaveSubmissionAuthority supersedingRecipeSave{};
        const bool replacementQueued = QueueRecipeSaveSnapshot(
            sourcePath, currentImage_, currentImage_, replacementRecipe, false,
            false, false, sourceIdentity, &supersedingRecipeSave);
        // Drop the replacement while the original worker still owns its slot.
        // No cancellation result from the replacement should enter this test.
        const auto dropped = recipeSave_.CancelGenerationsAndDropQueued();
        if (recipeSaveHolder.owns_lock()) recipeSaveHolder.unlock();
        const bool recipeSaveFinished = recipeSaveEntered && waitFor([&]() {
            return recipeSaveObservation->finished.load(std::memory_order_acquire) &&
                recipeSave_.PendingCount() == 0u;
        });
        checkObserved(recipeSaveObservation, recipeSaveEntered, recipeSaveFinished, false, false,
            L"RecipeSave newer submission supersedes the production waiter and retires its terminal");
        check(recipeSaveQueued && replacementQueued && queuedRecipeSave.generation != 0u &&
                supersedingRecipeSave.generation != queuedRecipeSave.generation && dropped == 1u,
            L"RecipeSave accepts cancellation of the admitted replacement before it can write");
        clearObservation(fasticc::HeavyAdmissionLane::RecipeSave);

        const auto finishCompressionWait = [&](fasticc::HeavyAdmissionLane lane,
                                               const wchar_t* label,
                                               const std::function<void()>& start) {
            auto observation = installObservation(lane);
            auto holder = fasticc::AcquireCancellableLock(HeavyMutexForLane(lane), []() { return false; });
            start();
            const bool entered = waitFor([&]() { return observationEntered(observation); }, 5000u, false);
            if (compression_.busy) CancelCompression();
            if (holder.owns_lock()) holder.unlock();
            const bool finished = entered && waitFor([&]() {
                return observation->finished.load(std::memory_order_acquire);
            });
            const bool workersStopped = waitAuxiliaryThreads();
            (void)waitFor([&]() { return true; }, 0u);
            checkObserved(observation, entered, finished && workersStopped, false, false, label);
            clearObservation(lane);
            return entered && finished && workersStopped;
        };

        const std::wstring compressionFinal = CompressionFinalPath(sourcePath, false);
        const bool compressionTargetAbsent =
            SamePath(compressionFinal, sourcePath) ||
            GetFileAttributesW(compressionFinal.c_str()) == INVALID_FILE_ATTRIBUTES;
        if (!compressionTargetAbsent) {
            check(false, L"Compression fixture has no pre-existing output target");
        } else {
            const bool compressionWait = finishCompressionWait(
                fasticc::HeavyAdmissionLane::Compression,
                L"Compression generation cancellation retires its real waiting worker",
                [this]() { StartCompression(); });
            check(compressionWait && !compression_.busy && workspaceMode_ == WorkspaceMode::Normal,
                L"Compression cancel restores the existing workspace owner");
        }

        // Compare detail must originate in a real pane request. The harness
        // supplies a locally copied 1282x1110 photo so the proxy-first Compare
        // loader schedules the same native-detail worker used by the UI.
        const std::wstring compareSource = (root / L"compare-source.jpg").wstring();
        const FileIdentityRecord compareIdentity = QueryFileIdentity(compareSource);
        bool compareEntered = false;
        bool compareFinished = false;
        bool comparePaneReady = false;
        auto compareObservation = installObservation(fasticc::HeavyAdmissionLane::CompareDetail);
        auto compareHolder = fasticc::AcquireCancellableLock(
            HeavyMutexForLane(fasticc::HeavyAdmissionLane::CompareDetail), []() { return false; });
        const bool compareEntry = compareIdentity.valid &&
            EnterCompareWithPastedSource(FileImageLoadSource(compareSource), CompareLoadReason::Paste);
        if (compareEntry) {
            const std::size_t roleIndex = CompareRoleIndex(CompareRole::Compare1);
            comparePaneReady = waitFor([&]() {
                return compareSession_.PaneImage()[roleIndex] != nullptr;
            });
            if (comparePaneReady && !observationEntered(compareObservation) &&
                compareSession_.PaneImage()[roleIndex]->displayProxy) {
                for (int pane = 0; pane < ComparePaneCount(); ++pane) {
                    if (CompareStorageIndexForPane(pane) == roleIndex) QueueComparePaneUpgrade(pane, 0u);
                }
            }
            compareEntered = waitFor([&]() {
                return observationEntered(compareObservation);
            }, 5000u);
            if (compareEntered) {
                compareSession_.InvalidateUpgrade(roleIndex);
                CancelCompareDetailUpgradeIo(roleIndex);
            }
        }
        if (compareHolder.owns_lock()) compareHolder.unlock();
        if (compareEntered) {
            compareFinished = waitFor([&]() {
                return compareObservation->finished.load(std::memory_order_acquire);
            });
            const bool compareThreadsStopped = waitFor([&]() {
                for (auto& entry : compareSession_.UpgradeThreads()) {
                    if (entry.worker.joinable() &&
                        WaitForSingleObject(entry.worker.native_handle(), 0u) != WAIT_OBJECT_0) return false;
                }
                return true;
            });
            compareFinished = compareFinished && compareThreadsStopped;
            ReapCompareUpgradeThreads();
        }
        if (workspaceMode_ == WorkspaceMode::Compare) ExitCompareWorkspace();
        check(comparePaneReady, L"CompareDetail proxy is admitted through the real Compare pane load");
        checkObserved(compareObservation, compareEntered, compareFinished, false, false,
            L"CompareDetail InvalidateUpgrade cancels the real pane worker before decode");
        check(workspaceMode_ == WorkspaceMode::Normal && SamePath(CurrentSourcePath(), sourcePath) &&
                SameFileIdentity(sourceIdentity, QueryFileIdentity(CurrentSourcePath())),
            L"CompareDetail exits through its owner while retaining the original source identity");
        clearObservation(fasticc::HeavyAdmissionLane::CompareDetail);

        // The regional OCR preparation worker is cancelled at its local heavy
        // source-decode wait. Keep its normal temp path inside the controlled
        // project root, and never let the OCR controller start recognition.
        const std::wstring processTemp = []() {
            wchar_t path[MAX_PATH + 1]{};
            const DWORD length = GetTempPathW(static_cast<DWORD>(std::size(path)), path);
            std::wstring result = length > 0u && length < std::size(path) ? std::wstring(path, length) : std::wstring{};
            while (result.size() > 3u && (result.back() == L'\\' || result.back() == L'/')) result.pop_back();
            return result;
        }();
        const std::wstring controlledTemp = (root / L"temp").wstring();
        if (settings_.ocrEngine != 0 || processTemp.empty() || !SamePath(processTemp, controlledTemp)) {
            check(false, L"OcrRegional requires WindowsLocal OCR and project-local process TEMP");
        } else {
            auto ocrObservation = installObservation(fasticc::HeavyAdmissionLane::OcrRegional);
            auto ocrHolder = fasticc::AcquireCancellableLock(
                HeavyMutexForLane(fasticc::HeavyAdmissionLane::OcrRegional), []() { return false; });
            fasticc::RedactPoint p0{}; p0.u = 0.1f; p0.v = 0.1f;
            fasticc::RedactPoint p1{}; p1.u = 0.9f; p1.v = 0.1f;
            fasticc::RedactPoint p2{}; p2.u = 0.5f; p2.v = 0.9f;
            RequestOcrForRegion({p0, p1, p2});
            const bool entered = waitFor([&]() { return observationEntered(ocrObservation); }, 5000u);
            if (ocrBusy_) CancelOcr();
            if (ocrHolder.owns_lock()) ocrHolder.unlock();
            const bool finished = entered && waitFor([&]() {
                return ocrObservation->finished.load(std::memory_order_acquire);
            });
            const bool workersStopped = waitAuxiliaryThreads();
            checkObserved(ocrObservation, entered, finished && workersStopped, false, false,
                L"OcrRegional CancelOcr retires its real local preparation waiter before recognition");
            check(!ocrBusy_, L"OcrRegional cancellation closes the existing request owner");
            clearObservation(fasticc::HeavyAdmissionLane::OcrRegional);
        }

        const bool phase0Passed = failures == 0;
        fasticc::AppendDiagnosticLog(L"HEAVY_ADMISSION_TEST",
            std::wstring(phase0Passed ? L"PASS phase=0" : L"FAIL phase=0") +
                L" failures=" + std::to_wstring(failures) +
                L" production_lanes=6 webp_phase=1");
        return failures;
    }

#endif // QIEWER_ENABLE_TEST_HOOKS
