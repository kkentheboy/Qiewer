// ViewerApp integration only. FolderBrowseRuntime retains scan/order ownership.
    void RebuildNavigationIndex() {
        std::unordered_map<LogicalPathKey, std::size_t> index;
        index.reserve(files_.size());
        for (std::size_t i = 0; i < files_.size(); ++i) index.emplace(LogicalCacheKey(files_[i]), i);
        folderBrowse_.ReplaceNavigationIndex(std::move(index));
    }

    bool RawJpegGroupNavigationActive() const noexcept {
        return settings_.rawJpegGroupBrowse && workspaceMode_ == WorkspaceMode::Normal &&
            !files_.empty() && currentIndex_ < files_.size() &&
            folderBrowse_.RawJpegGroupProjectionUsable();
    }

    bool IsRawJpegGroupRepresentative(std::size_t index) const {
        const auto preferred = folderBrowse_.PreferredRawJpegMember(index);
        return !preferred || *preferred == index;
    }

    std::optional<std::size_t> RawJpegGroupLocalNeighbour(
        std::size_t currentIndex, int direction) const {
        if (!RawJpegGroupNavigationActive() || direction == 0 || currentIndex >= files_.size()) {
            return std::nullopt;
        }
        // The complete scan projection is the only source available without
        // Explorer order. Resolve one group at a time and cycle within the
        // committed local file list while skipping non-2D entries.
        std::size_t probe = currentIndex;
        for (std::size_t attempts = 0u; attempts < files_.size(); ++attempts) {
            const auto next = folderBrowse_.ResolveGroupStep(probe, direction);
            if (!next) return std::nullopt;
            const auto currentOther = folderBrowse_.OtherMember(currentIndex);
            if (*next == currentIndex || (currentOther && *next == *currentOther)) return currentIndex;
            probe = *next;
            if (probe < files_.size() && BrowseContentKindForPath(files_[probe]) == BrowseContentKind::Image2D) {
                return probe;
            }
        }
        return std::nullopt;
    }

    std::optional<std::size_t> RawJpegGroupNeighbour(
        std::size_t currentIndex, int direction) const {
        if (!RawJpegGroupNavigationActive() || direction == 0 || currentIndex >= files_.size()) {
            return std::nullopt;
        }

        const auto& window = folderBrowse_.OrderWindow();
        if (!window.usable()) {
            return RawJpegGroupLocalNeighbour(currentIndex, direction);
        }
        // A retained bounded order is only authoritative while its source
        // window is alive.  This const adapter leaves retirement to the
        // existing ExplorerNeighbourPath/order fallback, then local grouping
        // can continue without borrowing a stale view.
        if (!IsWindow(reinterpret_cast<HWND>(window.sourceWindowHandle))) {
            return std::nullopt;
        }

        std::vector<std::size_t> orderedIndices;
        orderedIndices.reserve(window.items.size());
        for (const auto& item : window.items) {
            if (!item.regularFile || BrowseContentKindForPath(item.displayPath) != BrowseContentKind::Image2D) continue;
            const auto index = folderBrowse_.FindNavigationIndex(item.logicalPathKey);
            if (!index || *index >= files_.size() || LogicalCacheKey(files_[*index]) != item.logicalPathKey) continue;
            orderedIndices.push_back(*index);
        }
        const auto target = folderBrowse_.ResolveGroupStepInOrder(
            currentIndex, direction, orderedIndices, false);
        if (!target || *target >= files_.size() ||
            BrowseContentKindForPath(files_[*target]) != BrowseContentKind::Image2D) {
            return std::nullopt;
        }
        return target;
    }

    std::optional<std::size_t> NavigationIndexForPath(const std::wstring& path) {
        const auto key = LogicalCacheKey(path);
        auto index = folderBrowse_.FindNavigationIndex(key);
        if (index && *index < files_.size() && LogicalCacheKey(files_[*index]) == key) return index;
        RebuildNavigationIndex();
        return folderBrowse_.FindNavigationIndex(key);
    }

    void RetireInitialPathForBrowseHandoff() {
        folderBrowse_.NextInitialPathGeneration();
        folderBrowse_.CancelInitialPathAuthority();
        CancelInitialPathResolveFeedback();
    }

    bool TryNavigateToBrowseMember(const std::wstring& path) {
        if (workspaceMode_ != WorkspaceMode::Normal ||
            !CanReplaceCurrentSource() ||
            !CurrentOperationGate().CanNavigate().allowed || CurrentFileUsesStandaloneViewer() ||
            BrowseContentKindForPath(path) != BrowseContentKind::Image2D ||
            (!folderBrowse_.HasExplicitInputSource() &&
                folderBrowse_.CompleteFolderProjectionPolicy() == fasticc::PathCasePolicy::Unknown)) return false;
        const auto index = NavigationIndexForPath(path);
        if (!index || *index >= files_.size() || *index == currentIndex_) return false;
        RetireInitialPathForBrowseHandoff();
        NavigateTo(*index, true);
        return true;
    }

    void QueueVerifiedBrowseReconcile(const std::wstring& target, fasticc::PathCasePolicy policy) {
        const auto generation = folderBrowse_.NextScanGeneration();
        folderBrowse_.SetCompleteFolderProjection(policy);
        folderBrowse_.SetLiveFolderReconcile(generation);
        folderBrowse_.SetPendingFolderPath(target);
        QueueFolderScan(target, generation, false, false, std::nullopt, true);
        if (!folderBrowse_.FolderScanPending()) RetireExplorerOrderPending();
    }

    void UpsertPublishedBrowsePath(const std::wstring& path, const FileIdentityRecord& identity,
                                  fasticc::PathCasePolicy policy, bool newMember) {
        const auto key = LogicalCacheKey(path);
        fasticc::FolderFileFingerprint fingerprint;
        fingerprint.path = path;
        fingerprint.logicalPathKey = key;
        fingerprint.identity = identity;
        fingerprint.identity.logicalPathKey = key;
        fingerprint.fileSize = identity.fileSize;
        fingerprint.modified = (static_cast<std::uint64_t>(identity.lastWrite.dwHighDateTime) << 32u) |
            identity.lastWrite.dwLowDateTime;
        fingerprint.created = (static_cast<std::uint64_t>(identity.creationTime.dwHighDateTime) << 32u) |
            identity.creationTime.dwLowDateTime;
        folderBrowse_.UpsertFolderFingerprint(key, std::move(fingerprint));
        if (newMember) {
            fasticc::PhotoAsset asset;
            asset.displayPath = path;
            asset.displayKey = key;
            asset.casePolicy = policy;
            photoAssets_.push_back(std::move(asset));
        }
    }

    bool ApplyVerifiedBrowseChange(
        const std::wstring& anchor, const std::vector<std::wstring>& removed,
        const std::vector<std::pair<std::wstring, FileIdentityRecord>>& published,
        const std::wstring& target) {
        const auto policy = folderBrowse_.CompleteFolderProjectionPolicy();
        if (policy == fasticc::PathCasePolicy::Unknown || folderBrowse_.HasExplicitInputSource() ||
            folderBrowse_.InitialPathResolvePending() || workspaceMode_ != WorkspaceMode::Normal ||
            shuttingDown_.load() || anchor.empty() || target.empty()) return false;

        const auto anchorIndex = NavigationIndexForPath(anchor);
        if (!anchorIndex || *anchorIndex >= files_.size()) return false;
        const auto directoryKey = LogicalCacheKey(std::filesystem::path(anchor).parent_path().wstring());
        const auto inFolder = [&](const std::wstring& path) {
            return !path.empty() && !IsRawExtension(path) &&
                LogicalCacheKey(std::filesystem::path(path).parent_path().wstring()) == directoryKey;
        };
        std::unordered_set<LogicalPathKey> removedKeys;
        std::unordered_set<LogicalPathKey> affectedStems;
        for (const auto& path : removed) {
            if (!inFolder(path)) return false;
            removedKeys.insert(LogicalCacheKey(path));
            affectedStems.insert(ThumbnailAssetKey(path));
        }
        std::vector<std::wstring> additions;
        bool targetPublished = false;
        const auto targetKey = LogicalCacheKey(target);
        for (const auto& [path, identity] : published) {
            const auto key = LogicalCacheKey(path);
            if (!inFolder(path) || key.empty() || !identity.valid || removedKeys.count(key) != 0u ||
                (!identity.logicalPathKey.empty() && identity.logicalPathKey != key)) return false;
            affectedStems.insert(ThumbnailAssetKey(path));
            if (!folderBrowse_.FindNavigationIndex(key)) additions.push_back(path);
            if (key == targetKey) targetPublished = true;
        }
        const auto existingTarget = folderBrowse_.FindNavigationIndex(targetKey);
        if (targetKey.empty() || removedKeys.count(targetKey) != 0u ||
            (!targetPublished && (!existingTarget || !CachedFolderIdentity(target).valid))) return false;
        if (std::any_of(files_.begin(), files_.end(), [&](const std::wstring& path) {
                return IsRawExtension(path) && affectedStems.count(ThumbnailAssetKey(path)) != 0u;
            })) return false;

        std::vector<std::wstring> paths;
        std::vector<std::uint8_t> sequenceFlags;
        paths.reserve(files_.size() + additions.size());
        sequenceFlags.reserve(paths.capacity());
        std::optional<std::size_t> targetIndex;
        const auto append = [&](const std::wstring& path, const LogicalPathKey& key, bool sequenceCandidate) {
            if (key == targetKey) targetIndex = paths.size();
            paths.push_back(path);
            sequenceFlags.push_back(sequenceCandidate ? 1u : 0u);
        };
        for (std::size_t i = 0u; i < files_.size(); ++i) {
            const auto key = LogicalCacheKey(files_[i]);
            if (removedKeys.count(key) == 0u)
                append(files_[i], key, sequenceSession_.CandidateAvailable(i));
            if (i == *anchorIndex) {
                for (const auto& path : additions) append(path, LogicalCacheKey(path), false);
            }
        }
        if (!targetIndex) return false;
        for (const auto& key : removedKeys) folderBrowse_.EraseFolderFingerprint(key);
        photoAssets_.erase(std::remove_if(photoAssets_.begin(), photoAssets_.end(),
            [&](const fasticc::PhotoAsset& asset) { return removedKeys.count(asset.displayKey) != 0u; }),
            photoAssets_.end());
        for (const auto& [path, identity] : published)
            UpsertPublishedBrowsePath(path, identity, policy, !folderBrowse_.FindNavigationIndex(LogicalCacheKey(path)));
        files_ = std::move(paths);
        currentIndex_ = *targetIndex;
        RebuildNavigationIndex();
        if (settings_.rawJpegGroupBrowse)
            folderBrowse_.RebuildRawJpegGroupProjection(files_, policy, true, false, false);
        sequenceSession_.SetCandidateFlags(std::move(sequenceFlags), files_.size());
        InvalidateNormalThumbnailBrowserCandidateCache();
        PruneThumbnailInputSelection();
        QueueVerifiedBrowseReconcile(target, policy);
        return true;
    }

    bool HasPendingNavigationSteps() const noexcept {
        return !pendingNavigationIntent_.Empty() &&
            pendingNavigationIntent_.generation != 0u &&
            pendingNavigationIntent_.generation == folderBrowse_.CurrentScanGeneration();
    }

    bool ShouldDeferGroupedNavigation() const noexcept {
        if (!settings_.rawJpegGroupBrowse ||
            workspaceMode_ != WorkspaceMode::Normal ||
            folderBrowse_.HasExplicitInputSource() ||
            folderBrowse_.RawJpegGroupProjectionUsable() ||
            !InitialFolderScanOutstanding() ||
            folderBrowse_.IsLiveFolderReconcile()) {
            return false;
        }
        if (folderBrowse_.DeferredFolderScanGeneration() == 0u &&
            folderBrowse_.PendingScanKind() != fasticc::FolderBrowseRuntime::ScanKind::Ordinary) {
            return false;
        }

        // Only allow physical-index fallback when enumeration truly exceeded
        // the directory index cap.
        return folderBrowse_.CurrentEnumerationState() !=
            fasticc::FolderEnumerationState::Truncated;
    }

    void FinalizePendingNavigationAfterScanFailure(
        const wchar_t* reason, bool notifyUserIfUnbrowsable) {
        if (!HasPendingNavigationSteps()) return;
        if (files_.size() > 1u) {
            if (fasticc::VerboseDiagnosticsEnabled()) {
                fasticc::AppendDiagnosticLogVerbose(
                    L"NAV_SCAN_DEGRADE",
                    L"reason=" + std::wstring(reason ? reason : L"scan-failed") +
                    L" files=" + std::to_wstring(files_.size()));
            }
            ProcessPendingNavigationIntent();
            return;
        }
        ClearPendingNavigationSteps();
        if (notifyUserIfUnbrowsable) {
            ShowToast(L"文件夹扫描失败，无法切换图片");
        }
    }

    void ClearPendingNavigationSteps() noexcept {
        pendingNavigationIntent_.Clear();
    }

    void QueuePendingNavigationStep(int direction) {
        if (direction == 0) return;
        CancelPendingFullUpgrade();
        pendingNavigationIntent_.Add(direction, folderBrowse_.CurrentScanGeneration());
    }

    void QueueStartupPendingNavigationStep(int direction) {
        if (direction == 0) return;
        const std::uint64_t initialGeneration = folderBrowse_.CurrentInitialPathGeneration();
        if (initialGeneration == 0u) return;
        pendingNavigationIntent_.AddStartup(direction, initialGeneration);
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_STARTUP_QUEUE",
                L"initialGeneration=" + std::to_wstring(initialGeneration) +
                L" direction=" + std::to_wstring(direction) +
                L" acceptedCount=" + std::to_wstring(pendingNavigationIntent_.acceptedCount) +
                L" stepDelta=" + std::to_wstring(pendingNavigationIntent_.stepDelta));
        }
    }

    void DisarmExplorerOrderNavigationGraceTimer() noexcept {
        if (explorerOrderGraceTimerArmed_ && hwnd_) {
            KillTimer(hwnd_, kExplorerOrderNavigationGraceTimerId);
        }
        explorerOrderGraceTimerArmed_ = false;
    }

    void ArmExplorerOrderNavigationGraceTimer() {
        if (explorerOrderGraceTimerArmed_ || !explorerOrderPending_ ||
            !hwnd_ || shuttingDown_.load()) {
            return;
        }
        if (SetTimer(hwnd_, kExplorerOrderNavigationGraceTimerId,
                kExplorerOrderNavigationGraceMs, nullptr) != 0u) {
            explorerOrderGraceTimerArmed_ = true;
        }
    }

    void HandleExplorerOrderNavigationGraceTimeout() {
        DisarmExplorerOrderNavigationGraceTimer();
        if (!explorerOrderPending_ || shuttingDown_.load()) return;
        RetireExplorerOrderPending(true, false);
        fasticc::AppendDiagnosticLogVerbose(
            L"ORDER_FALLBACK_LOCAL", L"reason=order-navigation-grace-timeout");
        if (HasPendingNavigationSteps() && files_.size() > 1u) {
            ProcessPendingNavigationIntent();
        }
    }

    void RetireStaleExplorerOrderPending() {
        if (explorerOrderPending_ && (explorerOrderPendingGeneration_ != folderBrowse_.CurrentScanGeneration() ||
            !folderBrowse_.CanCommitScan(folderBrowse_.OrderContext().ticket))) {
            explorerOrderPending_ = false;
            explorerOrderPendingGeneration_ = 0u;
            explorerOrderPendingSerial_ = 0u;
            DisarmExplorerOrderNavigationGraceTimer();
        }
    }

    void RetireExplorerOrderPending(
        bool fallbackLocal = true,
        bool clearNavigationIntent = true) {
        // Advancing the work serial invalidates a request that is already
        // executing on the order worker even when generation/ticket are
        // otherwise still current.
        if (explorerOrderPendingSerial_ != 0u) {
            explorerOrderWorkSerial_.fetch_add(1u, std::memory_order_acq_rel);
        }
        explorerOrderPending_ = false;
        explorerOrderPendingGeneration_ = 0u;
        explorerOrderPendingSerial_ = 0u;
        DisarmExplorerOrderNavigationGraceTimer();
        if (fallbackLocal && folderBrowse_.OrderWindow().usable()) {
            folderBrowse_.OrderWindow() = {};
            fasticc::AppendDiagnosticLogVerbose(L"ORDER_FALLBACK_LOCAL", L"reason=order-authority-retired");
        }
        if (clearNavigationIntent) ClearPendingNavigationSteps();
    }

    void QueueExplorerOrderWork(fasticc::ExplorerOrderWork work) {
        if (folderBrowse_.HasExplicitInputSource()) return;
        RetireStaleExplorerOrderPending();
        if (work.generation != folderBrowse_.CurrentScanGeneration() ||
            !folderBrowse_.CanCommitScan(work.ticket)) {
            folderBrowse_.OrderWindow() = {};
            explorerOrderPending_ = false;
            explorerOrderPendingGeneration_ = 0u;
            explorerOrderPendingSerial_ = 0u;
            fasticc::AppendDiagnosticLogVerbose(L"ORDER_FALLBACK_LOCAL", L"reason=order-work-invalid-authority");
            return;
        }
        if (!folderBrowse_.OrderWorkerJoinable()) {
            try {
                folderBrowse_.StartOrderWorker([this]() {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
                    fasticc::ExplorerOrderWork request;
                    while (folderBrowse_.WaitTakeOrderWork(request)) {
                        const auto cancelled = [this, &request]() {
                            return shuttingDown_.load() || request.ticket.cancellation.IsCancelled() ||
                                request.generation != folderBrowse_.CurrentScanGeneration() ||
                                request.serial == 0u ||
                                request.serial != explorerOrderWorkSerial_.load(std::memory_order_acquire);
                        };
                        std::unique_ptr<ExplorerOrderAsyncResult> result;
                        try {
                            result = std::make_unique<ExplorerOrderAsyncResult>();
                            result->work = request;
                            result->window = fasticc::AcquireExplorerOrderWindow(request.request, cancelled);
                            if (request.request.extend &&
                                (result->window.reason == fasticc::ExplorerOrderWindowReason::SortChanged ||
                                 result->window.reason == fasticc::ExplorerOrderWindowReason::ViewChanged)) {
                                auto refreshed = request.request;
                                refreshed.extend = false;
                                refreshed.validateOnly = false;
                                refreshed.refreshCurrent = true;
                                refreshed.currentPath = request.request.previousCenterPath;
                                result->work.request = refreshed;
                                result->window = fasticc::AcquireExplorerOrderWindow(refreshed, cancelled);
                                fasticc::AppendDiagnosticLogVerbose(L"ORDER_WINDOW_REFRESH", L"sort/view metadata changed");
                            }
                            if (result->window.usable()) {
                                for (const auto& item : result->window.items) {
                                    if (cancelled()) break;
                                    result->identities.push_back(item.regularFile && fasticc::IsBrowseableFileExtension(item.displayPath)
                                        ? QueryFileIdentity(item.displayPath) : FileIdentityRecord{});
                                }
                            }
                        } catch (...) {
                            if (result) {
                                result->window = {};
                                result->window.reason = fasticc::ExplorerOrderWindowReason::ComUnavailable;
                            }
                        }
                        if (!cancelled()) {
                            bool delivered = false;
                            try {
                                delivered = folderBrowse_.DeliverScanIfCurrent(request.ticket, [&]() {
                                    return explorerOrderMailbox_.Publish(std::move(result), [&](auto id) {
                                        return hwnd_ && IsWindow(hwnd_) && PostMessageW(hwnd_, kMessageExplorerOrderReady,
                                            static_cast<WPARAM>(id), 0);
                                    });
                                });
                            } catch (...) { /* Transport owns/releases an unposted payload. */ }
                            if (!delivered && !cancelled()) PostMessageW(hwnd_, kMessageExplorerOrderReady,
                                0, static_cast<LPARAM>(request.serial));
                        }
                    }
                    if (SUCCEEDED(com)) CoUninitialize();
                });
            } catch (...) {
                folderBrowse_.OrderWindow() = {};
                fasticc::AppendDiagnosticLogVerbose(L"ORDER_FALLBACK_LOCAL", L"reason=order-executor-unavailable");
                return;
            }
        }
        work.serial = explorerOrderWorkSerial_.fetch_add(1u, std::memory_order_acq_rel) + 1u;
        explorerOrderPending_ = true;
        explorerOrderPendingGeneration_ = work.generation;
        explorerOrderPendingSerial_ = work.serial;
        folderBrowse_.QueueOrderWork(std::move(work));
    }

    void HandleExplorerOrderTransportFailure(std::uint64_t serial) {
        if (serial == 0u || serial != explorerOrderPendingSerial_ ||
            explorerOrderPendingGeneration_ != folderBrowse_.CurrentScanGeneration() ||
            !folderBrowse_.CanCommitScan(folderBrowse_.OrderContext().ticket)) return;
        explorerOrderPending_ = false;
        explorerOrderPendingGeneration_ = 0u;
        explorerOrderPendingSerial_ = 0u;
        DisarmExplorerOrderNavigationGraceTimer();
        folderBrowse_.OrderWindow() = {};
        fasticc::AppendDiagnosticLogVerbose(L"ORDER_FALLBACK_LOCAL", L"reason=order-transport-unavailable");
        if (HasPendingNavigationSteps()) {
            ProcessPendingNavigationIntent();
        }
    }

    void HandleExplorerOrderReady(std::unique_ptr<ExplorerOrderAsyncResult> result) {
        if (folderBrowse_.HasExplicitInputSource()) return;
        if (!result || result->work.serial == 0u ||
            result->work.serial != explorerOrderPendingSerial_ ||
            result->work.generation != folderBrowse_.CurrentScanGeneration() ||
            result->work.generation != explorerOrderPendingGeneration_ ||
            !folderBrowse_.CanCommitScan(result->work.ticket)) return;
        explorerOrderPending_ = false;
        explorerOrderPendingGeneration_ = 0u;
        explorerOrderPendingSerial_ = 0u;
        DisarmExplorerOrderNavigationGraceTimer();
        auto& window = folderBrowse_.OrderWindow();
        fasticc::AppendDiagnosticLogVerbose(fasticc::ExplorerOrderWindowReasonName(result->window.reason),
            L"reason=" + std::wstring(fasticc::ExplorerOrderWindowReasonDetail(result->window.reason)) +
            L" reads=" + std::to_wstring(result->window.items.size()) +
            L" total=" + std::to_wstring(result->window.totalItemCount));
        if (result->work.request.validateOnly &&
            result->window.reason == fasticc::ExplorerOrderWindowReason::OrderWindowHit) {
            // Metadata-only success keeps the retained bounded window and identities.
        } else if (!result->window.usable()) {
            window = {};
        } else {
            const bool reconcileOrder = folderBrowse_.IsLiveFolderReconcile() &&
                result->work.request.refreshCurrent && !result->work.request.extend &&
                !result->work.request.validateOnly;
            if (!reconcileOrder) {
                for (std::size_t i = 0; i < result->identities.size(); ++i) {
                    const auto& identity = result->identities[i];
                    if (!identity.valid) continue;
                    const auto& item = result->window.items[i];
                    fasticc::FolderFileFingerprint fingerprint;
                    fingerprint.path = item.displayPath;
                    fingerprint.logicalPathKey = identity.logicalPathKey;
                    fingerprint.identity = identity;
                    fingerprint.fileSize = identity.fileSize;
                    fingerprint.modified = (static_cast<std::uint64_t>(identity.lastWrite.dwHighDateTime) << 32u) |
                        identity.lastWrite.dwLowDateTime;
                    fingerprint.source = fasticc::FolderFingerprintSource::ExplorerOrder;
                    folderBrowse_.UpsertFolderFingerprint(identity.logicalPathKey, std::move(fingerprint));
                }
            }
            // Keep one canonical navigation identity, aligned to the local index by B1 keys.
            RebuildNavigationIndex();
            bool appendedNavigationFile = false;
            if (!reconcileOrder) {
                for (const auto& item : result->window.items) {
                    if (!item.regularFile || !fasticc::IsBrowseableFileExtension(item.displayPath) ||
                        BrowseContentKindForPath(item.displayPath) != BrowseContentKind::Image2D) continue;
                    if (!folderBrowse_.FindNavigationIndex(LogicalCacheKey(item.displayPath))) {
                        files_.push_back(item.displayPath);
                        appendedNavigationFile = true;
                    }
                }
            }
            // An Explorer extension can append paths that were outside the
            // committed full-scan source.  Until a new full scan rebuilds the
            // projection, its complete-list uniqueness is no longer proven.
            if (appendedNavigationFile) {
                folderBrowse_.SetCompleteFolderProjection(fasticc::PathCasePolicy::Unknown);
                folderBrowse_.ClearRawJpegGroupProjection();
                RebuildNavigationIndex();
                sequenceSession_.ResetCandidateFlags(files_.size());
            }
            if (result->work.request.extend && window.usable()) {
                window.items.insert(window.items.end(), result->window.items.begin(), result->window.items.end());
                std::sort(window.items.begin(), window.items.end(), [](const auto& a, const auto& b) {
                    return a.explorerIndex < b.explorerIndex;
                });
                window.windowStartIndex = std::min(window.windowStartIndex, result->window.windowStartIndex);
                window.windowEndIndex = std::max(window.windowEndIndex, result->window.windowEndIndex);
                const auto range = fasticc::ComputeExplorerOrderWindowRange(window.totalItemCount,
                    result->work.request.previousCenterIndex);
                const auto begin = std::max(range.beginIndex, window.windowStartIndex);
                const auto end = std::min(range.endIndex, window.windowEndIndex);
                window.items.erase(std::remove_if(window.items.begin(), window.items.end(), [&](const auto& item) {
                    return item.explorerIndex < begin || item.explorerIndex >= end;
                }), window.items.end());
                window.windowStartIndex = begin; window.windowEndIndex = end;
            } else {
                window = std::move(result->window);
                explorerSourceAnchorPath_ = window.sourceAnchorPath;
                explorerSourceAnchorIndex_ = window.sourceAnchorIndex;
                folderBrowse_.BindOrderSource(window.sourceWindowHandle);
            }
        }
        if (HasPendingNavigationSteps()) {
            if (ShouldDeferGroupedNavigation()) {
                // Keep pending navigation steps until group projection becomes ready
            } else {
                ProcessPendingNavigationIntent();
            }
        } else QueueAdjacentPrefetch();
    }

    std::optional<std::wstring> ExplorerNeighbourPath(const std::wstring& current, int offset) {
        auto& window = folderBrowse_.OrderWindow();
        if (!window.usable() || !IsWindow(reinterpret_cast<HWND>(window.sourceWindowHandle))) {
            if (window.usable()) {
                window = {};
                fasticc::AppendDiagnosticLogVerbose(L"ORDER_FALLBACK_LOCAL", L"reason=source-window-closed");
            }
            return std::nullopt;
        }
        const auto key = LogicalCacheKey(current);
        const auto found = std::find_if(window.items.begin(), window.items.end(), [&](const auto& item) {
            return item.logicalPathKey == key;
        });
        if (found == window.items.end()) { window = {}; return std::nullopt; }
        auto i = static_cast<std::ptrdiff_t>(found - window.items.begin());
        int remaining = std::abs(offset);
        while (remaining && i >= 0 && i < static_cast<std::ptrdiff_t>(window.items.size())) {
            i += offset < 0 ? -1 : 1;
            if (i < 0 || i >= static_cast<std::ptrdiff_t>(window.items.size())) break;
            const auto& item = window.items[static_cast<std::size_t>(i)];
            const auto& path = item.displayPath;
            if (item.regularFile && fasticc::IsBrowseableFileExtension(path) && BrowseContentKindForPath(path) == BrowseContentKind::Image2D)
                --remaining;
        }
        return remaining == 0 ? std::optional<std::wstring>(window.items[static_cast<std::size_t>(i)].displayPath)
            : std::optional<std::wstring>(L"");
    }

    bool MaybeExtendExplorerOrder(int direction) {
        RetireStaleExplorerOrderPending();
        const auto& window = folderBrowse_.OrderWindow();
        if (!window.usable() || explorerOrderPending_) return false;
        const auto key = LogicalCacheKey(CurrentSourcePath());
        const auto found = std::find_if(window.items.begin(), window.items.end(), [&](const auto& item) {
            return item.logicalPathKey == key;
        });
        if (found == window.items.end()) return false;
        const bool forward = direction > 0;
        const auto distance = forward ? window.windowEndIndex - found->explorerIndex - 1u
            : found->explorerIndex - window.windowStartIndex;
        const bool hasMore = forward ? window.windowEndIndex < window.totalItemCount : window.windowStartIndex > 0;
        if (!hasMore || distance > 96u) return false;
        auto work = folderBrowse_.OrderContext();
        if (work.generation != folderBrowse_.CurrentScanGeneration() ||
            !folderBrowse_.CanCommitScan(work.ticket)) {
            if (window.usable() && IsWindow(reinterpret_cast<HWND>(window.sourceWindowHandle)) &&
                SamePath(work.request.directory, std::filesystem::path(CurrentSourcePath()).parent_path().wstring())) {
                work.generation = folderBrowse_.CurrentScanGeneration();
                work.ticket = folderBrowse_.OrderContext().ticket;
            } else {
                folderBrowse_.OrderWindow() = {};
                fasticc::AppendDiagnosticLogVerbose(L"ORDER_FALLBACK_LOCAL", L"reason=order-context-superseded");
                return false;
            }
        }
        work.request.extend = true;
        work.request.validateOnly = false;
        work.request.extendForward = forward;
        work.request.previousWindowStartIndex = window.windowStartIndex;
        work.request.previousWindowEndIndex = window.windowEndIndex;
        work.request.previousCenterPath = found->displayPath;
        work.request.previousCenterIndex = found->explorerIndex;
        work.request.previousSortSignature = window.sortSignature;
        work.request.sourceAnchorPath = explorerSourceAnchorPath_;
        work.request.sourceAnchorIndex = explorerSourceAnchorIndex_;
        work.request.previousTotalItemCount = window.totalItemCount;
        QueueExplorerOrderWork(std::move(work));
        return explorerOrderPending_;
    }

    void ProcessPendingNavigationIntent() {
        if (ShouldDeferGroupedNavigation()) {
            return;
        }
        if (!HasPendingNavigationSteps() || files_.empty()) {
            ClearPendingNavigationSteps();
            return;
        }
        const std::int64_t stepDelta = pendingNavigationIntent_.stepDelta;
        const std::uint64_t acceptedCount = pendingNavigationIntent_.acceptedCount;
        const int lastDirection = pendingNavigationIntent_.lastDirection;
        ClearPendingNavigationSteps();
        if (acceptedCount == 0u) return;

        if (acceptedCount == 1u) {
            Navigate(lastDirection);
            return;
        }

        const BrowseContentKind targetKind = BrowseContentKind::Image2D;
        const bool groupNavigationActive = RawJpegGroupNavigationActive();
        size_t target = currentIndex_;

        const int replayDirection = stepDelta < 0 ? -1 : 1;
        std::uint64_t stepsRemaining = stepDelta < 0
            ? static_cast<std::uint64_t>(-(stepDelta + 1)) + 1u
            : static_cast<std::uint64_t>(stepDelta);
        while (stepsRemaining > 0u) {
            if (groupNavigationActive) {
                if (const auto groupedTarget = RawJpegGroupNeighbour(target, replayDirection)) {
                    target = *groupedTarget;
                    --stepsRemaining;
                    continue;
                }
            }
            const auto explorerTarget = ExplorerNeighbourPath(files_[target], replayDirection);
            if (explorerTarget && !explorerTarget->empty()) {
                if (const auto index = NavigationIndexForPath(*explorerTarget)) {
                    const auto currentOther = groupNavigationActive
                        ? folderBrowse_.OtherMember(target) : std::nullopt;
                    const bool sameGroupTarget = currentOther && *currentOther == *index;
                    if (!sameGroupTarget &&
                        (!groupNavigationActive || IsRawJpegGroupRepresentative(*index))) {
                        target = *index;
                        --stepsRemaining;
                        continue;
                    }
                }
                folderBrowse_.OrderWindow() = {};
                fasticc::AppendDiagnosticLogVerbose(
                    L"ORDER_FALLBACK_LOCAL", L"reason=order-path-not-indexed");
            } else if (explorerTarget && explorerTarget->empty()) {
                folderBrowse_.OrderWindow() = {};
                fasticc::AppendDiagnosticLogVerbose(
                    L"ORDER_FALLBACK_LOCAL", L"reason=known-order-boundary-local-wrap");
            }

            if (groupNavigationActive) {
                while (stepsRemaining > 0u) {
                    const auto localTarget = RawJpegGroupLocalNeighbour(target, replayDirection);
                    if (!localTarget) break;
                    target = *localTarget;
                    --stepsRemaining;
                }
                // An unavailable local projection leaves the current target in
                // place; the old physical-index fallback is intentionally not
                // allowed to split a RAW/JPEG group.
                stepsRemaining = 0u;
            } else {
                target = fasticc::AdvanceNavigationCandidateIndex(
                    target, files_.size(), replayDirection, stepsRemaining,
                    [&](std::size_t index) {
                        return BrowseContentKindForPath(files_[index]) == targetKind;
                    });
                stepsRemaining = 0u;
            }
        }

        if (groupNavigationActive) {
            if (const auto preferred = folderBrowse_.PreferredRawJpegMember(target)) target = *preferred;
        }
        if (target == currentIndex_) {
            QueueAdjacentPrefetch();
            return;
        }

        if (!ConfirmBrowseNavigationTarget(target)) return;
        ClearDirectCompareRecall();

        const ULONGLONG navigationNow = GetTickCount64();
        const ULONGLONG previousNavigationTick = navigationState_.lastTickMs;
        navigationInputCadenceMs_ = previousNavigationTick != 0u && navigationNow >= previousNavigationTick &&
            navigationNow - previousNavigationTick <= 700u
            ? static_cast<float>(std::clamp<ULONGLONG>(navigationNow - previousNavigationTick, 50u, 300u))
            : 250.0f;
        const int effectiveDirection = lastDirection != 0 ? lastDirection : replayDirection;
        InvalidateFastBrowseFeedbackForDirectionChange(effectiveDirection);
        const bool persistentVisualBurst = navigationKeyAutoRepeat_ && navigationHeldKey_ != 0;
        navigationState_ = fasticc::AdvanceBrowseNavigation(
            navigationState_, effectiveDirection, navigationNow, kBrowseBurstWindowMs, persistentVisualBurst);
        const std::uint64_t extraAccepted = acceptedCount > 1u ? acceptedCount - 1u : 0u;
        navigationState_.burstCount = std::min(
            32, navigationState_.burstCount +
                static_cast<int>(std::min<std::uint64_t>(extraAccepted, 32u)));
        ArmBrowseSettleTimer(kBrowseSettleDelayMs);
        // LoadCurrent is the single owner of Native/detail cancellation for every
        // accepted navigation, including replayed Explorer-order intent.
        const size_t previousIndex = currentIndex_;
        navigationInputQpc_ = fasticc::QueryPerformanceTicks();
        navigationInputStartedAt_ = navigationNow;
        navigationActiveSerial_ = ++navigationInputSerial_;
        ArmNavigationFeedbackMissWatch();
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(
                L"NAV_INPUT",
                L"serial=" + std::to_wstring(navigationActiveSerial_) +
                L" steps=" + std::to_wstring(acceptedCount) +
                L" delta=" + std::to_wstring(stepDelta) +
                L" from=" + std::to_wstring(previousIndex) +
                L" to=" + std::to_wstring(target) +
                L" path=" + files_[target]);
        }
        StartNavigationProcessFeedback(effectiveDirection, previousIndex, target);
        ResetEditSession();
        currentIndex_ = target;
        UpdateTitle();
        if (!IsSequenceWorkspace()) {
            InvalidateRetainedSequenceCacheIfUnrelated(files_[currentIndex_]);
            RefreshSequenceAvailability();
        }
        if (IsSequenceWorkspace()) DetectSequenceForCurrent();
        if (fasticc::VerboseDiagnosticsEnabled()) {
            fasticc::AppendDiagnosticLogVerbose(L"NAV", L"direction=" + std::to_wstring(effectiveDirection) +
                L" index=" + std::to_wstring(currentIndex_) + L" burst=" +
                std::to_wstring(navigationState_.burstCount) + L" path=" + files_[currentIndex_]);
        }
        LoadCurrent();
    }
