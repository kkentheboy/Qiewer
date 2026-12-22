// A bounded, explicitly controlled test seam in the real ViewerApp window.
    LRESULT RunControlledDeleteBrowseReplacementTests() {
        if (!ControlledGuiValidationMode() || CurrentSourcePath().empty() || !currentImage_) return -1;
        {
            const auto qualityImage = currentImage_;
            auto cheapFrame = std::make_shared<DecodedImage>(*qualityImage);
            cheapFrame->displayProxy = true;
            cheapFrame->firstFrameOnly = true;
            cheapFrame->progressiveDraft = false;
            currentImage_ = cheapFrame;
            fitMode_ = false;
            actualZoom_ = zoomTarget_ = 4.0f;
            panX_ = 32.0f;
            panY_ = -16.0f;
            panning_ = true;
            auto ready = std::make_unique<AsyncLoadResult>();
            ready->generation = imageLoad_.CurrentGeneration();
            ready->contentRevision = contentMutationRevision_;
            ready->path = CurrentSourcePath();
            ready->identity = displayedSourceIdentity_;
            ready->result = S_OK;
            ready->image = qualityImage;
            ready->foregroundPreview = true;
            ready->ticket = viewerPipeline_.Begin(fasticc::ViewerPipelineLane::Foreground, ToLower(ready->path));
            imageLoad_.BeginForegroundDecode(ready->ticket);
            HandleAsyncImageReady(ready.release());
            TryCommitPendingFullResolutionIfStable();
            panning_ = false;
            if (!pendingFullResolutionResult_ || currentImage_ != cheapFrame) return 5;
            stableFullResolutionCommitDeadline_ = 0u;
            TryCommitPendingFullResolutionIfStable();
            if (currentImage_ != qualityImage || fitMode_ || actualZoom_ != 4.0f ||
                zoomTarget_ != 4.0f || panX_ != 32.0f || panY_ != -16.0f) return 6;
        }
        {
            // Reproduce independent lanes finishing out of order: Native is
            // already presented when the original settled foreground Fit arrives.
            const auto native = currentImage_;
            const auto nativeBitmap = bitmap_;
            if (!native || native->displayProxy || native->fromRawPreview ||
                !displayedSourceIdentity_.valid) return 20;
            auto fit = std::make_shared<DecodedImage>(*native);
            fit->sourceWidth = native->width;
            fit->sourceHeight = native->height;
            fit->width = std::max(1u, native->width / 2u);
            fit->height = std::max(1u, native->height / 2u);
            fit->maximumDecodedEdge = std::max(fit->width, fit->height);
            fit->displayProxy = true;
            fit->srgbPixels.resize(static_cast<std::size_t>(fit->width) * fit->height * 4u);
            if (!fit->displayPixels.empty()) fit->displayPixels.resize(fit->srgbPixels.size());
            auto late = std::make_unique<AsyncLoadResult>();
            late->generation = imageLoad_.CurrentGeneration();
            late->contentRevision = contentMutationRevision_;
            late->path = CurrentSourcePath();
            late->identity = displayedSourceIdentity_;
            late->image = fit;
            late->result = S_OK;
            auto differentVersion = *late;
            ++differentVersion.identity.fileSize;
            if (RetainLateForegroundFitAfterNative(differentVersion)) return 22;
            auto unknownVersion = *late;
            unknownVersion.identity = {};
            if (RetainLateForegroundFitAfterNative(unknownVersion)) return 23;
            auto differentDisplay = *late;
            differentDisplay.image = std::make_shared<DecodedImage>(*fit);
            differentDisplay.image->displayColor.profile.identity += "different-display";
            if (RetainLateForegroundFitAfterNative(differentDisplay)) return 24;
            late->ticket = viewerPipeline_.Begin(fasticc::ViewerPipelineLane::Foreground, ToLower(late->path));
            auto stagedLate = std::make_unique<AsyncLoadResult>(*late);
            imageLoad_.BeginForegroundDecode(late->ticket);
            HandleAsyncImageReady(late.release());
            const bool preserved = currentImage_ == native && bitmap_ == nativeBitmap &&
                !fitMode_ && actualZoom_ == 4.0f && zoomTarget_ == 4.0f &&
                panX_ == 32.0f && panY_ == -16.0f && !imageLoad_.HasForegroundDecodeOwner();
            fasticc::AppendDiagnosticLog(L"INPUT_TEST", preserved
                ? L"PASS late foreground Fit retains displayed Native and view, retiring its own owner"
                : L"FAIL late foreground Fit retains displayed Native and view, retiring its own owner");
            if (!preserved) return 21;
            if (CommitZoomDetailUpgradeAtomic(std::move(stagedLate)) || currentImage_ != native ||
                bitmap_ != nativeBitmap ||
                imageCache_.LookupInteractiveDisplayProxy(LogicalCacheKey(CurrentSourcePath()),
                    displayedSourceIdentity_).image != fit) return 25;
            fasticc::AppendDiagnosticLog(L"INPUT_TEST",
                L"PASS late Fit atomic swap retains Native, caches the proxy and distinguishes source/display versions");
            StoreCachedImage(CurrentSourcePath(), native, &displayedSourceIdentity_);
            const auto nativeEpoch = imageLoad_.CurrentUpgradeEpoch();
            currentImage_ = fit;
            RequestZoomDetailForTarget(4.0f);
            if (imageLoad_.CurrentUpgradeEpoch() != nativeEpoch ||
                (currentImage_ != native && !PendingFullResolutionHasNativeDetail())) return 26;
            CancelPendingFullResolutionCommit();
            currentImage_ = native;
            fitMode_ = false;
            actualZoom_ = zoomTarget_ = 4.0f;
            panX_ = 32.0f;
            panY_ = -16.0f;
            fasticc::AppendDiagnosticLog(L"INPUT_TEST",
                L"PASS zoom reuses completed Native cache without dispatching another decode");
        }
        const auto root = std::filesystem::path(CurrentSourcePath()).parent_path();
        const auto a = (root / L"A.png").wstring();
        const auto b = (root / L"B.png").wstring();
        const auto c = (root / L"C.png").wstring();
        const auto model = (root / L"nearby.obj").wstring();
        const auto pdf = (root / L"nearby.pdf").wstring();
        const auto pumpUntil = [&](const auto& ready) {
            const auto deadline = GetTickCount64() + 2000u;
            while (!ready() && GetTickCount64() < deadline) {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0u, 0u, PM_REMOVE)) {
                    TranslateMessage(&message);
                    DispatchMessageW(&message);
                }
                Sleep(5u);
            }
            return ready();
        };
        // Input routing also injects provisional, explicit and thumbnail-only
        // sources. Start this scenario with a real ordinary folder commit.
        OpenResolvedPath(a);
        DispatchDeferredFolderScan();
        if (!pumpUntil([&] { return CurrentImageActuallyDisplays(a) && !folderBrowse_.FolderScanPending() &&
                folderBrowse_.CompleteFolderProjectionPolicy() != fasticc::PathCasePolicy::Unknown; })) return 7;
        const auto originalFiles = files_;
        QueueThumbnailDirectoryScan(root.wstring());
        if (!pumpUntil([&] { return !folderBrowse_.FolderScanPending(); }) ||
            folderBrowse_.CompleteFolderProjectionPolicy() == fasticc::PathCasePolicy::Unknown) return 18;
        const auto folderGeneration = folderBrowse_.CurrentScanGeneration();
        const auto itemCount = ThumbnailBrowserChildFolders().size() + NormalThumbnailBrowserCandidateIndices().size();
        for (std::size_t item = ThumbnailBrowserChildFolders().size(); item < itemCount; ++item) {
            const auto path = NormalThumbnailBrowserImagePathForItem(item);
            if (path && LogicalCacheKey(*path) == LogicalCacheKey(b)) {
                OpenNormalThumbnailBrowserItem(item);
                break;
            }
        }
        if (!SamePath(CurrentSourcePath(), b) || folderBrowse_.InitialPathResolvePending() ||
            !pumpUntil([&] { return CurrentImageActuallyDisplays(b); }) ||
            files_ != originalFiles || folderBrowse_.CurrentScanGeneration() != folderGeneration) return 8;

        // Re-enter while the close transition is still holding the selected
        // image. Re-entry has to restore the native search control and release
        // the old close presentation even before the next focus change.
        normalThumbnailBrowserState_.visible = true;
        normalThumbnailBrowserState_.closing = true;
        normalThumbnailBrowserState_.selectedPath = b;
        HideThumbnailSearchEdit();
        ExecuteShortcutAction(fasticc::ShortcutAction::ToggleThumbnailBrowser, 'F');
        if (!normalThumbnailBrowserState_.visible || normalThumbnailBrowserState_.closing ||
            !normalThumbnailBrowserState_.selectedPath.empty() || !thumbnailSearchEdit_ ||
            (GetWindowLongPtrW(thumbnailSearchEdit_, GWL_STYLE) & WS_VISIBLE) == 0) return 19;

        normalThumbnailSelection_ = {c, a};
        OpenNormalThumbnailSelectionInCompare();
        if (!pumpUntil([&] { return workspaceMode_ == WorkspaceMode::Compare &&
                SamePath(CurrentSourcePath(), c); }) || files_ != originalFiles ||
            folderBrowse_.CompleteFolderProjectionPolicy() == fasticc::PathCasePolicy::Unknown) return 9;
        StartCompareLoadForRole(FileImageLoadSource(b), CompareRole::Original, CompareLoadReason::ManualOpen);
        if (!pumpUntil([&] {
                const auto original = compareSession_.SnapshotPane(CompareRoleIndex(CompareRole::Original));
                return SamePath(original.path, b) && original.image && original.identity.valid;
            })) return 10;
        const auto compareFolderGeneration = folderBrowse_.CurrentScanGeneration();
        ExitCompareWorkspace();
        if (!CurrentImageActuallyDisplays(b) || files_ != originalFiles ||
            folderBrowse_.CurrentScanGeneration() != compareFolderGeneration) return 11;

        compression_.Clear();
        compression_.sourcePath = b;
        compression_.sourceIdentity = QueryFileIdentity(b);
        compression_.temporaryPath = (root / L"verified-browse-stage.tmp").wstring();
        compression_.finalPath = b;
        if (!SaveImageToChosenPath(*currentImage_, compression_.temporaryPath, GUID_ContainerFormatPng, {},
                nullptr, nullptr, nullptr, {}, nullptr, -1, false, 0u, {}, &compression_.stagedIdentity)) return 12;
        const auto added = CompressionCopyFinalPath(b, compression_.finalPath);
        SetWorkspaceMode(WorkspaceMode::CompressionCompare);
        CreateCompressionCopy();
        const auto addedIdentity = QueryFileIdentity(added);
        if (!addedIdentity.valid || !SamePath(CurrentSourcePath(), added) ||
            !folderBrowse_.IsLiveFolderReconcile() || !folderBrowse_.FolderScanPending() ||
            !NavigationIndexForPath(added) || !NavigationIndexForPath(b)) return 13;
        const auto serial = navigationActiveSerial_;
        Navigate(-1);
        if (!SamePath(CurrentSourcePath(), b) || navigationActiveSerial_ != serial + 1u ||
            HasPendingNavigationSteps()) return 14;
        NavigateTo(*NavigationIndexForPath(added), true);
        if (!pumpUntil([&] { return !folderBrowse_.FolderScanPending() &&
                CurrentImageActuallyDisplays(added); })) return 15;
        if (!fasticc::FileCommitTransaction::DeleteOwnedFile(added, addedIdentity)) return 16;
        InvalidateCachedPath(added);
        DeletePhotoAsyncResult verifiedDeletion{};
        verifiedDeletion.success = true;
        verifiedDeletion.displayPath = added;
        verifiedDeletion.paths = {added};
        verifiedDeletion.neighbor = b;
        RefreshFolderAfterImageDeletion(verifiedDeletion);
        if (!SamePath(CurrentSourcePath(), b) || NavigationIndexForPath(added) ||
            !folderBrowse_.IsLiveFolderReconcile() || !folderBrowse_.FolderScanPending() ||
            !pumpUntil([&] { return !folderBrowse_.FolderScanPending(); })) return 17;

        const auto refresh = [&](const std::wstring& deleted, const std::wstring& preferred,
                                 std::vector<std::wstring> files, bool resetAnimation = false) {
            BeginDeleteReplacement(deleted, 1);
            folderBrowse_.SetPendingFolderPath(preferred);
            auto result = std::make_unique<FolderScanAsyncResult>();
            result->generation = folderBrowse_.NextScanGeneration();
            result->ticket = folderBrowse_.BeginScanAuthority(preferred);
            result->refresh = true;
            result->postDeleteSelection = fasticc::PostDeleteBrowseSelection{deleted, 1};
            result->snapshot.requestedPath = preferred;
            result->snapshot.scanSucceeded = true;
            result->snapshot.files = std::move(files);
            if (resetAnimation) ResetDeleteVisualState();
            HandleFolderScanReady(result.release());
        };
        // Inject settled scan snapshots at the same commit used by a native
        // delete, with no filesystem removal or Shell invocation.
        refresh(a, b, {model, pdf, b, c});
        if (!SamePath(CurrentSourcePath(), b)) return 1;
        refresh(b, a, {model, pdf, c});
        if (!SamePath(CurrentSourcePath(), c)) return 2;
        // Undo clears animation as soon as restoration starts. The already
        // admitted delete scan may still commit before restoration finishes.
        refresh(c, c, {model, pdf}, true);
        if (!CurrentSourcePath().empty() || currentImage_) return 3;

        files_ = {a, b, c};
        currentIndex_ = 0u;
        folderBrowse_.InstallExplicitInputSource(files_);
        DeletePhotoAsyncResult result{};
        result.paths = {a};
        result.displayPath = a;
        result.neighbor = b;
        RefreshFolderAfterImageDeletion(result);
        if (folderBrowse_.ExplicitInputSource() != std::vector<std::wstring>{b, c} ||
            !SamePath(CurrentSourcePath(), b)) return 4;
        return 0;
    }

    LRESULT RunControlledDropCollectionTests() {
        if (!ControlledGuiValidationMode() || !currentImage_ || CurrentSourcePath().empty()) return -1;
        const auto source = CurrentSourcePath();
        const auto root = std::filesystem::path(source).parent_path();
        const auto second = (root / L"drop-second.png").wstring();
        const auto third = (root / L"drop-third.png").wstring();
        const auto fourth = (root / L"drop-fourth.png").wstring();
        const auto fifth = (root / L"drop-fifth.png").wstring();
        if (!SaveImageToChosenPath(*currentImage_, second, GUID_ContainerFormatPng, {}) ||
            !SaveImageToChosenPath(*currentImage_, third, GUID_ContainerFormatPng, {}) ||
            !SaveImageToChosenPath(*currentImage_, fourth, GUID_ContainerFormatPng, {}) ||
            !SaveImageToChosenPath(*currentImage_, fifth, GUID_ContainerFormatPng, {})) {
            return -1;
        }
        int failures = 0;
        const auto check = [&](bool ok, const wchar_t* label) {
            if (!ok) ++failures;
            fasticc::AppendDiagnosticLog(L"DROP_COLLECTION_TEST", std::wstring(ok ? L"PASS " : L"FAIL ") + label);
        };
        const auto pumpUntil = [&](const auto& predicate) {
            const auto deadline = GetTickCount64() + 12000u;
            while (!predicate() && GetTickCount64() < deadline) {
                MSG message{};
                while (PeekMessageW(&message, nullptr, 0u, 0u, PM_REMOVE)) {
                    TranslateMessage(&message); DispatchMessageW(&message);
                }
                Sleep(5u);
            }
            return predicate();
        };
        const auto returnToNormal = [&]() {
            if (workspaceMode_ == WorkspaceMode::Compare) ExitCompareWorkspace();
            return pumpUntil([&] {
                return workspaceMode_ == WorkspaceMode::Normal && currentImage_ && bitmap_ &&
                    SamePath(CurrentSourcePath(), source);
            });
        };
        const auto makeDrop = [&](const std::vector<std::wstring>& paths) {
            std::wstring names;
            for (const auto& path : paths) { names += path; names.push_back(L'\0'); }
            names.push_back(L'\0');
            HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, sizeof(DROPFILES) + names.size() * sizeof(wchar_t));
            auto* data = static_cast<DROPFILES*>(GlobalLock(memory));
            if (!data) return static_cast<HDROP>(nullptr);
            data->pFiles = sizeof(DROPFILES); data->fWide = TRUE; data->fNC = FALSE;
            RECT rect{}; GetClientRect(hwnd_, &rect);
            data->pt = {(rect.left + rect.right) / 2, (rect.top + rect.bottom) / 2};
            memcpy(reinterpret_cast<BYTE*>(data) + sizeof(DROPFILES), names.data(), names.size() * sizeof(wchar_t));
            GlobalUnlock(memory);
            return reinterpret_cast<HDROP>(memory);
        };

        PIDLIST_ABSOLUTE folderPidl = ILCreateFromPathW(root.c_str());
        PIDLIST_ABSOLUTE firstPidl = ILCreateFromPathW(second.c_str());
        PIDLIST_ABSOLUTE secondPidl = ILCreateFromPathW(source.c_str());
        IDataObject* oleInput = nullptr;
        if (folderPidl && firstPidl && secondPidl) {
            PCUITEMID_CHILD children[]{ILFindLastID(firstPidl), ILFindLastID(secondPidl)};
            check(SUCCEEDED(SHCreateDataObject(folderPidl, 2u, children, nullptr, IID_PPV_ARGS(&oleInput))),
                L"real Shell data object supplies the OLE CF_HDROP input");
        }
        if (oleInput) {
            std::wstring first;
            UINT count = 0u;
            std::vector<std::wstring> ordered;
            check(ExtractFirstDroppedImagePath(oleInput, first, &count, &ordered) && count == 2u &&
                ordered == std::vector<std::wstring>{second, source}, L"OLE transport retains the same ordered paths");
            RECT client{}; GetClientRect(hwnd_, &client);
            POINT center{client.right / 2, client.bottom / 2}; ClientToScreen(hwnd_, &center);
            DWORD effect = DROPEFFECT_COPY;
            HandleOleDrop(oleInput, 0u, POINTL{center.x, center.y}, &effect);
            check(effect == DROPEFFECT_COPY &&
                pumpUntil([&] {
                    return workspaceMode_ == WorkspaceMode::Compare &&
                        SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare1)], second);
                }) &&
                compareSession_.Layout() == CompareLayout::TwoVertical &&
                SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)], source) &&
                SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare1)], second) &&
                !folderBrowse_.HasExplicitInputSource(),
                L"real OLE Drop deduplicates current image + dropped selection into 2-pane Compare");
            oleInput->Release();
            check(returnToNormal(), L"exit Compare returns cleanly to Normal mode");
        } else check(false, L"OLE fixture must be available");
        if (folderPidl) CoTaskMemFree(folderPidl);
        if (firstPidl) CoTaskMemFree(firstPidl);
        if (secondPidl) CoTaskMemFree(secondPidl);

        {
            HDROP drop = makeDrop({second, third});
            check(drop != nullptr, L"3-image HDROP fixture created");
            HandleDropFiles(drop);
            check(pumpUntil([&] {
                    return workspaceMode_ == WorkspaceMode::Compare &&
                        SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare1)], second) &&
                        SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare2)], third);
                }) &&
                compareSession_.Layout() == CompareLayout::ThreeColumns &&
                SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)], source) &&
                SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare1)], second) &&
                SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare2)], third) &&
                !folderBrowse_.HasExplicitInputSource(),
                L"WM_DROPFILES with 2 dropped + 1 current enters ThreeColumns Compare");
            check(returnToNormal(), L"exit ThreeColumns Compare returns cleanly to Normal mode");
        }

        {
            HDROP drop = makeDrop({second, third, fourth});
            check(drop != nullptr, L"4-image HDROP fixture created");
            HandleDropFiles(drop);
            check(pumpUntil([&] {
                    return workspaceMode_ == WorkspaceMode::Compare &&
                        SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare1)], second) &&
                        SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare2)], third) &&
                        SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare3)], fourth);
                }) &&
                compareSession_.Layout() == CompareLayout::FourGrid &&
                SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)], source) &&
                SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare1)], second) &&
                SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare2)], third) &&
                SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare3)], fourth),
                L"WM_DROPFILES with 3 dropped + 1 current enters FourGrid Compare");
            check(returnToNormal(), L"exit FourGrid Compare returns cleanly to Normal mode");
        }

        {
            HDROP drop = makeDrop({source, second, third, fourth, fifth});
            check(drop != nullptr, L"5-image HDROP fixture created");
            HandleDropFiles(drop);
            check(pumpUntil([&] { return workspaceMode_ == WorkspaceMode::Compare; }) &&
                compareSession_.Layout() == CompareLayout::FourGrid &&
                CompareCandidateStripVisible() && !compareCandidateStripCollapsed_ &&
                compareSession_.VisibleCandidates().size() == 5u &&
                !folderBrowse_.HasExplicitInputSource(),
                L"WM_DROPFILES with 5 unique images (including current) enters FourGrid + candidate strip without duplicating current");
            check(returnToNormal(), L"exit 5-image Compare returns cleanly to Normal mode");
        }

        {
            toastText_.clear();
            HDROP drop = makeDrop({source, source});
            check(drop != nullptr, L"duplicate-current HDROP fixture created");
            HandleDropFiles(drop);
            check(workspaceMode_ == WorkspaceMode::Normal &&
                !folderBrowse_.HasExplicitInputSource() &&
                toastText_.find(L"至少需要 2 张不同图片") != std::wstring::npos,
                L"dropping only duplicates of current image stays in Normal with explicit toast");
        }

        {
            HDROP drop = makeDrop({second, (root / L"absent.png").wstring(), (root / L"separate.pdf").wstring()});
            check(drop != nullptr, L"mixed HDROP fixture created");
            HandleDropFiles(drop);
            check(pumpUntil([&] {
                    return workspaceMode_ == WorkspaceMode::Compare &&
                        SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare1)], second);
                }) &&
                compareSession_.Layout() == CompareLayout::TwoVertical &&
                SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)], source) &&
                SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare1)], second) &&
                !folderBrowse_.HasExplicitInputSource(),
                L"mixed drop filters missing/standalone entries and enters Compare with valid 2D pairs");
            check(returnToNormal(), L"exit mixed-drop Compare returns cleanly to Normal mode");
        }

        StartInitialPathResolve(source, {source, second}, 2u);
        check(pumpUntil([&] { return folderBrowse_.ExplicitInputSource() == std::vector<std::wstring>{source, second}; }),
            L"explicit resolver source primitive still works when directly invoked");
        const auto preserved = files_;
        const auto oldCapture = gControlledFileSafetyDialogCapture;
        gControlledFileSafetyDialogCapture = true;
        dirty_ = true;
        OpenResolvedPath(source, {}, nullptr, {source, second});
        check(files_ == preserved && folderBrowse_.ExplicitInputSource() == preserved,
            L"dirty cancel preserves committed collection and navigation");
        dirty_ = false;
        gControlledFileSafetyDialogCapture = oldCapture;
        const auto oldRequest = folderBrowse_.BeginInitialPathAuthority(L"old-drop");
        (void)folderBrowse_.BeginInitialPathAuthority(L"new-drop");
        OpenResolvedPath(second, {}, nullptr, {second}, {}, &oldRequest);
        check(files_ == preserved && folderBrowse_.ExplicitInputSource() == preserved,
            L"obsolete initial ticket cannot install a collection after admission");
        StartInitialPathResolve(source, {source, second}, 2u);
        StartInitialPathResolve(second, {second}, 1u);
        check(pumpUntil([&] { return folderBrowse_.ExplicitInputSource() == std::vector<std::wstring>{second}; }),
            L"newest input request retires the older resolver result");
        OpenResolvedPath(source);
        check(!folderBrowse_.HasExplicitInputSource(), L"accepted ordinary Open retires explicit input source");
        fasticc::AppendDiagnosticLog(L"DROP_COLLECTION_TEST", L"COMPLETE failures=" + std::to_wstring(failures));
        return failures;
    }

