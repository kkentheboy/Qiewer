// A bounded, explicitly controlled cache/resource seam in the real
// ViewerApp window.  It exercises the production cache maintenance entry and
// the same quota propagation used by settings/periodic observation.  Ordinary
// runs cannot invoke this method.
    int RunControlledCacheBudgetTests() {
        if (!ControlledGuiValidationMode()) return -1;

        int failures = 0;
        int checks = 0;
        const auto check = [&](bool value, const wchar_t* label) {
            ++checks;
            if (!value) ++failures;
            fasticc::AppendDiagnosticLog(
                L"CACHE_BUDGET_TEST", std::wstring(value ? L"PASS " : L"FAIL ") + label);
        };

        const std::uint64_t savedTotalPhys = controlledTotalPhysBytes_;
        const std::uint64_t savedAvailablePhys = controlledAvailablePhysBytes_;
        const std::size_t savedConfiguredCacheBytes = imageCache_.MaximumCacheBytes().load();
        const auto restoreMemoryOverride = [&]() {
            controlledTotalPhysBytes_ = savedTotalPhys;
            controlledAvailablePhysBytes_ = savedAvailablePhys;
            imageCache_.MaximumCacheBytes().store(savedConfiguredCacheBytes);
            UpdateResourceBudgetQuotas();
        };

        // This calls the same production maintenance method used by Settings
        // confirmation.  The controlled harness puts a 20 second watchdog
        // around the window message, so a recursive cache lock cannot be
        // hidden by a unit-only helper call.
        imageCache_.MaximumCacheBytes().store(
            fasticc::runtime::kMaximumCacheMegabytes * 1024u * 1024u);
        UpdateResourceBudgetQuotas();
        MaintainCachesAfterAcceptedSettings(false);
        check(true, L"settings cache maintenance returns");

        // Drive the real available-memory policy through a controlled input
        // seam.  No host memory pressure is created and the override is
        // restored before the controlled run returns.
        controlledTotalPhysBytes_ = 16ull * 1024ull * 1024ull * 1024ull;
        controlledAvailablePhysBytes_ = 4ull * 1024ull * 1024ull * 1024ull;
        resourceBudgetLastRefreshAt_ = 0u;
        ObserveResourceBudgetsIfDue(GetTickCount64());
        const std::size_t highCpuQuota = MaximumCpuCacheBytes();
        const std::size_t registeredCpuQuota = imageCache_.CpuAdmissionBytesSnapshot();
        const auto coordinatorHasCpuQuota = [&](std::size_t expected) {
            for (const auto& snapshot : resourceBudgetCoordinator_.Snapshot()) {
                if (snapshot.ownerId == cpuResourceBudgetOwner_) {
                    return snapshot.softQuotaBytes == expected;
                }
            }
            return false;
        };
        check(highCpuQuota != 0u && registeredCpuQuota == highCpuQuota,
            L"dynamic quota publishes effective CPU admission");
        check(cpuResourceBudgetOwner_ != 0u && coordinatorHasCpuQuota(highCpuQuota),
            L"periodic observation updates the registered CPU owner quota");

        controlledAvailablePhysBytes_ = 1ull * 1024ull * 1024ull * 1024ull;
        resourceBudgetLastRefreshAt_ = 0u;
        ObserveResourceBudgetsIfDue(GetTickCount64());
        const std::size_t lowCpuQuota = MaximumCpuCacheBytes();
        check(lowCpuQuota < highCpuQuota && imageCache_.CpuAdmissionBytesSnapshot() == lowCpuQuota,
            L"available-memory drop lowers CPU quota before usage sampling");
        check(cpuResourceBudgetOwner_ != 0u && coordinatorHasCpuQuota(lowCpuQuota),
            L"second periodic observation propagates the lower owner quota");

        // Cache-local pressure policy: current and active presentation floors,
        // neighbour tiering, hard release, and sole non-current eviction.
        const auto identity = [&]() {
            fasticc::FileIdentityRecord value{};
            value.valid = true;
            value.normalizedPath = L"controlled-cache-budget";
            return value;
        }();
        const auto makeImage = [](std::size_t bytes, bool proxy) {
            auto image = std::make_shared<fasticc::DecodedImage>();
            image->width = static_cast<UINT>(std::max<std::size_t>(1u, bytes / 4u));
            image->height = 1u;
            image->displayProxy = proxy;
            image->srgbPixels.resize(bytes / 2u);
            image->displayPixels.resize(bytes - bytes / 2u);
            return image;
        };
        const auto key = [](const wchar_t* path) {
            return fasticc::MakeLogicalPathKey(path, L"C:\\controlled-cache", fasticc::PathCasePolicy::Insensitive);
        };

        {
            fasticc::ImageCacheRuntime cache;
            cache.StoreCpuImage(key(L"current"), makeImage(100u, true), identity, true);
            cache.StoreCpuImage(key(L"neighbour"), makeImage(100u, true), identity, false);
            cache.StoreCpuImage(key(L"distant"), makeImage(100u, true), identity, false);
            cache.SetPrefetchProtection(key(L"current"), {key(L"neighbour")}, {key(L"distant")});
            const auto soft = cache.TrimCpuCache(10u, 250u, fasticc::TrimPressureMode::Soft);
            check(cache.PeekCpuImage(key(L"current")) && cache.PeekCpuImage(key(L"neighbour")) &&
                    !cache.PeekCpuImage(key(L"distant")) && !soft.OverLimit(),
                L"soft reclaim keeps current and immediate neighbour");
            const auto hard = cache.TrimCpuCache(10u, 50u, fasticc::TrimPressureMode::Hard);
            check(cache.PeekCpuImage(key(L"current")) && !cache.PeekCpuImage(key(L"neighbour")) &&
                    hard.stillOverBytes == 50u,
                L"hard reclaim releases non-current neighbour and reports residual");
        }

        {
            fasticc::ImageCacheRuntime cache;
            cache.StoreCpuImage(key(L"only-prefetch"), makeImage(100u, true), identity, false);
            const auto outcome = cache.TrimCpuCache(10u, 1u, fasticc::TrimPressureMode::Soft);
            check(!cache.PeekCpuImage(key(L"only-prefetch")) && outcome.afterBytes == 0u,
                L"sole non-current proxy is evictable under soft pressure");
        }

        {
            fasticc::ImageCacheRuntime cache;
            cache.StoreCpuImage(key(L"old-visible"), makeImage(100u, true), identity, true);
            cache.SetActivePresentationPath(key(L"old-visible"));
            cache.StoreCpuImage(key(L"new-target"), makeImage(100u, true), identity, true);
            const auto protectedOutcome = cache.TrimCpuCache(10u, 100u, fasticc::TrimPressureMode::Soft);
            check(cache.PeekCpuImage(key(L"old-visible")) && cache.PeekCpuImage(key(L"new-target")) &&
                    protectedOutcome.stillOverBytes == 100u,
                L"active presentation survives logical target advance");
            cache.ClearActivePresentationPath();
            cache.TrimCpuCache(10u, 100u, fasticc::TrimPressureMode::Soft);
            check(!cache.PeekCpuImage(key(L"old-visible")),
                L"released active presentation becomes reclaimable");
        }

        restoreMemoryOverride();

        // Exercise the clear-memory branch through the same production helper
        // used after a Settings dialog is accepted.  It starts the existing
        // owned auxiliary cleanup path; the window's normal message loop owns
        // its completion message and shutdown join.
        const bool clearAlreadyBusy = cacheClearBusy_.load(std::memory_order_acquire);
        controlledCacheClearBranchEntered_ = false;
        MaintainCachesAfterAcceptedSettings(true);
        check(controlledCacheClearBranchEntered_,
            L"settings clear-memory branch enters production helper");
        if (!clearAlreadyBusy) {
            check(cacheClearBusy_.load(std::memory_order_acquire) || shuttingDown_.load(),
                L"settings clear-memory branch enters owned cleanup");
        }
        fasticc::AppendDiagnosticLog(
            L"CACHE_BUDGET_TEST",
            L"SUMMARY checks=" + std::to_wstring(checks) + L" failures=" + std::to_wstring(failures));
        return failures == 0 ? 0 : 1;
    }
