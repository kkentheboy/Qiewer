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
            while (auto result = pdfExportMailbox_.TakeOldest())
                HandlePdfReady(result.release());
            for (auto& result : TakePdfMailboxAdmissionFallbacks())
                if (result) HandlePdfReady(result.release());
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
        const auto waitForPdfMailboxAfter = [&](std::size_t baseline, ULONGLONG timeoutMs = 15000u) {
            const ULONGLONG deadline = GetTickCount64() + timeoutMs;
            while (pdfExportMailbox_.PendingCount() <= baseline && GetTickCount64() < deadline)
                Sleep(10u);
            return pdfExportMailbox_.PendingCount() > baseline;
        };
        const auto pdfPostFailed = [](std::uintptr_t) { return false; };
        const auto pdfPostQueuedButNotDispatched = [](std::uintptr_t) { return true; };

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

        // The owner timer, rather than a worker-side terminal scalar, consumes
        // a retained gallery result after PostMessage reports failure.
        retireExistingPdfJobs();
        pdfRuntime_.SetPageSelectionActive(true);
        pdfRuntime_.SetThumbnailBatchBusy(false);
        pdfRuntime_.ResetGalleryCancel();
        ClearPdfThumbnailCache();
        const auto failedGalleryPage = pdfRuntime_.PageIndex();
        if (renderStartedEvent) ResetEvent(renderStartedEvent);
        const auto failedGalleryMailboxBefore = pdfExportMailbox_.PendingCount();
        QueuePdfThumbnailBatch({failedGalleryPage}, 1920u, pdfPostFailed);
        const bool failedGalleryEntered = pdfRuntime_.ThumbnailBatchBusy() && waitForRenderStart();
        const bool failedGalleryRetained = failedGalleryEntered &&
            waitForPdfMailboxAfter(failedGalleryMailboxBefore);
        check(failedGalleryRetained && pdfRuntime_.ThumbnailBatchBusy() &&
                !PdfMailboxAdmissionFallbackPending(),
            L"gallery failed post retains result without a scalar terminal notification");
        MaintainOwnerCompletions();
        check(!pdfRuntime_.ThumbnailBatchBusy() &&
                pdfExportMailbox_.PendingCount() == failedGalleryMailboxBefore,
            L"owner timer consumes the failed-post gallery result and clears its exact busy state");

        // Cancellation may clear gallery busy state before its producer has
        // finished the failed-post handoff. Keep the owner timer alive until
        // that producer has published and the stale result has been consumed.
        retireExistingPdfJobs();
        pdfRuntime_.SetThumbnailBatchBusy(false);
        pdfRuntime_.ResetGalleryCancel();
        ClearPdfThumbnailCache();
        HANDLE galleryPostEntered = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        HANDLE releaseGalleryPost = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        const auto canceledGalleryMailboxBefore = pdfExportMailbox_.PendingCount();
        if (galleryPostEntered && releaseGalleryPost) {
            QueuePdfThumbnailBatch({failedGalleryPage}, 1920u,
                [galleryPostEntered, releaseGalleryPost](std::uintptr_t) {
                    SetEvent(galleryPostEntered);
                    WaitForSingleObject(releaseGalleryPost, 15000u);
                    return false;
                });
            const bool galleryPostHeld = WaitForSingleObject(galleryPostEntered, 15000u) == WAIT_OBJECT_0;
            if (galleryPostHeld) {
                const auto canceledGalleryToken = pdfRuntime_.GalleryCancel();
                pdfRuntime_.CancelGalleryOperation();
                pdfRuntime_.AdvanceGalleryGeneration();
                pdfRuntime_.SetThumbnailBatchBusy(false);
                const bool producerInFlight =
                    pdfCompletionProducersInFlight_.load(std::memory_order_acquire) != 0u;
                const bool timerPredicateActive = producerInFlight &&
                    ownerCompletionTimerArmed_ && OwnerCompletionTransportActive();
                check(canceledGalleryToken && canceledGalleryToken->load(std::memory_order_acquire) &&
                        !pdfRuntime_.ThumbnailBatchBusy() && producerInFlight && timerPredicateActive,
                    L"canceled gallery keeps the owner timer active while its producer is unfinished");
            } else {
                check(false, L"canceled gallery producer reached the held failed-post seam");
            }
            SetEvent(releaseGalleryPost);
            const bool canceledGalleryRetained = galleryPostHeld &&
                waitForPdfMailboxAfter(canceledGalleryMailboxBefore);
            for (std::thread& worker : auxiliaryThreads_) {
                if (worker.joinable()) worker.join();
            }
            auxiliaryThreads_.clear();
            MaintainOwnerCompletions();
            check(canceledGalleryRetained && !pdfRuntime_.ThumbnailBatchBusy() &&
                    pdfExportMailbox_.PendingCount() == canceledGalleryMailboxBefore &&
                    !PdfMailboxAdmissionFallbackPending() &&
                    pdfCompletionProducersInFlight_.load(std::memory_order_acquire) == 0u,
                L"owner timer consumes a canceled gallery producer's late failed-post result");
        } else {
            check(false, L"canceled gallery timer regression created its handoff events");
            if (releaseGalleryPost) SetEvent(releaseGalleryPost);
        }
        if (galleryPostEntered) CloseHandle(galleryPostEntered);
        if (releaseGalleryPost) CloseHandle(releaseGalleryPost);

        // The same production entry remains usable after that failed handoff.
        pdfRuntime_.ResetGalleryCancel();
        ClearPdfThumbnailCache();
        if (renderStartedEvent) ResetEvent(renderStartedEvent);
        const auto retryGalleryMailboxBefore = pdfExportMailbox_.PendingCount();
        QueuePdfThumbnailBatch({failedGalleryPage}, 1920u, pdfPostQueuedButNotDispatched);
        // The production backend may reuse a cached page raster without
        // signaling a new render-start event. Admission and the retained owner
        // result are the behavior under test for this successful-post retry.
        const bool retryGalleryQueued = pdfRuntime_.ThumbnailBatchBusy();
        const bool retryGalleryRetained = retryGalleryQueued &&
            waitForPdfMailboxAfter(retryGalleryMailboxBefore);
        MaintainOwnerCompletions();
        check(retryGalleryRetained && !pdfRuntime_.ThumbnailBatchBusy() &&
                pdfExportMailbox_.PendingCount() == retryGalleryMailboxBefore,
            L"gallery retry completes when a successful post is never dispatched");

        // An older gallery ticket and a current ticket with a mismatched path
        // cannot finish the newer operation. Only the exact current result can.
        pdfRuntime_.SetThumbnailBatchBusy(true);
        const auto oldGalleryGeneration = pdfRuntime_.GalleryGeneration();
        const auto oldGalleryTicket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::ThumbnailBatch, pdfRuntime_.Document().path, oldGalleryGeneration);
        pdfRuntime_.CancelGalleryOperation();
        pdfRuntime_.AdvanceGalleryGeneration();
        pdfRuntime_.ResetGalleryCancel();
        const auto currentGalleryGeneration = pdfRuntime_.GalleryGeneration();
        const auto currentGalleryTicket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::ThumbnailBatch, pdfRuntime_.Document().path, currentGalleryGeneration);
        auto staleGallery = std::make_unique<PdfAsyncResult>();
        staleGallery->kind = fasticc::PdfAsyncKind::ThumbnailBatch;
        staleGallery->generation = pdfRuntime_.Generation();
        staleGallery->operationGeneration = oldGalleryGeneration;
        staleGallery->ticket = oldGalleryTicket;
        staleGallery->path = pdfRuntime_.Document().path;
        PublishPdfOwnerResult(std::move(staleGallery), false, pdfPostFailed);
        MaintainOwnerCompletions();
        check(pdfRuntime_.ThumbnailBatchBusy(), L"stale gallery result preserves the newer busy request");
        auto wrongPathGallery = std::make_unique<PdfAsyncResult>();
        wrongPathGallery->kind = fasticc::PdfAsyncKind::ThumbnailBatch;
        wrongPathGallery->generation = pdfRuntime_.Generation();
        wrongPathGallery->operationGeneration = currentGalleryGeneration;
        wrongPathGallery->ticket = currentGalleryTicket;
        wrongPathGallery->path = pdfRuntime_.Document().path + L".stale";
        PublishPdfOwnerResult(std::move(wrongPathGallery), false, pdfPostFailed);
        MaintainOwnerCompletions();
        check(pdfRuntime_.ThumbnailBatchBusy(), L"gallery path mismatch preserves the newer busy request");
        const auto sameGenerationOldTicket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::ThumbnailBatch, pdfRuntime_.Document().path,
            currentGalleryGeneration);
        check(pdfRuntime_.Async().CanCommit(fasticc::PdfAsyncKind::ThumbnailBatch,
                sameGenerationOldTicket),
            L"old gallery admission ticket starts current within its reused operation generation");
        auto staleAdmissionFallback = std::make_unique<PdfAsyncResult>();
        staleAdmissionFallback->kind = fasticc::PdfAsyncKind::ThumbnailBatch;
        staleAdmissionFallback->generation = pdfRuntime_.Generation();
        staleAdmissionFallback->operationGeneration = currentGalleryGeneration;
        staleAdmissionFallback->ticket = sameGenerationOldTicket;
        staleAdmissionFallback->path = pdfRuntime_.Document().path;
        RetainPdfMailboxAdmissionFallback(std::move(staleAdmissionFallback));
        const auto sameGenerationCurrentTicket = BeginPdfAsyncOperation(
            fasticc::PdfAsyncKind::ThumbnailBatch, pdfRuntime_.Document().path,
            currentGalleryGeneration);
        MaintainOwnerCompletions();
        check(pdfRuntime_.ThumbnailBatchBusy(),
            L"same gallery operation generation with an older ticket preserves the newer busy request");
        auto currentGallery = std::make_unique<PdfAsyncResult>();
        currentGallery->kind = fasticc::PdfAsyncKind::ThumbnailBatch;
        currentGallery->generation = pdfRuntime_.Generation();
        currentGallery->operationGeneration = currentGalleryGeneration;
        currentGallery->ticket = sameGenerationCurrentTicket;
        currentGallery->path = pdfRuntime_.Document().path;
        currentGallery->cancelled = true;
        RetainPdfMailboxAdmissionFallback(std::move(currentGallery));
        MaintainOwnerCompletions();
        check(!pdfRuntime_.ThumbnailBatchBusy(), L"current gallery result retires the exact request");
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

        // Exercise the real extraction and search producers with a failed post.
        // Their exact results stay in the shared PDF mailbox until the existing
        // UI owner timer consumes them, with no worker-side terminal message.
        const auto savedTextPages = pdfRuntime_.TextPages();
        const bool savedHasText = pdfRuntime_.HasText();
        const std::wstring savedTextStatusError = pdfRuntime_.TextStatusError();
        const std::wstring savedSearchQuery = pdfRuntime_.SearchQuery();
        const auto savedSearchReport = pdfRuntime_.SearchReport();
        const auto savedSearchMatchIndex = pdfRuntime_.CurrentSearchMatchIndex();
        const bool savedSearchPanel = pdfRuntime_.SearchPanelActive();
        const bool savedPageSelection = pdfRuntime_.PageSelectionActive();
        pdfRuntime_.SetPageSelectionActive(false);
        if (pdfRuntime_.SearchBusy()) {
            pdfRuntime_.CancelTextSearch();
            pdfRuntime_.Async().Cancel(fasticc::PdfAsyncKind::TextSearch);
        }
        retireExistingPdfJobs();
        const auto extractionMailboxBefore = pdfExportMailbox_.PendingCount();
        QueuePdfTextDocumentExtraction(pdfPostFailed);
        const bool extractionRetained = pdfRuntime_.SearchBusy() &&
            waitForPdfMailboxAfter(extractionMailboxBefore);
        check(extractionRetained && !PdfMailboxAdmissionFallbackPending(),
            L"PDF text extraction failed post retains the result without a scalar terminal");
        MaintainOwnerCompletions();
        check(!pdfRuntime_.SearchBusy() &&
                pdfExportMailbox_.PendingCount() == extractionMailboxBefore,
            L"owner timer settles the retained PDF text extraction");

        const std::wstring failedSearchQuery = L"QIEWER_DELIVERY_FAILED_POST_QUERY_20261029";
        const std::wstring retrySearchQuery = L"QIEWER_DELIVERY_RETRY_QUERY_20261029";
        pdfRuntime_.SetSearchPanelActive(true);
        const bool searchControlReady = pdfSearchEdit_ && IsWindow(pdfSearchEdit_);
        check(searchControlReady, L"PDF search control is available for the production caller probe");
        if (searchControlReady) {
            SetWindowTextW(pdfSearchEdit_, failedSearchQuery.c_str());
            const auto failedSearchMailboxBefore = pdfExportMailbox_.PendingCount();
            SubmitPdfSearch(1, pdfPostFailed);
            const bool failedSearchRetained = pdfRuntime_.SearchBusy() &&
                waitForPdfMailboxAfter(failedSearchMailboxBefore);
            check(failedSearchRetained && !PdfMailboxAdmissionFallbackPending(),
                L"PDF search failed post retains the result without a scalar terminal");
            MaintainOwnerCompletions();
            check(!pdfRuntime_.SearchBusy() && pdfRuntime_.SearchQuery() == failedSearchQuery &&
                    pdfExportMailbox_.PendingCount() == failedSearchMailboxBefore,
                L"owner timer settles the failed-post PDF search");

            // A later search can start and finish even if its success message is
            // accepted by PostMessage but never dispatched before the timer tick.
            SetWindowTextW(pdfSearchEdit_, retrySearchQuery.c_str());
            const auto retrySearchMailboxBefore = pdfExportMailbox_.PendingCount();
            SubmitPdfSearch(1, pdfPostQueuedButNotDispatched);
            const bool retrySearchRetained = pdfRuntime_.SearchBusy() &&
                waitForPdfMailboxAfter(retrySearchMailboxBefore);
            MaintainOwnerCompletions();
            check(retrySearchRetained && !pdfRuntime_.SearchBusy() &&
                    pdfRuntime_.SearchQuery() == retrySearchQuery &&
                    pdfExportMailbox_.PendingCount() == retrySearchMailboxBefore,
                L"PDF search retry settles a successful but undispatched mailbox result");
        }

        // Complete a stale result and a wrong-path result while a newer search
        // is busy. Neither may clear it; the exact current ticket does.
        const auto staleSearchWork = pdfRuntime_.BeginSearch(L"stale-search");
        const auto staleSearchTicket = BeginPdfAsyncOperation(fasticc::PdfAsyncKind::TextSearch,
            pdfRuntime_.Document().path, staleSearchWork.searchGeneration);
        const auto currentSearchWork = pdfRuntime_.BeginSearch(L"current-search");
        const auto currentSearchTicket = BeginPdfAsyncOperation(fasticc::PdfAsyncKind::TextSearch,
            pdfRuntime_.Document().path, currentSearchWork.searchGeneration);
        const auto currentSearchPath = pdfRuntime_.Document().path;
        const auto makeSearchResult = [&](const fasticc::UiAsyncTicket& ticket,
                std::uint64_t searchGeneration, std::wstring path) {
            auto result = std::make_unique<PdfAsyncResult>();
            result->kind = fasticc::PdfAsyncKind::TextSearch;
            result->generation = pdfRuntime_.Generation();
            result->ticket = ticket;
            result->searchGeneration = searchGeneration;
            result->path = std::move(path);
            result->searchQuery = L"current-search";
            result->cancelled = true;
            return result;
        };
        PublishPdfOwnerResult(makeSearchResult(staleSearchTicket,
            staleSearchWork.searchGeneration, currentSearchPath), false, pdfPostFailed);
        MaintainOwnerCompletions();
        check(pdfRuntime_.SearchBusy(), L"stale PDF search result preserves a newer busy request");
        PublishPdfOwnerResult(makeSearchResult(currentSearchTicket,
            currentSearchWork.searchGeneration, currentSearchPath + L".stale"), false, pdfPostFailed);
        MaintainOwnerCompletions();
        check(pdfRuntime_.SearchBusy(), L"PDF search path mismatch preserves the current request");
        PublishPdfOwnerResult(makeSearchResult(currentSearchTicket,
            currentSearchWork.searchGeneration, currentSearchPath), false, pdfPostFailed);
        MaintainOwnerCompletions();
        check(!pdfRuntime_.SearchBusy(), L"current PDF search ticket retires its exact request");

        // Restore the controlled Viewer’s pre-probe PDF text/search state.
        const auto restoreTextWork = pdfRuntime_.BeginTextExtraction();
        pdfRuntime_.CompleteTextExtraction(restoreTextWork.searchGeneration, savedTextPages,
            savedHasText, savedTextStatusError, false);
        const auto restoreSearchWork = pdfRuntime_.BeginSearch(savedSearchQuery);
        pdfRuntime_.CompleteSearch(restoreSearchWork.searchGeneration, savedSearchReport,
            savedTextStatusError, false);
        if (savedSearchMatchIndex) {
            for (std::size_t index = 0u; index < *savedSearchMatchIndex; ++index)
                pdfRuntime_.MoveSearchMatch(1);
        }
        pdfRuntime_.SetSearchPanelActive(savedSearchPanel);
        pdfRuntime_.SetPageSelectionActive(savedPageSelection);
        pdfRuntime_.Async().Cancel(fasticc::PdfAsyncKind::TextSearch);
        if (searchControlReady) SetWindowTextW(pdfSearchEdit_, savedSearchQuery.c_str());
        LayoutToolbarButtons();
        UpdateToolbarState();

        // Timer consumption must preserve progress-only semantics stored in
        // the payload; otherwise it could incorrectly retire a live send/export.
        const auto photoshopGeneration = pdfRuntime_.AdvancePhotoshopGeneration();
        const auto photoshopTicket = BeginPdfAsyncOperation(fasticc::PdfAsyncKind::PhotoshopSend,
            pdfRuntime_.Document().path, photoshopGeneration);
        pdfRuntime_.SetPhotoshopBusy(true);
        auto photoshopProgress = std::make_unique<PdfAsyncResult>();
        photoshopProgress->kind = fasticc::PdfAsyncKind::PhotoshopSend;
        photoshopProgress->generation = pdfRuntime_.Generation();
        photoshopProgress->operationGeneration = photoshopGeneration;
        photoshopProgress->ticket = photoshopTicket;
        photoshopProgress->path = pdfRuntime_.Document().path;
        photoshopProgress->completed = 1u;
        photoshopProgress->total = 2u;
        PublishPdfOwnerResult(std::move(photoshopProgress), true, pdfPostFailed);
        MaintainOwnerCompletions();
        check(pdfRuntime_.PhotoshopBusy() && pdfRuntime_.PhotoshopCompleted() == 1u &&
                pdfRuntime_.PhotoshopTotal() == 2u,
            L"timer preserves PDF Photoshop progress without ending the live operation");
        pdfRuntime_.SetPhotoshopBusy(false);
        pdfRuntime_.Async().Cancel(fasticc::PdfAsyncKind::PhotoshopSend);

        const auto exportGeneration = pdfRuntime_.AdvanceExportGeneration();
        const auto exportTicket = BeginPdfAsyncOperation(fasticc::PdfAsyncKind::ExportPages,
            pdfRuntime_.Document().path, exportGeneration);
        pdfRuntime_.SetExportBusy(true);
        auto exportProgress = std::make_unique<PdfAsyncResult>();
        exportProgress->kind = fasticc::PdfAsyncKind::ExportPages;
        exportProgress->generation = pdfRuntime_.Generation();
        exportProgress->operationGeneration = exportGeneration;
        exportProgress->ticket = exportTicket;
        exportProgress->path = pdfRuntime_.Document().path;
        exportProgress->completed = 1u;
        exportProgress->total = 2u;
        PublishPdfOwnerResult(std::move(exportProgress), true, pdfPostFailed);
        MaintainOwnerCompletions();
        check(pdfRuntime_.ExportBusy() && pdfRuntime_.ExportCompleted() == 1u &&
                pdfRuntime_.ExportTotal() == 2u,
            L"timer preserves PDF export progress without ending the live operation");
        pdfRuntime_.SetExportBusy(false);
        pdfRuntime_.Async().Cancel(fasticc::PdfAsyncKind::ExportPages);
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::PdfAction);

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

    LRESULT RunControlledPdfShutdownProbe(unsigned mode = 0u) {
        if (!ControlledGuiValidationMode() || !pdfRuntime_.DocumentActive() ||
            !pdfRuntime_.Session() || pdfRuntime_.Document().PageCount() == 0u) return -1;
        const bool queuedOpen = mode == 1u;
        const bool queuedResultClose = mode == 2u;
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
            while (auto result = pdfExportMailbox_.TakeOldest())
                HandlePdfReady(result.release());
            for (auto& result : TakePdfMailboxAdmissionFallbacks())
                if (result) HandlePdfReady(result.release());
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
        const auto mailboxBaseline = pdfExportMailbox_.PendingCount();
        QueuePdfThumbnailBatch(std::vector<std::uint32_t>{page}, 2048u);
        if (queuedResultClose) {
            const ULONGLONG completionDeadline = GetTickCount64() + 15000u;
            while (pdfExportMailbox_.PendingCount() <= mailboxBaseline &&
                    GetTickCount64() < completionDeadline) {
                Sleep(10u);
            }
        }
        const auto pending = pdfExportMailbox_.PendingCount();
        const bool queued = pdfRuntime_.ThumbnailBatchBusy() &&
            (!queuedResultClose || pending > mailboxBaseline);
        CloseHandle(renderStartedEvent);
        fasticc::AppendDiagnosticLog(L"PDF_SHUTDOWN_TEST",
            L"queued=" + std::to_wstring(queued ? 1 : 0) +
            L" pending=" + std::to_wstring(pending) +
            L" phase=" + std::to_wstring(queuedResultClose ? 2u : 0u) +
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
        settings_.uiAnimations = true;
        OpenNormalThumbnailBrowserItem(0u);
        check(normalThumbnailBrowserState_.closing &&
            SamePath(normalThumbnailBrowserState_.selectedPath, a),
            L"Normal production open transitions its selected source");
        normalThumbnailBrowserState_.Reset(true);
        settings_.uiAnimations = false;
        OpenNormalThumbnailBrowserItem(0u);
        check(!ThumbnailInputActive() && normalThumbnailBrowserState_.transitionStartedAt == 0u,
            L"Normal tile open returns to the same canvas immediately with animations off");
        normalThumbnailBrowserState_.Reset(true);
        const auto beginCloseProbe = [&](const std::wstring& path) {
            normalThumbnailBrowserState_.visible = true;
            normalThumbnailBrowserState_.closing = true;
            normalThumbnailBrowserState_.selectedPath = path;
        };
        beginCloseProbe(b);
        const auto resolverGeneration = folderBrowse_.NextInitialPathGeneration();
        folderBrowse_.MarkInitialPathResolvePending(resolverGeneration);
        normalThumbnailBrowserState_.transitionInitialPathGeneration = resolverGeneration;
        check(!FinalizeNormalThumbnailBrowserCloseIfReady(false),
            L"Normal close waits for the exact different-source resolver");
        folderBrowse_.ClearInitialPathResolvePending();
        check(FinalizeNormalThumbnailBrowserCloseIfReady(false),
            L"Normal close releases input when the selected resolver is cancelled");

        const auto oldBitmap = bitmap_;
        const bool oldMatchesSource = currentImageMatchesSource_;
        const auto draftImage = std::make_shared<DecodedImage>(*sourceImage);
        draftImage->progressiveDraft = true;
        beginCloseProbe(a);
        currentImage_ = draftImage;
        currentImageMatchesSource_ = false;
        imageLoad_.MarkUpgradeWorkerStarted();
        check(!NormalThumbnailBrowserSelectedContentReady(),
            L"Normal close keeps covering a progressive draft while detail is active");
        imageLoad_.MarkUpgradeWorkerFinished(false);
        check(FinalizeNormalThumbnailBrowserCloseIfReady(false) &&
            currentImage_ == draftImage && bitmap_ == oldBitmap && !currentImageMatchesSource_,
            L"Normal close returns to the committed draft when detail is terminal");
        currentImage_ = sourceImage;

        auto savedBrowseFiles = std::exchange(files_, {a, b});
        const std::size_t savedBrowseIndex = currentIndex_;
        currentIndex_ = 1u;
        beginCloseProbe(b);
        const auto incompletePixels = std::make_shared<DecodedImage>();
        incompletePixels->width = 4u;
        incompletePixels->height = 4u;
        DisplayLoadedImage(incompletePixels);
        check(!ThumbnailInputActive() && currentImage_ == sourceImage && bitmap_ == oldBitmap &&
            !currentImageMatchesSource_ && SamePath(displayedSourceIdentityPath_, a),
            L"Normal close recovers from terminal target upload failure without relabelling the retained canvas");

        const auto deferredPath = (root / L"controlled-preview.exr").wstring();
        files_[currentIndex_] = deferredPath;
        beginCloseProbe(deferredPath);
        advancedPreviewBrowsePending_ = true;
        check(!NormalThumbnailBrowserSelectedContentReady(),
            L"Normal close waits for the deferred PreviewCore owner");
        advancedPreviewBrowsePending_ = false;
        check(FinalizeNormalThumbnailBrowserCloseIfReady(false) &&
            currentImage_ == sourceImage && bitmap_ == oldBitmap && !currentImageMatchesSource_,
            L"Normal close hands off to PreviewCore without requiring a new raster bitmap");
        files_ = std::move(savedBrowseFiles);
        currentIndex_ = savedBrowseIndex;
        const auto retainedProxy = std::make_shared<DecodedImage>(*sourceImage);
        retainedProxy->displayProxy = true;
        currentImage_ = retainedProxy;
        beginCloseProbe(a);
        auto failedReload = std::make_unique<AsyncLoadResult>();
        failedReload->path = a;
        failedReload->generation = imageLoad_.CurrentGeneration();
        failedReload->contentRevision = contentMutationRevision_;
        failedReload->result = E_FAIL;
        failedReload->ticket = viewerPipeline_.Begin(fasticc::ViewerPipelineLane::Foreground,
            ToLower(std::filesystem::path(a).lexically_normal().wstring()));
        imageLoad_.BeginForegroundDecode(failedReload->ticket);
        HandleAsyncImageReady(failedReload.release());
        check(!ThumbnailInputActive() && currentImage_ == retainedProxy && bitmap_ == oldBitmap &&
            !currentImageMatchesSource_,
            L"Normal close recovers from failed same-source reload with a retained proxy");
        currentImage_ = sourceImage;
        currentImageMatchesSource_ = oldMatchesSource;
        normalThumbnailBrowserState_.Reset(true);
        RefreshCurrentImageFileInfo();
        UpdateTitle();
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
        EnsureCompressionControls();
        SetWorkspaceMode(WorkspaceMode::CompressionCompare);
        compression_.sourcePath = L"photo.png";
        const auto compressionButtonShows = [&](const wchar_t* target, bool recycle, const wchar_t* label) {
            compression_.finalPath = target;
            settings_.replaceSourceAfterFormatChange = recycle;
            LayoutToolbarButtons();
            wchar_t caption[64]{};
            GetWindowTextW(compressionSaveButton_, caption, static_cast<int>(std::size(caption)));
            RECT saveRect{}, copyRect{};
            check(GetWindowRect(compressionSaveButton_, &saveRect) &&
                GetWindowRect(compressionCopyButton_, &copyRect) &&
                saveRect.right - saveRect.left == copyRect.right - copyRect.left &&
                saveRect.right - saveRect.left >= MeasureControlButtonTextWidth(label) + Ui(20),
                L"compression toolbar actions have equal widths with room for the save label");
            return std::wstring_view(caption) == label;
        };
        check(compressionButtonShows(L"photo.png", true, L"替换原图"),
            L"same-format compression toolbar names replacement");
        check(compressionButtonShows(L"photo.jpg", false, L"保存新文件"),
            L"format-changing compression toolbar names a new file when retaining the source");
        check(compressionButtonShows(L"photo.jpg", true, L"保存并回收原图"),
            L"format-changing compression toolbar names recycling when enabled");
        compression_.Clear();
        settings_.replaceSourceAfterFormatChange = originalSettings.replaceSourceAfterFormatChange;
        SetWorkspaceMode(WorkspaceMode::Normal);
        LayoutToolbarButtons();
        check(RunControlledEditSessionTests() == 0, L"production quick edit session regressions");
        check(RunControlledCacheBudgetTests() == 0, L"production settings/cache budget regressions");
        fasticc::AppendDiagnosticLog(L"STAGE3_TEST", L"COMPLETE checks=" +
            std::to_wstring(checks) + L" failures=" + std::to_wstring(failures));
        return failures;
    }