// It sends input through WndProc/subclasses; command-entry sinks prevent disk,
// clipboard and navigation side effects. Ordinary runs cannot invoke this seam.
    LRESULT RunControlledInputRoutingTests() {
        if (!ControlledGuiValidationMode() || !currentImage_ || files_.empty()) return -1;
        int failures = 0;
        int checks = 0;
        const auto check = [&](bool value, const wchar_t* label) {
            ++checks;
            if (!value) ++failures;
            fasticc::AppendDiagnosticLog(L"INPUT_TEST", std::wstring(value ? L"PASS " : L"FAIL ") + label);
        };
        const auto root = std::filesystem::path(CurrentSourcePath()).parent_path();
        const std::wstring a = (root / L"A.png").wstring();
        const std::wstring b = (root / L"B.png").wstring();
        const std::wstring c = (root / L"C.png").wstring();
        const auto sameInputIdentity = [](const FileIdentityRecord& left,
                                          const FileIdentityRecord& right) {
            return (!left.valid && !right.valid) || SameFileIdentity(left, right);
        };
        const auto sameInputMembers = [&](const auto& left, const auto& right) {
            if (left.size() != right.size()) return false;
            for (std::size_t index = 0u; index < left.size(); ++index) {
                if (!SamePath(left[index].first, right[index].first) ||
                    !sameInputIdentity(left[index].second, right[index].second)) return false;
            }
            return true;
        };
        const auto originalSettings = settings_;
        settings_ = fasticc::AppSettings{};
        settings_.uiAnimations = false;
        settings_.confirmDelete = false;
        controlledInputCapture_ = true;
        {
            // A hidden ancestor must not make a still-WS_VISIBLE child appear
            // already hidden to the shared toolbar visibility helper.
            HWND hiddenParent = CreateWindowExW(0, L"STATIC", L"", WS_CHILD,
                0, 0, 16, 16, hwnd_, nullptr, GetModuleHandleW(nullptr), nullptr);
            HWND child = hiddenParent ? CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
                0, 0, 8, 8, hiddenParent, nullptr, GetModuleHandleW(nullptr), nullptr) : nullptr;
            check(hiddenParent && child, L"hidden parent visibility regression setup");
            if (child) {
                const auto ownsVisibleStyle = [child]() {
                    return (GetWindowLongPtrW(child, GWL_STYLE) & WS_VISIBLE) != 0;
                };
                check(!IsWindowVisible(child) && ownsVisibleStyle(),
                    L"hidden ancestor masks effective visibility but not the child style");
                check(SetControlVisibleIfChanged(child, false) && !ownsVisibleStyle(),
                    L"retiring child clears own visibility while ancestor is hidden");
                check(!SetControlVisibleIfChanged(child, false), L"repeated hide is idempotent");
                check(SetControlVisibleIfChanged(child, true) && ownsVisibleStyle(),
                    L"incoming child restores own visibility while ancestor is hidden");
                check(!SetControlVisibleIfChanged(child, true), L"repeated show is idempotent");
            }
            if (hiddenParent) DestroyWindow(hiddenParent);
        }
        {
            // Drive the production NumericScrub subclass with a disposable
            // child. No document, setting, clipboard or file is changed.
            int ended = 0, committed = 0, values = 0;
            bool hideOnBegin = false;
            HWND field = CreateWindowExW(0, L"EDIT", L"10",
                WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_AUTOHSCROLL,
                0, 0, Ui(100), Ui(28), hwnd_, nullptr, instance_, nullptr);
            check(field != nullptr, L"numeric scrub lifecycle regression setup");
            if (field) {
                fasticc::numeric_scrub::NumericScrubCallbacks cb{};
                cb.getValue = [] { return 10.0; };
                cb.onBeginScrub = [&] { if (hideOnBegin) ShowWindow(field, SW_HIDE); };
                cb.onScrubValue = [&](double, fasticc::numeric_scrub::ScrubModifier) { ++values; };
                cb.onEndScrub = [&](bool commit, bool, double) { ++ended; if (commit) ++committed; };
                check(fasticc::numeric_scrub::AttachNumericScrubEdit(field, std::move(cb)),
                    L"attach production numeric scrub subclass");
                const auto begin = [&] {
                    SetFocus(hwnd_);
                    SendMessageW(field, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(3, 3));
                    SendMessageW(field, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(Ui(70), 3));
                    return fasticc::numeric_scrub::IsNumericScrubDragging(field);
                };
                check(begin(), L"numeric scrub enters actual captured drag");
                ShowWindow(field, SW_HIDE);
                check(ended == 1 && committed == 0 && GetCapture() != field,
                    L"hiding captured numeric edit cancels once and releases capture");
                ShowWindow(field, SW_SHOWNA);
                SendMessageW(field, WM_LBUTTONUP, 0, MAKELPARAM(3, 3));
                check(ended == 1, L"stale mouse-up does not commit a cancelled numeric edit");
                check(begin(), L"numeric scrub restarts after show");
                EnableWindow(field, FALSE);
                check(ended == 2 && committed == 0 && GetCapture() != field,
                    L"disabling captured numeric edit cancels once");
                EnableWindow(field, TRUE);
                check(begin(), L"numeric scrub restarts after enable");
                SendMessageW(field, WM_CANCELMODE, 0, 0);
                check(ended == 3 && committed == 0 && GetCapture() != field,
                    L"cancel mode releases capture and does not commit");
                check(begin(), L"numeric scrub restarts after cancel mode");
                SendMessageW(field, WM_LBUTTONUP, 0, MAKELPARAM(Ui(70), 3));
                check(ended == 4 && committed == 1,
                    L"ordinary numeric mouse-up commits exactly once");
                // A click followed by double click must never call reset.
                SetFocus(hwnd_);
                SendMessageW(field, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(3, 3));
                SendMessageW(field, WM_LBUTTONUP, 0, MAKELPARAM(3, 3));
                check(GetFocus() == field, L"numeric single click enters text editing");
                SendMessageW(field, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(3, 3));
                SendMessageW(field, WM_LBUTTONUP, 0, MAKELPARAM(3, 3));
                DWORD selStart = 0, selEnd = 0;
                SendMessageW(field, EM_GETSEL, reinterpret_cast<WPARAM>(&selStart),
                    reinterpret_cast<LPARAM>(&selEnd));
                check(selStart == 0 && selEnd == 2 && ended == 4,
                    L"numeric double click selects text without starting a drag");
                fasticc::numeric_scrub::BlurNumericScrubOnOutsideClick(hwnd_);
                check(GetFocus() == hwnd_, L"outside click releases numeric focus");
                hideOnBegin = true;
                const int beforeReentry = values;
                check(!begin() && ended == 5 && values == beforeReentry && committed == 1,
                    L"reentrant hide during numeric begin cannot publish a stale drag value");
                hideOnBegin = false;
                ShowWindow(field, SW_SHOWNA);
                check(begin(), L"numeric scrub restarts after reentrant cancellation");
                DestroyWindow(field);
                check(ended == 6 && committed == 1 && GetCapture() != field,
                    L"destroying captured numeric edit cancels once without a commit");
                SetFocus(hwnd_);
            }
        }
        {
            InvalidateRect(hwnd_, nullptr, FALSE);
            UpdateWindow(hwnd_);
            const auto compact = currentImageInfoHitRect_;
            const auto badge = currentImageFormatBadgeRect_;
            const auto mouseAt = [&](UINT message, const D2D1_RECT_F& rect) {
                SendMessageW(hwnd_, message, message == WM_LBUTTONUP ? 0u : MK_LBUTTON,
                    MAKELPARAM(static_cast<int>((rect.left + rect.right) / 2.0f),
                        static_cast<int>((rect.top + rect.bottom) / 2.0f)));
            };
            const bool originalFit = fitMode_;
            mouseAt(WM_LBUTTONDOWN, compact);
            mouseAt(WM_LBUTTONUP, compact);
            UpdateWindow(hwnd_);
            const auto expanded = currentImageInfoHitRect_;
            check(currentImageInfoExpanded_ && expanded.top < compact.top &&
                expanded.left == compact.left && expanded.right == compact.right && expanded.bottom == compact.bottom &&
                currentImageFormatBadgeRect_.top == badge.top && currentImageFormatBadgeRect_.left == badge.left,
                L"file information expands upward with the same width and stationary format badge");
            mouseAt(WM_LBUTTONDBLCLK, compact);
            mouseAt(WM_LBUTTONUP, compact);
            check(currentImageInfoExpanded_ && fitMode_ == originalFit,
                L"fast file information clicks retain image zoom");
            const auto details = D2D1::RectF(expanded.left, expanded.top, expanded.right, compact.top);
            mouseAt(WM_LBUTTONDOWN, details);
            mouseAt(WM_LBUTTONUP, details);
            UpdateWindow(hwnd_);
            mouseAt(WM_LBUTTONDBLCLK, details);
            mouseAt(WM_LBUTTONUP, details);
            check(!currentImageInfoExpanded_ && fitMode_ == originalFit,
                L"closing detail rows still consumes the matching double click");
            mouseAt(WM_LBUTTONDBLCLK, badge);
            mouseAt(WM_LBUTTONUP, badge);
            check(fitMode_ == originalFit, L"passive format badge consumes viewport double clicks");
            const auto identity = QueryFileIdentity(a);
            const auto created = FormatModifiedTimeWithUnknown(identity.creationTime, identity.valid, true);
            const auto modified = FormatModifiedTimeWithUnknown(identity.lastWrite, identity.valid, true);
            const auto isFullDateTime = [](const std::wstring& value) {
                return value.size() == 16u && value[4] == L'-' && value[7] == L'-' &&
                    value[10] == L' ' && value[13] == L':';
            };
            check(isFullDateTime(created) && isFullDateTime(modified),
                L"real file dates use full year, month, day and time on one line");
        }
        {
            const auto model = (root / L"nearby.obj").wstring();
            const auto pdf = (root / L"nearby.pdf").wstring();
            auto originalFiles = std::exchange(files_, {c, a, model, pdf, b});
            check(ExistingNeighborForPath(a, {a}) == b,
                L"deletion prefers the next image past adjacent model and PDF over the previous image");
            check(ExistingNeighborForPath(a, {a, b}) == c,
                L"deletion skips other members of the same delete operation");
            files_ = std::move(originalFiles);
            check(ImageIndexAfterDeletion({model, pdf, c}, a, b) == 2u &&
                ImageIndexAfterDeletion({model, pdf, a}, a, b) == std::nullopt,
                L"refresh after deletion falls back only to an image or clears the view");
        }
        // The same native state query guards the GetMessage Escape forwarding
        // for embedded PSD/AI. Check both the combo and editable child target.
        HWND escapeComboHost = CreateWindowExW(0, L"STATIC", L"", WS_CHILD | WS_VISIBLE,
            20, 40, 200, 180, hwnd_, nullptr, instance_, nullptr);
        HWND escapeCombo = CreateWindowExW(0, L"COMBOBOX", L"",
            WS_CHILD | WS_VISIBLE | CBS_DROPDOWN, 20, 40, 180, 150,
            escapeComboHost, nullptr, instance_, nullptr);
        SendMessageW(escapeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"A"));
        SendMessageW(escapeCombo, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(L"B"));
        SendMessageW(escapeCombo, CB_SETCURSEL, 0, 0);
        COMBOBOXINFO escapeComboInfo{sizeof(COMBOBOXINFO)};
        const bool escapeComboReady = escapeCombo && GetComboBoxInfo(escapeCombo, &escapeComboInfo);
        check(escapeComboReady && !ExpandedNativeComboOwnsEscape(escapeCombo),
            L"closed native Combo leaves completed Esc to workspace routing");
        SetFocus(escapeComboInfo.hwndItem);
        SendMessageW(escapeCombo, CB_SHOWDROPDOWN, TRUE, 0);
        check(escapeComboReady && ExpandedNativeComboOwnsEscape(escapeCombo) &&
            ExpandedNativeComboOwnsEscape(escapeComboInfo.hwndItem) &&
            ExpandedNativeComboOwnsEscape(escapeComboInfo.hwndList),
            L"expanded native Combo, inner Edit and dropdown list retain Esc ownership");
        SendMessageW(escapeCombo, WM_KEYDOWN, VK_ESCAPE, 0);
        check(!ExpandedNativeComboOwnsEscape(escapeCombo) &&
            SendMessageW(escapeCombo, CB_GETCURSEL, 0, 0) == 0,
            L"native Combo Esc closes dropdown without changing selection");
        SetFocus(hwnd_);
        if (escapeComboHost) DestroyWindow(escapeComboHost);
        const auto key = [&](HWND focus, WPARAM vk, bool control = false, bool shift = false, bool alt = false,
            bool repeat = false) {
            BYTE saved[256]{}; GetKeyboardState(saved);
            BYTE state[256]{};
            if (control) state[VK_CONTROL] = 0x80;
            if (shift) state[VK_SHIFT] = 0x80;
            if (alt) state[VK_MENU] = 0x80;
            state[vk & 0xffu] = 0x80;
            SetKeyboardState(state);
            if (focus != hwnd_) { EnableWindow(focus, TRUE); ShowWindow(focus, SW_SHOW); }
            SetFocus(focus);
            SendMessageW(focus, alt ? WM_SYSKEYDOWN : WM_KEYDOWN, vk,
                repeat ? static_cast<LPARAM>(std::uintptr_t{1} << 30u) : 0);
            SendMessageW(focus, alt ? WM_SYSKEYUP : WM_KEYUP, vk, 0);
            SetKeyboardState(saved);
        };
        const auto normal = [&]() {
            pdfRuntime_.ExitDocumentSession();
            SetWorkspaceMode(WorkspaceMode::Normal);
            files_ = {a, b, c}; currentIndex_ = 0u;
            normalThumbnailBrowseFiles_ = files_;
            normalThumbnailBrowseOverrideActive_ = true;
            normalThumbnailBrowseCommittedDirectory_ = root.wstring();
            normalThumbnailRecursiveSearchActive_ = false;
            normalThumbnailRecursiveSearchPending_ = false;
            folderBrowse_.SetFolderScanPending(false);
            folderBrowse_.ThumbnailFilter() = {};
            normalThumbnailBrowserState_.Reset(true);
            normalThumbnailBrowserState_.visible = true;
            normalThumbnailFilterExpanded_ = normalThumbnailSortExpanded_ = false;
            thumbnailSearchIncludeSubfoldersApplied_ = true;
            normalThumbnailSelection_.clear();
            InvalidateNormalThumbnailBrowserCandidateCache();
            EnsureThumbnailSearchEdit();
            SetWindowTextW(thumbnailSearchEdit_, L"");
            thumbnailSearchDraftQuery_.clear();
            CancelThumbnailSearchDebounce();
            controlledInputActions_.clear();
            controlledInputDeleteTarget_.clear();
        };
        const auto compare = [&]() {
            SetWorkspaceMode(WorkspaceMode::Compare);
            compareSession_.ConfigureLayout(CompareLayout::TwoVertical,
                {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3},
                {CompareRole::Original, CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3});
            compareSession_.CommitPaneFilePreview(CompareRoleIndex(CompareRole::Original), a, currentImage_, 0u, false);
            compareSession_.CommitPaneFilePreview(CompareRoleIndex(CompareRole::Compare1), b, currentImage_, 0u, false);
            compareSession_.SetActivePane(1);
            compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = true;
            compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].visible = true;
            LayoutToolbarButtons();
        };
        normal();
        const auto modelMaterialMenu = BuildModelMaterialMenuItems();
        check(workspaceMode_ == WorkspaceMode::Normal && !advancedPreviewHost_.AdvancedActive() &&
            advancedPreviewHost_.ActiveMode() != qiewer::preview::AdvancedPreviewMode::Model3D &&
            modelMaterialMenu.size() == 7u && modelMaterialMenu[0].id == kModelMaterialMenuFirst &&
            modelMaterialMenu[0].text.find(L"原始材质") != std::wstring::npos && !modelMaterialMenu[0].enabled &&
            ModelMaterialPresetForMenuId(modelMaterialMenu[0].id) == qiewer::preview::ModelMaterialPreset::Original &&
              modelMaterialMenu[1].id == kModelMaterialMenuFirst + 1u &&
              !modelMaterialMenu[0].checked && modelMaterialMenu[1].checked &&
              modelMaterialMenu[1].text == L"灰模  Ctrl+2" &&
              ModelMaterialPresetForMenuId(modelMaterialMenu[1].id) == qiewer::preview::ModelMaterialPreset::Gray &&
              modelMaterialMenu[2].text == L"白模  Ctrl+3" && !modelMaterialMenu[2].checked &&
              ModelMaterialPresetForMenuId(modelMaterialMenu[2].id) == qiewer::preview::ModelMaterialPreset::White &&
              modelMaterialMenu[5].text == L"皮肤  Ctrl+6" && !modelMaterialMenu[5].checked &&
              advancedPreviewHost_.ModelMaterialPreview() == qiewer::preview::ModelMaterialPreset::Gray,
              L"model-material menu puts disabled Original first, selects Gray and labels Skin without SSS");
        const auto materialBeforeNon3dCommand = advancedPreviewHost_.ModelMaterialPreview();
        check(HandleModelMaterialCommand(kModelMaterialMenuFirst + 3u) &&
            advancedPreviewHost_.ModelMaterialPreview() == materialBeforeNon3dCommand,
            L"model-material command is consumed without changing host material outside 3D");
        const auto modelShadingMenu = BuildModelShadingMenuItems();
        check(modelShadingMenu.size() == 5u &&
            modelShadingMenu[0].id == kContextModelShadingAngle &&
            !modelShadingMenu[0].enabled &&
            modelShadingMenu[0].text.find(L"平滑着色") != std::wstring::npos &&
            modelShadingMenu[0].text.find(L"30°") != std::wstring::npos &&
            modelShadingMenu[1].id == kContextModelShadingFlat &&
            !modelShadingMenu[1].enabled &&
            modelShadingMenu[1].text.find(L"平直着色") != std::wstring::npos &&
            modelShadingMenu[2].id == kContextModelShadingOriginal &&
              modelShadingMenu[2].enabled && modelShadingMenu[2].checked &&
              !modelShadingMenu[0].checked && !modelShadingMenu[1].checked &&
              modelShadingMenu[2].text.find(L"原始着色") != std::wstring::npos &&
              modelShadingMenu[3].separator &&
            modelShadingMenu[4].id == kContextModelShadingAngleCustom &&
            !modelShadingMenu[4].enabled &&
            advancedPreviewHost_.ModelShadingMode() == qiewer::preview::ModelShadingMode::Original &&
            advancedPreviewHost_.ModelShadingAngleDeg() == qiewer::preview::kDefaultModelShadingAngleDeg,
            L"model-shading menu lists Angle(30)/Flat/Original/custom, defaults Angle to 30 deg, and disables recompute outside realtime 3D");
        for (int context = 0; context < 2; ++context) {
            for (int focusKind = 0; focusKind < 3; ++focusKind) {
                normal(); if (context) compare();
                const HWND focus = focusKind == 0 ? hwnd_ : focusKind == 1 ? thumbnailSearchEdit_ : openButton_;
                folderBrowse_.ThumbnailFilter().filenameQuery = L".png";
                thumbnailSearchDraftQuery_ = L".png";
                SetWindowTextW(thumbnailSearchEdit_, L".png");
                CancelThumbnailSearchDebounce();
                normalThumbnailRecursiveSearchFiles_ = {a, b};
                normalThumbnailRecursiveSearchActive_ = normalThumbnailRecursiveSearchPending_ = true;
                normalThumbnailRecursiveSearchDiscoveredCount_ = 2u;
                const auto generation = folderBrowse_.NextThumbnailScanGeneration();
                thumbnailRecursiveSearchScanGeneration_ = generation;
                const auto ticket = folderBrowse_.BeginScanAuthority(L"input-test-recursive");
                const auto requestedPath = (root / L".qiewer-recursive-search-anchor.jpg").wstring();
                folderBrowse_.SetPendingFolderPath(requestedPath);
                folderBrowse_.SetFolderScanPending(true);
                key(focus, VK_ESCAPE);
                check(ticket.cancellation.IsCancelled() && !folderBrowse_.CanCommitScan(ticket), L"recursive Esc cancels owner ticket");
                check(!normalThumbnailRecursiveSearchPending_ && normalThumbnailRecursiveSearchActive_ &&
                    ThumbnailSearchApplied() && normalThumbnailRecursiveSearchFiles_.size() == 2u &&
                    normalThumbnailRecursiveSearchDiscoveredCount_ == 2u, L"first Esc preserves query and partial results");
                auto batch = std::make_unique<ThumbnailRecursiveSearchBatchAsyncResult>();
                batch->generation = generation; batch->ticket = ticket; batch->query = L".png";
                batch->requestedPath = requestedPath; batch->files = {c};
                SendMessageW(hwnd_, kMessageThumbnailRecursiveSearchBatchReady, 0, reinterpret_cast<LPARAM>(batch.release()));
                auto complete = std::make_unique<FolderScanAsyncResult>();
                complete->generation = generation; complete->ticket = ticket;
                complete->thumbnailRecursiveSearch = true; complete->thumbnailSearchQuery = L".png";
                complete->snapshot.requestedPath = requestedPath; complete->snapshot.scanSucceeded = true; complete->snapshot.files = {c};
                SendMessageW(hwnd_, kMessageFolderScanReady, 0, reinterpret_cast<LPARAM>(complete.release()));
                HandleFolderScanTerminal(generation, false);
                check(normalThumbnailRecursiveSearchFiles_.size() == 2u && !normalThumbnailRecursiveSearchPending_, L"late batch complete and terminal rejected");
                key(focus, VK_ESCAPE);
                check(!ThumbnailSearchApplied() && normalThumbnailRecursiveSearchFiles_.empty() && ThumbnailInputActive(), L"second Esc clears query and keeps current wall");
                key(focusKind == 1 ? thumbnailSearchEdit_ : focus, VK_ESCAPE);
                check(context ? !ComparePaneExplicitThumbnailBrowser(1) && ComparePaneExplicitThumbnailBrowser(0)
                              : !normalThumbnailBrowserState_.visible || normalThumbnailBrowserState_.closing,
                    L"third Esc closes only current wall");
            }
        }
        normal();

        // Browse wheel zoom is deliberately exercised through the production
        // WndProc path.  Keep the controlled action sink out of the way for
        // these viewport-only messages, but retain the existing suite seam and
        // restore every view-owned fixture before the next input cases.
        {
            const bool priorCapture = controlledInputCapture_;
            const bool priorToolbarAutoHide = settings_.toolbarAutoHideEnabled;
            const bool priorCurrentMatchesSource = currentImageMatchesSource_;
            const bool priorFitMode = fitMode_;
            const float priorActualZoom = actualZoom_;
            const float priorZoomTarget = zoomTarget_;
            const float priorPanX = panX_;
            const float priorPanY = panY_;
            const D2D1_POINT_2F priorZoomAnchorImage = zoomAnchorImage_;
            const D2D1_POINT_2F priorZoomAnchorScreen = zoomAnchorScreen_;
            const RECT canvas = ImageCanvasRect();
            const bool fixtureReady = currentImage_ && bitmap_ &&
                canvas.right - canvas.left > 32 && canvas.bottom - canvas.top > 32 &&
                !zoomAnimating_ && !zoomEaseInOut_;
            check(fixtureReady, L"browse wheel zoom fixture has a settled canvas");
            if (fixtureReady) {
                controlledInputCapture_ = false;
                settings_.wheelBehavior = 0;
                settings_.toolbarAutoHideEnabled = false;
                normalThumbnailBrowserState_.visible = false;
                normalThumbnailBrowserState_.closing = false;
                modeGuidancePopupOpen_ = false;
                modeGuidancePopupAnimating_ = false;
                modeGuidancePopupRect_ = D2D1::RectF();
                modeGuidanceTriggerRect_ = D2D1::RectF();
                fitMode_ = false;
                actualZoom_ = 1.0f;
                zoomTarget_ = 1.0f;
                panX_ = 0.0f;
                panY_ = 0.0f;
                currentImageMatchesSource_ = false;
                StopSmoothZoomTicker();
                zoomAnimating_ = false;
                zoomEaseInOut_ = false;
                KillTimer(hwnd_, kZoomDetailDebounceTimerId);
                KillTimer(hwnd_, kViewportInteractionSettleTimerId);
                ResetBrowseWheelZoomGroup();
                ResumeSpeculativePrefetchAfterViewportInteraction();

                const int canvasWidth = canvas.right - canvas.left;
                const int canvasHeight = canvas.bottom - canvas.top;
                const POINT firstClient{
                    canvas.left + canvasWidth / 3,
                    canvas.top + canvasHeight / 3};
                const POINT nearbyClient{
                    firstClient.x + 6,
                    firstClient.y + 4};
                const POINT secondClient{
                    canvas.left + (canvasWidth * 2) / 3,
                    canvas.top + canvasHeight / 3};
                const POINT timeoutClient{
                    canvas.left + canvasWidth / 2,
                    canvas.top + (canvasHeight * 2) / 3};
                const auto wheelAt = [&](POINT client, short delta) {
                    POINT screen = client;
                    ClientToScreen(hwnd_, &screen);
                    SendMessageW(hwnd_, WM_MOUSEWHEEL,
                        MAKEWPARAM(0, static_cast<WORD>(delta)),
                        MAKELPARAM(screen.x, screen.y));
                };

                wheelAt(firstClient, static_cast<short>(WHEEL_DELTA));
                const D2D1_POINT_2F firstAnchorImage = zoomAnchorImage_;
                const D2D1_POINT_2F firstAnchorScreen = zoomAnchorScreen_;
                const float firstTarget = zoomTarget_;
                const float firstStepActual = actualZoom_;
                check(browseWheelZoomGroupActive_ &&
                    static_cast<int>(zoomAnchorScreen_.x) == firstClient.x &&
                    static_cast<int>(zoomAnchorScreen_.y) == firstClient.y,
                    L"first browse wheel captures its viewport anchor");
                check(std::fabs(firstTarget - 1.17f) <= 0.0001f,
                    L"first browse wheel establishes the expected target");
                check(firstStepActual > 1.0f && firstStepActual < firstTarget,
                    L"first browse wheel advances its initial nominal frame immediately");

                // A nonzero sentinel makes an accidental frame-clock restart
                // observable without waiting for a timer or sleeping in the
                // controlled suite.
                const std::int64_t qpcSentinel = 1;
                zoomLastQpc_ = qpcSentinel;
                wheelAt(nearbyClient, static_cast<short>(WHEEL_DELTA));
                const float secondTarget = firstTarget * 1.17f;
                check(browseWheelZoomGroupActive_ &&
                    std::fabs(zoomAnchorImage_.x - firstAnchorImage.x) <= 0.0001f &&
                    std::fabs(zoomAnchorImage_.y - firstAnchorImage.y) <= 0.0001f &&
                    std::fabs(zoomAnchorScreen_.x - firstAnchorScreen.x) <= 0.0001f &&
                    std::fabs(zoomAnchorScreen_.y - firstAnchorScreen.y) <= 0.0001f,
                    L"same browse wheel group within 10 DIP keeps the first anchor");
                check(std::fabs(zoomTarget_ - secondTarget) <= 0.0001f,
                    L"same browse wheel group accumulates its target");
                check(zoomLastQpc_ == qpcSentinel,
                    L"same browse wheel retarget keeps the smooth frame clock");

                const float actualBeforeReanchor = actualZoom_;
                const float panXBeforeReanchor = panX_;
                const float panYBeforeReanchor = panY_;
                wheelAt(secondClient, static_cast<short>(WHEEL_DELTA));
                const float reanchoredTarget = secondTarget * 1.17f;
                check(browseWheelZoomGroupActive_ &&
                    static_cast<int>(zoomAnchorScreen_.x) == secondClient.x &&
                    static_cast<int>(zoomAnchorScreen_.y) == secondClient.y &&
                    std::fabs(actualZoom_ - actualBeforeReanchor) <= 0.0001f &&
                    std::fabs(panX_ - panXBeforeReanchor) <= 0.0001f &&
                    std::fabs(panY_ - panYBeforeReanchor) <= 0.0001f &&
                    zoomLastQpc_ == qpcSentinel,
                    L"same browse wheel group beyond 10 DIP resamples the anchor without jumping the live frame");

                browseWheelZoomGroupLastInputAt_ =
                    GetTickCount64() > static_cast<ULONGLONG>(kBrowseWheelZoomGroupGapMs)
                        ? GetTickCount64() - kBrowseWheelZoomGroupGapMs - 1u : 1u;
                wheelAt(timeoutClient, static_cast<short>(WHEEL_DELTA));
                const float thirdTarget = reanchoredTarget * 1.17f;
                check(browseWheelZoomGroupActive_ &&
                    static_cast<int>(zoomAnchorScreen_.x) == timeoutClient.x &&
                    static_cast<int>(zoomAnchorScreen_.y) == timeoutClient.y,
                    L"wheel after the group gap captures a new anchor");
                check(std::fabs(zoomTarget_ - thirdTarget) <= 0.0001f &&
                    zoomLastQpc_ == qpcSentinel,
                    L"new browse wheel group continues target accumulation without restarting active animation");

                SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON,
                    MAKELPARAM(firstClient.x, firstClient.y));
                check(!browseWheelZoomGroupActive_,
                    L"viewport pan clears the browse wheel group");
                SendMessageW(hwnd_, WM_LBUTTONUP, 0,
                    MAKELPARAM(firstClient.x, firstClient.y));

                wheelAt(firstClient, static_cast<short>(WHEEL_DELTA));
                check(browseWheelZoomGroupActive_,
                    L"browse wheel group can be rearmed after pan");
                SetFitMode();
                check(!browseWheelZoomGroupActive_,
                    L"Fit clears the browse wheel group");

                fitMode_ = false;
                actualZoom_ = 1.0f;
                zoomTarget_ = 1.0f;
                panX_ = 0.0f;
                panY_ = 0.0f;
                StopSmoothZoomTicker();
                zoomAnimating_ = false;
                zoomEaseInOut_ = false;
                wheelAt(firstClient, static_cast<short>(WHEEL_DELTA));
                check(browseWheelZoomGroupActive_,
                    L"browse wheel group can be rearmed before resize");
                RECT client{};
                GetClientRect(hwnd_, &client);
                SendMessageW(hwnd_, WM_SIZE, SIZE_RESTORED,
                    MAKELPARAM(std::max<LONG>(1, client.right - client.left),
                        std::max<LONG>(1, client.bottom - client.top)));
                check(!browseWheelZoomGroupActive_,
                    L"resize clears the browse wheel group");

                // P2-1: explicit ExistingBehavior / shortcut StartSmoothZoom retains deferred start and centered ClampPan(true).
                fitMode_ = false;
                actualZoom_ = 0.2f;
                zoomTarget_ = 0.2f;
                panX_ = 18.0f;
                panY_ = -12.0f;
                StopSmoothZoomTicker();
                zoomAnimating_ = false;
                zoomEaseInOut_ = false;
                StartSmoothZoom(static_cast<short>(WHEEL_DELTA), firstClient);
                check(smoothZoomIntent_ == SmoothZoomIntent::ExistingBehavior &&
                    !browseWheelZoomGroupActive_ &&
                    zoomAnimating_ &&
                    std::fabs(actualZoom_ - 0.2f) <= 0.0001f,
                    L"ExistingBehavior zoom preserves deferred QPC clock without ordinary wheel grouping");
                zoomLastQpc_ = 0;
                AdvanceSmoothZoom();
                check(actualZoom_ > 0.2f &&
                    std::fabs(panX_) <= 0.5f && std::fabs(panY_) <= 0.5f,
                    L"ExistingBehavior AdvanceSmoothZoom preserves ClampPan(true) centering");
                StopSmoothZoomTicker();
                zoomAnimating_ = false;
                zoomEaseInOut_ = false;
                smoothZoomIntent_ = SmoothZoomIntent::ExistingBehavior;
                panX_ = 0.0f;
                panY_ = 0.0f;

                const auto savedDisplayedPath = displayedSourceIdentityPath_;
                const bool savedAwaitingNewFrame = navigationAwaitingNewFrame_;
                const auto savedWheelTime = lastWheelInteractionTime_;
                const auto pngTarget = (root / L"pending-wheel.png").wstring();
                files_[currentIndex_] = pngTarget;
                navigationAwaitingNewFrame_ = true;
                StopSmoothZoomTicker();
                zoomAnimating_ = false;
                fitMode_ = true;
                actualZoom_ = zoomTarget_ = 1.0f;
                wheelAt(firstClient, WHEEL_DELTA);
                check(fitMode_ && !zoomAnimating_ && zoomTarget_ == 1.0f,
                    L"wheel while awaiting ordinary PNG leaves the retained frame at its original zoom");
                displayedSourceIdentityPath_ = pngTarget;
                currentImageMatchesSource_ = true;
                navigationAwaitingNewFrame_ = false;
                const float expectedPngZoom = FitScale() * WheelZoomFactor(WHEEL_DELTA);
                ApplyNavigationWheelZoom();
                check(!fitMode_ && zoomAnimating_ &&
                    std::fabs(zoomTarget_ - expectedPngZoom) <= 0.0001f &&
                    actualZoom_ > FitScale() &&
                    zoomAnchorScreen_.x == firstClient.x && zoomAnchorScreen_.y == firstClient.y,
                    L"first ordinary PNG frame applies the pending wheel delta and advances immediately");

                const auto jpegTarget = (root / L"pending-wheel.jpg").wstring();
                files_[currentIndex_] = jpegTarget;
                navigationAwaitingNewFrame_ = true;
                currentImageMatchesSource_ = false;
                StopSmoothZoomTicker();
                zoomAnimating_ = false;
                fitMode_ = true;
                actualZoom_ = zoomTarget_ = 1.0f;
                wheelAt(firstClient, WHEEL_DELTA);
                wheelAt(secondClient, WHEEL_DELTA);
                check(fitMode_ && !zoomAnimating_ && zoomTarget_ == 1.0f,
                    L"wheel while awaiting JPEG leaves the retained frame at its original zoom");

                displayedSourceIdentityPath_ = jpegTarget;
                currentImageMatchesSource_ = true;
                navigationAwaitingNewFrame_ = false;
                const float expectedZoom = FitScale() * WheelZoomFactor(2 * WHEEL_DELTA);
                ApplyNavigationWheelZoom();
                check(!fitMode_ && zoomAnimating_ &&
                    std::fabs(zoomTarget_ - expectedZoom) <= 0.0001f &&
                    zoomAnchorScreen_.x == firstClient.x && zoomAnchorScreen_.y == firstClient.y,
                    L"first JPEG frame applies the pending wheel delta and first pointer anchor");
                AsyncLoadResult wheelQuality{};
                wheelQuality.path = jpegTarget;
                wheelQuality.generation = imageLoad_.CurrentGeneration();
                wheelQuality.image = std::make_shared<DecodedImage>();
                check(WheelQualityDeadline(&wheelQuality) ==
                    lastWheelInteractionTime_ + kWheelStableCommitMs &&
                    FullResolutionCommitDirectInteractionActive(),
                    L"JPEG wheel quiet time is bound to the last input and retains the active zoom guard");
                wheelQuality.image->sourceCmyk = true;
                check(WheelQualityDeadline(&wheelQuality) == lastWheelInteractionTime_ + 100u,
                    L"CMYK JPEG wheel quality shares the 100 ms quiet period");
                for (const auto* extension : {L".png", L".arw"}) {
                    wheelQuality.path = (root / (std::wstring(L"pending-wheel") + extension)).wstring();
                    check(WheelQualityDeadline(&wheelQuality) == lastWheelInteractionTime_ + 100u,
                        L"PNG and RAW wheel quality share the 100 ms quiet period");
                }
                wheelQuality.image->sourceCmyk = false;
                --wheelQuality.generation;
                check(WheelQualityDeadline(&wheelQuality) == 0u,
                    L"the wheel window cannot apply to another load generation");

                navigationAwaitingNewFrame_ = true;
                currentImageMatchesSource_ = false;
                wheelAt(firstClient, -WHEEL_DELTA);
                ++navigationActiveSerial_;
                navigationAwaitingNewFrame_ = false;
                currentImageMatchesSource_ = true;
                ApplyNavigationWheelZoom();
                check(std::fabs(zoomTarget_ - expectedZoom) <= 0.0001f,
                    L"a superseding navigation cannot consume the previous target's pending wheel");
                --navigationActiveSerial_;

                settings_.wheelBehavior = 2;
                files_[currentIndex_] = pngTarget;
                navigationAwaitingNewFrame_ = true;
                currentImageMatchesSource_ = false;
                fitMode_ = false;
                actualZoom_ = zoomTarget_ =
                    4.0f * static_cast<float>(canvasHeight) / static_cast<float>(ViewportImageSize().cy);
                const float targetScale = zoomTarget_;
                panY_ = 0.0f;
                wheelAt(firstClient, -WHEEL_DELTA);
                check(panY_ == 0.0f, L"pending long-image wheel leaves the old frame position alone");
                displayedSourceIdentityPath_ = pngTarget;
                currentImageMatchesSource_ = true;
                navigationAwaitingNewFrame_ = false;
                ApplyNavigationWheelZoom();
                check(panY_ < 0.0f && zoomTarget_ == targetScale && !zoomAnimating_,
                    L"untouched queued wheel routes to scroll when the accepted image is tall at actual size");
                settings_.wheelBehavior = 0;
                displayedSourceIdentityPath_ = savedDisplayedPath;
                navigationAwaitingNewFrame_ = savedAwaitingNewFrame;
                lastWheelInteractionTime_ = savedWheelTime;
                currentImageMatchesSource_ = false;
                StopSmoothZoomTicker();
                zoomAnimating_ = false;
                ResetBrowseWheelZoomGroup();

                normal();
                normalThumbnailBrowserState_.visible = false;
                const auto compareRects = ComparePaneRects();
                const D2D1_RECT_F comparePane = compareRects[1];
                const bool comparePaneReady = comparePane.right - comparePane.left > 8.0f &&
                    comparePane.bottom - comparePane.top > 8.0f;
                check(comparePaneReady, L"Compare wheel fixture has an active pane");
                if (comparePaneReady) {
                    compare();
                    for (auto& state : compareThumbnailBrowserStates_) {
                        state.visible = false;
                        state.closing = false;
                        state.transitionStartedAt = 0u;
                    }
                    const std::size_t compareIndex = CompareStorageIndexForPane(1);
                    const POINT compareClient{
                        static_cast<LONG>((comparePane.left + comparePane.right) * 0.5f),
                        static_cast<LONG>((comparePane.top + comparePane.bottom) * 0.5f)};
                    POINT compareScreen = compareClient;
                    ClientToScreen(hwnd_, &compareScreen);
                    const float compareBefore = compareSession_.ZoomFactor()[compareIndex];
                    const float normalActualBeforeCompare = actualZoom_;
                    const float normalTargetBeforeCompare = zoomTarget_;
                    ResetBrowseWheelZoomGroup();
                    SendMessageW(hwnd_, WM_MOUSEWHEEL,
                        MAKEWPARAM(0, static_cast<WORD>(WHEEL_DELTA)),
                        MAKELPARAM(compareScreen.x, compareScreen.y));
                    check(!browseWheelZoomGroupActive_ &&
                        compareSession_.ZoomFactor()[compareIndex] > compareBefore &&
                        std::fabs(actualZoom_ - normalActualBeforeCompare) <= 0.0001f &&
                        std::fabs(zoomTarget_ - normalTargetBeforeCompare) <= 0.0001f,
                        L"Compare wheel stays on the Compare zoom owner");
                }
            }

            normal();
            StopSmoothZoomTicker();
            zoomAnimating_ = false;
            zoomEaseInOut_ = false;
            KillTimer(hwnd_, kZoomDetailDebounceTimerId);
            KillTimer(hwnd_, kViewportInteractionSettleTimerId);
            ResetBrowseWheelZoomGroup();
            ResumeSpeculativePrefetchAfterViewportInteraction();
            fitMode_ = priorFitMode;
            actualZoom_ = priorActualZoom;
            zoomTarget_ = priorZoomTarget;
            panX_ = priorPanX;
            panY_ = priorPanY;
            zoomAnchorImage_ = priorZoomAnchorImage;
            zoomAnchorScreen_ = priorZoomAnchorScreen;
            currentImageMatchesSource_ = priorCurrentMatchesSource;
            settings_.toolbarAutoHideEnabled = priorToolbarAutoHide;
            controlledInputCapture_ = priorCapture;
        }
        folderBrowse_.ThumbnailFilter().filenameQuery = L".png";
        thumbnailSearchDraftQuery_ = L".png";
        normalThumbnailSortExpanded_ = true;
        key(hwnd_, VK_ESCAPE);
        check(!normalThumbnailSortExpanded_ && ThumbnailSearchApplied() && ThumbnailInputActive(), L"popup Esc keeps query and wall");
        normalThumbnailFilterExpanded_ = true;
        key(hwnd_, VK_ESCAPE);
        check(!normalThumbnailFilterExpanded_ && ThumbnailSearchApplied(), L"filter popup Esc closes inner owner only");
        EnsureThumbnailCustomFilterEdit(); normalThumbnailFilterExpanded_ = true;
        key(thumbnailCustomFilterEdit_, VK_ESCAPE);
        check(!normalThumbnailFilterExpanded_ && ThumbnailSearchApplied(), L"filter Edit focus routes Esc to its popup");
        OpenThumbnailFilterPanelWithDraft(true);
        key(thumbnailFilterExcludeEdit_, VK_ESCAPE);
        check(!normalThumbnailFilterExpanded_ && ThumbnailSearchApplied(), L"structured filter Edit focus routes Esc to close panel without clearing search");
        thumbnailQuickFilterPopup_ = ThumbnailQuickFilterPopup::Size;
        key(hwnd_, VK_ESCAPE);
        check(thumbnailQuickFilterPopup_ == ThumbnailQuickFilterPopup::None && ThumbnailSearchApplied(), L"quick filter dropdown Esc closes dropdown cleanly");
        SetFocus(thumbnailSearchEdit_);
        SendMessageW(thumbnailSearchEdit_, WM_IME_STARTCOMPOSITION, 0, 0);
        key(thumbnailSearchEdit_, VK_ESCAPE);
        check(ThumbnailSearchApplied() && ThumbnailInputActive(), L"IME Esc does not clear query or wall");
        // Exercise main-window forwarding while both a native composition and
        // a separate popup exist. This test-owned popup has no command payload.
        contextPopupWindow_ = CreateWindowExW(WS_EX_TOOLWINDOW, L"STATIC", L"input-test-popup",
            WS_POPUP | WS_VISIBLE, 0, 0, 20, 20, hwnd_, nullptr, instance_, nullptr);
        SetFocus(thumbnailSearchEdit_);
        SendMessageW(hwnd_, WM_KEYDOWN, VK_ESCAPE, 0);
        check(contextPopupWindow_ && IsWindowVisible(contextPopupWindow_) && ThumbnailSearchApplied(), L"native IME outranks independent popup in main routing");
        SendMessageW(thumbnailSearchEdit_, WM_IME_ENDCOMPOSITION, 0, 0);
        SendMessageW(hwnd_, WM_KEYDOWN, VK_ESCAPE, 0);
        check(!contextPopupWindow_ && ThumbnailSearchApplied() && ThumbnailInputActive(), L"next Esc closes independent popup without changing search");
        normal();
        SetWindowTextW(thumbnailSearchEdit_, L"unsubmitted");
        key(thumbnailSearchEdit_, VK_ESCAPE);
        check(thumbnailSearchDraftQuery_.empty() && !thumbnailSearchDebounceArmed_ && !ThumbnailSearchApplied() && ThumbnailInputActive(), L"draft Esc restores native text and cancels debounce");
        // A queued old WM_TIMER is not allowed to submit the retired draft.
        SendMessageW(hwnd_, WM_TIMER, kThumbnailSearchDebounceTimerId, 0);
        check(!ThumbnailSearchApplied(), L"retired debounce message cannot commit");
        normal();
        const auto savedEnumStateBeforeSearchTest = folderBrowse_.CurrentEnumerationState();
        normalThumbnailRecursiveSearchPending_ = true;
        thumbnailRecursiveSearchScanGeneration_ = folderBrowse_.NextThumbnailScanGeneration();
        const auto unrelated = folderBrowse_.BeginScanAuthority(L"unrelated-folder-refresh");
        folderBrowse_.NextScanGeneration(); folderBrowse_.SetFolderScanPending(true);
        StopThumbnailRecursiveSearch();
        check(folderBrowse_.CanCommitScan(unrelated) && !unrelated.cancellation.IsCancelled() && folderBrowse_.FolderScanPending(), L"search cancellation preserves unrelated refresh");
        folderBrowse_.CancelScanAuthority(); folderBrowse_.SetFolderScanPending(false);
        folderBrowse_.CommitEnumerationState(folderBrowse_.CurrentScanGeneration(), savedEnumStateBeforeSearchTest);
        normal();
        settings_ = fasticc::AppSettings{};
        settings_.uiAnimations = false;
        settings_.shortcutCopy = fasticc::MakeShortcutBinding(VK_DELETE);
        settings_.uiAnimations = false;
        normalThumbnailSelection_ = {b};
        key(hwnd_, VK_DELETE);
        check(controlledInputActions_.empty() && controlledInputDeleteTarget_.empty(),
            L"configured Delete-key binding is consumed before destructive wall fallback");

        settings_ = fasticc::AppSettings{};
        // Keep this suite's synchronous transition policy after resetting bindings.
        settings_.uiAnimations = false;
        normal(); normalThumbnailSelection_ = {b}; normalThumbnailBrowserState_.selectedPath = c;
        const auto sourceAIdentityBeforeDelete = QueryFileIdentity(a);
        const auto sourceBIdentityBeforeDelete = QueryFileIdentity(b);
        const auto sourceCIdentityBeforeDelete = QueryFileIdentity(c);
        key(hwnd_, VK_DELETE);
        check(controlledInputDeleteTarget_ == b &&
            controlledInputActions_ == std::vector<std::wstring>{L"Delete"} &&
            sameInputIdentity(sourceAIdentityBeforeDelete, QueryFileIdentity(a)) &&
            sameInputIdentity(sourceBIdentityBeforeDelete, QueryFileIdentity(b)) &&
            sameInputIdentity(sourceCIdentityBeforeDelete, QueryFileIdentity(c)),
            L"enabled Delete capability reaches the controlled sink for explicit B and preserves source identities");
        for (const auto& selection : std::vector<std::vector<std::wstring>>{{}, {a,b}, {(root/L"stale.png").wstring()}}) {
            controlledInputActions_.clear(); normalThumbnailSelection_ = selection;
            key(openButton_, VK_DELETE);
            check(controlledInputActions_.empty(), L"hover multi and stale selection do not delete");
        }
        normalThumbnailSelection_ = {b}; folderBrowse_.ThumbnailFilter().filenameQuery = L"A.png";
        InvalidateNormalThumbnailBrowserCandidateCache(); key(hwnd_, VK_DELETE);
        check(controlledInputActions_.empty(), L"filtered-out selection cannot delete");
        normal(); normalThumbnailSelection_ = {b};
        const auto deleteTarget = ThumbnailInputDeleteTarget();
        check(deleteTarget && deleteTarget->neighbor == c, L"Delete chooses next candidate before previous");
        DeletePhotoAsyncResult deleted{};
        deleted.fromThumbnailSelection = true; deleted.thumbnailDirectory = root.wstring();
        deleted.thumbnailNeighbor = c; deleted.thumbnailCandidateRevision = normalThumbnailCandidateRevision_;
        deleted.paths = {b}; deleted.displayPath = b;
        ApplyThumbnailDeletionSelection(deleted);
        check(normalThumbnailSelection_ == std::vector<std::wstring>{c} && CurrentSourcePath() == a,
            L"delete completion selects next candidate and preserves source A");
        normal(); normalThumbnailSelection_ = {c};
        const auto lastTarget = ThumbnailInputDeleteTarget();
        check(lastTarget && lastTarget->neighbor == b, L"last candidate Delete chooses previous");
        deleted.thumbnailCandidateRevision = normalThumbnailCandidateRevision_;
        InvalidateNormalThumbnailBrowserCandidateCache();
        ApplyThumbnailDeletionSelection(deleted);
        check(normalThumbnailSelection_.empty(), L"changed candidate revision clears async delete selection");
        normal(); normalThumbnailSelection_ = {b};
        const auto postCommitDeleteIdentity = QueryFileIdentity(b);
        pendingThumbnailDeletePresentation_ = ThumbnailDeletePresentation{b, root.wstring(), c, normalThumbnailCandidateRevision_};
        ExecutePostCommitAction(MakePostCommitAction(fasticc::EditCommitPostActionKind::DeleteSource, b), b, {});
        check(controlledInputDeleteTarget_.empty() && controlledInputActions_.empty() &&
            !pendingThumbnailDeletePresentation_ &&
            sameInputIdentity(postCommitDeleteIdentity, QueryFileIdentity(b)),
            L"unavailable save-before-delete continuation is rejected before the input sink and preserves B");
        pendingThumbnailDeletePresentation_ = ThumbnailDeletePresentation{b, root.wstring(), c, normalThumbnailCandidateRevision_};
        CancelPendingPostCommitActions();
        check(!pendingThumbnailDeletePresentation_, L"existing post-action cancellation retires selection metadata");

        normal();
        controlledInputActions_.clear();
        controlledInputDeleteTarget_.clear();
        pendingThumbnailDeletePresentation_ =
            ThumbnailDeletePresentation{b, root.wstring(), c, normalThumbnailCandidateRevision_};
        const std::uint64_t supersededAuthority = postCommitActionAuthority_.Begin();
        RetirePostCommitActionAuthority(supersededAuthority);
        check(!postCommitActionAuthority_.Active() && pendingThumbnailDeletePresentation_ &&
              pendingThumbnailDeletePresentation_->authority == 0u,
            L"retiring old authority preserves newly staged unbound delete metadata");
        pendingThumbnailDeletePresentation_.reset();

        pendingThumbnailDeletePresentation_ =
            ThumbnailDeletePresentation{b, root.wstring(), c, normalThumbnailCandidateRevision_};
        const std::uint64_t staleAuthority = postCommitActionAuthority_.Begin();
        pendingThumbnailDeletePresentation_->authority = staleAuthority;
        fasticc::SourceRevisionToken staleToken{};
        const auto staleDeleteIdentity = QueryFileIdentity(b);
        ExecutePostCommitActionIfCurrent(
            MakePostCommitAction(fasticc::EditCommitPostActionKind::DeleteSource, b),
            staleAuthority, staleToken, 1u, 1u, b, {});
        check(!postCommitActionAuthority_.Active() && !pendingThumbnailDeletePresentation_ &&
              controlledInputActions_.empty() && controlledInputDeleteTarget_.empty() &&
              sameInputIdentity(staleDeleteIdentity, QueryFileIdentity(b)),
            L"unavailable stale Delete continuation retires its authority before the input sink");

        normal();
        const auto savedPostActionFiles = files_;
        const auto deleteCopyAction = MakePostCommitAction(
            fasticc::EditCommitPostActionKind::DeleteSource, b);
        const auto capturedSourceMembers = deleteCopyAction.deleteSourceMembers;
        const std::wstring copyOutput = (root / L"input-post-action-copy.png").wstring();
        const std::wstring editorOutput = (root / L"input-post-action-editor.png").wstring();
        files_.push_back(copyOutput);
        const auto deleteCopyPath = ResolvePostCommitActionPath(deleteCopyAction, b, copyOutput);
        const auto editorAction = MakePostCommitAction(
            fasticc::EditCommitPostActionKind::OpenExternalEditor, b);
        const auto editorPath = ResolvePostCommitActionPath(editorAction, b, editorOutput);
        const bool sourceMembersStayBound = !capturedSourceMembers.empty() &&
            SamePath(capturedSourceMembers.front().first, b) &&
            sameInputMembers(capturedSourceMembers, deleteCopyAction.deleteSourceMembers) &&
            std::none_of(capturedSourceMembers.begin(), capturedSourceMembers.end(),
                [&](const auto& member) { return SamePath(member.first, copyOutput); });
        check(SamePath(deleteCopyPath, b) && sourceMembersStayBound &&
            SamePath(files_.back(), copyOutput),
            L"DeleteSource copy output still resolves to the captured source and keeps source members immutable");
        check(SamePath(editorPath, editorOutput),
            L"OpenExternalEditor resolves to the successful published output path");
        files_ = savedPostActionFiles;

        normal(); normalThumbnailSelection_ = {a};
        settings_.autoSaveEdits = true; dirty_ = true;
        const auto dirtyDeleteIdentity = QueryFileIdentity(a);
        key(hwnd_, VK_DELETE);
        check(controlledInputActions_ == std::vector<std::wstring>{L"Save"} &&
            pendingThumbnailDeletePresentation_.has_value() && dirty_ &&
            sameInputIdentity(dirtyDeleteIdentity, QueryFileIdentity(a)),
            L"enabled dirty Delete capability reaches the controlled save sink and preserves source A");
        ExecutePostCommitAction(MakePostCommitAction(fasticc::EditCommitPostActionKind::DeleteSource, a), a, {});
        check(controlledInputActions_ == std::vector<std::wstring>{L"Save"} &&
            controlledInputDeleteTarget_.empty() &&
            !pendingThumbnailDeletePresentation_ && dirty_ &&
            sameInputIdentity(dirtyDeleteIdentity, QueryFileIdentity(a)),
            L"save continuation without a committed source token remains before the delete sink and preserves dirty source A");
        dirty_ = false;
        settings_.autoSaveEdits = false;
        normal();
        folderBrowse_.SetFolderRefreshInProgress(true); normalThumbnailSelection_ = {b};
        key(hwnd_, VK_DELETE); check(controlledInputActions_.empty(), L"OperationGate still blocks wall Delete");
        folderBrowse_.SetFolderRefreshInProgress(false);
        for (int context = 0; context < 2; ++context) {
            normal(); if (context) compare();
            for (const auto vk : {'R','S','Z','Y','I','V','O'}) key(hwnd_, vk, vk != 'R');
            for (const auto vk : std::array<WPARAM,4>{'0','1',VK_OEM_PLUS,VK_OEM_MINUS}) key(openButton_, vk);
            check(controlledInputActions_.empty(), L"wall reload paste save undo invert and zoom do not penetrate");
        }
        normal();
        // Capture only the clipboard packet at the native Edit boundary. Use
        // EM_REPLACESEL for the text insertion; never read/write the machine clipboard.
        const WNDPROC nativeEdit = oldThumbnailSearchEditWndProc_;
        SetPropW(thumbnailSearchEdit_, L"QiewerTestNativeEditProc", reinterpret_cast<HANDLE>(nativeEdit));
        oldThumbnailSearchEditWndProc_ = +[](HWND edit, UINT message, WPARAM w, LPARAM l) -> LRESULT {
            const auto native = reinterpret_cast<WNDPROC>(GetPropW(edit, L"QiewerTestNativeEditProc"));
            if (message == WM_PASTE) {
                SendMessageW(edit, EM_REPLACESEL, TRUE, reinterpret_cast<LPARAM>(L"text"));
                return 0;
            }
            return CallWindowProcW(native, edit, message, w, l);
        };
        SetWindowTextW(thumbnailSearchEdit_, L"");
        SendMessageW(thumbnailSearchEdit_, WM_PASTE, 0, 0);
        wchar_t pasted[32]{}; GetWindowTextW(thumbnailSearchEdit_, pasted, 32);
        oldThumbnailSearchEditWndProc_ = nativeEdit;
        RemovePropW(thumbnailSearchEdit_, L"QiewerTestNativeEditProc");
        check(std::wstring(pasted) == L"text" && controlledInputActions_.empty(), L"Edit paste reaches native text owner");
        CancelThumbnailSearchDebounce();
        {
            normalThumbnailBrowserState_.Reset(true);
            check(ocrOverlay_.BeginWorkspace(hwnd_, instance_, OcrWorkspacePanelRect()) &&
                ocrOverlay_.ShowResult(L"Alpha\nBeta\r\nGamma\rDelta"), L"OCR result workspace opens");
            HWND popup = FindWindowW(L"QiewerOcrOverlay", nullptr);
            if (popup && GetWindow(popup, GW_OWNER) != hwnd_) popup = nullptr;
            const HWND resultEdit = popup ? FindWindowExW(popup, nullptr, L"EDIT", nullptr) : nullptr;
            const HWND secondEdit = resultEdit ? FindWindowExW(popup, resultEdit, L"EDIT", nullptr) : nullptr;
            const HWND searchEdit = secondEdit ? FindWindowExW(popup, secondEdit, L"EDIT", nullptr) : nullptr;
            wchar_t resultText[128]{};
            if (resultEdit) GetWindowTextW(resultEdit, resultText, 128);
            check(std::wstring(resultText) == L"Alpha\r\nBeta\r\nGamma\r\nDelta" &&
                SendMessageW(resultEdit, EM_GETLINECOUNT, 0, 0) >= 4, L"OCR real multiline EDIT preserves all four source lines");
            if (searchEdit) {
                SetWindowTextW(searchEdit, L"Beta"); SetFocus(searchEdit);
                SendMessageW(searchEdit, WM_KEYDOWN, VK_RETURN, 0);
                DWORD begin=0, end=0;
                SendMessageW(resultEdit, EM_GETSEL, reinterpret_cast<WPARAM>(&begin), reinterpret_cast<LPARAM>(&end));
                check(begin == 7u && end == 11u, L"OCR search selects the real multiline offset");
                SetWindowTextW(searchEdit, L"ZZZZ");
                SendMessageW(searchEdit, WM_KEYDOWN, VK_RETURN, 0);
                SendMessageW(resultEdit, EM_GETSEL, reinterpret_cast<WPARAM>(&begin), reinterpret_cast<LPARAM>(&end));
                check(begin == end && GetFocus() == searchEdit, L"OCR failed search clears old hit and keeps search focus");
            } else check(false, L"OCR native search Edit exists");

            // OCR split left-pane viewport authority, panning within left bounds,
            // and resizable divider clamping to guarantee readable right-panel width.
            {
                const bool savedFit = fitMode_;
                const float savedZoom = actualZoom_;
                const float savedTarget = zoomTarget_;
                const float savedPanX = panX_;
                const float savedPanY = panY_;
                const float savedSplitRatio = ocrSplitRatio_;

                ocrSplitRatio_ = 0.5f;
                const RECT canvas = ImageCanvasRect();
                const RECT leftViewport = OcrWorkspaceImageViewportRect();
                const RECT leftFit = OcrWorkspaceImageRect();
                const LONG viewCx = (leftViewport.left + leftViewport.right) / 2;
                const LONG viewCy = (leftViewport.top + leftViewport.bottom) / 2;
                const LONG fitCx = (leftFit.left + leftFit.right) / 2;
                const LONG fitCy = (leftFit.top + leftFit.bottom) / 2;
                check(std::abs(viewCx - fitCx) <= 1 && std::abs(viewCy - fitCy) <= 1 &&
                    leftViewport.right <= OcrWorkspacePanelRect().left,
                    L"OCR left viewport and fit rect share center without overlapping right panel");

                if (HasViewportImage()) {
                    const auto imgSize = ViewportImageSize();
                    const float leftW = static_cast<float>(std::max<LONG>(1, leftViewport.right - leftViewport.left));
                    const float canvasW = static_cast<float>(std::max<LONG>(1, canvas.right - canvas.left));
                    // Scale image wider than left pane while still narrower than the full window.
                    const float targetW = std::min(leftW * 1.35f, std::max(leftW * 1.15f, canvasW * 0.85f));
                    fitMode_ = false;
                    actualZoom_ = zoomTarget_ = targetW / std::max(1.0f, imgSize.cx);
                    panX_ = 0.0f;
                    panY_ = 0.0f;
                    const PanBounds bounds = ComputeNormalPanBounds();
                    check(bounds.maxX > 1.0f && !OverscrollScaleEligible(),
                        L"OCR zoomed image wider than left pane unlocks left-pane pan bounds without overscroll");

                    HandleLeftButtonDown(static_cast<int>(viewCx), static_cast<int>(viewCy));
                    check(pointerInteractionOwner_ == fasticc::PointerInteractionOwner::ViewportPan,
                        L"OCR left-pane drag starts viewport pan");
                    DispatchPointerInteractionMove(static_cast<int>(viewCx) + 24, static_cast<int>(viewCy), MK_LBUTTON);
                    const float panBeforeRelease = panX_;
                    DispatchPointerInteractionUp(static_cast<int>(viewCx) + 40, static_cast<int>(viewCy));
                    check(std::fabs(panX_ - std::min(bounds.maxX, panBeforeRelease + 16.0f)) <= 0.5f,
                        L"pan release commits the coalesced last pointer coordinate within the same bounds");
                    check(panX_ > 1.0f && panX_ <= bounds.maxX + 0.5f,
                        L"OCR left-pane drag pans image horizontally within left-pane bounds");

                    const RECT panelRect = OcrWorkspacePanelRect();
                    const int rightClickX = static_cast<int>((panelRect.left + panelRect.right) / 2);
                    const int rightClickY = static_cast<int>((panelRect.top + panelRect.bottom) / 2);
                    HandleLeftButtonDown(rightClickX, rightClickY);
                    check(pointerInteractionOwner_ == fasticc::PointerInteractionOwner::None,
                        L"OCR clicks outside left pane do not start image pan");
                }

                const auto splitBounds = OcrWorkspaceSplitBounds(canvas);
                if (splitBounds.maxSplit > splitBounds.minSplit) {
                    const int dividerX = static_cast<int>(OcrWorkspaceSplitX());
                    const int dividerY = static_cast<int>((canvas.top + canvas.bottom) / 2);
                    check(OcrSplitDividerHit(dividerX, dividerY), L"OCR split divider hit-tests at split line");
                    HandleLeftButtonDown(dividerX, dividerY);
                    check(pointerInteractionOwner_ == fasticc::PointerInteractionOwner::OcrSplitDivider,
                        L"OCR divider drag acquires OcrSplitDivider owner");
                    DispatchPointerInteractionMove(static_cast<int>(canvas.right) - 4, dividerY, MK_LBUTTON);
                    const LONG clampedRightSplit = OcrWorkspaceSplitX();
                    check(clampedRightSplit == splitBounds.maxSplit,
                        L"OCR divider clamps right drag to preserve minimum OCR result panel width");
                    DispatchPointerInteractionMove(static_cast<int>(canvas.left) + 4, dividerY, MK_LBUTTON);
                    const LONG clampedLeftSplit = OcrWorkspaceSplitX();
                    check(clampedLeftSplit == splitBounds.minSplit,
                        L"OCR divider clamps left drag to preserve minimum left image width");
                    DispatchPointerInteractionUp(static_cast<int>(canvas.left) + 4, dividerY);
                    check(pointerInteractionOwner_ == fasticc::PointerInteractionOwner::None,
                        L"OCR divider drag releases owner on mouse up");
                    ResetOcrSplitRatio();
                    check(std::fabs(ocrSplitRatio_ - 0.5f) < 0.001f,
                        L"OCR divider reset restores default 50/50 split ratio");
                }

                fitMode_ = savedFit;
                actualZoom_ = savedZoom;
                zoomTarget_ = savedTarget;
                panX_ = savedPanX;
                panY_ = savedPanY;
                ocrSplitRatio_ = savedSplitRatio;
            }
            ocrOverlay_.Close();
        }
        {
            normal();
            folderBrowse_.ThumbnailFilter().minimumWidth = 3840u;
            folderBrowse_.UpsertThumbnailMetadata(a, {});
            check(ThumbnailMetadataPassesFilter(a), L"unknown source dimensions remain provisional");
            auto proxy = std::make_shared<DecodedImage>();
            proxy->width = 160u; proxy->height = 120u; proxy->displayProxy = true;
            check(!RefreshThumbnailMetadataFromDecodedImage(a, proxy) && ThumbnailMetadataPassesFilter(a),
                L"Shell proxy dimensions cannot become source metadata");
            proxy->sourceWidth = 640u; proxy->sourceHeight = 480u;
            check(RefreshThumbnailMetadataFromDecodedImage(a, proxy) && !ThumbnailMetadataPassesFilter(a),
                L"real small source dimensions reject a provisional candidate");
            proxy->sourceWidth = 6000u; proxy->sourceHeight = 4000u;
            check(RefreshThumbnailMetadataFromDecodedImage(a, proxy) && ThumbnailMetadataPassesFilter(a),
                L"large source remains eligible even with a tiny proxy");
            // Exercise the production completion entry with the real loaded source.
            folderBrowse_.UpsertThumbnailMetadata(CurrentSourcePath(), {});
            InvalidateNormalThumbnailBrowserCandidateCache();
            HandlePrefetchReady();
            const auto meta = folderBrowse_.FindThumbnailMetadata(CurrentSourcePath());
            check(meta && meta->dimensionsKnown && !ThumbnailMetadataPassesFilter(CurrentSourcePath()),
                L"prefetch completion publishes real source metadata with similarity disabled");
        }
        for (int focusKind = 0; focusKind < 4; ++focusKind) {
            normal(); normalThumbnailBrowserState_.Reset(true);
            pdfRuntime_.BeginDocumentOpen((root/L"test.pdf").wstring(), 0u);
            const auto closedFit = CurrentViewportGeometry().fitViewport;
            const auto work = pdfRuntime_.BeginSearch(L"text");
            pdfRuntime_.SetSearchPanelActive(true); LayoutToolbarButtons();
            check(CurrentViewportGeometry().fitViewport.top >= PdfSearchPanelRect().bottom + UiF(8.0f),
                L"PDF production Fit reserves visible search panel and gutter");
            const HWND focus = focusKind == 0 ? pdfSearchEdit_ : focusKind == 1 ? pdfPageEdit_ : focusKind == 2 ? pdfSearchGoButton_ : hwnd_;
            check(focus && IsWindow(focus), L"PDF focus control exists");
            key(focus, VK_ESCAPE);
            check(work.cancel->load() && !pdfRuntime_.SearchBusy() && !pdfRuntime_.SearchPanelActive() && pdfRuntime_.DocumentActive(), L"PDF Esc cancels search and keeps document");
            check(!pdfRuntime_.CompleteSearch(work.searchGeneration, {}, L"", false), L"old PDF search cannot revive");
            check(std::abs(CurrentViewportGeometry().fitViewport.top - closedFit.top) < 0.001f,
                L"PDF closing search restores Fit viewport");
        }
        normal(); normalThumbnailBrowserState_.Reset(true);
        settings_.shortcutFullscreen = fasticc::MakeShortcutBinding('H');
        settings_.shortcutPrevious = fasticc::MakeShortcutBinding('F');
        settings_.shortcutCopy = fasticc::MakeShortcutBinding('C');
        settings_.shortcutFileDetails = settings_.shortcutThumbnail = settings_.shortcutQuickCrop = 0u;
        check(fasticc::ValidateShortcutSet(settings_).valid, L"H F C remap group valid");
        key(hwnd_, 'H'); key(hwnd_, 'F'); key(hwnd_, 'C');
        check(controlledInputActions_ == std::vector<std::wstring>{L"Fullscreen",L"Navigate",L"Copy"} && !fileDetailsToggleKeyDown_, L"configured H F C execute intended actions without H latch");
        controlledInputActions_.clear();
        settings_.shortcutCopy = fasticc::MakeShortcutBinding(VK_F11);
        key(hwnd_, VK_F11);
        check(controlledInputActions_ == std::vector<std::wstring>{L"Copy"}, L"Normal configured F11 precedes fullscreen fallback");
        controlledInputActions_.clear();
        settings_.shortcutCopy = fasticc::MakeShortcutBinding('C', fasticc::kShortcutModifierAlt);
        key(hwnd_, 'C', false, false, true);
        check(controlledInputActions_ == std::vector<std::wstring>{L"Copy"}, L"WM_SYSKEYDOWN resolves configured Alt binding");
        normal(); normalThumbnailBrowserState_.Reset(true);
        pdfRuntime_.BeginDocumentOpen((root/L"test.pdf").wstring(), 0u);
        const auto innerSearch = pdfRuntime_.BeginSearch(L"text");
        pdfRuntime_.SetSearchPanelActive(true); pdfRuntime_.SetPageSelectionActive(true);
        key(hwnd_, VK_ESCAPE);
        check(!pdfRuntime_.PageSelectionActive() && pdfRuntime_.SearchPanelActive() && !innerSearch.cancel->load(), L"PDF page selection owns Esc before search");
        key(hwnd_, VK_ESCAPE);
        check(innerSearch.cancel->load() && pdfRuntime_.DocumentActive(), L"PDF search owns next Esc after page selection");
        normal();
        folderBrowse_.ThumbnailFilter().extension = L"png";
        key(hwnd_, VK_ESCAPE);
        check(normalThumbnailBrowserState_.visible && ThumbnailActiveFilterCount() == 0, L"owned preset filter resets before wall closes");
        normal(); thumbnailCustomFilterExpression_ = L"宽>=2000";
        folderBrowse_.ThumbnailFilter().extension = L"png";
        key(hwnd_, VK_ESCAPE);
        check(thumbnailCustomFilterExpression_.empty() && ThumbnailActiveFilterCount() == 0 && normalThumbnailBrowserState_.visible,
            L"Esc clears active custom filter expression before closing wall");
        thumbnailCustomFilterExpression_.clear();
        normal(); compare();
        compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = false;
        compareSession_.SetActivePane(0); thumbnailChromeActiveComparePane_ = 1;
        key(thumbnailSearchEdit_, VK_ESCAPE);
        check((!ComparePaneExplicitThumbnailBrowser(1) || compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].closing) && !ComparePaneExplicitThumbnailBrowser(0), L"focused Compare chrome closes its owner pane");
        normal(); compare();
        compareSession_.SetActivePane(0);
        PasteClipboardIntoCompareRole(CompareRoleAtPane(1));
        check(controlledInputActions_.empty(), L"Compare paste target wall rejects clipboard access independently of active pane");
        normal(); compare();
        compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = false;
        compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].visible = false;
        settings_.shortcutCopy = fasticc::MakeShortcutBinding('C');
        key(hwnd_, 'C');
        check(controlledInputActions_ == std::vector<std::wstring>{L"Copy"}, L"Compare declared configured Copy reaches production action");

        normal();
        settings_.thumbnailSidebarExpanded = false;
        CompareEntryRequest compareTreeEntry;
        compareTreeEntry.autoFill = CompareEntryAutoFillPolicy::None;
        compareTreeEntry.directRecallSession = false;
        compareTreeEntry.initialLayout = CompareLayout::TwoVertical;
        compareTreeEntry.roleMru = {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3};
        compareTreeEntry.roleOrder = BuildCompareLayoutRoles(CompareLayout::TwoVertical);
        check(EnterCompareWorkspace(compareTreeEntry), L"production Compare entry accepts the thumbnail-tree scenario");
        const int emptyPane = ComparePaneForRole(CompareRole::Compare1);
        ClearCompareRoleContent(CompareRole::Compare1);
        compareThumbnailBrowserStates_[CompareRoleIndex(CompareRole::Original)].visible = false;
        compareThumbnailBrowserStates_[CompareRoleIndex(CompareRole::Compare1)].Reset(true);
        compareSession_.SetActivePane(emptyPane);
        settings_.shortcutPrevious = fasticc::AppSettings{}.shortcutPrevious;
        settings_.shortcutThumbnail = fasticc::AppSettings{}.shortcutThumbnail;
        check(ComparePaneShowsThumbnailBrowser(emptyPane) && !ComparePaneExplicitThumbnailBrowser(emptyPane),
            L"empty Compare pane starts with an automatic picker");
        check(settings_.thumbnailSidebarExpanded,
            L"production Compare entry expands the shared folder tree from a persisted collapsed state");
        {
            const bool savedSidebarExpanded = settings_.thumbnailSidebarExpanded;
            const auto defaultCompareChrome = BuildCompareThumbnailBrowserChromeLayout(emptyPane);
            const std::size_t defaultTreeCapacity = CurrentThumbnailSidebarTreeRowCapacity();
            check(settings_.thumbnailSidebarExpanded && ThumbnailSidebarVisibilityProgress() >= 0.99f &&
                defaultCompareChrome.sidebar.right - defaultCompareChrome.sidebar.left > UiF(140.0f) &&
                !VisibleThumbnailSidebarTreeRows(defaultTreeCapacity).empty(),
                L"Compare thumbnail view defaults to an expanded left folder tree");
            SetThumbnailSidebarExpanded(false);
            check(!settings_.thumbnailSidebarExpanded && ThumbnailSidebarVisibilityProgress() <= 0.01f,
                L"Compare thumbnail view can be manually collapsed after entry");
            ToggleCompareThumbnailBrowser(emptyPane);
            check(ComparePaneExplicitThumbnailBrowser(emptyPane) && settings_.thumbnailSidebarExpanded,
                L"reopening the Compare picker restores the default expanded folder tree");
            CloseCompareThumbnailBrowser(emptyPane, true);
            SetThumbnailSidebarExpanded(false);
            check(!ComparePaneShowsThumbnailBrowser(emptyPane) && !ViewportThumbnailBrowserActive(),
                L"closing an automatic Compare empty picker leaves a suppressed empty pane");
            ToggleCompareThumbnailBrowser(emptyPane);
            check(ComparePaneExplicitThumbnailBrowser(emptyPane) && settings_.thumbnailSidebarExpanded,
                L"the empty Compare pane can reopen its picker explicitly after suppression");
            SetThumbnailSidebarExpanded(false);
            check(ViewportThumbnailBrowserActive() && ThumbnailInputActive(),
                L"reopened Compare empty picker activates thumbnail browser and sidebar toggle");
            SetThumbnailSidebarExpanded(false);
            const auto collapsedChrome = BuildCompareThumbnailBrowserChromeLayout(emptyPane);
            check(collapsedChrome.sidebar.right <= collapsedChrome.sidebar.left + UiF(1.0f) &&
                collapsedChrome.sidebarToggle.left >= collapsedChrome.canvas.left &&
                collapsedChrome.sidebarToggle.right > collapsedChrome.sidebarToggle.left,
                L"collapsed Compare sidebar toggle sits cleanly inside the pane left edge");
            std::wstring ignoredSidebarClickPath;
            const int toggleCx = static_cast<int>(std::lround(
                (collapsedChrome.sidebarToggle.left + collapsedChrome.sidebarToggle.right) * 0.5f));
            const int toggleCy = static_cast<int>(std::lround(
                (collapsedChrome.sidebarToggle.top + collapsedChrome.sidebarToggle.bottom) * 0.5f));
            check(HitCompareEmptyPicker(emptyPane, toggleCx, toggleCy, ignoredSidebarClickPath) &&
                settings_.thumbnailSidebarExpanded,
                L"clicking collapsed Compare sidebar toggle expands the sidebar");
            const auto expandedChrome = BuildCompareThumbnailBrowserChromeLayout(emptyPane);
            check(expandedChrome.sidebar.right - expandedChrome.sidebar.left > UiF(140.0f),
                L"expanded Compare sidebar exposes full folder sidebar width");
            const int expandedToggleCx = static_cast<int>(std::lround(
                (expandedChrome.sidebarToggle.left + expandedChrome.sidebarToggle.right) * 0.5f));
            const int expandedToggleCy = static_cast<int>(std::lround(
                (expandedChrome.sidebarToggle.top + expandedChrome.sidebarToggle.bottom) * 0.5f));
            check(HitCompareEmptyPicker(emptyPane, expandedToggleCx, expandedToggleCy, ignoredSidebarClickPath) &&
                !settings_.thumbnailSidebarExpanded,
                L"clicking expanded Compare sidebar toggle collapses the sidebar");
            const int originalPane = ComparePaneForRole(CompareRole::Original);
            compareSession_.SetActivePane(originalPane);
            check(!ThumbnailInputActive(),
                L"active loaded Compare pane keeps image shortcuts even when peer pane is an empty picker");
            SetThumbnailSidebarExpanded(true);
            RECT sidebarWindowRect{};
            const bool haveSidebarWindowRect = GetWindowRect(hwnd_, &sidebarWindowRect) != FALSE;
            const int sidebarTestWindowWidth = static_cast<int>(std::ceil(UiF(1400.0f)));
            const int sidebarTestWindowHeight = static_cast<int>(std::ceil(UiF(950.0f)));
            const bool sidebarTestWindowResized = haveSidebarWindowRect && SetWindowPos(hwnd_, nullptr,
                sidebarWindowRect.left, sidebarWindowRect.top, sidebarTestWindowWidth, sidebarTestWindowHeight,
                SWP_NOZORDER | SWP_NOACTIVATE) != FALSE;
            check(sidebarTestWindowResized,
                L"Compare sidebar edge regression establishes a wide controlled client geometry");
            if (sidebarTestWindowResized) {
                LayoutToolbarButtons();
                UpdateWindow(hwnd_);
            }
            compareSession_.ConfigureLayout(CompareLayout::FourGrid,
                {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3},
                {CompareRole::Original, CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3});
            ClearCompareRoleContent(CompareRole::Compare2);
            compareThumbnailBrowserStates_[CompareRoleIndex(CompareRole::Compare2)].Reset(true);
            const int bottomLeftPane = ComparePaneForRole(CompareRole::Compare2);
            compareSession_.SetActivePane(ComparePaneForRole(CompareRole::Original));
            SetFocus(hwnd_);
            check(ComparePaneShowsThumbnailBrowser(bottomLeftPane) &&
                !ComparePaneExplicitThumbnailBrowser(bottomLeftPane) &&
                !ThumbnailInputActive() && !BuildCurrentKeyRouteContext().thumbnailBrowserVisible &&
                ThumbnailEscapeInputActive() && BuildCurrentEscapeContext().thumbnailBrowserVisible,
                L"automatic peer picker keeps Escape ownership without intercepting loaded-pane shortcuts");
            const auto fourGridChrome = BuildCompareThumbnailBrowserChromeLayout(bottomLeftPane);
            const std::wstring longInfoName = (root / L"very_long_wrapped_compare_reference_filename_for_sidebar_tree_budget_check_2026.png").wstring();
            const float infoCardH = ThumbnailSidebarInfoCardHeightForLayout(fourGridChrome, true, longInfoName);
            const std::size_t sectionLimit = ThumbnailSidebarFavoriteRowLimitForLayout(fourGridChrome, true, infoCardH);
            const auto favorites = ThumbnailSidebarFavoriteRows(sectionLimit);
            const auto recent = ThumbnailSidebarRecentRows(sectionLimit);
            const std::size_t treeCapacity = ThumbnailSidebarTreeRowCapacityForLayout(
                fourGridChrome, true, favorites.size(), recent.size(), infoCardH);
            check(treeCapacity >= 2u && !VisibleThumbnailSidebarTreeRows(treeCapacity).empty(),
                L"compact four-way Compare sidebar keeps folder tree rows visible even with a long wrapped filename");
            if (sidebarTestWindowResized) {
                const int bottomRightPane = ComparePaneForRole(CompareRole::Compare3);
                const auto bottomRightChrome = BuildCompareThumbnailBrowserChromeLayout(bottomRightPane);
                const D2D1_RECT_F toolbar = ToolbarPanelBaseRect();
                const bool bottomLeftSidebarClear = !RectsIntersect(fourGridChrome.sidebar, toolbar);
                const bool bottomRightSidebarOverlapsToolbar = RectsIntersect(bottomRightChrome.sidebar, toolbar);
                const float expectedRightContentBottom = std::clamp(
                    toolbar.top - UiF(8.0f), bottomRightChrome.sidebar.top, bottomRightChrome.sidebar.bottom);
                check(std::fabs(fourGridChrome.sidebar.bottom - fourGridChrome.canvas.bottom) <= UiF(1.0f) &&
                    std::fabs(bottomRightChrome.sidebar.bottom - bottomRightChrome.canvas.bottom) <= UiF(1.0f),
                    L"both bottom Compare thumbnail sidebars paint through their pane bottoms");
                check(bottomLeftSidebarClear &&
                    std::fabs(fourGridChrome.sidebarContent.bottom - fourGridChrome.canvas.bottom) <= UiF(1.0f),
                    L"bottom-left Compare sidebar content reaches the pane bottom when it misses the toolbar");
                check(bottomRightSidebarOverlapsToolbar &&
                    std::fabs(bottomRightChrome.sidebarContent.bottom - expectedRightContentBottom) <= UiF(1.0f) &&
                    bottomRightChrome.sidebarContent.bottom < bottomRightChrome.sidebar.bottom,
                    L"bottom-right Compare sidebar content ends above its overlapping toolbar");
                const float cardBottom = bottomRightChrome.sidebarContent.bottom - UiF(9.0f);
                const float cardHeight = ThumbnailSidebarInfoCardHeightForLayout(
                    bottomRightChrome, true, ThumbnailBrowserSidebarInfoPath(bottomRightPane));
                const D2D1_RECT_F card = D2D1::RectF(
                    bottomRightChrome.sidebar.left + UiF(9.0f), cardBottom - cardHeight,
                    bottomRightChrome.sidebar.right - UiF(9.0f), cardBottom);
                check(cardHeight > 0.0f && !RectsIntersect(card, toolbar),
                    L"bottom-right Compare source-information card avoids the floating toolbar");
                check(std::fabs(fourGridChrome.grid.bottom - ThumbnailBrowserContentBottom(fourGridChrome.canvas)) <= UiF(1.0f) &&
                    std::fabs(bottomRightChrome.grid.bottom - ThumbnailBrowserContentBottom(bottomRightChrome.canvas)) <= UiF(1.0f),
                    L"four-way Compare thumbnail grids retain the toolbar-safe bottom footprint");
            }
            compareSession_.ConfigureLayout(CompareLayout::TwoVertical,
                {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3},
                {CompareRole::Original, CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3});
            compareSession_.SetActivePane(emptyPane);
            if (haveSidebarWindowRect) {
                SetWindowPos(hwnd_, nullptr, sidebarWindowRect.left, sidebarWindowRect.top,
                    sidebarWindowRect.right - sidebarWindowRect.left,
                    sidebarWindowRect.bottom - sidebarWindowRect.top,
                    SWP_NOZORDER | SWP_NOACTIVATE);
                LayoutToolbarButtons();
                UpdateWindow(hwnd_);
            }
            SetThumbnailSidebarExpanded(savedSidebarExpanded);
            CloseCompareThumbnailBrowser(emptyPane, true);
        }
        key(hwnd_, 'F');
        check(ComparePaneExplicitThumbnailBrowser(emptyPane), L"F opens the explicit wall from the suppressed empty pane");
        key(hwnd_, VK_ESCAPE);
        check(workspaceMode_ == WorkspaceMode::Compare, L"Esc closes the explicit wall before leaving Compare");
        CloseCompareThumbnailBrowser(emptyPane, true);
        key(hwnd_, VK_ESCAPE);
        check(workspaceMode_ == WorkspaceMode::Normal, L"Esc exits Compare when the empty-pane picker is suppressed");

        normal();
        folderBrowse_.ThumbnailFilter().extension = L".jpg";
        check(ThumbnailMetadataPassesFilter((root / L"sample.jfif").wstring()) &&
            !ThumbnailMetadataPassesFilter((root / L"sample.png").wstring()),
            L"thumbnail JPG filter accepts JFIF via the shared JPEG family");

        // Thumbnail sizing presets, adaptive width fill, Ctrl+wheel zoom + scroll anchor preservation.
        {
            normal();
            const D2D1_RECT_F wideSide = D2D1::RectF(0.0f, 0.0f, UiF(1280.0f), UiF(720.0f));
            ApplyThumbnailSizeChange(static_cast<int>(ThumbnailSizePreset::Small), 0);
            const auto smallLayout = BuildNormalThumbnailBrowserLayout(wideSide, 80u);
            ApplyThumbnailSizeChange(static_cast<int>(ThumbnailSizePreset::Medium), 0);
            const auto medLayout = BuildNormalThumbnailBrowserLayout(wideSide, 80u);
            ApplyThumbnailSizeChange(static_cast<int>(ThumbnailSizePreset::Large), 0);
            const auto largeLayout = BuildNormalThumbnailBrowserLayout(wideSide, 80u);
            check(largeLayout.cell > medLayout.cell && medLayout.cell > smallLayout.cell,
                L"thumbnail size presets strictly increase cell width Small < Medium < Large");
            const float wideAvailW = largeLayout.content.right - largeLayout.content.left;
            const float wideSpan = largeLayout.columns * largeLayout.cell +
                std::max(0, largeLayout.columns - 1) * largeLayout.gap;
            check(std::fabs(wideSpan - wideAvailW) <= UiF(2.0f),
                L"adaptive thumbnail grid fills available width without trailing gap");
            check(std::fabs(largeLayout.cellHeight - (largeLayout.cell + ThumbnailCardFilenameBandHeight(largeLayout.cell))) <= UiF(1.0f),
                L"large thumbnail card height uses fixed filename band without bottom whitespace");

            // Ctrl+wheel zoom and scrollRow anchor preservation
            ApplyThumbnailSizeChange(static_cast<int>(ThumbnailSizePreset::Small), 0);
            normalThumbnailBrowserState_.scrollRow = 2;
            const auto beforeWheel = BuildNormalThumbnailBrowserLayout(NormalThumbnailBrowserGridRect(), 80u);
            const std::size_t expectedAnchor = beforeWheel.firstItem;
            const D2D1_RECT_F gridRect = NormalThumbnailBrowserGridRect();
            const int wheelX = static_cast<int>((gridRect.left + gridRect.right) * 0.5f);
            const int wheelY = static_cast<int>((gridRect.top + gridRect.bottom) * 0.5f);
            const int prevCustomDip = settings_.thumbnailCustomCellDip;
            check(HandleNormalThumbnailBrowserWheel(wheelX, wheelY, WHEEL_DELTA, true) &&
                settings_.thumbnailCustomCellDip > prevCustomDip,
                L"Ctrl+wheel increases thumbnail custom cell width");
            const auto afterWheel = BuildNormalThumbnailBrowserLayout(NormalThumbnailBrowserGridRect(), 80u);
            check(expectedAnchor == 0u || afterWheel.firstItem <= expectedAnchor + static_cast<std::size_t>(afterWheel.columns),
                L"thumbnail size change preserves scroll anchor neighborhood");
            // High-precision wheel accumulation: 4 x 30 equals 1 x 120 for zoom and scroll.
            {
                thumbnailSizeWheelRemainder_ = 0;
                const int zoomBaselineDip = settings_.thumbnailCustomCellDip;
                check(HandleNormalThumbnailBrowserWheel(wheelX, wheelY, WHEEL_DELTA, true),
                    L"single 120 Ctrl+wheel step applies");
                const int singleZoomDelta = settings_.thumbnailCustomCellDip - zoomBaselineDip;
                check(singleZoomDelta > 0, L"single 120 Ctrl+wheel step increases cell size");
                ApplyThumbnailSizeChange(ClassifyThumbnailSizePresetFromDip(zoomBaselineDip), zoomBaselineDip);
                thumbnailSizeWheelRemainder_ = 0;
                for (int i = 0; i < 3; ++i) {
                    HandleNormalThumbnailBrowserWheel(wheelX, wheelY, 30, true);
                }
                check(settings_.thumbnailCustomCellDip == zoomBaselineDip && thumbnailSizeWheelRemainder_ == 90,
                    L"sub-notch Ctrl+wheel deltas accumulate without premature zoom");
                HandleNormalThumbnailBrowserWheel(wheelX, wheelY, 30, true);
                check(settings_.thumbnailCustomCellDip - zoomBaselineDip == singleZoomDelta &&
                    thumbnailSizeWheelRemainder_ == 0,
                    L"four 30 Ctrl+wheel deltas match one 120 zoom step");

                const auto savedFiles = files_;
                const auto savedIndex = currentIndex_;
                files_.clear();
                for (int i = 0; i < 80; ++i) {
                    files_.push_back((root / (L"wheel_" + std::to_wstring(i) + L".png")).wstring());
                }
                currentIndex_ = 0u;
                normalThumbnailBrowseOverrideActive_ = false;
                InvalidateNormalThumbnailBrowserCandidateCache();
                normalThumbnailBrowserState_.scrollWheelRemainder = 0;
                normalThumbnailBrowserState_.scrollRow = 0;
                HandleNormalThumbnailBrowserWheel(wheelX, wheelY, -WHEEL_DELTA, false);
                const int singleScrollRow = normalThumbnailBrowserState_.scrollRow;
                check(singleScrollRow == 1, L"single -120 scroll delta advances one row");
                normalThumbnailBrowserState_.scrollRow = 0;
                normalThumbnailBrowserState_.scrollWheelRemainder = 0;
                for (int i = 0; i < 3; ++i) {
                    HandleNormalThumbnailBrowserWheel(wheelX, wheelY, -30, false);
                }
                check(normalThumbnailBrowserState_.scrollRow == 0 &&
                    normalThumbnailBrowserState_.scrollWheelRemainder == -90,
                    L"sub-notch scroll deltas accumulate without premature row jump");
                HandleNormalThumbnailBrowserWheel(wheelX, wheelY, -30, false);
                check(normalThumbnailBrowserState_.scrollRow == singleScrollRow &&
                    normalThumbnailBrowserState_.scrollWheelRemainder == 0,
                    L"four -30 scroll deltas match one -120 scroll step");
                files_ = savedFiles;
                currentIndex_ = savedIndex;
                InvalidateNormalThumbnailBrowserCandidateCache();
            }
            ApplyThumbnailSizeChange(static_cast<int>(ThumbnailSizePreset::Medium), 0);
        }

        // Multi-select type filter, reset, custom expression Enter/clear/units, dimension probe backfill,
        // aspect-ratio sort, sort panel auto-toggle/close, browse projection and similarity reference.
        {
            normal();
            ApplyThumbnailFilterCommand(ThumbnailFilterReset);
            ApplyThumbnailFilterCommand(ThumbnailFilterTypeJpg);
            ApplyThumbnailFilterCommand(ThumbnailFilterTypePng);
            check(ThumbnailMetadataPassesFilter((root / L"one.jpg").wstring()) &&
                ThumbnailMetadataPassesFilter((root / L"two.png").wstring()) &&
                !ThumbnailMetadataPassesFilter((root / L"three.webp").wstring()),
                L"multi-select type filter accepts JPG+PNG and rejects WEBP");
            ApplyThumbnailFilterCommand(ThumbnailFilterTypeJpg);
            check(!ThumbnailMetadataPassesFilter((root / L"one.jpg").wstring()) &&
                ThumbnailMetadataPassesFilter((root / L"two.png").wstring()),
                L"toggling an active type chip removes only that type bit");
            ApplyThumbnailFilterCommand(ThumbnailFilterReset);
            check(ThumbnailActiveFilterCount() == 0 && folderBrowse_.ThumbnailFilter().typeMask == 0u,
                L"filter reset clears multi-select type mask");

            check(ApplyThumbnailCustomFilterExpression(L"大小>=1M 类型=jpg,gif 方向=横"),
                L"custom filter parses shorthand units, comma-separated types and orientation");
            check(folderBrowse_.ThumbnailFilter().minimumBytes == 1024ull * 1024ull &&
                (folderBrowse_.ThumbnailFilter().typeMask & fasticc::kThumbnailTypeMaskJpg) != 0u &&
                (folderBrowse_.ThumbnailFilter().typeMask & fasticc::kThumbnailTypeMaskGif) != 0u &&
                folderBrowse_.ThumbnailFilter().orientation == fasticc::ThumbnailOrientationFilter::Landscape,
                L"custom filter populates bytes, typeMask and orientation accurately");
            EnsureThumbnailCustomFilterEdit();
            if (thumbnailCustomFilterEdit_) {
                SetWindowTextW(thumbnailCustomFilterEdit_, L"宽>=2000");
                SendMessageW(thumbnailCustomFilterEdit_, WM_KEYDOWN, VK_RETURN, 0);
                check(folderBrowse_.ThumbnailFilter().minimumWidth == 2000u,
                    L"Enter in custom filter edit applies expression immediately");
                SetWindowTextW(thumbnailCustomFilterEdit_, L"");
                ApplyThumbnailCustomFilterFromControl();
                check(ThumbnailActiveFilterCount() == 0 && thumbnailCustomFilterExpression_.empty(),
                    L"applying empty custom filter clears active filters");
            }

            // Dimension probe backfill and dimensionsProbed filtering
            const std::wstring widePath = (root / L"wide.jpg").wstring();
            const std::wstring tallPath = (root / L"tall.png").wstring();
            const std::wstring brokenPath = (root / L"broken.png").wstring();
            files_ = {widePath, tallPath, brokenPath};
            currentIndex_ = 0u;
            normalThumbnailBrowseOverrideActive_ = false;
            normalThumbnailBrowseCommittedDirectory_ = root.wstring();
            RebuildNavigationIndex();
            normalThumbnailSelection_.clear();
            normalThumbnailSelectionAnchor_ = 1u;
            InvalidateNormalThumbnailBrowserCandidateCache();
            PruneThumbnailInputSelection();
            check(normalThumbnailBrowserCandidateCacheDirty_ &&
                normalThumbnailBrowserCandidateIndices_.empty() && !normalThumbnailSelectionAnchor_,
                L"empty selection pruning keeps the directory thumbnail projection lazy for viewport input");
            normalThumbnailSelection_ = {widePath, (root / L"missing-selection.jpg").wstring()};
            PruneThumbnailInputSelection();
            check(normalThumbnailSelection_.size() == 1u && normalThumbnailSelection_[0] == widePath,
                L"nonempty selection pruning still removes paths outside the current thumbnail candidates");
            normalThumbnailSelection_.clear();
            folderBrowse_.UpsertThumbnailMetadata(widePath, {});
            folderBrowse_.UpsertThumbnailMetadata(tallPath, {});
            folderBrowse_.UpsertThumbnailMetadata(brokenPath, {});
            folderBrowse_.ThumbnailFilter().minimumWidth = 1000u;
            check(ThumbnailMetadataPassesFilter(brokenPath), L"unprobed entry stays provisional");
            auto* probeBatch = new ThumbnailDimensionProbeAsyncResult();
            probeBatch->generation = thumbnailDimensionProbeGeneration_.load(std::memory_order_acquire);
            probeBatch->prefetchEpoch = imageCache_.CurrentPrefetchEpoch();
            probeBatch->entries.push_back({widePath, 3000u, 1000u, true, true, false});
            probeBatch->entries.push_back({tallPath, 1200u, 2400u, true, true, false});
            probeBatch->entries.push_back({brokenPath, 0u, 0u, false, true, false});
            thumbnailDimensionProbeInFlight_ = true;
            HandleThumbnailDimensionProbeBatchReady(probeBatch);
            check(ThumbnailMetadataPassesFilter(widePath) &&
                ThumbnailMetadataPassesFilter(tallPath) &&
                !ThumbnailMetadataPassesFilter(brokenPath),
                L"dimension probe backfill commits real sizes and filters probed-invalid entries");

            // Aspect ratio sort + browse projection into normal Left/Right navigation
            ApplyThumbnailFilterCommand(ThumbnailFilterReset);
            SetThumbnailSortModeAndRefresh(fasticc::ThumbnailSortMode::AspectRatioDescending);
            const auto& sortedAsc = NormalThumbnailBrowserCandidateIndices();
            check(sortedAsc.size() >= 2u && sortedAsc[0] == 0u && sortedAsc[1] == 1u,
                L"aspect ratio descending ranks wider image first");
            SetThumbnailSortModeAndRefresh(fasticc::ThumbnailSortMode::AspectRatioAscending);
            const auto& sortedRev = NormalThumbnailBrowserCandidateIndices();
            check(sortedRev.size() >= 3u && sortedRev.back() == 0u,
                L"aspect ratio ascending ranks widest image last");
            const auto projectedNext = ResolveThumbnailProjectedBrowseStep(1u, 1, 1u, true);
            check(projectedNext && *projectedNext == 0u,
                L"normal browse navigation projects active thumbnail sort order");

            // Sort panel active click toggles direction and closes popup
            normalThumbnailSortExpanded_ = true;
            const auto sortChrome = BuildNormalThumbnailBrowserChromeLayout();
            const float pad = UiF(9), rowH = UiF(26);
            const int aspectRowX = static_cast<int>((sortChrome.popupPanel.left + sortChrome.popupPanel.right) * 0.5f);
            const int aspectRowY = static_cast<int>(sortChrome.popupPanel.top + pad + 8.5f * rowH);
            check(HandleThumbnailSortPanelClick(sortChrome, aspectRowX, aspectRowY) &&
                !normalThumbnailSortExpanded_ &&
                folderBrowse_.ThumbnailSort() == fasticc::ThumbnailSortMode::AspectRatioDescending,
                L"clicking active sort criterion flips direction and closes sort menu");

            // Custom similarity reference path
            folderBrowse_.SetThumbnailSimilarityReferencePath(tallPath);
            check(SamePath(EffectiveThumbnailSimilarityReferencePath(), tallPath),
                L"custom similarity reference overrides current viewed path");
            folderBrowse_.SetThumbnailSimilarityReferencePath({});
            SetThumbnailSortModeAndRefresh(fasticc::ThumbnailSortMode::Explorer);

            // Sort with subfolder preserves grid-index anchor/focus so Shift-extend stays accurate.
            {
                const auto savedFolders = normalThumbnailBrowseFolders_;
                const auto savedFiles = files_;
                const auto savedIndex = currentIndex_;
                const std::wstring sub = (root / L"sub").wstring();
                const std::wstring imgA = (root / L"A.png").wstring();
                const std::wstring imgB = (root / L"B.png").wstring();
                const std::wstring imgC = (root / L"C.png").wstring();
                const std::wstring imgD = (root / L"D.png").wstring();
                normalThumbnailBrowseFolders_ = {sub};
                files_ = {imgA, imgB, imgC, imgD};
                currentIndex_ = 0u;
                normalThumbnailBrowseOverrideActive_ = false;
                normalThumbnailBrowseCommittedDirectory_ = root.wstring();
                RebuildNavigationIndex();
                SetThumbnailSortModeAndRefresh(fasticc::ThumbnailSortMode::NameAscending);
                normalThumbnailFocusedItem_ = 2u; // [sub, A, B, C, D] -> B
                SetNormalThumbnailSingleSelection(2u);
                SetThumbnailSortModeAndRefresh(fasticc::ThumbnailSortMode::NameDescending);
                // [sub, D, C, B, A] -> B moved to 3, A is 4.
                check(normalThumbnailSelectionAnchor_ == 3u && normalThumbnailFocusedItem_ == 3u,
                    L"sorting descending with subfolder remaps anchor and focus by path with folder offset");
                ExtendNormalThumbnailSelection(4u);
                check(normalThumbnailSelection_.size() == 2u &&
                    SamePath(normalThumbnailSelection_[0], imgB) &&
                    SamePath(normalThumbnailSelection_[1], imgA),
                    L"Shift-extending A after descending sort selects only B and A");
                normalThumbnailBrowseFolders_ = savedFolders;
                files_ = savedFiles;
                currentIndex_ = savedIndex;
                RebuildNavigationIndex();
                SetThumbnailSortModeAndRefresh(fasticc::ThumbnailSortMode::Explorer);
            }

            // Quick filter pills (Time/Size/Resolution K-tiers), jump links, draft+apply/cancel, exclude keywords, exact extensions, 3D/PDF
            normal();
            ApplyThumbnailFilterCommand(ThumbnailFilterReset);
            const auto quickChrome = BuildThumbnailBrowserChromeLayout(
                D2D1::RectF(0.0f, 0.0f, UiF(1280.0f), UiF(720.0f)), -1);
            const auto narrowChrome = BuildThumbnailBrowserChromeLayout(
                D2D1::RectF(0.0f, 0.0f, UiF(780.0f), UiF(720.0f)), -1);
            check(quickChrome.showQuickFilterPills &&
                quickChrome.quickTimeLabel == L"不限时间" &&
                quickChrome.quickSizeLabel == L"不限大小" &&
                quickChrome.quickResLabel == L"不限分辨率",
                L"wide thumbnail toolbar exposes quick time/size/resolution filter pills");
            check(!narrowChrome.showQuickFilterPills,
                L"narrow thumbnail toolbar folds quick filter pills into filter panel");

            // Test K-tier long-edge resolution presets (<0.5K, <1K, <2K, <4K, >=4K)
            const std::wstring tinyThumb = (root / L"tiny_thumb.png").wstring();
            const std::wstring hdImg = (root / L"hd_1080p.jpg").wstring();
            const std::wstring uhdImg = (root / L"uhd_4k.jpg").wstring();
            const std::wstring model3d = (root / L"mesh.glb").wstring();
            const std::wstring docPdf = (root / L"lookbook.pdf").wstring();
            files_ = {tinyThumb, hdImg, uhdImg, model3d, docPdf};
            currentIndex_ = 0u;
            InvalidateNormalThumbnailBrowserCandidateCache();
            folderBrowse_.UpsertThumbnailMetadata(tinyThumb, {120ull * 1024ull, 0u, 0u, 360u, 480u, true, true});
            folderBrowse_.UpsertThumbnailMetadata(hdImg, {2ull * 1024ull * 1024ull, 0u, 0u, 1920u, 1080u, true, true});
            folderBrowse_.UpsertThumbnailMetadata(uhdImg, {18ull * 1024ull * 1024ull, 0u, 0u, 3840u, 2160u, true, true});
            folderBrowse_.UpsertThumbnailMetadata(model3d, {14ull * 1024ull * 1024ull, 0u, 0u, 0u, 0u, false, true});
            folderBrowse_.UpsertThumbnailMetadata(docPdf, {22ull * 1024ull * 1024ull, 0u, 0u, 0u, 0u, false, true});

            ApplyThumbnailFilterCommand(ThumbnailFilterResLt05k);
            check(ThumbnailMetadataPassesFilter(tinyThumb) && !ThumbnailMetadataPassesFilter(hdImg) &&
                !ThumbnailMetadataPassesFilter(uhdImg) && !ThumbnailMetadataPassesFilter(model3d),
                L"小于 0.5K matches longEdge<=511 only");
            ApplyThumbnailFilterCommand(ThumbnailFilterResLt2k);
            check(ThumbnailMetadataPassesFilter(tinyThumb) && ThumbnailMetadataPassesFilter(hdImg) &&
                !ThumbnailMetadataPassesFilter(uhdImg),
                L"小于 2K matches 1920x1080 and excludes 4K");
            ApplyThumbnailFilterCommand(ThumbnailFilterResGe4k);
            check(!ThumbnailMetadataPassesFilter(tinyThumb) && !ThumbnailMetadataPassesFilter(hdImg) &&
                ThumbnailMetadataPassesFilter(uhdImg),
                L"4K 及以上 matches longEdge>=3840");
            ApplyThumbnailFilterCommand(ThumbnailFilterReset);

            // Test quick dropdown click -> immediate apply, and jump row -> opens two-column panel with draft
            thumbnailQuickFilterPopup_ = ThumbnailQuickFilterPopup::Size;
            const auto sizePopupChrome = BuildNormalThumbnailBrowserChromeLayout();
            const int jumpX = static_cast<int>((sizePopupChrome.popupPanel.left + sizePopupChrome.popupPanel.right) * 0.5f);
            const int jumpY = static_cast<int>(sizePopupChrome.popupPanel.bottom - UiF(16.0f));
            check(HandleThumbnailQuickFilterPanelClick(sizePopupChrome, jumpX, jumpY) &&
                thumbnailQuickFilterPopup_ == ThumbnailQuickFilterPopup::None &&
                normalThumbnailFilterExpanded_,
                L"quick size dropdown '自定义区间...' opens the two-column filter panel");

            // Draft edits do not affect live filter until CommitThumbnailFilterDraft()
            if (thumbnailFilterExcludeEdit_) {
                SetWindowTextW(thumbnailFilterExcludeEdit_, L"_thumb");
                AddThumbnailFilterDraftExcludeKeywordFromControl();
            }
            ApplyThumbnailFilterCommandToState(ThumbnailFilterType3d, thumbnailFilterDraft_, thumbnailFilterDraftTimeUseCreated_, false);
            check(folderBrowse_.ThumbnailFilter().typeMask == 0u && folderBrowse_.ThumbnailFilter().excludeKeywords.empty(),
                L"two-column panel keeps edits in draft until Apply is clicked");
            CommitThumbnailFilterDraft();
            check(!normalThumbnailFilterExpanded_ &&
                (folderBrowse_.ThumbnailFilter().typeMask & fasticc::kThumbnailTypeMask3d) != 0u &&
                ThumbnailMetadataPassesFilter(model3d) && !ThumbnailMetadataPassesFilter(docPdf),
                L"Apply commits 3D format filter and closes panel");

            // Exclude keyword + exact extension + YYYY-MM-DD date range
            ApplyThumbnailFilterCommand(ThumbnailFilterReset);
            OpenThumbnailFilterPanelWithDraft(true);
            if (thumbnailFilterExcludeEdit_) {
                SetWindowTextW(thumbnailFilterExcludeEdit_, L"_thumb");
                AddThumbnailFilterDraftExcludeKeywordFromControl();
            }
            thumbnailFilterDraft_.exactExtensions = {L".png", L".jpg"};
            CommitThumbnailFilterDraft();
            check(!ThumbnailMetadataPassesFilter(tinyThumb) && ThumbnailMetadataPassesFilter(hdImg) &&
                !ThumbnailMetadataPassesFilter(model3d),
                L"exclude keyword hides tiny_thumb.png while exactExtensions accepts .jpg");

            std::uint64_t tStart = 0u, tEnd = 0u;
            check(ParseThumbnailFilterDateYyyyMmDd(L"2026-01-01", false, tStart) &&
                ParseThumbnailFilterDateYyyyMmDd(L"2026-12-31", true, tEnd) && tStart < tEnd &&
                FormatThumbnailFilterDateYyyyMmDd(tStart) == L"2026-01-01",
                L"date parser/formatter round-trips YYYY-MM-DD cleanly");

            ApplyThumbnailFilterCommand(ThumbnailFilterReset);
        }
        // Exercise the production rail hit-test and pointer teardown with a
        // multi-page descriptor. No backend is installed: this is an input
        // lifecycle test, not PDF rendering or visual acceptance.
        for (int finish = 0; finish < 4; ++finish) {
            normal(); normalThumbnailBrowserState_.Reset(true);
            const auto path = (root / L"scrub-input.pdf").wstring();
            pdfRuntime_.BeginDocumentOpen(path, 0u);
            fasticc::PdfDocumentDescriptor document;
            document.path = path;
            document.pages.assign(5u, fasticc::PdfPageDescriptor{600.0f, 800.0f});
            pdfRuntime_.CompleteDocumentOpen(nullptr, std::move(document), 0u);
            RECT client{}; GetClientRect(hwnd_, &client);
            const auto metrics = fasticc::ComputePdfScrollIndicatorMetrics(
                static_cast<float>(client.left), static_cast<float>(client.top),
                static_cast<float>(client.right - client.left), 5u, 0.0f, UiF(1.0f));
            const int x = static_cast<int>(metrics.thumbLeft + metrics.thumbWidth * 0.5f);
            const int y = static_cast<int>(metrics.top);
            check(PdfScrollIndicatorHitTest(x, y, true) &&
                  !PdfScrollIndicatorHitTest(client.right / 2, y + Ui(20), true),
                  L"PDF rail hover holds the visible rail, not the page badge");
            check(HandlePdfScrollIndicatorLeftButtonDown(x, y) && pdfPageScrubbing_ &&
                  pointerInteractionOwner_ == fasticc::PointerInteractionOwner::PdfPageScrub &&
                  GetCapture() == hwnd_, L"PDF rail production press owns capture and scrub");
            if (finish == 0) {
                // Win32 can coalesce the last move before delivering button-up.
                SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(client.right - 1, y));
                check(pdfPageScrubTargetPage_ == 4u, L"PDF rail release uses the final pointer position");
            }
            else if (finish == 1) ExitPdfDocument(false);
            else if (finish == 2) {
                HWND other = CreateWindowExW(0, L"STATIC", L"", WS_CHILD,
                    0, 0, 1, 1, hwnd_, nullptr, instance_, nullptr);
                check(other != nullptr, L"PDF capture-loss test child exists");
                if (other) { SetCapture(other); ReleaseCapture(); DestroyWindow(other); }
            } else {
                ReleaseCapture(); // Win32 normally cancels synchronously.
                // Also cover defensive teardown after physical capture has
                // already gone but its logical owner still needs retirement.
                pdfPageScrubbing_ = true;
                pointerInteractionOwner_ = fasticc::PointerInteractionOwner::PdfPageScrub;
                EndPdfPageScrub(false);
            }
            check(!pdfPageScrubbing_ && GetCapture() != hwnd_ &&
                  pointerInteractionOwner_ == fasticc::PointerInteractionOwner::None,
                  L"PDF finish/exit/capture loss retires logical and physical owner");
            const auto target = pdfPageScrubTargetPage_;
            UpdatePdfPageScrub(client.right, y);
            check(pdfPageScrubTargetPage_ == target,
                  L"PDF movement after teardown cannot continue page scrub");
        }
        // F0 production lifecycle: capture/focus loss must cancel the
        // authoritative PDF page-scrub owner instead of leaving a stuck drag.
        normal(); normalThumbnailBrowserState_.Reset(true);
        pdfPageScrubbing_ = true;
        pdfPageScrubInitialPage_ = 0u;
        pdfPageScrubTargetPage_ = 1u;
        BeginPointerInteraction(fasticc::PointerInteractionOwner::PdfPageScrub);
        SendMessageW(hwnd_, WM_CAPTURECHANGED, 0, 0);
        check(!pdfPageScrubbing_ &&
              pointerInteractionOwner_ == fasticc::PointerInteractionOwner::None,
            L"PDF scrub capture loss cancels pointer owner");

        pdfPageScrubbing_ = true;
        pdfPageScrubInitialPage_ = 0u;
        pdfPageScrubTargetPage_ = 1u;
        BeginPointerInteraction(fasticc::PointerInteractionOwner::PdfPageScrub);
        SendMessageW(hwnd_, WM_KILLFOCUS, 0, 0);
        check(!pdfPageScrubbing_ &&
              pointerInteractionOwner_ == fasticc::PointerInteractionOwner::None,
            L"PDF scrub focus loss cancels pointer owner");

        normal(); normalThumbnailBrowserState_.Reset(true);
        pdfRuntime_.BeginDocumentOpen((root/L"test.pdf").wstring(), 0u);
        settings_ = fasticc::AppSettings{};
        key(hwnd_, VK_F11);
        check(controlledInputActions_ == std::vector<std::wstring>{L"Fullscreen"}, L"PDF declared window fullscreen executes");
        controlledInputActions_.clear();

        settings_.shortcutFullscreen = fasticc::MakeShortcutBinding('Q');
        key(hwnd_, VK_F11);
        check(controlledInputActions_.empty(), L"PDF rebound fullscreen retires old F11");
        key(hwnd_, 'Q');
        check(controlledInputActions_ == std::vector<std::wstring>{L"Fullscreen"}, L"PDF rebound fullscreen uses configured key");
        controlledInputActions_.clear();

        settings_ = fasticc::AppSettings{};
        settings_.shortcutFit = fasticc::MakeShortcutBinding('Q');
        pdfRuntime_.SetFit(false);
        pdfRuntime_.SetZoom(1.5f);
        key(hwnd_, '0');
        check(!pdfRuntime_.Fit() && pdfRuntime_.Zoom() == 1.5f, L"PDF rebound Fit retires old 0");
        key(hwnd_, 'Q');
        check(pdfRuntime_.Fit() && pdfRuntime_.Zoom() == 1.0f, L"PDF safe configured Fit uses PDF owner");
        // These direct owner calls have no synthetic key packet. Isolate their
        // no-modifier bindings from ambient keyboard state, as key() does above.
        BYTE directRouteSavedKeys[256]{};
        GetKeyboardState(directRouteSavedKeys);
        BYTE directRouteKeys[256]{};
        SetKeyboardState(directRouteKeys);
        settings_ = fasticc::AppSettings{};
        settings_.shortcutFit = fasticc::MakeShortcutBinding('Q');
        settings_.shortcutActual = fasticc::MakeShortcutBinding('W');
        controlledInputActions_.clear();
        HandleSplitKeyRoute('0', false);
        HandleSplitKeyRoute('1', false);
        check(controlledInputActions_.empty(), L"Split rebound Fit/Actual retire old 0/1");
        HandleSplitKeyRoute('Q', false);
        HandleSplitKeyRoute('W', false);
        check(controlledInputActions_ == std::vector<std::wstring>{L"Fit", L"Actual"},
            L"Split uses configured Fit/Actual bindings");
        // Delete is dispatched at the unified HandleKey boundary before the
        // generic file-delete policy. Keep the native dimension Edit owner in
        // front of the modal Split owner so its own Delete remains editable.
        normal();
        EnsureSplitControls();
        SetWorkspaceMode(WorkspaceMode::Split);
        splitPreparing_ = false;
        splitExporting_ = false;
        splitSourceImage_ = currentImage_;
        const auto editKeepsFocusAfterChange = [&](HWND edit, wchar_t digit) {
            SetWindowTextW(edit, L"");
            splitControlEditPending_ = false;
            SetFocus(edit);
            SendMessageW(edit, WM_CHAR, digit, 1);
            wchar_t text[4]{};
            GetWindowTextW(edit, text, static_cast<int>(std::size(text)));
            return GetFocus() == edit && std::wstring(text, 1u) == std::wstring(1u, digit) &&
                splitControlEditPending_;
        };
        const bool splitRowsKeepFocus = editKeepsFocusAfterChange(splitRowsEdit_, L'3');
        const bool splitColsKeepFocus = editKeepsFocusAfterChange(splitColsEdit_, L'4');
        check(splitRowsKeepFocus && splitColsKeepFocus,
            L"Split row and column Edits keep focus after EN_CHANGE");
        SetWindowTextW(splitRowsEdit_, L"");
        SetWindowTextW(splitColsEdit_, L"");
        splitControlEditPending_ = false;

        const bool priorInputAnimations = settings_.uiAnimations;
        bool splitToolbarControlsCaptured = false;
        const bool canExerciseToolbarSnapshot = renderTarget_ && startupControlsVisible_ &&
            ToolbarAutoHideEligible() && !toolbarSuppressedForLiveWindowResize_ &&
            !toolbarRevealBlockedUntilZoneExit_ &&
            toolbarContentTransitionPhase_ == ToolbarContentTransitionPhase::None;
        if (canExerciseToolbarSnapshot) {
            settings_.uiAnimations = true;
            SetToolbarAutoHideStateImmediate(true, false);
            SetToolbarAutoHideTarget(false, true);
            const auto captured = [&](HWND control) {
                return std::any_of(toolbarAnimationControls_.begin(), toolbarAnimationControls_.end(),
                    [control](const ToolbarAnimationControl& item) { return item.hwnd == control; });
            };
            splitToolbarControlsCaptured = captured(splitRowsEdit_) && captured(splitColsEdit_);
            // Exercise an interrupted hide and the native handoff on reveal.
            // The animated snapshot owns the controls until the final layout.
            SetToolbarAutoHideStateImmediate(false, false);
            SetToolbarAutoHideTarget(true, true);
            const bool snapshotOwnsHiddenControls = toolbarAutoHideAnimating_ && toolbarAnimationBitmap_ &&
                !toolbarNativeRevealed_ &&
                (GetWindowLongPtrW(splitRowsEdit_, GWL_STYLE) & WS_VISIBLE) == 0 &&
                (GetWindowLongPtrW(splitColsEdit_, GWL_STYLE) & WS_VISIBLE) == 0;
            bool reversedToNativeControls = false;
            if (toolbarAutoHideAnimating_) {
                toolbarAutoHideStartedAt_ = UiMotionNowMs() - toolbarAutoHideDurationMs_ / 2u;
                AdvanceToolbarAutoHideAnimation();
                SetToolbarAutoHideTarget(false, true);
                if (toolbarAutoHideAnimating_) {
                    toolbarAutoHideStartedAt_ = UiMotionNowMs() - toolbarAutoHideDurationMs_;
                    AdvanceToolbarAutoHideAnimation();
                    reversedToNativeControls = !toolbarAutoHideAnimating_ && !toolbarAnimationBitmap_ &&
                        (GetWindowLongPtrW(splitRowsEdit_, GWL_STYLE) & WS_VISIBLE) != 0 &&
                        (GetWindowLongPtrW(splitColsEdit_, GWL_STYLE) & WS_VISIBLE) != 0;
                }
            }
            check(snapshotOwnsHiddenControls && reversedToNativeControls,
                L"toolbar hide/reveal reversal hands controls from the snapshot back to native HWNDs");
            SetToolbarAutoHideStateImmediate(false, false);
            settings_.uiAnimations = priorInputAnimations;
        }
        check(!canExerciseToolbarSnapshot || splitToolbarControlsCaptured,
            L"Split EDIT controls are recaptured when a hidden toolbar is revealed");

        fasticc::SplitDetectionResult splitInputTestDetection{};
        splitInputTestDetection.kind = fasticc::SplitLayoutKind::WideImage;
        splitInputTestDetection.sourceWidth = currentImage_->width;
        splitInputTestDetection.sourceHeight = currentImage_->height;
        splitInputTestDetection.boundaries.push_back(fasticc::SplitBoundary{
            fasticc::SplitOrientation::Vertical, fasticc::SplitBoundaryType::DirectCut,
            static_cast<int>(currentImage_->width / 2u), static_cast<int>(currentImage_->width / 2u)});
        splitSession_.Reset(splitInputTestDetection);
        splitControlEditPending_ = false;
        LayoutToolbarButtons();
        UpdateToolbarState();
        SetFocus(hwnd_);
        // Hover deletion revalidates the pointer against the current geometry.
        // Seed it through the production hover path, not a stale index alone.
        const auto splitBoundaryPoint = SplitSourceToScreen(
            static_cast<float>(currentImage_->width / 2u),
            static_cast<float>(currentImage_->height / 2u));
        UpdateSplitHover(static_cast<int>(std::lround(splitBoundaryPoint.x)),
                         static_cast<int>(std::lround(splitBoundaryPoint.y)));
        check(SplitDeleteBoundaryTarget() == std::optional<std::size_t>(0u),
            L"Split Delete fixture has a current hovered boundary");
        HandleKey(VK_DELETE);
        check(splitSession_.Detection().boundaries.empty() && !splitHoverBoundary_,
            L"Split Delete reaches hovered-boundary action through HandleKey");

        splitInputTestDetection.boundaries.clear();
        splitInputTestDetection.boundaries.push_back(fasticc::SplitBoundary{
            fasticc::SplitOrientation::Vertical, fasticc::SplitBoundaryType::DirectCut,
            static_cast<int>(currentImage_->width / 2u), static_cast<int>(currentImage_->width / 2u)});
        splitSession_.Reset(splitInputTestDetection);
        splitHoverBoundary_ = 0u;
        SetFocus(splitRowsEdit_);
        HandleKey(VK_DELETE);
        check(splitSession_.Detection().boundaries.size() == 1u && !splitHoverBoundary_ &&
              GetFocus() == splitRowsEdit_,
            L"Split dimension Edit retains Delete for native text editing");
        const LRESULT childCursorHandled = SendMessageW(
            hwnd_, WM_SETCURSOR, reinterpret_cast<WPARAM>(splitRowsEdit_), MAKELPARAM(HTCLIENT, WM_MOUSEMOVE));
        check(childCursorHandled == FALSE,
            L"Split parent WM_SETCURSOR delegates child Edit cursor to native I-beam");
        SetFocus(hwnd_);
        CancelSplitMode();
        controlledInputActions_.clear();
        HandleChromaKeyRoute('0');
        HandleChromaKeyRoute('1');
        check(controlledInputActions_.empty(), L"Chroma rebound Fit/Actual retire old 0/1");
        HandleChromaKeyRoute('Q');
        HandleChromaKeyRoute('W');
        check(controlledInputActions_ == std::vector<std::wstring>{L"Fit", L"Actual"},
            L"Chroma uses configured Fit/Actual bindings");

        settings_ = fasticc::AppSettings{};
        settings_.shortcutFit = fasticc::MakeShortcutBinding('Q');
        settings_.shortcutActual = fasticc::MakeShortcutBinding('W');
        controlledInputActions_.clear();
        HandleColorSamplerKeyRoute('0');
        HandleColorSamplerKeyRoute('1');
        check(controlledInputActions_.empty(), L"ColorSampler rebound Fit/Actual retire old 0/1");
        HandleColorSamplerKeyRoute('Q');
        HandleColorSamplerKeyRoute('W');
        check(controlledInputActions_ == std::vector<std::wstring>{L"Fit", L"Actual"},
            L"ColorSampler uses configured Fit/Actual bindings");
        SetKeyboardState(directRouteSavedKeys);

        settings_ = fasticc::AppSettings{};
        normal();
        settings_.shortcutSave = fasticc::MakeShortcutBinding('Q');
        key(hwnd_, 'Q'); check(controlledInputActions_.empty(), L"configured Save cannot bypass wall whitelist");
        normalThumbnailBrowserState_.Reset(true); SetWorkspaceMode(WorkspaceMode::Sequence);
        key(hwnd_, 'Q'); key(hwnd_, 'H');
        check(controlledInputActions_.empty() && !fileDetailsToggleKeyDown_, L"modal workspace rejects configured Save and global H");
        normal();
        SetWindowTextW(thumbnailSearchEdit_, L"late draft");
        key(thumbnailSearchEdit_, VK_ESCAPE);
        check(thumbnailSearchDraftQuery_.empty() && !thumbnailSearchDebounceArmed_, L"final draft retired before actual timer interval");
        // PR66: exercise the real owner-draw BUTTON WndProc instead of only
        // checking WM_COMMAND source strings. A down/up pair under guidance
        // must be consumed before any Save/Confirm action is generated.
        normalThumbnailBrowserState_.Reset(true);
        SetWorkspaceMode(WorkspaceMode::Normal);
        settings_.uiAnimations = false;
        // Earlier mode cases may leave a content collapse in progress. The
        // synchronous input suite does not dispatch its animation timer, so
        // finish that real transition before asserting the settled geometry.
        const ULONGLONG geometryDeadline = GetTickCount64() + 500u;
        while (toolbarAutoHideAnimating_ && GetTickCount64() < geometryDeadline) {
            Sleep(10);
            AdvanceToolbarAutoHideAnimation();
        }
        check(toolbarContentTransitionPhase_ == ToolbarContentTransitionPhase::None,
            L"toolbar content transition settles before native geometry checks");
        SetToolbarAutoHideStateImmediate(false, false);
        const auto toolbarControlRect = [this](HWND control) {
            RECT rect{};
            GetWindowRect(control, &rect);
            MapWindowPoints(nullptr, hwnd_, reinterpret_cast<POINT*>(&rect), 2);
            return rect;
        };
        const auto checkBrowseToolbarGeometry = [&](bool withHelp) {
            settings_.showModeHelpButton = withHelp;
            LayoutToolbarButtons();
            const RECT help = toolbarControlRect(modeHelpButton_);
            const RECT settings = toolbarControlRect(settingsButton_);
            if (withHelp) {
                check(help.right + Ui(static_cast<int>(kButtonGap)) == settings.left &&
                    help.top == settings.top && help.bottom == settings.bottom &&
                    help.right - help.left == settings.right - settings.left,
                    L"help is the same-sized toolbar peer immediately left of Settings");
            }
            int left = INT_MAX, right = INT_MIN;
            for (HWND control : {modeHelpButton_, settingsButton_, sequenceButton_, advancedPreviewButton_,
                    thumbnailListButton_, saveButton_, buttons_[0], buttons_[1], buttons_[2], buttons_[3],
                    operationsButton_, autoOptimizeButton_}) {
                if (control == modeHelpButton_ && !withHelp) continue;
                const RECT rect = toolbarControlRect(control);
                left = std::min(left, static_cast<int>(rect.left));
                right = std::max(right, static_cast<int>(rect.right));
            }
            const auto panel = ToolbarPanelRect();
            check(std::fabs((left + right) - (panel.left + panel.right)) <= 1.1f &&
                left >= panel.left && right <= panel.right,
                withHelp ? L"visible browse row including help is centered within toolbar"
                         : L"browse row remains centered when help preference is disabled");
        };
        checkBrowseToolbarGeometry(true);
        checkBrowseToolbarGeometry(false);
        settings_.showModeHelpButton = true;
        LayoutToolbarButtons();
        modeGuidancePopupOpen_ = true;
        modeGuidancePopupAnimating_ = false;
        modeHelpConsumedMouseButton_ = nullptr;
        const bool nativeHelpReady = modeHelpButton_ && IsWindow(modeHelpButton_) &&
            (GetWindowLongPtrW(modeHelpButton_, GWL_STYLE) & WS_TABSTOP) != 0 &&
            GetDlgCtrlID(modeHelpButton_) == static_cast<int>(kButtonModeGuidanceHelp);
        check(nativeHelpReady, L"manual mode help has a real focusable Win32 BUTTON");
        if (saveButton_ && IsWindow(saveButton_)) {
            SendMessageW(saveButton_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 4));
            check(!modeGuidancePopupOpen_ &&
                modeHelpConsumedMouseButton_ == saveButton_ &&
                GetCapture() == saveButton_,
                L"native Save mouse-down closes help and captures its release");
            SendMessageW(saveButton_, WM_LBUTTONUP, 0, MAKELPARAM(4, 4));
            check(modeHelpConsumedMouseButton_ == nullptr && GetCapture() != saveButton_,
                L"native Save mouse-up is consumed and releases capture");
        }
        // The D2D popup is owned by the main window. Verify its mouse-up cannot
        // fall into PDF/edit or image navigation after mouse-down was consumed.
        modeGuidancePopupOpen_ = true;
        modeGuidancePopupAnimating_ = false;
        modeGuidanceTriggerRect_ = D2D1::RectF(-10, -10, -5, -5);
        modeGuidancePopupRect_ = D2D1::RectF(20, 20, 80, 80);
        SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 40));
        check(modeGuidanceConsumedMainMouseDown_ && modeGuidancePopupOpen_ &&
            GetCapture() == hwnd_,
            L"main-window popup click captures press without closing interior");
        SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(40, 40));
        check(!modeGuidanceConsumedMainMouseDown_ && GetCapture() != hwnd_,
            L"main-window popup click releases capture after consuming mouse-up");
        SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(40, 40));
        SendMessageW(hwnd_, WM_RBUTTONDOWN, MK_LBUTTON | MK_RBUTTON, MAKELPARAM(40, 40));
        SendMessageW(hwnd_, WM_RBUTTONUP, MK_LBUTTON, MAKELPARAM(100, 100));
        check(modeGuidanceConsumedMainMouseDown_ && !modeGuidanceConsumedRightMouseDown_ &&
            GetCapture() == hwnd_, L"popup retains capture until every consumed mouse button is released");
        SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(100, 100));
        check(!modeGuidanceConsumedMainMouseDown_ && GetCapture() != hwnd_,
            L"popup final mouse release retires shared capture");
        const auto guidanceDoubleClickRect = DestinationRect();
        const int guidanceDoubleClickX = static_cast<int>((guidanceDoubleClickRect.left + guidanceDoubleClickRect.right) * 0.5f);
        const int guidanceDoubleClickY = static_cast<int>((guidanceDoubleClickRect.top + guidanceDoubleClickRect.bottom) * 0.5f);
        modeGuidancePopupRect_ = D2D1::RectF(guidanceDoubleClickX - 20.0f, guidanceDoubleClickY - 20.0f,
            guidanceDoubleClickX + 20.0f, guidanceDoubleClickY + 20.0f);
        suppressViewportDoubleClickUntil_ = 0u;
        const bool guidanceFitBeforeDoubleClick = fitMode_;
        SendMessageW(hwnd_, WM_LBUTTONDBLCLK, MK_LBUTTON, MAKELPARAM(guidanceDoubleClickX, guidanceDoubleClickY));
        check(fitMode_ == guidanceFitBeforeDoubleClick && modeGuidancePopupOpen_,
            L"popup double-click does not toggle the underlying image view");
        SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(guidanceDoubleClickX, guidanceDoubleClickY));
        // Place the help over actual image pixels in Redact. A right press must
        // not start its lasso owner, including when the release leaves the help.
        SetWorkspaceMode(WorkspaceMode::Redact);
        const auto guidanceImageRect = DestinationRect();
        const int guidanceImageX = static_cast<int>((guidanceImageRect.left + guidanceImageRect.right) * 0.5f);
        const int guidanceImageY = static_cast<int>((guidanceImageRect.top + guidanceImageRect.bottom) * 0.5f);
        modeGuidancePopupOpen_ = true;
        modeGuidancePopupAnimating_ = false;
        modeGuidanceTriggerRect_ = D2D1::RectF(-10, -10, -5, -5);
        modeGuidancePopupRect_ = D2D1::RectF(guidanceImageX - 20.0f, guidanceImageY - 20.0f,
            guidanceImageX + 20.0f, guidanceImageY + 20.0f);
        settings_.rightMouseGestures = true;
        SendMessageW(hwnd_, WM_RBUTTONDOWN, MK_RBUTTON, MAKELPARAM(guidanceImageX, guidanceImageY));
        check(!redactRightLoopTracking_ &&
            pointerInteractionOwner_ != fasticc::PointerInteractionOwner::RedactRightLoop,
            L"popup right-click cannot begin a Redact lasso");
        SendMessageW(hwnd_, WM_RBUTTONUP, 0, MAKELPARAM(guidanceImageX + 40, guidanceImageY + 40));
        check(!redactRightLoopTracking_ && GetCapture() != hwnd_,
            L"popup right release outside retires capture without applying Redact");
        SetWorkspaceMode(WorkspaceMode::Normal);
        modeGuidancePopupRect_ = D2D1::RectF(20, 20, 80, 80);
        modeGuidanceTriggerRect_ = D2D1::RectF(5, 5, 15, 15);
        modeGuidancePopupOpen_ = false;
        modeGuidancePopupAnimating_ = false;
        key(modeHelpButton_, VK_RETURN);
        check(modeGuidancePopupOpen_, L"focused native help Enter opens the popup");
        SendMessageW(modeHelpButton_, WM_KEYDOWN, VK_RETURN, static_cast<LPARAM>(std::uintptr_t{1} << 30u));
        check(modeGuidancePopupOpen_, L"held Enter cannot repeatedly toggle mode help");
        key(modeHelpButton_, VK_SPACE);
        check(!modeGuidancePopupOpen_, L"focused native help Space closes the popup");
        modeGuidancePopupOpen_ = true;
        POINT guidanceContextPoint{40, 40};
        ClientToScreen(hwnd_, &guidanceContextPoint);
        SendMessageW(hwnd_, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd_),
            MAKELPARAM(guidanceContextPoint.x, guidanceContextPoint.y));
        check(!contextPopupWindow_ || !IsWindowVisible(contextPopupWindow_),
            L"popup right context menu never opens the underlying image menu");
        // Use the exact production text projection, then prove its key actions
        // match the existing Split/Chroma dispatch under the same settings.
        settings_ = fasticc::AppSettings{};
        settings_.uiAnimations = false;
        settings_.shortcutFit = fasticc::MakeShortcutBinding('Q');
        settings_.shortcutActual = fasticc::MakeShortcutBinding('W');
        for (const auto mode : {WorkspaceMode::Split, WorkspaceMode::Chroma}) {
            SetWorkspaceMode(mode);
            const auto helpText = BuildModeGuidanceText();
            check(helpText.find(L"Q 适应") != std::wstring::npos &&
                helpText.find(L"W 实际大小") != std::wstring::npos &&
                helpText.find(L"0 适应") == std::wstring::npos &&
                helpText.find(L"1 实际") == std::wstring::npos,
                L"Split/Chroma help projects the effective rebound viewport keys");
        }
        SetWorkspaceMode(WorkspaceMode::Crop);
        modeGuidancePopupOpen_ = false;
        modeGuidancePopupAnimating_ = true;
        key(hwnd_, VK_ESCAPE);
        check(IsCropMode(), L"Escape during help closing fade cannot cancel the crop workspace");
        SetWorkspaceMode(WorkspaceMode::Normal);
        modeGuidancePopupOpen_ = true;
        modeGuidancePopupAnimating_ = false;
        modeGuidancePopupRect_ = D2D1::RectF(20, 20, 80, 80);
        modeGuidanceScrollMaximum_ = UiF(100.0f);
        modeGuidanceScrollOffset_ = 0.0f;
        POINT guidanceWheelPoint{40, 40};
        ClientToScreen(hwnd_, &guidanceWheelPoint);
        const float guidanceZoomBeforeWheel = actualZoom_;
        SendMessageW(hwnd_, WM_MOUSEWHEEL, MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA)),
            MAKELPARAM(guidanceWheelPoint.x, guidanceWheelPoint.y));
        check(modeGuidanceScrollOffset_ > 0.0f && actualZoom_ == guidanceZoomBeforeWheel,
            L"overflowing mode help scrolls without changing the image zoom");
        // The fading interval must not allow a new press through to save/edit
        // or image-navigation owners, even though popupOpen is already false.
        modeGuidancePopupOpen_ = false;
        modeGuidancePopupAnimating_ = true;
        SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(120, 120));
        check(modeGuidanceConsumedMainMouseDown_ && GetCapture() == hwnd_,
            L"closing help animation still consumes and owns outside pointer press");
        SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(120, 120));
        check(!modeGuidanceConsumedMainMouseDown_ && GetCapture() != hwnd_,
            L"closing help animation consumes matching outside mouse release");
        modeGuidancePopupOpen_ = false;
        modeGuidancePopupAnimating_ = false;
        modeGuidancePopupRect_ = D2D1::RectF();
        modeGuidanceTriggerRect_ = D2D1::RectF();
        // The editor shares WorkspaceMode::Normal with browse. Exercise the
        // actual wheel and direct-jump paths without the command-entry sink,
        // and verify they cannot detach its source or consume dirty state.
        {
            normal();
            normalThumbnailBrowserState_.Reset(true);
            const bool priorCapture = controlledInputCapture_;
            const auto priorPresentation = editorPresentation_;
            const int priorWheelBehavior = settings_.wheelBehavior;
            const bool priorMatchesSource = currentImageMatchesSource_;
            const bool priorFit = fitMode_;
            const float priorZoom = actualZoom_;
            const float priorZoomTarget = zoomTarget_;
            const float priorPanX = panX_;
            const float priorPanY = panY_;
            const auto sourceImage = currentImage_;
            const auto sourceIdentity = QueryFileIdentity(a, fasticc::FileIdentityQuerySite::Other);
            check(!editWorkspaceRuntime_.Active() && sourceIdentity.valid,
                L"editor navigation regression has an inactive owner and real source identity");
            controlledInputCapture_ = false;
            settings_.wheelBehavior = 1;
            for (const auto presentation : {EditorPresentation::FullEditor, EditorPresentation::QuickOverlay}) {
                const bool began = editWorkspaceRuntime_.BeginWorkspace(sourceImage, a, sourceIdentity);
                check(began, L"editor navigation regression begins the existing workspace owner");
                if (!began) continue;
                editorPresentation_ = presentation;
                LayoutToolbarButtons();
                for (const bool edited : {false, true}) {
                    if (edited) {
                        editWorkspaceRuntime_.Session().State().color.invert = true;
                        editWorkspaceRuntime_.Session().Checkpoint(L"navigation regression edit");
                    }
                    dirty_ = editWorkspaceRuntime_.Session().HasUnsavedChanges();
                    const bool beforeDirty = dirty_;
                    const auto beforeVersion = editWorkspaceRuntime_.Session().StateVersion();
                    const auto beforeNode = editWorkspaceRuntime_.Session().CurrentHistoryNodeId();
                    const auto beforeGeneration = imageLoad_.CurrentGeneration();
                    StopSmoothZoomTicker();
                    zoomAnimating_ = false;
                    zoomEaseInOut_ = false;
                    fitMode_ = false;
                    actualZoom_ = zoomTarget_ = 1.0f;
                    panX_ = panY_ = 0.0f;
                    const RECT canvas = ImageCanvasRect();
                    POINT point{(canvas.left + canvas.right) / 2, (canvas.top + canvas.bottom) / 2};
                    ClientToScreen(hwnd_, &point);
                    normalWheelRemainder_ = 0;
                    SendMessageW(hwnd_, WM_MOUSEWHEEL,
                        MAKEWPARAM(0, static_cast<WORD>(-WHEEL_DELTA)), MAKELPARAM(point.x, point.y));
                    check(zoomAnimating_ && std::fabs(zoomTarget_ - 1.0f) > 0.0001f,
                        L"editor wheel keeps zoom input even when browse wheel preference selects navigation");
                    FinishSmoothZoomImmediately();
                    check(!zoomAnimating_ && std::fabs(actualZoom_ - 1.0f) > 0.0001f,
                        L"editor wheel zoom completes through the existing viewport owner");
                    NavigateTo(1u);
                    OpenResolvedPath(b);
                    check(currentIndex_ == 0u && SamePath(CurrentSourcePath(), a) &&
                        SamePath(editWorkspaceRuntime_.SourcePath(), a) &&
                        editWorkspaceRuntime_.Active() && currentImage_ == sourceImage &&
                        imageLoad_.CurrentGeneration() == beforeGeneration && dirty_ == beforeDirty &&
                        editWorkspaceRuntime_.Session().StateVersion() == beforeVersion &&
                        editWorkspaceRuntime_.Session().CurrentHistoryNodeId() == beforeNode,
                        L"editor wheel, direct navigation and Open preserve source, Session, history and dirty state");
                }
                editWorkspaceRuntime_.Session().Reset();
                editWorkspaceRuntime_.ResetWorkspace();
                check(CurrentOperationGate().CanNavigate().allowed &&
                    CurrentOperationGate().CanReplaceSource().allowed,
                    L"workspace owner release restores ordinary browse and source admission");
            }
            controlledInputCapture_ = priorCapture;
            editorPresentation_ = priorPresentation;
            settings_.wheelBehavior = priorWheelBehavior;
            currentImageMatchesSource_ = priorMatchesSource;
            StopSmoothZoomTicker();
            zoomAnimating_ = false;
            zoomEaseInOut_ = false;
            fitMode_ = priorFit;
            actualZoom_ = priorZoom;
            zoomTarget_ = priorZoomTarget;
            panX_ = priorPanX;
            panY_ = priorPanY;
            normalWheelRemainder_ = 0;
            dirty_ = false;
            LayoutToolbarButtons();
        }
        // Exercise the actual Win32 right-button owner at both DIP scales.
        {
            normal();
            normalThumbnailBrowserState_.Reset(true);
            settings_.rightMouseGestures = true;
            const auto savedDpi = currentDpi_;
            for (const auto dpi : {96u, 144u}) {
                currentDpi_ = dpi;
                const auto image = DestinationRect();
                const POINT start{static_cast<LONG>((image.left + image.right) * 0.5f),
                    static_cast<LONG>((image.top + image.bottom) * 0.5f)};
                const auto send = [&](UINT message, int dx = 0, int dy = 0) {
                    SendMessageW(hwnd_, message, message == WM_RBUTTONUP ? 0 : MK_RBUTTON,
                        MAKELPARAM(start.x + dx, start.y + dy));
                };
                const auto contextMenu = [&](bool expected = true) {
                    if (!contextPopupWindow_ && (expected || suppressNextContextMenu_)) {
                        POINT screen = start;
                        ClientToScreen(hwnd_, &screen);
                        SendMessageW(hwnd_, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd_),
                            MAKELPARAM(screen.x, screen.y));
                    }
                    return contextPopupWindow_ != nullptr;
                };
                for (const POINT delta : {POINT{0, 0}, POINT{Ui(12), 0}, POINT{Ui(24), 0},
                        POINT{-Ui(20), 0}, POINT{0, Ui(20)}, POINT{-Ui(16), -Ui(18)}}) {
                    send(WM_RBUTTONDOWN);
                    send(WM_MOUSEMOVE, delta.x, delta.y);
                    check(temporaryGroupRightTracking_ && !edgeCompareGestureTracking_ &&
                        temporaryGroupGestureCandidate_ == RightMouseGestureCandidate::ContextMenu,
                        L"short right-button movement preserves ordinary click and never previews Compare");
                    send(WM_RBUTTONUP, delta.x, delta.y);
                    check(!temporaryGroupRightTracking_ && contextMenu() && !contextPopupGestureLoopMode_,
                        L"short right-button release opens the normal context menu");
                    CloseContextPopup();
                }
                const int preview = Ui(24) + 1;
                send(WM_RBUTTONDOWN);
                send(WM_MOUSEMOVE, preview);
                check(edgeCompareGestureTracking_ && !RightCompareGestureCommitReady(start.x + preview, start.y),
                    L"rightward Compare preview starts just beyond click slop, below commit distance");
                send(WM_RBUTTONUP, preview);
                check(!edgeCompareGestureTracking_ && workspaceMode_ == WorkspaceMode::Normal &&
                    !contextMenu(false), L"subthreshold Compare release cancels without opening the context menu");
                send(WM_RBUTTONDOWN);
                send(WM_MOUSEMOVE, -preview);
                send(WM_MOUSEMOVE);
                send(WM_RBUTTONUP);
                check(!contextMenu(false), L"committed drag intent survives moving back into click slop");
                for (const bool cancelWithEscape : {true, false}) {
                    send(WM_RBUTTONDOWN);
                    send(WM_MOUSEMOVE, preview);
                    if (cancelWithEscape) key(hwnd_, VK_ESCAPE);
                    else ReleaseCapture();
                    check(!temporaryGroupRightTracking_ && !edgeCompareGestureTracking_ &&
                        GetCapture() != hwnd_, L"Escape and capture loss retire right-gesture owner and preview");
                    SendMessageW(hwnd_, WM_CONTEXTMENU, reinterpret_cast<WPARAM>(hwnd_), MAKELPARAM(-1, -1));
                    check(contextPopupWindow_ != nullptr, L"keyboard context menu remains available after gesture cancellation");
                    CloseContextPopup();
                    send(WM_RBUTTONUP, preview);
                    check(!contextMenu(false), L"cancelled gesture mouse release cannot reopen the menu");
                    send(WM_RBUTTONDOWN);
                    send(WM_RBUTTONUP);
                    check(contextMenu(), L"next ordinary right-click still opens a menu");
                    CloseContextPopup();
                }
                send(WM_RBUTTONDOWN);
                send(WM_MOUSEMOVE, 0, -Ui(58));
                check(temporaryGroupGestureCandidate_ == RightMouseGestureCandidate::AddTemporaryGroup,
                    L"the existing upward swipe still recognizes the selection basket");
                key(hwnd_, VK_ESCAPE);
                send(WM_RBUTTONUP, 0, -Ui(58));
                check(!contextMenu(false), L"cancelled selection-basket swipe has no menu fallback");

                const int loop = Ui(44);
                send(WM_RBUTTONDOWN);
                send(WM_MOUSEMOVE, loop);
                send(WM_MOUSEMOVE, loop, loop);
                send(WM_MOUSEMOVE, 0, loop);
                send(WM_RBUTTONUP);
                check(contextPopupWindow_ && contextPopupGestureLoopMode_ &&
                    rightLoopSelectionVeilActive_ && workspaceMode_ == WorkspaceMode::Normal,
                    L"closed loop wins over its initial rightward Compare preview");
                const bool animationsBeforeDismissal = settings_.uiAnimations;
                settings_.uiAnimations = false;
                CloseContextPopup();
                check(!rightLoopSelectionVeilActive_ && !rightLoopSelectionVeilFading_,
                    L"closing a region popup clears its veil when animations are disabled");
                settings_.uiAnimations = animationsBeforeDismissal;

                const RECT viewport = ImageViewportRect();
                const int commit = std::max(Ui(77), static_cast<int>(
                    std::lround((viewport.right - viewport.left) * 0.32)));
                send(WM_RBUTTONDOWN);
                send(WM_MOUSEMOVE, commit);
                check(RightCompareGestureCommitReady(start.x + commit, start.y) &&
                    workspaceMode_ == WorkspaceMode::Normal, L"Compare threshold arms a release-only commit");
                send(WM_RBUTTONUP, commit);
                check(workspaceMode_ == WorkspaceMode::Compare && !contextMenu(false),
                    L"threshold release enters Compare with no second action");
                ExitCompareWorkspace();
            }
            currentDpi_ = savedDpi;
        }
        {
            normal();
            normalThumbnailBrowserState_.Reset(true);
            settings_ = fasticc::AppSettings{};
            settings_.uiAnimations = false;
            key(hwnd_, VK_LEFT);
            key(hwnd_, VK_RIGHT);
            check(controlledInputActions_ == std::vector<std::wstring>{L"Navigate", L"Navigate"},
                L"default Left/Right arrows navigate previous/next");
            controlledInputActions_.clear();
            key(hwnd_, VK_UP);
            key(hwnd_, VK_DOWN);
            check(controlledInputActions_ == std::vector<std::wstring>{L"RotateLeft", L"RotateRight"},
                L"default Up/Down arrows rotate counterclockwise and clockwise instead of navigating");
            controlledInputActions_.clear();
            settings_.shortcutRotateLeft = 0u;
            settings_.shortcutRotateRight = 0u;
            key(hwnd_, VK_UP);
            key(hwnd_, VK_DOWN);
            check(controlledInputActions_.empty(),
                L"clearing Up/Down rotation bindings leaves Up/Down non-navigating");
            settings_.shortcutRotateLeft = fasticc::MakeShortcutBinding('Q');
            key(hwnd_, 'Q');
            check(controlledInputActions_ == std::vector<std::wstring>{L"RotateLeft"},
                L"custom single-key rotation works without a modifier");
            controlledInputActions_.clear();
            settings_ = fasticc::AppSettings{};
            settings_.uiAnimations = false;
            settings_.shortcutRotateRight = fasticc::MakeShortcutBinding('U', fasticc::kShortcutModifierAlt);
            key(hwnd_, 'U', false, false, true);
            key(hwnd_, 'U', false, false, true, true);
            check(controlledInputActions_ == std::vector<std::wstring>{L"RotateRight"},
                L"an Alt rotation binding admits one action and rejects native autorepeat");
            controlledInputActions_.clear();
            key(thumbnailSearchEdit_, 'U', false, false, true);
            check(controlledInputActions_.empty(), L"rotation never crosses native text focus");
            SetFocus(hwnd_);
            settings_.shortcutZoomIn = fasticc::MakeShortcutBinding('Q');
            key(hwnd_, VK_ADD);
            key(hwnd_, 'Q');
            key(hwnd_, 'Q', false, false, false, true);
            check(controlledInputActions_ == std::vector<std::wstring>{L"Zoom", L"Zoom"},
                L"rebound continuous zoom retires the old key and accepts autorepeat");
            controlledInputActions_.clear();
            const RECT canvas = ImageViewportRect();
            const LPARAM position = MAKELPARAM((canvas.left + canvas.right) / 2, (canvas.top + canvas.bottom) / 2);
            for (const WORD button : {WORD{XBUTTON1}, WORD{XBUTTON2}}) {
                SendMessageW(hwnd_, WM_XBUTTONDOWN, MAKEWPARAM(0, button), position);
                check(controlledInputActions_.empty(), L"side button press does not navigate");
                SendMessageW(hwnd_, WM_XBUTTONUP, MAKEWPARAM(0, button), position);
                SendMessageW(hwnd_, WM_XBUTTONUP, MAKEWPARAM(0, button), position);
                check(controlledInputActions_ == std::vector<std::wstring>{L"Navigate"},
                    L"matching side button release navigates exactly once");
                controlledInputActions_.clear();
            }
            SendMessageW(hwnd_, WM_XBUTTONDOWN, MAKEWPARAM(0, XBUTTON1), position);
            ReleaseCapture();
            SendMessageW(hwnd_, WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON1), position);
            check(controlledInputActions_.empty(), L"side button capture loss retires pending navigation");
            SetWorkspaceMode(WorkspaceMode::Compare);
            key(hwnd_, 'U', false, false, true);
            key(hwnd_, VK_UP);
            key(hwnd_, VK_DOWN);
            SendMessageW(hwnd_, WM_XBUTTONDOWN, MAKEWPARAM(0, XBUTTON2), position);
            SendMessageW(hwnd_, WM_XBUTTONUP, MAKEWPARAM(0, XBUTTON2), position);
            check(controlledInputActions_.empty(), L"Compare consumes rotation, Up/Down, and side buttons without browse actions");
            SetWorkspaceMode(WorkspaceMode::Normal);
            if (!files_.empty() && currentIndex_ < files_.size()) {
                const std::wstring savedPath = files_[currentIndex_];
                files_[currentIndex_] = L"C:\\synthetic\\preview_roll_check.glb";
                controlledInputActions_.clear();
                key(hwnd_, 'R');
                check(controlledInputActions_.empty(),
                    L"tapping plain R in 3D viewport does not reset or rotate without mouse movement");
                controlledInputActions_.clear();
                BYTE savedRollKeys[256]{}; GetKeyboardState(savedRollKeys);
                BYTE rollKeys[256]{}; rollKeys['R'] = 0x80; SetKeyboardState(rollKeys);
                SetFocus(hwnd_);
                SendMessageW(hwnd_, WM_KEYDOWN, 'R', 0);
                SendMessageW(hwnd_, WM_KEYDOWN, 'R', static_cast<LPARAM>(std::uintptr_t{1} << 30u));
                const int cx = (canvas.left + canvas.right) / 2;
                const int cy = (canvas.top + canvas.bottom) / 2;
                SendMessageW(hwnd_, WM_MOUSEMOVE, 0, MAKELPARAM(cx + 80, cy));
                SendMessageW(hwnd_, WM_MOUSEMOVE, 0, MAKELPARAM(cx + 80, cy + 20));
                SendMessageW(hwnd_, WM_MOUSEMOVE, 0, MAKELPARAM(cx + 80, cy + 40));
                SendMessageW(hwnd_, WM_KEYUP, 'R', 0);
                SetKeyboardState(savedRollKeys);
                check(controlledInputActions_ == std::vector<std::wstring>{L"ModelViewRoll", L"ModelViewRoll"},
                    L"holding R and moving mouse in 3D viewport rolls incrementally without resetting on release");
                controlledInputActions_.clear();
                key(hwnd_, 'R', false, false, true);
                check(controlledInputActions_ == std::vector<std::wstring>{L"ModelViewResetRoll"},
                    L"Alt+R in 3D viewport resets only rotation angle");
                controlledInputActions_.clear();
                files_[currentIndex_] = savedPath;
            }
            {
                const bool savedDirty = dirty_;
                const auto savedDefault = sessionUnsavedEditsDefault_;
                const bool savedAutoSave = settings_.autoSaveEdits;
                settings_.autoSaveEdits = false;
                dirty_ = true;
                sessionUnsavedEditsDefault_ = SessionUnsavedEditsDefault::Ask;
                int promptCalls = 0;
                int nextChoice = IDNO;
                BOOL nextRemember = FALSE;
                controlledUnsavedEditsPrompt_ = [&](int& outChoice, BOOL& outRemember) -> HRESULT {
                    ++promptCalls;
                    outChoice = nextChoice;
                    outRemember = nextRemember;
                    return S_OK;
                };
                check(ConfirmSaveOrDiscardEdits() && promptCalls == 1 &&
                    sessionUnsavedEditsDefault_ == SessionUnsavedEditsDefault::Ask,
                    L"unchecked Discard does not remember session default");
                nextChoice = IDCANCEL;
                nextRemember = TRUE;
                check(!ConfirmSaveOrDiscardEdits() && promptCalls == 2 &&
                    sessionUnsavedEditsDefault_ == SessionUnsavedEditsDefault::Ask,
                    L"checked Cancel never remembers a session default");
                nextChoice = IDNO;
                nextRemember = TRUE;
                check(ConfirmSaveOrDiscardEdits() && promptCalls == 3 &&
                    sessionUnsavedEditsDefault_ == SessionUnsavedEditsDefault::Discard,
                    L"checked Discard remembers session Discard default");
                check(ConfirmSaveOrDiscardEdits() && promptCalls == 3,
                    L"remembered Discard skips subsequent unsaved prompts in the same process");
                sessionUnsavedEditsDefault_ = SessionUnsavedEditsDefault::Ask;
                controlledInputActions_.clear();
                nextChoice = IDYES;
                nextRemember = TRUE;
                check(ConfirmSaveOrDiscardEdits() && promptCalls == 4 &&
                    sessionUnsavedEditsDefault_ == SessionUnsavedEditsDefault::Save &&
                    controlledInputActions_ == std::vector<std::wstring>{L"Save"},
                    L"checked Save remembers session Save default");
                controlledInputActions_.clear();
                check(ConfirmSaveOrDiscardEdits() && promptCalls == 4 &&
                    controlledInputActions_ == std::vector<std::wstring>{L"Save"},
                    L"remembered Save skips subsequent unsaved prompts and auto-saves");
                controlledInputActions_.clear();
                controlledUnsavedEditsPrompt_ = {};
                sessionUnsavedEditsDefault_ = savedDefault;
                dirty_ = savedDirty;
                settings_.autoSaveEdits = savedAutoSave;
            }
        }
        {
            normal();
            normalThumbnailBrowserState_.Reset(true);
            auto savedFiles = files_;
            auto savedAssets = photoAssets_;
            const std::size_t savedIndex = currentIndex_;
            const auto savedPolicy = folderBrowse_.CompleteFolderProjectionPolicy();
            const auto savedEnumState = folderBrowse_.CurrentEnumerationState();
            const bool savedGroupBrowse = settings_.rawJpegGroupBrowse;
            const bool savedCapture = controlledInputCapture_;
            const auto savedFingerprintA = folderBrowse_.FindFolderFingerprint(LogicalCacheKey(a));

            settings_.rawJpegGroupBrowse = true;
            controlledInputCapture_ = false;
            const auto scanGen = folderBrowse_.NextScanGeneration();
            const auto scanTicket = folderBrowse_.BeginScanAuthority(a);
            folderBrowse_.SetPendingFolderPath(a);
            folderBrowse_.SetFolderScanPending(true);
            folderBrowse_.ClearRawJpegGroupProjection();
            folderBrowse_.SetCompleteFolderProjection(fasticc::PathCasePolicy::Unknown);
            folderBrowse_.InvalidateFolderIdentity(LogicalCacheKey(a));
            files_.assign(1, a);
            photoAssets_.clear();
            currentIndex_ = 0u;
            RebuildNavigationIndex();

            Navigate(1);
            check(currentIndex_ == 0u && HasPendingNavigationSteps(),
                L"single-item startup list defers navigation until enumeration arrives");

            auto navResult = std::make_unique<FolderNavigationAsyncResult>();
            navResult->generation = scanGen;
            navResult->ticket = scanTicket;
            navResult->snapshot.requestedPath = a;
            navResult->snapshot.pathCasePolicy = fasticc::PathCasePolicy::Insensitive;
            navResult->snapshot.scanSucceeded = true;
            navResult->snapshot.directoryEnumerationComplete = true;
            navResult->snapshot.truncated = false;
            navResult->snapshot.files = {a, b, c};
            for (int i = 0; i < 520; ++i) {
                navResult->snapshot.files.push_back(
                    (root / (L"synthetic_large_" + std::to_wstring(i) + L".jpg")).wstring());
            }
            navResult->snapshot.currentIndex = 0u;

            fasticc::ExplorerOrderWork stalledOrder{};
            stalledOrder.generation = scanGen;
            stalledOrder.ticket = scanTicket;
            stalledOrder.serial = explorerOrderWorkSerial_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
            stalledOrder.request.directory = root.wstring();
            stalledOrder.request.currentPath = a;
            stalledOrder.request.sourceWindowHandle = reinterpret_cast<std::uintptr_t>(hwnd_);
            folderBrowse_.SetOrderContext(stalledOrder);
            explorerOrderPending_ = true;
            explorerOrderPendingGeneration_ = scanGen;
            explorerOrderPendingSerial_ = stalledOrder.serial;

            HandleFolderNavigationReady(navResult.release());
            check(files_.size() == 523u && folderBrowse_.FolderScanPending(),
                L"large enumeration populates files while full scan remains pending");
            check(folderBrowse_.RawJpegGroupProjectionUsable() &&
                folderBrowse_.CompleteFolderProjectionPolicy() == fasticc::PathCasePolicy::Unknown,
                L"large enumeration builds browse-only group projection without unlocking complete identity policy");
            check(PhotoAssetPaths(a).empty() &&
                PhotoAssetPaths((root / L"synthetic_large_0.jpg").wstring()).empty(),
                L"unverified enumeration members cannot authorize deletion");
            check(explorerOrderGraceTimerArmed_ && currentIndex_ == 0u,
                L"Explorer grace timer stays armed when Explorer order is still pending");

            HandleExplorerOrderNavigationGraceTimeout();
            check(!explorerOrderPending_ && !explorerOrderGraceTimerArmed_ &&
                currentIndex_ == 1u && SamePath(CurrentSourcePath(), b) && !HasPendingNavigationSteps(),
                L"Explorer grace timeout falls back to local navigation immediately while full scan is still pending");

            auto lateOrder = std::make_unique<ExplorerOrderAsyncResult>();
            lateOrder->work = stalledOrder;
            lateOrder->window.directory = root.wstring();
            lateOrder->window.currentPath = a;
            lateOrder->window.sourceWindowHandle = reinterpret_cast<std::uintptr_t>(hwnd_);
            lateOrder->window.totalItemCount = 3u;
            lateOrder->window.windowStartIndex = 0u;
            lateOrder->window.windowEndIndex = 3u;
            lateOrder->window.currentExplorerIndex = 0u;
            lateOrder->window.currentWindowOffset = 0u;
            lateOrder->window.reason = fasticc::ExplorerOrderWindowReason::OrderWindowHit;
            lateOrder->window.authoritative = true;
            HandleExplorerOrderReady(std::move(lateOrder));
            check(currentIndex_ == 1u && SamePath(CurrentSourcePath(), b),
                L"late retired Explorer order reply cannot revert accepted local navigation");

            Navigate(1);
            check(currentIndex_ == 2u && SamePath(CurrentSourcePath(), c) && !HasPendingNavigationSteps(),
                L"subsequent single-step Navigate works immediately during pending full scan");

            folderBrowse_.SetFolderScanPending(false);
            folderBrowse_.CancelScanAuthority();
            folderBrowse_.ClearRawJpegGroupProjection();
            folderBrowse_.OrderWindow() = {};
            folderBrowse_.SetOrderContext({});
            files_ = std::move(savedFiles);
            photoAssets_ = std::move(savedAssets);
            currentIndex_ = std::min(savedIndex, files_.empty() ? 0u : files_.size() - 1u);
            RebuildNavigationIndex();
            folderBrowse_.SetCompleteFolderProjection(savedPolicy);
            folderBrowse_.CommitEnumerationState(folderBrowse_.CurrentScanGeneration(), savedEnumState);
            if (savedFingerprintA) folderBrowse_.UpsertFolderFingerprint(LogicalCacheKey(a), *savedFingerprintA);
            settings_.rawJpegGroupBrowse = savedGroupBrowse;
            controlledInputCapture_ = savedCapture;

            if (!files_.empty()) LoadCurrent();
        }
        {
            normal();
            normalThumbnailBrowserState_.Reset(true);
            auto savedFiles = files_;
            auto savedAssets = photoAssets_;
            const std::size_t savedIndex = currentIndex_;
            const auto savedPolicy = folderBrowse_.CompleteFolderProjectionPolicy();
            const auto savedEnumState = folderBrowse_.CurrentEnumerationState();
            const bool savedGroupBrowse = settings_.rawJpegGroupBrowse;
            const bool savedCapture = controlledInputCapture_;

            settings_.rawJpegGroupBrowse = true;
            controlledInputCapture_ = false;

            const std::wstring p1_jpg = (root / L"p1.jpg").wstring();
            const std::wstring p1_arw = (root / L"p1.arw").wstring();
            const std::wstring p2_jpg = (root / L"p2.jpg").wstring();
            const std::wstring p2_arw = (root / L"p2.arw").wstring();
            const std::wstring p3_jpg = (root / L"p3.jpg").wstring();


            const auto scanGen = folderBrowse_.NextScanGeneration();
            const auto scanTicket = folderBrowse_.BeginScanAuthority(p1_jpg);
            folderBrowse_.SetPendingFolderPath(p1_jpg);
            folderBrowse_.SetFolderScanPending(true);
            folderBrowse_.ClearRawJpegGroupProjection();
            folderBrowse_.SetCompleteFolderProjection(fasticc::PathCasePolicy::Unknown);
            files_.assign(1, p1_jpg);
            photoAssets_.clear();
            currentIndex_ = 0u;
            RebuildNavigationIndex();

            // Queue a navigation step before any results arrive
            Navigate(1);
            check(currentIndex_ == 0u && HasPendingNavigationSteps(),
                L"initial navigation step is queued while scan and order are pending");

            // 1. Explorer order returns FIRST
            fasticc::ExplorerOrderWork orderWork{};
            orderWork.generation = scanGen;
            orderWork.ticket = scanTicket;
            orderWork.serial = explorerOrderWorkSerial_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
            orderWork.request.directory = root.wstring();
            orderWork.request.currentPath = p1_jpg;
            orderWork.request.sourceWindowHandle = reinterpret_cast<std::uintptr_t>(hwnd_);
            folderBrowse_.SetOrderContext(orderWork);
            explorerOrderPending_ = true;
            explorerOrderPendingGeneration_ = scanGen;
            explorerOrderPendingSerial_ = orderWork.serial;

            auto explorerResult = std::make_unique<ExplorerOrderAsyncResult>();
            explorerResult->work = orderWork;
            explorerResult->window.directory = root.wstring();
            explorerResult->window.currentPath = p1_jpg;
            explorerResult->window.sourceWindowHandle = reinterpret_cast<std::uintptr_t>(hwnd_);
            explorerResult->window.reason = fasticc::ExplorerOrderWindowReason::OrderWindowHit;
            explorerResult->window.authoritative = true;

            // Explorer order window containing pairs
            std::vector<std::wstring> orderFiles = {p1_jpg, p1_arw, p2_jpg, p2_arw, p3_jpg};
            for (const auto& path : orderFiles) {
                std::ofstream(path) << "sample";
            }
            explorerResult->window.totalItemCount = orderFiles.size();
            explorerResult->window.windowStartIndex = 0u;
            explorerResult->window.windowEndIndex = orderFiles.size();
            explorerResult->window.currentExplorerIndex = 0u;
            explorerResult->window.currentWindowOffset = 0u;

            for (std::size_t i = 0; i < orderFiles.size(); ++i) {
                fasticc::ExplorerOrderWindowItem item{};
                item.displayPath = orderFiles[i];
                item.logicalPathKey = LogicalCacheKey(orderFiles[i]);
                item.explorerIndex = i;
                item.regularFile = true;
                explorerResult->window.items.push_back(item);

                FileIdentityRecord ident = QueryFileIdentity(orderFiles[i]);
                ident.logicalPathKey = item.logicalPathKey;
                explorerResult->identities.push_back(ident);
            }

            HandleExplorerOrderReady(std::move(explorerResult));
            check(files_.size() == 5u, L"Explorer order appends window items to navigation files");
            check(!folderBrowse_.RawJpegGroupProjectionUsable(),
                L"Explorer order clears group projection until complete enumeration or full scan arrives");
            check(currentIndex_ == 0u && HasPendingNavigationSteps(),
                L"Explorer order ready preserves pending navigation intent waiting for group projection");

            // Problem 2 test: Explorer wrote identities, but full scan is pending -> PhotoAssetPaths must refuse deletion
            check(PhotoAssetPaths(p1_jpg).empty(),
                L"Explorer written identity cannot authorize deletion while full scan is pending");

            // 2. Folder navigation ready arrives AFTER Explorer order
            auto navResult = std::make_unique<FolderNavigationAsyncResult>();
            navResult->generation = scanGen;
            navResult->ticket = scanTicket;
            navResult->snapshot.requestedPath = p1_jpg;
            navResult->snapshot.pathCasePolicy = fasticc::PathCasePolicy::Insensitive;
            navResult->snapshot.scanSucceeded = true;
            navResult->snapshot.directoryEnumerationComplete = true;
            navResult->snapshot.truncated = false;
            // Directory enumeration contains all items plus more files to be a true large folder
            navResult->snapshot.files = orderFiles;
            for (int i = 0; i < 520; ++i) {
                navResult->snapshot.files.push_back((root / (L"extra_" + std::to_wstring(i) + L".jpg")).wstring());
            }

            HandleFolderNavigationReady(navResult.release());
            check(folderBrowse_.RawJpegGroupProjectionUsable(),
                L"navigation ready merges files and rebuilds usable group projection even after Explorer order returned first");
            check(currentIndex_ == 2u && SamePath(CurrentSourcePath(), p2_jpg) && !HasPendingNavigationSteps(),
                L"pending navigation intent executed with grouping, advancing past companion RAW to next group representative");

            // 3. Consecutive navigation cuts in Explorer order
            Navigate(1);
            check(currentIndex_ == 4u && SamePath(CurrentSourcePath(), p3_jpg),
                L"consecutive forward Navigate(1) in Explorer order skips p2.arw directly to p3.jpg");

            Navigate(-1);
            check(currentIndex_ == 2u && SamePath(CurrentSourcePath(), p2_jpg),
                L"consecutive reverse Navigate(-1) in Explorer order skips companion RAW back to p2.jpg");

            Navigate(-1);
            check(currentIndex_ == 0u && SamePath(CurrentSourcePath(), p1_jpg),
                L"consecutive reverse Navigate(-1) returns to initial p1.jpg group representative");

            // Problem 2 part 2: Full scan completes, authorizes deletion
            folderBrowse_.CommitEnumerationState(scanGen, fasticc::FolderEnumerationState::IdentityVerified);
            const auto fp = folderBrowse_.FindFolderFingerprint(LogicalCacheKey(p1_jpg));
            if (fp) {
                auto verifiedFp = *fp;
                verifiedFp.source = fasticc::FolderFingerprintSource::FullScan;
                folderBrowse_.UpsertFolderFingerprint(LogicalCacheKey(p1_jpg), verifiedFp);
            }
            check(!PhotoAssetPaths(p1_jpg).empty(),
                L"completed full scan with verified identity authorizes deletion in group mode");

            folderBrowse_.SetFolderScanPending(false);
            folderBrowse_.CancelScanAuthority();
            folderBrowse_.ClearRawJpegGroupProjection();
            folderBrowse_.OrderWindow() = {};
            folderBrowse_.SetOrderContext({});
            files_ = std::move(savedFiles);
            photoAssets_ = std::move(savedAssets);
            currentIndex_ = std::min(savedIndex, files_.empty() ? 0u : files_.size() - 1u);
            RebuildNavigationIndex();
            folderBrowse_.SetCompleteFolderProjection(savedPolicy);
            folderBrowse_.CommitEnumerationState(folderBrowse_.CurrentScanGeneration(), savedEnumState);
            settings_.rawJpegGroupBrowse = savedGroupBrowse;
            controlledInputCapture_ = savedCapture;

            if (!files_.empty()) LoadCurrent();
        }
        {
            normal();
            normalThumbnailBrowserState_.Reset(true);
            auto savedFiles = files_;
            auto savedAssets = photoAssets_;
            const std::size_t savedIndex = currentIndex_;
            const auto savedPolicy = folderBrowse_.CompleteFolderProjectionPolicy();
            const auto savedEnumState = folderBrowse_.CurrentEnumerationState();
            const bool savedGroupBrowse = settings_.rawJpegGroupBrowse;
            const bool savedCapture = controlledInputCapture_;

            settings_.rawJpegGroupBrowse = true;
            controlledInputCapture_ = false;

            const auto raceDir = root / L"pr93-order-race";
            std::error_code raceEc;
            std::filesystem::remove_all(raceDir, raceEc);
            std::filesystem::create_directories(raceDir, raceEc);

            const std::wstring f001Jpg = (raceDir / L"001.jpg").wstring();
            const std::wstring f001Arw = (raceDir / L"001.arw").wstring();
            const std::wstring f002Jpg = (raceDir / L"002.jpg").wstring();
            const std::wstring f002Arw = (raceDir / L"002.arw").wstring();
            const std::wstring f003Jpg = (raceDir / L"003.jpg").wstring();
            const std::wstring f003Arw = (raceDir / L"003.arw").wstring();
            const std::vector<std::wstring> raceFiles{
                f001Jpg, f001Arw, f002Jpg, f002Arw, f003Jpg, f003Arw
            };
            for (const auto& path : raceFiles) {
                std::ofstream(path, std::ios::binary | std::ios::trunc) << "sample";
            }

            // 1. P1: Explorer ready + grace timeout before RAW/JPG group projection is ready
            {
                const auto scanGen = folderBrowse_.NextScanGeneration();
                const auto scanTicket = folderBrowse_.BeginScanAuthority(f001Jpg);
                folderBrowse_.SetPendingFolderPath(f001Jpg);
                folderBrowse_.SetFolderScanPending(true);
                folderBrowse_.ClearRawJpegGroupProjection();
                folderBrowse_.SetCompleteFolderProjection(fasticc::PathCasePolicy::Unknown);
                files_.assign(1, f001Jpg);
                photoAssets_.clear();
                currentIndex_ = 0u;
                RebuildNavigationIndex();

                Navigate(1);
                check(currentIndex_ == 0u && HasPendingNavigationSteps(),
                    L"PR93 P1-1: first Navigate(+1) queues while scan is pending");

                fasticc::ExplorerOrderWork orderWork{};
                orderWork.generation = scanGen;
                orderWork.ticket = scanTicket;
                orderWork.serial = explorerOrderWorkSerial_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
                orderWork.request.directory = raceDir.wstring();
                orderWork.request.currentPath = f001Jpg;
                orderWork.request.sourceWindowHandle = reinterpret_cast<std::uintptr_t>(hwnd_);
                folderBrowse_.SetOrderContext(orderWork);
                explorerOrderPending_ = true;
                explorerOrderPendingGeneration_ = scanGen;
                explorerOrderPendingSerial_ = orderWork.serial;

                auto explorerResult = std::make_unique<ExplorerOrderAsyncResult>();
                explorerResult->work = orderWork;
                explorerResult->window.directory = raceDir.wstring();
                explorerResult->window.currentPath = f001Jpg;
                explorerResult->window.sourceWindowHandle = reinterpret_cast<std::uintptr_t>(hwnd_);
                explorerResult->window.totalItemCount = raceFiles.size();
                explorerResult->window.windowStartIndex = 0u;
                explorerResult->window.windowEndIndex = raceFiles.size();
                explorerResult->window.reason = fasticc::ExplorerOrderWindowReason::OrderWindowHit;
                explorerResult->window.authoritative = true;
                for (std::size_t i = 0u; i < raceFiles.size(); ++i) {
                    fasticc::ExplorerOrderWindowItem item{};
                    item.displayPath = raceFiles[i];
                    item.logicalPathKey = LogicalCacheKey(raceFiles[i]);
                    item.explorerIndex = i;
                    item.regularFile = true;
                    explorerResult->window.items.push_back(item);
                    FileIdentityRecord ident = QueryFileIdentity(raceFiles[i]);
                    ident.logicalPathKey = item.logicalPathKey;
                    explorerResult->identities.push_back(ident);
                }

                HandleExplorerOrderReady(std::move(explorerResult));
                check(folderBrowse_.OrderWindow().usable() && files_.size() == 6u &&
                    currentIndex_ == 0u && HasPendingNavigationSteps(),
                    L"PR93 P1-1: ExplorerOrderReady leaves image on 001.jpg while group projection is unready");

                // Second Navigate(+1) while OrderWindow().usable() is true and group projection is still unready
                Navigate(1);
                check(currentIndex_ == 0u && HasPendingNavigationSteps() &&
                    pendingNavigationIntent_.acceptedCount == 2u &&
                    pendingNavigationIntent_.stepDelta == 2,
                    L"PR93 P1-1: second Navigate(+1) with usable ExplorerOrderWindow still defers instead of stepping to 001.arw");

                // Grace timeout fires while group projection is still unready
                fasticc::ExplorerOrderWork extendWork = orderWork;
                extendWork.serial = explorerOrderWorkSerial_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
                folderBrowse_.SetOrderContext(extendWork);
                explorerOrderPending_ = true;
                explorerOrderPendingGeneration_ = scanGen;
                explorerOrderPendingSerial_ = extendWork.serial;
                HandleExplorerOrderNavigationGraceTimeout();
                check(currentIndex_ == 0u && HasPendingNavigationSteps() &&
                    pendingNavigationIntent_.acceptedCount == 2u &&
                    pendingNavigationIntent_.stepDelta == 2,
                    L"PR93 P1-1: ExplorerOrderNavigationGraceTimeout does not clear or replay unready grouped intent");

                auto navResult = std::make_unique<FolderNavigationAsyncResult>();
                navResult->generation = scanGen;
                navResult->ticket = scanTicket;
                navResult->snapshot.requestedPath = f001Jpg;
                navResult->snapshot.pathCasePolicy = fasticc::PathCasePolicy::Insensitive;
                navResult->snapshot.scanSucceeded = true;
                navResult->snapshot.directoryEnumerationComplete = true;
                navResult->snapshot.truncated = false;
                navResult->snapshot.files = raceFiles;
                for (int i = 0; i < 520; ++i) {
                    navResult->snapshot.files.push_back(
                        (raceDir / (L"extra_" + std::to_wstring(i) + L".jpg")).wstring());
                }
                HandleFolderNavigationReady(navResult.release());
                check(folderBrowse_.RawJpegGroupProjectionUsable() &&
                    !HasPendingNavigationSteps() &&
                    SamePath(CurrentSourcePath(), f003Jpg),
                    L"PR93 P1-1: FolderNavigationReady replays both steps cleanly onto 003.jpg");

                folderBrowse_.SetFolderScanPending(false);
                folderBrowse_.CancelScanAuthority();
            }

            // 3. P2: MergeConflict distinct from Truncated + scan failure termination
            {
                const auto scanGen = folderBrowse_.NextScanGeneration();
                const auto scanTicket = folderBrowse_.BeginScanAuthority(f001Jpg);
                folderBrowse_.SetPendingFolderPath(f001Jpg);
                folderBrowse_.SetFolderScanPending(true);
                folderBrowse_.ClearRawJpegGroupProjection();
                folderBrowse_.SetCompleteFolderProjection(fasticc::PathCasePolicy::Unknown);
                const std::wstring extraExplorerOnly = (raceDir / L"explorer_only_extra.jpg").wstring();
                files_ = {f001Jpg, extraExplorerOnly};
                currentIndex_ = 0u;
                RebuildNavigationIndex();

                Navigate(1);
                check(currentIndex_ == 0u && HasPendingNavigationSteps(),
                    L"PR93 P2-3: Navigate queues before MergeConflict enumeration arrives");

                auto navResult = std::make_unique<FolderNavigationAsyncResult>();
                navResult->generation = scanGen;
                navResult->ticket = scanTicket;
                navResult->snapshot.requestedPath = f001Jpg;
                navResult->snapshot.pathCasePolicy = fasticc::PathCasePolicy::Insensitive;
                navResult->snapshot.scanSucceeded = true;
                navResult->snapshot.directoryEnumerationComplete = true;
                navResult->snapshot.truncated = false;
                navResult->snapshot.files = raceFiles;
                HandleFolderNavigationReady(navResult.release());

                check(folderBrowse_.CurrentEnumerationState() == fasticc::FolderEnumerationState::MergeConflict &&
                    !folderBrowse_.NavigationEnumerationTruncated() &&
                    !folderBrowse_.RawJpegGroupProjectionUsable() &&
                    currentIndex_ == 0u && HasPendingNavigationSteps(),
                    L"PR93 P2-3: extra Explorer file commits MergeConflict (not Truncated) and keeps queued navigation");

                // Full scan completes with all files -> replays with grouping onto 002.jpg
                auto fullSnapshot = fasticc::ScanImageFolder(f001Jpg, false, fasticc::BrowseSortMode::FollowExplorer);
                auto scanResult = std::make_unique<FolderScanAsyncResult>();
                scanResult->generation = scanGen;
                scanResult->ticket = scanTicket;
                scanResult->snapshot = std::move(fullSnapshot);
                for (const auto& fp : scanResult->snapshot.fingerprints) {
                    if (!fp.logicalPathKey.empty()) scanResult->normalizedFingerprints[fp.logicalPathKey] = fp;
                }
                HandleFolderScanReady(scanResult.release());
                check(folderBrowse_.HasFullScanIdentityAuthority() &&
                    folderBrowse_.RawJpegGroupProjectionUsable() &&
                    !HasPendingNavigationSteps() &&
                    SamePath(CurrentSourcePath(), f002Jpg),
                    L"PR93 P2-3: full scan after MergeConflict replays grouped navigation onto 002.jpg");

                // Failed scan with browsable list (>1 file) replays and drains queue
                const auto failGen = folderBrowse_.NextScanGeneration();
                const auto failTicket = folderBrowse_.BeginScanAuthority(f001Jpg);
                folderBrowse_.SetPendingFolderPath(f001Jpg);
                folderBrowse_.SetFolderScanPending(true);
                folderBrowse_.ClearRawJpegGroupProjection();
                files_ = raceFiles;
                currentIndex_ = 0u;
                RebuildNavigationIndex();
                Navigate(1);
                check(HasPendingNavigationSteps() && currentIndex_ == 0u,
                    L"PR93 P2-3: pending navigation queued before failed full scan");
                auto failedScan = std::make_unique<FolderScanAsyncResult>();
                failedScan->generation = failGen;
                failedScan->ticket = failTicket;
                failedScan->snapshot.requestedPath = f001Jpg;
                failedScan->snapshot.scanSucceeded = false;
                HandleFolderScanReady(failedScan.release());
                check(!folderBrowse_.FolderScanPending() && !HasPendingNavigationSteps() && currentIndex_ != 0u,
                    L"PR93 P2-3: failed full scan with browsable list replays input instead of stalling");

                // Terminal/failed scan on non-browsable single-file list clears pending queue
                const auto emptyGen = folderBrowse_.NextScanGeneration();
                const auto emptyTicket = folderBrowse_.BeginScanAuthority(f001Jpg);
                folderBrowse_.SetPendingFolderPath(f001Jpg);
                folderBrowse_.SetFolderScanPending(true);
                files_.assign(1, f001Jpg);
                currentIndex_ = 0u;
                RebuildNavigationIndex();
                Navigate(1);
                check(HasPendingNavigationSteps(), L"PR93 P2-3: single-file pending navigation queued");
                HandleFolderScanTerminal(emptyGen, false);
                check(!folderBrowse_.FolderScanPending() && !HasPendingNavigationSteps(),
                    L"PR93 P2-3: HandleFolderScanTerminal clears unbrowsable pending navigation queue");
                (void)emptyTicket;
                folderBrowse_.CancelScanAuthority();
            }

            // 2 & 4. P1 FullScan provenance + P2 thumbnail generation preservation (Scenarios A-E + Thumbnails)
            {
                // Scenario A: Explorer returned identity, full scan never completed (not pending anymore) -> refuse delete
                const auto genA = folderBrowse_.NextScanGeneration();
                const auto ticketA = folderBrowse_.BeginScanAuthority(f001Jpg);
                folderBrowse_.SetPendingFolderPath(f001Jpg);
                folderBrowse_.SetFolderScanPending(true);
                files_.assign(1, f001Jpg);
                currentIndex_ = 0u;
                RebuildNavigationIndex();
                fasticc::ExplorerOrderWork workA{};
                workA.generation = genA;
                workA.ticket = ticketA;
                workA.serial = explorerOrderWorkSerial_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
                workA.request.directory = raceDir.wstring();
                workA.request.currentPath = f001Jpg;
                workA.request.sourceWindowHandle = reinterpret_cast<std::uintptr_t>(hwnd_);
                folderBrowse_.SetOrderContext(workA);
                explorerOrderPending_ = true;
                explorerOrderPendingGeneration_ = genA;
                explorerOrderPendingSerial_ = workA.serial;
                auto explorerA = std::make_unique<ExplorerOrderAsyncResult>();
                explorerA->work = workA;
                explorerA->window.directory = raceDir.wstring();
                explorerA->window.currentPath = f001Jpg;
                explorerA->window.sourceWindowHandle = reinterpret_cast<std::uintptr_t>(hwnd_);
                explorerA->window.totalItemCount = 1u;
                explorerA->window.windowStartIndex = 0u;
                explorerA->window.windowEndIndex = 1u;
                explorerA->window.reason = fasticc::ExplorerOrderWindowReason::OrderWindowHit;
                explorerA->window.authoritative = true;
                fasticc::ExplorerOrderWindowItem itemA{};
                itemA.displayPath = f001Jpg;
                itemA.logicalPathKey = LogicalCacheKey(f001Jpg);
                itemA.regularFile = true;
                explorerA->window.items.push_back(itemA);
                FileIdentityRecord identA = QueryFileIdentity(f001Jpg);
                identA.logicalPathKey = itemA.logicalPathKey;
                explorerA->identities.push_back(identA);
                HandleExplorerOrderReady(std::move(explorerA));
                folderBrowse_.SetFolderScanPending(false);
                check(PhotoAssetPaths(f001Jpg).empty(),
                    L"PR93 P1-2 Scenario A: Explorer identity alone cannot authorize delete even when scan is no longer pending");

                // Scenario B: Normal decode wrote identity (Unverified), full scan failed -> refuse delete
                const auto genB = folderBrowse_.NextScanGeneration();
                const auto ticketB = folderBrowse_.BeginScanAuthority(f001Jpg);
                folderBrowse_.SetPendingFolderPath(f001Jpg);
                folderBrowse_.SetFolderScanPending(true);
                auto dummyImage = std::make_shared<DecodedImage>();
                dummyImage->width = 1u;
                dummyImage->height = 1u;
                dummyImage->srgbPixels = {0, 0, 0, 255};
                const auto decodeIdent = QueryFileIdentity(f001Jpg);
                StoreCachedImage(f001Jpg, dummyImage, &decodeIdent);
                auto failedB = std::make_unique<FolderScanAsyncResult>();
                failedB->generation = genB;
                failedB->ticket = ticketB;
                failedB->snapshot.requestedPath = f001Jpg;
                failedB->snapshot.scanSucceeded = false;
                HandleFolderScanReady(failedB.release());
                check(!folderBrowse_.FolderScanPending() && PhotoAssetPaths(f001Jpg).empty(),
                    L"PR93 P1-2 Scenario B: normal decode identity with failed full scan refuses delete");

                // Scenario C: Full scan succeeds with real FullScan fingerprints -> authorize delete
                const auto genC = folderBrowse_.NextScanGeneration();
                const auto ticketC = folderBrowse_.BeginScanAuthority(f001Jpg);
                folderBrowse_.SetPendingFolderPath(f001Jpg);
                folderBrowse_.SetFolderScanPending(true);
                auto fullSnapC = fasticc::ScanImageFolder(f001Jpg, false, fasticc::BrowseSortMode::FollowExplorer);
                auto readyC = std::make_unique<FolderScanAsyncResult>();
                readyC->generation = genC;
                readyC->ticket = ticketC;
                readyC->snapshot = std::move(fullSnapC);
                for (const auto& fp : readyC->snapshot.fingerprints) {
                    if (!fp.logicalPathKey.empty()) readyC->normalizedFingerprints[fp.logicalPathKey] = fp;
                }
                HandleFolderScanReady(readyC.release());
                check(folderBrowse_.HasFullScanIdentityAuthority() &&
                    PhotoAssetPaths(f001Jpg).size() == 1u,
                    L"PR93 P1-2 Scenario C: full scan with FullScan provenance authorizes delete");

                // Scenario E: Normal decode / prefetch on same file preserves FullScan provenance
                const auto prefetchIdent = QueryFileIdentity(f001Jpg);
                fasticc::FolderFileFingerprint prefetchFp;
                prefetchFp.path = f001Jpg;
                prefetchFp.logicalPathKey = prefetchIdent.logicalPathKey;
                prefetchFp.identity = prefetchIdent;
                prefetchFp.fileSize = prefetchIdent.fileSize;
                folderBrowse_.UpsertFolderFingerprint(prefetchIdent.logicalPathKey, prefetchFp);
                const auto fpAfterPrefetch = folderBrowse_.FindFolderFingerprint(LogicalCacheKey(f001Jpg));
                check(fpAfterPrefetch &&
                    fpAfterPrefetch->source == fasticc::FolderFingerprintSource::FullScan &&
                    PhotoAssetPaths(f001Jpg).size() == 1u,
                    L"PR93 P1-2 Scenario E: ordinary prefetch/decode preserves FullScan provenance");

                // Item 4: Thumbnail directory scan, cancellation, and recursive search keep ordinary authority
                const auto savedThumbGen = thumbnailRecursiveSearchScanGeneration_;
                const bool savedThumbActive = normalThumbnailRecursiveSearchActive_;
                const bool savedThumbPending = normalThumbnailRecursiveSearchPending_;
                const auto thumbGen1 = folderBrowse_.NextThumbnailScanGeneration();
                check(thumbGen1 > genC && folderBrowse_.HasFullScanIdentityAuthority() &&
                    PhotoAssetPaths(f001Jpg).size() == 1u,
                    L"PR93 P2-4: thumbnail directory scan preserves ordinary delete identity authority");
                thumbnailRecursiveSearchScanGeneration_ = thumbGen1;
                normalThumbnailRecursiveSearchActive_ = true;
                normalThumbnailRecursiveSearchPending_ = true;
                StopThumbnailRecursiveSearch();
                check(folderBrowse_.HasFullScanIdentityAuthority() &&
                    PhotoAssetPaths(f001Jpg).size() == 1u,
                    L"PR93 P2-4: cancelling thumbnail recursive search preserves ordinary delete identity authority");
                const auto thumbGen2 = folderBrowse_.NextThumbnailScanGeneration();
                check(thumbGen2 > thumbGen1 && folderBrowse_.HasFullScanIdentityAuthority() &&
                    PhotoAssetPaths(f001Jpg).size() == 1u,
                    L"PR93 P2-4: starting recursive thumbnail search preserves ordinary delete identity authority");
                thumbnailRecursiveSearchScanGeneration_ = savedThumbGen;
                normalThumbnailRecursiveSearchActive_ = savedThumbActive;
                normalThumbnailRecursiveSearchPending_ = savedThumbPending;

                // Scenario D: File identity changes on disk after full scan -> authorization invalidated
                {
                    std::ofstream rewrite(f001Jpg, std::ios::binary | std::ios::trunc);
                    rewrite << "rewritten-different-size-content";
                }
                check(PhotoAssetPaths(f001Jpg).empty(),
                    L"PR93 P1-2 Scenario D: changed file identity on disk revokes default delete authorization");
                const auto changedIdent = QueryFileIdentity(f001Jpg);
                StoreCachedImage(f001Jpg, dummyImage, &changedIdent);
                check(PhotoAssetPaths(f001Jpg, nullptr, true).empty(),
                    L"PR93 P1-2 Scenario D: decode of changed file revokes FullScan source even for allowChangedVersions");

                // Switching ordinary directory via NextScanGeneration revokes authority
                folderBrowse_.NextScanGeneration();
                check(!folderBrowse_.HasFullScanIdentityAuthority() &&
                    PhotoAssetPaths(f001Jpg).empty(),
                    L"PR93 P2-4: switching ordinary folder via NextScanGeneration revokes delete authority");
                folderBrowse_.CancelScanAuthority();
            }

            folderBrowse_.SetFolderScanPending(false);
            folderBrowse_.CancelScanAuthority();
            folderBrowse_.ClearRawJpegGroupProjection();
            folderBrowse_.OrderWindow() = {};
            folderBrowse_.SetOrderContext({});
            folderBrowse_.NextScanGeneration();
            folderBrowse_.CommitEnumerationState(folderBrowse_.CurrentScanGeneration(), savedEnumState);
            files_ = std::move(savedFiles);
            photoAssets_ = std::move(savedAssets);
            currentIndex_ = std::min(savedIndex, files_.empty() ? 0u : files_.size() - 1u);
            RebuildNavigationIndex();
            folderBrowse_.SetCompleteFolderProjection(savedPolicy);
            folderBrowse_.CommitEnumerationState(folderBrowse_.CurrentScanGeneration(), savedEnumState);
            settings_.rawJpegGroupBrowse = savedGroupBrowse;
            controlledInputCapture_ = savedCapture;
            InvalidateCachedPaths(raceFiles);
            std::filesystem::remove_all(raceDir, raceEc);

            if (!files_.empty()) LoadCurrent();
        }
        // Explorer order boundary wrap & partial-window boundary preservation
        // (regression: crossing index 0 or end in Explorer order must wrap within
        // Explorer order instead of clearing OrderWindow() to local filename order).
        {
            normal();
            normalThumbnailBrowserState_.Reset(true);
            auto savedFiles = files_;
            auto savedAssets = photoAssets_;
            const std::size_t savedIndex = currentIndex_;
            const auto savedPolicy = folderBrowse_.CompleteFolderProjectionPolicy();
            const auto savedEnumState = folderBrowse_.CurrentEnumerationState();
            const bool savedGroupBrowse = settings_.rawJpegGroupBrowse;
            const bool savedPreferRaw = folderBrowse_.RawJpegPreferRaw();
            const bool savedCapture = controlledInputCapture_;

            controlledInputCapture_ = false;
            const auto orderDir = root / L"explorer-order-boundary";
            std::error_code orderEc;
            std::filesystem::remove_all(orderDir, orderEc);
            std::filesystem::create_directories(orderDir, orderEc);

            const auto makeOrderItem = [&](const std::wstring& path, std::size_t explorerIndex) {
                fasticc::ExplorerOrderWindowItem item{};
                item.displayPath = path;
                item.logicalPathKey = LogicalCacheKey(path);
                item.explorerIndex = explorerIndex;
                item.regularFile = true;
                return item;
            };
            const auto installOrder = [&](const std::vector<std::wstring>& orderedPaths,
                                          std::size_t totalItemCount,
                                          std::uint64_t scanGen,
                                          const fasticc::UiAsyncTicket& scanTicket,
                                          const std::wstring& anchorPath) {
                fasticc::ExplorerOrderWork orderWork{};
                orderWork.generation = scanGen;
                orderWork.ticket = scanTicket;
                orderWork.serial = explorerOrderWorkSerial_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
                orderWork.request.directory = orderDir.wstring();
                orderWork.request.currentPath = anchorPath;
                orderWork.request.sourceWindowHandle = reinterpret_cast<std::uintptr_t>(hwnd_);
                folderBrowse_.SetOrderContext(orderWork);
                explorerOrderPending_ = false;
                explorerOrderPendingGeneration_ = 0u;
                explorerOrderPendingSerial_ = 0u;

                auto& window = folderBrowse_.OrderWindow();
                window = {};
                window.directory = orderDir.wstring();
                window.currentPath = anchorPath;
                window.sourceWindowHandle = reinterpret_cast<std::uintptr_t>(hwnd_);
                window.totalItemCount = totalItemCount;
                window.windowStartIndex = 0u;
                window.windowEndIndex = orderedPaths.size();
                window.currentExplorerIndex = 0u;
                window.currentWindowOffset = 0u;
                window.reason = fasticc::ExplorerOrderWindowReason::OrderWindowHit;
                window.authoritative = true;
                for (std::size_t i = 0u; i < orderedPaths.size(); ++i) {
                    window.items.push_back(makeOrderItem(orderedPaths[i], i));
                }
            };

            const std::wstring aPng = (orderDir / L"a.png").wstring();
            const std::wstring bPng = (orderDir / L"b.png").wstring();
            const std::wstring cPng = (orderDir / L"c.png").wstring();
            const std::wstring dPng = (orderDir / L"d.png").wstring();
            const std::vector<std::wstring> localAlphaFiles{aPng, bPng, cPng, dPng};
            for (const auto& path : localAlphaFiles) {
                std::ofstream(path, std::ios::binary | std::ios::trunc) << "sample";
            }
            const std::vector<std::wstring> explorerOrderFiles{cPng, aPng, bPng, dPng};

            // 1. Complete Explorer order boundary wrap (rawJpegGroupBrowse = false)
            {
                settings_.rawJpegGroupBrowse = false;
                const auto scanGen = folderBrowse_.NextScanGeneration();
                const auto scanTicket = folderBrowse_.BeginScanAuthority(cPng);
                folderBrowse_.SetPendingFolderPath({});
                folderBrowse_.SetFolderScanPending(false);
                folderBrowse_.ClearRawJpegGroupProjection();
                folderBrowse_.SetCompleteFolderProjection(fasticc::PathCasePolicy::Insensitive);
                folderBrowse_.CommitEnumerationState(scanGen, fasticc::FolderEnumerationState::IdentityVerified);
                files_ = localAlphaFiles;
                photoAssets_.clear();
                currentIndex_ = 2u; // c.png (Explorer index 0)
                RebuildNavigationIndex();
                installOrder(explorerOrderFiles, explorerOrderFiles.size(), scanGen, scanTicket, cPng);

                Navigate(1);
                check(SamePath(CurrentSourcePath(), aPng) && folderBrowse_.OrderWindow().usable(),
                    L"Explorer order boundary: Navigate(+1) from Explorer #0 advances to Explorer #1 (a.png)");
                Navigate(-1);
                check(SamePath(CurrentSourcePath(), cPng) && folderBrowse_.OrderWindow().usable(),
                    L"Explorer order boundary: Navigate(-1) from Explorer #1 returns to Explorer #0 (c.png)");
                Navigate(-1);
                check(SamePath(CurrentSourcePath(), dPng) && folderBrowse_.OrderWindow().usable(),
                    L"Explorer order boundary: Navigate(-1) at Explorer #0 wraps to last Explorer item (d.png) without clearing OrderWindow");
                Navigate(1);
                check(SamePath(CurrentSourcePath(), cPng) && folderBrowse_.OrderWindow().usable(),
                    L"Explorer order boundary: Navigate(+1) at last Explorer item wraps to Explorer #0 (c.png) without clearing OrderWindow");
                Navigate(1);
                check(SamePath(CurrentSourcePath(), aPng) && folderBrowse_.OrderWindow().usable(),
                    L"Explorer order boundary: subsequent Navigate(+1) still follows Explorer order to a.png (not local d.png)");

                // Replay path (ProcessPendingNavigationIntent) wraps across Explorer boundary
                currentIndex_ = 2u; // c.png (Explorer #0)
                ClearPendingNavigationSteps();
                QueuePendingNavigationStep(-1);
                QueuePendingNavigationStep(-1);
                ProcessPendingNavigationIntent();
                check(SamePath(CurrentSourcePath(), bPng) && folderBrowse_.OrderWindow().usable(),
                    L"Explorer order boundary: ProcessPendingNavigationIntent(-2) from Explorer #0 wraps to b.png without clearing OrderWindow");
            }

            // 2. Complete Explorer order boundary wrap with RAW/JPEG group mode
            const std::wstring gAJpg = (orderDir / L"ga.jpg").wstring();
            const std::wstring gAArw = (orderDir / L"ga.arw").wstring();
            const std::wstring gBJpg = (orderDir / L"gb.jpg").wstring();
            const std::wstring gBArw = (orderDir / L"gb.arw").wstring();
            const std::wstring gCJpg = (orderDir / L"gc.jpg").wstring();
            const std::wstring gCArw = (orderDir / L"gc.arw").wstring();
            const std::vector<std::wstring> localGroupFiles{gAJpg, gAArw, gBJpg, gBArw, gCJpg, gCArw};
            for (const auto& path : localGroupFiles) {
                std::ofstream(path, std::ios::binary | std::ios::trunc) << "sample";
            }
            const std::vector<std::wstring> explorerGroupOrder{gBJpg, gBArw, gCJpg, gCArw, gAJpg, gAArw};
            {
                settings_.rawJpegGroupBrowse = true;
                folderBrowse_.SetRawJpegPreferRaw(false);
                const auto scanGen = folderBrowse_.NextScanGeneration();
                const auto scanTicket = folderBrowse_.BeginScanAuthority(gBJpg);
                folderBrowse_.SetPendingFolderPath({});
                folderBrowse_.SetFolderScanPending(false);
                folderBrowse_.SetCompleteFolderProjection(fasticc::PathCasePolicy::Insensitive);
                files_ = localGroupFiles;
                photoAssets_.clear();
                currentIndex_ = 2u; // gb.jpg (Explorer group #0)
                RebuildNavigationIndex();
                folderBrowse_.RebuildRawJpegGroupProjection(files_, fasticc::PathCasePolicy::Insensitive, true, false, false);
                installOrder(explorerGroupOrder, explorerGroupOrder.size(), scanGen, scanTicket, gBJpg);

                Navigate(-1);
                check(SamePath(CurrentSourcePath(), gAJpg) && folderBrowse_.OrderWindow().usable(),
                    L"Explorer order grouped boundary: Navigate(-1) from first Explorer group wraps to last Explorer group (ga.jpg)");
                Navigate(1);
                check(SamePath(CurrentSourcePath(), gBJpg) && folderBrowse_.OrderWindow().usable(),
                    L"Explorer order grouped boundary: Navigate(+1) from last Explorer group wraps to first Explorer group (gb.jpg)");
                Navigate(1);
                check(SamePath(CurrentSourcePath(), gCJpg) && folderBrowse_.OrderWindow().usable(),
                    L"Explorer order grouped boundary: subsequent Navigate(+1) continues in Explorer order to gc.jpg");
            }

            // 3. Partial Explorer order window boundary stops without discarding OrderWindow
            {
                settings_.rawJpegGroupBrowse = false;
                const auto scanGen = folderBrowse_.NextScanGeneration();
                const auto scanTicket = folderBrowse_.BeginScanAuthority(cPng);
                folderBrowse_.SetPendingFolderPath({});
                folderBrowse_.SetFolderScanPending(false);
                folderBrowse_.ClearRawJpegGroupProjection();
                folderBrowse_.SetCompleteFolderProjection(fasticc::PathCasePolicy::Insensitive);
                files_ = localAlphaFiles;
                photoAssets_.clear();
                currentIndex_ = 2u; // c.png (Explorer #0 of 600)
                RebuildNavigationIndex();
                installOrder(explorerOrderFiles, 600u, scanGen, scanTicket, cPng);

                Navigate(-1);
                check(SamePath(CurrentSourcePath(), cPng) && folderBrowse_.OrderWindow().usable(),
                    L"Explorer order partial boundary: Navigate(-1) at start stops cleanly without clearing OrderWindow");
                Navigate(1);
                check(SamePath(CurrentSourcePath(), aPng) && folderBrowse_.OrderWindow().usable(),
                    L"Explorer order partial boundary: subsequent Navigate(+1) still uses Explorer order (a.png)");
            }

            folderBrowse_.SetFolderScanPending(false);
            folderBrowse_.CancelScanAuthority();
            folderBrowse_.ClearRawJpegGroupProjection();
            folderBrowse_.OrderWindow() = {};
            folderBrowse_.SetOrderContext({});
            folderBrowse_.NextScanGeneration();
            folderBrowse_.CommitEnumerationState(folderBrowse_.CurrentScanGeneration(), savedEnumState);
            files_ = std::move(savedFiles);
            photoAssets_ = std::move(savedAssets);
            currentIndex_ = std::min(savedIndex, files_.empty() ? 0u : files_.size() - 1u);
            RebuildNavigationIndex();
            folderBrowse_.SetCompleteFolderProjection(savedPolicy);
            folderBrowse_.CommitEnumerationState(folderBrowse_.CurrentScanGeneration(), savedEnumState);
            settings_.rawJpegGroupBrowse = savedGroupBrowse;
            folderBrowse_.SetRawJpegPreferRaw(savedPreferRaw);
            controlledInputCapture_ = savedCapture;
            InvalidateCachedPaths(localAlphaFiles);
            InvalidateCachedPaths(localGroupFiles);
            std::filesystem::remove_all(orderDir, orderEc);

            if (!files_.empty()) LoadCurrent();
        }
        // Verify newly customizable shortcuts sync live into Mode Guidance and
        // dispatch cleanly without leaving stale hardcoded bindings behind.
        {
            normal();
            settings_ = fasticc::AppSettings{};
            settings_.uiAnimations = false;
            settings_.shortcutBlackWhitePreview = fasticc::MakeShortcutBinding('B', fasticc::kShortcutModifierCtrl | fasticc::kShortcutModifierAlt);
            settings_.shortcutInvert = fasticc::MakeShortcutBinding('N', fasticc::kShortcutModifierCtrl);
            settings_.shortcutModeHelp = fasticc::MakeShortcutBinding(VK_F2);
            settings_.shortcutDifferencePreview = fasticc::MakeShortcutBinding('X');

            const std::wstring normalGuidance = BuildModeGuidanceText();
            check(normalGuidance.find(L"Ctrl+Alt+B 黑白预览") != std::wstring::npos &&
                normalGuidance.find(L"Ctrl+N 反相") != std::wstring::npos &&
                normalGuidance.find(L"F2 本模式帮助") != std::wstring::npos &&
                normalGuidance.find(L"Num + 放大") != std::wstring::npos,
                L"Normal mode guidance includes missing shortcuts and reflects live rebinds");

            const WorkspaceMode savedMode = workspaceMode_;
            SetWorkspaceMode(WorkspaceMode::CompressionCompare);
            const std::wstring compGuidance = BuildModeGuidanceText();
            check(compGuidance.find(L"X 按住查看差异热力图") != std::wstring::npos &&
                compGuidance.find(L"同步取色") == std::wstring::npos,
                L"CompressionCompare guidance reflects rebound DifferencePreview without sampler");
            SetWorkspaceMode(savedMode);

            // Auto-hidden floating toolbar controls must be SW_HIDE (never left WS_VISIBLE offscreen).
            settings_.toolbarAutoHideEnabled = true;
            SetToolbarAutoHideStateImmediate(true, false);
            check(!modeHelpButton_ || !IsWindowVisible(modeHelpButton_),
                L"hidden floating toolbar controls are SW_HIDE rather than left WS_VISIBLE offscreen");
            SetToolbarAutoHideStateImmediate(false, false);
            settings_.toolbarAutoHideEnabled = false;
        }
        // Verify button-triggered popup toggle semantics: clicking once opens,
        // clicking outside or clicking the trigger button again dismisses cleanly.
        {
            normal();
            CloseContextPopup();
            LayoutToolbarButtons();
            UpdateToolbarState();
            ShowOperationsMenu();
            check(contextPopupWindow_ != nullptr && IsWindowVisible(contextPopupWindow_) &&
                contextPopupOwnerButton_ == operationsButton_,
                L"ShowOperationsMenu opens popup and records trigger button owner");
            ShowOperationsMenu();
            check(contextPopupWindow_ == nullptr && contextPopupOwnerButton_ == nullptr,
                L"second ShowOperationsMenu call while open toggles closed");

            ShowOperationsMenu();
            check(contextPopupWindow_ != nullptr && contextPopupOwnerButton_ == operationsButton_,
                L"ShowOperationsMenu reopens cleanly after toggle close");
            SendMessageW(contextPopupWindow_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(-20, -20));
            check(contextPopupWindow_ == nullptr && contextPopupOwnerButton_ == nullptr,
                L"clicking outside rounded popup closes it immediately on mouse down");

            ShowOperationsMenu();
            check(contextPopupWindow_ != nullptr && contextPopupOwnerButton_ == operationsButton_,
                L"ShowOperationsMenu opens before button-press toggle check");
            if (operationsButton_) {
                SendMessageW(operationsButton_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 4));
                check(contextPopupWindow_ == nullptr && contextPopupOwnerButton_ == nullptr,
                    L"clicking trigger button while popup open dismisses popup on mouse down");
                SendMessageW(operationsButton_, WM_LBUTTONUP, 0, MAKELPARAM(4, 4));
                check(contextPopupWindow_ == nullptr,
                    L"trigger button release after toggle-close does not reopen popup");
            }
            CloseContextPopup();
        }
        // Verify PDF toolbar page edit retains focus on click/EN_SETFOCUS/EN_CHANGE and types digits.
        {
            normal();
            normalThumbnailBrowserState_.Reset(true);
            const auto pdfMockPath = (root / L"page-edit-input.pdf").wstring();
            pdfRuntime_.BeginDocumentOpen(pdfMockPath, 0u);
            fasticc::PdfDocumentDescriptor pdfDoc;
            pdfDoc.path = pdfMockPath;
            pdfDoc.pages.assign(5u, fasticc::PdfPageDescriptor{600.0f, 800.0f});
            pdfRuntime_.CompleteDocumentOpen(nullptr, std::move(pdfDoc), 0u);
            LayoutToolbarButtons();
            UpdateToolbarState();
            check(pdfPageEdit_ && IsWindow(pdfPageEdit_), L"PDF toolbar page edit control exists");
            if (pdfPageEdit_) {
                EnableWindow(pdfPageEdit_, TRUE);
                ShowWindow(pdfPageEdit_, SW_SHOW);
                SendMessageW(pdfPageEdit_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(4, 4));
                SendMessageW(pdfPageEdit_, WM_LBUTTONUP, 0, MAKELPARAM(4, 4));
                check(GetFocus() == pdfPageEdit_,
                    L"clicking PDF page edit enters insert focus without EN_SETFOCUS focus theft");
                SetWindowTextW(pdfPageEdit_, L"");
                SendMessageW(pdfPageEdit_, WM_CHAR, L'4', 0);
                wchar_t pageBuf[16]{};
                GetWindowTextW(pdfPageEdit_, pageBuf, static_cast<int>(std::size(pageBuf)));
                check(std::wstring(pageBuf) == L"4" && GetFocus() == pdfPageEdit_,
                    L"PDF page edit accepts typed digits and preserves focus across EN_CHANGE");
                SendMessageW(pdfPageEdit_, WM_KEYDOWN, VK_RETURN, 0);
                check(GetFocus() == hwnd_, L"PDF page edit Return commits and returns focus to viewer");
            }
            pdfRuntime_.ExitDocumentSession();
        }
        // Verify Compare top-right file info card hit-testing, downward per-pane expansion, and H isolation.
        {
            normal();
            compare();
            compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = false;
            compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].visible = false;
            fileDetailsHidden_ = false;
            fileDetailsToggleKeyDown_ = false;
            compareInfoExpanded_ = {};
            ClearCompareCandidateStripState();
            InvalidateRect(hwnd_, nullptr, FALSE);
            UpdateWindow(hwnd_);
            const std::size_t idx0 = CompareStorageIndexForPane(0);
            const std::size_t idx1 = CompareStorageIndexForPane(1);
            const D2D1_RECT_F pane0 = ComparePaneRects()[0];
            const D2D1_RECT_F infoRect0 = compareInfoHitRects_[idx0];
            const D2D1_RECT_F badgeRect0 = compareFormatBadgeRects_[idx0];
            check(infoRect0.right > infoRect0.left && infoRect0.bottom > infoRect0.top &&
                infoRect0.top <= pane0.top + UiF(20.0f) &&
                badgeRect0.right >= pane0.right - UiF(20.0f) &&
                std::fabs(badgeRect0.top - infoRect0.top) <= 1.0f,
                L"Compare pane top-right info card renders anchored to pane top-right");
            if (infoRect0.right > infoRect0.left && infoRect0.bottom > infoRect0.top) {
                const int cx = static_cast<int>(std::lround((infoRect0.left + infoRect0.right) * 0.5f));
                const int cy = static_cast<int>(std::lround((infoRect0.top + infoRect0.bottom) * 0.5f));
                check(ComparePaneInfoContainsPoint(cx, cy) == 0,
                    L"ComparePaneInfoContainsPoint hits loaded pane 0 top-right card");
                SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(cx, cy));
                SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(cx, cy));
                InvalidateRect(hwnd_, nullptr, FALSE);
                UpdateWindow(hwnd_);
                const D2D1_RECT_F expandedRect0 = compareInfoHitRects_[idx0];
                const D2D1_RECT_F expandedBadge0 = compareFormatBadgeRects_[idx0];
                check(compareInfoExpanded_[idx0] && !compareInfoExpanded_[idx1] &&
                    std::fabs(expandedRect0.top - infoRect0.top) <= 1.0f &&
                    expandedRect0.bottom > infoRect0.bottom + UiF(12.0f) &&
                    std::fabs(expandedBadge0.top - badgeRect0.top) <= 1.0f,
                    L"clicking Compare pane info pill expands downward while keeping top-right edge and badge stationary");
            }
            ToggleCompareCandidateStrip();
            check(CompareCandidateStripVisible(),
                L"ToggleCompareCandidateStrip opens Compare temporary candidate strip");
            ToggleDetailsPresentationFallback();
            fileDetailsToggleKeyDown_ = false;
            check(fileDetailsHidden_ && !compareInfoExpanded_[idx0] && CompareCandidateStripVisible(),
                L"pressing H hides Compare file details without closing the Compare candidate strip");
            ToggleDetailsPresentationFallback();
            fileDetailsToggleKeyDown_ = false;
            check(!fileDetailsHidden_, L"pressing H again restores Compare file details");
        }
        // Verify Compare temporary candidate strip add, double-click load, remove, and clear.
        {
            normal();
            compare();
            compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = false;
            compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].visible = false;
            ClearCompareCandidateStripState();
            ToggleCompareCandidateStrip();
            const auto initialLayout = BuildCompareCandidateStripLayout();
            check(CompareCandidateStripVisible() &&
                compareSession_.VisibleCandidates().size() >= 2u &&
                initialLayout.cells.size() >= 2u,
                L"Compare candidate strip seeds loaded panes and builds visible cell rects");
            AddPathToCompareCandidateStrip(c);
            const auto afterAdd = compareSession_.VisibleCandidates();
            const auto addedIt = std::find_if(afterAdd.begin(), afterAdd.end(),
                [&](const std::wstring& p) { return SamePath(p, c); });
            check(addedIt != afterAdd.end(), L"AddPathToCompareCandidateStrip appends candidate path");
            const auto addedLayout = BuildCompareCandidateStripLayout();
            const bool collageInsidePanel =
                addedLayout.collageButton.right > addedLayout.collageButton.left &&
                addedLayout.collageButton.bottom > addedLayout.collageButton.top &&
                addedLayout.collageButton.left >= addedLayout.panel.left &&
                addedLayout.collageButton.right <= addedLayout.cells.front().left &&
                addedLayout.collageButton.right <= addedLayout.collapseButton.left &&
                addedLayout.collageButton.top >= addedLayout.panel.top &&
                addedLayout.collageButton.bottom <= addedLayout.panel.bottom;
            check(collageInsidePanel,
                L"Compare candidate strip places Collage button cleanly inside panel without overlapping rail buttons");
            if (addedIt != afterAdd.end()) {
                const std::size_t addedIdx = static_cast<std::size_t>(addedIt - afterAdd.begin());
                if (addedIdx >= addedLayout.firstIndex &&
                    (addedIdx - addedLayout.firstIndex) < addedLayout.cells.size()) {
                    const D2D1_RECT_F cell = addedLayout.cells[addedIdx - addedLayout.firstIndex];
                    const int cx = static_cast<int>(std::lround((cell.left + cell.right) * 0.5f));
                    const int cy = static_cast<int>(std::lround((cell.top + cell.bottom) * 0.5f));
                    compareSession_.SetActivePane(0);
                    const std::size_t idx0 = CompareStorageIndexForPane(0);
                    check(HandleCompareCandidateStripDoubleClick(cx, cy) &&
                        (SamePath(compareSession_.PanePath()[idx0], c) ||
                         (compareSession_.PendingSourceByRole()[idx0] &&
                          SamePath(compareSession_.PendingSourceByRole()[idx0]->path, c))),
                        L"double-clicking Compare candidate strip cell loads image into active pane");
                }
            }
            if (collageInsidePanel) {
                const auto stripBeforeCollage = BuildCompareCandidateStripLayout();
                const int bx = static_cast<int>(std::lround(
                    (stripBeforeCollage.collageButton.left + stripBeforeCollage.collageButton.right) * 0.5f));
                const int by = static_cast<int>(std::lround(
                    (stripBeforeCollage.collageButton.top + stripBeforeCollage.collageButton.bottom) * 0.5f));
                SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(bx, by));
                SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(bx, by));
                check(workspaceMode_ == WorkspaceMode::Collage && collageSession_.ItemCount() >= 2u,
                    L"clicking Compare candidate strip Collage button enters Collage with Compare items");
                if (workspaceMode_ == WorkspaceMode::Collage) {
                    check(collageSession_.Style().backgroundKind == fasticc::CollageBackgroundKind::White,
                        L"Collage mode defaults to white background");
                    {
                        DecodedImage proxyPixels{};
                        proxyPixels.width = proxyPixels.height = 1u;
                        proxyPixels.maximumDecodedEdge = 1u;
                        proxyPixels.displayProxy = true;
                        proxyPixels.srgbPixels.assign(4u, 255u);
                        check(!CollageHasFullResolutionSrgbPixels(proxyPixels),
                            L"Collage export rejects a decoded display proxy even when it has pixels");

                        DecodedImage displayOnly{};
                        displayOnly.width = displayOnly.height = 1u;
                        displayOnly.displayPixels.assign(4u, 255u);
                        check(!CollageHasFullResolutionSrgbPixels(displayOnly),
                            L"Collage export rejects display-only pixels without full sRGB pixels");

                        DecodedImage fullSrgb{};
                        fullSrgb.width = fullSrgb.height = 1u;
                        fullSrgb.srgbPixels.assign(4u, 255u);
                        check(CollageHasFullResolutionSrgbPixels(fullSrgb),
                            L"Collage export accepts full-resolution sRGB pixels");
                    }
                    {
                        fasticc::CollageSourceItem input{};
                        input.id = 1u;
                        input.path = a;
                        input.displayName = L"A.png";
                        const std::vector<fasticc::CollageSourceItem> inputs{input};

                        CollageExportAuthorization samePathAuthorization{};
                        std::wstring authorizationError;
                        check(!CaptureCollageExportAuthorization(
                                a, inputs, samePathAuthorization, authorizationError) &&
                                !authorizationError.empty(),
                            L"Collage export rejects selecting an input path as its output");

                        const std::wstring hardlinkPath = (root / L"collage-input-hardlink.png").wstring();
                        const BOOL hardlinkCreated = CreateHardLinkW(hardlinkPath.c_str(), a.c_str(), nullptr);
                        check(hardlinkCreated != FALSE,
                            L"Collage export physical-alias regression creates a hard-link fixture");
                        if (hardlinkCreated) {
                            CollageExportAuthorization aliasAuthorization{};
                            authorizationError.clear();
                            check(!CaptureCollageExportAuthorization(
                                    hardlinkPath, inputs, aliasAuthorization, authorizationError) &&
                                    !authorizationError.empty(),
                                L"Collage export rejects an existing hard-link alias of an input");
                            const auto aliasIdentity = fasticc::QueryFileIdentity(
                                hardlinkPath, fasticc::FileIdentityQuerySite::Ui, false);
                            check(aliasIdentity.valid &&
                                    fasticc::FileCommitTransaction::DeleteOwnedFile(hardlinkPath, aliasIdentity),
                                L"Collage export hard-link regression removes only its owned alias fixture");
                        }

                        const std::wstring targetPath = (root / L"collage-authorized-target.png").wstring();
                        std::wstring saveError;
                        const bool createdTarget = SaveImageToChosenPath(
                            *currentImage_, targetPath, GUID_ContainerFormatPng, {}, &saveError,
                            wicFactory_, nullptr, {}, nullptr, 100, true);
                        check(createdTarget, L"Collage export stale-authorization target fixture is created");
                        if (createdTarget) {
                            CollageExportAuthorization targetAuthorization{};
                            authorizationError.clear();
                            const bool targetAuthorized = CaptureCollageExportAuthorization(
                                targetPath, inputs, targetAuthorization, authorizationError);
                            check(targetAuthorized && targetAuthorization.targetExists &&
                                    targetAuthorization.targetIdentity.valid &&
                                    targetAuthorization.targetIdentity.hasStableFileId,
                                L"Collage export captures the confirmed target identity on the UI thread");
                            if (targetAuthorized) {
                                constexpr char changedBytes[] = "changed after Collage overwrite authorization";
                                bool changedTarget = false;
                                {
                                    std::ofstream mutation(
                                        targetPath, std::ios::binary | std::ios::trunc);
                                    mutation.write(changedBytes, sizeof(changedBytes) - 1u);
                                    changedTarget = mutation.good();
                                }
                                const auto changedIdentity = fasticc::QueryFileIdentity(
                                    targetPath, fasticc::FileIdentityQuerySite::Ui, false);
                                check(changedTarget && changedIdentity.valid &&
                                        !fasticc::SameFileIdentity(
                                            targetAuthorization.targetIdentity, changedIdentity),
                                    L"Collage overwrite target changes after authorization in the race fixture");
                                saveError.clear();
                                const bool staleWrite = SaveImageToChosenPath(
                                    *currentImage_, targetPath, GUID_ContainerFormatPng, {}, &saveError,
                                    wicFactory_, nullptr, {}, &targetAuthorization.targetIdentity,
                                    100, true);
                                std::array<char, sizeof(changedBytes) - 1u> retainedBytes{};
                                bool retainedTargetBytes = false;
                                {
                                    std::ifstream verify(targetPath, std::ios::binary);
                                    verify.read(retainedBytes.data(),
                                        static_cast<std::streamsize>(retainedBytes.size()));
                                    retainedTargetBytes = verify.gcount() ==
                                        static_cast<std::streamsize>(retainedBytes.size()) &&
                                        std::memcmp(retainedBytes.data(), changedBytes, retainedBytes.size()) == 0;
                                }
                                check(!staleWrite && retainedTargetBytes,
                                    L"Collage worker's captured identity rejects and preserves a changed overwrite target");
                            }
                        }
                        if (createdTarget) {
                            const auto remainingTarget = fasticc::QueryFileIdentity(
                                targetPath, fasticc::FileIdentityQuerySite::Ui, false);
                            if (remainingTarget.valid) {
                                check(fasticc::FileCommitTransaction::DeleteOwnedFile(targetPath, remainingTarget),
                                    L"Collage export removes only its owned authorization fixture");
                            }
                        }
                    }
                    SetToolbarAutoHideStateImmediate(false, false);
                    const auto rectOf = [this](HWND ctrl) {
                        RECT r{};
                        if (ctrl && IsWindow(ctrl)) {
                            GetWindowRect(ctrl, &r);
                            MapWindowPoints(HWND_DESKTOP, hwnd_, reinterpret_cast<POINT*>(&r), 2);
                        }
                        return r;
                    };
                    const auto sameRect = [](const RECT& a, const RECT& b) {
                        return a.left == b.left && a.top == b.top &&
                            a.right == b.right && a.bottom == b.bottom;
                    };
                    const std::array<RECT, 4> baseModeRects{
                        rectOf(collageSmartButton_),
                        rectOf(collageGridButton_),
                        rectOf(collageLongButton_),
                        rectOf(collageWideButton_)
                    };
                    const std::array<std::pair<fasticc::CollageLayoutKind, UINT>, 5> modeTransitions{{
                        {fasticc::CollageLayoutKind::Grid, kButtonCollageGrid},
                        {fasticc::CollageLayoutKind::LongImage, kButtonCollageLong},
                        {fasticc::CollageLayoutKind::WideImage, kButtonCollageWide},
                        {fasticc::CollageLayoutKind::Smart, kButtonCollageSmart},
                        {fasticc::CollageLayoutKind::Grid, kButtonCollageGrid}
                    }};
                    for (const auto& [kind, activeId] : modeTransitions) {
                        collageSession_.SetLayoutKind(kind);
                        SyncCollageControlsAfterSessionChange(true);
                        const std::array<RECT, 4> modeRects{
                            rectOf(collageSmartButton_),
                            rectOf(collageGridButton_),
                            rectOf(collageLongButton_),
                            rectOf(collageWideButton_)
                        };
                        const RECT row2Rect = rectOf(collageOutputWidthEdit_);
                        const RECT row3Rect = rectOf(collageExportButton_);
                        const RECT dirtyToolbar = ToolbarPanelInvalidationRect();
                        const D2D1_RECT_F collagePanel = ToolbarPanelBaseRect();
                        bool modeButtonsFixed = true;
                        bool modeButtonsInsideDirty = dirtyToolbar.top <= static_cast<LONG>(std::floor(collagePanel.top));
                        for (std::size_t mi = 0u; mi < 4u; ++mi) {
                            if (!sameRect(baseModeRects[mi], modeRects[mi])) {
                                modeButtonsFixed = false;
                            }
                            if (dirtyToolbar.top > modeRects[mi].top || dirtyToolbar.bottom < modeRects[mi].bottom) {
                                modeButtonsInsideDirty = false;
                            }
                        }
                        bool checkedProjectionExclusive = true;
                        for (const UINT modeBtnId : {kButtonCollageSmart, kButtonCollageGrid, kButtonCollageLong, kButtonCollageWide}) {
                            const auto it = appliedToolbarCheckedState_.find(modeBtnId);
                            const bool recordedChecked = it != appliedToolbarCheckedState_.end() && it->second;
                            if (recordedChecked != (modeBtnId == activeId)) {
                                checkedProjectionExclusive = false;
                            }
                        }
                        const bool threeRowsOrdered =
                            modeRects[0].bottom <= row2Rect.top &&
                            row2Rect.bottom <= row3Rect.top;
                        check(modeButtonsFixed && threeRowsOrdered,
                            L"Collage 3-row toolbar keeps the 4 mode buttons fixed on row 1 across mode switches");
                        check(modeButtonsInsideDirty,
                            L"ToolbarPanelInvalidationRect covers row 1 mode buttons and top chrome in Collage mode");
                        check(checkedProjectionExclusive,
                            L"Collage mode switch clears stale owner-draw checked state on previous mode button");
                        check(!toolbarLastLayoutUsedHandoff_,
                            L"Collage in-place mode switch updates without spawning a full-toolbar handoff frame");
                    }
                }
                CancelCollageMode();
                check(workspaceMode_ == WorkspaceMode::Normal,
                    L"CancelCollageMode exits back to Normal mode cleanly");
            }
            // Verify >4 external compare appends auto-open and populate the Compare candidate strip.
            {
                normal();
                compare();
                const auto pumpUntil = [&](const auto& ready) {
                    const ULONGLONG startedAt = GetTickCount64();
                    while (!ready() && GetTickCount64() - startedAt < 5000u) {
                        MSG msg{};
                        while (PeekMessageW(&msg, nullptr, 0u, 0u, PM_REMOVE)) {
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                        }
                        Sleep(5u);
                    }
                    return ready();
                };
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = false;
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].visible = false;
                const std::wstring d = (root / L"D.png").wstring();
                const std::wstring e = (root / L"E.png").wstring();
                const std::wstring f = (root / L"F.png").wstring();
                compareSession_.ConfigureLayout(CompareLayout::FourGrid,
                    {CompareRole::Compare3, CompareRole::Compare2, CompareRole::Compare1},
                    {CompareRole::Original, CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3});
                compareSession_.CommitPaneFilePreview(CompareRoleIndex(CompareRole::Compare2), c, currentImage_, 0u, false);
                compareSession_.CommitPaneFilePreview(CompareRoleIndex(CompareRole::Compare3), d, currentImage_, 0u, false);
                ClearCompareCandidateStripState();
                check(AppendExternalPathToCompareSession(e) &&
                    AppendExternalPathToCompareSession(f) &&
                    CompareCandidateStripVisible() && !compareCandidateStripCollapsed_ &&
                    compareSession_.VisibleCandidates().size() == 6u,
                    L"appending 5th and 6th Compare paths auto-opens candidate strip with all 6 images");
                if (bitmap_) {
                    const std::size_t idx3 = CompareRoleIndex(CompareRole::Compare3);
                    ID2D1Bitmap* previousPaneBmp = compareSession_.PaneBitmap()[idx3];
                    compareSession_.PaneBitmap()[idx3] = bitmap_;
                    check(CompareCandidateStripBitmapForPath(d) == bitmap_,
                        L"Compare candidate strip reuses already-loaded Compare pane GPU bitmap directly");
                    compareSession_.PaneBitmap()[idx3] = previousPaneBmp;
                }
            }
            RemovePathFromCompareCandidateStrip(c);
            const auto afterRemove = compareSession_.VisibleCandidates();
            check(std::none_of(afterRemove.begin(), afterRemove.end(),
                    [&](const std::wstring& p) { return SamePath(p, c); }),
                L"RemovePathFromCompareCandidateStrip removes candidate from strip");
            ClearComparePanes();
            check(!CompareCandidateStripVisible(),
                L"ClearComparePanes resets Compare candidate strip state");

            // Task 09: cover the empty, single-item and 64-path strip layouts,
            // including collapse and hide without destroying the session pool.
            {
                normal();
                compare();
                ClearCompareCandidateStripState();
                compareSession_.ClearCandidatePool();
                compareCandidateStripOpen_ = true;
                compareCandidateStripCollapsed_ = false;
                const auto emptyStrip = BuildCompareCandidateStripLayout();
                check(emptyStrip.totalCount == 0u && emptyStrip.cells.empty() &&
                    emptyStrip.panel.right > emptyStrip.panel.left &&
                    emptyStrip.panel.bottom > emptyStrip.panel.top,
                    L"Compare candidate strip keeps its empty-state dock and original guidance area at 0 candidates");

                compareSession_.ConfigureCandidatePool({a});
                const auto singleStrip = BuildCompareCandidateStripLayout();
                check(singleStrip.totalCount == 1u && singleStrip.cells.size() == 1u &&
                    singleStrip.firstIndex == 0u,
                    L"Compare candidate strip lays out one candidate without changing cell geometry");

                std::vector<std::wstring> sixtyFourCandidates;
                sixtyFourCandidates.reserve(fasticc::CompareSessionRuntime::kCandidatePoolLimit);
                for (std::size_t index = 0u; index < fasticc::CompareSessionRuntime::kCandidatePoolLimit; ++index) {
                    sixtyFourCandidates.push_back(L"candidate-strip-" + std::to_wstring(index) + L".png");
                }
                compareSession_.ConfigureCandidatePool(sixtyFourCandidates);
                compareCandidateStripScrollIndex_ = 0u;
                const auto fullStrip = BuildCompareCandidateStripLayout();
                check(fullStrip.totalCount == 64u && !fullStrip.cells.empty() &&
                    fullStrip.cells.size() <= 24u &&
                    fullStrip.firstIndex + fullStrip.cells.size() <= fullStrip.totalCount,
                    L"Compare candidate strip displays a bounded 24-item window over the 64-path pool");
                compareCandidateStripScrollIndex_ = 63u;
                const auto scrolledStrip = BuildCompareCandidateStripLayout();
                check(scrolledStrip.firstIndex + scrolledStrip.cells.size() == 64u,
                    L"Compare candidate strip clamps the final scroll window to the last candidate");
                compareCandidateStripCollapsed_ = true;
                const auto collapsedStrip = BuildCompareCandidateStripLayout();
                check(collapsedStrip.collapsed && collapsedStrip.totalCount == 64u &&
                    collapsedStrip.expandChevron.right > collapsedStrip.expandChevron.left,
                    L"collapsed Compare candidate pill keeps the 64-item count and vector chevron target");
                compareCandidateStripOpen_ = false;
                check(!CompareCandidateStripVisible() && compareSession_.VisibleCandidates().size() == 64u,
                    L"hiding the Compare candidate strip preserves the session candidate pool");
                ClearComparePanes();
                check(compareSession_.VisibleCandidates().empty(),
                    L"Compare exit cleanup clears the candidate pool after the strip is hidden");
            }

            // Verify 3-column Compare always orders visible panes left-to-right A/B/C even when C was touched after B.
            {
                normal();
                compare();
                const auto pumpUntil = [&](const auto& ready) {
                    const ULONGLONG startedAt = GetTickCount64();
                    while (!ready() && GetTickCount64() - startedAt < 5000u) {
                        MSG msg{};
                        while (PeekMessageW(&msg, nullptr, 0u, 0u, PM_REMOVE)) {
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                        }
                        Sleep(5u);
                    }
                    return ready();
                };
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = false;
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].visible = false;
                compareSession_.CommitPaneFilePreview(CompareRoleIndex(CompareRole::Compare2), c, currentImage_, 0u, false);
                compareSession_.SetRoleMru({CompareRole::Compare2, CompareRole::Compare1, CompareRole::Compare3});
                SetCompareLayout(CompareLayout::ThreeColumns);
                check(CompareRoleAtPane(0) == CompareRole::Original &&
                    CompareRoleAtPane(1) == CompareRole::Compare1 &&
                    CompareRoleAtPane(2) == CompareRole::Compare2,
                    L"ThreeColumns Compare keeps A/B/C left-to-right order regardless of RoleMru order");
            }

            // Verify dragging a Compare candidate strip cell onto another cell swaps their images while keeping A/B/C fixed.
            {
                normal();
                compare();
                const auto pumpUntil = [&](const auto& ready) {
                    const ULONGLONG startedAt = GetTickCount64();
                    while (!ready() && GetTickCount64() - startedAt < 5000u) {
                        MSG msg{};
                        while (PeekMessageW(&msg, nullptr, 0u, 0u, PM_REMOVE)) {
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                        }
                        Sleep(5u);
                    }
                    return ready();
                };
                const std::wstring d = (root / L"D.png").wstring();
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = false;
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].visible = false;
                compareSession_.CommitPaneFilePreview(CompareRoleIndex(CompareRole::Compare2), c, currentImage_, 0u, false);
                compareSession_.ConfigureLayout(CompareLayout::ThreeColumns,
                    {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3},
                    {CompareRole::Original, CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3});
                compareSession_.ConfigureCandidatePool({a, b, c, d});
                compareCandidateStripOpen_ = true;
                compareCandidateStripCollapsed_ = false;
                const auto strip = BuildCompareCandidateStripLayout();
                check(strip.cells.size() >= 4u, L"Compare candidate strip exposes all 4 cells for drag-swap test");
                if (strip.cells.size() >= 4u) {
                    const int ax = static_cast<int>(std::lround((strip.cells[0].left + strip.cells[0].right) * 0.5f));
                    const int ay = static_cast<int>(std::lround((strip.cells[0].top + strip.cells[0].bottom) * 0.5f));
                    const int cx = static_cast<int>(std::lround((strip.cells[2].left + strip.cells[2].right) * 0.5f));
                    const int cy = static_cast<int>(std::lround((strip.cells[2].top + strip.cells[2].bottom) * 0.5f));
                    SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(ax, ay));
                    SendMessageW(hwnd_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(cx, cy));
                    SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(cx, cy));
                    const auto afterSwap = compareSession_.VisibleCandidates();
                    check(CompareRoleAtPane(0) == CompareRole::Original &&
                        CompareRoleAtPane(1) == CompareRole::Compare1 &&
                        CompareRoleAtPane(2) == CompareRole::Compare2 &&
                        SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Original)], c) &&
                        SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare1)], b) &&
                        SamePath(compareSession_.PanePath()[CompareRoleIndex(CompareRole::Compare2)], a) &&
                        afterSwap.size() == 4u && SamePath(afterSwap[0], c) && SamePath(afterSwap[2], a),
                        L"dragging cell A onto cell C in Compare candidate strip swaps A and C images while keeping A/B/C slots fixed");

                    const int bx = static_cast<int>(std::lround((strip.cells[1].left + strip.cells[1].right) * 0.5f));
                    const int by = static_cast<int>(std::lround((strip.cells[1].top + strip.cells[1].bottom) * 0.5f));
                    const int dx = static_cast<int>(std::lround((strip.cells[3].left + strip.cells[3].right) * 0.5f));
                    const int dy = static_cast<int>(std::lround((strip.cells[3].top + strip.cells[3].bottom) * 0.5f));
                    SendMessageW(hwnd_, WM_LBUTTONDOWN, MK_LBUTTON, MAKELPARAM(dx, dy));
                    SendMessageW(hwnd_, WM_MOUSEMOVE, MK_LBUTTON, MAKELPARAM(bx, by));
                    SendMessageW(hwnd_, WM_LBUTTONUP, 0, MAKELPARAM(bx, by));
                    const auto afterSpareSwap = compareSession_.VisibleCandidates();
                    check(afterSpareSwap.size() == 4u && SamePath(afterSpareSwap[1], d) && SamePath(afterSpareSwap[3], b),
                        L"dragging spare cell D onto visible cell B swaps their strip positions");
                }
                ClearComparePanes();
            }

            // Verify RunningImagePanel places the Collage button on the leftmost side and recognizes collage eligibility.
            {
                normal();
                normalThumbnailBrowserState_.visible = false;
                LoadCurrent();
                const ULONGLONG waitStart = GetTickCount64();
                while (!RunningImagePanelEligible() && GetTickCount64() - waitStart < 3000u) {
                    MSG msg{};
                    while (PeekMessageW(&msg, nullptr, 0u, 0u, PM_REMOVE)) {
                        TranslateMessage(&msg);
                        DispatchMessageW(&msg);
                    }
                    Sleep(5u);
                }
                RunningImageWindowSnapshot selfWin{};
                selfWin.hwnd = hwnd_;
                selfWin.pid = GetCurrentProcessId();
                selfWin.path = FullPath(a);
                selfWin.identity = QueryFileIdentity(a, fasticc::FileIdentityQuerySite::Ui);
                selfWin.self = true;
                selfWin.eligible = true;
                RunningImageWindowSnapshot peerWin{};
                peerWin.hwnd = reinterpret_cast<HWND>(static_cast<ULONG_PTR>(0x12345u));
                peerWin.pid = selfWin.pid + 1u;
                peerWin.path = FullPath(b);
                peerWin.identity = QueryFileIdentity(b, fasticc::FileIdentityQuerySite::Ui);
                peerWin.eligible = true;
                runningImagePanelWindows_ = {selfWin, peerWin};
                const auto panelLayout = BuildRunningImagePanelLayout();
                check(RunningImagePanelEligible() &&
                    panelLayout.collage.right > panelLayout.collage.left &&
                    panelLayout.collage.left >= panelLayout.panel.left &&
                    panelLayout.collage.right <= panelLayout.cardViewport.left &&
                    RunningImagePanelCollageSnapshotEligible(runningImagePanelWindows_),
                    L"RunningImagePanel places Collage button on leftmost side and validates multi-window collage eligibility");
                runningImagePanelWindows_.clear();
                ClearRunningImagePanelTransientState(true);
            }

            // Verify external drag edge-compare animation remains eligible even without foreground focus.
            {
                normal();
                edgeCompareDragTracking_ = true;
                SetEdgeComparePreviewZone(EdgeCompareDropZone::Right);
                check(EdgeCompareExternalFeedbackCanAnimate() &&
                    (!settings_.uiAnimations || edgeComparePreviewAnimating_),
                    L"external drag edge-compare feedback remains eligible to animate without foreground focus");
                HandleOleDragLeave();
                StopEdgeComparePreviewAnimation();
            }

            // Verify widened 20% left/right edge-compare zones and center-replace image overlay bounds.
            {
                normal();
                normalThumbnailBrowserState_.visible = false;
                const RECT vp = ImageViewportRect();
                const float width = static_cast<float>(std::max<LONG>(1, vp.right - vp.left));
                const float height = static_cast<float>(std::max<LONG>(1, vp.bottom - vp.top));
                const float expectedBandX = std::min(width * 0.45f, std::max(width * 0.20f, UiF(72.0f)));
                const float expectedBandY = std::clamp(height * 0.105f, UiF(62.0f), UiF(122.0f));
                const LONG midX = (vp.left + vp.right) / 2;
                const LONG midY = (vp.top + vp.bottom) / 2;

                check(EdgeCompareZoneAtPoint(POINT{vp.left + static_cast<LONG>(width * 0.15f), midY}) == EdgeCompareDropZone::Left &&
                    EdgeCompareZoneAtPoint(POINT{vp.left + static_cast<LONG>(expectedBandX - 2.0f), midY}) == EdgeCompareDropZone::Left,
                    L"left edge-compare zone covers 20% of viewport width");
                check(EdgeCompareZoneAtPoint(POINT{vp.right - static_cast<LONG>(width * 0.15f), midY}) == EdgeCompareDropZone::Right &&
                    EdgeCompareZoneAtPoint(POINT{vp.right - static_cast<LONG>(expectedBandX - 2.0f), midY}) == EdgeCompareDropZone::Right,
                    L"right edge-compare zone covers 20% of viewport width");
                check(EdgeCompareZoneAtPoint(POINT{midX, midY}) == EdgeCompareDropZone::None &&
                    EdgeCompareZoneAtPoint(POINT{vp.left + static_cast<LONG>(expectedBandX + 8.0f), midY}) == EdgeCompareDropZone::None,
                    L"center interior beyond 20% side band resolves to center replace instead of edge compare");
                check(EdgeCompareZoneAtPoint(POINT{midX, vp.top + static_cast<LONG>(expectedBandY - 2.0f)}) == EdgeCompareDropZone::Top &&
                    EdgeCompareZoneAtPoint(POINT{midX, vp.top + static_cast<LONG>(expectedBandY + 8.0f)}) == EdgeCompareDropZone::None,
                    L"top edge-compare band keeps existing vertical range");
                check(EdgeCompareZoneAtPoint(POINT{midX, vp.bottom - static_cast<LONG>(expectedBandY - 2.0f)}) == EdgeCompareDropZone::Bottom &&
                    EdgeCompareZoneAtPoint(POINT{midX, vp.bottom - static_cast<LONG>(expectedBandY + 8.0f)}) == EdgeCompareDropZone::None,
                    L"bottom edge-compare band keeps existing vertical range");

                edgeCompareDragTracking_ = true;
                SetEdgeComparePreviewZone(EdgeCompareDropZone::None);
                SetEdgeReplaceDropPreview(true);
                const D2D1_RECT_F overlay = EdgeCompareReplaceOverlayRect();
                const D2D1_RECT_F imageDest = EdgeCompareBrowseDestination();
                const RECT canvas = ImageCanvasRect();
                check(edgeReplaceDropPreviewActive_ &&
                    overlay.right > overlay.left && overlay.bottom > overlay.top &&
                    overlay.left >= imageDest.left - 0.5f && overlay.top >= imageDest.top - 0.5f &&
                    overlay.right <= imageDest.right + 0.5f && overlay.bottom <= imageDest.bottom + 0.5f &&
                    overlay.left >= static_cast<float>(canvas.left) - 0.5f &&
                    overlay.top >= static_cast<float>(canvas.top) - 0.5f &&
                    overlay.right <= static_cast<float>(canvas.right) + 0.5f &&
                    overlay.bottom <= static_cast<float>(canvas.bottom) + 0.5f,
                    L"center replace drop overlay stays strictly bounded to center image rect");
                HandleOleDragLeave();
                check(!edgeReplaceDropPreviewActive_ && !edgeCompareDragTracking_,
                    L"drag leave clears center replace drop preview state");
                StopEdgeComparePreviewAnimation();
            }

            // Verify Compare mode 2->3 and 3->4 left/right edge expansion (20% of outer pane width),
            // top/bottom replace behavior, empty-pane protection, order preservation, and image-bounded replace rect.
            {
                normal();
                compare();
                const auto pumpUntil = [&](const auto& ready) {
                    const ULONGLONG startedAt = GetTickCount64();
                    while (!ready() && GetTickCount64() - startedAt < 5000u) {
                        MSG msg{};
                        while (PeekMessageW(&msg, nullptr, 0u, 0u, PM_REMOVE)) {
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                        }
                        Sleep(5u);
                    }
                    return ready();
                };
                compareCandidateStripOpen_ = false;
                compareCandidateStripCollapsed_ = false;
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = false;
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].visible = false;
                ClearCompareRoleContent(CompareRole::Compare2);
                ClearCompareRoleContent(CompareRole::Compare3);
                const RECT canvas = ImageCanvasRect();
                const float canvasW = static_cast<float>(std::max<LONG>(1, canvas.right - canvas.left));
                const LONG midX = (canvas.left + canvas.right) / 2;
                const LONG midY = (canvas.top + canvas.bottom) / 2;

                // 2-pane (TwoVertical): 20% of outer pane width (canvasW * 0.5 * 0.20 = 10% canvasW).
                const float band2 = CompareEdgeExpandBandWidth(CompareLayout::TwoVertical, canvas);
                const float expectedBand2 = std::min((canvasW * 0.5f) * 0.45f,
                    std::max((canvasW * 0.5f) * 0.20f, UiF(32.0f)));
                check(std::fabs(band2 - expectedBand2) < 0.5f,
                    L"TwoVertical edge-expand band equals 20% of outer pane width");

                const auto left2 = ResolveCompareDropTarget(
                    POINT{canvas.left + static_cast<LONG>(std::max(1.0f, band2 - 4.0f)), midY}, true);
                const auto right2 = ResolveCompareDropTarget(
                    POINT{canvas.right - static_cast<LONG>(std::max(1.0f, band2 - 4.0f)), midY}, true);
                const auto innerLeft2 = ResolveCompareDropTarget(
                    POINT{canvas.left + static_cast<LONG>(band2 + 12.0f), midY}, true);
                const auto topMid2 = ResolveCompareDropTarget(POINT{midX, canvas.top + 8}, true);
                const auto bottomMid2 = ResolveCompareDropTarget(POINT{midX, canvas.bottom - 8}, true);
                check(left2.kind == CompareDropTargetKind::ExpandEdge &&
                    left2.edgeZone == EdgeCompareDropZone::Left &&
                    left2.targetLayout == CompareLayout::ThreeColumns &&
                    left2.insertSlot == 0,
                    L"TwoVertical left outer edge expands to ThreeColumns at slot 0");
                check(right2.kind == CompareDropTargetKind::ExpandEdge &&
                    right2.edgeZone == EdgeCompareDropZone::Right &&
                    right2.targetLayout == CompareLayout::ThreeColumns &&
                    right2.insertSlot == 2,
                    L"TwoVertical right outer edge expands to ThreeColumns at slot 2");
                check(innerLeft2.kind == CompareDropTargetKind::ReplacePane && innerLeft2.replacePane == 0,
                    L"TwoVertical interior beyond 20% outer-pane band resolves to ReplacePane 0");
                check(topMid2.kind == CompareDropTargetKind::ReplacePane &&
                    bottomMid2.kind == CompareDropTargetKind::ReplacePane,
                    L"TwoVertical top and bottom edges resolve to ReplacePane rather than ExpandEdge");

                // 2-pane (TwoHorizontal): only left/right outer edges expand to ThreeColumns; top/bottom replace.
                SetCompareLayout(CompareLayout::TwoHorizontal);
                const auto left2H = ResolveCompareDropTarget(
                    POINT{canvas.left + static_cast<LONG>(std::max(1.0f, band2 - 4.0f)), midY}, true);
                const auto right2H = ResolveCompareDropTarget(
                    POINT{canvas.right - static_cast<LONG>(std::max(1.0f, band2 - 4.0f)), midY}, true);
                const auto topMid2H = ResolveCompareDropTarget(POINT{midX, canvas.top + 8}, true);
                const auto bottomMid2H = ResolveCompareDropTarget(POINT{midX, canvas.bottom - 8}, true);
                check(left2H.kind == CompareDropTargetKind::ExpandEdge &&
                    left2H.targetLayout == CompareLayout::ThreeColumns && left2H.insertSlot == 0 &&
                    right2H.kind == CompareDropTargetKind::ExpandEdge &&
                    right2H.targetLayout == CompareLayout::ThreeColumns && right2H.insertSlot == 2 &&
                    topMid2H.kind == CompareDropTargetKind::ReplacePane && topMid2H.replacePane == 0 &&
                    bottomMid2H.kind == CompareDropTargetKind::ReplacePane && bottomMid2H.replacePane == 1,
                    L"TwoHorizontal expands on left/right edges only and replaces on top/bottom");

                // Empty visible pane in TwoVertical blocks edge expansion.
                SetCompareLayout(CompareLayout::TwoVertical);
                ClearCompareRoleContent(CompareRole::Compare1);
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRole::Compare1)].visible = false;
                const auto blockedLeft = ResolveCompareDropTarget(
                    POINT{canvas.left + static_cast<LONG>(std::max(1.0f, band2 - 4.0f)), midY}, true);
                const auto blockedRight = ResolveCompareDropTarget(
                    POINT{canvas.right - static_cast<LONG>(std::max(1.0f, band2 - 4.0f)), midY}, true);
                check(blockedLeft.kind == CompareDropTargetKind::ReplacePane && blockedLeft.replacePane == 0 &&
                    blockedRight.kind == CompareDropTargetKind::ReplacePane && blockedRight.replacePane == 1,
                    L"empty visible Compare pane blocks edge expansion and keeps pane replacement");

                // Custom order [Compare1, Original]: CommitCompareEdgeExpandDrop 2->3 preserves existing pane order.
                compareSession_.CommitPaneFilePreview(CompareRoleIndex(CompareRole::Compare1), b, currentImage_, 0u, false);
                compareSession_.ConfigureLayout(CompareLayout::TwoVertical,
                    {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3},
                    {CompareRole::Compare1, CompareRole::Original, CompareRole::Compare2, CompareRole::Compare3});
                check(CommitCompareEdgeExpandDrop(c, right2) &&
                    compareSession_.Layout() == CompareLayout::ThreeColumns &&
                    ComparePaneCount() == 3 &&
                    CompareRoleAtPane(0) == CompareRole::Compare1 &&
                    CompareRoleAtPane(1) == CompareRole::Original &&
                    CompareRoleAtPane(2) == CompareRole::Compare2 &&
                    compareSession_.ActivePane() == 2,
                    L"2->3 right edge expand preserves existing [Compare1, Original] order and inserts Compare2 at slot 2");
                check(pumpUntil([&] {
                        return compareSession_.PaneImage()[CompareRoleIndex(CompareRole::Compare2)] != nullptr;
                    }),
                    L"2->3 right edge expand loads dropped image into Compare2");

                // Compare2 stays loaded but hidden. The next drop must use the unused Compare3 role.
                const auto hiddenCompare2 = compareSession_.PaneImage()[CompareRoleIndex(CompareRole::Compare2)];
                compareSession_.ConfigureLayout(CompareLayout::TwoVertical,
                    {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3},
                    {CompareRole::Compare1, CompareRole::Original, CompareRole::Compare2, CompareRole::Compare3});
                check(CommitCompareEdgeExpandDrop(a, left2) &&
                    compareSession_.Layout() == CompareLayout::ThreeColumns &&
                    ComparePaneCount() == 3 &&
                    CompareRoleAtPane(0) == CompareRole::Compare3 &&
                    CompareRoleAtPane(1) == CompareRole::Compare1 &&
                    CompareRoleAtPane(2) == CompareRole::Original &&
                    compareSession_.ActivePane() == 0 &&
                    compareSession_.PaneImage()[CompareRoleIndex(CompareRole::Compare2)] == hiddenCompare2,
                    L"2->3 left edge preserves loaded hidden Compare2 and inserts unused Compare3");
                check(pumpUntil([&] {
                        return compareSession_.PaneImage()[CompareRoleIndex(CompareRole::Compare3)] != nullptr;
                    }),
                    L"2->3 left edge expand loads dropped image into Compare3");
                compareSession_.ConfigureLayout(CompareLayout::TwoVertical,
                    {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3},
                    {CompareRole::Compare1, CompareRole::Original, CompareRole::Compare2, CompareRole::Compare3});
                const auto fullEdge = ResolveCompareDropTarget(POINT{canvas.left + 4, midY}, true);
                check(fullEdge.kind == CompareDropTargetKind::ReplacePane &&
                    !CommitCompareEdgeExpandDrop(a, left2) &&
                    compareSession_.Layout() == CompareLayout::TwoVertical &&
                    compareSession_.PaneImage()[CompareRoleIndex(CompareRole::Compare2)] == hiddenCompare2,
                    L"an edge drop cannot expand by replacing a loaded hidden role");
                ClearCompareRoleContent(CompareRole::Compare3);

                // 3-pane (ThreeColumns): 20% of outer pane width (canvasW / 3 * 0.20), left/right only -> FourGrid.
                compareSession_.ConfigureLayout(CompareLayout::ThreeColumns,
                    {CompareRole::Compare2, CompareRole::Compare1, CompareRole::Compare3},
                    {CompareRole::Original, CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3});
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRole::Compare2)].visible = false;
                const float band3 = CompareEdgeExpandBandWidth(CompareLayout::ThreeColumns, canvas);
                const float expectedBand3 = std::min((canvasW / 3.0f) * 0.45f,
                    std::max((canvasW / 3.0f) * 0.20f, UiF(28.0f)));
                check(std::fabs(band3 - expectedBand3) < 0.5f && band3 < band2,
                    L"ThreeColumns edge-expand band narrows to 20% of outer third-column width");

                const auto left3 = ResolveCompareDropTarget(
                    POINT{canvas.left + static_cast<LONG>(std::max(1.0f, band3 - 3.0f)), midY}, true);
                const auto right3 = ResolveCompareDropTarget(
                    POINT{canvas.right - static_cast<LONG>(std::max(1.0f, band3 - 3.0f)), midY}, true);
                const auto inner3 = ResolveCompareDropTarget(
                    POINT{canvas.left + static_cast<LONG>(band3 + 12.0f), midY}, true);
                const auto topMid3 = ResolveCompareDropTarget(POINT{midX, canvas.top + 8}, true);
                const auto bottomMid3 = ResolveCompareDropTarget(POINT{midX, canvas.bottom - 8}, true);
                check(left3.kind == CompareDropTargetKind::ExpandEdge &&
                    left3.edgeZone == EdgeCompareDropZone::Left &&
                    left3.targetLayout == CompareLayout::FourGrid &&
                    left3.insertSlot == 0,
                    L"ThreeColumns left outer edge expands to FourGrid at slot 0");
                check(right3.kind == CompareDropTargetKind::ExpandEdge &&
                    right3.edgeZone == EdgeCompareDropZone::Right &&
                    right3.targetLayout == CompareLayout::FourGrid &&
                    right3.insertSlot == 3,
                    L"ThreeColumns right outer edge expands to FourGrid at slot 3");
                check(inner3.kind == CompareDropTargetKind::ReplacePane && inner3.replacePane == 0 &&
                    topMid3.kind == CompareDropTargetKind::ReplacePane && topMid3.replacePane == 1 &&
                    bottomMid3.kind == CompareDropTargetKind::ReplacePane && bottomMid3.replacePane == 1,
                    L"ThreeColumns interior and top/bottom edges resolve to ReplacePane");

                // 3->4 left and right commits.
                check(CommitCompareEdgeExpandDrop(a, left3) &&
                    compareSession_.Layout() == CompareLayout::FourGrid &&
                    ComparePaneCount() == 4 &&
                    CompareRoleAtPane(0) == CompareRole::Compare3 &&
                    CompareRoleAtPane(1) == CompareRole::Original &&
                    CompareRoleAtPane(2) == CompareRole::Compare1 &&
                    CompareRoleAtPane(3) == CompareRole::Compare2 &&
                    compareSession_.ActivePane() == 0,
                    L"3->4 left edge expand inserts Compare3 at FourGrid top-left while preserving order");
                check(pumpUntil([&] {
                        return compareSession_.PaneImage()[CompareRoleIndex(CompareRole::Compare3)] != nullptr;
                    }),
                    L"3->4 left edge expand loads dropped image into Compare3");

                ClearCompareRoleContent(CompareRole::Compare3);
                compareSession_.ConfigureLayout(CompareLayout::ThreeColumns,
                    {CompareRole::Compare2, CompareRole::Compare1, CompareRole::Compare3},
                    {CompareRole::Original, CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3});
                check(CommitCompareEdgeExpandDrop(a, right3) &&
                    compareSession_.Layout() == CompareLayout::FourGrid &&
                    ComparePaneCount() == 4 &&
                    CompareRoleAtPane(0) == CompareRole::Original &&
                    CompareRoleAtPane(1) == CompareRole::Compare1 &&
                    CompareRoleAtPane(2) == CompareRole::Compare2 &&
                    CompareRoleAtPane(3) == CompareRole::Compare3 &&
                    compareSession_.ActivePane() == 3,
                    L"3->4 right edge expand inserts Compare3 at FourGrid bottom-right");
                check(pumpUntil([&] {
                        return compareSession_.PaneImage()[CompareRoleIndex(CompareRole::Compare3)] != nullptr;
                    }),
                    L"3->4 right edge expand loads dropped image into Compare3");

                // 4-pane (FourGrid): edge expansion disabled; outer edges resolve to ReplacePane.
                const float band4 = CompareEdgeExpandBandWidth(CompareLayout::FourGrid, canvas);
                const auto left4 = ResolveCompareDropTarget(POINT{canvas.left + 4, canvas.top + 8}, true);
                const auto right4 = ResolveCompareDropTarget(POINT{canvas.right - 4, canvas.bottom - 8}, true);
                check(band4 == 0.0f &&
                    left4.kind == CompareDropTargetKind::ReplacePane && left4.replacePane == 0 &&
                    right4.kind == CompareDropTargetKind::ReplacePane && right4.replacePane == 3,
                    L"FourGrid disables edge expansion and resolves outer edges to ReplacePane");

                // Verify ComparePaneReplaceOverlayRect stays bounded to the rendered pane image rect, and drag leave clears preview.
                const std::size_t pane0Storage = CompareStorageIndexForPane(0);
                ID2D1Bitmap* previousPane0Bmp = compareSession_.PaneBitmap()[pane0Storage];
                compareSession_.PaneBitmap()[pane0Storage] = bitmap_;
                const D2D1_RECT_F pane0Rect = ComparePaneRects()[0];
                const D2D1_RECT_F pane0Image = ComparePaneDestination(
                    *compareSession_.PaneImage()[pane0Storage], pane0Rect, 0);
                const D2D1_RECT_F pane0Overlay = ComparePaneReplaceOverlayRect(0);
                check(pane0Overlay.right > pane0Overlay.left && pane0Overlay.bottom > pane0Overlay.top &&
                    pane0Overlay.left >= std::max(pane0Image.left, pane0Rect.left) - 0.5f &&
                    pane0Overlay.top >= std::max(pane0Image.top, pane0Rect.top) - 0.5f &&
                    pane0Overlay.right <= std::min(pane0Image.right, pane0Rect.right) + 0.5f &&
                    pane0Overlay.bottom <= std::min(pane0Image.bottom, pane0Rect.bottom) + 0.5f,
                    L"Compare replace overlay rect stays strictly bounded to loaded pane image rect");
                compareSession_.PaneBitmap()[pane0Storage] = previousPane0Bmp;

                SetCompareDropPreviewTarget(left4);
                check(compareDropPreviewTarget_.kind == CompareDropTargetKind::ReplacePane &&
                    compareDropPreviewTarget_.replacePane == 0,
                    L"SetCompareDropPreviewTarget tracks active ReplacePane preview");
                HandleOleDragLeave();
                check(compareDropPreviewTarget_.kind == CompareDropTargetKind::None &&
                    !compareDropPreviewAnimating_,
                    L"HandleOleDragLeave resets Compare drop preview state");
                StopEdgeComparePreviewAnimation();
                ClearComparePanes();
            }

            // Verify Compare thumbnail view flags images currently displayed in other Compare panes.
            {
                normal();
                compare();
                const auto pumpUntil = [&](const auto& ready) {
                    const ULONGLONG startedAt = GetTickCount64();
                    while (!ready() && GetTickCount64() - startedAt < 5000u) {
                        MSG msg{};
                        while (PeekMessageW(&msg, nullptr, 0u, 0u, PM_REMOVE)) {
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                        }
                        Sleep(5u);
                    }
                    return ready();
                };
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = false;
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].visible = true;
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].closing = false;
                compareEmptyPickerCandidateCacheDirty_.fill(true);
                const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
                const auto& indices = CompareEmptyPickerCandidateIndices(1);
                const bool includesOriginal = std::any_of(indices.begin(), indices.end(), [&](std::size_t idx) {
                    return idx < sourceFiles.size() && SamePath(sourceFiles[idx], a);
                });
                check(includesOriginal &&
                    OtherComparePaneForDisplayedPath(1, a) == 0 &&
                    OtherComparePaneForDisplayedPath(0, a) == -1,
                    L"Compare thumbnail browser detects images actively displayed in sibling Compare panes");
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = true;
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].closing = false;
                check(OtherComparePaneForDisplayedPath(1, a) == -1,
                    L"Compare thumbnail browser clears sibling display flag when sibling pane is also in thumbnail mode");
            }

            // Verify updated Compare toolbar buttons: "同步", "跟随", icon-only candidate strip, and SingleFlip button before TwoVertical.
            {
                normal();
                compare();
                const auto pumpUntil = [&](const auto& ready) {
                    const ULONGLONG startedAt = GetTickCount64();
                    while (!ready() && GetTickCount64() - startedAt < 5000u) {
                        MSG msg{};
                        while (PeekMessageW(&msg, nullptr, 0u, 0u, PM_REMOVE)) {
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                        }
                        Sleep(5u);
                    }
                    return ready();
                };
                LayoutToolbarButtons();
                wchar_t syncText[64]{};
                wchar_t followText[64]{};
                wchar_t stripText[64]{};
                GetWindowTextW(compareSyncButton_, syncText, static_cast<int>(std::size(syncText)));
                GetWindowTextW(compareFollowButton_, followText, static_cast<int>(std::size(followText)));
                GetWindowTextW(compareCandidateStripButton_, stripText, static_cast<int>(std::size(stripText)));
                RECT singleFlipRc{}, twoVertRc{};
                GetWindowRect(compareLayoutSingleFlipButton_, &singleFlipRc);
                GetWindowRect(compareLayoutTwoVerticalButton_, &twoVertRc);
                const bool syncBeforeToggle = compareSession_.SyncOperations();
                SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(kButtonCompareSync, BN_CLICKED),
                    reinterpret_cast<LPARAM>(compareSyncButton_));
                const bool syncAfterToggle = compareSession_.SyncOperations();
                const bool followBeforeToggle = compareSession_.FollowNavigation();
                SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(kButtonCompareFollow, BN_CLICKED),
                    reinterpret_cast<LPARAM>(compareFollowButton_));
                const bool followAfterToggle = compareSession_.FollowNavigation();
                check(std::wstring(syncText) == L"同步" &&
                    std::wstring(followText) == L"跟随" &&
                    std::wstring(stripText).empty() &&
                    singleFlipRc.right <= twoVertRc.left &&
                    syncAfterToggle == !syncBeforeToggle &&
                    followAfterToggle == !followBeforeToggle,
                    L"Compare toolbar renders clean Sync/Follow/icon buttons and SingleFlip sits left of TwoVertical");
                compareSession_.SetSyncOperations(true);
                compareSession_.SetFollowNavigation(true);
            }

            // Verify Compare SingleFlip auto-opens candidate strip, routes real Left/Right keys within Compare items, locks zoom/pan, and ignores FollowNavigation.
            {
                normal();
                compare();
                const auto pumpUntil = [&](const auto& ready) {
                    const ULONGLONG startedAt = GetTickCount64();
                    while (!ready() && GetTickCount64() - startedAt < 5000u) {
                        MSG msg{};
                        while (PeekMessageW(&msg, nullptr, 0u, 0u, PM_REMOVE)) {
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                        }
                        Sleep(5u);
                    }
                    return ready();
                };
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = false;
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].visible = false;
                compareCandidateStripOpen_ = false;
                compareCandidateStripCollapsed_ = false;
                compareSession_.CommitPaneFilePreview(CompareRoleIndex(CompareRole::Compare2), c, currentImage_, 0u, false);
                compareSession_.ConfigureCandidatePool({a, b, c});
                compareSession_.SetSyncOperations(false);
                compareSession_.SetFollowNavigation(false);
                compareSession_.SetActivePane(0);
                ResetCompareTransforms();
                SendMessageW(hwnd_, WM_COMMAND, MAKEWPARAM(kCompareLayoutSingleFlip, BN_CLICKED),
                    reinterpret_cast<LPARAM>(compareLayoutSingleFlipButton_));
                check(compareSession_.Layout() == CompareLayout::SingleFlip && ComparePaneCount() == 1 &&
                    compareCandidateStripOpen_ && !compareCandidateStripCollapsed_ && GetFocus() == hwnd_,
                    L"SingleFlip activates single-pane full-canvas view, auto-opens candidate strip, and focuses canvas");
                const auto singleVisible = CompareVisibleStorageIndices();
                compareSession_.ApplyZoom(CompareStorageIndexForPane(0), 2.4f, 0.30f, 0.60f, 2.4f,
                    singleVisible.first, singleVisible.second);
                key(hwnd_, VK_RIGHT);
                const std::size_t flippedIdx = CompareStorageIndexForPane(0);
                check(SamePath(compareSession_.PanePath()[flippedIdx], b) &&
                    std::fabs(compareSession_.ZoomFactor()[flippedIdx] - 2.4f) < 0.001f &&
                    std::fabs(compareSession_.CenterU()[flippedIdx] - 0.30f) < 0.001f &&
                    std::fabs(compareSession_.CenterV()[flippedIdx] - 0.60f) < 0.001f,
                    L"SingleFlip switches forward on real VK_RIGHT key while keeping zoom and pan locked even when Sync=off and Follow=off");
                key(hwnd_, VK_RIGHT);
                check(SamePath(compareSession_.PanePath()[CompareStorageIndexForPane(0)], c),
                    L"SingleFlip advances to third Compare session item on VK_RIGHT");
                key(hwnd_, VK_LEFT);
                check(SamePath(compareSession_.PanePath()[CompareStorageIndexForPane(0)], b),
                    L"SingleFlip returns to second Compare session item on real VK_LEFT key");
                key(hwnd_, VK_RIGHT);
                key(hwnd_, VK_RIGHT);
                check(SamePath(compareSession_.PanePath()[CompareStorageIndexForPane(0)], a),
                    L"SingleFlip wraps cleanly within Compare session items without entering external folder items");
                ClearComparePanes();
                ResetCompareTransforms();
            }

            // Verify Compare double-click / ToggleCompareFitAndActual runs smooth zoom/restore animation when uiAnimations is enabled.
            {
                normal();
                compare();
                const auto pumpUntil = [&](const auto& ready) {
                    const ULONGLONG startedAt = GetTickCount64();
                    while (!ready() && GetTickCount64() - startedAt < 5000u) {
                        MSG msg{};
                        while (PeekMessageW(&msg, nullptr, 0u, 0u, PM_REMOVE)) {
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                        }
                        Sleep(5u);
                    }
                    return ready();
                };
                ResetCompareTransforms();
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = false;
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].visible = false;
                const std::size_t idx0 = CompareStorageIndexForPane(0);
                compareSession_.SetPaneView(idx0, 2.5f, 0.30f, 0.70f);
                settings_.uiAnimations = true;
                ToggleCompareFitAndActual(0);
                const bool startedAnim = compareZoomAnimating_;
                AdvanceSmoothZoom();
                FinishSmoothZoomImmediately();
                const bool settledAnim = !compareZoomAnimating_ &&
                    std::fabs(compareSession_.ZoomFactor()[idx0] - 1.0f) < 0.001f &&
                    std::fabs(compareSession_.CenterU()[idx0] - 0.5f) < 0.001f &&
                    std::fabs(compareSession_.CenterV()[idx0] - 0.5f) < 0.001f;
                settings_.uiAnimations = false;
                check(startedAnim && settledAnim,
                    L"Compare double-click restore/fit runs smooth zoom animation and settles cleanly to Fit");
                ClearComparePanes();
                ResetCompareTransforms();
            }

            // Verify replacing pane C with a 2K 1:1 image after zooming / 1:1 toggle on 4K 1:1 panes matches peer zoomFactor (no 50% shrink).
            {
                normal();
                compare();
                const auto pumpUntil = [&](const auto& ready) {
                    const ULONGLONG startedAt = GetTickCount64();
                    while (!ready() && GetTickCount64() - startedAt < 5000u) {
                        MSG msg{};
                        while (PeekMessageW(&msg, nullptr, 0u, 0u, PM_REMOVE)) {
                            TranslateMessage(&msg);
                            DispatchMessageW(&msg);
                        }
                        Sleep(5u);
                    }
                    return ready();
                };
                ResetCompareTransforms();
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(0))].visible = false;
                compareThumbnailBrowserStates_[CompareRoleIndex(CompareRoleAtPane(1))].visible = false;
                compareSession_.ConfigureLayout(CompareLayout::ThreeColumns,
                    {CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3},
                    {CompareRole::Original, CompareRole::Compare1, CompareRole::Compare2, CompareRole::Compare3});
                compareSession_.SetSyncOperations(true);
                auto img4kA = std::make_shared<DecodedImage>();
                img4kA->width = 4096u; img4kA->height = 4096u;
                img4kA->sourceWidth = 4096u; img4kA->sourceHeight = 4096u;
                auto img4kB = std::make_shared<DecodedImage>();
                img4kB->width = 4096u; img4kB->height = 4096u;
                img4kB->sourceWidth = 4096u; img4kB->sourceHeight = 4096u;
                auto img2kC = std::make_shared<DecodedImage>();
                img2kC->width = 2048u; img2kC->height = 2048u;
                img2kC->sourceWidth = 2048u; img2kC->sourceHeight = 2048u;
                compareSession_.CommitPaneFilePreview(CompareRoleIndex(CompareRole::Original), a, img4kA, 0u, false);
                compareSession_.CommitPaneFilePreview(CompareRoleIndex(CompareRole::Compare1), b, img4kB, 0u, false);
                compareSession_.CommitPaneFilePreview(CompareRoleIndex(CompareRole::Compare2), c, img2kC, 0u, false);
                ToggleCompareFitAndActual(0);
                const float zoomA = compareSession_.ZoomFactor()[CompareRoleIndex(CompareRole::Original)];
                const float zoomB = compareSession_.ZoomFactor()[CompareRoleIndex(CompareRole::Compare1)];
                const float zoomC = compareSession_.ZoomFactor()[CompareRoleIndex(CompareRole::Compare2)];
                check(std::fabs(zoomA - zoomB) < 0.001f && std::fabs(zoomA - zoomC) < 0.001f && zoomA > 1.0f,
                    L"1:1 sync between 4K and 2K 1:1 panes uses uniform zoom factor without 50% shrink");
                // Also verify replacing empty C while zoomed syncs C to peer zoomFactor.
                compareSession_.ClearPaneBusinessState(CompareRoleIndex(CompareRole::Compare2));
                compareSession_.CommitLoadedPane(CompareRoleIndex(CompareRole::Compare2), img2kC,
                    FileImageLoadSource(c), FileIdentityRecord{});
                const auto vis = CompareVisibleStorageIndices();
                check(compareSession_.SyncPaneViewFromPeer(CompareRoleIndex(CompareRole::Compare2),
                        vis.first, vis.second, CompareRoleIndex(CompareRole::Original)) &&
                    std::fabs(compareSession_.ZoomFactor()[CompareRoleIndex(CompareRole::Compare2)] - zoomA) < 0.001f,
                    L"Replacing pane C with 2K image inherits active peer zoom factor seamlessly");
                ClearComparePanes();
                ResetCompareTransforms();
            }

            // Verify shooting parameter helper and Compare creation HH:MM helper.
            {
                SYSTEMTIME local{};
                local.wYear = 2026; local.wMonth = 12; local.wDay = 6;
                local.wHour = 9; local.wMinute = 5; local.wSecond = 0;
                FILETIME localFt{}, utcFt{};
                const bool timeOk = SystemTimeToFileTime(&local, &localFt) &&
                    LocalFileTimeToFileTime(&localFt, &utcFt);
                check(!HasRecordedShootingInfoText(L"此文件未记录拍摄参数") &&
                    !HasRecordedShootingInfoText(L"无法读取拍摄参数") &&
                    !HasRecordedShootingInfoText(L"") &&
                    HasRecordedShootingInfoText(L"机身 Sony ILCE-7M4") &&
                    timeOk && FormatCreationHourMinute(utcFt, true) == L"12/06 09:05" &&
                    FormatCreationHourMinute(utcFt, false).empty(),
                    L"Shooting info missing marker hides section and FormatCreationHourMinute formats MM/DD HH:MM");
            }
        }
        {
            normal();
            normalThumbnailBrowserState_.visible = false;
            const auto savedImage = currentImage_;
            const bool savedMatches = currentImageMatchesSource_;
            const auto savedNormalImage = std::make_shared<DecodedImage>();
            savedNormalImage->width = 1200u; savedNormalImage->height = 900u;
            savedNormalImage->sourceWidth = 1200u; savedNormalImage->sourceHeight = 900u;
            savedNormalImage->srgbPixels.assign(1200u * 900u * 4u, 255u);
            currentImage_ = savedNormalImage;
            currentImageMatchesSource_ = true;
            normalViewLockActive_ = false;
            fitMode_ = false;
            actualZoom_ = zoomTarget_ = 1.75f;
            panX_ = 60.0f; panY_ = -40.0f;
            key(hwnd_, 'L');
            const float expectedU = normalViewLockedCenterU_;
            const float expectedV = normalViewLockedCenterV_;
            check(normalViewLockActive_ && std::fabs(normalViewLockedDisplayScale_ - 1.75f) < 0.01f &&
                std::fabs(expectedU - 0.5f) > 0.01f && std::fabs(expectedV - 0.5f) > 0.01f,
                L"L shortcut activates normal zoom lock at current display scale and center UV");

            auto proxyB = std::make_shared<DecodedImage>();
            proxyB->width = 1000u; proxyB->height = 800u;
            proxyB->sourceWidth = 2000u; proxyB->sourceHeight = 1600u;
            proxyB->displayProxy = true;
            proxyB->srgbPixels.assign(1000u * 800u * 4u, 255u);
            ResetViewForNewImage(false);
            currentImage_ = proxyB;
            currentImageMatchesSource_ = true;
            ApplyConfiguredInitialView();
            const float appliedScaleB = (ViewportImageSize().cx * actualZoom_) /
                static_cast<float>(CurrentNormalOutputDimensions().first);
            const float actualUB = 0.5f - panX_ / (ViewportImageSize().cx * actualZoom_);
            const float actualVB = 0.5f - panY_ / (ViewportImageSize().cy * actualZoom_);
            check(!fitMode_ && panX_ != 0.0f && panY_ != 0.0f &&
                std::fabs(appliedScaleB - 1.75f) < 0.01f &&
                std::fabs(actualUB - expectedU) < 0.01f &&
                std::fabs(actualVB - expectedV) < 0.01f,
                L"Switching to a display-proxy image preserves locked 175% display scale and off-center UV");

            ResetViewForNewImage(true);
            FinalizeDeferredBrowseView();
            check(fitMode_ && std::fabs(normalViewLockedDisplayScale_ - 1.75f) < 0.01f,
                L"Fast-browse Fit does not overwrite locked display scale");

            ResetViewForNewImage(false);
            currentImage_ = proxyB;
            currentImageMatchesSource_ = true;
            ApplyConfiguredInitialView();
            const float restoredScale = (ViewportImageSize().cx * actualZoom_) /
                static_cast<float>(CurrentNormalOutputDimensions().first);
            check(!fitMode_ && std::fabs(restoredScale - 1.75f) < 0.01f,
                L"Normal browse after fast-browse restores locked 175% display scale");

            // Simulate manual wheel zoom while lock is active and verify immediate sync + preservation on next switch.
            {
                const bool savedCapture = controlledInputCapture_;
                controlledInputCapture_ = false;
                StartSmoothZoom(WHEEL_DELTA, ViewportCenterPoint());
                FinishSmoothZoomImmediately();
                controlledInputCapture_ = savedCapture;
            }
            const float expectedManualScale = (ViewportImageSize().cx * actualZoom_) /
                static_cast<float>(CurrentNormalOutputDimensions().first);
            check(std::fabs(normalViewLockedDisplayScale_ - expectedManualScale) < 0.01f &&
                expectedManualScale > 1.75f,
                L"Manual zoom while locked updates locked display scale immediately");
            ResetViewForNewImage(false);
            currentImage_ = savedNormalImage;
            currentImageMatchesSource_ = true;
            ApplyConfiguredInitialView();
            check(!fitMode_ && std::fabs(normalViewLockedDisplayScale_ - expectedManualScale) < 0.01f &&
                std::fabs(actualZoom_ - expectedManualScale) < 0.01f,
                L"Updated manual zoom scale is preserved when switching images");

            // Cheap-thumbnail fast-feedback followed by real foreground decode restores locked scale.
            {
                const bool savedFastNav = navigationState_.fast;
                const bool savedFastFeedback = currentPresentationIsFastFeedback_;
                const auto fastThumb = std::make_shared<DecodedImage>(*savedNormalImage);
                fastThumb->displayProxy = true;
                fastThumb->firstFrameOnly = true;
                currentImage_ = fastThumb;
                currentImageMatchesSource_ = true;
                currentPresentationIsFastFeedback_ = true;
                normalViewLockSuspendedByFastBrowse_ = true;
                navigationState_.fast = false;
                fitMode_ = true;
                actualZoom_ = zoomTarget_ = 1.0f;
                auto fgReal = std::make_unique<AsyncLoadResult>();
                fgReal->generation = imageLoad_.CurrentGeneration();
                fgReal->contentRevision = contentMutationRevision_;
                fgReal->path = a;
                fgReal->identity = QueryFileIdentity(a, fasticc::FileIdentityQuerySite::Ui);
                fgReal->result = S_OK;
                fgReal->image = savedNormalImage;
                fgReal->foregroundPreview = true;
                fgReal->ticket = viewerPipeline_.Begin(
                    fasticc::ViewerPipelineLane::Foreground,
                    ToLower(std::filesystem::path(a).lexically_normal().wstring()));
                const bool committed = CommitZoomDetailUpgradeAtomic(std::move(fgReal));
                const float upgradedScale = (ViewportImageSize().cx * actualZoom_) /
                    static_cast<float>(CurrentNormalOutputDimensions().first);
                check(committed && !fitMode_ && !normalViewLockSuspendedByFastBrowse_ &&
                    std::fabs(upgradedScale - expectedManualScale) < 0.01f,
                    L"Real foreground decode after cheap thumbnail restores locked display scale");
                currentPresentationIsFastFeedback_ = savedFastFeedback;
                navigationState_.fast = savedFastNav;
            }

            // Thumbnail browser and Compare mode ignore L toggle.
            normalThumbnailBrowserState_.visible = true;
            key(hwnd_, 'L');
            check(normalViewLockActive_, L"Thumbnail browser ignores L zoom lock toggle");
            normalThumbnailBrowserState_.visible = false;
            compare();
            key(hwnd_, 'L');
            check(normalViewLockActive_, L"Compare mode ignores L zoom lock toggle");
            normal();
            normalThumbnailBrowserState_.visible = false;
            currentImage_ = savedNormalImage;
            currentImageMatchesSource_ = true;

            check(HandleNormalCommand(kContextToggleViewLock, 0u) && !normalViewLockActive_,
                L"Context menu command unlocks normal zoom lock");
            ResetViewForNewImage(false);
            ApplyConfiguredInitialView();
            check(fitMode_, L"After unlocking, switching image returns to default Fit");

            // Re-lock and verify bottom-left Lucide lock pill renders and click-to-unlock works even with fileDetailsHidden_.
            const bool savedFileDetailsHidden = fileDetailsHidden_;
            fileDetailsHidden_ = true;
            key(hwnd_, 'L');
            InvalidateNormalViewLockPillArea();
            UpdateWindow(hwnd_);
            const bool pillLaidOut = normalViewLockPillRect_.right > normalViewLockPillRect_.left &&
                normalViewLockPillRect_.bottom > normalViewLockPillRect_.top;
            const int pillClickX = static_cast<int>((normalViewLockPillRect_.left + normalViewLockPillRect_.right) * 0.5f);
            const int pillClickY = static_cast<int>((normalViewLockPillRect_.top + normalViewLockPillRect_.bottom) * 0.5f);
            check(normalViewLockActive_ && pillLaidOut &&
                NormalViewLockPillContainsPoint(pillClickX, pillClickY) &&
                HandleNormalViewLockPillClick(pillClickX, pillClickY) && !normalViewLockActive_,
                L"Bottom-left lock pill remains visible when fileDetailsHidden_ is true and click unlocks");
            fileDetailsHidden_ = savedFileDetailsHidden;

            normalViewLockActive_ = false;
            normalViewLockPillRect_ = D2D1::RectF();
            normalViewLockPillHovered_ = false;
            currentImage_ = savedImage;
            currentImageMatchesSource_ = savedMatches;
        }
        {
            normal();
            auto expected = QueryFileIdentity(a, fasticc::FileIdentityQuerySite::Ui);
            check(expected.valid, L"startup preview identity regression has a real source");
            ++expected.fileSize;
            auto stalePreview = std::make_shared<DecodedImage>();
            stalePreview->width = 240u; stalePreview->height = 160u;
            stalePreview->srgbPixels.assign(240u * 160u * 4u, 255u);
            stalePreview->displayProxy = true;
            CommitPredecodedInitialImage(a, stalePreview, &expected);
            check(currentImage_ != stalePreview,
                L"startup embedded preview cannot commit after the source version changes");
        }
        // Restore the thumbnail owner before the outer harness checks the real
        // debounce interval; the added mode cases intentionally left that wall.
        normal();
        SetWindowTextW(thumbnailSearchEdit_, L"late draft");
        key(thumbnailSearchEdit_, VK_ESCAPE);
        check(thumbnailSearchDraftQuery_.empty() && !thumbnailSearchDebounceArmed_ &&
            ThumbnailInputActive(), L"final thumbnail owner and retired draft survive the added mode cases");
        settings_ = originalSettings;
        controlledInputCapture_ = false;
        pdfRuntime_.ExitDocumentSession();
        folderBrowse_.CancelScanAuthority(); CancelThumbnailSearchDebounce();
        dirty_ = false;
        fasticc::AppendDiagnosticLog(L"INPUT_TEST", L"COMPLETE checks=" + std::to_wstring(checks) + L" failures=" + std::to_wstring(failures));
        return failures;
    }
