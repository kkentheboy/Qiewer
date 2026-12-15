// Clipboard export/copy helpers physically split from ViewerApp main.cpp.
// ViewerApp remains the sole owner of clipboard state and async generations.

// PR01_MOVED: CanCopyCurrentImage
    bool CanCopyCurrentImage() const {
        if (advancedPreviewHost_.Browse2DActive()) {
            return CurrentHdrBrowse2D() && displayedSourceIdentity_.valid;
        }
        if (!currentImage_ || !bitmap_ || SequenceActive() || currentImage_->IsAnimated() ||
            currentImage_->width == 0u || currentImage_->height == 0u) {
            return false;
        }
        const bool sessionBacked = editWorkspaceRuntime_.Session().Active();
        if (ShouldQueueClipboardCopy(currentImage_.get(), sessionBacked, editWorkspaceRuntime_.Recipe())) {
            const std::wstring path = CurrentSourcePath();
            if (!path.empty()) {
                // A Session is bound to its captured file object, not just the
                // path. Without that identity, a full-size decode could apply
                // edits to a replacement file that the Session never saw.
                return ClipboardCopySourceIdentity(path, sessionBacked).valid;
            }
            const auto transientSource = sessionBacked
                ? editWorkspaceRuntime_.OriginalPreview() : currentImage_;
            return (transientSource && !transientSource->displayProxy) ||
                (currentClipboardEncodedBytes_ && !currentClipboardEncodedBytes_->empty());
        }
        const auto& pixels = currentImage_->srgbPixels.empty()
            ? currentImage_->displayPixels : currentImage_->srgbPixels;
        const std::uint64_t pixelBytes = static_cast<std::uint64_t>(currentImage_->width) *
            currentImage_->height * 4ull;
        return pixelBytes <= pixels.size() &&
            pixelBytes <= std::numeric_limits<DWORD>::max() &&
            pixelBytes <= SIZE_MAX - sizeof(BITMAPV5HEADER) &&
            currentImage_->width <= static_cast<UINT>(std::numeric_limits<LONG>::max()) &&
            currentImage_->height <= static_cast<UINT>(std::numeric_limits<LONG>::max());
    }

    bool ShouldQueueClipboardCopy(
        const DecodedImage* image,
        bool sessionBacked,
        const fasticc::EditRecipe& recipe) const noexcept {
        return image && (image->displayProxy || sessionBacked || !recipe.Empty());
    }

    FileIdentityRecord ClipboardCopySourceIdentity(
        const std::wstring& path,
        bool sessionBacked) const {
        if (sessionBacked) return editWorkspaceRuntime_.SourceIdentity();
        if (path.empty()) return {};
        if (displayedSourceIdentity_.valid && SamePath(displayedSourceIdentityPath_, path)) {
            return displayedSourceIdentity_;
        }
        return CachedFolderIdentity(path);
    }

    void CaptureClipboardCopyCurrentness(
        ClipboardAsyncResult& result,
        const std::wstring& path) const {
        result.loadGeneration = imageLoad_.CurrentGeneration();
        result.recipeRevision = editWorkspaceRuntime_.Recipe().revision;
        result.path = path;
        result.sessionBacked = editWorkspaceRuntime_.Session().Active();
        result.sourceIdentity = ClipboardCopySourceIdentity(path, result.sessionBacked);
        if (result.sessionBacked) {
            result.documentId = editWorkspaceRuntime_.Document().Id();
            result.contextEpoch = editWorkspaceRuntime_.ContextEpoch();
            result.previewGeneration = editWorkspaceRuntime_.CurrentPreviewGeneration();
            result.sessionStateVersion = editWorkspaceRuntime_.Session().StateVersion();
        } else {
            result.documentId = {};
            result.contextEpoch = 0u;
            result.previewGeneration = 0u;
            result.sessionStateVersion = 0u;
        }
    }

    HRESULT LoadClipboardCopySource(
        IWICImagingFactory* factory,
        const std::wstring& path,
        const std::shared_ptr<const std::vector<BYTE>>& transientBytes,
        const std::shared_ptr<DecodedImage>& transientImage,
        const FileIdentityRecord& expectedIdentity,
        const std::function<bool()>& shouldCancel,
        std::shared_ptr<DecodedImage>& output,
        std::wstring* error) {
        output.reset();
        if (!factory) return E_FAIL;
        if (!path.empty()) {
            const FileIdentityRecord before = QueryFileIdentity(
                path, fasticc::FileIdentityQuerySite::DecodeBefore);
            if (!expectedIdentity.valid || !before.valid ||
                !SameFileIdentity(expectedIdentity, before)) {
                if (error) *error = L"原始文件已变化，无法安全准备复制图片。";
                return HRESULT_FROM_WIN32(ERROR_RETRY);
            }
            HRESULT hr = DecodeComparePath(factory, path, L"", output, 0u, shouldCancel);
            if (FAILED(hr) || !output || (shouldCancel && shouldCancel())) return FAILED(hr) ? hr : E_ABORT;
            const FileIdentityRecord after = QueryFileIdentity(
                path, fasticc::FileIdentityQuerySite::DecodeAfter);
            if (!after.valid || !SameFileIdentity(before, after) ||
                (expectedIdentity.valid && !SameFileIdentity(expectedIdentity, after))) {
                output.reset();
                if (error) *error = L"原始文件在解码期间已变化，复制已取消。";
                return HRESULT_FROM_WIN32(ERROR_RETRY);
            }
        } else if (transientImage && !transientImage->displayProxy) {
            // Clipboard-backed sources have no filesystem identity. Reuse the
            // retained immutable source when it already contains full pixels.
            output = transientImage;
        } else if (transientBytes && !transientBytes->empty()) {
            const HRESULT hr = DecodeWithWicMemory(
                factory, *transientBytes, L"", false, output, 0u, false, shouldCancel);
            if (FAILED(hr) || !output) return FAILED(hr) ? hr : E_FAIL;
        } else {
            if (error) *error = L"无法取得剪贴板图片的完整分辨率源数据。";
            return E_INVALIDARG;
        }
        if (shouldCancel && shouldCancel()) {
            output.reset();
            return E_ABORT;
        }
        if (output && output->displayProxy) {
            output.reset();
            if (error) *error = L"当前格式只能提供预览分辨率，无法复制原始尺寸。";
            return E_FAIL;
        }
        return output ? S_OK : E_FAIL;
    }

    std::shared_ptr<DecodedImage> PrepareClipboardCopyImage(
        const std::shared_ptr<DecodedImage>& fullSource,
        bool sessionBacked,
        const fasticc::EditSessionState& sessionSnapshot,
        const fasticc::EditRecipe& recipe,
        const std::function<bool()>& shouldCancel,
        std::wstring* error) {
        if (!fullSource || fullSource->displayProxy) {
            if (error) *error = L"当前格式只能提供预览分辨率，无法复制原始尺寸。";
            return {};
        }
        std::shared_ptr<DecodedImage> recipeSource = fullSource;
        if (!recipe.Empty()) {
            recipeSource = fasticc::ApplyEditRecipe(
                *fullSource, recipe, shouldCancel, error, &restoreExecutionService_);
            if (!recipeSource || (shouldCancel && shouldCancel())) return {};
        }
        if (!sessionBacked) return recipeSource;
        fasticc::EditSessionRenderResult execution{};
        auto rendered = fasticc::RenderEditSession(*recipeSource, sessionSnapshot, {}, shouldCancel,
            error, &restoreExecutionService_, &execution);
        if (execution.restoreDegraded || (execution.restoreRequested &&
            execution.restoreStatus != fasticc::RestoreSdkRunStatus::Success)) {
            if (error && error->empty()) *error = L"Restore SDK 不可用，无法确认自动优化结果。";
            return {};
        }
        if (rendered && sessionSnapshot.convertToCmyk &&
            FAILED(ApplySessionCmykConversionToRenderedImage(nullptr, *rendered, shouldCancel))) {
            if (error && error->empty() && !(shouldCancel && shouldCancel())) {
                *error = L"无法转换当前编辑结果的 CMYK 像素用于剪贴板复制。";
            }
            return {};
        }
        return rendered;
    }

    bool IsClipboardCopyResultCurrent(const ClipboardAsyncResult& result) const {
        if (result.generation != clipboardGeneration_.load(std::memory_order_acquire) ||
            result.loadGeneration != imageLoad_.CurrentGeneration() ||
            result.sessionBacked != editWorkspaceRuntime_.Session().Active() ||
            result.recipeRevision != editWorkspaceRuntime_.Recipe().revision ||
            !SamePath(result.path, CurrentSourcePath())) {
            return false;
        }
        if (result.sessionBacked) {
            if (!SamePath(result.path, editWorkspaceRuntime_.SourcePath())) return false;
            return editWorkspaceRuntime_.IsPreviewCurrent(
                result.previewGeneration, result.contextEpoch, result.sourceIdentity,
                result.documentId, result.sessionStateVersion);
        }
        if (result.sourceIdentity.valid && !result.path.empty()) {
            const FileIdentityRecord currentIdentity =
                displayedSourceIdentity_.valid && SamePath(displayedSourceIdentityPath_, result.path)
                    ? displayedSourceIdentity_ : CachedFolderIdentity(result.path);
            if (currentIdentity.valid && !SameFileIdentity(result.sourceIdentity, currentIdentity)) return false;
        }
        return true;
    }

