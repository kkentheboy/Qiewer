// Controlled, project-local format loading seam.  The production ViewerApp
// owns the decode, cache and D2D helpers exercised here; this method only
// exposes a bounded observation entry point for WM_APP+77 case 15.
int RunControlledViewObservation() {
    if (!ControlledGuiValidationMode() || !currentImage_ || !bitmap_ ||
        !currentImageMatchesSource_ ||
        !SamePath(displayedSourceIdentityPath_, CurrentSourcePath())) return -1;
    fasticc::AppendDiagnosticLog(L"VIEW_OBSERVATION",
        L"fit=" + std::to_wstring(fitMode_ ? 1 : 0) +
        L" zoom=" + std::to_wstring(actualZoom_) +
        L" decodedWidth=" + std::to_wstring(currentImage_->width) +
        L" sourceWidth=" + std::to_wstring(currentImage_->sourceWidth) +
        L" animated=" + std::to_wstring(currentImage_->IsAnimated() ? 1 : 0) +
        L" animationSource=" + std::to_wstring(currentImage_->animationSource ? 1 : 0) +
        L" frame=" + std::to_wstring(currentAnimationFrame_) +
        L" path=" + CurrentSourcePath());
    return 0;
}

int RunControlledFormatLoadingTests() {
    if (!ControlledGuiValidationMode()) return -1;

    auto readEnvironment = [](const wchar_t* name) {
        DWORD length = GetEnvironmentVariableW(name, nullptr, 0u);
        if (length == 0u) return std::wstring{};
        std::vector<wchar_t> buffer(static_cast<std::size_t>(length), L'\0');
        const DWORD copied = GetEnvironmentVariableW(name, buffer.data(), length);
        return copied == 0u || copied >= length
            ? std::wstring{}
            : std::wstring(buffer.data(), copied);
    };

    const std::wstring controlledRoot = readEnvironment(L"QIEWER_CONTROLLED_GUI_TEST_ROOT");
    if (controlledRoot.empty()) return -1;

    const std::filesystem::path root(controlledRoot);
    const std::wstring requestedSample = readEnvironment(L"QIEWER_FORMAT_LOADING_SAMPLE");
    const std::filesystem::path samplePath = requestedSample.empty()
        ? std::filesystem::path(CurrentSourcePath())
        : std::filesystem::path(requestedSample);
    const std::filesystem::path outputPath = root / L"format-loading-result.json";
    wchar_t moduleBuffer[32768]{};
    const DWORD moduleLength = GetModuleFileNameW(
        nullptr, moduleBuffer, static_cast<DWORD>(std::size(moduleBuffer)));
    const std::filesystem::path projectRoot = moduleLength != 0u &&
        moduleLength < std::size(moduleBuffer)
        ? std::filesystem::path(moduleBuffer).parent_path().parent_path()
        : std::filesystem::path{};
    std::error_code pathError;
    const std::filesystem::path normalizedRoot = projectRoot.empty()
        ? std::filesystem::path{}
        : std::filesystem::weakly_canonical(projectRoot, pathError);
    const std::filesystem::path normalizedSample = samplePath.empty()
        ? std::filesystem::path{}
        : std::filesystem::weakly_canonical(samplePath, pathError);
    const std::filesystem::path normalizedOutput = outputPath.empty()
        ? std::filesystem::path{}
        : std::filesystem::weakly_canonical(outputPath.parent_path(), pathError) /
            outputPath.filename();
    const auto insideProject = [&](const std::filesystem::path& candidate) {
        if (candidate.empty() || normalizedRoot.empty()) return false;
        const std::filesystem::path relative = candidate.lexically_relative(normalizedRoot);
        if (relative.empty() || relative == L"..") return false;
        const std::wstring text = relative.wstring();
        return text.rfind(L"..\\", 0u) != 0u && text.rfind(L"../", 0u) != 0u;
    };
    if (samplePath.empty() || !std::filesystem::is_regular_file(samplePath) ||
        !std::filesystem::is_directory(root) || !insideProject(normalizedSample) ||
        !insideProject(normalizedRoot) || !insideProject(normalizedOutput)) {
        return -1;
    }

    auto toUtf8 = [](const std::wstring& value) {
        if (value.empty()) return std::string{};
        const int required = WideCharToMultiByte(
            CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
            nullptr, 0, nullptr, nullptr);
        if (required <= 0) return std::string{};
        std::string output(static_cast<std::size_t>(required), '\0');
        if (WideCharToMultiByte(
                CP_UTF8, WC_ERR_INVALID_CHARS, value.data(), static_cast<int>(value.size()),
                output.data(), required, nullptr, nullptr) <= 0) {
            return std::string{};
        }
        return output;
    };
    auto jsonEscape = [&](const std::wstring& value) {
        const std::string utf8 = toUtf8(value);
        std::string escaped;
        escaped.reserve(utf8.size() + 8u);
        for (const unsigned char character : utf8) {
            switch (character) {
                case '\\': escaped += "\\\\"; break;
                case '"': escaped += "\\\""; break;
                case '\b': escaped += "\\b"; break;
                case '\f': escaped += "\\f"; break;
                case '\n': escaped += "\\n"; break;
                case '\r': escaped += "\\r"; break;
                case '\t': escaped += "\\t"; break;
                default:
                    if (character < 0x20u) {
                        escaped += "\\u00";
                        constexpr char hex[] = "0123456789abcdef";
                        escaped.push_back(hex[(character >> 4u) & 0x0fu]);
                        escaped.push_back(hex[character & 0x0fu]);
                    } else {
                        escaped.push_back(static_cast<char>(character));
                    }
                    break;
            }
        }
        return escaped;
    };
    auto routeName = [](qiewer::integration::BrowseRoute route) {
        switch (route) {
            case qiewer::integration::BrowseRoute::QiewerRaster: return std::wstring(L"QiewerRaster");
            case qiewer::integration::BrowseRoute::DeferredPreview2D: return std::wstring(L"DeferredPreview2D");
            case qiewer::integration::BrowseRoute::ModelPlaceholder: return std::wstring(L"ModelPlaceholder");
            case qiewer::integration::BrowseRoute::Reject: break;
        }
        return std::wstring(L"Reject");
    };
    auto hresultValue = [](HRESULT value) {
        return static_cast<long long>(static_cast<LONG>(value));
    };

    const auto route = qiewer::integration::DecideBrowseRoute(samplePath.wstring(), false);
    const FileIdentityRecord sourceIdentity = QueryFileIdentity(samplePath.wstring());
    const std::uint64_t deadlineOverride = [&]() {
        const std::wstring value = readEnvironment(L"QIEWER_FORMAT_LOADING_DEADLINE_MS");
        if (value.empty()) return std::uint64_t{12000u};
        wchar_t* end = nullptr;
        const unsigned long long parsed = std::wcstoull(value.c_str(), &end, 10);
        if (!end || *end != L'\0' || parsed < 1000ull || parsed > 120000ull) {
            return std::uint64_t{12000u};
        }
        return static_cast<std::uint64_t>(parsed);
    }();

    std::shared_ptr<DecodedImage> firstFrame;
    std::shared_ptr<DecodedImage> bounded;
    std::shared_ptr<DecodedImage> native;
    fasticc::RawPreviewAuthority firstFrameAuthority = fasticc::RawPreviewAuthority::Unknown;
    fasticc::RawPreviewAuthority boundedAuthority = fasticc::RawPreviewAuthority::Unknown;
    fasticc::RawPreviewAuthority nativeAuthority = fasticc::RawPreviewAuthority::Unknown;
    HRESULT firstFrameHr = E_FAIL;
    HRESULT boundedHr = E_FAIL;
    HRESULT nativeHr = E_FAIL;
    ULONGLONG firstFrameElapsed = 0u;
    ULONGLONG boundedElapsed = 0u;
    ULONGLONG nativeElapsed = 0u;
    bool firstFrameException = false;
    bool boundedException = false;
    bool nativeException = false;
    const bool routeSupported =
        route.route == qiewer::integration::BrowseRoute::QiewerRaster;

    std::wstring sampleExtension = samplePath.extension().wstring();
    std::transform(sampleExtension.begin(), sampleExtension.end(), sampleExtension.begin(),
        [](wchar_t character) { return static_cast<wchar_t>(std::towlower(character)); });
    const bool firstFrameFormatFamily = sampleExtension == L".webp" ||
        sampleExtension == L".tif" || sampleExtension == L".tiff";

    const auto decode = [&](UINT maximumEdge,
                            bool backgroundPrefetch,
                            bool foregroundPreview,
                            std::shared_ptr<DecodedImage>& image,
                            fasticc::RawPreviewAuthority& authority,
                            HRESULT& result,
                            ULONGLONG& elapsed,
                            bool& hadException) {
        image.reset();
        authority = fasticc::RawPreviewAuthority::Unknown;
        hadException = false;
        const ULONGLONG started = GetTickCount64();
        const ULONGLONG deadline = started + deadlineOverride;
        const auto cancelled = [deadline]() {
            return GetTickCount64() >= deadline;
        };
        try {
            result = DecodePath(
                wicFactory_, samplePath.wstring(), monitorProfilePath_, image,
                maximumEdge, false, backgroundPrefetch, cancelled, {}, foregroundPreview,
                &authority, 1024u, 768u);
        } catch (...) {
            hadException = true;
            result = E_FAIL;
            image.reset();
        }
        elapsed = GetTickCount64() >= started ? GetTickCount64() - started : 0u;
    };

    const bool identityBefore = sourceIdentity.valid;
    if (routeSupported) {
        // This is the production foreground feedback request. It is a complete
        // source-identified first frame, but its codec-selected sample may be
        // smaller than the later bounded Fit request. Do not relabel bounded
        // or Native output as this observation.
        decode(1024u, false, true, firstFrame, firstFrameAuthority,
            firstFrameHr, firstFrameElapsed, firstFrameException);
    }
    const FileIdentityRecord firstFrameAfterIdentity = QueryFileIdentity(samplePath.wstring());
    const bool firstFrameIdentityStable = identityBefore && firstFrameAfterIdentity.valid &&
        SameFileIdentity(sourceIdentity, firstFrameAfterIdentity);
    const bool firstFramePixels = firstFrame && firstFrame->width > 0u &&
        firstFrame->height > 0u &&
        (!firstFrame->srgbPixels.empty() || !firstFrame->displayPixels.empty());
    const bool firstFrameSourceIsLarger = firstFramePixels && firstFrame->sourceWidth > 0u &&
        firstFrame->sourceHeight > 0u &&
        (firstFrame->sourceWidth > firstFrame->width ||
            firstFrame->sourceHeight > firstFrame->height);
    // Extension family is only a scope hint. The actual terminal capability is
    // established by the decoder metadata and output flags, so unsupported
    // WebP/TIFF variants remain a normal fallback observation.
    const bool firstFrameSupported = routeSupported && firstFrameFormatFamily &&
        firstFrameIdentityStable && firstFramePixels && firstFrame->firstFrameOnly &&
        firstFrame->displayProxy && firstFrameSourceIsLarger;
    bool firstFrameWhenSourceFitsViewport = true;
    if (firstFrameSupported) {
        // Reproduce a large desktop where Fit would otherwise return Native:
        // first-frame intent must still select the small codec output.
        std::shared_ptr<DecodedImage> desktopFirst;
        const ULONGLONG deadline = GetTickCount64() + deadlineOverride;
        const auto cancelled = [deadline]() { return GetTickCount64() >= deadline; };
        const HRESULT desktopHr = DecodePath(wicFactory_, samplePath.wstring(), monitorProfilePath_,
            desktopFirst, std::max(firstFrame->sourceWidth, firstFrame->sourceHeight),
            false, false, cancelled, {}, true, nullptr,
            firstFrame->sourceWidth, firstFrame->sourceHeight);
        firstFrameWhenSourceFitsViewport = SUCCEEDED(desktopHr) && desktopFirst &&
            desktopFirst->firstFrameOnly && desktopFirst->displayProxy &&
            std::max(desktopFirst->width, desktopFirst->height) <= 512u &&
            desktopFirst->sourceWidth == firstFrame->sourceWidth &&
            desktopFirst->sourceHeight == firstFrame->sourceHeight;
    }
    const std::wstring firstFrameStatus = !routeSupported
        ? L"UNAVAILABLE"
        : !firstFrameFormatFamily
            ? L"NOT_APPLICABLE"
            : firstFrameSupported
                ? L"SUPPORTED"
                : (firstFramePixels ? L"FALLBACK" : L"UNAVAILABLE");

    FileIdentityRecord firstFrameStoredIdentity{};
    fasticc::CpuProxyLookupResult firstFrameCacheLookup{};
    fasticc::CpuProxyLookupResult firstFrameCacheAfterFitLookup{};
    fasticc::CpuProxyLookupResult firstFrameCacheAfterNativeLookup{};
    const auto cacheSourceGeometryMatches = [](const std::shared_ptr<DecodedImage>& resident,
                                               const std::shared_ptr<DecodedImage>& requested) {
        if (!resident || !requested) return false;
        if (resident->sourceWidth != 0u && requested->sourceWidth != 0u &&
            resident->sourceWidth != requested->sourceWidth) return false;
        if (resident->sourceHeight != 0u && requested->sourceHeight != 0u &&
            resident->sourceHeight != requested->sourceHeight) return false;
        return true;
    };
    const auto cacheQualityAtLeast = [&](const std::shared_ptr<DecodedImage>& resident,
                                         const std::shared_ptr<DecodedImage>& requested) {
        return resident && requested && cacheSourceGeometryMatches(resident, requested) &&
            resident->width >= requested->width && resident->height >= requested->height;
    };
    const auto cacheProxyMatches = [&](const fasticc::CpuProxyLookupResult& lookup,
                                       const std::shared_ptr<DecodedImage>& requested) {
        return lookup.image && lookup.identity.valid &&
            SameFileIdentity(sourceIdentity, lookup.identity) &&
            lookup.image->displayProxy && cacheQualityAtLeast(lookup.image, requested);
    };
    bool firstFrameCacheStore = false;
    bool firstFrameCacheLookupOk = false;
    bool firstFrameCacheAfterFitLookupOk = false;
    bool firstFrameCacheAfterNativeLookupOk = false;
    bool firstFrameCacheNotDowngraded = true;
    if (identityBefore && firstFramePixels && firstFrameIdentityStable &&
        firstFrameFormatFamily && firstFrame->firstFrameOnly) {
        firstFrameStoredIdentity = StoreCachedImage(
            samplePath.wstring(), firstFrame, &sourceIdentity, firstFrameAuthority);
        firstFrameCacheLookup = imageCache_.LookupInteractiveDisplayProxy(
            LogicalCacheKey(samplePath.wstring()), sourceIdentity);
        firstFrameCacheStore = firstFrameStoredIdentity.valid;
        // The cache may already hold a larger first-frame payload from startup.
        // StoreCpuImageLocked deliberately keeps that resident instead of
        // downgrading it to this decode's smaller sample. Validate the logical
        // source, proxy quality, and first-frame state; never require object
        // identity with the transient DecodePath result.
        firstFrameCacheLookupOk = cacheProxyMatches(firstFrameCacheLookup, firstFrame) &&
            (firstFrameCacheLookup.image->firstFrameOnly == firstFrame->firstFrameOnly ||
             !firstFrameCacheLookup.image->firstFrameOnly);
    }

    if (routeSupported) {
        decode(1024u, true, false, bounded, boundedAuthority, boundedHr, boundedElapsed,
            boundedException);
    }
    const FileIdentityRecord boundedAfterIdentity = QueryFileIdentity(samplePath.wstring());
    const bool boundedIdentityStable = identityBefore && boundedAfterIdentity.valid &&
        SameFileIdentity(sourceIdentity, boundedAfterIdentity);

    bool boundedPixels = bounded && bounded->width > 0u && bounded->height > 0u &&
        (!bounded->srgbPixels.empty() || !bounded->displayPixels.empty());
    FileIdentityRecord boundedStoredIdentity{};
    FileIdentityRecord boundedCacheIdentity{};
    FileIdentityRecord boundedViewportIdentity{};
    fasticc::CpuProxyLookupResult boundedInteractiveCache{};
    std::shared_ptr<DecodedImage> boundedCache;
    std::shared_ptr<DecodedImage> boundedViewport;
    bool cpuStore = false;
    bool cpuLookup = false;
    bool viewportLookup = false;
    bool gpuStore = false;
    bool gpuLookup = false;
    bool renderTargetAvailable = false;
    if (identityBefore && boundedPixels && boundedIdentityStable) {
        boundedStoredIdentity = StoreCachedImage(
            samplePath.wstring(), bounded, &sourceIdentity, boundedAuthority);
        boundedCache = GetCachedImage(samplePath.wstring(), true, &boundedCacheIdentity);
        // GetCachedImage applies the live window's viewport-ready policy. The
        // case15 seam requests a fixed 1024x768 Fit and must also observe an
        // already-resident larger proxy when the live window is larger than
        // that request. Use the cache owner's source/quality lookup as the
        // fallback; it does not weaken the identity or quality assertion.
        if (!boundedCache) {
            boundedInteractiveCache = imageCache_.LookupInteractiveDisplayProxy(
                LogicalCacheKey(samplePath.wstring()), sourceIdentity);
            if (boundedInteractiveCache.image) {
                boundedCache = boundedInteractiveCache.image;
                boundedCacheIdentity = boundedInteractiveCache.identity;
            }
        }
        boundedViewport = GetCachedViewportImage(
            samplePath.wstring(), sourceIdentity, 1024u, 768u, &boundedViewportIdentity);
        cpuStore = boundedStoredIdentity.valid;
        cpuLookup = boundedCache && boundedCacheIdentity.valid &&
            SameFileIdentity(sourceIdentity, boundedCacheIdentity) &&
            cacheQualityAtLeast(boundedCache, bounded);
        viewportLookup = boundedViewport && boundedViewportIdentity.valid &&
            SameFileIdentity(sourceIdentity, boundedViewportIdentity);

        renderTargetAvailable = SUCCEEDED(EnsureRenderTarget()) && renderTarget_ != nullptr;
        if (renderTargetAvailable) {
            gpuStore = CacheNormalGpuBitmap(
                samplePath.wstring(), bounded, &sourceIdentity, boundedAuthority);
            ID2D1Bitmap* acquired = nullptr;
            gpuLookup = AcquireNormalGpuBitmap(
                samplePath.wstring(), bounded, &acquired, &sourceIdentity);
            SafeRelease(acquired);
        }
    }

    // The bounded Fit request must supersede a smaller terminal first frame in
    // the existing interactive proxy slot. Keep the lookup separate from
    // GetCachedImage so this observation cannot accidentally accept Native.
    if (firstFrameSupported && boundedPixels && boundedIdentityStable) {
        firstFrameCacheAfterFitLookup = imageCache_.LookupInteractiveDisplayProxy(
            LogicalCacheKey(samplePath.wstring()), sourceIdentity);
        firstFrameCacheAfterFitLookupOk = cacheProxyMatches(
            firstFrameCacheAfterFitLookup, bounded);
        firstFrameCacheNotDowngraded = firstFrameCacheStore && firstFrameCacheLookupOk &&
            firstFrameCacheAfterFitLookupOk &&
            cacheQualityAtLeast(firstFrameCacheAfterFitLookup.image, bounded) &&
            (!firstFrameCacheAfterFitLookup.image->firstFrameOnly ||
                (firstFrameCacheAfterFitLookup.image->width > firstFrame->width ||
                 firstFrameCacheAfterFitLookup.image->height > firstFrame->height));
    }

    // A separate foreground/native request proves the quality replacement path.
    // It intentionally does not reuse the bounded result or relabel it as Native.
    if (routeSupported && boundedPixels) {
        decode(0u, false, false, native, nativeAuthority, nativeHr, nativeElapsed,
            nativeException);
    }
    const FileIdentityRecord nativeAfterIdentity = QueryFileIdentity(samplePath.wstring());
    const bool nativeIdentityStable = identityBefore && nativeAfterIdentity.valid &&
        SameFileIdentity(sourceIdentity, nativeAfterIdentity);
    const bool nativePixels = native && native->width > 0u && native->height > 0u &&
        (!native->srgbPixels.empty() || !native->displayPixels.empty());
    FileIdentityRecord nativeCacheIdentity{};
    std::shared_ptr<DecodedImage> nativeCache;
    fasticc::CpuNativeLookupResult nativeCpu{};
    fasticc::CpuProxyLookupResult nativeAnimationCache{};
    fasticc::RawPreviewAuthority nativeCachedAuthority =
        fasticc::RawPreviewAuthority::Unknown;
    bool nativeStore = false;
    bool nativeLookup = false;
    bool nativeDisplayLookup = false;
    bool nativeAnimationLookup = false;
    bool nativeRawPreviewLookup = false;
    bool nativeGpuStore = false;
    bool nativeGpuLookup = false;
    bool qualityReplacement = true;
    // Animated Native playback must own a writable presentation bitmap. Keep
    // the retained frame-0 cache object observable so this controlled process
    // can catch CopyFromMemory mutating the cache entry itself.
    bool animationGpuIsolationApplicable = false;
    bool animationGpuIsolation = false;
    bool animationGpuMutationResult = false;
    bool animationGpuPresentResult = false;
    bool animationGpuRetainedLookup = false;
    bool animationGpuCacheStable = false;
    bool animationGpuDisplayedDistinct = false;
    bool animationGpuAcquireResult = false;
    bool animationGpuAcquireDistinct = false;
    std::uintptr_t animationGpuRetainedBitmap = 0u;
    std::uintptr_t animationGpuDisplayedBitmap = 0u;
    std::uintptr_t animationGpuAcquiredBitmap = 0u;
    HRESULT animationGpuCopyHr = E_FAIL;
    const bool nativeAnimatedComplete = nativePixels && native->IsAnimated();
    const bool nativeStatic = nativePixels && !nativeAnimatedComplete &&
        !native->animationSource && !native->displayProxy &&
        !native->sequenceProxy && !native->fromRawPreview;
    const bool nativeRawPreview = nativePixels && native->fromRawPreview;
    const bool nativeAnimatedPartial = nativePixels && native->animationSource &&
        !nativeAnimatedComplete;
    const bool nativeProxyFallback = nativePixels && !nativeStatic &&
        !nativeAnimatedComplete && !nativeRawPreview && !nativeAnimatedPartial;
    const bool nativeQualityAvailable = nativeStatic || nativeAnimatedComplete;
    const std::wstring nativeSemantic = nativeStatic
        ? L"staticNative"
        : (nativeAnimatedComplete
            ? L"animatedComplete"
            : (nativeRawPreview
                ? L"rawPreview"
                : (nativeAnimatedPartial
                    ? L"animatedPartial"
                    : (nativeProxyFallback ? L"proxyFallback" : L"unavailable"))));
    const bool nativeRawAuthorityTrusted = nativeAuthority ==
            fasticc::RawPreviewAuthority::ValidatedEmbedded ||
        nativeAuthority == fasticc::RawPreviewAuthority::ValidatedLibRaw;
    if (identityBefore && nativePixels && boundedIdentityStable && nativeIdentityStable) {
        const bool boundedWasProxy = bounded && bounded->displayProxy;
        const bool nativeIsFull = nativeStatic || nativeAnimatedComplete;
        const FileIdentityRecord storedNativeIdentity = StoreCachedImage(
            samplePath.wstring(), native, &sourceIdentity, nativeAuthority);
        nativeCache = GetCachedImage(samplePath.wstring(), true, &nativeCacheIdentity);
        nativeCpu = imageCache_.LookupNativeCpuImage(
            LogicalCacheKey(samplePath.wstring()), sourceIdentity);
        nativeAnimationCache = imageCache_.LookupAnimationCpuImage(
            LogicalCacheKey(samplePath.wstring()), sourceIdentity);
        nativeStore = storedNativeIdentity.valid;
        nativeDisplayLookup = nativeCache && nativeCacheIdentity.valid &&
            SameFileIdentity(sourceIdentity, nativeCacheIdentity);
        nativeAnimationLookup = nativeAnimationCache.image &&
            nativeAnimationCache.identity.valid &&
            SameFileIdentity(sourceIdentity, nativeAnimationCache.identity) &&
            nativeAnimationCache.image.get() == native.get();
        const bool staticNativeLookup = nativeCpu.image && nativeCpu.identity.valid &&
            SameFileIdentity(sourceIdentity, nativeCpu.identity) &&
            nativeCpu.image.get() == native.get();
        nativeLookup = nativeStatic ? staticNativeLookup : nativeAnimationLookup;
        nativeCachedAuthority = imageCache_.LookupRawPreviewAuthority(
            LogicalCacheKey(samplePath.wstring()), native.get());
        nativeRawPreviewLookup = nativeRawPreview && nativeRawAuthorityTrusted &&
            nativeStore && imageCache_.CanReuseRawPreview(
                LogicalCacheKey(samplePath.wstring()), sourceIdentity,
                std::max(native->width, native->height));
        if (!nativeRawPreview) nativeCachedAuthority = fasticc::RawPreviewAuthority::Unknown;
        if (nativeRawPreview) nativeLookup = false;
        if (nativeAnimatedComplete) nativeLookup = nativeAnimationLookup;
        if (nativeStatic) nativeLookup = staticNativeLookup;
        qualityReplacement = !boundedWasProxy ||
            (nativeStatic && nativeIsFull && nativeLookup && !native->displayProxy) ||
            (nativeAnimatedComplete && nativeIsFull && nativeAnimationLookup);
        if (firstFrameSupported && bounded && bounded->displayProxy) {
            firstFrameCacheAfterNativeLookup = imageCache_.LookupInteractiveDisplayProxy(
                LogicalCacheKey(samplePath.wstring()), sourceIdentity);
            firstFrameCacheAfterNativeLookupOk = cacheProxyMatches(
                firstFrameCacheAfterNativeLookup, bounded) &&
                !firstFrameCacheAfterNativeLookup.image->firstFrameOnly;
            firstFrameCacheNotDowngraded = firstFrameCacheNotDowngraded &&
                firstFrameCacheAfterNativeLookupOk &&
                cacheQualityAtLeast(firstFrameCacheAfterNativeLookup.image, bounded);
        }
        if (renderTargetAvailable) {
            nativeGpuStore = CacheNormalGpuBitmap(
                samplePath.wstring(), native, &sourceIdentity, nativeAuthority);
            ID2D1Bitmap* acquired = nullptr;
            nativeGpuLookup = AcquireNormalGpuBitmap(
                samplePath.wstring(), native, &acquired, &sourceIdentity);
            SafeRelease(acquired);
        }
        // Keep this after the ordinary Native CPU/GPU cache observations. The
        // real foreground path must acquire/display the animation, stop its
        // ticker without resetting the frame, mutate frame 1, and only then
        // may the test inspect the retained cache object. This is a resource
        // identity test; it does not read back or judge monitor pixels.
        animationGpuIsolationApplicable = nativeAnimatedComplete && renderTargetAvailable;
        if (animationGpuIsolationApplicable) {
            const LogicalPathKey animationKey = LogicalCacheKey(samplePath.wstring());
            const std::wstring currentPath = CurrentSourcePath();
            const FileIdentityRecord displayedIdentity = QueryFileIdentity(currentPath);
            const bool currentSourceProtected = SamePath(currentPath, samplePath.wstring()) &&
                sourceIdentity.valid && displayedIdentity.valid &&
                SameFileIdentity(sourceIdentity, displayedIdentity);
            GpuFrameEntry retained{};
            animationGpuRetainedLookup = imageCache_.PeekGpuFrame(animationKey, retained) &&
                retained.bitmap && retained.identity.valid && sourceIdentity.valid &&
                SameFileIdentity(sourceIdentity, retained.identity);
            animationGpuRetainedBitmap = retained.bitmap
                ? reinterpret_cast<std::uintptr_t>(retained.bitmap) : 0u;
            if (currentSourceProtected && animationGpuRetainedLookup &&
                native->animationSrgbFrames.size() > 1u) {
                DisplayLoadedImage(native, &sourceIdentity);
                const bool displayedNative = currentImage_ && currentImage_.get() == native.get() &&
                    currentImageMatchesSource_ && bitmap_ &&
                    SamePath(displayedSourceIdentityPath_, samplePath.wstring()) &&
                    displayedSourceIdentity_.valid &&
                    SameFileIdentity(displayedSourceIdentity_, sourceIdentity);
                if (displayedNative) {
                    StopGifAnimation(false);
                    currentAnimationFrame_ = 1u;
                    const ID2D1Bitmap* bitmapBeforePresent = bitmap_;
                    animationGpuPresentResult = PresentCurrentAnimationFrame();
                    animationGpuDisplayedBitmap = bitmap_
                        ? reinterpret_cast<std::uintptr_t>(bitmap_) : 0u;
                    animationGpuDisplayedDistinct = bitmap_ &&
                        bitmap_ != retained.bitmap;
                    // PresentCurrentAnimationFrame owns the production call.
                    // Repeat the same row copy only to expose its real D2D
                    // HRESULT in this seam; no pixels are read back.
                    const auto& framePixels = native->animationSrgbFrames[1u];
                    if (bitmap_ && !framePixels.empty()) {
                        animationGpuCopyHr = bitmap_->CopyFromMemory(
                            nullptr, framePixels.data(), native->width * 4u);
                    }
                    animationGpuMutationResult = SUCCEEDED(animationGpuCopyHr);
                    if (bitmapBeforePresent && bitmap_ != bitmapBeforePresent) {
                        animationGpuMutationResult = false;
                    }
                    GpuFrameEntry afterMutation{};
                    const bool cacheAfterMutation = imageCache_.PeekGpuFrame(
                        animationKey, afterMutation) && afterMutation.bitmap &&
                        afterMutation.identity.valid && sourceIdentity.valid &&
                        SameFileIdentity(sourceIdentity, afterMutation.identity);
                    animationGpuCacheStable = cacheAfterMutation &&
                        afterMutation.bitmap == retained.bitmap;
                    animationGpuDisplayedDistinct = animationGpuDisplayedDistinct &&
                        cacheAfterMutation && afterMutation.bitmap != bitmap_;
                    ID2D1Bitmap* acquiredPlayback = nullptr;
                    animationGpuAcquireResult = AcquireNormalGpuBitmap(
                        samplePath.wstring(), native, &acquiredPlayback, &sourceIdentity) &&
                        acquiredPlayback != nullptr;
                    animationGpuAcquiredBitmap = acquiredPlayback
                        ? reinterpret_cast<std::uintptr_t>(acquiredPlayback) : 0u;
                    animationGpuAcquireDistinct = animationGpuAcquireResult &&
                        acquiredPlayback != retained.bitmap;
                    SafeRelease(acquiredPlayback);
                    animationGpuIsolation = animationGpuPresentResult &&
                        animationGpuMutationResult && animationGpuRetainedLookup &&
                        animationGpuCacheStable && animationGpuDisplayedDistinct &&
                        animationGpuAcquireDistinct;
                }
            }
        }
    }

    const bool boundedSuccess = routeSupported && SUCCEEDED(boundedHr) &&
        boundedPixels && boundedIdentityStable;
    const bool nativeSuccess = SUCCEEDED(nativeHr) && nativePixels;
    const bool animated = bounded && (bounded->IsAnimated() || bounded->animationSource);
    const bool boundedRawReuseDenied = bounded && bounded->fromRawPreview &&
        boundedAuthority != fasticc::RawPreviewAuthority::ValidatedEmbedded &&
        boundedAuthority != fasticc::RawPreviewAuthority::ValidatedLibRaw;
    const bool cpuSuccess = boundedSuccess && cpuStore && (cpuLookup || viewportLookup);
    const bool viewportExpected = boundedSuccess && !animated;
    const bool viewportSuccess = boundedRawReuseDenied ? !viewportLookup :
        (!viewportExpected || viewportLookup);
    const bool gpuExpected = boundedSuccess && renderTargetAvailable;
    const bool gpuSuccess = boundedRawReuseDenied ? !gpuLookup :
        (!gpuExpected || (gpuStore && gpuLookup));
    const bool nativeExpected = boundedSuccess;
    const bool nativeCacheApplicable = nativeStatic || nativeAnimatedComplete || nativeRawPreview;
    const bool nativeCacheSuccess = !nativeSuccess ||
        (nativeStatic && nativeStore && nativeLookup && qualityReplacement) ||
        (nativeAnimatedComplete && nativeStore && nativeAnimationLookup && qualityReplacement) ||
        (nativeRawPreview && (!nativeRawAuthorityTrusted ||
            (nativeStore && nativeRawPreviewLookup)));
    const bool nativeAnimationGpuSuccess = !animationGpuIsolationApplicable ||
        animationGpuIsolation;
    const bool nativeGpuSuccess = !nativeSuccess || !renderTargetAvailable ||
        ((nativeGpuStore && nativeGpuLookup) && nativeAnimationGpuSuccess);
    const bool nativeCacheContractFailure = nativeCacheApplicable &&
        (!nativeCacheSuccess || !nativeGpuSuccess);
    // Unsupported WebP/TIFF metadata remains a fallback and is reported in
    // the firstFrame block without failing the ordinary format result. Once
    // the decoder actually advertises a terminal first frame, the existing
    // cache contract must retain that identity through Fit and Native.
    const bool firstFrameCacheContractFailure = firstFrameSupported && boundedSuccess &&
        (!firstFrameWhenSourceFitsViewport || !firstFrameCacheStore || !firstFrameCacheLookupOk ||
            !firstFrameCacheNotDowngraded);

    // Export only the production sRGB/BGRA payload used by the decode/cache
    // path.  The monitor-prepared displayPixels payload is intentionally not
    // exported: this fixture is for decoder measurements, not a screen-pixel
    // or D2D readback test.  For animated images srgbPixels is the decoded
    // frame zero; frame count and delays below preserve the full animation
    // evidence separately.
    const auto writeSrgbFrameZero = [&](const std::filesystem::path& path,
                                        const std::shared_ptr<DecodedImage>& image) {
        if (!image || image->width == 0u || image->height == 0u ||
            image->srgbPixels.empty()) {
            return false;
        }
        const std::uint64_t expected64 = static_cast<std::uint64_t>(image->width) *
            static_cast<std::uint64_t>(image->height) * 4ull;
        if (expected64 == 0u || expected64 > image->srgbPixels.size() ||
            expected64 > static_cast<std::uint64_t>(std::numeric_limits<std::streamsize>::max())) {
            return false;
        }
        std::ofstream raw(path, std::ios::binary | std::ios::trunc);
        if (!raw) return false;
        raw.write(reinterpret_cast<const char*>(image->srgbPixels.data()),
            static_cast<std::streamsize>(expected64));
        return raw.good();
    };
    const auto frameCount = [](const std::shared_ptr<DecodedImage>& image) {
        if (!image) return std::size_t{0u};
        if (!image->animationSrgbFrames.empty()) return image->animationSrgbFrames.size();
        return image->srgbPixels.empty() ? std::size_t{0u} : std::size_t{1u};
    };
    const auto alphaStats = [](const std::vector<BYTE>& pixels,
                               UINT width, UINT height) {
        std::ostringstream output;
        const std::uint64_t expected = static_cast<std::uint64_t>(width) * height * 4ull;
        const std::size_t count = expected == 0u
            ? 0u
            : std::min<std::size_t>(pixels.size() / 4u, static_cast<std::size_t>(expected / 4u));
        if (count == 0u) {
            output << "{\"available\":false,\"min\":0,\"max\":0,"
                      "\"zeroPixels\":0,\"opaquePixels\":0,\"nonOpaquePixels\":0}";
            return output.str();
        }
        unsigned minimum = 255u;
        unsigned maximum = 0u;
        std::uint64_t zeroPixels = 0u;
        std::uint64_t opaquePixels = 0u;
        for (std::size_t index = 0u; index < count; ++index) {
            const unsigned alpha = pixels[index * 4u + 3u];
            minimum = std::min(minimum, alpha);
            maximum = std::max(maximum, alpha);
            if (alpha == 0u) ++zeroPixels;
            if (alpha == 255u) ++opaquePixels;
        }
        output << "{\"available\":true,\"min\":" << minimum
               << ",\"max\":" << maximum
               << ",\"zeroPixels\":" << zeroPixels
               << ",\"opaquePixels\":" << opaquePixels
               << ",\"nonOpaquePixels\":" << (count - opaquePixels) << "}";
        return output.str();
    };
    const std::wstring firstFrameRawName = L"first-frame-srgb-bgra.bin";
    const std::wstring boundedRawName = L"bounded-srgb-bgra.bin";
    const std::wstring nativeRawName = L"native-srgb-bgra.bin";
    const bool firstFrameRawExport = writeSrgbFrameZero(root / firstFrameRawName, firstFrame);
    const bool boundedRawExport = writeSrgbFrameZero(root / boundedRawName, bounded);
    const bool nativeRawExport = writeSrgbFrameZero(root / nativeRawName, native);
    const std::size_t firstFrameCount = frameCount(firstFrame);
    const std::size_t boundedFrameCount = frameCount(bounded);
    const std::size_t nativeFrameCount = frameCount(native);
    const std::vector<BYTE> emptyPixelBuffer;
    const auto& firstFrameSrgbForStats = firstFrame ? firstFrame->srgbPixels : emptyPixelBuffer;
    const auto& boundedSrgbForStats = bounded ? bounded->srgbPixels : emptyPixelBuffer;
    const auto& nativeSrgbForStats = native ? native->srgbPixels : emptyPixelBuffer;
    const std::string firstFrameAlpha = alphaStats(
        firstFrameSrgbForStats,
        firstFrame ? firstFrame->width : 0u, firstFrame ? firstFrame->height : 0u);
    const std::string boundedAlpha = alphaStats(
        boundedSrgbForStats,
        bounded ? bounded->width : 0u, bounded ? bounded->height : 0u);
    const std::string nativeAlpha = alphaStats(
        nativeSrgbForStats,
        native ? native->width : 0u, native ? native->height : 0u);
    const std::wstring nativeCheck = !nativeExpected
        ? L"SKIP"
        : (!nativeSuccess
            ? L"UNAVAILABLE"
            : (nativeQualityAvailable
                ? ((nativeCacheSuccess && nativeGpuSuccess) ? L"PASS" : L"FAIL")
                : L"UNAVAILABLE"));

    std::wstring overall = L"PASS";
    std::wstring unavailableReason;
    if (!identityBefore) {
        overall = L"SKIP";
        unavailableReason = L"identity_unavailable";
    } else if (route.route != qiewer::integration::BrowseRoute::QiewerRaster) {
        // Extension-policy observations (for example an APNG payload named
        // .apng when only .png is browseable) are typed SKIP. Do not let a
        // direct WIC decode bypass the production route policy.
        overall = L"SKIP";
        unavailableReason = L"route_reject";
    } else if (boundedException) {
        overall = L"FAIL";
        unavailableReason = L"bounded_decode_exception";
    } else if (!boundedSuccess) {
        overall = L"UNAVAILABLE";
        unavailableReason = !boundedIdentityStable
            ? L"identity_changed_during_bounded_decode"
            : L"bounded_codec_or_deadline";
    } else if (!nativeIdentityStable) {
        overall = L"UNAVAILABLE";
        unavailableReason = L"identity_changed_during_native_decode";
    } else if (nativeException) {
        overall = L"FAIL";
        unavailableReason = L"native_decode_exception";
    } else if (!nativeSuccess) {
        // A format can provide a usable bounded frame while its Native/full
        // decoder is unavailable or times out. Preserve that typed outcome;
        // a codec failure is evidence, not a cache-contract failure.
        overall = L"UNAVAILABLE";
        unavailableReason = L"native_codec_or_deadline";
    } else if (!nativeQualityAvailable) {
        if (nativeCacheContractFailure) {
            overall = L"FAIL";
            unavailableReason = L"native_fallback_cache_contract";
        } else {
            overall = L"UNAVAILABLE";
            unavailableReason = nativeRawPreview
                ? (nativeRawAuthorityTrusted
                    ? L"native_raw_preview_fallback"
                    : L"native_raw_preview_untrusted")
                : (nativeAnimatedPartial
                    ? L"native_animation_incomplete"
                    : L"native_proxy_fallback");
        }
    } else if (!cpuSuccess || !viewportSuccess || !gpuSuccess ||
               !nativeCacheSuccess || !nativeGpuSuccess ||
               firstFrameCacheContractFailure) {
        overall = L"FAIL";
        unavailableReason = L"cache_or_gpu_contract";
    } else if (!renderTargetAvailable) {
        overall = L"UNAVAILABLE";
        unavailableReason = L"d2d_render_target_unavailable";
    }

    const auto dimension = [](const std::shared_ptr<DecodedImage>& image, bool width) {
        return image ? (width ? image->width : image->height) : 0u;
    };
    const auto sourceDimension = [](const std::shared_ptr<DecodedImage>& image, bool width) {
        return image ? (width ? image->sourceWidth : image->sourceHeight) : 0u;
    };
    std::ofstream json(outputPath, std::ios::binary | std::ios::trunc);
    if (!json) return -1;
    json << "{\n"
         << "  \"schema\": \"format-loading-v1\",\n"
         << "  \"status\": \"" << jsonEscape(overall) << "\",\n"
         << "  \"reason\": \"" << jsonEscape(unavailableReason) << "\",\n"
         << "  \"route\": \"" << jsonEscape(routeName(route.route)) << "\",\n"
         << "  \"sample\": \"" << jsonEscape(samplePath.wstring()) << "\",\n"
         << "  \"extension\": \"" << jsonEscape(samplePath.extension().wstring()) << "\",\n"
         << "  \"identityValid\": " << (identityBefore ? "true" : "false") << ",\n"
         << "  \"identityBytes\": " << (sourceIdentity.valid ? sourceIdentity.fileSize : 0u) << ",\n"
         << "  \"firstFrameIdentityBytesAfter\": " <<
            (firstFrameAfterIdentity.valid ? firstFrameAfterIdentity.fileSize : 0u) << ",\n"
         << "  \"boundedIdentityBytesAfter\": " <<
            (boundedAfterIdentity.valid ? boundedAfterIdentity.fileSize : 0u) << ",\n"
         << "  \"nativeIdentityBytesAfter\": " <<
            (nativeAfterIdentity.valid ? nativeAfterIdentity.fileSize : 0u) << ",\n"
         << "  \"firstFrameIdentityStable\": " <<
            (firstFrameIdentityStable ? "true" : "false") << ",\n"
         << "  \"boundedIdentityStable\": " << (boundedIdentityStable ? "true" : "false") << ",\n"
         << "  \"nativeIdentityStable\": " << (nativeIdentityStable ? "true" : "false") << ",\n"
         << "  \"boundedException\": " << (boundedException ? "true" : "false") << ",\n"
         << "  \"nativeException\": " << (nativeException ? "true" : "false") << ",\n"
         << "  \"firstFrameException\": " << (firstFrameException ? "true" : "false") << ",\n"
         << "  \"firstFrame\": {\n"
         << "    \"hr\": " << hresultValue(firstFrameHr) << ",\n"
         << "    \"elapsedMs\": " << firstFrameElapsed << ",\n"
         << "    \"available\": " << (firstFramePixels ? "true" : "false") << ",\n"
         << "    \"status\": \"" << jsonEscape(firstFrameStatus) << "\",\n"
         << "    \"formatFamily\": " << (firstFrameFormatFamily ? "true" : "false") << ",\n"
         << "    \"foregroundPreview\": true,\n"
         << "    \"firstFrameOnly\": " <<
            (firstFrame && firstFrame->firstFrameOnly ? "true" : "false") << ",\n"
         << "    \"contractApplicable\": " <<
            (firstFrameSupported ? "true" : "false") << ",\n"
         << "    \"width\": " << dimension(firstFrame, true) << ",\n"
         << "    \"height\": " << dimension(firstFrame, false) << ",\n"
         << "    \"sourceWidth\": " << sourceDimension(firstFrame, true) << ",\n"
         << "    \"sourceHeight\": " << sourceDimension(firstFrame, false) << ",\n"
         << "    \"displayProxy\": " <<
            (firstFrame && firstFrame->displayProxy ? "true" : "false") << ",\n"
         << "    \"sourceCmyk\": " <<
            (firstFrame && firstFrame->sourceCmyk ? "true" : "false") << ",\n"
         << "    \"usedEmbeddedIcc\": " <<
            (firstFrame && firstFrame->usedEmbeddedIcc ? "true" : "false") << ",\n"
         << "    \"ignoredBrokenIcc\": " <<
            (firstFrame && firstFrame->ignoredBrokenIcc ? "true" : "false") << ",\n"
         << "    \"pixelFormat\": \"BGRA8\",\n"
         << "    \"alphaMode\": \"Premultiplied\",\n"
         << "    \"srgbRawFile\": \"" <<
            jsonEscape(firstFrameRawExport ? firstFrameRawName : std::wstring{}) << "\",\n"
         << "    \"srgbRawBytes\": " <<
            (firstFrameRawExport && firstFrame
                ? static_cast<std::uint64_t>(firstFrame->width) * firstFrame->height * 4ull
                : 0ull) << ",\n"
         << "    \"rowStrideBytes\": " <<
            (firstFrame ? static_cast<std::uint64_t>(firstFrame->width) * 4ull : 0ull) << ",\n"
         << "    \"frameCount\": " << firstFrameCount << ",\n"
         << "    \"frameDelaysMs\": [";
    for (std::size_t index = 0u; firstFrame && index < firstFrame->animationDelaysMs.size(); ++index) {
        if (index != 0u) json << ",";
        json << firstFrame->animationDelaysMs[index];
    }
    json << "],\n"
         << "    \"alpha\": " << firstFrameAlpha << "\n"
         << "  },\n"
         << "  \"firstFrameCache\": {\n"
         << "    \"store\": " << (firstFrameCacheStore ? "true" : "false") << ",\n"
         << "    \"lookup\": " << (firstFrameCacheLookupOk ? "true" : "false") << ",\n"
         << "    \"afterFitLookup\": " <<
            (firstFrameCacheAfterFitLookupOk ? "true" : "false") << ",\n"
         << "    \"afterNativeLookup\": " <<
            (firstFrameCacheAfterNativeLookupOk ? "true" : "false") << ",\n"
         << "    \"notDowngraded\": " <<
            (firstFrameCacheNotDowngraded ? "true" : "false") << ",\n"
         << "    \"contractFailure\": " <<
            (firstFrameCacheContractFailure ? "true" : "false") << ",\n"
         << "    \"initialWidth\": " << dimension(firstFrameCacheLookup.image, true) << ",\n"
         << "    \"initialHeight\": " << dimension(firstFrameCacheLookup.image, false) << ",\n"
         << "    \"afterFitWidth\": " << dimension(firstFrameCacheAfterFitLookup.image, true) << ",\n"
         << "    \"afterFitHeight\": " << dimension(firstFrameCacheAfterFitLookup.image, false) << ",\n"
         << "    \"afterNativeWidth\": " << dimension(firstFrameCacheAfterNativeLookup.image, true) << ",\n"
         << "    \"afterNativeHeight\": " << dimension(firstFrameCacheAfterNativeLookup.image, false) << "\n"
         << "  },\n"
         << "  \"bounded\": {\n"
         << "    \"hr\": " << hresultValue(boundedHr) << ",\n"
         << "    \"elapsedMs\": " << boundedElapsed << ",\n"
         << "    \"width\": " << dimension(bounded, true) << ",\n"
         << "    \"height\": " << dimension(bounded, false) << ",\n"
         << "    \"sourceWidth\": " << sourceDimension(bounded, true) << ",\n"
         << "    \"sourceHeight\": " << sourceDimension(bounded, false) << ",\n"
         << "    \"displayProxy\": " << (bounded && bounded->displayProxy ? "true" : "false") << ",\n"
         << "    \"animated\": " << (animated ? "true" : "false") << ",\n"
         << "    \"fromRawPreview\": " << (bounded && bounded->fromRawPreview ? "true" : "false") << ",\n"
         << "    \"fromPsdPreview\": " << (bounded && bounded->fromPsdPreview ? "true" : "false") << ",\n"
         << "    \"usedEmbeddedIcc\": " << (bounded && bounded->usedEmbeddedIcc ? "true" : "false") << ",\n"
         << "    \"rawAuthority\": \"" <<
            jsonEscape(std::wstring(fasticc::RawPreviewAuthorityName(boundedAuthority))) << "\",\n"
         << "    \"pixelFormat\": \"BGRA8\",\n"
         << "    \"alphaMode\": \"Premultiplied\",\n"
         << "    \"srgbRawFile\": \"" <<
            jsonEscape(boundedRawExport ? boundedRawName : std::wstring{}) << "\",\n"
         << "    \"srgbRawBytes\": " <<
            (boundedRawExport && bounded
                ? static_cast<std::uint64_t>(bounded->width) * bounded->height * 4ull
                : 0ull) << ",\n"
         << "    \"rowStrideBytes\": " <<
            (bounded ? static_cast<std::uint64_t>(bounded->width) * 4ull : 0ull) << ",\n"
         << "    \"frameCount\": " << boundedFrameCount << ",\n"
         << "    \"frameDelaysMs\": [";
    for (std::size_t index = 0u; bounded && index < bounded->animationDelaysMs.size(); ++index) {
        if (index != 0u) json << ",";
        json << bounded->animationDelaysMs[index];
    }
    json << "],\n"
         << "    \"alpha\": " << boundedAlpha << "\n"
         << "  },\n"
         << "  \"boundedCache\": {\n"
         << "    \"store\": " << (cpuStore ? "true" : "false") << ",\n"
         << "    \"lookup\": " << (cpuLookup ? "true" : "false") << ",\n"
         << "    \"viewportLookup\": " << (viewportLookup ? "true" : "false") << ",\n"
         << "    \"rawReuseDenied\": " << (boundedRawReuseDenied ? "true" : "false") << ",\n"
         << "    \"gpuStore\": " << (gpuStore ? "true" : "false") << ",\n"
         << "    \"gpuLookup\": " << (gpuLookup ? "true" : "false") << ",\n"
         << "    \"renderTarget\": " << (renderTargetAvailable ? "true" : "false") << "\n"
         << "  },\n"
         << "  \"native\": {\n"
         << "    \"hr\": " << hresultValue(nativeHr) << ",\n"
         << "    \"elapsedMs\": " << nativeElapsed << ",\n"
         << "    \"available\": " << (nativeSuccess ? "true" : "false") << ",\n"
         << "    \"semantic\": \"" << jsonEscape(nativeSemantic) << "\",\n"
         << "    \"qualityAvailable\": " << (nativeQualityAvailable ? "true" : "false") << ",\n"
         << "    \"width\": " << dimension(native, true) << ",\n"
         << "    \"height\": " << dimension(native, false) << ",\n"
         << "    \"sourceWidth\": " << sourceDimension(native, true) << ",\n"
         << "    \"sourceHeight\": " << sourceDimension(native, false) << ",\n"
         << "    \"displayProxy\": " << (native && native->displayProxy ? "true" : "false") << ",\n"
         << "    \"animated\": " << (native && native->IsAnimated() ? "true" : "false") << ",\n"
         << "    \"fromRawPreview\": " << (native && native->fromRawPreview ? "true" : "false") << ",\n"
         << "    \"fromPsdPreview\": " << (native && native->fromPsdPreview ? "true" : "false") << ",\n"
         << "    \"rawAuthority\": \"" <<
            jsonEscape(std::wstring(fasticc::RawPreviewAuthorityName(nativeAuthority))) << "\",\n"
         << "    \"rawAuthorityCached\": \"" <<
            jsonEscape(std::wstring(fasticc::RawPreviewAuthorityName(nativeCachedAuthority))) << "\",\n"
         << "    \"pixelFormat\": \"BGRA8\",\n"
         << "    \"alphaMode\": \"Premultiplied\",\n"
         << "    \"rawAuthorityTrusted\": " << (nativeRawAuthorityTrusted ? "true" : "false") << ",\n"
         << "    \"animationComplete\": " << (nativeAnimatedComplete ? "true" : "false") << ",\n"
         << "    \"store\": " << (nativeStore ? "true" : "false") << ",\n"
         << "    \"lookup\": " << (nativeLookup ? "true" : "false") << ",\n"
         << "    \"displayLookup\": " << (nativeDisplayLookup ? "true" : "false") << ",\n"
         << "    \"animationLookup\": " << (nativeAnimationLookup ? "true" : "false") << ",\n"
         << "    \"rawPreviewLookup\": " << (nativeRawPreviewLookup ? "true" : "false") << ",\n"
         << "    \"qualityReplacement\": " << (qualityReplacement ? "true" : "false") << ",\n"
         << "    \"gpuStore\": " << (nativeGpuStore ? "true" : "false") << ",\n"
         << "    \"gpuLookup\": " << (nativeGpuLookup ? "true" : "false") << ",\n"
         << "    \"srgbRawFile\": \"" <<
            jsonEscape(nativeRawExport ? nativeRawName : std::wstring{}) << "\",\n"
         << "    \"srgbRawBytes\": " <<
            (nativeRawExport && native
                ? static_cast<std::uint64_t>(native->width) * native->height * 4ull
                : 0ull) << ",\n"
         << "    \"rowStrideBytes\": " <<
            (native ? static_cast<std::uint64_t>(native->width) * 4ull : 0ull) << ",\n"
         << "    \"frameCount\": " << nativeFrameCount << ",\n"
         << "    \"frameDelaysMs\": [";
    for (std::size_t index = 0u; native && index < native->animationDelaysMs.size(); ++index) {
        if (index != 0u) json << ",";
        json << native->animationDelaysMs[index];
    }
    json << "],\n"
         << "    \"alpha\": " << nativeAlpha << "\n"
         << "  },\n"
         << "  \"nativeCache\": {\n"
         << "    \"animationGpuIsolationApplicable\": " <<
            (animationGpuIsolationApplicable ? "true" : "false") << ",\n"
         << "    \"animationGpuIsolation\": " <<
            (animationGpuIsolation ? "true" : "false") << ",\n"
         << "    \"mutationResult\": " <<
            (animationGpuMutationResult ? "true" : "false") << ",\n"
         << "    \"presentResult\": " <<
            (animationGpuPresentResult ? "true" : "false") << ",\n"
         << "    \"retainedLookup\": " <<
            (animationGpuRetainedLookup ? "true" : "false") << ",\n"
         << "    \"cacheStable\": " <<
            (animationGpuCacheStable ? "true" : "false") << ",\n"
         << "    \"displayedDistinct\": " <<
            (animationGpuDisplayedDistinct ? "true" : "false") << ",\n"
         << "    \"acquireResult\": " <<
            (animationGpuAcquireResult ? "true" : "false") << ",\n"
         << "    \"acquireDistinct\": " <<
            (animationGpuAcquireDistinct ? "true" : "false") << ",\n"
         << "    \"retainedBitmap\": " << animationGpuRetainedBitmap << ",\n"
         << "    \"displayedBitmap\": " << animationGpuDisplayedBitmap << ",\n"
         << "    \"acquiredBitmap\": " << animationGpuAcquiredBitmap << ",\n"
         << "    \"copyHr\": " << hresultValue(animationGpuCopyHr) << "\n"
         << "  },\n"
         << "  \"checks\": {\n"
         << "    \"firstFrame\": \"" << jsonEscape(
            firstFrameStatus == L"SUPPORTED"
                ? (firstFrameCacheContractFailure ? L"FAIL" : L"PASS")
                : firstFrameStatus) << "\",\n"
         << "    \"cpu\": \"" << (cpuSuccess ? "PASS" : (boundedSuccess ? "FAIL" : "UNAVAILABLE")) << "\",\n"
         << "    \"viewport\": \"" << (!boundedSuccess ? "UNAVAILABLE" :
             (animated ? "EXPECTED_ANIMATED" : (viewportSuccess ? "PASS" : "FAIL"))) << "\",\n"
         << "    \"gpu\": \"" << (gpuExpected ? (gpuSuccess ? "PASS" : "FAIL") : "UNAVAILABLE") << "\",\n"
         << "    \"native\": \"" << jsonEscape(nativeCheck) << "\"\n"
         << "  }\n"
         << "}\n";
    json.flush();
    const bool writeOk = json.good();
    fasticc::AppendDiagnosticLog(
        L"FORMAT_LOADING_TEST",
        L"status=" + overall + L" route=" + routeName(route.route) +
        L" boundedHr=" + std::to_wstring(hresultValue(boundedHr)) +
        L" nativeHr=" + std::to_wstring(hresultValue(nativeHr)) +
        L" path=" + samplePath.wstring());
    return writeOk ? (overall == L"FAIL" ? 1 : 0) : -1;
}

