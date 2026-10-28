// Invoked only by the existing controlled-window test message. These cases use
// ViewerApp's production result handlers and both thumbnail call sites.
    LRESULT RunControlledResourceObservation(bool pressure) {
        if (!ControlledGuiValidationMode()) return -1;
        const auto savedTotal = controlledTotalPhysBytes_;
        const auto savedAvailable = controlledAvailablePhysBytes_;
        if (pressure) {
            controlledTotalPhysBytes_ = 16ull * 1024ull * 1024ull * 1024ull;
            controlledAvailablePhysBytes_ = 128ull * 1024ull * 1024ull;
        }
        if (pressure) resourceBudgetLastRefreshAt_ = 0u;
        ObserveResourceBudgetsIfDue(GetTickCount64());
        const auto snapshots = resourceBudgetCoordinator_.RefreshUsage();
        for (const auto& owner : snapshots) {
            fasticc::AppendDiagnosticLog(L"RESOURCE_ROUTE_TEST",
                L"pressure=" + std::to_wstring(pressure ? 1 : 0) +
                L" owner=" + std::wstring(owner.name.begin(), owner.name.end()) +
                L" usage=" + std::to_wstring(owner.usageBytes) +
                L" quota=" + std::to_wstring(owner.softQuotaBytes) +
                L" residual=" + std::to_wstring(owner.OverSoftQuota()
                    ? owner.usageBytes - owner.softQuotaBytes : 0u));
        }
        const bool ready = !imageLoad_.IsForegroundActive() &&
            (((advancedPreviewHost_.AdvancedActive() || advancedPreviewHost_.Browse2DActive()) &&
                advancedPreviewHost_.SurfaceReady() && advancedPreviewHost_.SurfaceVisible() &&
                !advancedPreviewActivationPending_) ||
             (currentImage_ && bitmap_ && (currentImageMatchesSource_ ||
                (pdfRuntime_.DocumentActive() && !pdfRuntime_.PageBusy()))));
        fasticc::AppendDiagnosticLog(L"RESOURCE_ROUTE_TEST",
            L"ready=" + std::to_wstring(ready ? 1 : 0) + L" path=" + CurrentSourcePath() +
            L" foreground=" + std::to_wstring(imageLoad_.IsForegroundActive() ? 1 : 0) +
            L" image=" + std::to_wstring(currentImage_ ? 1 : 0) +
            L" bitmap=" + std::to_wstring(bitmap_ ? 1 : 0) +
            L" pdf=" + std::to_wstring(pdfRuntime_.DocumentActive() ? 1 : 0) +
            L" pdfBusy=" + std::to_wstring(pdfRuntime_.PageBusy() ? 1 : 0) +
            L" browse2D=" + std::to_wstring(advancedPreviewHost_.Browse2DActive() ? 1 : 0));
        controlledTotalPhysBytes_ = savedTotal;
        controlledAvailablePhysBytes_ = savedAvailable;
        if (pressure) UpdateResourceBudgetQuotas();
        return ready ? 0 : 1;
    }

    LRESULT RunControlledPdfCallerTests() {
        if (!ControlledGuiValidationMode() || !pdfRuntime_.DocumentActive() ||
            !pdfRuntime_.Session() || pdfRuntime_.Document().PageCount() == 0u) return -1;
        int failures = 0;
        int checks = 0;
        const auto check = [&](bool value, const std::wstring& label) {
            ++checks;
            if (!value) ++failures;
            fasticc::AppendDiagnosticLog(L"PDF_CALLER_TEST",
                std::wstring(value ? L"PASS " : L"FAIL ") + label);
        };
        const auto pdfSession = pdfRuntime_.Session();
        // Use a page outside the initially presented page and clear the
        // gallery cache before entering the same render helper used by the
        // production queue. This keeps a cache hit from satisfying the
        // cancellation probe before the backend render-start event fires.
        const auto page = pdfRuntime_.Document().PageCount() - 1u;
        ClearPdfThumbnailCache();
        const std::vector<std::uint32_t> pages{page};
        const auto backend = [] {
            wchar_t value[8]{};
            const DWORD length = GetEnvironmentVariableW(
                L"QIEWER_PDF_WORKER", value, static_cast<DWORD>(std::size(value)));
            return length == 1u && value[0] == L'0' ? std::wstring(L"in-process") :
                std::wstring(L"worker");
        }();
        fasticc::AppendDiagnosticLog(L"PDF_CALLER_TEST",
            L"backend=" + backend +
            L" seam=RenderPdfThumbnailBatchForCaller,RenderPdfOcrPreviewForCaller "
            L" production_refs=QueuePdfThumbnailBatch,RequestOcrForRegion "
            L" uncachedPage=" + std::to_wstring(page));

        // Retire any startup navigation/prefetch PDF work before the named
        // event is reset. Otherwise a stale background render could satisfy
        // the event while the caller seam is still only queued.
        const auto retireExistingPdfJobs = [&]() {
            const auto cancel = [](const auto& token) {
                if (token) token->store(true, std::memory_order_release);
            };
            cancel(pdfRuntime_.OpenCancel());
            cancel(pdfRuntime_.PageCancel());
            cancel(pdfRuntime_.GalleryCancel());
            cancel(pdfRuntime_.TextCancel());
            cancel(pdfRuntime_.PhotoshopCancel());
            cancel(pdfRuntime_.ExportCancel());
            CancelPdfAsyncOperations();
            ReapAuxiliaryThreads();
            for (std::thread& worker : auxiliaryThreads_) {
                if (worker.joinable()) worker.join();
            }
            auxiliaryThreads_.clear();
        };

        wchar_t renderEventName[512]{};
        const DWORD renderEventNameLength = GetEnvironmentVariableW(
            L"QIEWER_PDF_TEST_RENDER_STARTED_EVENT", renderEventName,
            static_cast<DWORD>(std::size(renderEventName)));
        HANDLE renderStartedEvent = nullptr;
        if (renderEventNameLength != 0u && renderEventNameLength < std::size(renderEventName)) {
            renderStartedEvent = OpenEventW(
                SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, renderEventName);
        }
        check(renderStartedEvent != nullptr,
            L"PDF caller test has a render-start event from the controlled runner");
        const auto waitForRenderStart = [&]() {
            if (!renderStartedEvent) return false;
            return WaitForSingleObject(renderStartedEvent, 5000u) == WAIT_OBJECT_0;
        };

        // Run the same ViewerApp production caller seam on an auxiliary thread,
        // then cancel its owning token while the backend request is executing.
        // The controlled runner supplies a bounded render delay, while the
        // named event proves the request entered the backend before cancellation.
        std::vector<std::pair<std::uint32_t, std::shared_ptr<DecodedImage>>> thumbnails;
        std::vector<std::pair<std::uint32_t, fasticc::PdfPageDescriptor>> descriptors;
        std::wstring thumbnailError;
        const auto thumbnailToken = std::make_shared<std::atomic<bool>>(false);
        std::atomic<bool> thumbnailDone{false};
        bool thumbnailRendered = false;
        retireExistingPdfJobs();
        if (renderStartedEvent) ResetEvent(renderStartedEvent);
        const auto thumbnailStarted = std::chrono::steady_clock::now();
        std::thread thumbnailWorker([&, pdfSession, thumbnailToken]() {
            thumbnailRendered = RenderPdfThumbnailBatchForCaller(
                pdfSession, pages, 224u, thumbnails, &descriptors, thumbnailError, thumbnailToken);
            thumbnailDone.store(true, std::memory_order_release);
        });
        const bool thumbnailStartedInBackend = waitForRenderStart();
        check(thumbnailStartedInBackend,
            L"production thumbnail seam entered the backend before cancellation");
        thumbnailToken->store(true, std::memory_order_release);
        if (thumbnailWorker.joinable()) thumbnailWorker.join();
        const auto thumbnailElapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - thumbnailStarted).count();
        check(!thumbnailRendered && thumbnails.empty() && descriptors.empty() &&
                thumbnailToken->load(std::memory_order_acquire) &&
                thumbnailDone.load(std::memory_order_acquire),
            L"production thumbnail seam cancels during execution");
        fasticc::AppendDiagnosticLog(L"PDF_CALLER_TEST",
            L"thumbnailExecutingCancel elapsedMs=" + std::to_wstring(thumbnailElapsed));

        std::shared_ptr<DecodedImage> ocrPreview;
        std::wstring ocrError;
        const auto ocrToken = std::make_shared<std::atomic<bool>>(false);
        std::atomic<bool> ocrDone{false};
        bool ocrRendered = false;
        retireExistingPdfJobs();
        if (renderStartedEvent) ResetEvent(renderStartedEvent);
        const auto ocrStarted = std::chrono::steady_clock::now();
        std::thread ocrWorker([&, pdfSession, ocrToken]() {
            ocrRendered = RenderPdfOcrPreviewForCaller(
                pdfSession, page, 3200u, ocrPreview, ocrError,
                [ocrToken]() { return ocrToken->load(std::memory_order_acquire); });
            ocrDone.store(true, std::memory_order_release);
        });
        const bool ocrStartedInBackend = waitForRenderStart();
        check(ocrStartedInBackend,
            L"production OCR seam entered the backend before cancellation");
        ocrToken->store(true, std::memory_order_release);
        if (ocrWorker.joinable()) ocrWorker.join();
        const auto ocrElapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - ocrStarted).count();
        check(!ocrRendered && !ocrPreview && ocrToken->load(std::memory_order_acquire) &&
                ocrDone.load(std::memory_order_acquire),
            L"production OCR seam cancels during execution");
        fasticc::AppendDiagnosticLog(L"PDF_CALLER_TEST",
            L"ocrExecutingCancel elapsedMs=" + std::to_wstring(ocrElapsed));
        // Start both requests through their real production entries, including
        // runtime tokens, UI tickets, preparation and terminal result handling.
        // The local OCR engine avoids credentials or external service traffic.
        retireExistingPdfJobs();
        if (renderStartedEvent) ResetEvent(renderStartedEvent);
        const bool galleryBefore = pdfRuntime_.PageSelectionActive();
        pdfRuntime_.SetPageSelectionActive(true);
        pdfRuntime_.SetThumbnailBatchBusy(false);
        const auto queuedGalleryToken = pdfRuntime_.ResetGalleryCancel();
        ClearPdfThumbnailCache();
        QueuePdfThumbnailBatch({pdfRuntime_.PageIndex()}, 1920u);
        check(pdfRuntime_.ThumbnailBatchBusy() && waitForRenderStart(),
            L"QueuePdfThumbnailBatch real entry reached executing backend");
        const auto galleryCancelAt = std::chrono::steady_clock::now();
        pdfRuntime_.CancelGalleryOperation();
        for (auto& worker : auxiliaryThreads_) if (worker.joinable()) worker.join();
        auxiliaryThreads_.clear();
        MSG terminal{};
        while (PeekMessageW(&terminal, hwnd_, kMessagePdfReady, kMessagePdfReady, PM_REMOVE))
            DispatchMessageW(&terminal);
        check(queuedGalleryToken->load() && !pdfRuntime_.ThumbnailBatchBusy(),
            L"real thumbnail cancellation retires the production busy state");
        fasticc::AppendDiagnosticLog(L"PDF_CALLER_TEST",
            L"realThumbnailCancel latencyMs=" + std::to_wstring(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - galleryCancelAt).count()));
        pdfRuntime_.SetPageSelectionActive(galleryBefore);

        retireExistingPdfJobs();
        if (renderStartedEvent) ResetEvent(renderStartedEvent);
        const int engineBefore = settings_.ocrEngine;
        settings_.ocrEngine = 0;
        const auto beforeRealOcrImage = currentImage_;
        const auto beforeRealOcrPage = pdfRuntime_.PageIndex();
        RequestOcrForRegion({});
        const bool realOcrEntered = ocrBusy_ && waitForRenderStart();
        check(realOcrEntered,
            L"RequestOcrForRegion real entry reached PDF rendering before cancellation");
        const auto realOcrCancelAt = std::chrono::steady_clock::now();
        CancelOcr();
        for (auto& worker : auxiliaryThreads_) if (worker.joinable()) worker.join();
        auxiliaryThreads_.clear();
        while (PeekMessageW(&terminal, hwnd_, kMessageOcrPrepared, kMessageOcrPrepared, PM_REMOVE))
            DispatchMessageW(&terminal);
        settings_.ocrEngine = engineBefore;
        check(!ocrBusy_ && !ocrOverlay_.UsesSplitWorkspace() &&
                currentImage_ == beforeRealOcrImage && pdfRuntime_.PageIndex() == beforeRealOcrPage,
            L"real OCR cancellation retires preparation and preserves PDF presentation");
        fasticc::AppendDiagnosticLog(L"PDF_CALLER_TEST",
            L"realOcrCancel latencyMs=" + std::to_wstring(
                std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - realOcrCancelAt).count()));
        // Fail the first result post at the production transport boundary. The
        // existing owner timer must consume it and launch the queued real page.
        retireExistingPdfJobs();
        pdfRuntime_.ClearPageCache();
        const auto failedPage = pdfRuntime_.PageIndex();
        const auto nextPage = (failedPage + 1u) % pdfRuntime_.Document().PageCount();
        const auto failedWork = pdfRuntime_.BeginPageRequest(failedPage);
        const auto failedTicket = BeginPdfAsyncOperation(fasticc::PdfAsyncKind::PagePreview,
            pdfRuntime_.Document().path, failedWork.operationGeneration);
        check(ArmOwnerCompletionTimer(), L"page delivery arms the existing completion timer");
        RequestPdfPage(nextPage, 4096u, true);
        auto failedPost = std::make_unique<PdfAsyncResult>();
        failedPost->kind = fasticc::PdfAsyncKind::PagePreview;
        failedPost->generation = pdfRuntime_.Generation();
        failedPost->operationGeneration = failedWork.operationGeneration;
        failedPost->ticket = failedTicket;
        failedPost->path = pdfRuntime_.Document().path;
        failedPost->pageIndex = failedPage;
        failedPost->cancelled = true;
        const auto retainedBefore = pdfExportMailbox_.PendingCount();
        check(!PublishPdfPageResult(std::move(failedPost), [](std::uintptr_t) { return false; }) &&
                pdfExportMailbox_.PendingCount() == retainedBefore + 1u && pdfRuntime_.PageBusy(),
            L"failed page post retains its exact result without worker-side busy mutation");
        MaintainOwnerCompletions();
        check(pdfRuntime_.PageRequestGeneration() > failedWork.operationGeneration,
            L"owner fallback drains failed post and launches queued page request");
        for (auto& worker : auxiliaryThreads_) if (worker.joinable()) worker.join();
        auxiliaryThreads_.clear();
        while (PeekMessageW(&terminal, hwnd_, kMessagePdfReady, kMessagePdfReady, PM_REMOVE))
            DispatchMessageW(&terminal);
        MaintainOwnerCompletions();
        check(!pdfRuntime_.PageBusy() && pdfRuntime_.PageIndex() == nextPage,
            L"queued real page renders after failed post and retires busy exactly once");
        const auto staleWork = pdfRuntime_.BeginPageRequest(nextPage);
        const auto currentWork = pdfRuntime_.BeginPageRequest(nextPage);
        HandlePdfPageTerminal(staleWork.operationGeneration);
        check(pdfRuntime_.PageBusy(), L"stale page terminal preserves a newer request");
        RecordPdfPageTerminalFailure(currentWork.operationGeneration);
        RecordPdfPageTerminalFailure(staleWork.operationGeneration);
        MaintainOwnerCompletions();
        check(!pdfRuntime_.PageBusy(), L"latest scalar terminal survives an older failed producer");

        // Deliver a result carrying a valid current document generation but a
        // ticket invalidated by the owner. This invokes the real UI result
        // handler, including its final CanCommit gate, so a late page result
        // cannot replace the live PDF presentation.
        const auto latePath = pdfRuntime_.Document().path;
        const auto lateGeneration = pdfRuntime_.Generation();
        const auto latePage = pdfRuntime_.PageIndex();
        const auto latePageGeneration = pdfRuntime_.PageRequestGeneration();
        const auto lateTicket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::PagePreview, latePath, latePageGeneration);
        const auto beforeLateImage = currentImage_;
        ID2D1Bitmap* const beforeLateBitmap = bitmap_;
        const auto beforeLatePage = pdfRuntime_.PageIndex();
        const auto beforeLatePresentation = presentationSerial_;
        CancelPdfAsyncOperations();
        auto lateResult = std::make_unique<PdfAsyncResult>();
        lateResult->kind = fasticc::PdfAsyncKind::PagePreview;
        lateResult->generation = lateGeneration;
        lateResult->ticket = lateTicket;
        lateResult->operationGeneration = latePageGeneration;
        lateResult->path = latePath;
        lateResult->pageIndex = latePage;
        lateResult->previewEdge = 192u;
        lateResult->image = std::make_shared<DecodedImage>();
        lateResult->image->width = 1u;
        lateResult->image->height = 1u;
        lateResult->image->sourceWidth = 1u;
        lateResult->image->sourceHeight = 1u;
        lateResult->image->srgbPixels = {255u, 0u, 0u, 255u};
        HandlePdfReady(lateResult.release());
        check(currentImage_ == beforeLateImage && bitmap_ == beforeLateBitmap,
            L"late PDF result leaves the current image presentation pointer unchanged");
        check(pdfRuntime_.DocumentActive() && pdfRuntime_.PageIndex() == beforeLatePage,
            L"late PDF result leaves the active document and page unchanged");
        check(presentationSerial_ == beforeLatePresentation,
            L"late PDF result leaves the presentation epoch unchanged");
        if (renderStartedEvent) CloseHandle(renderStartedEvent);
        fasticc::AppendDiagnosticLog(L"PDF_CALLER_TEST",
            L"COMPLETE checks=" + std::to_wstring(checks) +
            L" failures=" + std::to_wstring(failures));
        return failures;
    }

    LRESULT RunControlledPdfShutdownProbe(bool queuedOpen = false) {
        if (!ControlledGuiValidationMode() || !pdfRuntime_.DocumentActive() ||
            !pdfRuntime_.Session() || pdfRuntime_.Document().PageCount() == 0u) return -1;
        wchar_t renderEventName[512]{};
        const DWORD renderEventNameLength = GetEnvironmentVariableW(
            queuedOpen ? L"QIEWER_PDF_TEST_OPEN_POSTED_EVENT" :
                L"QIEWER_PDF_TEST_RENDER_STARTED_EVENT", renderEventName,
            static_cast<DWORD>(std::size(renderEventName)));
        HANDLE renderStartedEvent = nullptr;
        if (renderEventNameLength != 0u && renderEventNameLength < std::size(renderEventName)) {
            renderStartedEvent = OpenEventW(
                SYNCHRONIZE | EVENT_MODIFY_STATE, FALSE, renderEventName);
        }
        if (!renderStartedEvent) {
            if (renderStartedEvent) CloseHandle(renderStartedEvent);
            fasticc::AppendDiagnosticLog(L"PDF_SHUTDOWN_TEST",
                L"FAIL render-start event unavailable");
            return 1;
        }

        // Clear startup navigation/prefetch work before resetting the shared
        // event, so the event observed below belongs to this shutdown probe's
        // single QueuePdfThumbnailBatch request.
        const auto retireExistingPdfJobs = [&]() {
            const auto cancel = [](const auto& token) {
                if (token) token->store(true, std::memory_order_release);
            };
            cancel(pdfRuntime_.OpenCancel());
            cancel(pdfRuntime_.PageCancel());
            cancel(pdfRuntime_.GalleryCancel());
            cancel(pdfRuntime_.TextCancel());
            cancel(pdfRuntime_.PhotoshopCancel());
            cancel(pdfRuntime_.ExportCancel());
            CancelPdfAsyncOperations();
            ReapAuxiliaryThreads();
            for (std::thread& worker : auxiliaryThreads_) {
                if (worker.joinable()) worker.join();
            }
            auxiliaryThreads_.clear();
        };
        retireExistingPdfJobs();
        if (!ResetEvent(renderStartedEvent)) {
            CloseHandle(renderStartedEvent);
            fasticc::AppendDiagnosticLog(L"PDF_SHUTDOWN_TEST",
                L"FAIL render-start event reset failed");
            return 1;
        }

        if (queuedOpen) {
            const std::wstring path = pdfRuntime_.Document().path;
            const std::uint32_t page = pdfRuntime_.PageIndex();
            EnterPdfDocument(path, page);
            // Deliberately do not pump posted messages. The real open producer
            // queues its result while this UI handler retains dispatch, then
            // the real WM_CLOSE destroys the HWND before that result is taken.
            const DWORD wait = WaitForSingleObject(renderStartedEvent, 15000u);
            CloseHandle(renderStartedEvent);
            const auto pending = pdfExportMailbox_.PendingCount();
            fasticc::AppendDiagnosticLog(L"PDF_OPEN_CLOSE_TEST",
                L"posted=" + std::to_wstring(wait == WAIT_OBJECT_0 ? 1 : 0) +
                L" pending=" + std::to_wstring(pending));
            if (wait != WAIT_OBJECT_0) return 1;
            SendMessageW(hwnd_, WM_CLOSE, 0u, 0);
            return 0;
        }

        // Exercise the same gallery production caller used by the real PDF UI,
        // with a request-owned token and a larger render edge so the request
        // remains pending when the host posts WM_CLOSE.
        pdfRuntime_.SetPageSelectionActive(true);
        pdfRuntime_.SetThumbnailBatchBusy(false);
        pdfRuntime_.ResetGalleryCancel();
        ClearPdfThumbnailCache();
        const std::uint32_t page = std::min<std::uint32_t>(
            pdfRuntime_.PageIndex(), pdfRuntime_.Document().PageCount() - 1u);
        QueuePdfThumbnailBatch(std::vector<std::uint32_t>{page}, 2048u);
        const bool queued = pdfRuntime_.ThumbnailBatchBusy();
        CloseHandle(renderStartedEvent);
        fasticc::AppendDiagnosticLog(L"PDF_SHUTDOWN_TEST",
            L"queued=" + std::to_wstring(queued ? 1 : 0) +
            L" page=" + std::to_wstring(page) + L" edge=2048");
        return queued ? 0 : 1;
    }

    LRESULT RunControlledStage3Tests() {
        if (!ControlledGuiValidationMode() || !currentImage_ || files_.empty()) return -1;
        int failures = 0;
        int checks = 0;
        const auto check = [&](bool value, const wchar_t* label) {
            ++checks;
            if (!value) ++failures;
            fasticc::AppendDiagnosticLog(L"STAGE3_TEST",
                std::wstring(value ? L"PASS " : L"FAIL ") + label);
        };
        using Kind = fasticc::OverlayLeaseKind;
        const auto generation = imageLoad_.CurrentGeneration();
        overlayLeaseManager_.CancelAll();
        const auto save = BeginOverlayLease(Kind::UserSaveAction, 100u, L"save");
        for (const auto kind : {Kind::SequenceBuffering, Kind::DirectNativeTest}) {
            for (const HRESULT hr : {S_OK, E_FAIL, HRESULT_FROM_WIN32(ERROR_CANCELLED)}) {
                const auto lease = BeginOverlayLease(kind, generation, L"load");
                auto result = std::make_unique<AsyncLoadResult>();
                result->generation = generation;
                result->path = CurrentSourcePath();
                result->result = hr;
                // Retire real decode ownership, then reject stale content. This
                // tests cleanup even when presentation cannot accept the payload.
                result->contentRevision = contentMutationRevision_ + 1u;
                result->ticket = viewerPipeline_.Begin(fasticc::ViewerPipelineLane::Foreground,
                    ToLower(std::filesystem::path(result->path).lexically_normal().wstring()));
                imageLoad_.BeginForegroundDecode(result->ticket);
                HandleAsyncImageReady(result.release());
                check(!CompleteOverlayLease(lease) && loadStatusOverlayText_ == L"save",
                    L"foreground handler retires its load kind and preserves save");
            }
        }
        const auto newerLoad = BeginOverlayLease(Kind::SequenceBuffering, generation, L"new load");
        auto oldLoad = std::make_unique<AsyncLoadResult>();
        oldLoad->generation = generation - 1u;
        HandleAsyncImageReady(oldLoad.release());
        check(CompleteOverlayLease(newerLoad), L"old load result preserves current lease");
        const auto oldQuality = BeginOverlayLease(Kind::PreviewQuality, 1u, L"old quality");
        const auto newQuality = BeginOverlayLease(Kind::PreviewQuality, 2u, L"new quality");
        auto old = std::make_unique<RecipePreviewAsyncResult>();
        old->lease = oldQuality;
        HandleRecipePreviewReady(old.release());
        check(CompleteOverlayLease(newQuality), L"stale recipe handler cannot clear newer quality lease");
        const auto staleQuality = BeginOverlayLease(Kind::PreviewQuality, 3u, L"stale quality");
        auto stale = std::make_unique<RecipePreviewAsyncResult>();
        stale->lease = staleQuality;
        HandleRecipePreviewReady(stale.release());
        check(!CompleteOverlayLease(staleQuality), L"stale recipe handler releases its exact lease");
        const auto cancelledQuality = BeginOverlayLease(Kind::PreviewQuality, 4u, L"cancel quality");
        InterruptRecipePreviewIo();
        check(!CompleteOverlayLease(cancelledQuality), L"cancel without result releases quality");
        const auto pendingQuality = BeginOverlayLease(Kind::PreviewQuality, 5u, L"pending quality");
        pendingRecipePreviewResult_ = std::make_unique<RecipePreviewAsyncResult>();
        pendingRecipePreviewResult_->lease = pendingQuality;
        CancelPendingFullResolutionCommit();
        check(!CompleteOverlayLease(pendingQuality) && loadStatusOverlayText_ == L"save",
            L"cancel pending stable commit retires quality but preserves save");
        CompleteOverlayLease(save);
        const auto previewBehindSave = BeginOverlayLease(Kind::PreviewQuality, 6u, L"preview survives");
        auto saveCompletion = std::make_unique<RecipeSaveAsyncResult>();
        saveCompletion->sourcePath = L"controlled-completion-accounting";
        const auto completionAuthority = recipeSave_.BeginSubmission(saveCompletion->sourcePath, 906u);
        saveCompletion->generation = completionAuthority.generation;
        saveCompletion->recipeRevision = 906u;
        // Register and retire the fixture request without starting a worker or
        // claiming a disk save. A duplicate completion still refreshes the
        // aggregate overlay, but cannot enter the user-facing save failure path.
        recipeSave_.EnqueueLatest(std::move(saveCompletion),
            [](const std::wstring& x, const std::wstring& y) { return SamePath(x, y); });
        UpdateAggregateRecipeSaveOverlay(recipeSave_.PendingCount(), L"aggregate save");
        check(loadStatusOverlayText_ == L"aggregate save", L"aggregate save takes priority over quality");
        auto accountedCompletion = recipeSave_.WaitTakeNext();
        const auto fixtureAccounting = recipeSave_.AccountCompletion(accountedCompletion->sourcePath,
            accountedCompletion->generation, accountedCompletion->recipeRevision);
        check(fixtureAccounting.accounted && fixtureAccounting.remaining == 0u,
            L"fixture completion retires its submitted request");
        HandleRecipeSaveReady(accountedCompletion.release());
        check(loadStatusOverlayText_ == L"preview survives", L"duplicate save completion reveals active quality");
        CompleteOverlayLease(previewBehindSave);
        const auto sequenceTerminal = BeginOverlayLease(Kind::PreviewQuality, 7u, L"terminal quality");
        SendMessageW(hwnd_, kMessageRecipePreviewReady, static_cast<WPARAM>(sequenceTerminal.sequence), 0);
        check(!CompleteOverlayLease(sequenceTerminal), L"no-payload terminal dispatch releases exact quality");

        const auto originalSettings = settings_;
        const auto sourceImage = currentImage_;
        const auto sourcePath = CurrentSourcePath();
        const auto root = std::filesystem::path(sourcePath).parent_path();
        const std::wstring a = (root / L"A.png").wstring();
        const std::wstring b = (root / L"B.png").wstring();
        const std::wstring c = (root / L"C.png").wstring();
        settings_.uiAnimations = false;
        normalThumbnailBrowseOverrideActive_ = true;
        normalThumbnailBrowseFiles_ = {a, b, c};
        normalThumbnailBrowseFolders_.clear();
        normalThumbnailBrowseCommittedDirectory_ = root.wstring();
        folderBrowse_.ThumbnailFilter() = {};
        folderBrowse_.SetThumbnailSort(fasticc::ThumbnailSortMode::NameAscending);
        normalThumbnailRecursiveSearchActive_ = normalThumbnailRecursiveSearchPending_ = false;
        thumbnailCustomFilterExpression_.clear();
        InvalidateNormalThumbnailBrowserCandidateCache();
        SetWorkspaceMode(WorkspaceMode::Normal);
        normalThumbnailBrowserState_.Reset(true);
        normalThumbnailBrowserState_.visible = true;
        imageCache_.SetViewportPrefetchPaused(false);
        controlledStage3CapturePrefetch_ = true;
        QueueNormalThumbnailBrowserPrefetch();
        const auto normalPaths = controlledStage3PrefetchPaths_;
        check(normalPaths.size() == 3u, L"normal production prefetch consumes candidate provider");
        SetNormalThumbnailSingleSelection(0u);
        ToggleNormalThumbnailSelection(1u);
        const auto normalSelection = normalThumbnailSelection_;
        ExtendNormalThumbnailSelection(2u);
        const auto normalRange = normalThumbnailSelection_;
        const auto normalLayout = BuildNormalThumbnailBrowserLayout(NormalThumbnailBrowserGridRect(), 3u);
        const auto normalCell = CompareEmptyPickerCellRect(normalLayout, 1u);
        normalThumbnailFilterExpanded_ = normalThumbnailSortExpanded_ = false;
        HandleNormalThumbnailBrowserClick(static_cast<int>((normalCell.left + normalCell.right) / 2),
            static_cast<int>((normalCell.top + normalCell.bottom) / 2));
        check(normalThumbnailSelection_ == std::vector<std::wstring>{b},
            L"Normal production hit test and click select the intended card");
        const auto center = [](const D2D1_RECT_F& rect) {
            return POINT{static_cast<LONG>((rect.left + rect.right) / 2),
                static_cast<LONG>((rect.top + rect.bottom) / 2)};
        };
        const auto normalChrome = BuildNormalThumbnailBrowserChromeLayout();
        auto point = center(normalChrome.filterButton);
        HandleNormalThumbnailBrowserClick(point.x, point.y);
        check(normalThumbnailFilterExpanded_ && thumbnailChromeActiveComparePane_ == -1,
            L"Normal chrome filter click retains Normal ownership");
        point = center(normalChrome.sortButton);
        HandleNormalThumbnailBrowserClick(point.x, point.y);
        check(normalThumbnailSortExpanded_ && !normalThumbnailFilterExpanded_,
            L"Normal chrome sort replaces its own popup");
        CloseThumbnailPopupPanels(false);
        // The current source uses the real Normal open/close handoff without
        // requiring asynchronous navigation to another fixture mid-suite.
        OpenNormalThumbnailBrowserItem(0u);
        check(normalThumbnailBrowserState_.closing &&
            SamePath(normalThumbnailBrowserState_.selectedPath, a),
            L"Normal production open transitions its selected source");
        normalThumbnailBrowserState_.Reset(true);
        SetWorkspaceMode(WorkspaceMode::Compare);
        // Compare intentionally excludes its Original path. Give both callers
        // the same A/B/C candidate set without changing that production policy.
        compareSession_.CommitPaneFilePreview(0u, (root / L"Original.png").wstring(), sourceImage, 0u, false);
        compareSession_.CommitPaneFilePreview(1u, b, sourceImage, 0u, false);
        compareSession_.SetActivePane(1);
        const auto leftRole = CompareRoleIndex(CompareRoleAtPane(0));
        const auto rightRole = CompareRoleIndex(CompareRoleAtPane(1));
        compareThumbnailBrowserStates_[leftRole].Reset(true);
        compareThumbnailBrowserStates_[rightRole].Reset(true);
        compareThumbnailBrowserStates_[leftRole].visible = true;
        compareThumbnailBrowserStates_[rightRole].visible = true;
        LayoutToolbarButtons();
        QueueCompareEmptyPickerPrefetch(1);
        check(controlledStage3PrefetchPaths_ == normalPaths,
            L"Compare production prefetch shares Normal candidate paths");
        SetCompareThumbnailSingleSelection(1, 0u);
        ToggleCompareThumbnailSelection(1, 1u);
        check(normalThumbnailSelection_ == normalSelection, L"both selection callers agree on toggle");
        ExtendCompareThumbnailSelection(1, 2u);
        check(normalThumbnailSelection_ == normalRange, L"both selection callers agree on range");
        const auto compareLayout = BuildCompareEmptyPickerLayout(1, CompareThumbnailBrowserGridRect(1), 3u);
        const auto compareCell = CompareEmptyPickerCellRect(compareLayout, 1u);
        std::wstring clickTarget;
        HitCompareEmptyPicker(1, static_cast<int>((compareCell.left + compareCell.right) / 2),
            static_cast<int>((compareCell.top + compareCell.bottom) / 2), clickTarget);
        check(normalThumbnailSelection_ == std::vector<std::wstring>{b} && clickTarget.empty(),
            L"Compare production single click selects without replacing another pane");
        const auto compareChrome = BuildCompareThumbnailBrowserChromeLayout(1);
        point = center(compareChrome.filterButton);
        HitCompareEmptyPicker(1, point.x, point.y, clickTarget);
        check(normalThumbnailFilterExpanded_ && thumbnailChromeActiveComparePane_ == 1,
            L"Compare chrome filter click retains its pane ownership");
        point = center(compareChrome.sortButton);
        HitCompareEmptyPicker(1, point.x, point.y, clickTarget);
        check(normalThumbnailSortExpanded_ && !normalThumbnailFilterExpanded_ &&
            thumbnailChromeActiveComparePane_ == 1,
            L"Compare chrome sort replaces popup within the target pane");
        CloseThumbnailPopupPanels(false);
        folderBrowse_.ThumbnailFilter().filenameQuery = L"C.png";
        InvalidateNormalThumbnailBrowserCandidateCache();
        QueueCompareEmptyPickerPrefetch(1);
        check(controlledStage3PrefetchPaths_ == std::vector<std::wstring>{c},
            L"Compare production prefetch applies shared search filter");
        folderBrowse_.ThumbnailFilter().filenameQuery.clear();
        folderBrowse_.SetThumbnailSort(fasticc::ThumbnailSortMode::NameDescending);
        InvalidateNormalThumbnailBrowserCandidateCache();
        QueueCompareEmptyPickerPrefetch(1);
        const auto descendingPaths = controlledStage3PrefetchPaths_;
        check(descendingPaths == std::vector<std::wstring>({c, b, a}),
            L"Compare production prefetch applies owner sort");
        folderBrowse_.SetThumbnailSort(fasticc::ThumbnailSortMode::NameAscending);
        InvalidateNormalThumbnailBrowserCandidateCache();
        const auto leftPath = compareSession_.PanePath()[CompareStorageIndexForPane(0)];
        const auto target = OpenCompareThumbnailBrowserItem(1, 2u);
        check(target.has_value() && SamePath(*target, c) &&
            SamePath(compareSession_.PanePath()[CompareStorageIndexForPane(0)], leftPath) &&
            !compareThumbnailBrowserStates_[leftRole].closing &&
            compareThumbnailBrowserStates_[rightRole].closing,
            L"Compare open selects target and closes only its pane transition");
        controlledStage3CapturePrefetch_ = false;
        compareThumbnailBrowserStates_[leftRole].Reset(true);
        compareThumbnailBrowserStates_[rightRole].Reset(true);
        SetWorkspaceMode(WorkspaceMode::Normal);
        normalThumbnailBrowserState_.visible = true;
        controlledStage3CapturePrefetch_ = true;
        folderBrowse_.ThumbnailFilter().filenameQuery = L"C.png";
        InvalidateNormalThumbnailBrowserCandidateCache();
        QueueNormalThumbnailBrowserPrefetch();
        check(controlledStage3PrefetchPaths_ == std::vector<std::wstring>{c},
            L"Normal production prefetch applies shared search filter");
        folderBrowse_.ThumbnailFilter().filenameQuery.clear();
        folderBrowse_.SetThumbnailSort(fasticc::ThumbnailSortMode::NameDescending);
        InvalidateNormalThumbnailBrowserCandidateCache();
        QueueNormalThumbnailBrowserPrefetch();
        check(controlledStage3PrefetchPaths_ == descendingPaths,
            L"Normal and Compare retain the same sort authority");

        // C4 caller coverage: scroll, history and refresh must travel through
        // the production Normal/Compare browser entry points. These checks use
        // the same candidate provider, click handlers and FolderScan result
        // handler as the running app; no second browser/controller is created.
        std::vector<std::wstring> c4LongPaths;
        c4LongPaths.reserve(96u);
        for (std::size_t index = 0u; index < 96u; ++index) {
            c4LongPaths.push_back((root / (std::wstring(L"C4-scroll-") +
                std::to_wstring(index) + L".png")).wstring());
        }
        normalThumbnailBrowseOverrideActive_ = true;
        normalThumbnailBrowseFiles_ = c4LongPaths;
        normalThumbnailBrowseFolders_.clear();
        normalThumbnailBrowseCommittedDirectory_ = root.wstring();
        folderBrowse_.ThumbnailFilter() = {};
        folderBrowse_.SetThumbnailSort(fasticc::ThumbnailSortMode::NameAscending);
        InvalidateNormalThumbnailBrowserCandidateCache();
        SetWorkspaceMode(WorkspaceMode::Normal);
        normalThumbnailBrowserState_.Reset(true);
        normalThumbnailBrowserState_.visible = true;
        normalThumbnailBrowserState_.closing = false;
        normalThumbnailSelection_.clear();
        normalThumbnailSelectionAnchor_.reset();
        controlledStage3CapturePrefetch_ = true;
        QueueNormalThumbnailBrowserPrefetch();
        const auto normalPrefetchAtTop = controlledStage3PrefetchPaths_;
        const auto normalScrollGrid = NormalThumbnailBrowserGridRect();
        const POINT normalScrollPoint{
            static_cast<LONG>((normalScrollGrid.left + normalScrollGrid.right) * 0.5f),
            static_cast<LONG>((normalScrollGrid.top + normalScrollGrid.bottom) * 0.5f)};
        const auto normalScrollLayout = BuildNormalThumbnailBrowserLayout(
            normalScrollGrid, NormalThumbnailBrowserDisplayItemCount());
        check(normalScrollLayout.totalRows > normalScrollLayout.visibleRows,
            L"Normal production grid exposes a scrollable candidate range");
        const bool normalWheelHandled = HandleNormalThumbnailBrowserWheel(
            normalScrollPoint.x, normalScrollPoint.y, static_cast<short>(-WHEEL_DELTA));
        check(normalWheelHandled && normalThumbnailBrowserState_.scrollRow > 0 &&
            controlledStage3PrefetchPaths_ != normalPrefetchAtTop,
            L"Normal production wheel scroll updates row and visible prefetch");

        SetWorkspaceMode(WorkspaceMode::Compare);
        compareSession_.CommitPaneFilePreview(0u, c4LongPaths[0], sourceImage, 0u, false);
        compareSession_.CommitPaneFilePreview(1u, c4LongPaths[1], sourceImage, 0u, false);
        compareSession_.SetActivePane(1);
        const auto compareLeftRole = CompareRoleIndex(CompareRoleAtPane(0));
        const auto compareRightRole = CompareRoleIndex(CompareRoleAtPane(1));
        compareThumbnailBrowserStates_[compareLeftRole].Reset(true);
        compareThumbnailBrowserStates_[compareRightRole].Reset(true);
        compareThumbnailBrowserStates_[compareLeftRole].visible = true;
        compareThumbnailBrowserStates_[compareRightRole].visible = true;
        compareThumbnailBrowserStates_[compareLeftRole].closing = false;
        compareThumbnailBrowserStates_[compareRightRole].closing = false;
        LayoutToolbarButtons();
        QueueCompareEmptyPickerPrefetch(1);
        const auto comparePrefetchAtTop = controlledStage3PrefetchPaths_;
        const auto compareScrollGrid = CompareThumbnailBrowserGridRect(1);
        const POINT compareScrollPoint{
            static_cast<LONG>((compareScrollGrid.left + compareScrollGrid.right) * 0.5f),
            static_cast<LONG>((compareScrollGrid.top + compareScrollGrid.bottom) * 0.5f)};
        const auto compareScrollLayout = BuildCompareEmptyPickerLayout(
            1, compareScrollGrid,
            ThumbnailBrowserChildFolders().size() + CompareEmptyPickerCandidateIndices(1).size());
        check(compareScrollLayout.totalRows > compareScrollLayout.visibleRows,
            L"Compare production grid exposes a scrollable candidate range");
        const bool compareWheelHandled = HandleCompareEmptyPickerWheel(
            compareScrollPoint.x, compareScrollPoint.y, static_cast<short>(-WHEEL_DELTA));
        check(compareWheelHandled && compareThumbnailBrowserStates_[compareRightRole].scrollRow > 0 &&
            controlledStage3PrefetchPaths_ != comparePrefetchAtTop,
            L"Compare production wheel scroll updates target pane row and prefetch");

        // Feed a current, owning thumbnail-only result to the existing UI
        // handler after each real caller queues navigation/refresh. Replacing
        // the ticket here makes late worker output stale while preserving the
        // production generation and path checks exercised by the handler.
        const auto deliverC4ThumbnailResult = [&](bool refresh,
                                                   const std::vector<std::wstring>& files) {
            const std::uint64_t generation = folderBrowse_.CurrentScanGeneration();
            const std::wstring requestedPath = folderBrowse_.PendingFolderPath();
            check(generation != 0u && !requestedPath.empty(),
                refresh ? L"refresh caller owns a pending thumbnail scan"
                        : L"history caller owns a pending thumbnail scan");
            if (generation == 0u || requestedPath.empty()) return;
            folderBrowse_.CancelScanAuthority();
            const auto ticket = folderBrowse_.BeginScanAuthority(ToLower(
                std::filesystem::path(requestedPath).lexically_normal().wstring()));
            folderBrowse_.SetPendingFolderPath(requestedPath);
            folderBrowse_.SetFolderScanPending(true);
            auto result = std::make_unique<FolderScanAsyncResult>();
            result->generation = generation;
            result->ticket = ticket;
            result->refresh = refresh;
            result->thumbnailOnly = true;
            result->snapshot.requestedPath = requestedPath;
            result->snapshot.scanSucceeded = true;
            result->snapshot.currentIndex = 0u;
            result->snapshot.files = files;
            HandleFolderScanReady(result.release());
        };

        const auto logC4Restore = [&](const wchar_t* label) {
            const std::wstring committed = ThumbnailCommittedDirectory();
            const int restoredNormal = RestoredThumbnailScrollRow(committed);
            const int restoredLeft = RestoredThumbnailScrollRow(committed, compareLeftRole);
            const int restoredRight = RestoredThumbnailScrollRow(committed, compareRightRole);
            fasticc::AppendDiagnosticLog(L"STAGE3_TEST",
                std::wstring(L"C4_DIAG ") + std::wstring(label) +
                L" committed=" + committed +
                L" actualNormal=" + std::to_wstring(normalThumbnailBrowserState_.scrollRow) +
                L" restoredNormal=" + std::to_wstring(restoredNormal) +
                L" actualLeft=" + std::to_wstring(compareThumbnailBrowserStates_[compareLeftRole].scrollRow) +
                L" restoredLeft=" + std::to_wstring(restoredLeft) +
                L" actualRight=" + std::to_wstring(compareThumbnailBrowserStates_[compareRightRole].scrollRow) +
                L" restoredRight=" + std::to_wstring(restoredRight) +
                L" files=" + std::to_wstring(normalThumbnailBrowseFiles_.size()) +
                L" pending=" + (folderBrowse_.FolderScanPending() ? L"1" : L"0") +
                L" refresh=" + (folderBrowse_.FolderRefreshInProgress() ? L"1" : L"0"));
        };

        const std::wstring c4HistoryA = (root / L"C4-history-A").wstring();
        const std::wstring c4HistoryB = (root / L"C4-history-B").wstring();
        folderBrowse_.NavigateThumbnailDirectory(c4HistoryA, true);
        folderBrowse_.NavigateThumbnailDirectory(c4HistoryB, true);
        normalThumbnailBrowseCommittedDirectory_ = c4HistoryA;
        normalThumbnailBrowserState_.scrollRow = 1;
        compareThumbnailBrowserStates_[compareLeftRole].scrollRow = 1;
        compareThumbnailBrowserStates_[compareRightRole].scrollRow = 1;
        RememberThumbnailDirectoryScrollPosition();
        normalThumbnailBrowseCommittedDirectory_ = c4HistoryB;
        normalThumbnailBrowserState_.scrollRow = 3;
        compareThumbnailBrowserStates_[compareLeftRole].scrollRow = 3;
        compareThumbnailBrowserStates_[compareRightRole].scrollRow = 3;
        RememberThumbnailDirectoryScrollPosition();

        SetWorkspaceMode(WorkspaceMode::Normal);
        normalThumbnailBrowserState_.visible = true;
        normalThumbnailBrowserState_.closing = false;
        normalThumbnailSelection_ = {c4LongPaths[2]};
        normalThumbnailSelectionAnchor_ = 2u;
        const auto normalBackChrome = BuildNormalThumbnailBrowserChromeLayout();
        const auto normalBackPoint = center(normalBackChrome.backButton);
        const bool normalBackHandled = HandleNormalThumbnailBrowserClick(
            normalBackPoint.x, normalBackPoint.y);
        check(normalBackHandled && SamePath(folderBrowse_.ThumbnailDirectory(), c4HistoryA) &&
            normalThumbnailSelection_.empty() && normalThumbnailBrowserState_.scrollRow == 3,
            L"Normal production history Back changes folder and clears selection");
        deliverC4ThumbnailResult(false, c4LongPaths);
        check(SamePath(normalThumbnailBrowseCommittedDirectory_, c4HistoryA) &&
            normalThumbnailBrowserState_.scrollRow == 1 && !folderBrowse_.FolderScanPending(),
            L"Normal history result commits folder and restores its scroll row");

        normalThumbnailSelection_ = {c4LongPaths[3]};
        normalThumbnailSelectionAnchor_ = 3u;
        const auto normalForwardChrome = BuildNormalThumbnailBrowserChromeLayout();
        const auto normalForwardPoint = center(normalForwardChrome.forwardButton);
        const bool normalForwardHandled = HandleNormalThumbnailBrowserClick(
            normalForwardPoint.x, normalForwardPoint.y);
        check(normalForwardHandled && SamePath(folderBrowse_.ThumbnailDirectory(), c4HistoryB) &&
            normalThumbnailSelection_.empty(),
            L"Normal production history Forward returns to the replacement directory");
        deliverC4ThumbnailResult(false, c4LongPaths);
        check(SamePath(normalThumbnailBrowseCommittedDirectory_, c4HistoryB) &&
            normalThumbnailBrowserState_.scrollRow == 3,
            L"Normal forward result restores the remembered replacement scroll row");

        SetWorkspaceMode(WorkspaceMode::Compare);
        compareThumbnailBrowserStates_[compareLeftRole].visible = true;
        compareThumbnailBrowserStates_[compareRightRole].visible = true;
        compareThumbnailBrowserStates_[compareLeftRole].closing = false;
        compareThumbnailBrowserStates_[compareRightRole].closing = false;
        compareSession_.SetActivePane(1);
        // SetWorkspaceMode intentionally resets the outgoing mode's transient
        // browser state. Re-seed both authorities after crossing that boundary
        // so these compare caller checks exercise the real A/B restore maps,
        // rather than asserting persistence of a state the production boundary
        // explicitly discarded.
        normalThumbnailBrowseCommittedDirectory_ = c4HistoryA;
        normalThumbnailBrowserState_.scrollRow = 1;
        compareThumbnailBrowserStates_[compareLeftRole].scrollRow = 1;
        compareThumbnailBrowserStates_[compareRightRole].scrollRow = 1;
        RememberThumbnailDirectoryScrollPosition();
        normalThumbnailBrowseCommittedDirectory_ = c4HistoryB;
        normalThumbnailBrowserState_.scrollRow = 3;
        compareThumbnailBrowserStates_[compareLeftRole].scrollRow = 3;
        compareThumbnailBrowserStates_[compareRightRole].scrollRow = 3;
        RememberThumbnailDirectoryScrollPosition();
        normalThumbnailSelection_ = {c4LongPaths[4]};
        normalThumbnailSelectionAnchor_ = 4u;
        std::wstring compareHistoryPath;
        const auto compareBackChrome = BuildCompareThumbnailBrowserChromeLayout(1);
        const auto compareBackPoint = center(compareBackChrome.backButton);
        const bool compareBackHandled = HitCompareEmptyPicker(
            1, compareBackPoint.x, compareBackPoint.y, compareHistoryPath);
        check(compareBackHandled && compareHistoryPath.empty() &&
            SamePath(folderBrowse_.ThumbnailDirectory(), c4HistoryA) &&
            normalThumbnailSelection_.empty(),
            L"Compare production history Back changes folder without pane replacement");
        deliverC4ThumbnailResult(false, c4LongPaths);
        logC4Restore(L"compare-history");
        check(SamePath(normalThumbnailBrowseCommittedDirectory_, c4HistoryA) &&
            compareThumbnailBrowserStates_[compareLeftRole].scrollRow == 1 &&
            compareThumbnailBrowserStates_[compareRightRole].scrollRow == 1,
            L"Compare history result restores both pane scroll rows");

        normalThumbnailSelection_ = {c4LongPaths[5]};
        normalThumbnailSelectionAnchor_ = 5u;
        const auto compareForwardChrome = BuildCompareThumbnailBrowserChromeLayout(1);
        const auto compareForwardPoint = center(compareForwardChrome.forwardButton);
        const bool compareForwardHandled = HitCompareEmptyPicker(
            1, compareForwardPoint.x, compareForwardPoint.y, compareHistoryPath);
        check(compareForwardHandled && compareHistoryPath.empty() &&
            SamePath(folderBrowse_.ThumbnailDirectory(), c4HistoryB) &&
            normalThumbnailSelection_.empty(),
            L"Compare production history Forward returns to the replacement directory");
        deliverC4ThumbnailResult(false, c4LongPaths);
        logC4Restore(L"compare-forward");
        check(SamePath(normalThumbnailBrowseCommittedDirectory_, c4HistoryB) &&
            compareThumbnailBrowserStates_[compareLeftRole].scrollRow == 3 &&
            compareThumbnailBrowserStates_[compareRightRole].scrollRow == 3,
            L"Compare forward result restores both pane replacement scroll rows");

        // Refresh is a replacement of the current folder snapshot, not a new
        // navigation. Verify both callers retain the committed wall and that
        // the result handler updates the candidate list without changing pane
        // ownership.
        std::vector<std::wstring> c4RefreshedPaths;
        c4RefreshedPaths.reserve(c4LongPaths.size() + 1u);
        for (std::size_t index = 0u; index < c4LongPaths.size(); ++index)
            if ((index % 2u) == 0u || index >= 16u) c4RefreshedPaths.push_back(c4LongPaths[index]);
        c4RefreshedPaths.push_back((root / L"C4-refresh-added.png").wstring());
        SetWorkspaceMode(WorkspaceMode::Normal);
        normalThumbnailBrowserState_.visible = true;
        normalThumbnailBrowserState_.closing = false;
        normalThumbnailBrowseCommittedDirectory_ = c4HistoryB;
        normalThumbnailBrowserState_.scrollRow = 3;
        const auto normalRefreshChrome = BuildNormalThumbnailBrowserChromeLayout();
        const auto normalRefreshPoint = center(normalRefreshChrome.refreshButton);
        const bool normalRefreshHandled = HandleNormalThumbnailBrowserClick(
            normalRefreshPoint.x, normalRefreshPoint.y);
        check(normalRefreshHandled && folderBrowse_.FolderScanPending() &&
            SamePath(std::filesystem::path(folderBrowse_.PendingFolderPath()).parent_path().wstring(), c4HistoryB) &&
            SamePath(normalThumbnailBrowseCommittedDirectory_, c4HistoryB),
            L"Normal production refresh keeps the committed directory while pending");
        folderBrowse_.SetFolderRefreshInProgress(true);
        deliverC4ThumbnailResult(true, c4RefreshedPaths);
        logC4Restore(L"normal-refresh");
        check(normalThumbnailBrowseFiles_ == c4RefreshedPaths &&
            SamePath(normalThumbnailBrowseCommittedDirectory_, c4HistoryB) &&
            normalThumbnailBrowserState_.scrollRow == 3 &&
            !folderBrowse_.FolderRefreshInProgress(),
            L"Normal refresh result replaces candidates and preserves scroll");

        SetWorkspaceMode(WorkspaceMode::Compare);
        compareThumbnailBrowserStates_[compareLeftRole].visible = true;
        compareThumbnailBrowserStates_[compareRightRole].visible = true;
        compareThumbnailBrowserStates_[compareLeftRole].closing = false;
        compareThumbnailBrowserStates_[compareRightRole].closing = false;
        const std::wstring compareLeftBeforeRefresh =
            compareSession_.PanePath()[CompareStorageIndexForPane(0)];
        const std::wstring compareRightBeforeRefresh =
            compareSession_.PanePath()[CompareStorageIndexForPane(1)];
        const auto compareRefreshChrome = BuildCompareThumbnailBrowserChromeLayout(1);
        const auto compareRefreshPoint = center(compareRefreshChrome.refreshButton);
        const bool compareRefreshHandled = HitCompareEmptyPicker(
            1, compareRefreshPoint.x, compareRefreshPoint.y, compareHistoryPath);
        check(compareRefreshHandled && compareHistoryPath.empty() && folderBrowse_.FolderScanPending() &&
            SamePath(std::filesystem::path(folderBrowse_.PendingFolderPath()).parent_path().wstring(), c4HistoryB),
            L"Compare production refresh keeps the shared directory while pending");
        folderBrowse_.SetFolderRefreshInProgress(true);
        deliverC4ThumbnailResult(true, c4LongPaths);
        logC4Restore(L"compare-refresh");
        check(SamePath(compareSession_.PanePath()[CompareStorageIndexForPane(0)], compareLeftBeforeRefresh) &&
            SamePath(compareSession_.PanePath()[CompareStorageIndexForPane(1)], compareRightBeforeRefresh) &&
            compareThumbnailBrowserStates_[compareLeftRole].scrollRow == 3 &&
            compareThumbnailBrowserStates_[compareRightRole].scrollRow == 3 &&
            !folderBrowse_.FolderRefreshInProgress(),
            L"Compare refresh replaces candidates without crossing pane ownership");

        folderBrowse_.SetFolderScanPending(false);
        folderBrowse_.SetFolderRefreshInProgress(false);
        folderBrowse_.CancelScanAuthority();
        folderBrowse_.SetThumbnailSort(fasticc::ThumbnailSortMode::NameAscending);
        controlledStage3CapturePrefetch_ = false;
        SetWorkspaceMode(WorkspaceMode::Normal);
        normalThumbnailBrowserState_.Reset(true);
        normalThumbnailBrowseOverrideActive_ = false;
        normalThumbnailBrowseFiles_.clear();
        InvalidateNormalThumbnailBrowserCandidateCache();
        settings_ = originalSettings;
        normalThumbnailSelection_.clear();
        normalThumbnailSelectionAnchor_.reset();
        check(RunControlledEditSessionTests() == 0, L"production quick edit session regressions");
        check(RunControlledCacheBudgetTests() == 0, L"production settings/cache budget regressions");
        fasticc::AppendDiagnosticLog(L"STAGE3_TEST", L"COMPLETE checks=" +
            std::to_wstring(checks) + L" failures=" + std::to_wstring(failures));
        return failures;
    }