// PR01_MOVED: CopyImagePixelsToClipboard
    bool CopyImagePixelsToClipboard(const std::shared_ptr<DecodedImage>& image) {
        if (!image || image->width == 0u || image->height == 0u) return false;
        if (ControlledGuiValidationMode() && controlledClipboardPublish_)
            return controlledClipboardPublish_();
        const auto& sourcePixels = image->srgbPixels.empty() ? image->displayPixels : image->srgbPixels;
        const std::uint64_t pixelCount64 = static_cast<std::uint64_t>(image->width) * image->height;
        const std::uint64_t pixelBytes64 = pixelCount64 * 4ull;
        if (pixelBytes64 > sourcePixels.size() || pixelBytes64 > std::numeric_limits<DWORD>::max() ||
            image->width > static_cast<UINT>(std::numeric_limits<LONG>::max()) ||
            image->height > static_cast<UINT>(std::numeric_limits<LONG>::max())) return false;
        const std::size_t pixelBytes = static_cast<std::size_t>(pixelBytes64);

        bool hasTransparency = false;
        for (std::size_t offset = 3u; offset < pixelBytes; offset += 4u) {
            if (sourcePixels[offset] != 255u) {
                hasTransparency = true;
                break;
            }
        }

        // Avoid multiplying an 8K image into four simultaneous full-size clipboard
        // copies. CF_DIB is the broad compatibility baseline for opaque large images;
        // CF_DIBV5 is retained whenever alpha matters. CF_BITMAP is only useful as a
        // legacy rich-text fallback and is bounded to modest images.
        constexpr std::uint64_t kClipboardV5OpaqueMaxPixels = 12ull * 1024ull * 1024ull;
        constexpr std::uint64_t kClipboardBitmapFallbackMaxPixels = 8ull * 1024ull * 1024ull;
        const bool includeDibV5 = hasTransparency || pixelCount64 <= kClipboardV5OpaqueMaxPixels;
        const bool includeBitmap = pixelCount64 <= kClipboardBitmapFallbackMaxPixels;

        const auto straightChannel = [&](std::size_t offset, std::size_t channel) -> BYTE {
            const BYTE alpha = sourcePixels[offset + 3u];
            if (alpha == 0u) return 0u;
            if (alpha == 255u) return sourcePixels[offset + channel];
            return static_cast<BYTE>(std::min(
                255u, (static_cast<unsigned int>(sourcePixels[offset + channel]) * 255u +
                    alpha / 2u) / alpha));
        };
        const auto compositeWhite = [&](std::size_t offset, std::size_t channel) -> BYTE {
            const BYTE alpha = sourcePixels[offset + 3u];
            const BYTE straight = straightChannel(offset, channel);
            const unsigned int value = static_cast<unsigned int>(straight) * alpha +
                255u * (255u - alpha);
            return static_cast<BYTE>((value + 127u) / 255u);
        };

        HGLOBAL dibV5Memory = nullptr;
        if (includeDibV5 && pixelBytes64 <= SIZE_MAX - sizeof(BITMAPV5HEADER)) {
            dibV5Memory = GlobalAlloc(GMEM_MOVEABLE, sizeof(BITMAPV5HEADER) + pixelBytes);
            if (dibV5Memory) {
                auto* header = static_cast<BITMAPV5HEADER*>(GlobalLock(dibV5Memory));
                if (header) {
                    *header = {};
                    header->bV5Size = sizeof(BITMAPV5HEADER);
                    header->bV5Width = static_cast<LONG>(image->width);
                    header->bV5Height = -static_cast<LONG>(image->height);
                    header->bV5Planes = 1u;
                    header->bV5BitCount = 32u;
                    header->bV5Compression = BI_BITFIELDS;
                    header->bV5RedMask = 0x00FF0000u;
                    header->bV5GreenMask = 0x0000FF00u;
                    header->bV5BlueMask = 0x000000FFu;
                    header->bV5AlphaMask = 0xFF000000u;
                    header->bV5XPelsPerMeter = 3780;
                    header->bV5YPelsPerMeter = 3780;
                    header->bV5CSType = LCS_sRGB;
                    header->bV5Intent = LCS_GM_IMAGES;
                    BYTE* pixels = reinterpret_cast<BYTE*>(header) + sizeof(BITMAPV5HEADER);
                    for (std::size_t offset = 0u; offset < pixelBytes; offset += 4u) {
                        pixels[offset + 0u] = straightChannel(offset, 0u);
                        pixels[offset + 1u] = straightChannel(offset, 1u);
                        pixels[offset + 2u] = straightChannel(offset, 2u);
                        pixels[offset + 3u] = sourcePixels[offset + 3u];
                    }
                    GlobalUnlock(dibV5Memory);
                } else {
                    GlobalFree(dibV5Memory);
                    dibV5Memory = nullptr;
                }
            }
        }

        // Plain bottom-up 24-bit DIB is the compatibility baseline used by chat,
        // browser and Office paste targets. Alpha is composited onto white.
        const std::size_t dibRowBytes = (static_cast<std::size_t>(image->width) * 3u + 3u) & ~std::size_t{3u};
        const std::uint64_t dibPixelBytes64 = static_cast<std::uint64_t>(dibRowBytes) * image->height;
        HGLOBAL dibMemory = nullptr;
        if (dibPixelBytes64 <= std::numeric_limits<DWORD>::max() &&
            dibPixelBytes64 <= SIZE_MAX - sizeof(BITMAPINFOHEADER)) {
            dibMemory = GlobalAlloc(GMEM_MOVEABLE,
                sizeof(BITMAPINFOHEADER) + static_cast<SIZE_T>(dibPixelBytes64));
            if (dibMemory) {
                auto* info = static_cast<BITMAPINFOHEADER*>(GlobalLock(dibMemory));
                if (info) {
                    *info = {};
                    info->biSize = sizeof(BITMAPINFOHEADER);
                    info->biWidth = static_cast<LONG>(image->width);
                    info->biHeight = static_cast<LONG>(image->height);
                    info->biPlanes = 1u;
                    info->biBitCount = 24u;
                    info->biCompression = BI_RGB;
                    info->biSizeImage = static_cast<DWORD>(dibPixelBytes64);
                    BYTE* pixels = reinterpret_cast<BYTE*>(info) + sizeof(BITMAPINFOHEADER);
                    std::memset(pixels, 0, static_cast<std::size_t>(dibPixelBytes64));
                    for (UINT y = 0u; y < image->height; ++y) {
                        BYTE* row = pixels + static_cast<std::size_t>(image->height - 1u - y) * dibRowBytes;
                        for (UINT x = 0u; x < image->width; ++x) {
                            const std::size_t src = (static_cast<std::size_t>(y) * image->width + x) * 4u;
                            row[static_cast<std::size_t>(x) * 3u + 0u] = compositeWhite(src, 0u);
                            row[static_cast<std::size_t>(x) * 3u + 1u] = compositeWhite(src, 1u);
                            row[static_cast<std::size_t>(x) * 3u + 2u] = compositeWhite(src, 2u);
                        }
                    }
                    GlobalUnlock(dibMemory);
                } else {
                    GlobalFree(dibMemory);
                    dibMemory = nullptr;
                }
            }
        }

        HBITMAP clipboardBitmap = nullptr;
        if (includeBitmap) {
            HDC screenDc = GetDC(nullptr);
            if (screenDc) {
                BITMAPINFO info{};
                info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
                info.bmiHeader.biWidth = static_cast<LONG>(image->width);
                info.bmiHeader.biHeight = -static_cast<LONG>(image->height);
                info.bmiHeader.biPlanes = 1u;
                info.bmiHeader.biBitCount = 32u;
                info.bmiHeader.biCompression = BI_RGB;
                void* bits = nullptr;
                clipboardBitmap = CreateDIBSection(screenDc, &info, DIB_RGB_COLORS, &bits, nullptr, 0u);
                if (clipboardBitmap && bits) {
                    BYTE* destination = static_cast<BYTE*>(bits);
                    for (std::size_t offset = 0u; offset < pixelBytes; offset += 4u) {
                        destination[offset + 0u] = compositeWhite(offset, 0u);
                        destination[offset + 1u] = compositeWhite(offset, 1u);
                        destination[offset + 2u] = compositeWhite(offset, 2u);
                        destination[offset + 3u] = 255u;
                    }
                } else if (clipboardBitmap) {
                    DeleteObject(clipboardBitmap);
                    clipboardBitmap = nullptr;
                }
                ReleaseDC(nullptr, screenDc);
            }
        }

        if (!dibV5Memory && !dibMemory && !clipboardBitmap) return false;
        if (!OpenClipboardWithRetry()) {
            if (dibV5Memory) GlobalFree(dibV5Memory);
            if (dibMemory) GlobalFree(dibMemory);
            if (clipboardBitmap) DeleteObject(clipboardBitmap);
            return false;
        }
        bool copied = false;
        if (EmptyClipboard()) {
            if (dibV5Memory && SetClipboardData(CF_DIBV5, dibV5Memory)) {
                dibV5Memory = nullptr;
                copied = true;
            }
            if (dibMemory && SetClipboardData(CF_DIB, dibMemory)) {
                dibMemory = nullptr;
                copied = true;
            }
            if (clipboardBitmap && SetClipboardData(CF_BITMAP, clipboardBitmap)) {
                clipboardBitmap = nullptr;
                copied = true;
            }
        }
        if (dibV5Memory) GlobalFree(dibV5Memory);
        if (dibMemory) GlobalFree(dibMemory);
        if (clipboardBitmap) DeleteObject(clipboardBitmap);
        CloseClipboard();
        if (copied) ShowActionToast(L"已复制图片");
        return copied;
    }

// PR01_MOVED: QueueClipboardCopy
    void QueueClipboardCopy() {
        const WorkspaceMode callerMode = workspaceMode_;
        const std::wstring callerSource = CurrentSourcePath();
        const std::uint64_t callerGen = imageLoad_.CurrentGeneration();
        const std::uint64_t callerContentRev = contentMutationRevision_;
        const bool callerDirty = dirty_;
        const DecodedImage* callerImage = currentImage_.get();
        const bool callerHdr = CurrentHdrBrowse2D();
        const bool drained = DrainUndeliveredClipboardCopy();
        if (shuttingDown_.load(std::memory_order_acquire)) return;
        if (drained && (workspaceMode_ != callerMode ||
                imageLoad_.CurrentGeneration() != callerGen ||
                contentMutationRevision_ != callerContentRev ||
                dirty_ != callerDirty ||
                !SamePath(CurrentSourcePath(), callerSource) ||
                currentImage_.get() != callerImage ||
                CurrentHdrBrowse2D() != callerHdr)) {
            ShowToast(L"当前图片状态已变化，请重试复制");
            return;
        }
        if (!CanCopyCurrentImage()) return;
        const std::wstring path = CurrentSourcePath();
        const bool preview2D = CurrentHdrBrowse2D();
        if (!currentImage_ && !preview2D) return;
        const bool sessionBacked = editWorkspaceRuntime_.Session().Active();
        const auto transientSource = sessionBacked
            ? editWorkspaceRuntime_.OriginalPreview() : (preview2D ? nullptr : currentImage_);
        const auto transientBytes = currentClipboardEncodedBytes_;
        if (path.empty() &&
            ((!transientSource || transientSource->displayProxy) &&
                (!transientBytes || transientBytes->empty()))) return;
        const FileIdentityRecord sourceIdentity = ClipboardCopySourceIdentity(path, sessionBacked);
        if (!path.empty() && !sourceIdentity.valid) return;
        if (clipboardCopyBusy_) return;
        if (!ArmOwnerCompletionTimer()) {
            ShowToast(L"无法启动复制结果通知", fasticc::UiToastKind::WarningOrError);
            return;
        }
        clipboardCopyBusy_ = true;
        const std::uint64_t generation = ++clipboardGeneration_;
        bool overlayAttempted = false;
        const auto retireStartRequest = [this, generation](bool updateUi) {
            if (generation != clipboardGeneration_.load(std::memory_order_acquire)) return;
            ++clipboardGeneration_;
            clipboardCopyBusy_ = false;
            if (updateUi) {
                CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ClipboardPaste);
                UpdateTitle();
                InvalidateImageViewport();
            }
            if (!OwnerCompletionTransportActive()) StopOwnerCompletionTimer();
        };
        try {
            auto pending = std::make_unique<ClipboardAsyncResult>();
            pending->generation = generation;
            CaptureClipboardCopyCurrentness(*pending, path);
            // Retain the exact source proof captured for this request, rather
            // than observing the mutable workspace again in the worker.
            pending->sourceIdentity = sourceIdentity;
            const std::uint64_t loadGeneration = pending->loadGeneration;
            fasticc::EditSessionState sessionSnapshot{};
            if (sessionBacked) sessionSnapshot =
                static_cast<const fasticc::EditWorkspaceRuntime&>(editWorkspaceRuntime_).Session().State();
            const fasticc::EditRecipe recipe = editWorkspaceRuntime_.Recipe();

            // Overlay/title/viewport calls may synchronously dispatch window
            // messages. Capture the payload first, then reject it if those
            // calls changed the source or Session before worker admission.
            overlayAttempted = true;
            BeginOverlayLease(fasticc::OverlayLeaseKind::ClipboardPaste, generation, L"正在准备完整尺寸…");
            UpdateTitle();
            InvalidateImageViewport();
            if (!IsClipboardCopyResultCurrent(*pending)) {
                retireStartRequest(true);
                return;
            }
            ReapAuxiliaryThreads();
            if (!IsClipboardCopyResultCurrent(*pending)) {
                retireStartRequest(true);
                return;
            }
            auxiliaryThreads_.emplace_back(
                [this, generation, loadGeneration, recipe,
                 sessionBacked, sessionSnapshot = std::move(sessionSnapshot), path,
                 sourceIdentity, transientSource, transientBytes,
                 result = std::move(pending)]() mutable {
                    try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    const auto cancelled = [this, generation, loadGeneration]() {
                        return shuttingDown_.load() || generation != clipboardGeneration_.load() ||
                            loadGeneration != imageLoad_.CurrentGeneration();
                    };
                    HRESULT com = E_FAIL;
                    try {
                        com = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                    } catch (...) {
                        result->result = E_FAIL;
                    }
                    IWICImagingFactory* factory = nullptr;
                    try {
                        result->result = CoCreateInstance(
                            CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                            IID_PPV_ARGS(&factory));
                        if (SUCCEEDED(result->result) && factory && !cancelled()) {
                            std::shared_ptr<DecodedImage> fullSource;
                            result->result = LoadClipboardCopySource(
                                factory, path, transientBytes, transientSource, sourceIdentity,
                                cancelled, fullSource, &result->error);
                            if (SUCCEEDED(result->result) && fullSource && !cancelled()) {
                                result->image = PrepareClipboardCopyImage(
                                    fullSource, sessionBacked, sessionSnapshot, recipe,
                                    cancelled, &result->error);
                                if (!result->image && SUCCEEDED(result->result)) result->result = E_FAIL;
                            }
                        }
                    } catch (...) {
                        result->result = E_FAIL;
                        result->image.reset();
                    }
                    ClearWorkerColorContextCache();
                    SafeRelease(factory);
                    if (SUCCEEDED(com)) CoUninitialize();
                    if (generation == clipboardGeneration_.load()) {
                        if (cancelled()) {
                            if (!SignalUiTerminalMessage(
                                    kMessageClipboardTerminal,
                                    static_cast<WPARAM>(generation), 0)) {
                                clipboardTerminalFallbackGeneration_.store(generation);
                            }
                            return;
                        }
                        const auto publication = ControlledN09AdmissionAllowed()
                            ? clipboardMailbox_.PublishRetained(
                                std::move(result), [this](std::uintptr_t id) {
                                    return ControlledN09PostAllowed() && hwnd_ && IsWindow(hwnd_) && PostMessageW(
                                        hwnd_, kMessageClipboardReady, 0,
                                        static_cast<LPARAM>(id));
                                })
                            : fasticc::UiPayloadMailbox<ClipboardAsyncResult>::PublishResult{};
                        if (!publication.posted) {
                            if (publication.id == 0u && result) result.reset();
                            if (!SignalUiTerminalMessage(
                                    kMessageClipboardTerminal,
                                    static_cast<WPARAM>(generation),
                                    static_cast<LPARAM>(publication.id)) &&
                                publication.id == 0u) {
                                clipboardTerminalFallbackGeneration_.store(generation);
                            }
                        }
                    }
                    } catch (...) {
                        if (!shuttingDown_.load(std::memory_order_acquire) &&
                            clipboardGeneration_.load(std::memory_order_acquire) == generation) {
                            if (!SignalUiTerminalMessage(
                                    kMessageClipboardTerminal,
                                    static_cast<WPARAM>(generation), 0)) {
                                clipboardTerminalFallbackGeneration_.store(generation);
                            }
                        }
                    }
                });
        } catch (...) {
            retireStartRequest(overlayAttempted);
        }
    }

