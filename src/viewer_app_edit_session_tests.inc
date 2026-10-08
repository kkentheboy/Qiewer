// Controlled production edit-session checks.  This file is included inside
// ViewerApp so the checks call the same quick-edit/render/workspace handlers as
// normal input, without creating a second test owner or fake edit pipeline.
    int RunControlledEditorDetectionTests() {
        if (!ControlledGuiValidationMode() || !currentImage_ || !displayedSourceIdentity_.valid) return -1;
        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(L"EDITOR_DETECTION_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        const auto savedSettings = settings_;
        controlledEditorDetection_ = true;
        controlledInputCapture_ = true;
        wchar_t executable[32768]{};
        GetModuleFileNameW(nullptr, executable, static_cast<DWORD>(std::size(executable)));
        const auto detected = fasticc::DetectedEditors{executable, executable, executable};
        const auto begin = [&] {
            settings_.staticImageEditorExecutable.clear();
            settings_.psdEditorExecutable.clear();
            settings_.rawEditorExecutable.clear();
            settings_.aiEditorExecutable.clear();
            settings_.editorAutoDetectionCompleted = false;
            editorAutoDetectionStarted_ = false;
            controlledInputActions_.clear();
            controlledEditorLaunchedExecutable_.clear();
            RequestExternalEditorLaunch(CurrentSourcePath());
        };
        begin();
        settingsDialogOpen_ = true;
        auto* result = new EditorDetectionAsyncResult();
        result->detected = detected;
        HandleEditorsDetected(result);
        check(!pendingExternalEditRequestPath_.empty() && controlledInputActions_.empty(), L"modal defers original launch");
        settingsDialogOpen_ = false;
        ApplyDeferredEditorDetection();
        check(pendingExternalEditRequestPath_.empty() && controlledInputActions_.size() == 1u &&
            controlledEditorLaunchedExecutable_ == executable, L"settings close consumes exact intent once");
        ApplyDeferredEditorDetection();
        check(controlledInputActions_.size() == 1u, L"deferred replay cannot launch twice");
        begin();
        imageLoad_.AdvanceGeneration();
        imageLoad_.AdvanceGeneration();
        CompleteEditorDetection(detected);
        check(pendingExternalEditRequestPath_.empty() && controlledInputActions_.empty(), L"ABA load generation retires old intent");
        begin();
        InvalidateSourceReplacementCommitAuthority(L"controlled-editor-content-change");
        CompleteEditorDetection(detected);
        check(pendingExternalEditRequestPath_.empty() && controlledInputActions_.empty(), L"same-path content edit retires intent");
        begin();
        settings_.staticImageEditorExecutable = executable;
        CompleteEditorDetection({});
        check(controlledInputActions_.size() == 1u && settings_.staticImageEditorExecutable == executable,
            L"user-selected executable survives failed detection");
        settings_ = savedSettings;
        controlledEditorDetection_ = false;
        controlledInputCapture_ = false;
        controlledInputActions_.clear();
        fasticc::AppendDiagnosticLog(L"EDITOR_DETECTION_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

    int RunControlledPublicationTests() {
        if (!ControlledGuiValidationMode() || !currentImage_ || !wicFactory_) return -1;
        wchar_t rootText[32768]{};
        const DWORD length = GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
            static_cast<DWORD>(std::size(rootText)));
        if (!length || length >= std::size(rootText)) return -1;
        const auto root = std::filesystem::path(rootText) / L"publication";
        std::filesystem::create_directories(root);
        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* name) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(L"PUBLICATION_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + name);
        };
        const auto writeSentinel = [&](const std::wstring& path) {
            HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return false;
            const char sentinel[] = "third-party-sentinel";
            DWORD written = 0;
            const bool ok = WriteFile(file, sentinel, sizeof(sentinel), &written, nullptr) && written == sizeof(sentinel);
            CloseHandle(file);
            return ok;
        };
        const auto sentinelIntact = [&](const std::wstring& path) {
            HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
                FILE_ATTRIBUTE_NORMAL, nullptr);
            if (file == INVALID_HANDLE_VALUE) return false;
            char bytes[64]{};
            DWORD read = 0;
            const bool ok = ReadFile(file, bytes, sizeof(bytes), &read, nullptr) &&
                read == sizeof("third-party-sentinel") && std::memcmp(bytes, "third-party-sentinel", read) == 0;
            CloseHandle(file);
            return ok;
        };
        std::wstring error;
        const auto source = currentImage_;
        const auto collision = (root / L"collision.png").wstring();
        check(writeSentinel(collision), L"external claimant fixture");
        check(!SaveImageToChosenPath(*source, collision, GUID_ContainerFormatPng, {}, &error, wicFactory_,
            nullptr, {}, nullptr, 100, true) && sentinelIntact(collision), L"new publication preserves collision sentinel");
        auto expected = QueryFileIdentity(collision);
        check(expected.valid, L"capture explicit overwrite identity");
        check(!SaveImageToChosenPath(*source, collision, GUID_ContainerFormatPng, {}, &error, wicFactory_,
            nullptr, [] { return true; }, &expected, 100, true) && sentinelIntact(collision),
            L"cancel after encoding preserves old target");
        check(!SaveImageToChosenPath(*source, collision, GUID_ContainerFormatPng, {}, &error, wicFactory_,
            nullptr, {}, &expected, 100, true, 0u, [] { return false; }) && sentinelIntact(collision),
            L"commit ownership rejection preserves old target");
        HANDLE locked = CreateFileW(collision.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL, nullptr);
        check(locked != INVALID_HANDLE_VALUE, L"lock target fixture");
        check(!SaveImageToChosenPath(*source, collision, GUID_ContainerFormatPng, {}, &error, wicFactory_,
            nullptr, {}, &expected, 100, true), L"locked replacement fails");
        if (locked != INVALID_HANDLE_VALUE) CloseHandle(locked);
        check(sentinelIntact(collision), L"failed commit preserves locked sentinel");
        check(SaveImageToChosenPath(*source, collision, GUID_ContainerFormatPng, {}, &error, wicFactory_,
            nullptr, {}, &expected, 100, true), L"explicit overwrite publishes complete PNG");
        std::shared_ptr<DecodedImage> decoded;
        check(SUCCEEDED(DecodePath(wicFactory_, collision, L"", decoded, 0u, false, false)) && decoded &&
            decoded->width == source->width && decoded->height == source->height &&
            decoded->srgbPixels == source->srgbPixels, L"PNG dimensions color alpha exact roundtrip");
        const auto staleTarget = (root / L"stale.png").wstring();
        check(writeSentinel(staleTarget), L"stale identity fixture");
        const auto stale = QueryFileIdentity(staleTarget);
        check(SaveImageToChosenPath(*source, staleTarget, GUID_ContainerFormatPng, {}, &error, wicFactory_,
            nullptr, {}, &stale, 100, true), L"first overwrite complete");
        const auto changed = QueryFileIdentity(staleTarget);
        check(!SaveImageToChosenPath(*source, staleTarget, GUID_ContainerFormatPng, {}, &error, wicFactory_,
            nullptr, {}, &stale, 100, true) && SameFileIdentity(changed, QueryFileIdentity(staleTarget)),
            L"replaced target rejects stale dialog identity");
        const auto jpeg = (root / L"new.jpg").wstring();
        check(SaveImageToChosenPath(*source, jpeg, GUID_ContainerFormatJpeg, {}, &error, wicFactory_,
            nullptr, {}, nullptr, 100, false, 0u) && VerifySavedImageFile(jpeg, source->width, source->height,
                false, &GUID_ContainerFormatJpeg, wicFactory_), L"JPEG quality100 verified new publication");
        const auto cancelled = (root / L"cancelled.png").wstring();
        check(!SaveImageToChosenPath(*source, cancelled, GUID_ContainerFormatPng, {}, &error, wicFactory_,
            nullptr, [] { return true; }, nullptr, 100) && GetFileAttributesW(cancelled.c_str()) == INVALID_FILE_ATTRIBUTES,
            L"cancelled new export leaves no final file");
        const auto recipeTarget = (root / L"recipe-cancel.png").wstring();
        check(SaveImageToChosenPath(*source, recipeTarget, GUID_ContainerFormatPng, {}, &error,
            wicFactory_, nullptr, {}, nullptr, 100, true), L"recipe cancellation real fixture");
        const auto recipeIdentity = QueryFileIdentity(recipeTarget);
        const auto authority = recipeSave_.BeginSubmission(recipeTarget, 1u);
        auto recipeResult = std::make_unique<RecipeSaveAsyncResult>();
        recipeResult->sourcePath = recipeTarget;
        recipeResult->sourceFileIdentity = recipeIdentity;
        recipeResult->sourceToken = {recipeTarget, recipeIdentity, 1u, authority.generation};
        recipeResult->generation = authority.generation;
        recipeResult->recipeRevision = 1u;
        recipeResult->recipeSource = source;
        recipeResult->rendered = source;
        recipeResult->overwriteRequested = true;
        recipeResult->saveSettings = settings_;
        recipeSave_.EnqueueLatest(std::move(recipeResult),
            [](const auto& left, const auto& right) { return SamePath(left, right); });
        auto rendering = recipeSave_.WaitTakeNext();
        int cancelChecks = 0;
        std::wstring recipeOutput;
        const bool recipeSaved = SaveRenderedRecipeResult(*rendering, recipeOutput, wicFactory_,
            &rendering->saveSettings, [&] {
                if (++cancelChecks == 2) recipeSave_.RequestCancellation(recipeTarget, authority.generation, 1u);
                return false;
            });
        fasticc::AppendDiagnosticLog(L"PUBLICATION_TEST", L"recipe cancel checks=" +
            std::to_wstring(cancelChecks) + L" saved=" + std::to_wstring(recipeSaved) +
            L" backup=" + rendering->backupPath + L" error=" + rendering->error);
        check(cancelChecks == 2 && !recipeSaved && rendering->backupPath.empty() &&
            // The existing undo backup may create/remove a hard link, which
            // changes NTFS ChangeTime while preserving this file's bytes/id.
            SameFileIdentityIgnoringChangeTime(recipeIdentity, QueryFileIdentity(recipeTarget)),
            L"production recipe cancellation between verified staging and commit preserves source and retires backup");
        const auto accounted = recipeSave_.AccountCompletion(recipeTarget, authority.generation, 1u);
        check(accounted.accounted && accounted.remaining == 0u &&
            !recipeSave_.HasQueuedSource(recipeTarget), L"production cancelled recipe terminal clears count and queued source");
        for (const auto& entry : std::filesystem::directory_iterator(root)) {
            check(entry.path().filename().wstring().find(L".qiewer_") != 0u, L"no owned staging leak");
        }
        fasticc::AppendDiagnosticLog(L"PUBLICATION_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

    int RunControlledEditSessionTests() {
        if (!ControlledGuiValidationMode() || !currentImage_ || files_.empty() ||
            currentIndex_ >= files_.size() || workspaceMode_ != WorkspaceMode::Normal) return -1;

        int failures = 0;
        int checks = 0;
        const auto check = [&](bool value, const wchar_t* label) {
            ++checks;
            if (!value) ++failures;
            fasticc::AppendDiagnosticLog(
                L"EDIT_SESSION_TEST", std::wstring(value ? L"PASS " : L"FAIL ") + label);
        };

        const std::wstring sourcePath = CurrentSourcePath();
        const auto sourceImage = currentImage_;
        const bool sourceWasDirty = dirty_;
        const bool sourceHadSession = editWorkspaceRuntime_.Session().Active();
        if (sourcePath.empty() || sourceWasDirty || sourceHadSession) {
            fasticc::AppendDiagnosticLog(L"EDIT_SESSION_TEST", L"FAIL precondition-clean-browse");
            return -1;
        }

        // The production FlipCurrent path must open the shared Session itself
        // when a clean browse image is edited.  Two inverse flips must
        // canonicalize to the original state and become clean again.
        const std::size_t initialHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        const auto beforeFlipContentRevision = contentMutationRevision_;
        FlipCurrent(true);
        check(contentMutationRevision_ > beforeFlipContentRevision,
            L"quick flip invalidates older native/source results");
        check(editWorkspaceRuntime_.Session().Active() &&
            SamePath(editWorkspaceRuntime_.SourcePath(), sourcePath),
            L"quick flip creates DocumentSession from direct handler");
        check(editWorkspaceRuntime_.Session().CurrentHistoryIndex() > initialHistory,
            L"quick flip checkpoints through production handler");
        check(currentImage_ != nullptr, L"quick flip renders a preview");
        FlipCurrent(true);
        check(editWorkspaceRuntime_.Session().State().crop.IsIdentity(),
            L"two horizontal flips restore crop identity");
        check(!editWorkspaceRuntime_.Session().HasUnsavedChanges() && !dirty_,
            L"two horizontal flips restore saved state");

        // Existing crop geometry must survive an inverse pair.  Undo/Redo are
        // exercised through the ViewerApp session handlers, not by mutating a
        // parallel legacy image stack.
        auto& crop = editWorkspaceRuntime_.Session().State().crop;
        crop.enabled = true;
        crop.left = 0.1f;
        crop.top = 0.12f;
        crop.right = 0.88f;
        crop.bottom = 0.91f;
        check(editWorkspaceRuntime_.Session().Checkpoint(L"controlled crop baseline"),
            L"existing crop enters Session history");
        const auto cropBeforeFlip = editWorkspaceRuntime_.Session().State().crop;
        const auto stateBeforeFlip = editWorkspaceRuntime_.Session().State();
        const std::size_t cropHistory = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        FlipCurrent(true);
        FlipCurrent(true);
        const auto cropAfterPair = editWorkspaceRuntime_.Session().State().crop;
        check(HistoryEquivalent(stateBeforeFlip, editWorkspaceRuntime_.Session().State()) &&
            cropAfterPair.enabled && std::fabs(cropAfterPair.left - cropBeforeFlip.left) < 1e-6f &&
            std::fabs(cropAfterPair.right - cropBeforeFlip.right) < 1e-6f,
            L"inverse flips preserve existing crop geometry");
        check(editWorkspaceRuntime_.Session().HasUnsavedChanges() && dirty_,
            L"existing crop remains dirty after inverse flips");
        UndoEditSessionState();
        check(editWorkspaceRuntime_.Session().State().crop.flipHorizontal,
            L"production session Undo restores first flip");
        RedoEditSessionState();
        check(HistoryEquivalent(stateBeforeFlip, editWorkspaceRuntime_.Session().State()),
            L"production session Redo restores inverse pair");
        check(cropHistory > 0u && editWorkspaceRuntime_.Session().CurrentHistoryIndex() > cropHistory,
            L"inverse flips retain existing crop history branch");

        // Invert uses the same Session color state and is also reversible. Two
        // distinct checkpoints must round-trip through the production Undo/Redo
        // handlers while the earlier crop edit keeps the session dirty.
        const auto blockedInvertState = editWorkspaceRuntime_.Session().State();
        clipboardPasteBusy_ = true;
        InvertCurrentImage();
        clipboardPasteBusy_ = false;
        check(HistoryEquivalent(blockedInvertState, editWorkspaceRuntime_.Session().State()),
            L"quick invert obeys the existing mutation gate during clipboard replacement");
        const auto beforeInvertContentRevision = contentMutationRevision_;
        InvertCurrentImage();
        check(contentMutationRevision_ > beforeInvertContentRevision,
            L"quick invert invalidates older native/source results");
        const auto stateAfterFirstInvert = editWorkspaceRuntime_.Session().State();
        check(stateAfterFirstInvert.color.invert && dirty_ &&
            editWorkspaceRuntime_.Session().HasUnsavedChanges(),
            L"quick invert writes Session color state");
        InvertCurrentImage();
        const auto stateAfterSecondInvert = editWorkspaceRuntime_.Session().State();
        check(!stateAfterSecondInvert.color.invert &&
            editWorkspaceRuntime_.Session().HasUnsavedChanges() && dirty_,
            L"two quick inverts restore color while retaining crop edits");
        UndoEditSessionState();
        check(HistoryEquivalent(stateAfterFirstInvert, editWorkspaceRuntime_.Session().State()) &&
            editWorkspaceRuntime_.Session().State().color.invert && dirty_,
            L"production Undo restores first invert");
        RedoEditSessionState();
        check(HistoryEquivalent(stateAfterSecondInvert, editWorkspaceRuntime_.Session().State()) &&
            !editWorkspaceRuntime_.Session().State().color.invert && dirty_,
            L"production Redo restores second invert");

        // Redact's real gesture commit/Cancel path writes AnnotationState and
        // returns to the exact history node captured on mode entry.
        const auto redactBaselineState = editWorkspaceRuntime_.Session().State();
        const auto redactBaselineNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        EnterRedactMode();
        check(IsRedactMode() && redactSessionUsesDocument_,
            L"quick redact enters shared DocumentSession");
        // P1 regression: modal Undo at entry must not walk into pre-existing
        // Session history. A later redact checkpoint must still be able to
        // cancel back to this exact node.
        UndoRedactSessionStep();
        check(editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == redactBaselineNode &&
            HistoryEquivalent(redactBaselineState, editWorkspaceRuntime_.Session().State()),
            L"redact modal Undo stops at entry history node");
        redactGesturePoints_.clear();
        redactGesturePoints_.push_back({0.20f, 0.20f});
        ApplyCurrentRedactGesture();
        check(!editWorkspaceRuntime_.Session().State().annotation.Empty() && dirty_,
            L"quick redact commits AnnotationState through handler");
        CancelRedactMode();
        check(!IsRedactMode() &&
            HistoryEquivalent(redactBaselineState, editWorkspaceRuntime_.Session().State()) && dirty_,
            L"quick redact cancel restores session checkpoint");

        // Run the real Chroma algorithm on the tool's input, then deliver its
        // actual output through the production commit handler. Pixel equality
        // detects crop-space and RGB edge-treatment losses during Session replay.
        const auto beforeChromaState = editWorkspaceRuntime_.Session().State();
        const auto beforeChromaNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
        std::shared_ptr<DecodedImage> expectedChroma;
        EnterChromaMode();
        check(IsChromaMode() && chromaSessionUsesDocument_,
            L"quick chroma enters shared DocumentSession");
        UndoChromaSessionStep();
        check(editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == beforeChromaNode &&
            HistoryEquivalent(beforeChromaState, editWorkspaceRuntime_.Session().State()),
            L"chroma modal Undo stops at entry history node");
        if (IsChromaMode() && chromaWorkingImage_) {
            auto result = std::make_unique<ChromaAsyncResult>();
            result->generation = chromaGeneration_.load();
            result->path = CurrentSourcePath();
            result->source = chromaWorkingImage_;
            result->commit = true;
            result->combineMode = fasticc::ChromaKeyCombineMode::Add;
            result->sample = fasticc::SampleChromaColor(*chromaWorkingImage_, 0u, 0u);
            result->selectionMode = fasticc::ChromaKeySelectionMode::Global;
            result->tolerance = chromaTolerance_;
            result->connectivityStrictness = chromaConnectivityStrictness_;
            result->seedX = result->seedY = 0u;
            fasticc::ChromaKeyOptions options;
            options.tolerance = result->tolerance;
            options.connectivityStrictness = result->connectivityStrictness;
            options.hasSeed = true;
            expectedChroma = fasticc::ApplyChromaKey(*chromaWorkingImage_,
                result->sample, result->selectionMode, options);
            result->preview = expectedChroma;
            HandleChromaReady(result.release());
        }
        const auto& fileChromaState = editWorkspaceRuntime_.Session().State();
        check(IsChromaMode() && !fileChromaState.mask.chromaOperations.empty() &&
            fileChromaState.renderBaseState &&
            PersistentEquivalent(*fileChromaState.renderBaseState, beforeChromaState) && dirty_,
            L"quick chroma captures exact crop/color/annotation input in Session");
        std::wstring chromaReplayError;
        const auto replay = fasticc::RenderEditSession(*editWorkspaceRuntime_.OriginalPreview(),
            fileChromaState, {}, {}, &chromaReplayError);
        check(replay && expectedChroma && chromaReplayError.empty() &&
            replay->width == expectedChroma->width && replay->height == expectedChroma->height &&
            replay->srgbPixels == expectedChroma->srgbPixels,
            L"production Chroma handler preserves exact crop-space RGB/alpha pixels");
        FinishChromaMode();
        check(!IsChromaMode() && !editWorkspaceRuntime_.Session().State().mask.chromaOperations.empty() && dirty_,
            L"chroma finish retains shared session state");

        // P1 regression: a browse-mode quick Session has no workspace to exit.
        // Its overwrite save keeps the disk-Undo contract but must settle in place.
        const auto quickOverwritePolicy = MakeSessionSaveCommitRequest(true);
        check(quickOverwritePolicy.writeMode == fasticc::EditCommitWriteMode::OverwriteOriginal &&
            quickOverwritePolicy.undoPolicy == fasticc::EditCommitUndoPolicy::InstallDiskBoundary &&
            quickOverwritePolicy.exitPolicy == fasticc::EditCommitExitPolicy::StayInWorkspace,
            L"quick Session overwrite save does not request workspace exit");

        // Submit a real SaveCurrentEdits copy from the quick Session.  The
        // worker receives an immutable S1 snapshot; the live Session is then
        // moved to S2 by the production Undo command before completion dispatch.  This
        // exercises the production queue, worker, and HandleRecipeSaveReady
        // path and proves that a late S1 completion cannot clear S2 dirty state.
        const auto saveStateS1 = editWorkspaceRuntime_.Session().State();
        const auto saveRevisionS1 = editWorkspaceRuntime_.Session().Revision();
        const FileIdentityRecord sourceIdentityBeforeSave = QueryFileIdentity(sourcePath);
        std::unordered_set<std::wstring> saveFilesBefore;
        const std::filesystem::path saveFolder = std::filesystem::path(sourcePath).parent_path();
        std::error_code saveScanError;
        for (std::filesystem::directory_iterator it(saveFolder, saveScanError), end;
             !saveScanError && it != end; it.increment(saveScanError)) {
            std::error_code fileStatusError;
            if (it->is_regular_file(fileStatusError) && !fileStatusError) {
                saveFilesBefore.insert(it->path().lexically_normal().wstring());
            }
        }
        fasticc::ViewerSaveRequest saveCopyRequest{};
        saveCopyRequest.notifyUser = false;
        const bool overwriteOriginalBeforeSave = settings_.overwriteOriginal;
        // This controlled check owns only a generated project-fixture copy. Do
        // not let a user's default overwrite preference turn the S1 probe into
        // a source-file transaction.
        settings_.overwriteOriginal = false;
        const bool saveQueued = SaveCurrentEdits(saveCopyRequest);
        settings_.overwriteOriginal = overwriteOriginalBeforeSave;
        check(saveQueued,
            L"quick Session queues production save-as-copy");
        InvertCurrentImage();
        check(PersistentEquivalent(saveStateS1, editWorkspaceRuntime_.Session().State()),
            L"pending save keeps the existing mutation gate closed");
        // Quick Undo already uses the Session history handler. It can move the
        // live history cursor while an immutable copy save completes; this is
        // an actual production S2 transition, without bypassing mutation policy.
        UndoLastEdit();
        const auto saveStateS2 = editWorkspaceRuntime_.Session().State();
        const auto saveRevisionS2 = editWorkspaceRuntime_.Session().Revision();
        check(saveRevisionS2 != saveRevisionS1 &&
            !PersistentEquivalent(saveStateS1, saveStateS2) &&
            editWorkspaceRuntime_.Session().HasUnsavedChanges() && dirty_,
            L"quick Undo changes live Session while the S1 copy save is pending");

        bool saveCompletionDispatched = false;
        const ULONGLONG saveDeadline = GetTickCount64() + 15000u;
        while (recipeSave_.HasPending() && GetTickCount64() < saveDeadline) {
            MSG message{};
            if (PeekMessageW(&message, hwnd_, kMessageRecipeSaveReady,
                    kMessageRecipeSaveReady, PM_REMOVE)) {
                DispatchMessageW(&message);
                saveCompletionDispatched = true;
                continue;
            }
            Sleep(10u);
        }
        check(saveCompletionDispatched && !recipeSave_.HasPending(),
            L"production save worker completion reaches the real handler");
        std::filesystem::path saveCopyPath;
        saveScanError.clear();
        for (std::filesystem::directory_iterator it(saveFolder, saveScanError), end;
             !saveScanError && it != end; it.increment(saveScanError)) {
            std::error_code fileStatusError;
            if (!it->is_regular_file(fileStatusError) || fileStatusError) continue;
            const std::filesystem::path candidate = it->path().lexically_normal();
            if (saveFilesBefore.find(candidate.wstring()) != saveFilesBefore.end()) continue;
            const std::wstring extension = ToLower(candidate.extension().wstring());
            if (extension != L".png" && extension != L".jpg" && extension != L".jpeg") continue;
            std::error_code sizeError;
            if (std::filesystem::file_size(candidate, sizeError) > 0u && !sizeError) {
                saveCopyPath = candidate;
                break;
            }
        }
        std::error_code saveCopySizeError;
        const bool saveCopyNonEmpty = !saveCopyPath.empty() &&
            std::filesystem::file_size(saveCopyPath, saveCopySizeError) > 0u &&
            !saveCopySizeError;
        check(saveCopyNonEmpty && VerifySavedImageFile(saveCopyPath.wstring()),
            L"S1 save completion publishes a nonempty decodable copy");
        std::shared_ptr<DecodedImage> savedPixels;
        const HRESULT savedDecode = saveCopyNonEmpty
            ? DecodeImageFile(wicFactory_, saveCopyPath.wstring(), L"", savedPixels)
            : E_FAIL;
        const auto expectedSaved = fasticc::RenderEditSession(
            *editWorkspaceRuntime_.OriginalPreview(), saveStateS1);
        bool savePixelsMatch = SUCCEEDED(savedDecode) && savedPixels && expectedSaved &&
            savedPixels->width == expectedSaved->width && savedPixels->height == expectedSaved->height &&
            savedPixels->srgbPixels.size() == expectedSaved->srgbPixels.size();
        if (savePixelsMatch) {
            // PNG unpremultiply/re-premultiply can round one byte. A missing
            // Chroma RGB correction, wrong crop or accidental S2 save cannot.
            for (std::size_t i = 0; i < savedPixels->srgbPixels.size(); ++i) {
                if (std::abs(static_cast<int>(savedPixels->srgbPixels[i]) -
                        static_cast<int>(expectedSaved->srgbPixels[i])) > 1) {
                    savePixelsMatch = false;
                    break;
                }
            }
        }
        check(savePixelsMatch, L"published PNG pixels match the immutable S1 Session render");
        check(SameFileIdentity(sourceIdentityBeforeSave, QueryFileIdentity(sourcePath)),
            L"S1 save-as-copy preserves source identity");
        check(PersistentEquivalent(saveStateS2, editWorkspaceRuntime_.Session().State()) &&
            editWorkspaceRuntime_.Session().Revision() == saveRevisionS2 && dirty_,
            L"late S1 save completion preserves current S2 dirty state");

        // The dirty quick session is promoted by the real edit-entry path
        // without resetting its DocumentSession.  Keep the Chroma state dirty
        // and retain the full history branch while entering the workspace; the
        // explicit LeaveEditWorkspaceNow below is the test's discard boundary.
        const auto quickStateBeforeWorkspace = editWorkspaceRuntime_.Session().State();
        const auto quickHistoryBeforeWorkspace = editWorkspaceRuntime_.Session().CurrentHistoryIndex();
        check(editWorkspaceRuntime_.Session().HasUnsavedChanges() && dirty_,
            L"quick edit retains dirty state before workspace reuse");
        check(EnterEditWorkspace(), L"quick session enters edit workspace");
        check(editWorkspaceRuntime_.Active() && editWorkspaceRuntime_.Session().Active(),
            L"edit workspace reuses quick DocumentSession");
        check(HistoryEquivalent(quickStateBeforeWorkspace, editWorkspaceRuntime_.Session().State()) &&
            editWorkspaceRuntime_.Session().CurrentHistoryIndex() == quickHistoryBeforeWorkspace && dirty_,
            L"edit workspace preserves quick state and history");
        // This is an explicit discard boundary for the in-memory controlled
        // test.  It must not invoke the interactive save/discard dialog.
        LeaveEditWorkspaceNow();

        // Clipboard images have no file identity, but they still need the same
        // single DocumentSession owner once a real edit intent begins.  Adopt a
        // synthetic encoded payload directly through the production clipboard
        // source handoff; this does not read or write the system clipboard.
        ImageLoadSource clipboardSource{};
        clipboardSource.kind = ImageLoadSourceKind::Clipboard;
        clipboardSource.displayName = L"controlled-clipboard.png";
        clipboardSource.displayFormat = L"PNG";
        clipboardSource.encodedBytes = std::make_shared<const std::vector<BYTE>>(
            std::initializer_list<BYTE>{
                0x89u, 0x50u, 0x4Eu, 0x47u, 0x0Du, 0x0Au, 0x1Au, 0x0Au,
                0x00u, 0x00u, 0x00u, 0x0Du, 0x49u, 0x48u, 0x44u, 0x52u,
                0x00u, 0x00u, 0x00u, 0x01u, 0x00u, 0x00u, 0x00u, 0x01u,
                0x08u, 0x04u, 0x00u, 0x00u, 0x00u, 0xB5u, 0x1Cu, 0x0Cu,
                0x02u, 0x00u, 0x00u, 0x00u, 0x0Bu, 0x49u, 0x44u, 0x41u,
                0x54u, 0x78u, 0xDAu, 0x63u, 0x64u, 0xF8u, 0x0Fu, 0x00u,
                0x01u, 0x05u, 0x01u, 0x01u, 0x27u, 0x18u, 0xE3u, 0x66u,
                0x00u, 0x00u, 0x00u, 0x00u, 0x49u, 0x45u, 0x4Eu, 0x44u,
                0xAEu, 0x42u, 0x60u, 0x82u});
        auto clipboardImage = std::make_shared<DecodedImage>();
        clipboardImage->width = clipboardImage->height = 4u;
        clipboardImage->sourceWidth = clipboardImage->sourceHeight = 4u;
        clipboardImage->srgbPixels.resize(4u * 4u * 4u);
        clipboardImage->displayPixels = clipboardImage->srgbPixels;
        for (std::size_t offset = 0u; offset < clipboardImage->srgbPixels.size(); offset += 4u) {
            clipboardImage->srgbPixels[offset + 0u] = 48u;
            clipboardImage->srgbPixels[offset + 1u] = 96u;
            clipboardImage->srgbPixels[offset + 2u] = 192u;
            clipboardImage->srgbPixels[offset + 3u] = 255u;
        }
        clipboardImage->displayPixels = clipboardImage->srgbPixels;
        check(AdoptClipboardImageAsCurrent(clipboardSource, clipboardImage),
            L"controlled clipboard adoption preserves production source handoff");
        check(files_.empty() && CurrentSourcePath().empty() && !transientSourceDisplayName_.empty() &&
            currentClipboardEncodedBytes_ && *currentClipboardEncodedBytes_ == *clipboardSource.encodedBytes,
            L"clipboard state retains transient display name and encoded copy bytes");
        const ImageLoadSource roundTripClipboard = CurrentCompareOriginalSource(
            CurrentSourcePath(), transientSourceDisplayName_);
        check(roundTripClipboard.kind == ImageLoadSourceKind::Clipboard && roundTripClipboard.Valid() &&
            roundTripClipboard.encodedBytes == currentClipboardEncodedBytes_,
            L"clipboard compare/copy source remains available without a file identity");

        InvertCurrentImage();
        check(editWorkspaceRuntime_.Session().Active() && editWorkspaceRuntime_.SourcePath().empty() &&
            editWorkspaceRuntime_.Session().State().color.invert && dirty_ &&
            editWorkspaceRuntime_.Recipe().Empty() && !editWorkspaceRuntime_.RecipeSourceImage(),
            L"clipboard invert creates a transient DocumentSession on edit intent");
        InvertCurrentImage();
        check(editWorkspaceRuntime_.Session().Active() &&
            !editWorkspaceRuntime_.Session().State().color.invert && !dirty_,
            L"transient Session reuses the empty source across inverse inverts");

        EnterRedactMode();
        check(IsRedactMode() && redactSessionUsesDocument_,
            L"clipboard redact enters the shared transient DocumentSession");
        redactGesturePoints_.clear();
        redactGesturePoints_.push_back({0.20f, 0.20f});
        redactGesturePoints_.push_back({0.65f, 0.65f});
        ApplyCurrentRedactGesture();
        check(redactSessionUsesDocument_ &&
            !editWorkspaceRuntime_.Session().State().annotation.Empty() && dirty_ &&
            editWorkspaceRuntime_.Recipe().Empty() && !editWorkspaceRuntime_.RecipeSourceImage(),
            L"clipboard redact commits AnnotationState without a legacy writer");
        CancelRedactMode();
        check(!IsRedactMode() && editWorkspaceRuntime_.Session().State().annotation.Empty() && !dirty_,
            L"clipboard redact cancel restores the transient Session checkpoint");

        EnterChromaMode();
        check(IsChromaMode() && chromaSessionUsesDocument_,
            L"clipboard chroma enters the shared transient DocumentSession");
        if (IsChromaMode() && chromaWorkingImage_) {
            auto resultImage = std::make_shared<DecodedImage>(*chromaWorkingImage_);
            const std::size_t pixelCount = static_cast<std::size_t>(resultImage->width) * resultImage->height;
            if (resultImage->srgbPixels.size() >= pixelCount * 4u && pixelCount > 0u) {
                resultImage->srgbPixels[3] = 0u;
                if (resultImage->displayPixels.size() >= pixelCount * 4u) resultImage->displayPixels[3] = 0u;
            }
            auto result = std::make_unique<ChromaAsyncResult>();
            result->generation = chromaGeneration_.load();
            result->path = CurrentSourcePath();
            result->source = chromaWorkingImage_;
            result->preview = std::move(resultImage);
            result->commit = true;
            result->combineMode = fasticc::ChromaKeyCombineMode::Add;
            result->sample = fasticc::SampleChromaColor(*chromaWorkingImage_, 0u, 0u);
            result->selectionMode = fasticc::ChromaKeySelectionMode::Global;
            result->tolerance = chromaTolerance_;
            result->connectivityStrictness = chromaConnectivityStrictness_;
            result->seedX = 0u;
            result->seedY = 0u;
            HandleChromaReady(result.release());
        }
        check(IsChromaMode() && chromaSessionUsesDocument_ &&
            !editWorkspaceRuntime_.Session().State().mask.chromaOperations.empty() && dirty_ &&
            editWorkspaceRuntime_.Recipe().Empty() && !editWorkspaceRuntime_.RecipeSourceImage(),
            L"clipboard chroma commits MaskState through the transient Session");
        FinishChromaMode();
        check(!IsChromaMode() && editWorkspaceRuntime_.Session().Active() &&
            !editWorkspaceRuntime_.Session().State().mask.chromaOperations.empty() && dirty_,
            L"clipboard chroma finish retains the shared transient Session state");

        // Restore the original file-backed fixture before leaving this
        // controlled suite so later handlers observe the same source contract.
        ResetEditSession();
        SetWorkspaceMode(WorkspaceMode::Normal);
        OpenResolvedPath(sourcePath, std::wstring{}, sourceImage);
        check(!files_.empty() && currentIndex_ < files_.size() &&
            SamePath(CurrentSourcePath(), sourcePath) && currentImage_ == sourceImage &&
            transientSourceDisplayName_.empty() && !currentClipboardEncodedBytes_,
            L"controlled clipboard regression restores the file-backed fixture");

        // P1 regression: an older ordinary/disk history entry must remain
        // reachable after a quick Session exhausts its own Undo history.
        editWorkspaceRuntime_.ResetWorkspace();
        currentImage_ = sourceImage;
        currentImageMatchesSource_ = true;
        dirty_ = false;
        ClearEditHistory();
        EditSnapshot legacyUndoBoundary;
        legacyUndoBoundary.actionSequence = ++undoActionSequence_;
        legacyUndoBoundary.image = sourceImage;
        legacyUndoBoundary.dirty = false;
        legacyUndoBoundary.imageMatchesSource = true;
        legacyUndoBoundary.outputKind = EditOutputKind::General;
        undoStack_.push_back(legacyUndoBoundary);
        check(EnsureQuickRasterEditSession(),
            L"legacy history handoff fixture creates clean quick Session");
        FlipCurrent(true);
        check(editWorkspaceRuntime_.Session().CanUndo() && dirty_,
            L"legacy history handoff fixture creates quick edit");
        UndoLastEdit();
        check(!editWorkspaceRuntime_.Session().CanUndo() && !dirty_,
            L"first Undo exhausts only the quick Session");
        const std::size_t legacyUndoCountBefore = undoStack_.size();
        UndoLastEdit();
        check(!editWorkspaceRuntime_.Session().Active() &&
            undoStack_.size() + 1u == legacyUndoCountBefore && !redoStack_.empty(),
            L"exhausted quick Session hands Undo to older ordinary history");
        const std::size_t legacyRedoCountBefore = redoStack_.size();
        RedoLastEdit();
        check(redoStack_.size() + 1u == legacyRedoCountBefore,
            L"ordinary Redo remains reachable after quick Session handoff");

        // Symmetric direction: a clean quick Session with no local Redo must not
        // swallow a pre-existing ordinary redo record.
        ClearEditHistory();
        EditSnapshot legacyRedoBoundary;
        legacyRedoBoundary.image = sourceImage;
        legacyRedoBoundary.dirty = false;
        legacyRedoBoundary.imageMatchesSource = true;
        legacyRedoBoundary.outputKind = EditOutputKind::General;
        redoStack_.push_back(legacyRedoBoundary);
        check(EnsureQuickRasterEditSession(),
            L"legacy redo handoff fixture creates clean quick Session");
        const std::size_t directRedoCountBefore = redoStack_.size();
        RedoLastEdit();
        check(!editWorkspaceRuntime_.Session().Active() &&
            redoStack_.size() + 1u == directRedoCountBefore,
            L"exhausted clean quick Session hands Redo to ordinary history");
        ClearEditHistory();

        // Quality replacement is a rendition callback.  It must preserve both
        // a clean Session and a dirty Session instead of inventing or clearing
        // dirty state when the accepted high-quality frame arrives late.
        editWorkspaceRuntime_.ResetWorkspace();
        currentImage_ = sourceImage;
        currentImageMatchesSource_ = true;
        dirty_ = false;
        check(EnsureQuickRasterEditSession(),
            L"late quality callback fixture uses the sole DocumentSession");
        // The old recipe request may arrive after edit intent retired its
        // generation. It must be rejected without a second recipe writer.
        const std::uint64_t qualityRecipeRevision = 1u;
        editWorkspaceRuntime_.Session().MarkSaved();
        dirty_ = false;
        const auto deliverQuality = [&](std::uint64_t generation) {
            auto result = std::make_unique<RecipePreviewAsyncResult>();
            result->generation = generation;
            result->loadGeneration = imageLoad_.CurrentGeneration();
            result->recipeRevision = qualityRecipeRevision;
            result->path = sourcePath;
            result->result = S_OK;
            result->image = sourceImage;
            result->stableCommitApproved = true;
            HandleRecipePreviewReady(result.release());
        };
        deliverQuality(editWorkspaceRuntime_.NextRecipePreviewGeneration());
        check(!editWorkspaceRuntime_.Session().HasUnsavedChanges() && !dirty_,
            L"late quality callback preserves clean Session state");
        editWorkspaceRuntime_.Session().State().color.exposureEv = 0.25f;
        check(editWorkspaceRuntime_.Session().Checkpoint(L"controlled late quality dirty"),
            L"quality dirty callback fixture checkpoints Session state");
        dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        deliverQuality(editWorkspaceRuntime_.NextRecipePreviewGeneration());
        check(editWorkspaceRuntime_.Session().HasUnsavedChanges() && dirty_,
            L"late quality callback preserves dirty Session state");

        // Restore the exact browse presentation held by the caller.  The test
        // only uses in-memory Session state and never writes a source file.
        editWorkspaceRuntime_.ResetWorkspace();
        ResetEditSession();
        SetWorkspaceMode(WorkspaceMode::Normal);
        currentImage_ = sourceImage;
        currentImageMatchesSource_ = true;
        if (currentImage_) {
            ReleaseCurrentImagePresentation();
            RecreateD2DBitmap();
        }
        UpdateToolbarState();
        UpdateTitle();
        InvalidateImageViewport();
        fasticc::AppendDiagnosticLog(
            L"EDIT_SESSION_TEST", L"COMPLETE checks=" + std::to_wstring(checks) +
                L" failures=" + std::to_wstring(failures));
        return failures;
    }

    int RunControlledRestoreProductionTests() {
        if (!ControlledGuiValidationMode() || !currentImage_ || !wicFactory_) return -1;
        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(L"RESTORE_PRODUCTION_TEST",
                std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        const ULONGLONG deadline = GetTickCount64() + 45000u;
        const auto waitFor = [&](const std::function<bool()>& predicate) {
            const ULONGLONG started = GetTickCount64();
            while (!predicate()) {
                if (GetTickCount64() > deadline || GetTickCount64() - started > 10000u) return false;
                Sleep(5u);
            }
            return true;
        };
        const auto waitRestore = [&]() {
            return waitFor([&]() {
                DrainRestorePreviewCompletions();
                return !editWorkspaceRuntime_.RestoreRequestActive();
            });
        };
        wchar_t rootText[32768]{};
        GetEnvironmentVariableW(L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
            static_cast<DWORD>(std::size(rootText)));
        const std::filesystem::path root(rootText);
        wchar_t sdkText[32768]{};
        const DWORD sdkLength = GetEnvironmentVariableW(L"QIEWER_RESTORE_SDK_DLL", sdkText,
            static_cast<DWORD>(std::size(sdkText)));
        const std::wstring sdkPath = sdkLength ? sdkText : L"";
        const auto restoreSdkEnvironment = [&]() {
            SetEnvironmentVariableW(L"QIEWER_RESTORE_SDK_DLL", sdkPath.empty() ? nullptr : sdkPath.c_str());
        };
        const auto dropPreview = [&]() {
            editWorkspaceRuntime_.ClearRenderedPreviewCache();
            imageCache_.EraseGpuFrame(LogicalCacheKey(editWorkspaceRuntime_.MakeGpuPreviewKey({})),
                [](ID2D1Bitmap* bitmap) { SafeRelease(bitmap); });
        };
        const auto saveCopy = [&](bool expectSuccess) {
            fasticc::EditCommitRequest request{};
            request.writeMode = fasticc::EditCommitWriteMode::SaveCopy;
            request.notifyUser = false;
            // Window updates may synchronously re-enter WndProc and consume
            // the save mailbox before QueueEditCommit returns. Retain that
            // exact completion at the controlled entry, then run the normal
            // accounting/UI handler after inspecting the worker's result.
            controlledRestoreCaptureSave_ = true;
            check(QueueEditCommit(request), L"production save queues the immutable DocumentSession snapshot");
            std::unique_ptr<RecipeSaveAsyncResult> completion;
            const bool done = waitFor([&]() {
                completion = controlledRestoreSaveResult_
                    ? std::move(controlledRestoreSaveResult_) : recipeSaveMailbox_.TakeOldest();
                return static_cast<bool>(completion);
            });
            controlledRestoreCaptureSave_ = false;
            check(done && completion, L"production save worker delivers its terminal result");
            if (!completion) return;
            if (expectSuccess) {
                check(completion->diskSaved && completion->diskSaveAttempted && completion->rendered &&
                    !completion->outputPath.empty() && VerifySavedImageFile(completion->outputPath,
                        completion->rendered->width, completion->rendered->height,
                        HasMeaningfulAlpha(*completion->rendered), nullptr, wicFactory_),
                    L"recovered SDK renders and publishes a verified full-quality real sample copy");
                check(completion->rendered &&
                    completion->rendered->width == editWorkspaceRuntime_.OriginalPreview()->sourceWidth &&
                    completion->rendered->height == editWorkspaceRuntime_.OriginalPreview()->sourceHeight,
                    L"save worker reopens native source dimensions");
            } else {
                check(!completion->diskSaved && !completion->diskSaveAttempted &&
                    !completion->rendered && !completion->error.empty(),
                    L"unavailable SDK cannot publish degraded pixels as optimized output");
            }
            HandleRecipeSaveReady(completion.release());
        };

        check(EnterEditWorkspace(), L"real raster enters production edit workspace");
        if (!editWorkspaceRuntime_.Active() || !editWorkspaceRuntime_.OriginalPreview()) {
            fasticc::AppendDiagnosticLog(L"RESTORE_PRODUCTION_TEST", L"COMPLETE failures=1");
            return 1;
        }
        check(EnsureEditorAutoOptimizePlan(), L"production UI creates Restore intent");
        const auto original = editWorkspaceRuntime_.OriginalPreview();
        const auto version = editWorkspaceRuntime_.Session().StateVersion();
        const auto revision = editWorkspaceRuntime_.Session().Revision();
        const auto historySize = editWorkspaceRuntime_.Session().History().size();
        const bool dirtyBefore = editWorkspaceRuntime_.Session().HasUnsavedChanges();
        restoreArtifactCache_.Clear();
        dropPreview();
        restoreExecutionService_.Shutdown();
        const auto missingSdk = (root / L"intentionally-missing-restore-sdk.dll").wstring();
        SetEnvironmentVariableW(L"QIEWER_RESTORE_SDK_DLL", missingSdk.c_str());
        controlledRestoreDelayMs_.store(200u);
        const ULONGLONG missStarted = GetTickCount64();
        check(RefreshEditSessionPreview(), L"cold Restore miss starts through production Refresh");
        const ULONGLONG missUiMs = GetTickCount64() - missStarted;
        check(missUiMs < 150u && editWorkspaceRuntime_.RestoreRequestActive(),
            L"SDK miss returns to UI before the controlled worker delay");
        controlledRestoreDelayMs_.store(0u);
        check(waitRestore(), L"unavailable SDK produces a bounded terminal preview");
        check(GetTickCount64() - missStarted >= 200u,
            L"controlled delay is captured by the worker before UI returns");
        check(lastRestorePreviewStatus_ == fasticc::RestoreSdkRunStatus::Unavailable &&
            currentImage_ && currentImage_->srgbPixels == original->srgbPixels &&
            restoreArtifactCache_.Size() == 0u && editWorkspaceRuntime_.RenderedPreviewCacheBytes() == 0u,
            L"Unavailable remains typed and exact-source fallback is absent from success caches");
        saveCopy(false);

        restoreSdkEnvironment();
        const ULONGLONG recoveryStarted = GetTickCount64();
        check(RefreshEditSessionPreview() && waitRestore(),
            L"same execution service recovers after the real SDK becomes available");
        const ULONGLONG recoveryMs = GetTickCount64() - recoveryStarted;
        const auto artifact = restoreArtifactCache_.Find(CurrentRestoreArtifactKey());
        check(lastRestorePreviewStatus_ == fasticc::RestoreSdkRunStatus::Success && artifact &&
            CurrentEditSessionState().autoOptimize.restoreArtifact.Valid(),
            L"successful production result stores an immutable artifact and attaches its ref");
        check(editWorkspaceRuntime_.Session().StateVersion() == version &&
            editWorkspaceRuntime_.Session().Revision() == revision &&
            editWorkspaceRuntime_.Session().History().size() == historySize &&
            editWorkspaceRuntime_.Session().HasUnsavedChanges() == dirtyBefore,
            L"render and artifact attachment preserve history revision stateVersion and dirty");
        const auto successPixels = currentImage_ ? currentImage_->srgbPixels : std::vector<BYTE>{};
        const auto missesBeforeSlider = restorePreviewMisses_;
        SetEditorParameterValue(EditorParameterKind::AutoStrength, 40.0f);
        check(editWorkspaceRuntime_.Session().Checkpoint(L"Restore strength 40"),
            L"slider change creates one semantic history entry");
        check(restorePreviewMisses_ == missesBeforeSlider && !editWorkspaceRuntime_.RestoreRequestActive() &&
            currentImage_ && currentImage_->srgbPixels != successPixels,
            L"slider revisit composes canonical artifact without another SDK miss");
        check(editWorkspaceRuntime_.Session().Undo(), L"production session Undo restores previous intent");
        // Keep the old GPU resident under the same semantic key while a new
        // CPU payload is composed, exercising the exact payload binding.
        editWorkspaceRuntime_.ClearRenderedPreviewCache();
        check(RefreshEditSessionPreview() && restorePreviewMisses_ == missesBeforeSlider &&
            currentImage_ && currentImage_->srgbPixels == successPixels,
            L"Undo artifact revisit is pixel-stable without SDK analysis");
        fasticc::GpuFrameEntry rebound{};
        check(imageCache_.TouchGpuFrame(LogicalCacheKey(editWorkspaceRuntime_.MakeGpuPreviewKey({})), rebound) &&
            rebound.payloadBinding.lock().get() == currentImage_.get() &&
            fasticc::MatchesGpuFramePayload(rebound, currentImage_),
            L"same-key GPU revisit replaces the stale resident with the new exact CPU payload");
        check(editWorkspaceRuntime_.Session().Redo(), L"production session Redo restores slider intent");
        dropPreview();
        check(RefreshEditSessionPreview() && restorePreviewMisses_ == missesBeforeSlider,
            L"Redo artifact revisit stays on the production compose path");

        // Byte-pressure trimming intentionally retains the most recent entry.
        // Exercise the actual entry-eviction API to force this artifact out.
        restoreArtifactCache_.Trim(0u);
        check(restoreArtifactCache_.Size() == 0u, L"artifact entry eviction removes the canonical cache record");
        dropPreview();
        check(RefreshEditSessionPreview() && waitRestore() && restoreArtifactCache_.Size() == 1u &&
            restorePreviewMisses_ == missesBeforeSlider + 1u,
            L"artifact eviction triggers one bounded asynchronous recomputation");

        restoreArtifactCache_.Clear();
        dropPreview();
        controlledRestoreDelayMs_.store(300u);
        RefreshEditSessionPreview();
        const auto oldToken = pendingRestorePreviewToken_;
        const auto oldState = CurrentEditSessionState();
        SetEditorParameterValue(EditorParameterKind::AutoStrength, 20.0f);
        SetEditorParameterValue(EditorParameterKind::AutoStrength, 40.0f);
        const auto newestToken = pendingRestorePreviewToken_;
        check(!editWorkspaceRuntime_.IsRestoreRequestCurrent(oldToken) &&
            editWorkspaceRuntime_.IsRestoreRequestCurrent(newestToken) &&
            newestToken.generation > oldToken.generation,
            L"A-B-A intent transition retires the original request identity");
        controlledRestoreDelayMs_.store(0u);
        check(waitRestore() && fasticc::HistoryEquivalent(oldState, CurrentEditSessionState()),
            L"late cancelled results cannot overwrite the current A intent");
        editWorkspaceRuntime_.JoinRecipePreviewWorkers();
        DrainRestorePreviewCompletions();

        restoreArtifactCache_.Clear();
        dropPreview();
        controlledRestorePostFailure_.store(true);
        check(RefreshEditSessionPreview(), L"failed-post injection starts a real Restore request");
        const bool retained = waitFor([&]() { return restorePreviewMailbox_.PendingCount() != 0u; });
        controlledRestorePostFailure_.store(false);
        check(retained && waitRestore() && restoreArtifactCache_.Size() == 1u,
            L"next owner action consumes retained completion after failed UI publication");
        saveCopy(true);
        restoreArtifactCache_.Clear();
        dropPreview();
        const auto beforeFailure = currentImage_;
        controlledRestoreExecutionFailure_.store(true);
        const bool failureStarted = RefreshEditSessionPreview();
        controlledRestoreExecutionFailure_.store(false);
        check(failureStarted && waitRestore() &&
            lastRestorePreviewStatus_ == fasticc::RestoreSdkRunStatus::Failed &&
            currentImage_.get() == beforeFailure.get() && restoreArtifactCache_.Size() == 0u,
            L"worker exception reports typed Failed without replacing pixels or storing an artifact");
        restoreSdkEnvironment();
        controlledRestoreDelayMs_.store(0u);
        controlledRestorePostFailure_.store(false);
        editWorkspaceRuntime_.Session().MarkSaved();
        dirty_ = false;
        fasticc::AppendDiagnosticLog(L"RESTORE_PRODUCTION_TEST",
            L"MEASURE coldUiMs=" + std::to_wstring(missUiMs) +
            L" recoveredMs=" + std::to_wstring(recoveryMs) +
            L" asyncMisses=" + std::to_wstring(restorePreviewMisses_));
        fasticc::AppendDiagnosticLog(L"RESTORE_PRODUCTION_TEST",
            L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }
