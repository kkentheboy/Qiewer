// ViewerApp integration only. FolderBrowseRuntime retains scan/order ownership.
    void RebuildNavigationIndex() {
        NavigationUiTrace uiTrace(L"RebuildNavigationIndex", navigationActiveSerial_, imageLoad_.CurrentGeneration());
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

    static bool IsCompleteExplorerOrderWindow(const fasticc::ExplorerOrderWindow& window) noexcept {
        return window.usable() &&
            window.windowStartIndex == 0u &&
            window.windowEndIndex >= window.totalItemCount;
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
        const bool allowWrap = IsCompleteExplorerOrderWindow(window);
        const auto target = folderBrowse_.ResolveGroupStepInOrder(
            currentIndex, direction, orderedIndices, allowWrap);
        if (!target || *target >= files_.size() ||
            BrowseContentKindForPath(files_[*target]) != BrowseContentKind::Image2D) {
            return std::nullopt;
        }
        const auto currentOther = folderBrowse_.OtherMember(currentIndex);
        if (*target == currentIndex || (currentOther && *target == *currentOther)) {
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

    std::wstring ActiveBrowseDirectoryPath() const {
        if (!files_.empty()) {
            const std::size_t idx = currentIndex_ < files_.size() ? currentIndex_ : 0u;
            return std::filesystem::path(files_[idx]).parent_path().wstring();
        }
        return lastEmptyBrowseFolderPath_;
    }

    static int CompareBrowseNaturalFileNames(const std::wstring& left, const std::wstring& right) noexcept {
        const std::wstring leftName = std::filesystem::path(left).filename().wstring();
        const std::wstring rightName = std::filesystem::path(right).filename().wstring();
        const int logical = StrCmpLogicalW(leftName.c_str(), rightName.c_str());
        if (logical != 0) return logical < 0 ? -1 : 1;
        const int ci = _wcsicmp(left.c_str(), right.c_str());
        return ci == 0 ? 0 : (ci < 0 ? -1 : 1);
    }

    std::size_t ComputeBrowseRestoreInsertIndex(
        const std::vector<std::wstring>& existingPaths,
        const std::wstring& addPath,
        const DeletedBrowseRestoreContext* restoreContext,
        std::optional<std::size_t> anchorIndex,
        bool anchorPreserved) const {
        if (existingPaths.empty()) return 0u;
        if (restoreContext && restoreContext->valid) {
            if (!restoreContext->previousNeighborPath.empty()) {
                const auto prevKey = LogicalCacheKey(restoreContext->previousNeighborPath);
                for (std::size_t i = 0u; i < existingPaths.size(); ++i) {
                    if (LogicalCacheKey(existingPaths[i]) == prevKey) return i + 1u;
                }
            }
            if (!restoreContext->nextNeighborPath.empty()) {
                const auto nextKey = LogicalCacheKey(restoreContext->nextNeighborPath);
                for (std::size_t i = 0u; i < existingPaths.size(); ++i) {
                    if (LogicalCacheKey(existingPaths[i]) == nextKey) return i;
                }
            }
            // Fall back to natural order only when surviving items are already
            // naturally ordered; otherwise restore at clamped previousIndex so
            // custom Explorer orders (date/size/reverse) stay undisturbed.
            bool naturallyOrdered = true;
            for (std::size_t i = 1u; i < existingPaths.size(); ++i) {
                if (CompareBrowseNaturalFileNames(existingPaths[i - 1u], existingPaths[i]) > 0) {
                    naturallyOrdered = false;
                    break;
                }
            }
            if (naturallyOrdered && !addPath.empty()) {
                for (std::size_t i = 0u; i < existingPaths.size(); ++i) {
                    if (CompareBrowseNaturalFileNames(addPath, existingPaths[i]) < 0) return i;
                }
                return existingPaths.size();
            }
            return std::min(restoreContext->previousIndex, existingPaths.size());
        }
        if (anchorIndex) {
            const std::size_t base = anchorPreserved ? (*anchorIndex + 1u) : *anchorIndex;
            return std::min(base, existingPaths.size());
        }
        return existingPaths.size();
    }

    bool ApplyVerifiedBrowseChange(
        const std::wstring& anchor, const std::vector<std::wstring>& removed,
        const std::vector<std::pair<std::wstring, FileIdentityRecord>>& published,
        const std::wstring& target,
        const DeletedBrowseRestoreContext* restoreContext = nullptr,
        bool allowEmptyProjection = false) {
        const bool restoringIntoExplicitEmpty =
            files_.empty() && restoreContext && restoreContext->valid && restoreContext->explicitInputSource;
        const bool explicitInputMode = folderBrowse_.HasExplicitInputSource() || restoringIntoExplicitEmpty;
        if (explicitInputMode) {
            if (!removed.empty() || published.empty() || !restoreContext || !restoreContext->valid ||
                folderBrowse_.InitialPathResolvePending() || workspaceMode_ != WorkspaceMode::Normal ||
                shuttingDown_.load() || target.empty()) return false;
            const auto directoryKey = LogicalCacheKey(restoreContext->folderPath);
            std::vector<std::pair<std::wstring, std::uint8_t>> additions;
            additions.reserve(published.size());
            const auto targetKey = LogicalCacheKey(target);
            for (const auto& [path, identity] : published) {
                const auto key = LogicalCacheKey(path);
                if (path.empty() || key.empty() || !identity.valid ||
                    (!directoryKey.empty() &&
                     LogicalCacheKey(std::filesystem::path(path).parent_path().wstring()) != directoryKey)) {
                    return false;
                }
                const bool alreadyPresent = std::any_of(files_.begin(), files_.end(),
                    [&](const std::wstring& existing) { return LogicalCacheKey(existing) == key; });
                if (!alreadyPresent) {
                    std::uint8_t seqFlag = 0u;
                    for (const auto& [seqPath, flag] : restoreContext->sequenceCandidates) {
                        if (LogicalCacheKey(seqPath) == key) {
                            seqFlag = flag;
                            break;
                        }
                    }
                    additions.emplace_back(path, seqFlag);
                }
            }
            std::vector<std::wstring> nextFiles = files_;
            std::vector<std::uint8_t> nextSeqFlags;
            nextSeqFlags.reserve(files_.size() + additions.size());
            for (std::size_t i = 0u; i < files_.size(); ++i) {
                nextSeqFlags.push_back(sequenceSession_.CandidateAvailable(i) ? 1u : 0u);
            }
            if (!additions.empty()) {
                std::size_t insertIdx = ComputeBrowseRestoreInsertIndex(
                    nextFiles, additions.front().first, restoreContext, std::nullopt, false);
                for (const auto& [addPath, addFlag] : additions) {
                    nextFiles.insert(nextFiles.begin() + static_cast<std::ptrdiff_t>(insertIdx), addPath);
                    nextSeqFlags.insert(nextSeqFlags.begin() + static_cast<std::ptrdiff_t>(insertIdx), addFlag);
                    ++insertIdx;
                }
            }
            std::optional<std::size_t> targetIndex;
            for (std::size_t i = 0u; i < nextFiles.size(); ++i) {
                if (LogicalCacheKey(nextFiles[i]) == targetKey) {
                    targetIndex = i;
                    break;
                }
            }
            if (!targetIndex) return false;
            lastEmptyBrowseFolderPath_.clear();
            lastEmptyBrowseCasePolicy_ = fasticc::PathCasePolicy::Unknown;
            lastEmptyBrowseExplicitSource_ = false;
            files_ = std::move(nextFiles);
            folderBrowse_.InstallExplicitInputSource(files_);
            currentIndex_ = *targetIndex;
            RebuildNavigationIndex();
            folderBrowse_.ClearRawJpegGroupProjection();
            sequenceSession_.SetCandidateFlags(std::move(nextSeqFlags), files_.size());
            InvalidateNormalThumbnailBrowserCandidateCache();
            PruneThumbnailInputSelection();
            return true;
        }

        auto policy = folderBrowse_.CompleteFolderProjectionPolicy();
        if (policy == fasticc::PathCasePolicy::Unknown && files_.empty() &&
            restoreContext && restoreContext->valid &&
            restoreContext->pathCasePolicy != fasticc::PathCasePolicy::Unknown &&
            !lastEmptyBrowseFolderPath_.empty() &&
            SamePath(lastEmptyBrowseFolderPath_, restoreContext->folderPath)) {
            policy = restoreContext->pathCasePolicy;
        }
        if (policy == fasticc::PathCasePolicy::Unknown ||
            folderBrowse_.InitialPathResolvePending() || workspaceMode_ != WorkspaceMode::Normal ||
            shuttingDown_.load() || target.empty()) return false;

        std::optional<std::size_t> anchorIndex;
        std::wstring folderPath;
        if (!files_.empty()) {
            if (!anchor.empty()) anchorIndex = NavigationIndexForPath(anchor);
            if (!anchorIndex || *anchorIndex >= files_.size()) {
                if (!restoreContext || !restoreContext->valid) return false;
                folderPath = std::filesystem::path(files_.front()).parent_path().wstring();
                if (!SamePath(folderPath, restoreContext->folderPath)) return false;
            } else {
                folderPath = std::filesystem::path(anchor).parent_path().wstring();
            }
        } else {
            if (!restoreContext || !restoreContext->valid || published.empty()) return false;
            folderPath = restoreContext->folderPath;
        }
        if (folderPath.empty()) return false;
        const auto directoryKey = LogicalCacheKey(folderPath);
        const auto inFolder = [&](const std::wstring& path) {
            return !path.empty() &&
                LogicalCacheKey(std::filesystem::path(path).parent_path().wstring()) == directoryKey;
        };

        std::unordered_set<LogicalPathKey> removedKeys;
        std::unordered_set<LogicalPathKey> affectedStems;
        for (const auto& path : removed) {
            if (!inFolder(path)) return false;
            removedKeys.insert(LogicalCacheKey(path));
            affectedStems.insert(ThumbnailAssetKey(path));
        }

        const bool companionHiddenMode = settings_.preferRasterCompanion && !settings_.rawJpegGroupBrowse;
        std::vector<std::pair<std::wstring, FileIdentityRecord>> publishedValidated;
        publishedValidated.reserve(published.size());
        bool targetPublished = false;
        const auto targetKey = LogicalCacheKey(target);
        for (const auto& [path, identity] : published) {
            const auto key = LogicalCacheKey(path);
            if (!inFolder(path) || key.empty() || !identity.valid || removedKeys.count(key) != 0u ||
                (!identity.logicalPathKey.empty() && identity.logicalPathKey != key)) return false;
            affectedStems.insert(ThumbnailAssetKey(path));
            publishedValidated.emplace_back(path, identity);
            if (key == targetKey) targetPublished = true;
        }

        // Collapse RAW+raster pairs into one visible entry when preferRasterCompanion
        // hides RAW companions behind their sibling raster image.
        std::vector<std::pair<std::wstring, std::optional<std::pair<std::wstring, FileIdentityRecord>>>> visibleAdditions;
        std::vector<std::tuple<LogicalPathKey, LogicalPathKey, std::wstring>> pendingCompanionPairs;
        std::unordered_set<LogicalPathKey> hiddenCompanionRawKeys;
        if (companionHiddenMode && !publishedValidated.empty()) {
            std::unordered_map<LogicalPathKey, std::vector<std::pair<std::wstring, FileIdentityRecord>>> byStem;
            for (const auto& item : publishedValidated) {
                byStem[ThumbnailAssetKey(item.first)].push_back(item);
            }
            for (const auto& [stem, items] : byStem) {
                const auto rasterIt = std::find_if(items.begin(), items.end(),
                    [](const auto& item) { return !IsRawExtension(item.first); });
                const auto rawIt = std::find_if(items.begin(), items.end(),
                    [](const auto& item) { return IsRawExtension(item.first); });
                if (rasterIt != items.end() && rawIt != items.end() && items.size() == 2u) {
                    const auto rasterKey = LogicalCacheKey(rasterIt->first);
                    const auto rawKey = LogicalCacheKey(rawIt->first);
                    if (!folderBrowse_.FindNavigationIndex(rasterKey)) {
                        visibleAdditions.emplace_back(rasterIt->first, *rawIt);
                    }
                    pendingCompanionPairs.emplace_back(rawKey, stem, rasterIt->first);
                    hiddenCompanionRawKeys.insert(rawKey);
                } else {
                    for (const auto& item : items) {
                        if (IsRawExtension(item.first) &&
                            folderBrowse_.FindRasterCompanionByStem(stem).has_value()) {
                            // Unpaired hidden companion recovery belongs to full reconcile.
                            return false;
                        }
                        const auto key = LogicalCacheKey(item.first);
                        if (!folderBrowse_.FindNavigationIndex(key)) {
                            visibleAdditions.emplace_back(item.first, std::nullopt);
                        }
                    }
                }
            }
        } else {
            for (const auto& item : publishedValidated) {
                const auto key = LogicalCacheKey(item.first);
                if (!folderBrowse_.FindNavigationIndex(key)) {
                    visibleAdditions.emplace_back(item.first, std::nullopt);
                }
            }
        }

        // Only reject asymmetric legacy unindexed RAW stem collisions when a
        // standalone RAW stays unremoved in files_ while its stem changes.
        if (std::any_of(files_.begin(), files_.end(), [&](const std::wstring& path) {
                return IsRawExtension(path) &&
                    affectedStems.count(ThumbnailAssetKey(path)) != 0u &&
                    removedKeys.count(LogicalCacheKey(path)) == 0u &&
                    (!settings_.rawJpegGroupBrowse && !companionHiddenMode);
            })) {
            return false;
        }

        const auto existingTarget = folderBrowse_.FindNavigationIndex(targetKey);
        const bool deletingLastToEmpty = visibleAdditions.empty() && !removedKeys.empty() &&
            std::all_of(files_.begin(), files_.end(), [&](const std::wstring& path) {
                return removedKeys.count(LogicalCacheKey(path)) != 0u;
            });
        if (!deletingLastToEmpty) {
            if (targetKey.empty() || removedKeys.count(targetKey) != 0u ||
                (!targetPublished && (!existingTarget || !CachedFolderIdentity(target).valid))) {
                return false;
            }
        } else if (!allowEmptyProjection) {
            return false;
        }

        std::vector<std::wstring> paths;
        std::vector<std::uint8_t> sequenceFlags;
        paths.reserve(files_.size() + visibleAdditions.size());
        sequenceFlags.reserve(paths.capacity());
        bool anchorPreserved = false;
        std::optional<std::size_t> preservedAnchorIndex;
        for (std::size_t i = 0u; i < files_.size(); ++i) {
            const auto key = LogicalCacheKey(files_[i]);
            if (removedKeys.count(key) == 0u) {
                if (anchorIndex && i == *anchorIndex) {
                    anchorPreserved = true;
                    preservedAnchorIndex = paths.size();
                }
                paths.push_back(files_[i]);
                sequenceFlags.push_back(sequenceSession_.CandidateAvailable(i) ? 1u : 0u);
            }
        }

        std::unordered_set<LogicalPathKey> demotedStandaloneRawKeys;
        if (companionHiddenMode && !publishedValidated.empty()) {
            // If an un-collapsed RAW companion was temporarily visible in paths
            // (for example after partial pair recovery) and its sibling raster
            // is now restored, promote the raster into the RAW slot instead of
            // keeping both paths in files_.
            std::vector<std::pair<std::wstring, FileIdentityRecord>> promotedCompanions;
            for (const auto& [pubPath, pubIdentity] : publishedValidated) {
                if (IsRawExtension(pubPath)) continue;
                const auto stem = ThumbnailAssetKey(pubPath);
                const auto pubKey = LogicalCacheKey(pubPath);
                for (std::size_t k = 0u; k < paths.size(); ++k) {
                    if (IsRawExtension(paths[k]) && ThumbnailAssetKey(paths[k]) == stem) {
                        const auto rawKey = LogicalCacheKey(paths[k]);
                        const auto rawPathStr = paths[k];
                        const auto rawFp = folderBrowse_.FindFolderFingerprint(rawKey);
                        pendingCompanionPairs.emplace_back(rawKey, stem, pubPath);
                        demotedStandaloneRawKeys.insert(rawKey);
                        hiddenCompanionRawKeys.insert(rawKey);
                        // Remove any duplicate pubKey already at another index before promoting slot k.
                        for (std::size_t j = paths.size(); j > 0u; --j) {
                            const std::size_t idx = j - 1u;
                            if (idx != k && LogicalCacheKey(paths[idx]) == pubKey) {
                                paths.erase(paths.begin() + static_cast<std::ptrdiff_t>(idx));
                                sequenceFlags.erase(sequenceFlags.begin() + static_cast<std::ptrdiff_t>(idx));
                                if (idx < k) --k;
                            }
                        }
                        paths[k] = pubPath;
                        if (rawFp && rawFp->identity.valid) {
                            promotedCompanions.emplace_back(rawPathStr, rawFp->identity);
                        }
                        break;
                    }
                }
                (void)pubIdentity;
            }
            for (auto& comp : promotedCompanions) {
                publishedValidated.push_back(std::move(comp));
            }
        }
        if (!visibleAdditions.empty()) {
            std::sort(visibleAdditions.begin(), visibleAdditions.end(),
                [](const auto& left, const auto& right) {
                    return CompareBrowseNaturalFileNames(left.first, right.first) < 0;
                });
            std::vector<decltype(visibleAdditions)::value_type> deferredInsertions;
            deferredInsertions.reserve(visibleAdditions.size());
            for (const auto& entry : visibleAdditions) {
                const auto entryKey = LogicalCacheKey(entry.first);
                const bool alreadyInPaths = std::any_of(paths.begin(), paths.end(),
                    [&](const std::wstring& p) { return LogicalCacheKey(p) == entryKey; });
                if (!alreadyInPaths) deferredInsertions.push_back(entry);
            }
            if (!deferredInsertions.empty()) {
                std::size_t insertIdx = ComputeBrowseRestoreInsertIndex(
                    paths, deferredInsertions.front().first, restoreContext,
                    anchorPreserved ? preservedAnchorIndex : anchorIndex, anchorPreserved);
                for (const auto& [addPath, pairedRaw] : deferredInsertions) {
                    (void)pairedRaw;
                    const auto addKey = LogicalCacheKey(addPath);
                    std::uint8_t seqFlag = 0u;
                    if (restoreContext) {
                        for (const auto& [seqPath, flag] : restoreContext->sequenceCandidates) {
                            if (LogicalCacheKey(seqPath) == addKey) {
                                seqFlag = flag;
                                break;
                            }
                        }
                    }
                    paths.insert(paths.begin() + static_cast<std::ptrdiff_t>(insertIdx), addPath);
                    sequenceFlags.insert(sequenceFlags.begin() + static_cast<std::ptrdiff_t>(insertIdx), seqFlag);
                    ++insertIdx;
                }
            }
        }

        if (paths.empty()) {
            if (!allowEmptyProjection) return false;
            for (const auto& key : removedKeys) folderBrowse_.EraseFolderFingerprint(key);
            folderBrowse_.EraseCompanionEntries(removedKeys, affectedStems,
                [&](const std::wstring& path) { return LogicalCacheKey(path); });
            photoAssets_.erase(std::remove_if(photoAssets_.begin(), photoAssets_.end(),
                [&](const fasticc::PhotoAsset& asset) {
                    return removedKeys.count(asset.displayKey) != 0u ||
                        (!asset.rawPath.empty() && removedKeys.count(LogicalCacheKey(asset.rawPath)) != 0u);
                }), photoAssets_.end());
            lastEmptyBrowseFolderPath_ = folderPath;
            lastEmptyBrowseCasePolicy_ = policy;
            lastEmptyBrowseExplicitSource_ = false;
            files_.clear();
            currentIndex_ = 0u;
            RebuildNavigationIndex();
            folderBrowse_.ClearRawJpegGroupProjection();
            sequenceSession_.ClearCandidateFlags();
            InvalidateNormalThumbnailBrowserCandidateCache();
            PruneThumbnailInputSelection();
            return true;
        }

        std::optional<std::size_t> targetIndex;
        for (std::size_t i = 0u; i < paths.size(); ++i) {
            if (LogicalCacheKey(paths[i]) == targetKey) {
                targetIndex = i;
                break;
            }
        }
        if (!targetIndex) return false;

        lastEmptyBrowseFolderPath_.clear();
        lastEmptyBrowseCasePolicy_ = fasticc::PathCasePolicy::Unknown;
        lastEmptyBrowseExplicitSource_ = false;

        for (const auto& key : removedKeys) folderBrowse_.EraseFolderFingerprint(key);
        folderBrowse_.EraseCompanionEntries(removedKeys, affectedStems,
            [&](const std::wstring& path) { return LogicalCacheKey(path); });
        for (const auto& [rawKey, stem, rasterPath] : pendingCompanionPairs) {
            folderBrowse_.UpsertCompanionPair(rawKey, stem, rasterPath);
        }
        photoAssets_.erase(std::remove_if(photoAssets_.begin(), photoAssets_.end(),
            [&](const fasticc::PhotoAsset& asset) {
                return removedKeys.count(asset.displayKey) != 0u ||
                    demotedStandaloneRawKeys.count(asset.displayKey) != 0u;
            }), photoAssets_.end());
        for (auto& asset : photoAssets_) {
            if (!asset.rawPath.empty() && removedKeys.count(LogicalCacheKey(asset.rawPath)) != 0u) {
                asset.rawPath.clear();
                asset.rawIdentity = {};
            }
        }
        for (const auto& [path, identity] : publishedValidated) {
            const auto key = LogicalCacheKey(path);
            if (companionHiddenMode && IsRawExtension(path) &&
                hiddenCompanionRawKeys.count(key) != 0u) {
                // Hidden companion identity updates its paired visible PhotoAsset if present.
                const auto stem = ThumbnailAssetKey(path);
                for (auto& asset : photoAssets_) {
                    if (ThumbnailAssetKey(asset.displayPath) == stem) {
                        asset.rawPath = path;
                        asset.rawIdentity = identity;
                    }
                }
                UpsertPublishedBrowsePath(path, identity, policy, false);
                continue;
            }
            const bool isNew = !folderBrowse_.FindNavigationIndex(key);
            UpsertPublishedBrowsePath(path, identity, policy, isNew);
            if (isNew) {
                for (const auto& [addPath, pairedRaw] : visibleAdditions) {
                    if (LogicalCacheKey(addPath) == key) {
                        for (auto& asset : photoAssets_) {
                            if (asset.displayKey == key) {
                                asset.displayIdentity = identity;
                                if (pairedRaw) {
                                    asset.rawPath = pairedRaw->first;
                                    asset.rawIdentity = pairedRaw->second;
                                }
                                break;
                            }
                        }
                        break;
                    }
                }
            }
        }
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
            ShowToast(L"文件夹扫描失败，无法切换图片", fasticc::UiToastKind::WarningOrError);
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

    std::optional<std::wstring> ExplorerWrappedBoundaryPath(const std::wstring& current, int direction) const {
        const auto& window = folderBrowse_.OrderWindow();
        if (direction == 0 || !IsCompleteExplorerOrderWindow(window) ||
            !IsWindow(reinterpret_cast<HWND>(window.sourceWindowHandle))) {
            return std::nullopt;
        }
        const auto key = LogicalCacheKey(current);
        const bool foundCurrent = std::any_of(window.items.begin(), window.items.end(), [&](const auto& item) {
            return item.logicalPathKey == key;
        });
        if (!foundCurrent) return std::nullopt;
        const auto acceptItem = [this](const fasticc::ExplorerOrderWindowItem& item) {
            return item.regularFile &&
                fasticc::IsBrowseableFileExtension(item.displayPath) &&
                BrowseContentKindForPath(item.displayPath) == BrowseContentKind::Image2D;
        };
        if (direction > 0) {
            for (const auto& item : window.items) {
                if (acceptItem(item)) return item.displayPath;
            }
        } else {
            for (auto it = window.items.rbegin(); it != window.items.rend(); ++it) {
                if (acceptItem(*it)) return it->displayPath;
            }
        }
        return std::nullopt;
    }

    bool MaybeExtendExplorerOrder(int direction, bool forceEdgeExtend = false) {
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
        if (!hasMore || (!forceEdgeExtend && distance > 96u)) return false;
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

    bool NormalBrowseThumbnailOrderProjectionActive() const noexcept {
        if (workspaceMode_ != WorkspaceMode::Normal || files_.empty() ||
            normalThumbnailRecursiveSearchActive_) {
            return false;
        }
        const auto& filter = folderBrowse_.ThumbnailFilter();
        const bool hasFilterOrSimilarity = filter.Active() || filter.similarityEnabled;
        const bool hasCustomSort = folderBrowse_.ThumbnailSort() != fasticc::ThumbnailSortMode::Explorer;
        if (!hasFilterOrSimilarity && !hasCustomSort) return false;
        const std::wstring thumbDir = ThumbnailCommittedDirectory();
        return thumbDir.empty() || SamePath(thumbDir, ActiveBrowseDirectoryPath());
    }

    std::optional<std::size_t> ResolveThumbnailProjectedBrowseStep(
        std::size_t baseFileIndex, int direction, std::uint64_t stepCount = 1u, bool allowWrap = true) const {
        if (!NormalBrowseThumbnailOrderProjectionActive() || direction == 0 || stepCount == 0u ||
            baseFileIndex >= files_.size()) {
            return std::nullopt;
        }
        const auto& sourceFiles = NormalThumbnailBrowserSourceFiles();
        const auto& candidates = NormalThumbnailBrowserCandidateIndices();
        if (candidates.empty()) return std::nullopt;

        const bool sameVector = (&sourceFiles == &files_);
        std::unordered_map<LogicalPathKey, std::size_t> fallbackMap;
        const auto resolveFileIndex = [&](std::size_t srcIdx) -> std::optional<std::size_t> {
            if (sameVector) {
                return srcIdx < files_.size() ? std::optional<std::size_t>(srcIdx) : std::nullopt;
            }
            if (srcIdx >= sourceFiles.size()) return std::nullopt;
            const auto key = LogicalCacheKey(sourceFiles[srcIdx]);
            if (const auto found = folderBrowse_.FindNavigationIndex(key)) {
                if (*found < files_.size() && LogicalCacheKey(files_[*found]) == key) return found;
            }
            if (fallbackMap.empty()) {
                fallbackMap.reserve(files_.size());
                for (std::size_t i = 0u; i < files_.size(); ++i) {
                    fallbackMap.emplace(LogicalCacheKey(files_[i]), i);
                }
            }
            const auto it = fallbackMap.find(key);
            return it == fallbackMap.end() ? std::nullopt : std::optional<std::size_t>(it->second);
        };

        const bool groupActive = RawJpegGroupNavigationActive();
        const auto baseOther = groupActive ? folderBrowse_.OtherMember(baseFileIndex) : std::nullopt;

        std::vector<std::size_t> sequence;
        sequence.reserve(candidates.size());
        std::optional<std::size_t> currentPos;
        for (const std::size_t srcIdx : candidates) {
            const auto resolved = resolveFileIndex(srcIdx);
            if (!resolved || *resolved >= files_.size()) continue;
            const std::size_t idx = *resolved;
            const bool isCurrent = (idx == baseFileIndex) || (baseOther && idx == *baseOther);
            if (groupActive && !isCurrent && !IsRawJpegGroupRepresentative(idx)) continue;
            if (isCurrent && !currentPos) {
                currentPos = sequence.size();
                sequence.push_back(baseFileIndex);
            } else if (!isCurrent) {
                sequence.push_back(idx);
            }
        }
        if (sequence.empty()) return std::nullopt;
        if (!currentPos) {
            return direction > 0 ? sequence.front() : sequence.back();
        }
        if (sequence.size() == 1u) {
            return baseFileIndex;
        }

        const std::size_t count = sequence.size();
        if (!allowWrap) {
            if (direction > 0) {
                if (*currentPos + stepCount >= count) return std::nullopt;
                return sequence[*currentPos + static_cast<std::size_t>(stepCount)];
            } else {
                if (*currentPos < stepCount) return std::nullopt;
                return sequence[*currentPos - static_cast<std::size_t>(stepCount)];
            }
        }
        const std::size_t offset = static_cast<std::size_t>(stepCount % count);
        const std::size_t nextPos = direction > 0
            ? (*currentPos + offset) % count
            : (*currentPos + count - offset) % count;
        return sequence[nextPos];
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
            if (const auto projected = ResolveThumbnailProjectedBrowseStep(target, replayDirection, stepsRemaining, true)) {
                target = *projected;
                stepsRemaining = 0u;
                break;
            }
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
                if (const auto wrapped = ExplorerWrappedBoundaryPath(files_[target], replayDirection)) {
                    if (const auto index = NavigationIndexForPath(*wrapped)) {
                        const auto currentOther = groupNavigationActive
                            ? folderBrowse_.OtherMember(target) : std::nullopt;
                        const bool sameGroupTarget = currentOther && *currentOther == *index;
                        if (*index == target || sameGroupTarget) {
                            stepsRemaining = 0u;
                            break;
                        }
                        if (!groupNavigationActive || IsRawJpegGroupRepresentative(*index)) {
                            target = *index;
                            --stepsRemaining;
                            continue;
                        }
                        if (groupNavigationActive) {
                            const std::size_t resolvedGroupTarget =
                                folderBrowse_.PreferredRawJpegMember(*index).value_or(*index);
                            if (resolvedGroupTarget == target ||
                                (currentOther && resolvedGroupTarget == *currentOther)) {
                                stepsRemaining = 0u;
                                break;
                            }
                            target = resolvedGroupTarget;
                            --stepsRemaining;
                            continue;
                        }
                    }
                    folderBrowse_.OrderWindow() = {};
                    fasticc::AppendDiagnosticLogVerbose(
                        L"ORDER_FALLBACK_LOCAL", L"reason=order-path-not-indexed");
                } else if (folderBrowse_.OrderWindow().usable()) {
                    const auto& window = folderBrowse_.OrderWindow();
                    const bool hasMore = replayDirection < 0
                        ? window.windowStartIndex > 0u
                        : window.windowEndIndex < window.totalItemCount;
                    if (hasMore && !explorerOrderPending_) {
                        MaybeExtendExplorerOrder(replayDirection, true);
                    }
                    if (folderBrowse_.OrderWindow().usable()) {
                        stepsRemaining = 0u;
                        break;
                    }
                }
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