template<typename Check, typename WaitFor>
void RunControlledCompareDirectoryTests(const std::wstring& path, Check&& check, WaitFor&& waitFor) {
    // Keep this regression on the existing native-navigation message path.
    // The scan result is posted back to the UI thread, so queuing it and
    // entering Compare in the same callback observes a real pending owner
    // without adding a timing seam or a second scheduler.
    wchar_t rootText[32768]{};
    const DWORD rootLength = GetEnvironmentVariableW(
        L"QIEWER_CONTROLLED_GUI_TEST_ROOT", rootText,
        static_cast<DWORD>(std::size(rootText)));
    const std::filesystem::path controlledRoot = rootLength != 0u &&
        rootLength < std::size(rootText) ? std::filesystem::path(rootText).lexically_normal() :
        std::filesystem::path{};
    const std::filesystem::path staleDirectory = controlledRoot / L"native-compare-pending-b";
    const std::filesystem::path stalePath = staleDirectory /
        std::filesystem::path(path).filename();
    std::error_code fixtureError;
    if (!controlledRoot.empty()) std::filesystem::create_directories(staleDirectory, fixtureError);
    if (!controlledRoot.empty() && !fixtureError && !path.empty()) {
        std::filesystem::copy_file(
            path, stalePath, std::filesystem::copy_options::overwrite_existing, fixtureError);
    }
    std::error_code fixtureCheckError;
    const bool fixtureReady = !controlledRoot.empty() &&
        std::filesystem::is_directory(controlledRoot, fixtureCheckError) && !fixtureCheckError &&
        std::filesystem::is_regular_file(stalePath, fixtureCheckError) && !fixtureCheckError;
    check(fixtureReady, L"native Compare scan regression has a project-local stale directory fixture");
    if (fixtureReady) {
        const bool initialScanSettled = waitFor([&]() { return !InitialFolderScanOutstanding(); }, 15000u);
        check(initialScanSettled, L"startup scan settles before replaying the deferred sequence");
        if (!initialScanSettled) return;
        const std::wstring sourceDirectory =
            std::filesystem::path(path).parent_path().lexically_normal().wstring();

        // Clear only the already-derived picker projection. This makes the
        // follow-up thumbnail scan observable while leaving FolderBrowseRuntime
        // as the sole scan/generation owner.
        normalThumbnailBrowseOverrideActive_ = false;
        normalThumbnailBrowseFiles_.clear();
        normalThumbnailBrowseFolders_.clear();
        normalThumbnailBrowseTreeLevels_.clear();
        normalThumbnailBrowseCommittedDirectory_.clear();
        InvalidateNormalThumbnailBrowserCandidateCache();

        folderBrowse_.SetPendingFolderPath(path);
        const std::uint64_t ordinaryGeneration = folderBrowse_.NextScanGeneration();
        DeferFolderScanUntilVisibleFrame(path, ordinaryGeneration);
        check(HasCurrentDeferredFolderScan() && !folderBrowse_.FolderScanPending(),
            L"same-folder ordinary scan is deferred before Compare entry");

        CompareEntryRequest enterRequest;
        enterRequest.autoFill = CompareEntryAutoFillPolicy::None;
        enterRequest.roleOrder = BuildCompareLayoutRoles(CompareLayout::TwoVertical);
        EnterCompareWorkspace(enterRequest);
        const bool prefixWaitWasArmed = compareSession_.PendingPrefixAfterFolderScan();
        check(workspaceMode_ == WorkspaceMode::Compare &&
            folderBrowse_.FolderScanPending() &&
            folderBrowse_.CurrentScanGeneration() == ordinaryGeneration &&
            folderBrowse_.PendingScanKind() == fasticc::FolderBrowseRuntime::ScanKind::Ordinary &&
            SamePath(folderBrowse_.PendingFolderPath(), path),
            L"Compare dispatches the deferred ordinary request without replacing its generation");
        const int originalPane = ComparePaneForRole(CompareRole::Original);
        ToggleCompareThumbnailBrowser(originalPane);
        check(ComparePaneExplicitThumbnailBrowser(originalPane) &&
            folderBrowse_.CurrentScanGeneration() == ordinaryGeneration &&
            folderBrowse_.PendingScanKind() == fasticc::FolderBrowseRuntime::ScanKind::Ordinary,
            L"explicit picker opening also retains the pending ordinary request");
        check(!prefixWaitWasArmed || folderBrowse_.PendingScanKind() ==
            fasticc::FolderBrowseRuntime::ScanKind::Ordinary,
            L"prefix Compare wait remains attached to the ordinary scan");

        const bool sameFolderPickerReady = waitFor([&]() {
            return workspaceMode_ == WorkspaceMode::Compare &&
                normalThumbnailBrowseOverrideActive_ &&
                SamePath(ThumbnailCommittedDirectory(), sourceDirectory) &&
                !normalThumbnailBrowseTreeLevels_.empty();
        }, 15000u);
        check(sameFolderPickerReady,
            L"ordinary completion schedules a thumbnail scan with a usable Compare tree");
        check(!prefixWaitWasArmed || !compareSession_.PendingPrefixAfterFolderScan(),
            L"ordinary completion retires the pending prefix Compare wait");

        if (sameFolderPickerReady) {
            const auto knownChild = std::filesystem::path(sourceDirectory) / L"visible-child";
            if (std::filesystem::is_directory(knownChild, fixtureCheckError)) {
                const auto& children = ThumbnailBrowserChildFolders();
                check(std::any_of(children.begin(), children.end(), [&](const std::wstring& child) {
                    return SamePath(child, knownChild.wstring());
                }), L"real source directory projects its child folder into the picker grid");
            }
            const auto committedGeneration = folderBrowse_.CurrentScanGeneration();
            CloseCompareThumbnailBrowser(originalPane, true);
            ToggleCompareThumbnailBrowser(originalPane);
            check(!folderBrowse_.FolderScanPending() && folderBrowse_.CurrentScanGeneration() == committedGeneration &&
                !normalThumbnailBrowseTreeLevels_.empty(),
                L"reopening a ready picker reuses its directory snapshot");

            NavigateThumbnailBrowserToFolder(staleDirectory.wstring());
            const bool alternateReady = waitFor([&]() {
                return !folderBrowse_.FolderScanPending() &&
                    SamePath(ThumbnailCommittedDirectory(), staleDirectory.wstring());
            }, 15000u);
            check(alternateReady, L"Compare picker commits the alternate directory");
            if (alternateReady) {
                CloseCompareThumbnailBrowser(originalPane, true);
                ToggleCompareThumbnailBrowser(originalPane);
                check(SamePath(folderBrowse_.ThumbnailDirectory(), sourceDirectory) &&
                    SamePath(ThumbnailCommittedDirectory(), staleDirectory.wstring()),
                    L"reopening resets the navigation target but retains the displayed snapshot until commit");
                check(waitFor([&]() {
                    return !folderBrowse_.FolderScanPending() &&
                        SamePath(ThumbnailCommittedDirectory(), sourceDirectory);
                }, 15000u), L"reopened picker address and refresh target converge on the source directory");
            }
            const auto missingDirectory = staleDirectory / L"missing-directory";
            NavigateThumbnailBrowserToFolder(missingDirectory.wstring());
            const ULONGLONG missingStarted = GetTickCount64();
            const bool missingSettled = waitFor([&]() { return !folderBrowse_.FolderScanPending(); }, 15000u);
            const bool missingRetained = SamePath(ThumbnailCommittedDirectory(), sourceDirectory);
            const bool missingToast = toastText_.find(L"读取文件夹失败") != std::wstring::npos;
            if (!missingSettled || !missingRetained || !missingToast) {
                fasticc::AppendDiagnosticLog(
                    L"NATIVE_NAVIGATION_TEST",
                    L"PICKER_FAILURE_DEBUG settled=" + std::to_wstring(missingSettled ? 1 : 0) +
                    L" retained=" + std::to_wstring(missingRetained ? 1 : 0) +
                    L" toastMatch=" + std::to_wstring(missingToast ? 1 : 0) +
                    L" elapsedMs=" + std::to_wstring(GetTickCount64() - missingStarted) +
                    L" pendingPath=" + folderBrowse_.PendingFolderPath() +
                    L" committed=<" + ThumbnailCommittedDirectory() + L">" +
                    L" expected=<" + sourceDirectory + L">" +
                    L" toast=<" + toastText_ + L">");
            }
            check(missingSettled && missingRetained && missingToast,
                L"failed picker navigation reports failure and retains the displayed snapshot");

            for (unsigned index = 0; index < 512u && !fixtureError; ++index) {
                std::filesystem::create_directory(staleDirectory / std::to_wstring(index), fixtureError);
            }
            NavigateThumbnailBrowserToFolder(staleDirectory.wstring());
            check(!fixtureError && waitFor([&]() { return !folderBrowse_.FolderScanPending(); }, 15000u) &&
                normalThumbnailBrowseFolders_.size() == 512u &&
                toastText_.find(L"512") == std::wstring::npos,
                L"exactly 512 visible child folders are not reported as truncated");
            std::filesystem::create_directory(staleDirectory / L"extra", fixtureError);
            QueueThumbnailDirectoryScan(folderBrowse_.ThumbnailDirectory(), true);
            check(!fixtureError && waitFor([&]() { return !folderBrowse_.FolderScanPending(); }, 15000u) &&
                normalThumbnailBrowseFolders_.size() == 512u && toastText_.find(L"512") != std::wstring::npos,
                L"513 visible child folders are reported as a partial directory snapshot");
        }
        if (workspaceMode_ == WorkspaceMode::Compare) ExitCompareWorkspace();
        if (workspaceMode_ == WorkspaceMode::Normal) {
            // Queue a different-folder thumbnail request immediately before
            // re-entering Compare. The source-folder thumbnail request must
            // supersede it before its posted result can publish stale B data.
            normalThumbnailBrowseOverrideActive_ = false;
            normalThumbnailBrowseFiles_.clear();
            normalThumbnailBrowseFolders_.clear();
            normalThumbnailBrowseTreeLevels_.clear();
            InvalidateNormalThumbnailBrowserCandidateCache();
            QueueThumbnailDirectoryScan(staleDirectory.wstring());
            const std::uint64_t staleGeneration = folderBrowse_.CurrentScanGeneration();
            const std::wstring stalePendingPath = folderBrowse_.PendingFolderPath();
            check(folderBrowse_.FolderScanPending() &&
                folderBrowse_.PendingScanKind() ==
                    fasticc::FolderBrowseRuntime::ScanKind::ThumbnailDirectory &&
                SamePath(std::filesystem::path(stalePendingPath).parent_path().wstring(),
                    staleDirectory.wstring()),
                L"different-folder thumbnail request is pending before Compare re-entry");
            check(EnterEmptyCompareFromGesture(EdgeCompareBrowseDestination()),
                L"right-swipe entry reaches Compare with a file-backed source");
            const std::uint64_t replacedGeneration = folderBrowse_.CurrentScanGeneration();
            const std::wstring replacedPendingDirectory =
                std::filesystem::path(folderBrowse_.PendingFolderPath()).parent_path().wstring();
            check(workspaceMode_ == WorkspaceMode::Compare &&
                folderBrowse_.FolderScanPending() && replacedGeneration != staleGeneration &&
                folderBrowse_.PendingScanKind() ==
                    fasticc::FolderBrowseRuntime::ScanKind::ThumbnailDirectory &&
                SamePath(replacedPendingDirectory, sourceDirectory),
                L"different-folder pending scan is superseded by the source thumbnail request");

            const bool sourcePickerStillWins = waitFor([&]() {
                return workspaceMode_ == WorkspaceMode::Compare &&
                    normalThumbnailBrowseOverrideActive_ &&
                    SamePath(ThumbnailCommittedDirectory(), sourceDirectory) &&
                    !normalThumbnailBrowseTreeLevels_.empty();
            }, 15000u);
            check(sourcePickerStillWins,
                L"a late different-folder result cannot replace the source Compare picker");
            const bool stalePublished = std::any_of(
                normalThumbnailBrowseFiles_.begin(), normalThumbnailBrowseFiles_.end(),
                [&](const std::wstring& candidate) { return SamePath(candidate, stalePath.wstring()); });
            check(!stalePublished, L"stale different-folder files stay out of the Compare picker");
            if (workspaceMode_ == WorkspaceMode::Compare) ExitCompareWorkspace();
        }
        if (workspaceMode_ == WorkspaceMode::Normal && currentImage_ && bitmap_) {
            const std::wstring partnerB = (std::filesystem::path(sourceDirectory) / L"B.png").wstring();
            const std::wstring partnerC = (std::filesystem::path(sourceDirectory) / L"C.png").wstring();
            std::error_code partnerError;
            const bool hasPartnerB = std::filesystem::is_regular_file(partnerB, partnerError);
            const bool hasPartnerC = std::filesystem::is_regular_file(partnerC, partnerError);
            const auto assertUnifiedSessionState = [&](const wchar_t* label) {
                const bool originalCached = !displayedSourceIdentity_.valid ||
                    compareSession_.LookupSessionImage(path, displayedSourceIdentity_, false).image == currentImage_;
                const bool originalCandidate = std::any_of(
                    compareSession_.CandidatePool().begin(),
                    compareSession_.CandidatePool().end(),
                    [&](const std::wstring& item) { return SamePath(item, path); });
                check(workspaceMode_ == WorkspaceMode::Compare &&
                    modeGuidanceStartedAt_ != 0u &&
                    SamePath(folderBrowse_.ThumbnailDirectory(), sourceDirectory) &&
                    originalCached && originalCandidate,
                    label);
            };

            if (EnterEmptyCompareFromGesture(EdgeCompareBrowseDestination())) {
                assertUnifiedSessionState(L"gesture Compare initializes guidance, thumbnail dir, cache and candidate pool");
                check(!compareSession_.DirectRecallSession() && !autoCompareTransferActive_,
                    L"gesture Compare preserves lightweight non-recall and no-window-merge intent");
                ExitCompareWorkspace();
            }
            if (hasPartnerB) {
                if (EnterCompareWithPastedSource(FileImageLoadSource(partnerB), CompareLoadReason::ManualOpen)) {
                    assertUnifiedSessionState(L"paste Compare initializes unified session state");
                    check(compareSession_.ActivePane() == ComparePaneForRole(CompareRole::Compare1) &&
                        !compareSession_.DirectRecallSession(),
                        L"paste Compare focuses Compare1 without enabling recall");
                    ExitCompareWorkspace();
                }
                CommitEdgeCompareDrop(partnerB, EdgeCompareDropZone::Left);
                if (workspaceMode_ == WorkspaceMode::Compare) {
                    assertUnifiedSessionState(L"edge-drop Compare initializes unified session state");
                    check(compareSession_.Layout() == CompareLayout::TwoVertical &&
                        CompareRoleAtPane(0) == CompareRole::Compare1 &&
                        CompareRoleAtPane(1) == CompareRole::Original &&
                        compareSession_.ActivePane() == 0,
                        L"left-edge drop preserves Compare1-before-Original ordering");
                    ExitCompareWorkspace();
                }
                if (hasPartnerC && EnterExplicitMultiFileCompare({path, partnerB, partnerC}, false, DestinationRect())) {
                    assertUnifiedSessionState(L"explicit multi-file Compare initializes unified session state");
                    check(compareSession_.Layout() == CompareLayout::ThreeColumns &&
                        compareSession_.CandidatePool().size() >= 3u &&
                        !compareSession_.DirectRecallSession(),
                        L"explicit 3-file Compare selects ThreeColumns and seeds candidate pool");
                    ExitCompareWorkspace();
                }
            }
        }
    }
}

