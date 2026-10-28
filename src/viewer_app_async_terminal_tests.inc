// Controlled production transport checks. This file is included inside
// ViewerApp and exercises the same scalar terminal WndProc handlers used when
// a worker cannot enqueue its pointer-result message.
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

    int RunControlledAsyncTerminalTests() {
        if (!ControlledGuiValidationMode()) return -1;
        if (clipboardCopyBusy_ || clipboardPasteBusy_ || compression_.busy ||
            externalEditPrepareBusy_ || externalEditWatchProbeBusy_) return -1;

        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(
                L"ASYNC_TERMINAL_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };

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
        fasticc::AppendDiagnosticLog(
            L"DELETE_RECOVERY_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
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