// PR01_MOVED: CopyCurrentImageToClipboard
    bool CopyCurrentImageToClipboard() {
        if (CaptureControlledInputAction(L"Copy")) return true;
        if (!CanCopyCurrentImage()) return false;
        if (CurrentHdrBrowse2D() ||
            ShouldQueueClipboardCopy(currentImage_.get(), editWorkspaceRuntime_.Session().Active(),
                editWorkspaceRuntime_.Recipe())) {
            QueueClipboardCopy();
            return true;
        }
        return CopyImagePixelsToClipboard(currentImage_);
    }

// PR01_MOVED: HandleClipboardReady
    void HandleClipboardReady(ClipboardAsyncResult* rawResult) {
        std::unique_ptr<ClipboardAsyncResult> result(rawResult);
        if (!result) return;
        const bool currentGeneration = result->generation == clipboardGeneration_.load();
        if (currentGeneration) {
            std::uint64_t expectedFallback = result->generation;
            clipboardTerminalFallbackGeneration_.compare_exchange_strong(expectedFallback, 0u);
            clipboardCopyBusy_ = false;
        }
        if (!currentGeneration || !IsClipboardCopyResultCurrent(*result)) {
            if (currentGeneration) {
                CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ClipboardPaste);
                UpdateTitle();
                InvalidateImageViewport();
            }
            return;
        }
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ClipboardPaste);
        if (ControlledGuiValidationMode() && controlledClipboardReadyBeforePublish_)
            controlledClipboardReadyBeforePublish_();
        // Presentation can synchronously re-enter the Viewer and change the
        // Session or start another copy. Recheck at clipboard publication.
        if (!IsClipboardCopyResultCurrent(*result)) return;
        if (!result->image || FAILED(result->result)) {
            const std::wstring message = result->error.empty()
                ? L"无法准备完整分辨率图片，复制已取消。" : result->error;
            ShowCenteredMessageBox(hwnd_, message.c_str(), L"Qiewer", MB_OK | MB_ICONWARNING);
        } else if (!CopyImagePixelsToClipboard(result->image)) {
            ShowToast(L"图片复制失败", fasticc::UiToastKind::WarningOrError);
        }
        UpdateTitle();
        InvalidateImageViewport();
    }

    void HandleClipboardTerminal(std::uint64_t generation) {
        if (generation != clipboardGeneration_.load()) return;
        clipboardTerminalFallbackGeneration_.compare_exchange_strong(generation, 0u);
        clipboardCopyBusy_ = false;
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ClipboardPaste);
        UpdateTitle();
        InvalidateImageViewport();
    }

    bool CanCopyFileAtPath(const std::wstring& path) const {
        if (path.empty()) return false;
        const DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES &&
            (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    }

// PR01_MOVED: CanCopyOriginalFile
    bool CanCopyOriginalFile() const {
        return CanCopyFileAtPath(CurrentSourcePath());
    }

    bool CopyOriginalFileToClipboardForPath(const std::wstring& path) {
        if (!CanCopyFileAtPath(path) || !OpenClipboardWithRetry()) return false;
        bool copied = false;
        const SIZE_T pathBytes = (path.size() + 2u) * sizeof(wchar_t);
        const SIZE_T totalBytes = sizeof(DROPFILES) + pathBytes;
        if (EmptyClipboard()) {
            HGLOBAL memory = GlobalAlloc(GHND | GMEM_SHARE, totalBytes);
            if (memory) {
                auto* drop = static_cast<DROPFILES*>(GlobalLock(memory));
                if (drop) {
                    drop->pFiles = sizeof(DROPFILES);
                    drop->fWide = TRUE;
                    auto* target = reinterpret_cast<wchar_t*>(reinterpret_cast<std::byte*>(drop) + sizeof(DROPFILES));
                    std::memcpy(target, path.c_str(), (path.size() + 1u) * sizeof(wchar_t));
                    target[path.size() + 1u] = L'\0';
                    GlobalUnlock(memory);
                    if (SetClipboardData(CF_HDROP, memory)) {
                        memory = nullptr;
                        copied = true;
                    }
                }
                if (memory) GlobalFree(memory);
            }
        }
        CloseClipboard();
        return copied;
    }

// PR01_MOVED: CopyOriginalFileToClipboard
    bool CopyOriginalFileToClipboard() {
        return CopyOriginalFileToClipboardForPath(CurrentSourcePath());
    }

// PR01_MOVED: CopyTextToClipboard
    bool CopyTextToClipboard(const std::wstring& text) {
        if (text.empty() || !OpenClipboardWithRetry()) return false;
        bool copied = false;
        if (EmptyClipboard()) {
            const SIZE_T bytes = (text.size() + 1u) * sizeof(wchar_t);
            HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
            if (memory) {
                void* data = GlobalLock(memory);
                if (data) {
                    std::memcpy(data, text.c_str(), bytes);
                    GlobalUnlock(memory);
                    if (SetClipboardData(CF_UNICODETEXT, memory)) {
                        memory = nullptr;
                        copied = true;
                    }
                }
                if (memory) GlobalFree(memory);
            }
        }
        CloseClipboard();
        return copied;
    }
