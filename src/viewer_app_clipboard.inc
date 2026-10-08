// Clipboard export/copy helpers physically split from ViewerApp main.cpp.
// ViewerApp remains the sole owner of clipboard state and async generations.

// PR01_MOVED: CanCopyCurrentImage
    bool CanCopyCurrentImage() const {
        if (!currentImage_ || !bitmap_ || SequenceActive() || currentImage_->IsAnimated() ||
            currentImage_->width == 0u || currentImage_->height == 0u) {
            return false;
        }
        if (currentImage_->displayProxy || !editWorkspaceRuntime_.Recipe().Empty()) return !CurrentSourcePath().empty();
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

// PR01_MOVED: CopyImagePixelsToClipboard
    bool CopyImagePixelsToClipboard(const std::shared_ptr<DecodedImage>& image) {
        if (!image || image->width == 0u || image->height == 0u) return false;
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
        if (auto undelivered = clipboardMailbox_.TakeOldest()) {
            HandleClipboardReady(undelivered.release());
            return;
        }
        const auto terminal = clipboardTerminalFallbackGeneration_.exchange(0u);
        if (terminal != 0u && terminal == clipboardGeneration_.load()) {
            HandleClipboardTerminal(terminal);
            return;
        }
        const std::wstring path = CurrentSourcePath();
        if (path.empty() || !currentImage_) return;
        if (clipboardCopyBusy_) return;
        clipboardCopyBusy_ = true;
        const std::uint64_t generation = ++clipboardGeneration_;
        const std::uint64_t loadGeneration = imageLoad_.CurrentGeneration();
        const std::uint64_t recipeRevision = editWorkspaceRuntime_.Recipe().revision;
        const fasticc::EditRecipe recipe = editWorkspaceRuntime_.Recipe();
        BeginOverlayLease(fasticc::OverlayLeaseKind::ClipboardPaste, generation, L"正在准备原始尺寸…");
        UpdateTitle();
        InvalidateImageViewport();
        ReapAuxiliaryThreads();
        try {
            auto pending = std::make_unique<ClipboardAsyncResult>();
            auxiliaryThreads_.emplace_back(
                [this, generation, loadGeneration, recipeRevision, recipe, path,
                 result = std::move(pending)]() mutable {
                    try {
                    fasticc::PrepareCurrentThreadCrashDiagnostics();
                    result->generation = generation;
                    result->loadGeneration = loadGeneration;
                    result->recipeRevision = recipeRevision;
                    result->path = path;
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
                            result->result = DecodePath(
                                factory, path, L"", fullSource, 0u, false, false, cancelled);
                            if (SUCCEEDED(result->result) && fullSource && !cancelled()) {
                                if (fullSource->displayProxy) {
                                    result->error = L"当前格式只能提供预览分辨率，无法复制原始尺寸。";
                                    result->result = E_FAIL;
                                } else if (!recipe.Empty()) {
                                    result->image = fasticc::ApplyEditRecipe(
                                        *fullSource, recipe, cancelled, &result->error,
                                        &restoreExecutionService_);
                                } else {
                                    result->image = std::move(fullSource);
                                }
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
                        const auto publication = clipboardMailbox_.PublishRetained(
                            std::move(result), [this](std::uintptr_t id) {
                                return hwnd_ && IsWindow(hwnd_) && PostMessageW(
                                    hwnd_, kMessageClipboardReady, 0,
                                    static_cast<LPARAM>(id));
                            });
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
            ++clipboardGeneration_;
            clipboardCopyBusy_ = false;
            CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ClipboardPaste);
            UpdateTitle();
            InvalidateImageViewport();
        }
    }

// PR01_MOVED: CopyCurrentImageToClipboard
    bool CopyCurrentImageToClipboard() {
        if (CaptureControlledInputAction(L"Copy")) return true;
        if (!CanCopyCurrentImage()) return false;
        if (currentImage_->displayProxy || !editWorkspaceRuntime_.Recipe().Empty()) {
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
        if (currentGeneration) clipboardCopyBusy_ = false;
        if (!currentGeneration ||
            result->loadGeneration != imageLoad_.CurrentGeneration() ||
            result->recipeRevision != editWorkspaceRuntime_.Recipe().revision ||
            !SamePath(result->path, CurrentSourcePath())) {
            if (currentGeneration) {
                CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ClipboardPaste);
                UpdateTitle();
                InvalidateImageViewport();
            }
            return;
        }
        CancelOverlayLeasesOfKind(fasticc::OverlayLeaseKind::ClipboardPaste);
        if (!result->image || FAILED(result->result)) {
            const std::wstring message = result->error.empty()
                ? L"无法准备完整分辨率图片，复制已取消。" : result->error;
            ShowCenteredMessageBox(hwnd_, message.c_str(), L"Qiewer", MB_OK | MB_ICONWARNING);
        } else if (!CopyImagePixelsToClipboard(result->image)) {
            ShowToast(L"图片复制失败");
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

// PR01_MOVED: CanCopyOriginalFile
    bool CanCopyOriginalFile() const {
        const std::wstring path = CurrentSourcePath();
        if (path.empty()) return false;
        const DWORD attributes = GetFileAttributesW(path.c_str());
        return attributes != INVALID_FILE_ATTRIBUTES &&
            (attributes & FILE_ATTRIBUTE_DIRECTORY) == 0;
    }

// PR01_MOVED: CopyOriginalFileToClipboard
    bool CopyOriginalFileToClipboard() {
        if (!CanCopyOriginalFile() || !OpenClipboardWithRetry()) return false;
        bool copied = false;
        const std::wstring path = CurrentSourcePath();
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