// Real-window regression: ordinary owners/tickets and retained transforms are
// exercised directly inside ViewerApp; the harness only launches and observes.
int RunControlledNativeNavigationTests(bool compareDirectoryOnly = false) {
    if (!ControlledGuiValidationMode()) return -1;
    int failures=0;
    const auto check=[&](bool ok,const wchar_t* name) {
        if (!ok) ++failures;
        fasticc::AppendDiagnosticLog(L"NATIVE_NAVIGATION_TEST",std::wstring(ok?L"PASS ":L"FAIL ")+name);
    };
    const auto waitFor=[&](auto predicate,ULONGLONG timeout) {
        const auto started=GetTickCount64();
        while (!predicate() && GetTickCount64()-started<timeout) {
            MSG message{};
            while (PeekMessageW(&message,nullptr,0,0,PM_REMOVE)) {
                if (message.message==WM_QUIT) return false;
                TranslateMessage(&message);DispatchMessageW(&message);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(8));
        }
        return predicate();
    };
    const bool ready=waitFor([&]() {return currentImage_ && bitmap_ && currentImageMatchesSource_ &&
        !imageLoad_.IsForegroundActive();},15000u);
    check(ready,L"real source reaches a presented first frame");
    if (!ready) return failures;
    const auto path=CurrentSourcePath();
    if (compareDirectoryOnly) {
        if (workspaceMode_ != WorkspaceMode::Normal) return failures + 1;
        RunControlledCompareDirectoryTests(path, check, waitFor);
        fasticc::AppendDiagnosticLog(L"NATIVE_NAVIGATION_TEST",L"COMPLETE failures="+std::to_wstring(failures));
        return failures;
    }
    if (IsRawExtension(path)) {
        check(ForegroundPreviewEdgeForPath(path)>=RasterViewportDecodeEdge(),L"RAW bounded request covers the actual viewport");
        check(waitFor([&]() {return currentImage_ && currentImageMatchesSource_ &&
            !currentImage_->fromRawPreview && !currentImage_->displayProxy;},45000u),
            L"real RAW upgrades from embedded viewport to full developed pixels");
    }
    CancelPendingFullUpgrade();
    if (GetEnvironmentVariableW(L"QIEWER_TEST_QUALITY_UPLOAD", nullptr, 0u) != 0u) {
        std::shared_ptr<DecodedImage> native;
        check(SUCCEEDED(DecodePath(wicFactory_, path, monitorProfilePath_, native)) && native &&
            static_cast<std::uint64_t>(native->width) * native->height * 4ull >= 32ull * 1024ull * 1024ull,
            L"real source provides an oversized native payload");
        if (!native) return failures + 1;
        const auto oldImage = currentImage_;
        const auto oldBitmap = bitmap_;
        const auto generation = imageLoad_.CurrentGeneration();
        const auto foregroundOwner = imageLoad_.ForegroundPresentationOwnerTicket();
        fitMode_ = false; actualZoom_ = 1.0f; zoomTarget_ = actualZoom_;
        const bool tiled = RequiresTiledD2dPresentation(*native);
        const auto uploadProgress = [&]() -> std::size_t {
            return tiled ? pendingForeground_.stagingTiles.resources.size() : pendingForeground_.uploadedRows;
        };
        const auto makeQuality = [&]() {
            auto result = std::make_unique<AsyncLoadResult>();
            result->path = path; result->generation = generation;
            result->contentRevision = contentMutationRevision_;
            result->backgroundUpgrade = true;
            result->upgradeEpoch = imageLoad_.CurrentUpgradeEpoch();
            result->identity = displayedSourceIdentity_;
            result->image = native; result->result = S_OK;
            result->stableCommitApproved = true;
            result->ticket = viewerPipeline_.Begin(fasticc::ViewerPipelineLane::Upgrade,
                ToLower(std::filesystem::path(path).lexically_normal().wstring()));
            return result;
        };
        const auto beginQuality = [&]() {
            const bool started = CommitZoomDetailUpgradeAtomic(makeQuality());
            KillTimer(hwnd_, kCooperativePresentationTimerId);
            check(started && pendingForeground_.qualityResult && pendingForeground_.stagingBitmap,
                L"quality enters the existing cooperative presentation slot");
            check(tiled == !pendingForeground_.tileLayout.empty(),
                L"quality staging chooses rows or tiles for the active texture limit");
            check(bitmap_ == oldBitmap && currentImage_ == oldImage &&
                imageLoad_.CurrentGeneration() == generation &&
                imageLoad_.ForegroundPresentationOwnerTicket() == foregroundOwner,
                L"partial upload retains complete frame and original generation/foreground lease");
            return started && pendingForeground_.qualityResult;
        };
        if (!beginQuality()) return failures + 1;
        const auto progress = uploadProgress();
        StepCooperativeForegroundPresentation();
        check(uploadProgress() > progress && bitmap_ == oldBitmap,
            L"a real GPU slice advances without publishing a partial frame");
        CancelPendingFullResolutionCommit();
        check(!pendingForeground_.active && bitmap_ == oldBitmap,
            L"cancellation releases staging and retains the complete frame");

        if (!beginQuality()) return failures + 1;
        StepCooperativeForegroundPresentation();
        controlledCooperativeUploadFailure_ = true;
        StepCooperativeForegroundPresentation();
        controlledCooperativeUploadFailure_ = false;
        check(!pendingForeground_.active && bitmap_ == oldBitmap,
            L"copy failure retains LastGood without a blocking whole-image retry");

        if (!beginQuality()) return failures + 1;
        imageLoad_.AdvanceUpgradeEpoch();
        StepCooperativeForegroundPresentation();
        check(!pendingForeground_.active && bitmap_ == oldBitmap,
            L"an obsolete upgrade epoch cannot publish staged pixels");

        if (!beginQuality()) return failures + 1;
        pendingForeground_.qualityResult->contentRevision += 1u;
        StepCooperativeForegroundPresentation();
        check(!pendingForeground_.active && bitmap_ == oldBitmap,
            L"a mismatched content revision cannot publish staged pixels");

        if (!beginQuality()) return failures + 1;
        pendingForeground_.monitorProfile += L".obsolete-test-context";
        StepCooperativeForegroundPresentation();
        check(!pendingForeground_.active && bitmap_ == oldBitmap,
            L"a stale display context releases its partial GPU resource");

        if (!beginQuality()) return failures + 1;
        const auto originalMode = workspaceMode_;
        workspaceMode_ = WorkspaceMode::CompressionCompare;
        StepCooperativeForegroundPresentation();
        workspaceMode_ = originalMode;
        check(!pendingForeground_.active && bitmap_ == oldBitmap,
            L"leaving ordinary browse retires the partial quality presentation");

        if (!beginQuality()) return failures + 1;
        SafeRelease(pendingForeground_.stagingBitmap);
        StepCooperativeForegroundPresentation();
        check(!pendingForeground_.active && bitmap_ == oldBitmap,
            L"a lost staging resource cannot replace the complete frame");

        if (!beginQuality()) return failures + 1;
        RECT client{}; GetClientRect(hwnd_, &client);
        POINT anchor{client.right / 2, client.bottom / 2}; ClientToScreen(hwnd_, &anchor);
        SendMessageW(hwnd_, WM_MOUSEWHEEL, MAKEWPARAM(MK_CONTROL, WHEEL_DELTA),
            MAKELPARAM(anchor.x, anchor.y));
        check(zoomAnimating_ && pendingForeground_.qualityResult && bitmap_ == oldBitmap,
            L"real wheel input is admitted while quality pixels are being uploaded");
        const auto wheelProgress = uploadProgress();
        StepCooperativeForegroundPresentation();
        check(pendingForeground_.qualityResult && pendingForeground_.waitingForStableView &&
            uploadProgress() == wheelProgress && bitmap_ == oldBitmap,
            L"wheel interaction pauses GPU quality copies as well as publication");
        check(waitFor([&]() { return !zoomAnimating_; }, 3000u),
            L"the production wheel animation completes");
        // Damping may finish well before the next detent. A wheel message with
        // no scale delta exercises the real handler without extending animation.
        SendMessageW(hwnd_, WM_MOUSEWHEEL, MAKEWPARAM(MK_CONTROL, 0), MAKELPARAM(anchor.x, anchor.y));
        const auto firstWheelAt = lastWheelInteractionTime_;
        const auto pausedProgress = uploadProgress();
        check(!zoomAnimating_ && WheelInteractionActive() && FullResolutionCommitInteractionActive(),
            L"wheel leeway remains active after damping stops");
        check(waitFor([&]() { return GetTickCount64() - firstWheelAt >= 250u; }, 1000u),
            L"wheel detents can be separated by more than the old 200ms window");
        SendMessageW(hwnd_, WM_MOUSEWHEEL, MAKEWPARAM(MK_CONTROL, 0), MAKELPARAM(anchor.x, anchor.y));
        check(lastWheelInteractionTime_ > firstWheelAt && uploadProgress() == pausedProgress &&
            bitmap_ == oldBitmap, L"a following detent extends leeway without uploading between detents");
        const auto beforeCommit = DestinationRect();
        const auto beforeAnchor = zoomAnchorImage_;
        const auto beforeScale = actualZoom_;
        zoomAnimStartScale_ = beforeScale * 0.8f;
        zoomAnimTargetScale_ = beforeScale;
        const auto beforeEaseStart = zoomAnimStartScale_;
        const auto beforeEaseTarget = zoomAnimTargetScale_;
        const float resolutionRatio = oldImage->displayProxy
            ? static_cast<float>(oldImage->width) / native->width : 1.0f;
        const auto settled = GetTickCount64();
        MarkFullResolutionViewInteraction();
        TryCommitPendingFullResolutionIfStable();
        check(bitmap_ == oldBitmap && pendingForeground_.qualityResult,
            L"the full 400ms stable window is retained after the last interaction");
        check(waitFor([&]() {
            return !pendingForeground_.qualityResult ||
                (!pendingForeground_.waitingForStableView && uploadProgress() > pausedProgress);
        }, 1600u) && GetTickCount64() - settled >= 400u,
            L"cooperative uploads resume short cadence only after the stable window");
        check(waitFor([&]() { return !pendingForeground_.qualityResult; }, 3000u) &&
            currentImage_ == native && bitmap_ != oldBitmap && GetTickCount64() - settled >= 400u,
            L"only the complete current presentation is published after stable view qualification");
        if (tiled) {
            GpuFrameEntry cached{};
            check(normalTiledPresentation_.Matches(native.get()) &&
                !imageCache_.PeekNativeGpuFrame(LogicalCacheKey(path), cached),
                L"completed tiles own the Native presentation and their marker stays out of the GPU cache");
        }
        const auto afterCommit = DestinationRect();
        // A bounded proxy rounds its integer height. Preserve width and centre
        // while the completed native frame supplies its exact source aspect.
        const float expectedHeight = (beforeCommit.right - beforeCommit.left) * native->height / native->width;
        check(std::fabs((beforeCommit.left + beforeCommit.right) - (afterCommit.left + afterCommit.right)) < 0.1f &&
            std::fabs((beforeCommit.top + beforeCommit.bottom) - (afterCommit.top + afterCommit.bottom)) < 0.1f &&
            std::fabs((beforeCommit.right - beforeCommit.left) - (afterCommit.right - afterCommit.left)) < 0.1f &&
            std::fabs((afterCommit.bottom - afterCommit.top) - expectedHeight) < 0.1f &&
            std::fabs(actualZoom_ - beforeScale * resolutionRatio) < 0.0001f &&
            std::fabs(zoomAnchorImage_.x - beforeAnchor.x / resolutionRatio) < 0.01f &&
            std::fabs(zoomAnchorImage_.y - beforeAnchor.y / (oldImage->displayProxy
                ? static_cast<float>(oldImage->height) / native->height : 1.0f)) < 0.01f &&
            std::fabs(zoomAnimStartScale_ - beforeEaseStart * resolutionRatio) < 0.0001f &&
            std::fabs(zoomAnimTargetScale_ - beforeEaseTarget * resolutionRatio) < 0.0001f,
            L"final replacement preserves scale, center, independent axis anchors and ease scales");
        check(imageLoad_.CurrentGeneration() == generation &&
            imageLoad_.ForegroundPresentationOwnerTicket() == foregroundOwner,
            L"quality completion never acquires another generation or foreground lease");
        fasticc::AppendDiagnosticLog(L"NATIVE_NAVIGATION_TEST", L"COMPLETE quality-upload failures=" +
            std::to_wstring(failures));
        return failures;
    }
    const auto payload=currentImage_;const auto bitmap=bitmap_;
    const auto generation=imageLoad_.CurrentGeneration();
    const auto ticket=viewerPipeline_.Begin(fasticc::ViewerPipelineLane::Upgrade,
        ToLower(std::filesystem::path(path).lexically_normal().wstring()));
    auto late=std::make_unique<AsyncLoadResult>();
    late->path=path;late->generation=generation;late->contentRevision=contentMutationRevision_;
    late->backgroundUpgrade=true;late->upgradeEpoch=imageLoad_.CurrentUpgradeEpoch();
    late->ticket=ticket;late->image=payload;late->result=S_OK;
    auto pending=std::make_unique<AsyncLoadResult>(*late);
    SchedulePendingFullResolutionCommit(std::move(pending));
    fitMode_=false;actualZoom_=1.37f;zoomTarget_=actualZoom_;panX_=37.0f;panY_=-21.0f;
    const auto rect=DestinationRect();
    StartNavigationProcessFeedback(1,currentIndex_,currentIndex_);
    check(!HasPendingStableFullResolutionCommit(),L"navigation retires an already-ready old native commit");
    check(!CommitZoomDetailUpgradeAtomic(std::move(late)),L"old native completion is rejected before GPU upload");
    check(currentImage_==payload && bitmap_==bitmap,L"navigation retains the old complete bitmap");
    currentImageMatchesSource_=false;
    ResetViewForNewImage(true);
    const auto retained=DestinationRect();
    check(!fitMode_ && panX_==37.0f && panY_==-21.0f && retained.left==rect.left && retained.top==rect.top,
        L"retained native pixels never flash a reset Fit transform before target swap");
    FinalizeDeferredBrowseView();
    check(fitMode_ && panX_==0.0f && panY_==0.0f,L"target bitmap swap applies forced fast Fit once");
    const bool rememberedPreference=settings_.rememberZoomMode;
    settings_.rememberZoomMode=true;fitMode_=false;actualZoom_=1.2f;
    zoomAnimating_=true;zoomAnimTargetFit_=false;zoomAnimTargetScale_=1.8f;currentImageMatchesSource_=false;
    ResetViewForNewImage(false);currentImageMatchesSource_=true;FinalizeDeferredBrowseView();
    check(!fitMode_ && actualZoom_==1.8f && panX_==0.0f && panY_==0.0f,
        L"navigation during zoom retains the requested target after bitmap swap");
    settings_.rememberZoomMode=rememberedPreference;
    fitMode_=true;actualZoom_=1.0f;zoomTarget_=actualZoom_;
    navigationAwaitingNewFrame_=false;navigationProcessFeedbackActive_=false;
    navigationVisualAckPending_=false;navigationTargetVisualAckPending_=false;
    currentImageMatchesSource_=true;
    check(fasticc::FixedShortcutFallback(fasticc::MakeShortcutBinding('O'),fasticc::ShortcutContext::Normal)==
        fasticc::ShortcutAction::None,L"O has no quick optimization action");
    if (!IsRawExtension(path)) {
        check(EnterEditWorkspace(),L"full editor enters the existing workspace");
        if (editWorkspaceRuntime_.Active()) {
            auto& session=editWorkspaceRuntime_.Session();
            const auto initialRevision=session.Revision();
            auto shell=CurrentEditorShellLayout();
            HandleEditHistoryClick(static_cast<int>((shell.historyHeader.left+shell.historyHeader.right)*0.5f),
                static_cast<int>((shell.historyHeader.top+shell.historyHeader.bottom)*0.5f));
            check(!editorHistoryVisible_ && session.Revision()==initialRevision,
                L"history header click collapses only the presentation");
            shell=CurrentEditorShellLayout();
            HandleEditHistoryClick(static_cast<int>((shell.historyHeader.left+shell.historyHeader.right)*0.5f),
                static_cast<int>((shell.historyHeader.top+shell.historyHeader.bottom)*0.5f));
            shell=CurrentEditorShellLayout();
            const int dividerX=static_cast<int>((shell.historyDivider.left+shell.historyDivider.right)*0.5f);
            const int dividerY=static_cast<int>((shell.historyDivider.top+shell.historyDivider.bottom)*0.5f);
            const float previousHeight=editorHistoryHeightDip_;
            HandleEditHistoryClick(dividerX,dividerY);
            check(pointerInteractionOwner_==fasticc::PointerInteractionOwner::EditorHistoryDivider,
                L"history divider click enters the existing captured pointer owner");
            DispatchPointerInteractionMove(dividerX,dividerY-Ui(60),MK_LBUTTON);
            DispatchPointerInteractionUp(dividerX,dividerY-Ui(60));
            check(editorHistoryHeightDip_>previousHeight && session.Revision()==initialRevision &&
                pointerInteractionOwner_==fasticc::PointerInteractionOwner::None,
                L"history divider drag changes layout and releases capture without editing the document");
            session.State().color.exposureEv=0.25f;session.Checkpoint(L"调整曝光");
            dirty_=session.HasUnsavedChanges();const auto revision=session.Revision();
            controlledEditExitChoice_=2253;RequestExitEditWorkspace();controlledEditExitChoice_=0;
            check(editWorkspaceRuntime_.Active() && session.HasUnsavedChanges() && session.Revision()==revision,
                L"unsaved exit Cancel preserves workspace and history");
            session.MarkSaved(); dirty_=false;
            check(editWorkspacePresentationReady_ && FullEditorVisible(), L"exit regression starts from a ready full editor");
            const bool priorAnimations=settings_.uiAnimations;
            settings_.uiAnimations=true; normalRectVisualActive_=false;
            const auto editorRect=DestinationRect();
            BeginEditWorkspaceExitAnimation();
            fasticc::AppendDiagnosticLog(L"NATIVE_NAVIGATION_TEST", L"exit state active=" + std::to_wstring(editWorkspaceRuntime_.Active()) +
                L" visual=" + std::to_wstring(editWorkspaceExitVisualActive_) + L" rect=" + std::to_wstring(normalRectVisualActive_) +
                L" presentation=" + std::to_wstring(static_cast<int>(editorPresentation_)) + L" busy=" + std::to_wstring(editWorkspaceRuntime_.SaveBusy()));
            check(editWorkspaceExitVisualActive_ && normalRectVisualActive_ &&
                !FullEditorVisible() && std::fabs(normalRectVisualStart_.left-editorRect.left)<0.01f &&
                std::fabs(normalRectVisualStart_.right-editorRect.right)<0.01f,
                L"exit animation begins at editor image rect and targets the retained browse camera");
            check(waitFor([&]() {return !editWorkspaceRuntime_.Active();},2000u),
                L"exit animation ends and existing workspace owner releases the session");
            settings_.uiAnimations=priorAnimations;

        }
    }
    if (!IsRawExtension(path)) {
        check(EnterEmptyCompareFromGesture(DestinationRect()),L"hover regression enters the real Compare owner");
        if (workspaceMode_==WorkspaceMode::Compare) {
            CancelRightCompareCandidatePreparation();
            compareSession_.SetSyncOperations(false);
            for (const auto layout : {CompareLayout::TwoVertical,CompareLayout::ThreeColumns,CompareLayout::FourGrid}) {
                compareSession_.ConfigureLayout(layout,{CompareRole::Compare1,CompareRole::Compare2,CompareRole::Compare3},BuildCompareLayoutRoles(layout));
                LayoutToolbarButtons();
                for (int pane=0; pane<ComparePaneCount(); ++pane) {
                    compareSession_.CommitPaneImage(CompareStorageIndexForPane(pane),currentImage_);
                    compareSession_.SetPaneZoom(CompareStorageIndexForPane(pane),2.0f);
                }
                const auto panes=ComparePaneRects();
                const int target=ComparePaneCount()-1;
                compareSession_.SetActivePane(0);
                const auto r=panes[static_cast<std::size_t>(target)];
                SendMessageW(hwnd_,WM_MOUSEMOVE,0,MAKELPARAM(static_cast<int>((r.left+r.right)*0.5f),static_cast<int>((r.top+r.bottom)*0.5f)));
                check(compareSession_.ActivePane()==target,L"pointer hover targets the pane without click in 2/3/4 layouts");
                FitActiveComparePane();
                check(compareSession_.ZoomFactor()[CompareStorageIndexForPane(target)]==1.0f &&
                    compareSession_.ZoomFactor()[CompareStorageIndexForPane(0)]==2.0f,
                    L"Fit affects the hovered pane and preserves unsynchronized peers");
                compareSession_.SetSyncOperations(true); FitActiveComparePane();
                check(compareSession_.ZoomFactor()[CompareStorageIndexForPane(0)]==1.0f,
                    L"Fit retains the existing explicit synchronized operation policy");
                compareSession_.SetSyncOperations(false);
                compareSession_.SetPanning(true);
                lastMouse_ = POINT{static_cast<int>((r.left+r.right)*0.5f),static_cast<int>((r.top+r.bottom)*0.5f)};
                BeginPointerInteraction(fasticc::PointerInteractionOwner::ComparePan);
                const int capturedPane = compareSession_.ActivePane();
                fasticc::AppendDiagnosticLog(L"NATIVE_NAVIGATION_TEST", L"capture before owner=" +
                    std::to_wstring(static_cast<int>(pointerInteractionOwner_)) + L" pane=" + std::to_wstring(capturedPane));
                UpdateCompareActivePaneFromPointer(static_cast<int>((panes[0].left+panes[0].right)*0.5f),static_cast<int>((panes[0].top+panes[0].bottom)*0.5f));
                fasticc::AppendDiagnosticLog(L"NATIVE_NAVIGATION_TEST", L"capture after owner=" +
                    std::to_wstring(static_cast<int>(pointerInteractionOwner_)) + L" pane=" + std::to_wstring(compareSession_.ActivePane()));
                check(compareSession_.ActivePane()==capturedPane && pointerInteractionOwner_==fasticc::PointerInteractionOwner::ComparePan,
                    L"captured Compare gesture retains its pane owner across hover");
                CancelPointerInteraction();
            }
            ExitCompareWorkspace();
        }
    }
    if (!IsRawExtension(path) && workspaceMode_ == WorkspaceMode::Normal) {
        RunControlledCompareDirectoryTests(path, check, waitFor);
    }
    if (!IsRawExtension(path)) {
        const auto renderedPath=(std::filesystem::path(path).parent_path()/L"B.png").wstring();
        SendMessageW(hwnd_,qiewer::psdedit::kMessageQuickEditRenderAsImage,0,
            reinterpret_cast<LPARAM>(new std::wstring(renderedPath)));
        TryResumePendingEditWorkspaceRequest();
        check(!editWorkspaceRuntime_.Active() && !pendingEditWorkspaceRequestPath_.empty(),
            L"async rendered target cannot enter against the old presented source");
        check(waitFor([&]() {return SamePath(CurrentSourcePath(),renderedPath) &&
            editWorkspaceRuntime_.Active() && FullEditorVisible();},5000u),
            L"rendered image message resumes the ordinary full editor entry across load presentation");
        check(pendingEditWorkspaceRequestPath_.empty(),L"rendered entry intent is consumed once by the existing owner");
        if (editWorkspaceRuntime_.Active()) {
            editWorkspaceRuntime_.Session().MarkSaved();dirty_=false;
            const bool previousAnimations=settings_.uiAnimations;settings_.uiAnimations=false;
            RequestExitEditWorkspace();settings_.uiAnimations=previousAnimations;
        }
    }
    fasticc::AppendDiagnosticLog(L"NATIVE_NAVIGATION_TEST",L"COMPLETE failures="+std::to_wstring(failures));
    return failures;
}
